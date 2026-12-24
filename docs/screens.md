# SmackdLibrary — Screens & Navigation Map

All screens share the 1920x1080 single-pass z-ordered pipeline (`Background -> Content -> Chrome -> Overlay -> Toast`), DS4 deadzone/repeat model (`src/input.cpp`), and controller rules:
- `Cross`: Activates focused item (never activates on focus alone)
- `Circle`: Backs out one level via `backStack` (closes active overlay first; exits cleanly from root `Home`)
- `Triangle`: Opens `OptionsOverlay` from any screen
- `L1` / `R1`: Cycles across all 14 tabs (`Games` .. `Settings`)
- `L2` / `R2`: Jumps 5 tabs backward / forward with wrap-around

---

## Screen State & Transition Table

| Screen / Overlay | State Fields (`AppState`) | Entry Transitions | Exit / Child Transitions |
|---|---|---|---|
| **Home** (`ScreenId::Home`) | `homeFocus` (0..7), `status` strip, `activeTab` | Initial screen at boot; `Options -> Go to Home`; `Circle` back from top-level Browse/About | `Cross` on Quick Actions -> pushes `Home`, switches to target tab (`Browse` or `Settings`) or pushes `About`; `Circle` -> clean exit |
| **Tab Bar** (`RenderChrome`) | `activeTab` (0..13), `tabScrollOffset` (8 visible slots) | Always visible in Chrome layer | `L1`/`R1` cycles 1 tab; `L2`/`R2` jumps 5 tabs; `Settings` tab opens `Settings` screen, all other 13 tabs open `Browse` |
| **Browse** (`ScreenId::Browse`) | `gridFocus` (0..4999), `gridTopRow`, `gridMode` (`Normal`, `Loading`, `Empty`, `Error`), `syntheticItems` | `Cross` from Home quick action; `L1/R1/L2/R2` onto any content tab; `Options -> Browse: *` | `D-Pad/Stick` moves 6-col virtualized cursor (wraps at edges); `Square` toggles favorite; `Cross` -> pushes `Browse`, enters `Detail`; `Circle` -> `PopScreen` |
| **Detail** (`ScreenId::Detail`) | `detailButtonFocus` (`0=Download`, `1=Install`, `2=Details`), selected `gridFocus` item | `Cross` on a tile in `Browse` | `Up`/`Down` moves action button focus; `Cross` triggers action toast (M4 hook); `Circle` -> returns to `Browse` keeping `gridFocus` |
| **Settings** (`ScreenId::Settings`) | `settingsFocus`, `settingsScroll`, `settingsRows` (`Sources`, `Downloads`, `Appearance`, `About`) | `Cross` on Home `Settings` card; `L1/R1/L2/R2` onto `Settings` tab; `Options -> Open Settings` | `Up`/`Down` skips section headers; `Cross` opens `Sources`, triggers refresh, toggles/cycles config, opens `OnlineInfo` or `About`; `Circle` -> `PopScreen` |
| **Sources** (`ScreenId::Sources`) | `sourcesFocus`, `sourcesActionFocus` (0..8), `sources`, `catalog->sources` diagnostics | `Cross` on Home `Sources & Cache`; `Cross` on Settings `Manage Catalog Sources`; `Options -> Sources & Diagnostics` | `Up`/`Down` picks source; `Left`/`Right` picks action (`Toggle`, `Edit URL`, `Move Up`, `Move Down`, `Delete`, `Retry All`, `Clear Cache`, `Add Source`, `Restore Defaults`); `Circle` -> `PopScreen` |
| **Filters** (`ScreenId::Filters`) | `filtersFocus` (0..8), `searchQuery`, per-tab `TabFilterConfig` | `Options -> Search & Filters` | `Cross` edits Search (120ms debounce) or cycles Region / FW / Backport / Online / Installed / Size / Sort; `Square` resets tab filters; `Circle` -> `PopScreen` |
| **OnlineInfo** (`ScreenId::OnlineInfo`) | Static guide | `Detail -> Online Play Risk Info`; `Settings -> Online Play Risk Info`; `Options -> Online Play Risk Info` | Explains PSN access, FW spoofing, region-matched CUSA, and `OFFLINE` / `ONLINE RISKY` / `ONLINE ?` badges; `Circle` -> `PopScreen` |
| **Queue** (`ScreenId::Queue`) | `queueFocus`, `queueActionFocus` (0..7), `queueSnapshot`, `queueThroughputBps`, `bgftAvailable` | `Home -> Download Queue`; `Detail` after queuing; `Options -> Download & Install Queue` | Separate Download & Install (BGFT) progress bars, aggregate throughput, `Pause/Resume`, `Retry`, `Cancel`, `Move Up/Down`, `Dest (Int/USB)`, `Launch`, `Uninstall`; `Circle` -> `PopScreen` |
| **BundleSelect** (`OverlayId::BundleSelect`) | `bundleChoiceFocus` (0..2) | `Detail -> Install (Game / +Upd / +DLC)` | `Cross` enqueues `Game Only`, `Game + Needed Update`, or `Game + Needed Update + Uninstalled DLC` and opens `Queue`; `Circle` cancels |
| **About** (`ScreenId::About`) | Static version, `SMKD_BUILD_COMMIT`, credits, non-hosting notice | `Cross` on Home `About` card; `Cross` on Settings `Open About`; `Options -> Open About` | `Circle` -> `PopScreen` |
| **OptionsOverlay** (`OverlayId::Options`) | `optionsFocus` (0..7) | `Triangle` on any screen | `Cross` executes (`Go to Home`, `Browse: Normal/Loading/Empty/Error`, `Open Settings`, `Open About`, `Close`); `Circle`/`Triangle` closes overlay |
| **KeyboardOverlay** (`OverlayId::Keyboard`) | `oskNativeActive`, `oskBuffer`, `oskRow`, `oskCol`, `oskTargetSettingRow` | `Cross` on any `SettingRowKind::Text` row in `Settings` | PS4 `sceImeDialog` (or fallback OSK): Confirm saves `oskBuffer` to target row & restores `settingsFocus`; Cancel restores `settingsFocus` unchanged |
