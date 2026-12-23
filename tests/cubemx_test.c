// cubemx_test.c -- `hxide import cubemx`: reading CubeMX's CMake, and the project file it makes (hxide test)
#define _XOPEN_SOURCE 700
#define HXTESTS_IMPLEMENTATION
#define HXTESTS_SUITE "cubemx"
#include "hxtests.h"
#include "cubemx.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* a folder of files: name, text, name, text, ..., NULL */
static char *tree(const char *const *files) {
    char *d = px_tmpdir("hxide-cubemx");
    for (int i = 0; files[i]; i += 2) { char *f = xprintf("%s/%s", d, files[i]); write_file(f, files[i + 1], strlen(files[i + 1])); free(f); }
    return d;
}

static const char *TOOLCHAIN =
    "set(TOOLCHAIN_PREFIX arm-none-eabi-)\n"
    "set(CMAKE_C_COMPILER ${TOOLCHAIN_PREFIX}gcc)\n"
    "set(CMAKE_EXECUTABLE_SUFFIX_C \".elf\")\n"
    "set(TARGET_FLAGS \"-mcpu=cortex-m7 -mfpu=fpv5-d16 -mfloat-abi=hard \")\n"
    "set(CMAKE_C_FLAGS \"${CMAKE_C_FLAGS} ${TARGET_FLAGS}\")\n"
    "set(CMAKE_C_FLAGS \"${CMAKE_C_FLAGS} -Wall -fdata-sections -ffunction-sections\")\n"
    "set(CMAKE_C_FLAGS_DEBUG \"-O0 -g3\")\n"
    "set(CMAKE_C_FLAGS_RELEASE \"-Os -g0\")\n"
    "set(CMAKE_EXE_LINKER_FLAGS \"${TARGET_FLAGS}\")\n"
    "set(CMAKE_EXE_LINKER_FLAGS \"${CMAKE_EXE_LINKER_FLAGS} -T \\\"${CMAKE_SOURCE_DIR}/CHIP_FLASH.ld\\\"\")\n"
    "set(CMAKE_EXE_LINKER_FLAGS \"${CMAKE_EXE_LINKER_FLAGS} --specs=nano.specs --specs=nosys.specs\")\n"
    "set(CMAKE_EXE_LINKER_FLAGS \"${CMAKE_EXE_LINKER_FLAGS} -Wl,-Map=${CMAKE_PROJECT_NAME}.map -Wl,--gc-sections\")\n"
    "set(TOOLCHAIN_LINK_LIBRARIES \"m\")\n";

static const char *TOP =
    "cmake_minimum_required(VERSION 3.22)\n"
    "set(CMAKE_C_STANDARD 11)\n"
    "set(CMAKE_C_EXTENSIONS ON)\n"
    "if(NOT CMAKE_BUILD_TYPE)\n    set(CMAKE_BUILD_TYPE \"Debug\")\nendif()\n"
    "set(CMAKE_PROJECT_NAME blinky)\n"
    "project(${CMAKE_PROJECT_NAME})\n"
    "add_executable(${CMAKE_PROJECT_NAME})\n"
    "add_subdirectory(cmake/stm32cubemx)\n"
    "target_sources(${CMAKE_PROJECT_NAME} PRIVATE\n    # Add user sources here\n    App/extra.c\n)\n"
    "target_link_libraries(${CMAKE_PROJECT_NAME}\n    stm32cubemx\n)\n"
    "set_target_properties(${CMAKE_PROJECT_NAME} PROPERTIES LINKER_LANGUAGE C)\n";

