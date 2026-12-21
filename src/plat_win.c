/* plat_win.c -- plat.h on Windows (MinGW-w64). */
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define _WIN32_WINNT 0x0602
#include <windows.h>
#include <shellapi.h>
#include "plat.h"

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdlib.h>
#include <string.h>

#define KILLED (0xDEAD0000u | 9u)      /* the exit code px_kill gives: read back as SIGKILL */

/* ---- UTF-8 and UTF-16 -------------------------------------------------------------------- */

static wchar_t *wide(const char *s) {
    int n = MultiByteToWideChar(CP_UTF8, 0, s, -1, NULL, 0);
    wchar_t *w = malloc(sizeof *w * (size_t)(n > 0 ? n : 1));
    if (!w) abort();
    if (n <= 0 || !MultiByteToWideChar(CP_UTF8, 0, s, -1, w, n)) w[0] = 0;
    return w;
}

static char *narrow(const wchar_t *w) {
    int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, NULL, 0, NULL, NULL);
    char *s = malloc((size_t)(n > 0 ? n : 1));
    if (!s) abort();
    if (n <= 0 || !WideCharToMultiByte(CP_UTF8, 0, w, -1, s, n, NULL, NULL)) s[0] = 0;
    return s;
}

static void slashes(char *s) { for (; *s; s++) if (*s == '\\') *s = '/'; }

/* ---- finding a program ------------------------------------------------------------------- */

static int is_file(const char *p) {
    wchar_t *w = wide(p);
    DWORD a = GetFileAttributesW(w);
    free(w);
    return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY);
}

/* name as given if it's there, else with .exe: malloc'd, or NULL */
static char *with_exe(const char *p) {
    size_t n = strlen(p);
    char *s = malloc(n + 5);
    if (!s) abort();
    memcpy(s, p, n + 1);
    if (is_file(s)) return s;
    memcpy(s + n, ".exe", 5);
    if (is_file(s)) return s;
    free(s);
    return NULL;
}

static char *find_program(const char *name) {
    if (strchr(name, '/') || strchr(name, '\\') || strchr(name, ':')) return with_exe(name);
    const char *path = getenv("PATH");
    char *copy = strdup(path ? path : ""), *save = NULL, *found = NULL;
    for (char *d = strtok_r(copy, ";", &save); d && !found; d = strtok_r(NULL, ";", &save)) {
        size_t n = strlen(d) + strlen(name) + 2;
        char *f = malloc(n);
        if (!f) abort();
        snprintf(f, n, "%s/%s", *d ? d : ".", name);
        found = with_exe(f);
        free(f);
    }
    free(copy);
    return found;
}

/* ---- the command line: each argument quoted the way the C runtime reads it back ---------- */

static void add(char **b, size_t *n, size_t *cap, const char *s, size_t k) {
    if (*n + k + 1 > *cap) {
        *cap = (*n + k + 1) * 2;
        *b = realloc(*b, *cap);
        if (!*b) abort();
    }
    memcpy(*b + *n, s, k);
    *n += k;
    (*b)[*n] = 0;
}

static char *command_line(const char *const *argv) {
    char *b = NULL;
    size_t n = 0, cap = 0;
    for (int i = 0; argv[i]; i++) {
        const char *a = argv[i];
        if (i) add(&b, &n, &cap, " ", 1);
        if (*a && !strpbrk(a, " \t\n\v\"")) { add(&b, &n, &cap, a, strlen(a)); continue; }
        add(&b, &n, &cap, "\"", 1);
        for (const char *c = a;; c++) {
            size_t bs = 0;
            while (*c == '\\') { bs++; c++; }
            if (!*c) { for (size_t k = 0; k < bs * 2; k++) add(&b, &n, &cap, "\\", 1); break; }
            if (*c == '"') { for (size_t k = 0; k < bs * 2 + 1; k++) add(&b, &n, &cap, "\\", 1); }
            else for (size_t k = 0; k < bs; k++) add(&b, &n, &cap, "\\", 1);
            add(&b, &n, &cap, c, 1);
        }
        add(&b, &n, &cap, "\"", 1);
    }
    if (!b) add(&b, &n, &cap, "", 0);
    return b;
}

/* ---- the environment: ours with the changes, as CreateProcess wants it -------------------- */

