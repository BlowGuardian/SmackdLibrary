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
