#!/bin/sh
set -e
G="${GOLDHEN_SDK:-/opt/goldhen-sdk}"
T="${OO_PS4_TOOLCHAIN:-/opt/OpenOrbis}"
mkdir -p build
echo '#define GIT_COMMIT "local"' > git_ver.h
echo '#define GIT_VER "v161"' >> git_ver.h
echo '#define GIT_NUM 161' >> git_ver.h
echo '#define BUILD_DATE __DATE__' >> git_ver.h
G_INC="$(find "$G" -name Common.h 2>/dev/null | head -n1 | xargs dirname)"
CRT="$(find "$G" -name crtprx.o 2>/dev/null | head -n1)"
[ -z "$CRT" ] && CRT="$T/lib/crtprx.o"
CF="-D__FINAL__=1 -D__USE_PRINTF__ --target=x86_64-pc-freebsd12-elf -fPIC -funwind-tables -O2 -I$G_INC -I$T/include -I."
CXXF="$CF -std=c++17 -fno-exceptions -fno-rtti -fno-threadsafe-statics -fno-use-cxa-atexit -I./imgui"

clang $CF -c main.c -o build/main.o
clang $CF -c plugin_common.c -o build/plugin_common.o
clang++ $CXXF -c ui_imgui.cpp -o build/ui_imgui.o
clang++ $CXXF -c imgui/imgui.cpp -o build/imgui.o
clang++ $CXXF -c imgui/imgui_draw.cpp -o build/imgui_draw.o
clang++ $CXXF -c imgui/imgui_tables.cpp -o build/imgui_tables.o
clang++ $CXXF -c imgui/imgui_widgets.cpp -o build/imgui_widgets.o

ld.lld -m elf_x86_64 -pie -e _init --no-rosegment --script $T/link.x --eh-frame-hdr -L$T/lib -L$G -L$G/lib \
  $CRT build/main.o build/plugin_common.o build/ui_imgui.o build/imgui.o build/imgui_draw.o build/imgui_tables.o build/imgui_widgets.o \
  -lSceLibcInternal -lGoldHEN_Hook -lkernel -lSceSysmodule -lSceUserService -lSceNet -o build/fn_chests.elf
$T/bin/linux/create-fself -in=build/fn_chests.elf -out=build/fn_chests.oelf --lib=build/fn_chests.sprx --paid 0x3800000000000011
ls -la build/fn_chests.sprx
