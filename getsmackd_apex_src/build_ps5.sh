# C:/Users/Smackd/Desktop/AI/Apex/GETSMACKD_APEX/build_ps5.sh
# POSIX sh / build_ps5.sh / PS5 Orbis-compat PRX / #GetSmackd Apex Legends PS5 (no GoldHEN_Hook)
#!/bin/sh
set -e

T=${OO_PS4_TOOLCHAIN:?Set OO_PS4_TOOLCHAIN to OpenOrbis PS4 toolchain root}
G=${GOLDHEN_SDK:-$T}
if [ -d "$G/include/GoldHEN" ]; then G_INC="$G/include/GoldHEN"; else G_INC="$G/include"; fi
if [ -f "$G/build/crtprx.o" ]; then CRT="$G/build/crtprx.o"; elif [ -f "$T/lib/crtprx.o" ]; then CRT="$T/lib/crtprx.o"; else CRT="$G/crtprx.o"; fi

mkdir -p build_ps5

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
    Path(f"build_ps5/{var}.h").write_text("\n".join(out))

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
Path("build_ps5/g_apex_logos.h").write_text("\n".join(logo_lines))
PY

CF="-D__FINAL__=1 -DAPEX_PS5=1 --target=x86_64-pc-freebsd12-elf -fPIC -funwind-tables -fno-builtin-bcmp -O2 -I$G_INC -I$T/include -I. -Ibuild_ps5"
CXXF="$CF -std=c++17 -fno-exceptions -fno-rtti -fno-threadsafe-statics -fno-use-cxa-atexit -I./imgui"

clang $CF -c plugin_entry.c -o build_ps5/plugin_entry.o
clang $CF -c apex_crashlog.c -o build_ps5/apex_crashlog.o
clang $CF -c apex_config.c -o build_ps5/apex_config.o
clang $CF -c apex_notify.c -o build_ps5/apex_notify.o
clang $CF -c apex_pad_input.c -o build_ps5/apex_pad_input.o

clang++ $CXXF -c apex_features_combat.cpp -o build_ps5/apex_features_combat.o
clang++ $CXXF -c apex_features_world.cpp -o build_ps5/apex_features_world.o
clang++ $CXXF -c apex_render_bridge.cpp -o build_ps5/apex_render_bridge.o
clang++ $CXXF -c apex_menu_ui.cpp -o build_ps5/apex_menu_ui.o
clang++ $CXXF -c imgui/imgui.cpp -o build_ps5/imgui.o
clang++ $CXXF -c imgui/imgui_draw.cpp -o build_ps5/imgui_draw.o
clang++ $CXXF -c imgui/imgui_tables.cpp -o build_ps5/imgui_tables.o
clang++ $CXXF -c imgui/imgui_widgets.cpp -o build_ps5/imgui_widgets.o

ld.lld -m elf_x86_64 -pie -e _init --no-rosegment --script "$T/link.x" --eh-frame-hdr \
  -L"$T/lib" \
  build_ps5/plugin_entry.o build_ps5/apex_crashlog.o build_ps5/apex_config.o build_ps5/apex_notify.o build_ps5/apex_pad_input.o \
  build_ps5/apex_features_combat.o build_ps5/apex_features_world.o \
  build_ps5/apex_render_bridge.o build_ps5/apex_menu_ui.o \
  build_ps5/imgui.o build_ps5/imgui_draw.o build_ps5/imgui_tables.o build_ps5/imgui_widgets.o \
  -lSceLibcInternal -lkernel -lSceSysmodule "$CRT" \
  -o build_ps5/getsmackd_apex_ps5.elf

rm -f build_ps5/getsmackd_apex_ps5.oelf build_ps5/getsmackd_apex_ps5.prx build_ps5/getsmackd_apex_ps5.sprx
"$T/bin/linux/create-fself" -in=build_ps5/getsmackd_apex_ps5.elf -out=build_ps5/getsmackd_apex_ps5.oelf --lib=build_ps5/getsmackd_apex_ps5.prx -ptype fake --paid 0x3800000000000011
cp -f build_ps5/getsmackd_apex_ps5.prx build_ps5/getsmackd_apex_ps5.sprx
ls -la build_ps5/getsmackd_apex_ps5.prx build_ps5/getsmackd_apex_ps5.sprx
