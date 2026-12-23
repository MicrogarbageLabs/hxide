#!/bin/sh
# make-tree.sh DIR single|dual -- a project laid out as STM32CubeMX's CMake output, for run.sh and the
# unit tests: the CMake files in CubeMX's own form (cmake/stm32cubemx/CMakeLists.txt with its MX_ lists,
# the gcc-arm-none-eabi toolchain file, CMakePresets.json), and small C files in place of ST's.
# dual: an H745's two cores, CM7/ and CM4/, each a CMake project of its own, sharing Drivers/ and Common/.
set -eu
D=$1; KIND=$2
mkdir -p "$D"
src() {   # src FILE [BODY]: a C file that compiles
    mkdir -p "$(dirname "$D/$1")"
    printf '/* %s */\n%s\n' "$1" "${2:-int $(basename "$1" | tr -c 'a-zA-Z0-9\n' _ | sed 's/_c$//; s/_s$//')_x;}" > "$D/$1"
}
syscalls() {   # what CubeMX's syscalls.c and sysmem.c give newlib
    src "$1/syscalls.c" '#include <sys/stat.h>
void _exit(int status) { (void)status; for (;;) {} }
int _close(int f) { (void)f; return -1; }
int _fstat(int f, struct stat *st) { (void)f; st->st_mode = S_IFCHR; return 0; }
int _isatty(int f) { (void)f; return 1; }
int _lseek(int f, int p, int d) { (void)f; (void)p; (void)d; return 0; }
int _read(int f, char *p, int n) { (void)f; (void)p; (void)n; return 0; }
int _write(int f, char *p, int n) { (void)f; (void)p; return n; }
int _kill(int pid, int sig) { (void)pid; (void)sig; return -1; }
int _getpid(void) { return 1; }'
    src "$1/sysmem.c" 'extern char end;
void *_sbrk(int incr) { static char *heap; if (!heap) heap = &end; char *p = heap; heap += incr; return p; }'
}
hal() {   # the HAL, as CubeMX copies it: every module, used or not, and the templates
    for m in hal hal_cortex hal_gpio hal_rcc hal_rcc_ex hal_pwr hal_pwr_ex hal_hsem hal_dma hal_sai; do src "Drivers/STM32H7xx_HAL_Driver/Src/stm32h7xx_$m.c"; done
    src Drivers/STM32H7xx_HAL_Driver/Src/stm32h7xx_hal_msp_template.c
    mkdir -p "$D/Drivers/STM32H7xx_HAL_Driver/Inc" "$D/Drivers/CMSIS/Include" "$D/Drivers/CMSIS/Device/ST/STM32H7xx/Include"
    printf '#define HAL_OK 0\n' > "$D/Drivers/STM32H7xx_HAL_Driver/Inc/stm32h7xx_hal.h"
    src Drivers/CMSIS/DSP/Source/BasicMathFunctions/arm_add_f32.c
    src Drivers/CMSIS/Device/ST/STM32H7xx/Source/Templates/system_stm32h7xx.c
}
toolchain() {   # toolchain FILE CPU FPU LDSCRIPT-DIR LDSCRIPT
    mkdir -p "$(dirname "$1")"
    cat > "$1" <<T
set(CMAKE_SYSTEM_NAME               Generic)
set(CMAKE_SYSTEM_PROCESSOR          arm)

set(CMAKE_C_COMPILER_ID GNU)
set(CMAKE_CXX_COMPILER_ID GNU)

# Some default GCC settings
# arm-none-eabi- must be part of path environment
set(TOOLCHAIN_PREFIX                arm-none-eabi-)

set(CMAKE_C_COMPILER                \${TOOLCHAIN_PREFIX}gcc)
set(CMAKE_ASM_COMPILER              \${CMAKE_C_COMPILER})
set(CMAKE_CXX_COMPILER              \${TOOLCHAIN_PREFIX}g++)
set(CMAKE_LINKER                    \${TOOLCHAIN_PREFIX}g++)
set(CMAKE_OBJCOPY                   \${TOOLCHAIN_PREFIX}objcopy)
set(CMAKE_SIZE                      \${TOOLCHAIN_PREFIX}size)

set(CMAKE_EXECUTABLE_SUFFIX_ASM     ".elf")
set(CMAKE_EXECUTABLE_SUFFIX_C       ".elf")
set(CMAKE_EXECUTABLE_SUFFIX_CXX     ".elf")

set(CMAKE_TRY_COMPILE_TARGET_TYPE STATIC_LIBRARY)

# MCU specific flags
set(TARGET_FLAGS "-mcpu=$2 -mfpu=$3 -mfloat-abi=hard ")

set(CMAKE_C_FLAGS "\${CMAKE_C_FLAGS} \${TARGET_FLAGS}")
set(CMAKE_ASM_FLAGS "\${CMAKE_C_FLAGS} -x assembler-with-cpp -MMD -MP")
set(CMAKE_C_FLAGS "\${CMAKE_C_FLAGS} -Wall -fdata-sections -ffunction-sections")

set(CMAKE_C_FLAGS_DEBUG "-O0 -g3")
set(CMAKE_C_FLAGS_RELEASE "-Os -g0")
set(CMAKE_CXX_FLAGS_DEBUG "-O0 -g3")
set(CMAKE_CXX_FLAGS_RELEASE "-Os -g0")

set(CMAKE_CXX_FLAGS "\${CMAKE_C_FLAGS} -fno-rtti -fno-exceptions -fno-threadsafe-statics")

set(CMAKE_EXE_LINKER_FLAGS "\${TARGET_FLAGS}")
set(CMAKE_EXE_LINKER_FLAGS "\${CMAKE_EXE_LINKER_FLAGS} -T \\"\${CMAKE_SOURCE_DIR}/$4$5\\"")
set(CMAKE_EXE_LINKER_FLAGS "\${CMAKE_EXE_LINKER_FLAGS} --specs=nano.specs")
set(CMAKE_EXE_LINKER_FLAGS "\${CMAKE_EXE_LINKER_FLAGS} -Wl,-Map=\${CMAKE_PROJECT_NAME}.map -Wl,--gc-sections")
set(CMAKE_EXE_LINKER_FLAGS "\${CMAKE_EXE_LINKER_FLAGS} -Wl,--print-memory-usage")
set(TOOLCHAIN_LINK_LIBRARIES "m")
T
}
presets() {
    cat > "$1/CMakePresets.json" <<'P'
{
    "version": 3,
    "configurePresets": [
        { "name": "default", "hidden": true, "generator": "Ninja", "binaryDir": "${sourceDir}/build/${presetName}",
          "toolchainFile": "${sourceDir}/cmake/gcc-arm-none-eabi.cmake", "cacheVariables": { } },
        { "name": "Debug", "inherits": "default", "cacheVariables": { "CMAKE_BUILD_TYPE": "Debug" } },
        { "name": "Release", "inherits": "default", "cacheVariables": { "CMAKE_BUILD_TYPE": "Release" } }
    ]
}
P
}
top() {   # top DIR NAME EXTRA-SOURCES: the CMakeLists.txt CubeMX writes once
    cat > "$1/CMakeLists.txt" <<L
cmake_minimum_required(VERSION 3.22)

#
# This file is generated only once,
# and is not re-generated if converter is called multiple times.
#
# User is free to modify the file as much as necessary
#

# Setup compiler settings
set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS ON)


