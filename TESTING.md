# SmackdLibrary — Console Testing Checklist

## Milestone 1 — Skeleton & Packaging
- [ ] Install `SmackdLibrary_v01.00.pkg` via GoldHEN Debug Settings → Package Installer.
- [ ] Verify Home Screen icon (`icon0.png`) shows crisp shelf/"S" mark + `#Get Smackd` without corruption or alpha artifacts.
- [ ] Verify launch splash (`pic1.png` / `splash.png`) displays dark theme with `#Get Smackd` watermark cleanly at 1920x1080.
- [ ] Confirm `/data/SmackdLibrary/smackd.log` is created and Circle exits cleanly back to the PS4 XMB without CE-34878-0.

## Milestone 2 — UI Shell, 14 Tabs, Virtualized Grid & Settings
- [ ] **Home Screen**: Verify `SmackdLibrary` title, `#Get Smackd` watermark, status strip (FW version, `/user` free space, network status, source count, installed count), and 8 Quick Action cards render cleanly with animated `3px` accent focus ring.
- [ ] **Tab Bar**: Verify all 14 tabs (`Games` through `Settings`) scroll horizontally; test `L1`/`R1` single-step wrap and `L2`/`R2` 5-tab jump.
- [ ] **Browse Grid (5,000 synthetic rows)**: Hold D-Pad and Left Stick Up/Down/Left/Right; confirm initial delay (~350ms) followed by smooth repeat scrolling at 60fps with zero stutter and right-hand Detail Panel updating immediately.
- [ ] **Detail Panel & Actions**: Press `Cross` on a tile to focus `Download` / `Install` / `Details`; press `Square` to toggle Favorite; press `Circle` to return focus to the grid without losing scroll position.
- [ ] **Loading / Empty / Error States**: Press `Triangle` → select `Browse: Loading State`, `Browse: Empty State`, and `Browse: Error State`; verify readable states render cleanly and `Normal` restores the 5,000-row grid.
- [ ] **Settings & `sceImeDialog`**: Navigate to `Settings`; test Toggle rows, Cycle rows (`Download Destination`, `Max Parallel Connections`), and `Games Catalog URL` text row. Confirm `sceImeDialog` opens, and both Confirm and Cancel return focus to the exact row.
- [ ] **About Screen**: Open `About` from Home, Settings, or Options; confirm version `01.00`, build commit hash, credits, and the `"hosts nothing, catalogs can rot"` notice are clearly visible, and `Circle` backs out cleanly.

## Milestone 3 — Catalog Engine, Caching, Search & Update Evaluation
- [ ] **Cold Boot with No Cache**: Delete `/data/SmackdLibrary/cache/` and `/data/SmackdLibrary/sources.json`, launch `SmackdLibrary` online. Verify `/data/SmackdLibrary/sources.json` is created with bundled defaults, catalogs fetch on the background worker thread without stuttering the Home UI, and `Games` populates immediately with zero setup.
- [ ] **Airplane Mode / Offline with Cache**: After one online fetch, disable PS4 network (`Settings -> Network -> Connect to the Internet = OFF`) and relaunch. Verify `OFFLINE CACHE` badge appears in the header and cached catalogs load immediately with zero crash.
- [ ] **Deliberately Malformed Source**: In `Settings -> Manage Catalog Sources`, add or edit a source URL to point to an HTML page or truncated JSON, then `Retry All`. Verify the app does not crash, `Sources & Diagnostics` displays the non-zero `skipped` / parse error count, and healthy sources remain browsable.
- [ ] **Search Over the Real Catalog**: Open `Triangle -> Search & Filters`, search by partial name, accented characters, and `CUSA` Title ID via `sceImeDialog`. Verify 120 ms debounce responsiveness, prefix results ranked before substring matches, true match count vs 200-item display cap, and per-tab filter/sort persistence across relaunch.
- [ ] **Grouping, Update Verdicts & Online Badges**: Focus a game with updates/DLC, press `Cross` to inspect linked updates (`Needed` / `Installed` / `Not Needed` / `Backport` / `Blocked`) and installed DLC greyed out; verify `OFFLINE` / `ONLINE RISKY` / `ONLINE ?` badges and `Online Play Risk Info` sheet.

