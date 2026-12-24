# SmackdLibrary (#Get Smackd) — Architecture & Milestone Plan

- **App Name**: `SmackdLibrary` (`#Get Smackd`)
- **TITLE_ID**: `SMKD00001`
- **CONTENT_ID**: `IV0000-SMKD00001_00-SMACKDLIBRARY000`
- **Target**: Jailbroken PS4 (FW 9.00–11.00, GoldHEN), 1920x1080 native UI, C++17 / OpenOrbis toolchain

---

## 1. System Architecture

### 1.1 Directory & Module Layout
```text
Makefile                   # OpenOrbis C++17 build (eboot.bin, param.sfo, gp4, SmackdLibrary_v<ver>.pkg) + host test target
build.sh                   # Reproducible local/CI build + pkg_validate
.github/workflows/build.yml# Ubuntu 24.04 CI: OpenOrbis v0.5.4 + mbedTLS + libcurl + libjbc + PkgTool.Core (.NET 8) + host tests + release
tools/
  make_gp4.py              # Emits full <rootdir> GP4 project for PkgTool.Core
  gen_assets.py            # Generates 24-bit RGB icon0.png (512x512), pic1.png (1920x1080), splash.png
assets/
  fonts/                   # Bundled UI TTF font (NotoSans / DejaVu subset)
  images/                  # Splash & placeholder cover
  misc/cacert.pem          # Root CA bundle copied to /data/SmackdLibrary/cacert.pem post-sandbox-escape
sce_sys/
  icon0.png                # 512x512 24-bit RGB (no alpha)
  pic1.png                 # 1920x1080 dark theme with #Get Smackd watermark
src/
  main.cpp                 # Entry point, preload /app0 assets, sandbox escape, subsystem init, 1920x1080 main loop
  libc_locks.cpp           # --wrap mutex locks for musl malloc/stdio under libkernel threads
  log.hpp / log.cpp        # In-memory pre-escape ring buffer -> /data/SmackdLibrary/smackd.log + klog
  system.hpp / system.cpp  # Sandbox escape (libjbc), FW detection, disk free space, notifications, exit
  config.hpp / config.cpp  # User settings, bundled & alternate catalog sources, favorites, destination path
  platform.hpp / platform_ps4.cpp / platform_host.cpp
  canvas.hpp / canvas.cpp  # 1920x1080 ARGB software canvas, FreeType glyph cache, rounded rects, clipping
  ime.hpp / ime.cpp        # sceImeDialog (16-bit UTF-16 ABI) + built-in fallback OSK
  http.hpp / http.cpp      # libcurl + mbedTLS HTTPS client, SO_NOSIGPIPE, CA bundle, stale-cache-safe fetch
  json_util.hpp / json_util.cpp # cJSON safe accessors (null/missing-safe)
  catalog.hpp / catalog.cpp # Fetch, parse (FPKGi DATA + Pegasus + HF fallback), merge/dedupe, disk cache
  updates_eval.hpp / updates_eval.cpp # Cumulative update evaluation vs console FW & installed APP_VER
  installed.hpp / installed.cpp # Enumerate /user/appmeta + /system_data/priv/appmeta + sceAppInstUtilGetAppInstallInfo
  covers.hpp / covers.cpp  # stb_image async cover loader + disk cache + optional PS Store metadata enrichment
  downloader.hpp / downloader.cpp # Parallel ranged HTTP (up to 16 conns, adaptive host profile, ordered .resume writer)
  installer.hpp / installer.cpp   # BGFT web + local storage install, 80990033 -> direct-download fallback, launch/uninstall
  queue.hpp / queue.cpp    # Persistent download/install queue, speed/ETA, pause/resume/cancel, space checks
  mods.hpp / mods.cpp      # PS-Game-Patch GitHub tree walker, XML metadata parser, /data/GoldHEN/patches/{json,xml}/<TID>.xml
  cheats.hpp / cheats.cpp  # GoldHEN_Cheat_Repository index parser (json/shn/mc4), /data/GoldHEN/cheats/{json,shn,mc4}/
  ui.hpp / ui.cpp          # 14-tab virtualized UI, DS4 nav, expanded game rows, online badges, modals
third_party/
  cjson/                   # cJSON.h / cJSON.c
  stb/                     # stb_image.h
tests/                     # Host C++ unit tests (catalog merge, update eval, patches/cheats parsers, queue/paths)
docs/
  research.md              # Reference research
  plan.md                  # This plan
README.md
TESTING.md
```

