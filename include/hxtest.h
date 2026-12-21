/* ============================================================
 *  hxtest.h -- unit tests for C and C++, run by `hxide test`.
 *
 *      #include "hxtest.h"
 *      TEST(adds) {
 *          CHECK(add(2, 2) == 4);          // keeps going if false
 *          CHECK_EQ(add(2, 3), 5);         // integers, shows both values
 *          CHECK_STR(name(), "hxide");
 *          CHECK_NEAR(ratio(), 0.5, 1e-9);
 *          REQUIRE(ptr != NULL);           // stops this test if false
 *          if (no_gpu()) SKIP("no GPU here");
 *      }
 *
 *  Tests register themselves; `hxide test` builds every file the project
 *  marks as a test, with everything but main(), and a runner made from this
 *  header. Each test runs in its own process, so a crash or a hang fails
 *  that test alone (a hang after HXTEST_TIMEOUT seconds, default 60).
 *
 *  The test binary runs on its own too:
 *      build/debug/NAME-tests [filter]      only tests whose name has `filter`
 *  It exits 1 if any test failed. With HXTEST_OUT=file it also writes one
 *  JSON object a line, a test each, for tools:
 *      {"test":"adds","file":"tests/math.c","line":3,"status":"fail","ms":0.1,"message":"..."}
 *  status is pass, fail, crash (a signal, or the timeout) or skip.
 *
 *  On POSIX each test is a fork; on Windows the binary runs itself again
 *  for each one (--hxtest-one N). Public domain (CC0).
 * ============================================================ */
#ifndef HXTEST_H
#define HXTEST_H

#if defined(HXTEST_MAIN) && !defined(_POSIX_C_SOURCE)
#define _POSIX_C_SOURCE 200809L    /* fork, pipe, strsignal, clock_gettime under -std=c17 */
#endif
#include <string.h>

#ifdef __cplusplus
extern "C" {
#endif
typedef void (*hxtest_fn)(void);
void hxtest__add(const char *name, const char *file, int line, hxtest_fn fn);
void hxtest__fail(const char *file, int line, const char *what);
void hxtest__fail_int(const char *file, int line, const char *what, long long a, long long b);
void hxtest__fail_str(const char *file, int line, const char *what, const char *a, const char *b);
void hxtest__fail_dbl(const char *file, int line, const char *what, double a, double b);
void hxtest__stop(void);
void hxtest__skip(const char *why);
#ifdef __cplusplus
}
#endif

#define TEST(name)                                                                            \
    static void hxtest_##name(void);                                                          \
    __attribute__((constructor)) static void hxtest_reg_##name(void) {                       \
        hxtest__add(#name, __FILE__, __LINE__, hxtest_##name);                                \
    }                                                                                         \
    static void hxtest_##name(void)

