// C:/Users/Smackd/Desktop/AI/Apex/GETSMACKD_APEX/README.md
// Markdown / README.md / PS4 Orbis PRX / #GetSmackd Apex Legends

# `#GetSmackd Apex` (`getsmackd_apex.prx` / `.sprx`)

Complete PS4 GoldHEN PRX combining the `#GetSmackd` ImGui UI shell (`5` themes, `3` layouts, `5` fonts, `3` atomic config profiles + `autoload.bin`, DualShock 4 1-or-2-button bind capture + presets, top-center Watermark Pill + FPS, `12s` startup bind banner, and staged `OrbisNotificationRequest` + overlay toasts) with all Apex Legends feature modules reconstructed from `FEATURE SOURCES/`.

## Modules

- `plugin_entry.c`: GoldHEN PRX lifecycle (`plugin_load` / `plugin_unload`), `libSceVideoOut` flip hook (`sceVideoOutRegisterBuffers` + `sceVideoOutSubmitFlip`), offset probe, and full restore on unload.
- `apex_offsets.h`: `R5ps4_r5-310_J40_CL11775409_FSv31_0_2026_11_18_15_07` RVAs + entity/weapon struct offsets with `sceKernelVirtualQuery` read/write safety checks.
- `apex_features_combat.cpp`: Priority Aimbot (`Normal` / `pSilent` + auto-legit while spectated), 3-sample median-of-3 velocity predictor, iterative projectile gravity/drag solver, bone transform + line-of-fire obstruction guard, Triggerbot + command sequence gate, delta-punch RCS, and weapon profile resolver.
- `apex_features_world.cpp`: Player ESP (2D/corner box, health/shield bars, snaplines, name/distance), Highlight Glow w/ field backup & restore, World Loot ESP (`prop_survival` + `ItemData` + no-LOS highlight), 2D Radar, 8-slot Spectator Detector, Mantle Boost / Superglide helper, Auto Armor & Backpack Swap helpers, Third-Person & ConVar Scene LOD controller, Heirloom & Skin Changer, UTF-8 Name Spoofer, and non-blocking HTTP/1.1 telemetry server (`9080..9087`).
- `apex_menu_ui.cpp` & `apex_render_bridge.cpp`: 4-tab ImGui menu (`Combat`, `Visuals & Loot`, `World & Misc`, `Settings`) + RGBA8888 surface compositor + embedded fonts (`SatoshiMedium`, `Tajawal`, `Rajdhani`).
- `tools/send_ps4_payload.py`: BinLoader payload sender (`:9090`), FTP pull/push helper (`:2121`), and decrypted `eboot.bin` scanner.

## Build (`getsmackd_apex.prx` / `.sprx`)

Requires OpenOrbis PS4 Toolchain (`OO_PS4_TOOLCHAIN`) + GoldHEN Plugin SDK (`GOLDHEN_SDK`):

```sh
sh build.sh
```

Outputs `build/getsmackd_apex.elf`, `build/getsmackd_apex.prx`, and `build/getsmackd_apex.sprx`.