static wchar_t *environment(const char *const *env) {
    wchar_t *mine = GetEnvironmentStringsW(), *out = NULL;
    size_t n = 0, cap = 0;
    #define PUT(s, k) do { size_t k_ = (k); if (n + k_ + 2 > cap) { cap = (n + k_ + 2) * 2; out = realloc(out, cap * sizeof *out); if (!out) abort(); } \
                           memcpy(out + n, s, k_ * sizeof *out); n += k_; } while (0)
    for (wchar_t *e = mine; e && *e; e += wcslen(e) + 1) {
        int changed = 0;
        for (int i = 0; env[i] && !changed; i++) {
            wchar_t *kv = wide(env[i]);
            wchar_t *eq = wcschr(kv, L'=');
            size_t len = eq ? (size_t)(eq - kv) : wcslen(kv);
            changed = !_wcsnicmp(e, kv, len) && e[len] == L'=' && len;
            free(kv);
        }
        if (!changed) PUT(e, wcslen(e) + 1);
    }
    for (int i = 0; env[i]; i++) {
        if (!strchr(env[i], '=')) continue;
        wchar_t *kv = wide(env[i]);
        PUT(kv, wcslen(kv) + 1);
        free(kv);
    }
    wchar_t zero = 0;
    PUT(&zero, 1);
    if (n == 1) PUT(&zero, 1);
    #undef PUT
    if (mine) FreeEnvironmentStringsW(mine);
    return out;
}

/* ---- running -------------------------------------------------------------------------------- */

static HANDLE std_for(int want, DWORD which, int write, HANDLE *opened) {
    HANDLE h = INVALID_HANDLE_VALUE;
    if (want == PX_INHERIT) h = GetStdHandle(which);
    else if (want >= 0) h = (HANDLE)_get_osfhandle(want);
    if (want == PX_NULL || h == NULL || h == INVALID_HANDLE_VALUE) {
        SECURITY_ATTRIBUTES sa = { sizeof sa, NULL, TRUE };
        h = CreateFileW(L"NUL", write ? GENERIC_WRITE : GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_EXISTING, 0, NULL);
        *opened = h;
        return h;
    }
    HANDLE dup = INVALID_HANDLE_VALUE;              /* an inheritable copy, for this child only */
    DuplicateHandle(GetCurrentProcess(), h, GetCurrentProcess(), &dup, 0, TRUE, DUPLICATE_SAME_ACCESS);
    *opened = dup;
    return dup;
}

