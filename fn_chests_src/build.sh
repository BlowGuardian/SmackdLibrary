#!/bin/sh
set -e
T=${OO_PS4_TOOLCHAIN:?set OO_PS4_TOOLCHAIN}
G=${GOLDHEN_SDK:-$T}
if [ -d "$G/include/GoldHEN" ]; then G_INC="$G/include/GoldHEN"; else G_INC="$G/include"; fi
if [ -f "$G/build/crtprx.o" ]; then CRT="$G/build/crtprx.o"; else CRT="$T/lib/crtprx.o"; fi
mkdir -p build
echo '#define GIT_COMMIT "local"' > git_ver.h
echo '#define GIT_VER "2.0"' >> git_ver.h
echo '#define GIT_NUM 200' >> git_ver.h
echo '#define BUILD_DATE __DATE__' >> git_ver.h
CF="-D__FINAL__=1 -D__USE_PRINTF__ --target=x86_64-pc-freebsd12-elf -fPIC -funwind-tables -O2 -I$G_INC -I$T/include -I."
CXXF="$CF -std=c++17 -fno-exceptions -fno-rtti -fno-threadsafe-statics -fno-use-cxa-atexit -I./imgui"

clang $CF -c engine.c -o build/engine.o
clang $CF -c plugin_common.c -o build/plugin_common.o
clang++ $CXXF -c menu_ui.cpp -o build/menu_ui.o
clang++ $CXXF -c imgui/imgui.cpp -o build/imgui.o
clang++ $CXXF -c imgui/imgui_draw.cpp -o build/imgui_draw.o
clang++ $CXXF -c imgui/imgui_tables.cpp -o build/imgui_tables.o
clang++ $CXXF -c imgui/imgui_widgets.cpp -o build/imgui_widgets.o

ld.lld -m elf_x86_64 -pie -e _init --no-rosegment --script $T/link.x --eh-frame-hdr -L$T/lib -L$G -L$G/lib \
  $CRT build/engine.o build/plugin_common.o build/menu_ui.o build/imgui.o build/imgui_draw.o build/imgui_tables.o build/imgui_widgets.o \
  -lSceLibcInternal -lGoldHEN_Hook -lkernel -lSceSysmodule -lSceUserService -lSceNet -o build/GetSmackd2.elf
rm -f build/GetSmackd2.oelf build/GetSmackd2.sprx
$T/bin/linux/create-fself -in=build/GetSmackd2.elf -out=build/GetSmackd2.oelf --lib=build/GetSmackd2.sprx --paid 0x3800000000000011
ls -la build/GetSmackd2.sprx

cp build/GetSmackd2.elf build/fn_chests.elf
cp build/GetSmackd2.sprx build/fn_chests.sprx
