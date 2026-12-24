# SmackdLibrary v01.10 Release Notes (Draft — Pending Hardware & Memory Gate)

> **Status**: Hold release tag (`v01.10`) and version bump (`01.00` -> `01.10`) until the physical PS4 console verification checklist passes in `docs/gates.md`.

## Highlights
- **Lean Slab Catalog & Binary Sidecars**: Re-architected `CatalogEntry` onto a contiguous `StringSlab` with interned URL host prefixes, fixed inline genre/source arrays, flat sorted `byTitleId` lookup, and sequential binary sidecars loaded strictly on Detail open (`< 64 MB` VmRSS at 6,000 real-shaped entries).
- **Opt-In Alternate Sources**: Wired `Alt Source: Pegasus Catalog`, `Alt Source: HuggingFace DB`, and `Alt Source: Local/e1z0 Server` toggles into **Settings -> Sources** with explicit coverage & reliability warnings.
- **GoldHEN Mods Tab**: Browse `illusionyy/PS-Game-Patch` tree, inspect XML patch toggles (60fps / resolution / aspect), and install/uninstall to `/data/GoldHEN/patches/json/<TITLEID>.xml` and `/data/GoldHEN/patches/xml/<TITLEID>.xml`.
- **GoldHEN Cheats Tab**: Fetch `GoldHEN/GoldHEN_Cheat_Repository` (`json.txt`, `shn.txt`, `mc4.txt`), sort installed titles first, preview cheat mod names, and install/delete under `/data/GoldHEN/cheats/{json,shn,mc4}/`.
- **Installed Titles Tab**: Scan `/user/appmeta/`, `/system_data/priv/appmeta/`, `param.json`, and `param.sfo` to Launch, inspect folder paths, find Updates/DLC/Mods/Cheats, and Uninstall packages.
- **Hardware Telemetry**: Added live download & BGFT install max-frame-time tracking (`dlMaxFrameUs`, `instMaxFrameUs`) to the Queue header HUD and `/data/SmackdLibrary/smackd.log`.