int px_spawn(px_proc *p, const char *const *argv, const px_opts *o) {
    static const px_opts none = PX_OPTS;
    if (!o) o = &none;
    p->id = p->job = 0;
    char *exe = find_program(argv[0]);
    if (!exe) { errno = ENOENT; return -1; }
    int err = o->err;
    if (err == 1 && o->out != PX_INHERIT) err = o->out;   /* "stderr to stdout" means the new stdout */
    HANDLE opened[3] = { INVALID_HANDLE_VALUE, INVALID_HANDLE_VALUE, INVALID_HANDLE_VALUE };
    HANDLE hin = std_for(o->in, STD_INPUT_HANDLE, 0, &opened[0]);
    HANDLE hout = std_for(o->out, STD_OUTPUT_HANDLE, 1, &opened[1]);
    HANDLE herr = std_for(err, STD_ERROR_HANDLE, 1, &opened[2]);

    HANDLE list[3];
    int nl = 0;
    HANDLE hs[3] = { hin, hout, herr };
    for (int i = 0; i < 3; i++) {
        int seen = hs[i] == INVALID_HANDLE_VALUE;
        for (int k = 0; k < nl && !seen; k++) seen = list[k] == hs[i];
        if (!seen) list[nl++] = hs[i];
    }
    SIZE_T size = 0;
    InitializeProcThreadAttributeList(NULL, 1, 0, &size);
    LPPROC_THREAD_ATTRIBUTE_LIST attrs = malloc(size);
    InitializeProcThreadAttributeList(attrs, 1, 0, &size);
    UpdateProcThreadAttribute(attrs, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, list, nl * sizeof *list, NULL, NULL);

    STARTUPINFOEXW si;
    memset(&si, 0, sizeof si);
    si.StartupInfo.cb = sizeof si;
    si.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
    si.StartupInfo.hStdInput = hin;
    si.StartupInfo.hStdOutput = hout;
    si.StartupInfo.hStdError = herr;
    si.lpAttributeList = attrs;

    char *cmd = command_line(argv);
    wchar_t *wexe = wide(exe), *wcmd = wide(cmd), *wdir = o->dir ? wide(o->dir) : NULL;
    wchar_t *wenv = o->env ? environment(o->env) : NULL;
    DWORD flags = CREATE_UNICODE_ENVIRONMENT | EXTENDED_STARTUPINFO_PRESENT | CREATE_SUSPENDED;
    if (!GetConsoleWindow()) flags |= CREATE_NO_WINDOW;   /* a window's children get no console windows */
    PROCESS_INFORMATION pi;
    BOOL ok = CreateProcessW(wexe, wcmd, NULL, NULL, TRUE, flags, wenv, wdir, &si.StartupInfo, &pi);
    DWORD e = GetLastError();
    for (int i = 0; i < 3; i++) if (opened[i] != INVALID_HANDLE_VALUE) CloseHandle(opened[i]);
    DeleteProcThreadAttributeList(attrs);
    free(attrs); free(cmd); free(exe); free(wexe); free(wcmd); free(wdir); free(wenv);
    if (!ok) { errno = e == ERROR_FILE_NOT_FOUND || e == ERROR_PATH_NOT_FOUND ? ENOENT : e == ERROR_ACCESS_DENIED ? EACCES : EINVAL; return -1; }

    if (o->group) {                                  /* what it starts, it starts in the job too */
        HANDLE job = CreateJobObjectW(NULL, NULL);
        if (job) {
            JOBOBJECT_EXTENDED_LIMIT_INFORMATION li;
            memset(&li, 0, sizeof li);
            li.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
            SetInformationJobObject(job, JobObjectExtendedLimitInformation, &li, sizeof li);
            if (AssignProcessToJobObject(job, pi.hProcess)) p->job = (intptr_t)job;
            else CloseHandle(job);
        }
    }
    ResumeThread(pi.hThread);
    CloseHandle(pi.hThread);
    p->id = (intptr_t)pi.hProcess;
    return 0;
}

/* an exit code as a waitpid status: a crash is the signal POSIX would have sent */
static int status_of(DWORD code) {
    if ((code & 0xFFFF0000u) == 0xDEAD0000u) return (int)(code & 0x7f);
    switch (code) {
    case 0xC0000005: case 0xC00000FD: case 0xC0000006: return 11;   /* SIGSEGV */
    case 0xC000001D: case 0xC0000096: return 4;                     /* SIGILL */
    case 0xC000008E: case 0xC000008F: case 0xC0000090: case 0xC0000091:
    case 0xC0000092: case 0xC0000093: case 0xC0000094: case 0xC0000095: return 8;   /* SIGFPE */
    case 0xC0000409: case 0x40000015: return 6;                     /* SIGABRT: fast fail, abort */
    case 0xC000013A: return 2;                                      /* SIGINT: Ctrl+C */
    }
    if (code >= 0xC0000000u) return 11;
    return (int)((code & 0xff) << 8);
}

static void done(px_proc *p) {
    if (p->job) CloseHandle((HANDLE)p->job);
    CloseHandle((HANDLE)p->id);
    p->id = p->job = 0;
}

int px_wait(px_proc *p, int *status) {
    if (!p->id) return -1;
    WaitForSingleObject((HANDLE)p->id, INFINITE);
    DWORD code = 0;
    GetExitCodeProcess((HANDLE)p->id, &code);
    if (status) *status = status_of(code);
    done(p);
    return 0;
}

int px_try_wait(px_proc *p, int *status) {
    if (!p->id) return -1;
    DWORD r = WaitForSingleObject((HANDLE)p->id, 0);
    if (r == WAIT_TIMEOUT) return 0;
    if (r != WAIT_OBJECT_0) return -1;
    return px_wait(p, status) ? -1 : 1;
}

