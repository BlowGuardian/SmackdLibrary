# C:/Users/Smackd/Desktop/AI/Apex/GETSMACKD_APEX/build.sh
# POSIX sh / build.sh / PS4 Orbis PRX / #GetSmackd Apex Legends
#!/bin/sh
set -e

T=${OO_PS4_TOOLCHAIN:?Set OO_PS4_TOOLCHAIN to OpenOrbis PS4 toolchain root}
G=${GOLDHEN_SDK:-$T}
if [ -d "$G/include/GoldHEN" ]; then G_INC="$G/include/GoldHEN"; else G_INC="$G/include"; fi
if [ -f "$G/build/crtprx.o" ]; then CRT="$G/build/crtprx.o"; elif [ -f "$T/lib/crtprx.o" ]; then CRT="$T/lib/crtprx.o"; else CRT="$G/crtprx.o"; fi

mkdir -p build

# Generate embedded Satoshi / Tajawal / Rajdhani headers matching #GetSmackd UI fonts
python3 - <<'PY'
from pathlib import Path
for var, fn in [
    ("g_font_satoshi", "assets/SatoshiMedium.ttf"),
    ("g_font_tajawal", "assets/Tajawal.ttf"),
    ("g_font_rajdhani", "assets/Rajdhani.ttf"),
]:
    p = Path(fn)
    if not p.exists():
        continue
    data = p.read_bytes()
    out = [f"#pragma once\nstatic const unsigned char {var}[] = {{"]
    for i in range(0, len(data), 16):
        out.append("  " + ",".join(f"0x{b:02x}" for b in data[i:i+16]) + ",")
    out.append(f"}};\nstatic const unsigned int {var}_len = {len(data)}u;\n")
    Path(f"build/{var}.h").write_text("\n".join(out))

logo_lines = ["#pragma once\n", "#define APEX_HAS_LOGOS 1\n"]
for var, macro, fn in [
    ("g_logo_website",  "APEX_HAS_LOGO_WEBSITE",  "assets/logos/website.png"),
    ("g_logo_loading",  "APEX_HAS_LOGO_LOADING",  "assets/logos/loading.png"),
    ("g_logo_loaded",   "APEX_HAS_LOGO_LOADED",   "assets/logos/loaded.png"),
    ("g_logo_menubind", "APEX_HAS_LOGO_MENUBIND", "assets/logos/menubind.png"),
    ("g_logo_discord",  "APEX_HAS_LOGO_DISCORD",  "assets/logos/discord.png"),
    ("g_logo_youtube",  "APEX_HAS_LOGO_YOUTUBE",  "assets/logos/youtube.png"),
]:
    p = Path(fn)
    if not p.exists():
        continue
    data = p.read_bytes()
    logo_lines.append(f"#define {macro} 1")
    logo_lines.append(f"static const unsigned char {var}[] = {{")
    for i in range(0, len(data), 16):
        logo_lines.append("  " + ",".join(f"0x{b:02x}" for b in data[i:i+16]) + ",")
    logo_lines.append(f"}};\nstatic const unsigned int {var}_len = {len(data)}u;\n")
Path("build/g_apex_logos.h").write_text("\n".join(logo_lines))
PY

CF="-D__FINAL__=1 --target=x86_64-pc-freebsd12-elf -fPIC -funwind-tables -fno-builtin-bcmp -O2 -I$G_INC -I$T/include -I. -Ibuild"
CXXF="$CF -std=c++17 -fno-exceptions -fno-rtti -fno-threadsafe-statics -fno-use-cxa-atexit -I./imgui"

clang $CF -c plugin_entry.c -o build/plugin_entry.o
clang $CF -c apex_crashlog.c -o build/apex_crashlog.o
clang $CF -c apex_config.c -o build/apex_config.o
clang $CF -c apex_notify.c -o build/apex_notify.o
clang $CF -c apex_pad_input.c -o build/apex_pad_input.o

clang++ $CXXF -c apex_features_combat.cpp -o build/apex_features_combat.o
clang++ $CXXF -c apex_features_world.cpp -o build/apex_features_world.o
clang++ $CXXF -c apex_render_bridge.cpp -o build/apex_render_bridge.o
clang++ $CXXF -c apex_menu_ui.cpp -o build/apex_menu_ui.o
clang++ $CXXF -c imgui/imgui.cpp -o build/imgui.o
clang++ $CXXF -c imgui/imgui_draw.cpp -o build/imgui_draw.o
clang++ $CXXF -c imgui/imgui_tables.cpp -o build/imgui_tables.o
clang++ $CXXF -c imgui/imgui_widgets.cpp -o build/imgui_widgets.o

ld.lld -m elf_x86_64 -pie -e _init --no-rosegment --script "$T/link.x" --eh-frame-hdr \
  -L"$T/lib" -L"$G" -L"$G/lib" \
  build/plugin_entry.o build/apex_crashlog.o build/apex_config.o build/apex_notify.o build/apex_pad_input.o \
  build/apex_features_combat.o build/apex_features_world.o \
  build/apex_render_bridge.o build/apex_menu_ui.o \
  build/imgui.o build/imgui_draw.o build/imgui_tables.o build/imgui_widgets.o \
  -lSceLibcInternal -lGoldHEN_Hook -lkernel -lSceSysmodule "$CRT" \
  -o build/getsmackd_apex.elf

rm -f build/getsmackd_apex.oelf build/getsmackd_apex.prx build/getsmackd_apex.sprx
"$T/bin/linux/create-fself" -in=build/getsmackd_apex.elf -out=build/getsmackd_apex.oelf --lib=build/getsmackd_apex.prx -ptype fake --paid 0x3800000000000011
cp -f build/getsmackd_apex.prx build/getsmackd_apex.sprx
ls -la build/getsmackd_apex.prx build/getsmackd_apex.sprx
