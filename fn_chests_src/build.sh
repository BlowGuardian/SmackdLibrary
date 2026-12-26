#!/bin/sh
# Build fn_chests.sprx (Linux). Needs: clang, ld.lld, OpenOrbis PS4 toolchain, GoldHEN Plugins SDK.
#   export OO_PS4_TOOLCHAIN=/path/to/OpenOrbis/PS4Toolchain
#   export GOLDHEN_SDK=/path/to/GoldHEN_Plugins_SDK   (optional if installed into $OO_PS4_TOOLCHAIN/include/GoldHEN & lib/)
set -e
T=${OO_PS4_TOOLCHAIN:?set OO_PS4_TOOLCHAIN}
G=${GOLDHEN_SDK:-$T}
if [ -d "$G/include/GoldHEN" ]; then G_INC="$G/include/GoldHEN"; else G_INC="$G/include"; fi
if [ -f "$G/build/crtprx.o" ]; then CRT="$G/build/crtprx.o"; else CRT="$T/lib/crtprx.o"; fi
mkdir -p build
CF="-D__FINAL__=1 -D__USE_PRINTF__ --target=x86_64-pc-freebsd12-elf -fPIC -funwind-tables -O2 -I$G_INC -I$T/include -I."
clang $CF -c main.c -o build/main.o
clang $CF -c plugin_common.c -o build/plugin_common.o
ld.lld -m elf_x86_64 -pie -e _init --no-rosegment --script $T/link.x --eh-frame-hdr -L$T/lib -L$G -L$G/lib \
  $CRT build/main.o build/plugin_common.o \
  -lSceLibcInternal -lGoldHEN_Hook -lkernel -lSceSysmodule -lSceUserService -lSceNet -o build/fn_chests.elf
rm -f build/fn_chests.oelf build/fn_chests.sprx
$T/bin/linux/create-fself -in=build/fn_chests.elf -out=build/fn_chests.oelf --lib=build/fn_chests.sprx --paid 0x3800000000000011
ls -la build/fn_chests.sprx
# NOTE: give every new build a NEW file name on the console (fn_chestsN.sprx), the PS4 can keep loading an old same-name file.