#define CHECK(e) do { if (!(e)) hxtest__fail(__FILE__, __LINE__, "CHECK(" #e ")"); } while (0)
#define REQUIRE(e) do { if (!(e)) { hxtest__fail(__FILE__, __LINE__, "REQUIRE(" #e ")"); hxtest__stop(); } } while (0)
#define CHECK_EQ(a, b) do { long long hxa_ = (long long)(a), hxb_ = (long long)(b); \
    if (hxa_ != hxb_) hxtest__fail_int(__FILE__, __LINE__, "CHECK_EQ(" #a ", " #b ")", hxa_, hxb_); } while (0)
#define CHECK_STR(a, b) do { const char *hxa_ = (a), *hxb_ = (b); \
    if (!hxa_ || !hxb_ ? hxa_ != hxb_ : strcmp(hxa_, hxb_) != 0) \
        hxtest__fail_str(__FILE__, __LINE__, "CHECK_STR(" #a ", " #b ")", hxa_, hxb_); } while (0)
#define CHECK_NEAR(a, b, eps) do { double hxa_ = (double)(a), hxb_ = (double)(b), hxd_ = hxa_ - hxb_; \
    if (!(hxd_ <= (eps) && -hxd_ <= (eps))) hxtest__fail_dbl(__FILE__, __LINE__, "CHECK_NEAR(" #a ", " #b ")", hxa_, hxb_); } while (0)
#define SKIP(why) hxtest__skip(why)

/* ---- the runner: one file defines HXTEST_MAIN before including this ---------------- */
#ifdef HXTEST_MAIN
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <fcntl.h>
#include <io.h>
#define hxtest__write _write
#define hxtest__exit _exit
#else
#include <sys/wait.h>
#include <unistd.h>
#define hxtest__write write
#define hxtest__exit _exit
#endif

typedef struct { const char *name, *file; int line; hxtest_fn fn; } hxtest__t;
static hxtest__t *hxtest__all;
static int hxtest__n, hxtest__cap;
static int hxtest__failed;         /* in the child: this test has failed */
static int hxtest__msgfd = -1;     /* in the child: the first failure goes here */

#define HXTEST__SKIP_CODE 77

void hxtest__add(const char *name, const char *file, int line, hxtest_fn fn) {
    if (hxtest__n == hxtest__cap) {
        hxtest__cap = hxtest__cap ? hxtest__cap * 2 : 64;
        hxtest__all = (hxtest__t *)realloc(hxtest__all, sizeof *hxtest__all * (size_t)hxtest__cap);
        if (!hxtest__all) abort();
    }
    hxtest__t t = { name, file, line, fn };
    hxtest__all[hxtest__n++] = t;
}

static void hxtest__report(const char *msg) {
    fprintf(stderr, "%s\n", msg);
    if (!hxtest__failed++ && hxtest__msgfd >= 0) {
        size_t n = strlen(msg);
        if (n > 1000) n = 1000;
        if (hxtest__write(hxtest__msgfd, msg, (unsigned)n) < 0) { /* the summary will lack it */ }
    }
}

void hxtest__fail(const char *file, int line, const char *what) {
    char m[1200];
    snprintf(m, sizeof m, "%s:%d: %s failed", file, line, what);
    hxtest__report(m);
}
void hxtest__fail_int(const char *file, int line, const char *what, long long a, long long b) {
    char m[1200];
    snprintf(m, sizeof m, "%s:%d: %s failed: %lld != %lld", file, line, what, a, b);
    hxtest__report(m);
}
void hxtest__fail_str(const char *file, int line, const char *what, const char *a, const char *b) {
    char m[1200];
    snprintf(m, sizeof m, "%s:%d: %s failed: \"%.400s\" != \"%.400s\"", file, line, what, a ? a : "(null)", b ? b : "(null)");
    hxtest__report(m);
}
void hxtest__fail_dbl(const char *file, int line, const char *what, double a, double b) {
    char m[1200];
    snprintf(m, sizeof m, "%s:%d: %s failed: %.17g vs %.17g", file, line, what, a, b);
    hxtest__report(m);
}
void hxtest__stop(void) { fflush(stdout); fflush(stderr); hxtest__exit(1); }
void hxtest__skip(const char *why) {
    if (hxtest__msgfd >= 0 && why && hxtest__write(hxtest__msgfd, why, (unsigned)strlen(why)) < 0) { }
    fflush(stdout); fflush(stderr);
    hxtest__exit(HXTEST__SKIP_CODE);
}

static void hxtest__json_str(FILE *f, const char *s) {
    fputc('"', f);
    for (; s && *s; s++) {
        unsigned char c = (unsigned char)*s;
        if (c == '"' || c == '\\') fprintf(f, "\\%c", c);
        else if (c == '\n') fputs("\\n", f);
        else if (c == '\t') fputs("\\t", f);
        else if (c < 0x20) fprintf(f, "\\u%04x", c);
        else fputc(c, f);
    }
    fputc('"', f);
}

static double hxtest__now_ms(void) {
#ifdef _WIN32
    LARGE_INTEGER f, c;
    QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&c);
    return (double)c.QuadPart * 1e3 / (double)f.QuadPart;
#else
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (double)t.tv_sec * 1e3 + (double)t.tv_nsec / 1e6;
#endif
}

/* Run test i alone: its status ("pass", "fail", "crash", "skip"), and its first failure,
   or why it crashed or was skipped, in msg. */
#ifdef _WIN32
static const char *hxtest__one(int i, unsigned timeout, char *msg, size_t nmsg) {
    char self[MAX_PATH], tmpdir[MAX_PATH], file[MAX_PATH], cmd[MAX_PATH + 64];
    GetModuleFileNameA(NULL, self, sizeof self);
    GetTempPathA(sizeof tmpdir, tmpdir);
    GetTempFileNameA(tmpdir, "hxt", 0, file);         /* where the child writes its first failure */
    snprintf(cmd, sizeof cmd, "\"%s\" --hxtest-one %d", self, i);
    SetEnvironmentVariableA("HXTEST__MSG", file);
    STARTUPINFOA si;
    PROCESS_INFORMATION pi;
    memset(&si, 0, sizeof si);
    si.cb = sizeof si;
    fflush(stdout); fflush(stderr);
    const char *status = "crash";
    msg[0] = 0;
    if (!CreateProcessA(self, cmd, NULL, NULL, TRUE, 0, NULL, NULL, &si, &pi)) {
        snprintf(msg, nmsg, "couldn't start it (error %lu)", (unsigned long)GetLastError());
        DeleteFileA(file);
        return status;
    }
    CloseHandle(pi.hThread);
    DWORD code = 0;
    if (WaitForSingleObject(pi.hProcess, timeout * 1000u) == WAIT_TIMEOUT) {
        TerminateProcess(pi.hProcess, 1);
        WaitForSingleObject(pi.hProcess, INFINITE);
        snprintf(msg, nmsg, "timed out after %u s", timeout);
    } else {
        GetExitCodeProcess(pi.hProcess, &code);
        FILE *f = fopen(file, "rb");
        size_t n = f ? fread(msg, 1, nmsg - 1, f) : 0;
        if (f) fclose(f);
        msg[n] = 0;
        if (code == 0) status = "pass";
        else if (code == 1) status = "fail";
        else if (code == HXTEST__SKIP_CODE) status = "skip";
        else if (code >= 0xC0000000u) snprintf(msg, nmsg, "crashed: exception 0x%08lX%s", (unsigned long)code,
                                               code == 0xC0000005u ? " (access violation)" : code == 0xC00000FDu ? " (stack overflow)" : "");
        else snprintf(msg, nmsg, code == 3 ? "aborted (exit code 3)" : "exited with %lu", (unsigned long)code);
    }
    CloseHandle(pi.hProcess);
    DeleteFileA(file);
    return status;
}

static LONG WINAPI hxtest__crashed(EXCEPTION_POINTERS *e) {   /* end with the crash's code, no debugger */
    fflush(stdout); fflush(stderr);
    TerminateProcess(GetCurrentProcess(), (UINT)e->ExceptionRecord->ExceptionCode);
    return EXCEPTION_EXECUTE_HANDLER;
}

static int hxtest__child(int i) {                     /* --hxtest-one i: the test, in this process */
    const char *file = getenv("HXTEST__MSG");
    if (file) hxtest__msgfd = _open(file, _O_WRONLY | _O_BINARY | _O_TRUNC);
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);   /* a crash ends it, without a dialog */
    SetUnhandledExceptionFilter(hxtest__crashed);
    hxtest__all[i].fn();
    fflush(stdout); fflush(stderr);
    return hxtest__failed ? 1 : 0;
}
#else
static const char *hxtest__one(int i, unsigned timeout, char *msg, size_t nmsg) {
    int fd[2];
    msg[0] = 0;
    if (pipe(fd)) { snprintf(msg, nmsg, "hxtest: pipe failed"); return "crash"; }
    fflush(stdout); fflush(stderr);
    pid_t pid = fork();
    if (pid == 0) {
        close(fd[0]);
        hxtest__msgfd = fd[1];
        signal(SIGALRM, SIG_DFL);
        alarm(timeout);
        hxtest__all[i].fn();
        fflush(stdout); fflush(stderr);
        _exit(hxtest__failed ? 1 : 0);
    }
    close(fd[1]);
    int st = 0;
    if (pid < 0 || waitpid(pid, &st, 0) < 0) { close(fd[0]); snprintf(msg, nmsg, "hxtest: fork failed"); return "crash"; }
    ssize_t n = read(fd[0], msg, nmsg - 1);
    close(fd[0]);
    msg[n > 0 ? n : 0] = 0;
    if (WIFSIGNALED(st)) {
        int sig = WTERMSIG(st);
        if (sig == SIGALRM) snprintf(msg, nmsg, "timed out after %u s", timeout);
        else snprintf(msg, nmsg, "killed by signal %d (%s)", sig, strsignal(sig));
        return "crash";
    }
    if (WEXITSTATUS(st) == HXTEST__SKIP_CODE) return "skip";
    return WEXITSTATUS(st) ? "fail" : "pass";
}
#endif

int main(int argc, char **argv) {
#ifdef _WIN32
    if (argc == 3 && !strcmp(argv[1], "--hxtest-one")) {
        int i = atoi(argv[2]);
        return i >= 0 && i < hxtest__n ? hxtest__child(i) : 2;
    }
#endif
    const char *filter = argc > 1 ? argv[1] : NULL;
    const char *out = getenv("HXTEST_OUT");
    const char *to = getenv("HXTEST_TIMEOUT");
    unsigned timeout = to && atoi(to) > 0 ? (unsigned)atoi(to) : 60;
    FILE *json = out ? fopen(out, "w") : NULL;
    int pass = 0, fail = 0, crash = 0, skip = 0;
    for (int i = 0; i < hxtest__n; i++) {
        hxtest__t *t = &hxtest__all[i];
        if (filter && !strstr(t->name, filter)) continue;
        char msg[1100];
        double t0 = hxtest__now_ms();
        const char *status = hxtest__one(i, timeout, msg, sizeof msg);
        double ms = hxtest__now_ms() - t0;
        if (status[0] == 'p') pass++;
        else if (status[0] == 'f') fail++;
        else if (status[0] == 'c') crash++;
        else skip++;
        printf("%-5s %s (%.1f ms)%s%s\n", status[0] == 'p' ? "PASS" : status[0] == 'f' ? "FAIL" : status[0] == 'c' ? "CRASH" : "SKIP",
               t->name, ms, *msg ? ": " : "", msg);
        if (json) {
            fputs("{\"test\":", json); hxtest__json_str(json, t->name);
            fputs(",\"file\":", json); hxtest__json_str(json, t->file);
            fprintf(json, ",\"line\":%d,\"status\":\"%s\",\"ms\":%.3f,\"message\":", t->line, status, ms);
            hxtest__json_str(json, msg);
            fputs("}\n", json);
            fflush(json);
        }
    }
    if (json) fclose(json);
    printf("%d passed, %d failed, %d crashed, %d skipped\n", pass, fail, crash, skip);
    return fail || crash ? 1 : 0;
}
#endif /* HXTEST_MAIN */
#endif /* HXTEST_H */
