set(CMAKE_SYSTEM_NAME               Generic)
set(CMAKE_SYSTEM_PROCESSOR          arm)

set(CMAKE_C_COMPILER_ID GNU)
set(CMAKE_CXX_COMPILER_ID GNU)

# Toolchain location. The default is the local Arm GNU toolchain; pass
# -DTOOLCHAIN_PREFIX=/path/to/arm-none-eabi- to use another one, or
# -DTOOLCHAIN_PREFIX= to fall back to the HINTS/PATH search below.
# NOTE: set(TOOLCHAIN_PREFIX ... CACHE ...) is required. A plain set() here
# would override the -DTOOLCHAIN_PREFIX= value from the command line.
set(TOOLCHAIN_PREFIX "D:/software/toolchain/arm-gnu-toolchain-15.2.rel1-mingw-w64-i686-arm-none-eabi/bin/arm-none-eabi-" CACHE STRING "Prefix of the arm-none-eabi toolchain binaries")

if(TOOLCHAIN_PREFIX)
    set(_ARM_GCC "${TOOLCHAIN_PREFIX}gcc")
    set(_ARM_GXX "${TOOLCHAIN_PREFIX}g++")
    set(_ARM_OBJCOPY "${TOOLCHAIN_PREFIX}objcopy")
    set(_ARM_SIZE "${TOOLCHAIN_PREFIX}size")
    # The prefix contains no extension, so CMake cannot find the compiler on
    # Windows: arm-none-eabi-gcc.exe must be named explicitly.
    if(CMAKE_HOST_WIN32)
        string(APPEND _ARM_GCC ".exe")
        string(APPEND _ARM_GXX ".exe")
        string(APPEND _ARM_OBJCOPY ".exe")
        string(APPEND _ARM_SIZE ".exe")
    endif()
    if(NOT EXISTS "${_ARM_GCC}")
        message(STATUS "arm-none-eabi-gcc not found at ${_ARM_GCC}; searching the default locations instead")
        set(TOOLCHAIN_PREFIX "")
    endif()
endif()

if(NOT TOOLCHAIN_PREFIX)
    set(_ARM_HINTS
        "D:/software/toolchain/arm-gnu-toolchain-15.2.rel1-mingw-w64-i686-arm-none-eabi/bin"
        "D:/software/Code/msys64/mingw64/bin"
        "/Users/renletao/arm-gnu-toolchain-15.2.rel1-darwin-arm64-arm-none-eabi/bin"
    )
    find_program(_ARM_GCC NAMES arm-none-eabi-gcc HINTS ${_ARM_HINTS})
    find_program(_ARM_GXX NAMES arm-none-eabi-g++ HINTS ${_ARM_HINTS})
    find_program(_ARM_OBJCOPY NAMES arm-none-eabi-objcopy HINTS ${_ARM_HINTS})
    find_program(_ARM_SIZE NAMES arm-none-eabi-size HINTS ${_ARM_HINTS})
    if(NOT _ARM_GCC OR NOT _ARM_GXX)
        message(FATAL_ERROR "arm-none-eabi-gcc not found. Install the Arm GNU toolchain, add it to PATH, or configure with -DTOOLCHAIN_PREFIX=/path/to/arm-none-eabi-")
    endif()
endif()

set(CMAKE_C_COMPILER                "${_ARM_GCC}")
set(CMAKE_ASM_COMPILER              "${_ARM_GCC}")
set(CMAKE_CXX_COMPILER              "${_ARM_GXX}")
set(CMAKE_LINKER                    "${_ARM_GXX}")
set(CMAKE_OBJCOPY                   "${_ARM_OBJCOPY}")
set(CMAKE_SIZE                      "${_ARM_SIZE}")

set(CMAKE_EXECUTABLE_SUFFIX_ASM     ".elf")
set(CMAKE_EXECUTABLE_SUFFIX_C       ".elf")
set(CMAKE_EXECUTABLE_SUFFIX_CXX     ".elf")


set(CMAKE_EXECUTABLE_SUFFIX_ASM     ".elf")
set(CMAKE_EXECUTABLE_SUFFIX_C       ".elf")
set(CMAKE_EXECUTABLE_SUFFIX_CXX     ".elf")

set(CMAKE_TRY_COMPILE_TARGET_TYPE STATIC_LIBRARY)

# MCU specific flags
set(TARGET_FLAGS "-mcpu=cortex-m0plus ")

set(CMAKE_C_FLAGS "${CMAKE_C_FLAGS} ${TARGET_FLAGS}")
set(CMAKE_ASM_FLAGS "${CMAKE_C_FLAGS} -x assembler-with-cpp -MMD -MP")
set(CMAKE_C_FLAGS "${CMAKE_C_FLAGS} -Wall -fdata-sections -ffunction-sections -fstack-usage")

# The cyclomatic-complexity parameter must be defined for the Cyclomatic complexity feature in STM32CubeIDE to work.
# However, most GCC toolchains do not support this option, which causes a compilation error; for this reason, the feature is disabled by default.
# set(CMAKE_C_FLAGS "${CMAKE_C_FLAGS} -fcyclomatic-complexity")

set(CMAKE_C_FLAGS_DEBUG "-O0 -g3" CACHE STRING "C compiler flags for Debug builds." FORCE)
set(CMAKE_C_FLAGS_RELEASE "-O1 -g0" CACHE STRING "C compiler flags for Release builds." FORCE)
set(CMAKE_CXX_FLAGS_DEBUG "-O0 -g3" CACHE STRING "C++ compiler flags for Debug builds." FORCE)
set(CMAKE_CXX_FLAGS_RELEASE "-O1 -g0" CACHE STRING "C++ compiler flags for Release builds." FORCE)
set(CMAKE_ASM_FLAGS_RELEASE "-O1 -g0" CACHE STRING "ASM compiler flags for Release builds." FORCE)

set(CMAKE_CXX_FLAGS "${CMAKE_C_FLAGS} -fno-rtti -fno-exceptions -fno-threadsafe-statics")

set(CMAKE_EXE_LINKER_FLAGS "${TARGET_FLAGS}")
set(CMAKE_EXE_LINKER_FLAGS "${CMAKE_EXE_LINKER_FLAGS} -T \"${CMAKE_SOURCE_DIR}/STM32G030XX_FLASH.ld\"")
set(CMAKE_EXE_LINKER_FLAGS "${CMAKE_EXE_LINKER_FLAGS} --specs=nano.specs")
set(CMAKE_EXE_LINKER_FLAGS "${CMAKE_EXE_LINKER_FLAGS} -Wl,-Map=${CMAKE_PROJECT_NAME}.map -Wl,--gc-sections")
set(CMAKE_EXE_LINKER_FLAGS "${CMAKE_EXE_LINKER_FLAGS} -Wl,--print-memory-usage")
set(TOOLCHAIN_LINK_LIBRARIES "m")
