cmake_minimum_required(VERSION 3.20)
project(SmackdThemeHook CXX)

if(NOT DEFINED ENV{OO_PS4_TOOLCHAIN})
    message(FATAL_ERROR "OO_PS4_TOOLCHAIN environment variable is not set")
endif()

add_orbis_target(SmackdThemeHook
    TYPE GHPLUGIN
    SOURCES src/main.cpp
    LIBS ScePad SceLibcInternal kernel SceSysmodule GoldHEN_Hook
)

target_include_directories(SmackdThemeHook PRIVATE ../thememanager)

target_link_options(SmackdThemeHook PRIVATE
    "LINKER:--no-rosegment"
    "LINKER:-z,max-page-size=0x4000"
    "LINKER:-z,common-page-size=0x4000"
)

target_compile_options(SmackdThemeHook PRIVATE
    -std=c++17
    -fno-exceptions
    -fno-rtti
    -fno-threadsafe-statics
    -Wno-unused-function
    -Wno-unused-parameter
)