## Milestone 4 — Covers, Downloader, Queue & BGFT Install
- [ ] **Async Covers & Smooth Scrolling**: Scroll rapidly through `Games`; confirm placeholder shows smoothly without flicker while loading, covers appear once decoded, and scrolling stays at 60fps.
- [ ] **End-to-End Real Game Install**: Select a base game (`Game Only` or `Game + Update + DLC`), observe separate Download vs BGFT Install progress bars in `Queue`, confirm game installs, and verify `Launch` (`sceAppInstUtilLaunchApp`) and `Uninstall` (`sceAppInstUtilAppUnInstall`).
- [ ] **0x80990033 GitHub-Hosted PKG Fallback**: Queue a GitHub-hosted `.pkg` (redirecting URL, e.g. Homebrew tab). Verify `smackd.log` records `0x80990033`, Queue switches automatically to direct ranged download to `.part`, verifies `\x7FCNT`, registers locally with BGFT, and completes install.
- [ ] **Pause -> Reboot -> Resume**: Pause an active download in `Queue` (verify `.part` stays on disk), reboot or exit/relaunch `SmackdLibrary`, verify item resumes from `.part` via HTTP `206` + `Content-Range` / `ETag` validation.
- [ ] **USB Destination**: Toggle destination to `/mnt/usb0/SmackdLibrary/dl/` (per-item or in Settings) with a FAT/exFAT drive inserted on `usb0` and confirm download writes to USB.
- [ ] **Deliberate No-Space Refusal**: Queue a large title when free space is below required size; confirm pre-flight `sceAppInstUtilGetFreeSize` check refuses before starting transfer with `[DISK]` error.
- [ ] **SHA-256 Hash-Mismatch Rejection**: Point a test catalog entry at a `.pkg` with a mismatched `sha256` field; verify downloader rejects and deletes the file with `[HASH]` error.
- [ ] **No GoldHEN / BGFT Banner**: Test on un-jailbroken / non-BGFT environment (if applicable); verify Install actions are disabled cleanly with explanatory banner.
- [ ] **Hardware Frame Time During Download & BGFT Install**: Observe the top-right header & Queue header (`DL max X.XXms / BGFT max Y.YYms`) while actively downloading and installing via BGFT, and verify `dlMaxFrameUs` / `instMaxFrameUs` recorded in `/data/SmackdLibrary/smackd.log` stay <= 16.67 ms (60fps target).

## Milestone 5 — Mods, Cheats, Installed Tab & Release
- [ ] **Settings Opt-In Alternate Sources**: Toggle `Alt Source: Pegasus Catalog`, `Alt Source: HuggingFace DB`, and `Alt Source: Local/e1z0 Server` in `Settings`, confirm coverage warnings are visible, and verify `sources.json` persists enabled state.
- [ ] **Mods Tab (`illusionyy/PS-Game-Patch`)**: Open `Mods`, inspect a title XML (`60 FPS` / resolution / `AppVer`), press `Install XML`, and verify `<TITLEID>.xml` is written to `/data/GoldHEN/patches/json/` and `/data/GoldHEN/patches/xml/`. Press `Delete XML` to confirm removal, and check GoldHEN Patches Plugin on-screen note.
- [ ] **Cheats Tab (`GoldHEN_Cheat_Repository`)**: Open `Cheats`, toggle `Filter: INSTALLED`, `View Cheats` to inspect cheat names, `Install Cheat` to write JSON/SHN/MC4 under `/data/GoldHEN/cheats/{json,shn,mc4}/`, and launch the game using GoldHEN's in-game Cheat Menu (`SHARE`).
- [ ] **Installed Tab**: Open `Installed`, verify installed games from `/user/appmeta/<TID>` + `param.sfo` appear with size/version and `[UPDATE AVAIL]` / `[MODDED]` / `[CHEATS]` tags, test `Launch`, `Find Updates`, `Find Mods`, `Find Cheats`, and `Uninstall`.



