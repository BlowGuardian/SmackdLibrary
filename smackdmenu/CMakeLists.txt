cmake_minimum_required(VERSION 3.20)
project(GetSmackd CXX)

if(NOT DEFINED ENV{OO_PS4_TOOLCHAIN})
    message(FATAL_ERROR "OO_PS4_TOOLCHAIN environment variable is not set")
endif()

# Compile the whole source tree. GLOB_RECURSE + CONFIGURE_DEPENDS re-globs when
# files are added/removed so new menu files are picked up without editing this.
file(GLOB_RECURSE GETSMACKD_SOURCES CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/src/*.cpp)

add_orbis_target(GetSmackd
    TYPE GHPLUGIN
    SOURCES ${GETSMACKD_SOURCES}
)

target_include_directories(GetSmackd PRIVATE src)

# Newer ld.lld (LLVM 18) defaults to -z separate-code, which splits headers into
# their own vaddr-0 segment and pushes .text to 0x4000. create-fself then drops
# the empty header segment, leaving the module based at 0x4000 -- and GoldHEN's
# loader only accepts modules based at 0, so a 0x4000 module silently fails to
# load and module_start never runs. Force the single-segment layout so the
# module base is 0.
target_link_options(GetSmackd PRIVATE "LINKER:--no-rosegment")

# GHPLUGIN links SceLibcInternal, not libc++: use the project-local mini-STL.
target_compile_definitions(GetSmackd PRIVATE STL_FREESTANDING)
target_compile_options(GetSmackd PRIVATE
    -std=c++17
    -fno-exceptions
    -fno-rtti
    -Wno-invalid-offsetof
    -fno-threadsafe-statics
)
