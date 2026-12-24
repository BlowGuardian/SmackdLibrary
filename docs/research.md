# SmackdLibrary (#Get Smackd) — Technical Research Notes

This document summarizes direct inspection of the reference repositories, live catalog/cheat/patch endpoints, and OpenOrbis / PS4 console APIs required before designing and building **SmackdLibrary**.

---

## 1. Reference Implementations Inspected

### 1.1 `DontCryAndPlay/FPKGi-V2` (Primary Native C++ Reference)
Inspected files: `Makefile`, `build.sh`, `.github/workflows/build.yml`, `tools/ci/setup_toolchain.sh`, `docs/DECISIONS.md`, `src/main.cpp`, `src/installer.hpp`, `src/installer.cpp`, `src/tasks.cpp`, `src/download.cpp`, `src/http.cpp`, `src/tls.cpp`, `src/content.cpp`, `src/updates_eval.cpp`, `src/related.cpp`, `src/ime.cpp`, `src/system.cpp`, `src/sandbox.cpp`, `src/install_paths.cpp`, `src/libc_locks.cpp`, `src/render.cpp`.

Key engineering takeaways:
- **Sandbox escape order (`src/main.cpp`, `src/sandbox.cpp`)**:
  - `/app0` (packaged assets) becomes inaccessible once the process breaks out of the PS4 app sandbox. All bundled assets (fonts, splash art, default icon, `cacert.pem`) MUST be preloaded into memory from `/app0/...` **before** escaping the sandbox, then written out to `/user/data/SmackdLibrary/` (or `/data/SmackdLibrary/`) afterwards.
  - Sandbox escape swaps `ucred` (`uid/ruid/svuid`, `prison`, `authId`, `caps`) and `filedesc` (`cdir/rdir/jdir` from `init` PID 1) via HEN kexec (`syscall 11`) or `libjbc` (`jbc_get_cred` / `jbc_jailbreak_cred` / `jbc_set_cred`), and **must restore original credentials on clean exit** before calling `sceSystemServiceLoadExec("exit", nullptr)` so kernel vnode/prison refcounts balance.
- **Allocator & stdio thread safety (`src/libc_locks.cpp`)**:
  - OpenOrbis musl only activates internal `malloc`/`FILE*` locks when musl's own `pthread_create` increments `libc.threads_minus_1`. Threads created through `libkernel` (`scePthreadCreate` / `std::thread`) leave that counter at `0`, causing heap corruption under concurrent curl/UI/cover threads.
  - Linking with `--wrap=malloc --wrap=free --wrap=calloc --wrap=realloc --wrap=posix_memalign --wrap=memalign --wrap=fopen --wrap=fdopen --wrap=fclose --wrap=fflush --wrap=__cxa_atexit` backed by a recursive `pthread_mutex_t` fixes multi-threaded heap/stdio races.
- **Sockets & curl on PS4 (`src/http.cpp`, `src/tls.cpp`, `src/download.cpp`)**:
  - OpenOrbis defines Linux `MSG_NOSIGNAL` (`0x4000`) instead of FreeBSD's `0x20000`. Must `signal(SIGPIPE, SIG_IGN)` and set `SO_NOSIGPIPE` (`0x0800`) in `CURLOPT_SOCKOPTFUNCTION`, plus `CURLOPT_NOSIGNAL = 1L`.
  - `curl_global_init(CURL_GLOBAL_ALL)` should be initialized lazily behind a `std::mutex` (not `std::call_once`) on the first network call, never blocking UI startup.
  - Parallel ranged downloader: downloads fixed-size pieces (e.g. 4 MiB) across up to 16 connections into memory buffers, with a **single ordered writer** appending sequentially to `<file>.resume` (PS4 HDDs thrash on random concurrent writes). Supports adaptive per-host connection tuning, range probe (`Range: bytes=0-0`), and single-stream fallback when `Accept-Ranges` is absent.