static const char *MX =
    "set(MX_Defines_Syms\n\tUSE_HAL_DRIVER\n\tSTM32H743xx\n    $<$<CONFIG:Debug>:DEBUG>\n    $<$<CONFIG:Release>:FAST=1>\n)\n"
    "set(MX_Include_Dirs\n    ${CMAKE_CURRENT_SOURCE_DIR}/../../Core/Inc\n    ${CMAKE_CURRENT_SOURCE_DIR}/../../Drivers/HAL/Inc\n)\n"
    "set(MX_Application_Src\n    ${CMAKE_CURRENT_SOURCE_DIR}/../../Core/Src/main.c\n    ${CMAKE_CURRENT_SOURCE_DIR}/../../startup.s\n)\n"
    "set(STM32_Drivers_Src\n    ${CMAKE_CURRENT_SOURCE_DIR}/../../Drivers/HAL/Src/hal.c\n)\n"
    "list(APPEND STM32_Drivers_Src ${CMAKE_CURRENT_SOURCE_DIR}/../../Drivers/HAL/Src/hal_gpio.c)\n"
    "set(MX_LINK_LIBS STM32_Drivers ${TOOLCHAIN_LINK_LIBRARIES})\n"
    "add_library(stm32cubemx INTERFACE)\n"
    "target_include_directories(stm32cubemx INTERFACE ${MX_Include_Dirs})\n"
    "target_compile_definitions(stm32cubemx INTERFACE ${MX_Defines_Syms})\n"
    "add_library(STM32_Drivers OBJECT)\n"
    "target_sources(STM32_Drivers PRIVATE ${STM32_Drivers_Src})\n"
    "target_link_libraries(STM32_Drivers PUBLIC stm32cubemx)\n"
    "target_sources(${CMAKE_PROJECT_NAME} PRIVATE ${MX_Application_Src})\n"
    "target_link_libraries(${CMAKE_PROJECT_NAME} ${MX_LINK_LIBS})\n"
    "add_custom_command(TARGET ${CMAKE_PROJECT_NAME} POST_BUILD COMMAND objcopy)\n"
    "if((CMAKE_C_STANDARD EQUAL 90) OR (CMAKE_C_STANDARD EQUAL 99))\n    message(ERROR \"C11\")\nendif()\n";

static char *single(void) {
    const char *const files[] = {
        "CMakeLists.txt", TOP, "cmake/stm32cubemx/CMakeLists.txt", MX, "cmake/gcc-arm-none-eabi.cmake", TOOLCHAIN,
        "Core/Src/main.c", "int main(void) { return 0; }\n", "Core/Src/new_file.c", "", "Core/Inc/main.h", "",
        "startup.s", "", "App/extra.c", "",
        "Drivers/HAL/Src/hal.c", "", "Drivers/HAL/Src/hal_gpio.c", "", "Drivers/HAL/Src/hal_sai.c", "",
        "Drivers/HAL/Src/hal_msp_template.c", "", "Drivers/CMSIS/DSP/Source/add.c", "", "Drivers/HAL/Inc/hal.h", "",
        "build/Debug/junk.c", "", NULL };
    return tree(files);
}

/* s with every from made to (malloc'd) */
static char *repl(const char *s, const char *from, const char *to) {
    buf o = { 0 };
    size_t n = strlen(from);
    for (const char *c = s; *c;) {
        if (!strncmp(c, from, n)) { buf_adds(&o, to); c += n; }
        else buf_add(&o, c++, 1);
    }
    return o.s ? o.s : xstrdup("");
}

static int has_line(const char *text, const char *start) {
    for (const char *l = text; l; l = strchr(l, '\n') ? strchr(l, '\n') + 1 : NULL)
        if (!strncmp(l, start, strlen(start))) return 1;
    return 0;
}