int px_wait_any(px_proc *ps, int n, int *status) {
    HANDLE hs[MAXIMUM_WAIT_OBJECTS];
    int idx[MAXIMUM_WAIT_OBJECTS], k = 0;
    for (int i = 0; i < n && k < MAXIMUM_WAIT_OBJECTS; i++) if (ps[i].id) { hs[k] = (HANDLE)ps[i].id; idx[k++] = i; }
    if (!k) return -1;
    DWORD r = WaitForMultipleObjects((DWORD)k, hs, FALSE, INFINITE);
    if (r >= WAIT_OBJECT_0 + (DWORD)k) return -1;
    int i = idx[r - WAIT_OBJECT_0];
    return px_wait(&ps[i], status) ? -1 : i;
}

void px_kill(px_proc *p) {
    if (!p->id) return;
    if (p->job) TerminateJobObject((HANDLE)p->job, KILLED);
    TerminateProcess((HANDLE)p->id, KILLED);
}

void px_term(px_proc *p) { px_kill(p); }

int px_pipe(int fd[2]) { return _pipe(fd, 65536, _O_BINARY | _O_NOINHERIT); }

const char *px_self(void) {
    static char *self;
    if (!self) {
        wchar_t w[32768];
        DWORD n = GetModuleFileNameW(NULL, w, 32768);
        if (!n || n >= 32768) return NULL;
        self = narrow(w);
        slashes(self);
    }
    return self;
}

void px_quiet_console(void) {
    DWORD ids[2];
    if (GetConsoleProcessList(ids, 2) == 1) FreeConsole();   /* only we have it: started from Explorer */
}

int px_ncpu(void) { SYSTEM_INFO si; GetSystemInfo(&si); return si.dwNumberOfProcessors > 0 ? (int)si.dwNumberOfProcessors : 1; }

/* ---- files and paths ---------------------------------------------------------------------------- */

char *px_realpath(const char *path, char *resolved) {
    wchar_t *w = wide(path), full[32768];
    DWORD n = GetFullPathNameW(w, 32768, full, NULL);
    free(w);
    if (!n || n >= 32768 || GetFileAttributesW(full) == INVALID_FILE_ATTRIBUTES) { errno = ENOENT; return NULL; }
    size_t len = wcslen(full);
    while (len > 3 && (full[len - 1] == L'\\' || full[len - 1] == L'/')) full[--len] = 0;
    char *s = narrow(full);
    slashes(s);
    if (!resolved) return s;
    snprintf(resolved, PATH_MAX, "%s", s);
    free(s);
    return resolved;
}

int px_is_abs(const char *p) {
    if (p[0] == '/' || p[0] == '\\') return 1;
    return ((p[0] >= 'A' && p[0] <= 'Z') || (p[0] >= 'a' && p[0] <= 'z')) && p[1] == ':' && (p[2] == '/' || p[2] == '\\');
}

const char *px_home(void) {
    static char *home;
    if (!home) {
        const char *h = getenv("USERPROFILE");
        home = strdup(h && *h ? h : "C:/");
        slashes(home);
    }
    return home;
}

int64_t px_mtime_ns(const char *path) {
    wchar_t *w = wide(path);
    WIN32_FILE_ATTRIBUTE_DATA d;
    BOOL ok = GetFileAttributesExW(w, GetFileExInfoStandard, &d);
    free(w);
    if (!ok) return -1;
    uint64_t t = ((uint64_t)d.ftLastWriteTime.dwHighDateTime << 32) | d.ftLastWriteTime.dwLowDateTime;
    return (int64_t)(t - 116444736000000000ull) * 100;            /* 100 ns since 1601 -> ns since 1970 */
}

int px_exe_exists(const char *path) { char *p = with_exe(path); free(p); return p != NULL; }
char px_path_list_sep(void) { return ';'; }

