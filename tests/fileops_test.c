// fileops_test.c -- making files and folders, and the trash (in a trash of the test's own)
#define _XOPEN_SOURCE 700
#define _DEFAULT_SOURCE
#include "hxtest.h"
#include "fileops.h"
#include "util.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static char *tmp(void) {
    char t[] = "/tmp/hxide-fs-XXXXXX";
    char *d = mkdtemp(t);
    return d ? xstrdup(d) : NULL;
}

static int exists(const char *p) { struct stat st; return !lstat(p, &st); }

TEST(makes_files_and_folders) {
    char *d = tmp();
    REQUIRE(d);
    char err[512];
    char *f = xprintf("%s/src/deep/x.c", d), *g = xprintf("%s/one/two/", d);
    CHECK(fs_make_file(f, err, sizeof err) == 0);             /* its folders too */
    CHECK(exists(f));
    CHECK(fs_make_file(f, err, sizeof err) != 0);             /* not twice */
    CHECK(strstr(err, "already there") != NULL);
    CHECK(fs_make_dir(g, err, sizeof err) == 0);
    CHECK(is_dir(g));
    CHECK(fs_make_dir(g, err, sizeof err) != 0);
    char *rm = xprintf("rm -rf '%s'", d);
    CHECK(system(rm) == 0);
    free(rm); free(f); free(g); free(d);
}

TEST(trashes_files_and_whole_folders) {
    char *d = tmp();
    REQUIRE(d);
    char *data = xprintf("%s/data", d);
    setenv("XDG_DATA_HOME", data, 1);                         /* this test's own trash, on the same drive */
    char *trash = xprintf("%s/Trash", data);
    char *t2 = fs_trash_dir();
    CHECK_STR(t2, trash);
    free(t2);

    char err[512], *where = NULL;
    char *dir = xprintf("%s/proj/lib", d), *f1 = xprintf("%s/proj/lib/a b.c", d), *f2 = xprintf("%s/proj/lib/sub/c.h", d);
    REQUIRE(write_file(f1, "one", 3) == 0);
    REQUIRE(write_file(f2, "two", 3) == 0);

    /* a folder, with everything in it */
    CHECK(fs_trash(dir, &where, err, sizeof err) == 0);
    CHECK(!exists(dir));
    char *want = xprintf("%s/files/lib", trash);
    CHECK_STR(where, want);
    char *moved = xprintf("%s/files/lib/sub/c.h", trash);
    char *text = read_file(moved, NULL);
    CHECK_STR(text, "two");
    free(text);
    char *info = xprintf("%s/info/lib.trashinfo", trash);
    text = read_file(info, NULL);
    REQUIRE(text);
    char *path_line = xprintf("Path=%s/proj/lib\n", d);
    CHECK(starts_with(text, "[Trash Info]\n"));
    CHECK(strstr(text, path_line) != NULL);
    CHECK(strstr(text, "DeletionDate=20") != NULL);
    free(text);
    free(where);

    /* the same name again: a name of its own; a space is escaped in Path= */
    REQUIRE(write_file(f1, "again", 5) == 0);
    CHECK(fs_trash(dir, &where, err, sizeof err) == 0);
    char *want2 = xprintf("%s/files/lib.2", trash);
    CHECK_STR(where, want2);
    free(where);
    REQUIRE(write_file(f1, "file", 4) == 0);
    CHECK(fs_trash(f1, &where, err, sizeof err) == 0);
    char *info2 = xprintf("%s/info/a b.c.trashinfo", trash);
    text = read_file(info2, NULL);
    REQUIRE(text);
    CHECK(strstr(text, "/proj/lib/a%20b.c\n") != NULL);
    free(text);
    free(where);

    /* what isn't there, the root, and the trash itself: no */
    CHECK(fs_trash(f1, NULL, err, sizeof err) != 0);
    CHECK(strstr(err, "isn't there") != NULL);
    CHECK(fs_trash("/", NULL, err, sizeof err) != 0);
    CHECK(fs_trash(moved, NULL, err, sizeof err) != 0);
    CHECK(exists(moved));

    char *rm = xprintf("rm -rf '%s'", d);
    CHECK(system(rm) == 0);
    free(rm); free(dir); free(f1); free(f2); free(want); free(want2); free(moved); free(info); free(info2);
    free(path_line); free(trash); free(data); free(d);
}