# Define the build type
if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE "Debug")
endif()

# Set the project name
set(CMAKE_PROJECT_NAME $2)

# Enable compile command to ease indexing with e.g. clangd
set(CMAKE_EXPORT_COMPILE_COMMANDS TRUE)

# Core project settings
project(\${CMAKE_PROJECT_NAME})
message("Build type: " \${CMAKE_BUILD_TYPE})

# Enable CMake support for ASM and C languages
enable_language(C ASM)

# Create an executable object type
add_executable(\${CMAKE_PROJECT_NAME})

# Add STM32CubeMX generated sources
add_subdirectory(cmake/stm32cubemx)

# Link directories setup
target_link_directories(\${CMAKE_PROJECT_NAME} PRIVATE
    # Add user defined library search paths
)

# Add sources to executable
target_sources(\${CMAKE_PROJECT_NAME} PRIVATE
    # Add user sources here
$3
)

# Add include paths
target_include_directories(\${CMAKE_PROJECT_NAME} PRIVATE
    # Add user defined include paths
)

# Add project symbols (macros)
target_compile_definitions(\${CMAKE_PROJECT_NAME} PRIVATE
    # Add user defined symbols
)

# Add linked libraries
target_link_libraries(\${CMAKE_PROJECT_NAME}
    stm32cubemx

    # Add user defined libraries
)
L
}
mx() {   # mx DIR UP CORE-DEFINE CHIP-DEFINE APP-SOURCES DRIVER-SOURCES INCLUDES: cmake/stm32cubemx/CMakeLists.txt
    mkdir -p "$1/cmake/stm32cubemx"
    cat > "$1/cmake/stm32cubemx/CMakeLists.txt" <<M
cmake_minimum_required(VERSION 3.22)
# Enable CMake support for ASM and C languages
enable_language(C ASM)
# STM32CubeMX generated symbols (macros)
set(MX_Defines_Syms 
	USE_PWR_LDO_SUPPLY 
	$3
	USE_HAL_DRIVER 
	$4
    \$<\$<CONFIG:Debug>:DEBUG>
)

# STM32CubeMX generated include paths
set(MX_Include_Dirs
$7
)

# STM32CubeMX generated application sources
set(MX_Application_Src
$5
)

# STM32 HAL/LL Drivers
set(STM32_Drivers_Src
$6
)

# Drivers Midllewares



# Link directories setup
set(MX_LINK_DIRS

)
# Project static libraries
set(MX_LINK_LIBS 
    STM32_Drivers
    \${TOOLCHAIN_LINK_LIBRARIES}
    
)
# Interface library for includes and symbols
add_library(stm32cubemx INTERFACE)
target_include_directories(stm32cubemx INTERFACE \${MX_Include_Dirs})
target_compile_definitions(stm32cubemx INTERFACE \${MX_Defines_Syms})

# Create STM32_Drivers static library
add_library(STM32_Drivers OBJECT)
target_sources(STM32_Drivers PRIVATE \${STM32_Drivers_Src})
target_link_libraries(STM32_Drivers PUBLIC stm32cubemx)

# Add STM32CubeMX generated application sources to the project
target_sources(\${CMAKE_PROJECT_NAME} PRIVATE \${MX_Application_Src})

# Link directories setup
target_link_directories(\${CMAKE_PROJECT_NAME} PRIVATE \${MX_LINK_DIRS})

# Add libraries to the project
target_link_libraries(\${CMAKE_PROJECT_NAME} \${MX_LINK_LIBS})

# Add the map file to the list of files to be removed with 'clean' target
set_target_properties(\${CMAKE_PROJECT_NAME} PROPERTIES ADDITIONAL_CLEAN_FILES \${CMAKE_PROJECT_NAME}.map)

# Validate that STM32CubeMX code is compatible with C standard
if((CMAKE_C_STANDARD EQUAL 90) OR (CMAKE_C_STANDARD EQUAL 99))
    message(ERROR "Generated code requires C11 or higher")
endif()
M
}
P='${CMAKE_CURRENT_SOURCE_DIR}'
drv() {   # the driver list for a core: $1 is the path up to the top
    for m in hal_cortex hal_rcc hal_rcc_ex hal_gpio hal_hsem hal_dma hal_pwr hal_pwr_ex hal; do printf '    %s/%sDrivers/STM32H7xx_HAL_Driver/Src/stm32h7xx_%s.c\n' "$P" "$1" "$m"; done
}
incs() {  # $1 up, $2 the core's own Core/Inc
    printf '    %s/%s%s\n' "$P" "$1" "$2"
    for i in Drivers/STM32H7xx_HAL_Driver/Inc Drivers/STM32H7xx_HAL_Driver/Inc/Legacy Drivers/CMSIS/Device/ST/STM32H7xx/Include Drivers/CMSIS/Include; do printf '    %s/%s%s\n' "$P" "$1" "$i"; done
}
case $KIND in
single)
    hal
    src Core/Src/main.c '#include <stdio.h>