int px_lock(const char *path) {
    wchar_t *w = wide(path);
    HANDLE h = CreateFileW(w, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                           NULL, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    free(w);
    if (h == INVALID_HANDLE_VALUE) return -1;
    OVERLAPPED ov;
    memset(&ov, 0, sizeof ov);
    if (!LockFileEx(h, LOCKFILE_EXCLUSIVE_LOCK | LOCKFILE_FAIL_IMMEDIATELY, 0, 1, 0, &ov)) {
        DWORD e = GetLastError();
        CloseHandle(h);
        return e == ERROR_LOCK_VIOLATION || e == ERROR_IO_PENDING ? -2 : -1;
    }
    int fd = _open_osfhandle((intptr_t)h, _O_RDWR | _O_BINARY);
    if (fd < 0) CloseHandle(h);
    return fd;
}

const char *px_signame(int sig) {
    switch (sig) {
    case 2: return "Interrupt";
    case 4: return "Illegal instruction";
    case 6: return "Aborted";
    case 8: return "Floating point exception";
    case 9: return "Killed";
    case 11: return "Segmentation fault";
    }
    return "Unknown signal";
}

char *px_tmpdir(const char *prefix) {
    wchar_t wt[MAX_PATH + 1];
    DWORD n = GetTempPathW(MAX_PATH + 1, wt);
    if (!n || n > MAX_PATH) return NULL;
    char *t = narrow(wt);
    slashes(t);
    size_t len = strlen(t);
    if (len && t[len - 1] == '/') t[--len] = 0;
    char *d = NULL;
    for (unsigned k = 0; k < 1000 && !d; k++) {
        size_t m = len + strlen(prefix) + 32;
        char *c = malloc(m);
        if (!c) break;
        snprintf(c, m, "%s/%s-%lu-%u", t, prefix, (unsigned long)GetCurrentProcessId(), (unsigned)((GetTickCount() + k * 7919u) % 1000000u));
        if (!_mkdir(c)) d = c; else free(c);
    }
    free(t);
    return d;
}

/* ---- what MinGW lacks --------------------------------------------------------------------------- */

int setenv(const char *name, const char *value, int overwrite) {
    if (!overwrite && getenv(name)) return 0;
    return _putenv_s(name, value) ? -1 : 0;
}

int unsetenv(const char *name) { return _putenv_s(name, "") ? -1 : 0; }

char *strndup(const char *s, size_t n) {
    size_t len = strnlen(s, n);
    char *d = malloc(len + 1);
    if (!d) return NULL;
    memcpy(d, s, len);
    d[len] = 0;
    return d;
}

void *memmem(const void *hay, size_t n, const void *needle, size_t k) {
    if (!k) return (void *)hay;
    for (const char *h = hay; n >= k; h++, n--) if (!memcmp(h, needle, k)) return (void *)h;
    return NULL;
}

ssize_t getline(char **line, size_t *cap, FILE *f) {
    size_t n = 0;
    int c;
    while ((c = fgetc(f)) != EOF) {
        if (n + 2 > *cap || !*line) {
            *cap = *cap ? *cap * 2 : 128;
            *line = realloc(*line, *cap);
            if (!*line) return -1;
        }
        (*line)[n++] = (char)c;
        if (c == '\n') break;
    }
    if (!n) return -1;
    (*line)[n] = 0;
    return (ssize_t)n;
}

#undef rename
int px_rename(const char *from, const char *to) {
    wchar_t *wf = wide(from), *wt = wide(to);
    BOOL ok = MoveFileExW(wf, wt, MOVEFILE_REPLACE_EXISTING | MOVEFILE_COPY_ALLOWED);
    DWORD e = GetLastError();
    free(wf); free(wt);
    if (ok) return 0;
    errno = e == ERROR_FILE_NOT_FOUND || e == ERROR_PATH_NOT_FOUND ? ENOENT : e == ERROR_ACCESS_DENIED ? EACCES : EIO;
    return -1;
}

int px_recycle(const char *path, char *err, size_t nerr) {
    char *full = px_realpath(path, NULL);
    if (!full) { snprintf(err, nerr, "%s: it isn't there", path); return -1; }
    for (char *c = full; *c; c++) if (*c == '/') *c = '\\';
    wchar_t *w = wide(full);
    size_t n = wcslen(w);
    wchar_t *from = calloc(n + 2, sizeof *from);    /* SHFileOperation wants two NULs at the end */
    memcpy(from, w, n * sizeof *w);
    SHFILEOPSTRUCTW op;
    memset(&op, 0, sizeof op);
    op.wFunc = FO_DELETE;
    op.pFrom = from;
    op.fFlags = FOF_ALLOWUNDO | FOF_NOCONFIRMATION | FOF_SILENT | FOF_NOERRORUI;
    int rc = SHFileOperationW(&op);
    if (rc || op.fAnyOperationsAborted) snprintf(err, nerr, "can't move %s to the Recycle Bin (error %d)", path, rc);
    free(from); free(w); free(full);
    return rc || op.fAnyOperationsAborted ? -1 : 0;
}
#endif