### 1.2 Runtime Data Paths (PS4)
- App sandbox / data root: `/data/SmackdLibrary/` (and `/user/data/SmackdLibrary/` fallback/download root)
  - `smackd.log` — rolling diagnostics & exact BGFT / HTTP result codes
  - `config.json` — sources, alternate toggles, download destination (`/user/data/SmackdLibrary/` or `/mnt/usb0/SmackdLibrary/`), PS Store metadata toggle, favorites
  - `queue.json` — persistent queue state
  - `cache/` — cached catalog JSONs, patch tree, cheat indexes, PS Store metadata
  - `covers/` — cached PNG/JPG cover thumbnails
  - `downloads/` — downloaded `.pkg` and `.pkg.resume` files
- GoldHEN drops:
  - Cheats: `/data/GoldHEN/cheats/json/`, `/data/GoldHEN/cheats/shn/`, `/data/GoldHEN/cheats/mc4/`
  - Patches: `/data/GoldHEN/patches/json/<TITLEID>.xml` and `/data/GoldHEN/patches/xml/<TITLEID>.xml`

### 1.3 Tabs & Controls
- **14 Tabs** (`L1` / `R1`):
  `Games` · `Updates` · `DLC` · `PS1` · `PS2` · `PSP` · `Apps` · `Themes` · `Demos` · `Homebrew` · `Mods` · `Cheats` · `Installed` · `Settings`
- **DualShock 4 Controls**:
  - `D-Pad / Left Stick`: Navigate virtualized list (zero per-frame heap allocations)
  - `Cross (✕)`: Select / Expand game row / Queue Game+Update+DLC / Install / Toggle
  - `Circle (◯)`: Back / Clear active search or filter / Exit prompt
  - `Triangle (△)`: Options / Search (`sceImeDialog`) & Filters (`Offline Only`, sort, online info sheet)
  - `L1 / R1`: Switch tabs
  - `Square (▢)`: Favorite toggle (or quick action in context views)
  - `L2 / R2`: Page up / Page down
  - `Options`: Jump to Queue / Settings quick menu

---

## 2. Milestones

### Milestone 1 — Repo Skeleton, Build System, Branding & CI
- Deliverables:
  - `Makefile`, `build.sh`, `tools/make_gp4.py`, `tools/gen_assets.py`, `.gitignore`
  - Branding assets: `sce_sys/icon0.png` (512x512, 24-bit RGB, no alpha, bold shelf/"S" mark), `sce_sys/pic1.png` (1920x1080 dark theme with `#Get Smackd` watermark), `assets/images/splash.png`, `assets/fonts/`, `assets/misc/cacert.pem`
  - Minimal native PS4 `src/main.cpp` + `src/libc_locks.cpp` + `src/system.cpp` + `src/log.cpp` + `src/canvas.cpp` that preloads assets, escapes sandbox cleanly, displays the `#Get Smackd` splash screen via `sceVideoOut`, and exits cleanly on `Circle`.
  - `.github/workflows/build.yml` building OpenOrbis v0.5.4 + `libjbc` + `zlib` + `mbedTLS` + `libcurl` + `PkgTool.Core`, producing `eboot.bin` and `SmackdLibrary_v01.00.pkg`, running `pkg_validate`.
- Gate: Commit Milestone 1, push to GitHub, verify GitHub Actions workflow is **green**.

### Milestone 2 — UI Shell, Tabs, Home, Controller Nav, Settings & OSK
- Deliverables:
  - Full 1920x1080 UI shell with dark `#Get Smackd` theme, top 14-tab bar, virtualized row renderer (fixed-capacity preallocated render structures), footer controller hints, toast/error banner, and splash transition.
  - DS4 input handler with repeat acceleration for D-pad and left stick, `L1`/`R1` tab switching, `L2`/`R2` paging, `Square` favorites, `Triangle` options/filter modal, `Cross`/`Circle` stack.
  - Settings tab with editable/toggleable bundled & alternate sources, download path selector (`/user/data/SmackdLibrary/` vs `/mnt/usb0`), PS Store API toggle, offline-only default toggle, reload cache button, and `sceImeDialog` (with fallback OSK) for editing URLs and search queries.
  - Host UI & config unit tests running in CI.
- Gate: Commit Milestone 2, push, verify GitHub Actions is **green**.