HXTEST(single_core_project_with_clang) {
    char *d = single();
    char *name = NULL, err[512];
    strv targets = { 0 }, notes = { 0 };
    char *t = cubemx_generate(d, CUBEMX_CLANG, &name, &targets, &notes, err, sizeof err);
    HXREQUIRE(t != NULL);
    HXCHECK_EQ_STR(name, "blinky");
    HXREQUIRE_EQ_INT(targets.n, 1);
    HXCHECK_EQ_STR(targets.v[0], "cm7");                                   // named after its core
    HXCHECK(has_line(t, "cc      = clang "));
    HXCHECK(has_line(t, "std.c   = gnu11 "));
    HXCHECK(strstr(t, "cflags  = --target=arm-none-eabi -mcpu=cortex-m7 -mfpu=fpv5-d16 -mfloat-abi=hard -Wall") != NULL);
    HXCHECK(strstr(t, "-T CHIP_FLASH.ld") != NULL);                         // relative to the project
    HXCHECK(strstr(t, "--specs") == NULL);                                  // GCC's: the runtimes are newlib-nano
    HXCHECK(strstr(t, "-Wl,-Map=build/blinky.map") != NULL);
    HXCHECK(has_line(t, "libs    = nosys m ") || has_line(t, "libs    = m nosys "));
    HXCHECK(has_line(t, "defines = USE_HAL_DRIVER STM32H743xx "));
    HXCHECK(strstr(t, "[debug]\ncflags  = -O0 -g3") != NULL);
    HXCHECK(strstr(t, "defines = DEBUG ") != NULL);                         // $<$<CONFIG:Debug>:DEBUG>
    HXCHECK(strstr(t, "defines = FAST=1 ") != NULL);
    HXCHECK(has_line(t, "incdir  = Core/Inc "));
    HXCHECK(has_line(t, "name    = blinky.elf "));
    // startup.s is at the top, so the whole folder, narrowed: what CubeMX doesn't use is excluded
    HXCHECK(!has_line(t, "folder"));
    HXCHECK(strstr(t, "exclude = Drivers/CMSIS/ ") != NULL);                // a whole unused folder
    HXCHECK(strstr(t, "exclude = Drivers/HAL/Src/hal_sai.c ") != NULL);
    HXCHECK(strstr(t, "exclude = Drivers/HAL/Src/hal_msp_template.c ") != NULL);
    HXCHECK(strstr(t, "new_file.c") == NULL);                               // a file of yours in Core/Src builds
    HXCHECK(strstr(t, "junk.c") == NULL);                                   // build/ isn't sources
    HXCHECK(strstr(t, "App/extra.c") == NULL);                              // nor excluded: the top CMakeLists' own
    // what didn't carry over is said
    int custom = 0;
    for (int i = 0; i < notes.n; i++) custom |= strstr(notes.v[i], "add_custom_command") != NULL;
    HXCHECK(custom);
    free(t); free(name); sv_free(&targets); sv_free(&notes);
    remove_tree(d); free(d);
}

HXTEST(gcc_keeps_the_toolchain_files_compiler) {
    char *d = single();
    char *name = NULL, err[512];
    strv targets = { 0 }, notes = { 0 };
    char *t = cubemx_generate(d, CUBEMX_GCC, &name, &targets, &notes, err, sizeof err);
    HXREQUIRE(t != NULL);
    HXCHECK(has_line(t, "cc      = arm-none-eabi-gcc "));
    HXCHECK(strstr(t, "--target") == NULL);
    HXCHECK(strstr(t, "--specs=nano.specs") != NULL);
    free(t); free(name); sv_free(&targets); sv_free(&notes);
    remove_tree(d); free(d);
}

