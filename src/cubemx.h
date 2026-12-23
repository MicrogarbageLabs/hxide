/* cubemx.h -- `hxide import cubemx`: a project file from the CMake project STM32CubeMX generates
 * (Project Manager > Toolchain/IDE: CMake). After the import hxide builds it itself; CMake isn't run.
 *
 * It reads the CMakeLists.txt files and the toolchain file with a small reader of the commands
 * CubeMX's files use (set, list, project, include, add_subdirectory, add_executable, add_library,
 * target_*, a simple if), not a CMake. Each add_executable is one program, and becomes one [target],
 * named after its core (cm7, cm4: from -mcpu=cortex-mN), so a dual-core part gets one per core.
 * Sources become folder = lines and exclude = what CubeMX doesn't use, so a file added to a folder
 * builds with no import. By default the compiler is clang (hxide's release has one, with Cortex-M
 * runtimes): --target=arm-none-eabi with CubeMX's own -mcpu, -mfpu and -mfloat-abi. CUBEMX_GCC keeps
 * the toolchain file's arm-none-eabi-gcc.
 *
 * The lines it writes end in "# cubemx". Importing again replaces those and keeps every other line,
 * so settings of your own go on lines without it. What it can't carry over is said in the notes. */
#ifndef HXIDE_CUBEMX_H
#define HXIDE_CUBEMX_H

#include "util.h"

enum { CUBEMX_CLANG, CUBEMX_GCC };

typedef struct {
    char *file;       /* the .hxproj written, absolute */
    int   created;    /* 1: a new file; 0: an existing one updated */
    strv  targets;    /* one per program, the default first */
    strv  notes;      /* what didn't carry over, or was changed, and why: one line each */
} cubemx_result;

/* dir: the CubeMX project (where its CMakeLists.txt is). 0 ok; else err says why and nothing is written. */
int  cubemx_import(const char *dir, int compiler, cubemx_result *r, char *err, size_t nerr);
void cubemx_result_free(cubemx_result *r);

/* The parts, for the tests. cubemx_generate: the project file's text for dir (malloc'd), with what it
   names in targets and notes, and the name the file takes in *name; NULL with err if it can't.
   cubemx_merge: old_text with its "# cubemx" lines replaced by gen's, section by section. */
char *cubemx_generate(const char *dir, int compiler, char **name, strv *targets, strv *notes, char *err, size_t nerr);
char *cubemx_merge(const char *old_text, const char *gen);

#endif
