# SmackdLibrary — `#Get Smackd`

Native PS4 C++17 / OpenOrbis FPKG catalog browser, downloader, BGFT installer, GoldHEN patch/mod manager, and cheat repository client (`TITLE_ID: SMKD00001`, `CONTENT_ID: IV0000-SMKD00001_00-SMACKDLIBRARY000`, target firmware 9.00–11.00).

> **Notice — Hosts Nothing / Link Rot**
>
> `SmackdLibrary` is purely an index client and package installer. It **hosts no packages, keys, patches, or cheats**. All entries come from public community JSON catalogs and repositories configured in `/data/SmackdLibrary/sources.json`. Third-party catalogs and file hosts frequently rate-limit, expire, or go offline.

---

## Features & 14 Tabs

- **Commercial & Homebrew Catalogs**: `Games`, `Updates`, `DLC`, `PS1`, `PS2`, `PSP`, `Apps`, `Themes`, `Demos`, `Homebrew` — backed by bundled default sources (`Dinos17/FPKGi-Catalog-Hub`), conditional HTTP caching (`ETag` / `Last-Modified` / `304`), and automatic `OFFLINE CACHE` stale fallback.
- **Opt-In Alternate Coverage**: Settings includes toggleable alternate game catalogs (`Pegasus Collection`, `HuggingFace DB`, and LAN/`e1z0` server) with coverage & hoster warnings, merged/deduped by Title ID (largest file size, newest version, source priority).
- **Lean Memory Model**: Slab-backed string storage (`CatalogSnapshot::slab`), interned URL prefixes/regions/genres/categories, packed 10-byte Title IDs, and disk-packed lazy sidecars for descriptions & screenshots (loaded only on Detail open).
- **Grouping & Update Evaluation**: Game detail links Updates and DLC automatically (`Needed`, `Installed`, `Not Needed`, `Backport`, `Blocked` vs console firmware + `/user/appmeta/<TID>/param.json`), plus one-step `Game Only` / `Game + Update` / `Game + Update + DLC` queuing.
- **Parallel Downloader & BGFT Auto-Fallback**: Adaptive 4–16 connections per host, `206` + `Content-Range` + `ETag` `.part` resume across reboot, `sceAppInstUtilGetFreeSize` pre-flight space guard, SHA-256 verification, Internal (`/user/data/SmackdLibrary/dl/`) or USB (`/mnt/usb0/SmackdLibrary/dl/`), plus automatic recovery when remote BGFT registration hits `0x80990033` (redirecting URLs such as GitHub Releases).
- **Mods Tab**: Browses `illusionyy/PS-Game-Patch` XML patches (`60fps`, resolution, aspect fixes), inspects XML metadata, and installs/uninstalls to `/data/GoldHEN/patches/json/<TITLEID>.xml` and `/data/GoldHEN/patches/xml/<TITLEID>.xml`.
- **Cheats Tab**: Browses `GoldHEN/GoldHEN_Cheat_Repository` (`json.txt`, `shn.txt`, `mc4.txt`), matches installed PS4 titles first, previews cheat names, and installs/deletes files under `/data/GoldHEN/cheats/{json,shn,mc4}/`.
- **Installed Tab**: Scans `/user/appmeta/`, `/system_data/priv/appmeta/`, `param.json`, and `param.sfo` to Launch, find Updates/DLC/Mods/Cheats, or Uninstall titles.

---

## GoldHEN Installation

1. Ensure your PS4 (FW 9.00–11.00) is running **GoldHEN**.
2. Copy `SmackdLibrary_v01.00.pkg` to the root of a FAT32/exFAT USB drive (or serve via Remote Package Installer).
3. On PS4: **GoldHEN -> Debug Settings -> Package Installer -> Install `SmackdLibrary_v01.00.pkg`**.
4. Launch **SmackdLibrary** from the PS4 Home Screen (`Circle` exits cleanly back to XMB).

### GoldHEN Paths Used

| Feature | PS4 Path | GoldHEN Requirement |
|---|---|---|
| App config, sources & cache | `/data/SmackdLibrary/` | Standard `/data` sandbox |
| Internal PKG staging | `/user/data/SmackdLibrary/dl/` | GoldHEN libjbc / sandbox |
| External USB PKG staging | `/mnt/usb0/SmackdLibrary/dl/` | FAT32 / exFAT drive in `usb0` |
| Game Patches (Mods tab) | `/data/GoldHEN/patches/json/<TITLEID>.xml` & `/data/GoldHEN/patches/xml/<TITLEID>.xml` | Enable **Game Patches Plugin** in GoldHEN Settings |
| Cheats (Cheats tab) | `/data/GoldHEN/cheats/{json,shn,mc4}/` | Hold **SHARE** (or GoldHEN cheat shortcut) in-game to toggle cheats |
| Diagnostics & frame-time log | `/data/SmackdLibrary/smackd.log` | Written automatically at runtime |

---

## Source Management & Catalog JSON Format

Sources are initialized automatically on first launch to `/data/SmackdLibrary/sources.json` and can be added, edited, toggled, reordered, retried, or reset to defaults inside **Settings -> Manage Catalog Sources**.

Standard FPKGi object format supported per catalog source (`DATA` object or `packages` array):

```json
{
  "DATA": {
    "https://example.com/CUSA00000_v1.00.pkg": {
      "title_id": "CUSA00000",
      "name": "Example Title",
      "version": "01.00",
      "region": "EUR",
      "release": "11-15-2024",
      "size": 1000000000,
      "min_fw": "9.00",
      "cover_url": "https://example.com/covers/cusa00000.png",
      "backport": false,
      "online": "offline",
      "description": "Optional summary loaded lazily from disk sidecar",
      "genres": ["Action"],
      "screenshots": []
    }
  }
}
```

- Every field is treated as optional (entries missing valid `title_id` or `url`/`name` increment `skipped` safely).
- `category` is derived strictly from the configured source rather than trusting entry fields.
- Default `online` is `unknown` (`ONLINE ?`) — entries are never silently assumed safe.

---

## Online Play Caveats

- Jailbroken consoles **should not connect to official PSN servers**.
- `ONLINE RISKY` indicates multiplayer/PSN-dependent modes or server checks that can fail or flag a console on spoofed firmware or mismatched `CUSA` regions.
- `OFFLINE` indicates single-player / local play verified offline; `ONLINE ?` means connectivity risk is unspecified in the source metadata. Use `Triangle -> Search & Filters` for the one-tap `Offline Only` filter.

---

## Building from Source (OpenOrbis + GitHub Actions)

GitHub Actions (`.github/workflows/build.yml`) builds automatically on pushes to `main` and release tags (`v*`):
1. Caches OpenOrbis PS4 Toolchain (`v0.5.4`), `PkgTool.Core` (.NET 8), `ps4-libjbc`, `zlib 1.3.1`, `mbedTLS 2.28.8`, and `libcurl 7.88.1` via `tools/ci/setup_toolchain.sh`.
2. Compiles and runs all host unit, memory-ceiling, and workflow suites (`make host-test`).
3. Cross-compiles `eboot.bin` (`clang++` FreeBSD/Orbis target) and packages `dist/SmackdLibrary_v<VERSION>.pkg` via `tools/make_gp4.py` + `PkgTool.Core`.