HXTEST(dual_core_a_target_per_core) {
    const char *core_top =
        "set(CMAKE_C_STANDARD 11)\nset(CMAKE_PROJECT_NAME h745_@)\nproject(${CMAKE_PROJECT_NAME})\n"
        "add_executable(${CMAKE_PROJECT_NAME})\nadd_subdirectory(cmake/stm32cubemx)\n"
        "target_link_libraries(${CMAKE_PROJECT_NAME} stm32cubemx)\n";
    const char *core_mx =
        "set(MX_Defines_Syms CORE_@ STM32H745xx)\n"
        "add_library(stm32cubemx INTERFACE)\n"
        "target_compile_definitions(stm32cubemx INTERFACE ${MX_Defines_Syms})\n"
        "target_include_directories(stm32cubemx INTERFACE ${CMAKE_CURRENT_SOURCE_DIR}/../../Core/Inc ${CMAKE_CURRENT_SOURCE_DIR}/../../../Drivers/Inc)\n"
        "target_sources(${CMAKE_PROJECT_NAME} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../../Core/Src/main.c ${CMAKE_CURRENT_SOURCE_DIR}/../../../Drivers/Src/hal.c ${CMAKE_CURRENT_SOURCE_DIR}/../../../Common/boot.c)\n";
    char *a7 = repl(core_top, "@", "CM7"), *b7 = repl(core_mx, "@", "CM7");
    char *a4 = repl(core_top, "@", "CM4"), *b4 = repl(core_mx, "@", "CM4");
    char *tc4 = repl(TOOLCHAIN, "-mcpu=cortex-m7 -mfpu=fpv5-d16", "-mcpu=cortex-m4 -mfpu=fpv4-sp-d16");
    const char *const files[] = {
        "CM7/CMakeLists.txt", a7, "CM7/cmake/stm32cubemx/CMakeLists.txt", b7, "CM7/cmake/gcc-arm-none-eabi.cmake", TOOLCHAIN,
        "CM4/CMakeLists.txt", a4, "CM4/cmake/stm32cubemx/CMakeLists.txt", b4, "CM4/cmake/gcc-arm-none-eabi.cmake", tc4,
        "CM7/Core/Src/main.c", "", "CM4/Core/Src/main.c", "", "Drivers/Src/hal.c", "", "Common/boot.c", "",
        "h745.ioc", "", NULL };
    char *d = tree(files);
    char *name = NULL, err[512];
    strv targets = { 0 }, notes = { 0 };
    char *t = cubemx_generate(d, CUBEMX_CLANG, &name, &targets, &notes, err, sizeof err);
    HXREQUIRE(t != NULL);
    HXCHECK_EQ_STR(name, "h745");                                          // from the .ioc: no top CMakeLists
    HXREQUIRE_EQ_INT(targets.n, 2);
    HXCHECK_EQ_STR(targets.v[0], "cm7");                                   // the main core first
    HXCHECK_EQ_STR(targets.v[1], "cm4");
    HXCHECK(has_line(t, "defines = STM32H745xx "));                         // shared: at the top
    const char *t7 = strstr(t, "[target cm7]"), *t4 = strstr(t, "[target cm4]");
    HXREQUIRE(t7 && t4 && t7 < t4);
    HXCHECK(strstr(t7, "defines = CORE_CM7 ") != NULL && strstr(t7, "defines = CORE_CM7 ") < t4);
    HXCHECK(strstr(t4, "defines = CORE_CM4 ") != NULL);
    HXCHECK(strstr(t4, "-mcpu=cortex-m4 -mfpu=fpv4-sp-d16") != NULL);
    HXCHECK(strstr(t7, "folder  = CM7 Common Drivers ") != NULL);
    HXCHECK(strstr(t4, "folder  = CM4 Common Drivers ") != NULL);
    HXCHECK(strstr(t7, "-T CM7/CHIP_FLASH.ld") != NULL);                    // each core's own
    HXCHECK(strstr(t7, "incdir  = CM7/Core/Inc ") != NULL);
    HXCHECK(has_line(t, "incdir  = Drivers/Inc "));
    HXCHECK(strstr(t7, "name    = h745_CM7.elf ") != NULL);
    free(t); free(name); sv_free(&targets); sv_free(&notes);
    free(a7); free(b7); free(a4); free(b4); free(tc4);
    remove_tree(d); free(d);
}

