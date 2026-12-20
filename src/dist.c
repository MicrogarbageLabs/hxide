/* dist.c -- making the project's packages. See dist.h. */
#define _XOPEN_SOURCE 700
#include "dist.h"
#include "fileops.h"

#include <errno.h>
#include <ftw.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

/* runs argv in dir (NULL: here), its output passed through; 0 if it exited 0 */
static int run_in(const char *dir, char *const *argv) {
    fflush(stdout); fflush(stderr);
    pid_t pid = fork();
    if (pid < 0) return -1;
    if (pid == 0) {
        dup2(1, 2);
        if (dir && chdir(dir)) { perror(dir); _exit(127); }
        execvp(argv[0], argv);
        fprintf(stderr, "hxide: can't run %s: %s\n", argv[0], strerror(errno));
        _exit(127);
    }
    int st = 0;
    while (waitpid(pid, &st, 0) < 0 && errno == EINTR) {}
    return WIFEXITED(st) && WEXITSTATUS(st) == 0 ? 0 : -1;
}

/* the strip for what cc makes: x86_64-w64-mingw32-gcc -> x86_64-w64-mingw32-strip; plain gcc, cc or clang -> strip */
static char *strip_for(const char *cc) {
    const char *base = strrchr(cc, '/') ? strrchr(cc, '/') + 1 : cc;
    const char *dash = strrchr(base, '-');
    if (dash && (!strncmp(dash + 1, "gcc", 3) || !strncmp(dash + 1, "cc", 2) || !strncmp(dash + 1, "clang", 5)))
        return xprintf("%.*sstrip", (int)(dash + 1 - cc), cc);
    return xstrdup("strip");
}

/* ---- Windows line ends ------------------------------------------------------------------------ */

static const ppackage *crlf_pkg;
static const char *crlf_root;
static int crlf_count, crlf_bad;

static int to_crlf(const char *path, const struct stat *st, int flag, struct FTW *ftw) {
    (void)st; (void)ftw;
    if (flag != FTW_F) return 0;
    const char *rel = path + strlen(crlf_root) + 1;
    int want = 0;
    for (int i = 0; i < crlf_pkg->crlf.n; i++) {
        const char *pat = crlf_pkg->crlf.v[i];
        if (pat[0] == '!') { if (pattern_matches(pat + 1, rel)) want = 0; }
        else if (pattern_matches(pat, rel)) want = 1;
    }
    if (!want) return 0;
    size_t n;
    char *t = read_file(path, &n);
    if (!t) { crlf_bad = 1; return 0; }
    if (memchr(t, 0, n)) { printf("note: %s isn't text: its line ends are left as they are\n", rel); free(t); return 0; }
    buf b = { 0 };
    for (size_t i = 0; i < n; i++) {
        if (t[i] == '\n' && (i == 0 || t[i - 1] != '\r')) buf_add(&b, "\r", 1);
        buf_add(&b, &t[i], 1);
    }
    struct stat was;
    int mode = stat(path, &was) ? 0644 : (int)(was.st_mode & 07777);
    if (write_file(path, b.s ? b.s : "", b.n)) crlf_bad = 1;
    else { chmod(path, (mode_t)mode); crlf_count++; }
    buf_free(&b);
    free(t);
    return 0;
}

/* ---- how big it came out ------------------------------------------------------------------------ */

static long long sum_bytes;
static int sum_files;
static int add_size(const char *path, const struct stat *st, int flag, struct FTW *ftw) {
    (void)path; (void)ftw;
    if (flag == FTW_F) { sum_bytes += st->st_size; sum_files++; }
    return 0;
}

static void say_size(char *out, size_t n, long long b) {
    if (b >= 1 << 20) snprintf(out, n, "%.1f MB", (double)b / (1 << 20));
    else snprintf(out, n, "%.0f KB", (double)b / 1024 + 0.5);
}

/* ---- one package ---------------------------------------------------------------------------------- */

