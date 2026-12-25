cmake_minimum_required(VERSION 3.20)
project(SmackdNotify CXX)

if(NOT DEFINED ENV{OO_PS4_TOOLCHAIN})
    message(FATAL_ERROR "OO_PS4_TOOLCHAIN environment variable is not set")
endif()

add_orbis_target(SmackdNotify
    TYPE GHPLUGIN
    SOURCES src/main.cpp
)

# GoldHEN only loads modules based at address 0 (see smackdmenu/CMakeLists.txt).
target_link_options(SmackdNotify PRIVATE "LINKER:--no-rosegment")

target_compile_options(SmackdNotify PRIVATE
    -std=c++17
    -fno-exceptions
    -fno-rtti
    -fno-threadsafe-statics
)