### Milestone 3 — Catalog Engine, Grouping, Update Logic, Search & Online Badges
- Deliverables:
  - `src/http.cpp`, `src/json_util.cpp`, `src/catalog.cpp`: fetches all 10 bundled Dinos17 catalog URLs + optional alternate sources (`pegasus-ps4-collection-catalog`, `huggingfacer04`, `e1z0` custom). Normalizes fields, derives `category` from source, merges duplicate `(title_id, version, kind)` preferring largest `size` and newest `version`. Disk-caches every source and serves stale cache offline.
  - `src/updates_eval.cpp`: evaluates every update against console FW & installed `APP_VER` -> `Needed` / `Installed` / `Not needed` / `Backport` / `Blocked`, plus per-title and global "Install needed updates".
  - Game row expansion showing linked Updates + DLCs (detecting installed DLC and greying it out) + one-step multi-queue (`Game + Update + DLC`).
  - Accent-insensitive search across `name` and `title_id` via `sceImeDialog`.
  - `OFFLINE` / `ONLINE RISKY` badges, one-tap "Offline only" filter, and info sheet explaining PSN/spoof/region-match/flagging risks.
  - Comprehensive host unit tests for catalog parsing, merging, accent-insensitive search, and update evaluation.
- Gate: Commit Milestone 3, push, verify GitHub Actions is **green**.

### Milestone 4 — Covers, Parallel Downloader, Queue & BGFT with Direct-Download Fallback
- Deliverables:
  - `src/covers.cpp`: async `stb_image` PNG/JPG decoder, LRU RAM cache + disk cache, placeholder on miss, optional PS Store web API metadata (description, genres, screenshots).
  - `src/downloader.cpp`: parallel ranged HTTP (up to 16 connections with adaptive per-host tuning), ordered `.resume` writer, range probe + single-stream fallback, free-space check (`statvfs`/`_fstatfs`), speed & ETA.
  - `src/queue.cpp`: persistent `queue.json`, pause/resume/cancel, active progress bar in UI, multi-item queue.
  - `src/installer.cpp`: two-path install — (1) BGFT remote register (`sceBgftServiceIntDebugDownloadRegisterPkg`), catching `0x80990033` (`Not supported extension`) or redirect failures and automatically falling back to (2) direct download to disk + `\x7FCNT` validation + local BGFT register (`sceBgftServiceIntDownloadRegisterTaskByStorageEx`), logging exact hex result codes.
- Gate: Commit Milestone 4, push, verify GitHub Actions is **green**.

### Milestone 5 — Mods, Cheats, Installed Tab, Launch/Uninstall, Error Handling & Release Docs
- Deliverables:
  - `src/mods.cpp`: walks `illusionyy/PS-Game-Patch` tree via GitHub API (cached), parses XML `<TitleID>` + `<Metadata>`, shows patch descriptions (60fps, resolution, aspect), installs to `/data/GoldHEN/patches/json/<TITLEID>.xml` (and `/data/GoldHEN/patches/xml/<TITLEID>.xml`), uninstalls by deleting, displays GoldHEN patches-enabled note.
  - `src/cheats.cpp`: fetches & caches `GoldHEN_Cheat_Repository` `json.txt` / `shn.txt` / `mc4.txt`, matches installed and catalog title IDs, downloads `.json`/`.shn`/`.mc4.xml` to `/data/GoldHEN/cheats/{json,shn,mc4}/`, displays cheat names parsed from JSON/SHN/XML, allows delete, displays GoldHEN in-game cheat menu note.
  - `src/installed.cpp`: enumerates installed titles via `/user/appmeta/<TID>/param.json` / `param.sfo` + `/system_data/priv/appmeta` + `sceAppInstUtilGetAppInstallInfo`, resolves catalog names, offers `Launch` (`sceLncUtilLaunchApp` / `sceAppInstUtilLaunchApp`), `Open Folder`, `Uninstall` (`sceAppInstUtilAppUnInstall`), plus quick-jumps to Updates/DLC/Mods/Cheats.
  - `README.md` (GoldHEN install steps, source management, JSON format, mods/cheats paths, online-play caveats, build instructions, non-hosting / link-rot notice) & `TESTING.md` (console verification checklist).
- Gate: Commit Milestone 5, push, verify GitHub Actions is **green**, tag release `v01.00`, attach `SmackdLibrary_v01.00.pkg`.
