# SmackdThemes (`#GetSmackd Themes`, `SMKD00005`)

Native PS4 C++17 / OpenOrbis Theme, Notification & HUD Customizer + Live GoldHEN `SceShellUI` Plugin (`smackdthemeshell`) and Universal Game Hook (`smackdthemehook`).

## Components

| Component | Target | Purpose |
|---|---|---|
| `thememanager/` (`SmackdThemes_v01.03.pkg`) | PS4 App (`SMKD00005`) | 1920x1080 60fps Stealth & Dashboard Studio with live 16:9 PS4 preview, 8 curated console/stealth presets, notification customizer, layout/HUD editor, profiles, 1-click plugin installer, and built-in crash log viewer |
| `smackdthemeshell/` (`SmackdThemeShell.prx`) | `SceShellUI` (`NPXS20001`) | GoldHEN PRX loaded into `SceShellUI` via `GOLDHEN_SDK_CMD_PROCESS_PRX_LOAD`; attaches to Mono PUI (`Sce.PlayStation.PUI.UI2`) to render custom notification toasts, status bars, Guide/Stealth blades, screen borders, and hot-reloads `theme.cfg` live |
| `smackdthemehook/` (`SmackdThemeHook.prx`) | `[default]` in `plugins.ini` | Optional universal PRX for games/apps: auto-loads `SmackdThemeShell.prx` on boot, forwards in-game `sceKernelSendNotificationRequest` alerts to the custom toaster, and detects `L1 + R1 + Options` to toggle the Guide blade |

## Built-In Presets

- **Xbox 360 NXE**: Emerald green pill notifications (bottom-center), top Gamertag bar, and Xbox 360 Guide Blade
- **Stealth Server (Teapot / NiNJA)**: Obsidian & violet/cyan neon HUD, KV/Spoof status banner, and cyber stealth toast
- **Xbox 360 Classic Blades**: Slate charcoal + Xbox lime + warm orange blade styling
- **PS4 Cyber Neon (`#GetSmackd`)**: Hot pink & electric blue gradient HUD
- **Clean Minimal Glass**: Frosted dark glass with compact corner notifications
- **PS2 / Retro Dark**: Midnight cobalt blue bar and classic bottom toast

## Crash & Diagnostic Logs

All components write structured logs under `/user/data/SmackdThemes/logs/` (visible over FTP at `/data/SmackdThemes/logs/`):

- `shell_boot.log` — Mono discovery, PUI class/setter resolution, `LayerManager` scene attachment, and hook status
- `shell_crash.log` — Signal handler dump (`SIGSEGV`/`SIGBUS`/`SIGILL`/`SIGABRT`/`SIGFPE`) with stage, action, and fault address
- `ipc_events.log` — Live config reloads and notification toast events
- `hook.log` / `hook_crash.log` — In-game notification detour and `SceShellUI` auto-load trace
- `app.log` / `app_crash.log` — Theme Studio runtime and crash trace

Use **System & Logs -> Export Crash & Debug Logs to USB** inside the app to write a single combined report to `/mnt/usb0/SmackdThemes_DebugLog.txt`.

## Architecture References

- **GoldHEN (`goldhen.bin`)**: Syscall `500` (`GOLDHEN_SDK_CMD_PROCESS_PRX_LOAD`), `/data/GoldHEN/plugins.ini`, and `/user/data/GoldHEN/plugins/` (`0777` permissions for `SceShellUI`)
- **`Zenalios/ps4-thumbgrid-ime`**: `SceShellUI` Mono PUI widget creation, `CheckRunningOnMainThread` patch, and lock-free IPC
- **`Breezyslasher/playstation-shell-companion`**: 16KB LOAD alignment (`-z max-page-size=0x4000`), `PT_GNU_EH_FRAME` unwind tables, `/user/data/` sandbox rules, and `libkernel` I/O inside `SceShellUI`
- **`alixhady016-creator/openPS4-shell`**: `Sce.PlayStation.PUI.UI2` & `Sce.Vsh.ShellUI.AppSystem.LayerManager` scene structure