#include <stdlib.h>
int main(void) { char b[16]; snprintf(b, sizeof b, "%d", 42); void *p = malloc(8); free(p); return b[0]; }'
    for f in stm32h7xx_it stm32h7xx_hal_msp system_stm32h7xx; do src "Core/Src/$f.c"; done
    syscalls Core/Src
    src Core/Src/debug_fault.c
    mkdir -p "$D/Core/Inc"; printf '/* main.h */\n' > "$D/Core/Inc/main.h"
    printf '/* startup */\n.syntax unified\n.global Reset_Handler\n.text\n.thumb_func\nReset_Handler:\n  bl __libc_init_array\n  bl main\n  b .\n' > "$D/startup_stm32h743xx.s"
    printf 'ENTRY(Reset_Handler)\nMEMORY { FLASH (rx) : ORIGIN = 0x08000000, LENGTH = 2M  RAM (rwx) : ORIGIN = 0x24000000, LENGTH = 512K }\nSECTIONS { .text : { KEEP(*(.isr_vector)) *(.text*) *(.rodata*) } > FLASH  .data : { *(.data*) } > RAM AT > FLASH  .bss : { __bss_start__ = .; *(.bss*) *(COMMON) __bss_end__ = .; } > RAM  end = .; }\n' > "$D/STM32H743XX_FLASH.ld"
    printf 'Mcu.Name=STM32H743ZITx\n' > "$D/h743.ioc"
    toolchain "$D/cmake/gcc-arm-none-eabi.cmake" cortex-m7 fpv5-d16 "" STM32H743XX_FLASH.ld
    presets "$D"
    top "$D" h743 '    Core/Src/debug_fault.c'
    app=$(for f in main stm32h7xx_it stm32h7xx_hal_msp sysmem syscalls; do printf '    %s/../../Core/Src/%s.c\n' "$P" "$f"; done; printf '    %s/../../startup_stm32h743xx.s\n' "$P")
    mx "$D" ../../ "" STM32H743xx "$app" "$(printf '    %s/../../Core/Src/system_stm32h7xx.c\n' "$P"; drv ../../)" "$(incs ../../ Core/Inc)"
    ;;