- **BGFT & AppInstUtil (`src/installer.hpp`, `src/installer.cpp`, `src/tasks.cpp`)**:
  - Load `/system/common/lib/libSceAppInstUtil.sprx` and `/system/common/lib/libSceBgft.sprx` dynamically via `sceKernelLoadStartModule` + `sceKernelDlsym` so missing symbols never prevent app launch.
  - **Crucial ABI bug in OpenOrbis `Bgft.h`**: OpenOrbis's header declares `package_size` as 32-bit, whereas PS4's BGFT ABI expects `unsigned long` (`uint64_t`) at offset 96 (`sizeof(bgft_download_param) == 104`, `sizeof(bgft_download_param_ex) == 112`). Define explicit structs with `static_assert` checks.
  - **Crucial FPKGi 1.x bug**: `sceAppInstUtilAppGetSize()` fails for titles that are not yet installed. Pass the actual local `.pkg` file size (from `stat`) for `package_size`.
  - **Magic header validation**: verify `\x7FCNT` at byte 0 before registering with BGFT (prevents feeding HTML error pages or truncated redirects to BGFT).
  - **Conflict & retry handling**:
    - `0x80990088` / `0x80990015` on a base game (`isApp`): can uninstall conflicting title or surface clear error; **never** auto-uninstall on patch/DLC (their `title_id` is the base game's ID).
    - `0x80990086`: already queued in Notifications > Downloads.
    - `0x80990061`: retry with local default icon, then `package_type = "PS4GD"`.
    - `0x80990033` (`Not supported extension` from `sceBgftServiceIntDebugDownloadRegisterPkg`): caused by HTTP 302 redirects (e.g., GitHub Releases) whose redirect target or final path lacks `.pkg` extension / query args. Catch this (and any remote BGFT failure), fall back to direct HTTP download to disk, validate `\x7FCNT`, then register via `sceBgftServiceIntDownloadRegisterTaskByStorageEx` from the local `.pkg` file.
  - **Cumulative Update Evaluation (`src/updates_eval.cpp`)**:
    - `required_fw = max(min_fw, fw_tag_from_url_or_name)`.
    - Compare against console FW (`sceKernelGetSystemSwVersion`) -> `BLOCKED` if higher.
    - Compare against installed `APP_VER` (from `/system_data/priv/appmeta/<TID>/param.sfo` or `/user/appmeta/<TID>/param.sfo`) -> `INSTALLED` if `<= installed`.
    - Compare against base package version -> `NOT_NEEDED` if `<= base`.
    - PS4 patches are cumulative: only highest usable version is `NEEDED` (or `BACKPORT` if tagged for lower FW / `[BP]` / `backport` in name/URL); older ones are `NOT_NEEDED`.
- **IME Keyboard (`src/ime.cpp`)**:
  - Load `ORBIS_SYSMODULE_IME_DIALOG`, `libSceCommonDialog.sprx` (`sceCommonDialogInitialize`), `libSceImeDialog.sprx` (`sceImeDialogInit`, `sceImeDialogGetStatus`, `sceImeDialogGetResult`, `sceImeDialogTerm`).
  - Toolchain `SceImeDialogParam` uses 32-bit `wchar_t`, whereas PS4 expects 16-bit UTF-16 (`uint16_t*`). Define explicit 96-byte `ImeParam` struct with `static_assert(sizeof(ImeParam) == 96)` and convert UTF-8 <-> UTF-16. Also provide a controller-driven fallback OSK when IME dialog is unavailable (e.g. desktop test or edge FW).

### 1.2 `ItsJokerZz/FPKGi` (Original Reference)
Inspected files: `source/Assets/Scripts/Globals/Variables.cs`, `JsonData.cs`.
- Standardizes `/user/data/<App>/config.json` with `CONTENT_URLS`, `FILTERING`, `PREFERENCES` (`directDownload`, `installAfter`, `deleteAfter`, `deleteOnCancel`, `populateViaWeb`), and FPKGi `DATA` dictionary keyed by package URL.

### 1.3 `e1z0/PS4-Games-Installer` (Native Launch / Uninstall / Direct VideoOut Reference)
Inspected files: `Makefile`, `Dockerfile`, `src/install.cpp`, `src/installed.cpp`, `src/console.cpp`, `src/lifecycle.cpp`, `src/storage_native.cpp`, `src/canvas.cpp`, `src/render.cpp`, `src/source.cpp`.
- **Installed title enumeration (`src/installed.cpp`, `src/console.cpp`)**:
  - Scans `/system_data/priv/appmeta`, `/system_data/priv/appmeta/external`, `/user/appmeta`, `/user/appmeta/external` for `<TITLE_ID>/param.sfo` (`\0PSF` binary format; also check `param.json` if present) and verifies registration with `sceAppInstUtilAppExists` / directory presence (`/user/app/<TID>`, `/mnt/ext0/user/app/<TID>`), reading `TITLE`, `CONTENT_ID`, `APP_VER`, `CATEGORY` (`gd`, `gp`, `gda`, `gdc`), and `icon0.png`.
  - Reads installed size via `sceAppInstUtilAppGetSize` and free disk space via `_fstatfs` or `statvfs` / `sceAppInstUtilGetFreeSize`.
- **Launch & Uninstall (`src/console.cpp`)**:
  - Launch: load `ORBIS_SYSMODULE_INTERNAL_SYSTEM_SERVICE`, call `sceLncUtilInitialize()` (tolerate `0x80940018` already-initialized), get foreground user via `sceUserServiceGetForegroundUser(&user)`, call `sceLncUtilLaunchApp(titleId, nullptr, &param)` with `LncAppParam{sizeof, user, LaunchApp_SkipSystemUpdate}` (and/or `sceAppInstUtilLaunchApp` stub where present).
  - Uninstall: `sceAppInstUtilAppUnInstall(titleId)` from `libSceAppInstUtil.sprx`.
- **Direct 1920x1080 Rendering (`src/canvas.cpp`, `src/render.cpp`)**:
  - Software 32-bit `ARGB` framebuffer presented via `sceVideoOut` + `libSceFreeType` (`ORBIS_SYSMODULE_FREETYPE_OL`) + `stb_image.h` + `libScePad`. Zero Piglet/EGL/SDL2 runtime pitfalls, deterministic memory footprint (critical for 10,000+ item virtualized lists).
- **CI Packaging without `libssl1.1` (`Dockerfile`)**:
  - Compiles `OpenOrbis/LibOrbisPkg` (`PkgTool.Core`) on `.NET 8` SDK (`ubuntu-24.04`), uses OpenOrbis `v0.5.4` (`toolchain-llvm-18.tar.gz`) with `clang-18` / `lld-18` + `ps4-libjbc`.

### 1.4 `Kravickas/PS4-apps` (Build & GP4 Template Reference)
Inspected files: `Makefile`, `.github/workflows/build.yml`, `tools/make_gp4.py`.
- `create-gp4` hardcodes `<dir targ_name="...">` entries and breaks `PkgTool.Core` (`BuildFSTree` "Sequence contains no elements") if any nested directory under `assets/` is added. Writing `pkg.gp4` via a custom `tools/make_gp4.py` script that emits the full `<rootdir>` tree cleanly solves nested asset packaging.
- `Makefile` copies `right.sprx` to `sce_sys/about/right.sprx` and builds `sce_sys/param.sfo` via `PkgTool.Core sfo_new` / `sfo_setentry`.

---

## 2. Live Data Sources & Formats Inspected

### 2.1 `Dinos17/FPKGi-Catalog-Hub`
Verified live HTTP 200 responses from `https://raw.githubusercontent.com/Dinos17/FPKGi-Catalog-Hub/main/ps4/*.json`:
- `games.json` (~377 KB), `dlc.json` (~2.1 KB), `homebrew.json` (~8.9 KB), plus `updates.json`, `ps1.json`, `ps2.json`, `psp.json`, `apps.json`, `themes.json`, `demos.json` (currently `{"DATA":{}}` placeholders, valid JSON).
- Format:
  ```json
  {
    "DATA": {
      "https://archive.org/download/.../Title%20[EU]%20[1.09].pkg": {
        "title_id": "CUSA10812",
        "region": "EUR",
        "name": "A Plague Tale: Innocence",
        "version": "01.09",
        "release": "11-15-2013",
        "size": 38209585152,
        "min_fw": "9.00",
        "cover_url": "https://.../CUSA10812.png"
      }
    }
  }
  ```
- README documents the exact BGFT failure on GitHub-hosted/redirecting `.pkg` URLs:
  `[BGFT] ERROR: [2239] Not supported extension. sceBgftServiceIntDebugDownloadRegisterPkg failed error: 80990033`, requiring direct-download fallback.

### 2.2 Alternate Catalog Sources
1. **`M3hmetSa1t/pegasus-ps4-collection-catalog`** (`pegasus-ps4-catalog.json`):
   - Top-level `{ "name", "version", "packages": [ ... ] }`.
   - Each package has `titleId`, `title`, `category`, `posterUrl`, `version`, `description` (multi-line containing `Region:`, `Version:`, `Min FW:`, `Size:`), `downloadSource`, and `downloadLinks: [{ "name": "...", "url": "..." }]` pointing to direct `archive.org` `.pkg` files.
2. **`huggingfacer04/ps4-games-database`** (`ps4_games_with_downloads.json` / `ps4_games_expanded.json`):
   - Top-level JSON array of `{ "name", "page_url", "download_links": { "mediafire": [...], "1file": [...], "other": [...] }, "total_links" }`.
   - Contains hoster/container links (`filecrypt.cc`, `1fichier.com`, `dlpsgame.com`) rather than direct `.pkg` URLs; parser will extract any direct `.pkg` links if present and otherwise skip/flag non-direct hoster entries cleanly without crashing.
3. **`e1z0/PS4-Games-Installer` compatible endpoint**:
   - Standard FPKGi JSON endpoint (`DATA` map), user-editable in Settings.

### 2.3 `GoldHEN/GoldHEN_Cheat_Repository`
Inspected live files: `json.txt` (~85 KB), `shn.txt` (~75 KB), `mc4.txt`, and `json/CUSA08126_01.20.json`:
- Index format (one entry per line): `<filename>=<Game Name>`
  - `json.txt`: e.g. `CUSA08126_01.20.json=Oddworld Soulstorm Enhanced Edition` -> raw file at `https://raw.githubusercontent.com/GoldHEN/GoldHEN_Cheat_Repository/main/json/<filename>`
  - `shn.txt`: e.g. `CUSA07708_02.00.shn=Monster Hunter World` -> raw file at `https://raw.githubusercontent.com/GoldHEN/GoldHEN_Cheat_Repository/main/shn/<filename>`
  - `mc4.txt`: e.g. `CUSA18723_01.13.mc4.xml=Elden Ring` -> raw file at `https://raw.githubusercontent.com/GoldHEN/GoldHEN_Cheat_Repository/main/mc4/<filename>`
- Cheat JSON schema:
  ```json
  {
    "name": "Oddworld Soulstorm Enhanced Edition",
    "id": "CUSA08126",
    "version": "01.20",
    "process": "eboot.bin",
    "mods": [
      { "name": "Max/Infinite Health", "type": "checkbox", "memory": [ ... ] }
    ]
  }
  ```
- Console drop paths: `/data/GoldHEN/cheats/json/<filename>`, `/data/GoldHEN/cheats/shn/<filename>`, `/data/GoldHEN/cheats/mc4/<filename>`.

### 2.4 `illusionyy/PS-Game-Patch`
Inspected GitHub tree (`git/trees/main?recursive=1`) and `patches/xml/Bloodborne-Orbis.xml`:
- Repository structure: `patches/xml/*.xml` (PS4 Orbis patches, e.g., `Bloodborne-Orbis.xml`) and `patches/xml_prospero/*.xml` (PS5). Note: GitHub API tree walk (`https://api.github.com/repos/illusionyy/PS-Game-Patch/git/trees/main?recursive=1`) returns all paths in a single cached request (avoiding N+1 API rate limits).
- XML schema:
  ```xml
  <Patch>
    <TitleID>
      <ID>CUSA00900</ID>
      <ID>CUSA00207</ID>
    </TitleID>
    <Metadata Title="Bloodborne" Name="30 FPS Fix (Proper Frame Pacing)" Note="..." Author="..." PatchVer="1.0" AppVer="01.09" AppElf="eboot.bin">
      <PatchList>...</PatchList>
    </Metadata>
  </Patch>
  ```
- Note on patch drop paths: GoldHEN reads XML patches from `/data/GoldHEN/patches/xml/<TITLEID>.xml`, while the project spec also specifies `/data/GoldHEN/patches/json/<TITLEID>.xml`. Writing the XML to `/data/GoldHEN/patches/json/<TITLEID>.xml` AND syncing to `/data/GoldHEN/patches/xml/<TITLEID>.xml` (and removing both on uninstall) satisfies both the specification and GoldHEN's runtime loader.

---

## 3. Architectural Conclusions

1. **Rendering & Platform**: Use direct `sceVideoOut` (double/triple-buffered 1920x1080 ARGB) + `libSceFreeType` + `libScePad` + `stb_image` behind a small `Platform` interface, allowing both the real PS4 `eboot.bin`/`.pkg` build and a headless/desktop host test harness for CI verification.
2. **HTTPS & Transfers**: Build `zlib` + `mbedTLS` (v2.28 LTS) + `libcurl` for OpenOrbis in CI (cached via `actions/cache`), bundle Mozilla CA roots in `assets/misc/cacert.pem` (extracted to `/data/SmackdLibrary/cacert.pem` after sandbox escape), enforce `SO_NOSIGPIPE` + `SIG_IGN`, and wrap musl `malloc`/`fopen` locks.
3. **Resilience**: Never crash on malformed/empty JSON, HTML error pages, missing fields, or offline starts. Cache all fetched catalogs, cheat indexes, and patch trees to `/data/SmackdLibrary/cache/` and serve stale cache when offline.

---

## 4. OpenOrbis Toolchain & Header Patches (CI-Pinned)

- **`include/osreldate.h` stub**: OpenOrbis targets `x86_64-pc-freebsd12-elf`, causing `libcurl`'s `curl.h` to unconditionally `#include <osreldate.h>`, which the OpenOrbis SDK omits; `tools/ci/setup_toolchain.sh` supplies `#define __FreeBSD_version 1200086`.
- **`IP_BIND_ADDRESS_NO_PORT` disabled in `curl/lib/cf-socket.c`**: OpenOrbis musl headers expose the Linux socket macro `IP_BIND_ADDRESS_NO_PORT` without `SOL_IP`, failing compilation on FreeBSD/PS4 where that Linux option does not exist.
- **FreeType `<proto-include.h>`**: OpenOrbis provides `libSceFreeType` prototypes through `<proto-include.h>` rather than standard `<ft2build.h>`, which only declares opaque types on the PS4 target.