static int one_package(const project *p, const ppackage *k, const build_opts *o) {
    char *folder = k->folder ? xstrdup(k->folder) : xprintf("%s-%s", p->name, k->name);
    char *out = xprintf("dist/packages/%s", folder);
    printf("== package %s: %s/\n", k->name, out);
    fflush(stdout);
    char *tgz = xprintf("%s.tar.gz", out), *zip = xprintf("%s.zip", out);
    int rc = 0;
    if (remove_tree(out) || (unlink(tgz) && errno != ENOENT) || (unlink(zip) && errno != ENOENT) || mkdirs(out)) {
        fprintf(stderr, "hxide: can't start %s afresh\n", out);
        rc = 1;
    }

    /* the programs */
    int windows = 0;
    strv targets = { 0 }, given = { 0 };                 /* given: pairs, a program's name and the target it's from */
    sv_append(&targets, &k->targets);
    if (!targets.n && !p->targets.n) sv_push(&targets, "");   /* none named: the project's own program, if it has no targets */
    for (int i = 0; i < targets.n && !rc; i++) {
        project q;
        char err[1024];
        const char *t = *targets.v[i] ? targets.v[i] : NULL;
        if (proj_load_target(p->file, t, &q, err, sizeof err)) { fprintf(stderr, "hxide: [package %s]: %s\n", k->name, err); rc = 2; break; }
        build_opts bo = *o;
        bo.tests = 0;
        build_result r;
        int b = build(&q, &bo, &r);
        if (b || !r.output) {
            fprintf(stderr, "hxide: [package %s]: %s didn't build\n", k->name, t ? t : q.name);
            rc = 1;
        } else {
            const char *base = strrchr(r.output, '/') + 1;
            char *dst = xprintf("%s/%s", out, base);
            for (int g = 0; g + 1 < given.n && !rc; g += 2)
                if (!strcmp(given.v[g], base)) {
                    fprintf(stderr, "hxide: [package %s]: %s and %s both build %s; give one a name = of its own\n",
                            k->name, given.v[g + 1], t ? t : q.name, base);
                    rc = 2;
                }
            sv_push(&given, base);
            sv_push(&given, t ? t : q.name);
            if (!rc && fs_copy(r.output, dst, err, sizeof err)) { fprintf(stderr, "hxide: %s\n", err); rc = 1; }
            int exe = !strcmp(q.kind, "exe"), shared = !strcmp(q.kind, "shared");
            windows |= exe && ends_with(base, ".exe");
            if (!rc && !k->nostrip && (exe || shared)) {
                char *strip = strip_for(q.cc);
                if (!find_in_path(strip)) printf("note: %s isn't stripped: there's no %s\n", base, strip);
                else {
                    char *argv[] = { strip, shared ? "--strip-unneeded" : "--strip-all", dst, NULL };
                    if (run_in(NULL, argv)) { fprintf(stderr, "hxide: %s couldn't strip %s\n", strip, dst); rc = 1; }
                }
                free(strip);
            }
            if (!rc) printf("%s: %s%s\n", t ? t : q.name, base, k->nostrip || !(exe || shared) ? "" : " (stripped)");
            free(dst);
        }
        build_result_free(&r);
        proj_free(&q);
    }
    sv_free(&targets);
    sv_free(&given);

    /* the files */
    for (int i = 0; i + 1 < k->files.n && !rc; i += 2) {
        const char *from = k->files.v[i], *to = k->files.v[i + 1];
        char err[1024];
        if (mtime_ns(from) < 0) { fprintf(stderr, "hxide: [package %s]: %s isn't there\n", k->name, from); rc = 2; break; }
        char *dst = xprintf("%s/%s", out, to);
        if (mtime_ns(dst) >= 0) { fprintf(stderr, "hxide: [package %s]: two things are called %s in it\n", k->name, to); rc = 2; }
        else if (mkdirs_for(dst) || fs_copy(from, dst, err, sizeof err)) { fprintf(stderr, "hxide: %s\n", err); rc = 1; }
        free(dst);
    }

    /* Windows line ends */
    if (!rc && k->crlf.n) {
        crlf_pkg = k; crlf_root = out; crlf_count = 0; crlf_bad = 0;
        nftw(out, to_crlf, 16, FTW_PHYS);
        if (crlf_bad) { fprintf(stderr, "hxide: couldn't give every crlf = file Windows line ends\n"); rc = 1; }
        else if (!crlf_count) printf("note: crlf = matched nothing in the package\n");
    }

    /* the archive */
    const char *kind = k->archive ? k->archive : windows ? "zip" : "tar.gz";
    char *made = NULL;
    if (!rc && !strcmp(kind, "tar.gz")) {
        char *name = xprintf("%s.tar.gz", folder);
        char *argv[] = { "tar", "-czf", name, folder, NULL };
        if (run_in("dist/packages", argv)) { fprintf(stderr, "hxide: tar couldn't make %s\n", tgz); rc = 1; }
        else made = xstrdup(tgz);
        free(name);
    } else if (!rc && !strcmp(kind, "zip")) {
        char *name = xprintf("%s.zip", folder);
        if (find_in_path("zip")) {
            char *argv[] = { "zip", "-qr", name, folder, NULL };
            if (run_in("dist/packages", argv)) rc = 1;
        } else if (find_in_path("bsdtar")) {
            char *argv[] = { "bsdtar", "-a", "-cf", name, folder, NULL };
            if (run_in("dist/packages", argv)) rc = 1;
        } else {
            fprintf(stderr, "hxide: making a .zip needs zip or bsdtar (sudo apt install zip)\n");
            rc = 2;
        }
        if (rc == 1) fprintf(stderr, "hxide: couldn't make %s\n", zip);
        if (!rc) made = xstrdup(zip);
        free(name);
    }

    if (!rc) {
        sum_bytes = 0; sum_files = 0;
        nftw(out, add_size, 16, FTW_PHYS);
        char size[32], asize[32] = "";
        say_size(size, sizeof size, sum_bytes);
        struct stat st;
        if (made && !stat(made, &st)) say_size(asize, sizeof asize, (long long)st.st_size);
        printf("package %s: %s/ (%d file%s, %s)", k->name, out, sum_files, sum_files == 1 ? "" : "s", size);
        if (made) printf(" and %s (%s)", made, asize);
        printf("\n");
    }
    free(made);
    free(tgz); free(zip); free(out); free(folder);
    return rc;
}

int dist(const project *p, const build_opts *o, const char *only) {
    if (!p->npackages) {
        fprintf(stderr, "hxide: %s has no [package NAME] sections to make\n", p->name);
        return 2;
    }
    int rc = 0, found = 0, made = 0, tried = 0;
    for (int i = 0; i < p->npackages; i++) {
        if (only && strcmp(only, p->packages[i].name)) continue;
        found = 1;
        if (tried++) printf("\n");
        int r = one_package(p, &p->packages[i], o);
        if (!r) made++;
        if (r > rc) rc = r;
    }
    if (!found) {
        fprintf(stderr, "hxide: no [package %s] (it has", only);
        for (int i = 0; i < p->npackages; i++) fprintf(stderr, "%s %s", i ? "," : "", p->packages[i].name);
        fprintf(stderr, ")\n");
        return 2;
    }
    if (tried > 1) printf("\n%d of %d packages made\n", made, tried);
    return rc;
}
