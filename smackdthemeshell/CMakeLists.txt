cmake_minimum_required(VERSION 3.20)
project(SmackdThemeShell CXX)

if(NOT DEFINED ENV{OO_PS4_TOOLCHAIN})
    message(FATAL_ERROR "OO_PS4_TOOLCHAIN environment variable is not set")
endif()

add_orbis_target(SmackdThemeShell
    TYPE GHPLUGIN
    SOURCES src/main.cpp
)

target_include_directories(SmackdThemeShell PRIVATE ../thememanager ../third_party/stb)

# GoldHEN only loads modules based at address 0; SceShellUI requires 16KB page alignment.
target_link_options(SmackdThemeShell PRIVATE
    "LINKER:--no-rosegment"
    "LINKER:-z,max-page-size=0x4000"
    "LINKER:-z,common-page-size=0x4000"
)

target_compile_options(SmackdThemeShell PRIVATE
    -std=c++17
    -fno-exceptions
    -fno-rtti
    -fno-threadsafe-statics
    -Wno-unused-function
    -Wno-unused-parameter
)
