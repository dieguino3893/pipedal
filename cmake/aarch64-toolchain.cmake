# Cross-compilation toolchain for building PiPedal for Raspberry Pi (aarch64)
# on an x86_64 host. Set PIPEDAL_CROSS to a sysroot/toolchain root that contains:
#   usr/bin/aarch64-linux-gnu-g++-14
#   usr/aarch64-linux-gnu/bin/{as,ld,...} symlinks to system binutils
#   arm64 runtime dev packages and headers under usr/

if(DEFINED ENV{PIPEDAL_CROSS})
    set(CROSS "$ENV{PIPEDAL_CROSS}")
else()
    set(CROSS "$ENV{HOME}/.local/aarch64-cross")
endif()

set(CMAKE_SYSTEM_NAME Linux)
set(CMAKE_SYSTEM_PROCESSOR aarch64)
set(CMAKE_SYSROOT ${CROSS})
set(CMAKE_C_COMPILER ${CROSS}/usr/bin/aarch64-linux-gnu-gcc-14)
set(CMAKE_CXX_COMPILER ${CROSS}/usr/bin/aarch64-linux-gnu-g++-14)
set(CMAKE_FIND_ROOT_PATH ${CROSS})
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE ONLY)
set(CMAKE_C_FLAGS_INIT "-B${CROSS}/usr/aarch64-linux-gnu/bin")
set(CMAKE_CXX_FLAGS_INIT "-B${CROSS}/usr/aarch64-linux-gnu/bin")