dual)
    hal
    src Common/Src/system_stm32h7xx_dualcore_boot_cm4_cm7.c
    for c in CM7 CM4; do
        src $c/Core/Src/main.c '#include <stdio.h>
int main(void) { char b[16]; snprintf(b, sizeof b, "%d", 42); return b[0]; }'
        for f in stm32h7xx_it stm32h7xx_hal_msp; do src "$c/Core/Src/$f.c"; done
        syscalls "$c/Core/Src"
        mkdir -p "$D/$c/Core/Inc"; printf '/* main.h */\n' > "$D/$c/Core/Inc/main.h"
        mkdir -p "$D/$c/Core/Startup"
        printf '/* startup */\n.syntax unified\n.global Reset_Handler\n.text\n.thumb_func\nReset_Handler:\n  bl __libc_init_array\n  bl main\n  b .\n' > "$D/$c/Core/Startup/startup_stm32h745zitx.s"
        lc=$(echo $c | tr C c)
        ram=0x24000000; flash=0x08000000; [ $c = CM4 ] && { ram=0x10000000; flash=0x08100000; }
        printf 'ENTRY(Reset_Handler)\nMEMORY { FLASH (rx) : ORIGIN = %s, LENGTH = 1M  RAM (rwx) : ORIGIN = %s, LENGTH = 288K }\nSECTIONS { .text : { KEEP(*(.isr_vector)) *(.text*) *(.rodata*) } > FLASH  .data : { *(.data*) } > RAM AT > FLASH  .bss : { __bss_start__ = .; *(.bss*) *(COMMON) __bss_end__ = .; } > RAM  end = .; }\n' $flash $ram > "$D/$c/STM32H745ZITX_FLASH.ld"
        if [ $c = CM7 ]; then cpu=cortex-m7; fpu=fpv5-d16; else cpu=cortex-m4; fpu=fpv4-sp-d16; fi
        toolchain "$D/$c/cmake/gcc-arm-none-eabi.cmake" $cpu $fpu "" STM32H745ZITX_FLASH.ld
        presets "$D/$c"
        top "$D/$c" "h745_$c" ''
        app=$(for f in main stm32h7xx_it stm32h7xx_hal_msp sysmem syscalls; do printf '    %s/../../Core/Src/%s.c\n' "$P" "$f"; done; printf '    %s/../../Core/Startup/startup_stm32h745zitx.s\n' "$P")
        mx "$D/$c" ../../ CORE_$c STM32H745xx "$app" "$(printf '    %s/../../../Common/Src/system_stm32h7xx_dualcore_boot_cm4_cm7.c\n' "$P"; drv ../../../)" "$(incs ../../ Core/Inc | sed 's|/\.\./\.\./Drivers|/../../../Drivers|')"
    done
    printf 'Mcu.Name=STM32H745ZITx\n' > "$D/h745.ioc"
    ;;
esac
