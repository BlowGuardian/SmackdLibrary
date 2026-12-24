# tools/ci/openorbis.cmake
# CMake / Cross-compile toolchain file / Linux host / OpenOrbis PS4 static libraries
set(CMAKE_SYSTEM_NAME FreeBSD)
set(CMAKE_SYSTEM_PROCESSOR x86_64)
set(CMAKE_C_COMPILER clang)
set(CMAKE_CXX_COMPILER clang++)
set(CMAKE_AR llvm-ar)
set(CMAKE_RANLIB llvm-ranlib)
set(CMAKE_TRY_COMPILE_TARGET_TYPE STATIC_LIBRARY)

set(OO_ROOT "$ENV{OO_PS4_TOOLCHAIN}")
set(CMAKE_C_FLAGS_INIT "--target=x86_64-pc-freebsd12-elf -fPIC -O2 -isysroot ${OO_ROOT} -isystem ${OO_ROOT}/include -D__ORBIS__ -D__PS4__")
set(CMAKE_CXX_FLAGS_INIT "${CMAKE_C_FLAGS_INIT} -isystem ${OO_ROOT}/include/c++/v1")
set(CMAKE_FIND_ROOT_PATH "${OO_ROOT}")
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
