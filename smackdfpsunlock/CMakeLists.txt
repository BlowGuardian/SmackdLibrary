cmake_minimum_required(VERSION 3.20)
project(SmackdFPSUnlock CXX)

if(NOT DEFINED ENV{OO_PS4_TOOLCHAIN})
    message(FATAL_ERROR "OO_PS4_TOOLCHAIN environment variable is not set")
endif()

add_orbis_target(SmackdFPSUnlock
    TYPE GHPLUGIN
    SOURCES src/main.cpp
)

# GoldHEN only loads modules based at address 0.
target_link_options(SmackdFPSUnlock PRIVATE "LINKER:--no-rosegment")

target_compile_options(SmackdFPSUnlock PRIVATE
    -std=c++17
    -fno-exceptions
    -fno-rtti
    -fno-threadsafe-statics
)