HXTEST(cmake_scopes_conditions_and_notes) {
    const char *top =
        "set(X outer)\n"
        "set(CMAKE_PROJECT_NAME app)\nproject(app)\n"
        "add_executable(app main.c)\n"
        "add_subdirectory(sub)\n"
        "target_compile_definitions(app PRIVATE AFTER_SUB=${X})\n"      // sub's set() doesn't leak out
        "if(DEFINED NOPE OR X STREQUAL \"outer\")\n  target_compile_definitions(app PRIVATE TAKEN)\n"
        "elseif(1)\n  target_compile_definitions(app PRIVATE NOT_TAKEN)\nendif()\n"
        "if(SOME_THING MATCHES \"x\")\n  target_compile_definitions(app PRIVATE MATCHED)\nendif()\n"
        "frobnicate(app)\n"
        "target_compile_options(app PRIVATE $<$<COMPILE_LANGUAGE:CXX>:-fno-rtti> $<$<CONFIG:Release>:-flto> $<TARGET_FILE:app>)\n";
    const char *sub = "set(X inner)\ntarget_compile_definitions(app PRIVATE IN_SUB=${X})\ntarget_sources(app PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/s.c)\n";
    const char *const files[] = { "CMakeLists.txt", top, "sub/CMakeLists.txt", sub, "main.c", "", "sub/s.c", "", "sub/old.c", "", NULL };
    char *d = tree(files);
    char *name = NULL, err[512];
    strv targets = { 0 }, notes = { 0 };
    char *t = cubemx_generate(d, CUBEMX_CLANG, &name, &targets, &notes, err, sizeof err);
    HXREQUIRE(t != NULL);
    HXCHECK(strstr(t, "IN_SUB=inner") != NULL);
    HXCHECK(strstr(t, "AFTER_SUB=outer") != NULL);
    HXCHECK(strstr(t, "TAKEN") != NULL && strstr(t, "NOT_TAKEN") == NULL);
    HXCHECK(strstr(t, "MATCHED") == NULL);                                   // not understood: false, and said
    HXCHECK(strstr(t, "cxxflags") == NULL || strstr(t, "-fno-rtti") != NULL);
    HXCHECK(strstr(t, "[release]\ncflags  = -flto") != NULL);
    HXCHECK(strstr(t, "old.c") == NULL);                                    // beside the program's own s.c: yours
    HXCHECK_EQ_STR(targets.v[0], "app");                                    // no -mcpu: the program's own name
    int matches = 0, unknown = 0, genex = 0;
    for (int i = 0; i < notes.n; i++) {
        matches |= strstr(notes.v[i], "CMakeLists.txt:12: if(SOME_THING MATCHES x): not understood") != NULL;
        unknown |= strstr(notes.v[i], "frobnicate() isn't read") != NULL;
        genex |= strstr(notes.v[i], "$<TARGET_FILE:app>") != NULL;
    }
    HXCHECK(matches); HXCHECK(unknown); HXCHECK(genex);
    free(t); free(name); sv_free(&targets); sv_free(&notes);
    remove_tree(d); free(d);
}

HXTEST(not_a_cmake_project) {
    const char *const files[] = { "main.c", "", NULL };
    char *d = tree(files);
    char *name = NULL, err[512];
    strv targets = { 0 }, notes = { 0 };
    HXCHECK(cubemx_generate(d, CUBEMX_CLANG, &name, &targets, &notes, err, sizeof err) == NULL);
    HXCHECK(strstr(err, "Toolchain/IDE: CMake") != NULL);
    sv_free(&targets); sv_free(&notes);
    remove_tree(d); free(d);
}

HXTEST(merge_keeps_your_lines) {
    const char *old =
        "# my project\n"
        "name    = app  # cubemx\n"
        "cflags  = -Wall  # cubemx\n"
        "cflags  = -Wextra\n"
        "\n"
        "[debug]\n"
        "cflags  = -O0  # cubemx\n"
        "\n"
        "[target cm7]\n"
        "# mine\n"
        "defines = MINE\n"
        "name    = app.elf  # cubemx\n"
        "\n"
        "[target gone]\n"
        "name    = gone.elf  # cubemx\n"
        "defines = KEPT\n";
    const char *gen =
        "name    = app  # cubemx\n"
        "cflags  = -Wall -Wshadow  # cubemx\n"
        "\n[debug]\ncflags  = -O0 -g3  # cubemx\n"
        "\n[target cm7]\nname    = app.elf  # cubemx\nexclude = x.c  # cubemx\n"
        "\n[target cm4]\nname    = app4.elf  # cubemx\n";
    char *m = cubemx_merge(old, gen);
    HXCHECK(strstr(m, "# my project\nname    = app  # cubemx\ncflags  = -Wall -Wshadow  # cubemx\ncflags  = -Wextra\n") != NULL);
    HXCHECK(strstr(m, "[debug]\ncflags  = -O0 -g3  # cubemx\n") != NULL);
    HXCHECK(strstr(m, "[target cm7]\n# mine\ndefines = MINE\nname    = app.elf  # cubemx\nexclude = x.c  # cubemx\n") != NULL);
    HXCHECK(strstr(m, "[target gone]\ndefines = KEPT\n") != NULL);          // its marked lines go, yours stay
    HXCHECK(strstr(m, "gone.elf") == NULL);
    HXCHECK(strstr(m, "\n\n[target cm4]\nname    = app4.elf  # cubemx\n") != NULL);   // a new section, at the end
    char *again = cubemx_merge(m, gen);
    HXCHECK_EQ_STR(again, m);                                               // nothing changed: nothing moves
    free(m); free(again);
}

HXTESTS_MAIN()
