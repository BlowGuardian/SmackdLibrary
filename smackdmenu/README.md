# #Get Smackd v6.9.420

Pink and blue old-school GTA V 1.57 PS4 menu (GoldHEN plugin PRX).

Forked from the OptiMenu-Classic source in `Desktop\AI\GTA\OptiMenu-Classic-source`
and rebranded for the Smackd Mod Loader.

## Features

- `Smackd Specials`: Super Jump, Explosive Melee, Auto Heal, Infinite Ability, Heal & Armor, Clear Wanted Level.
- `Smackd Mods`: Self Tweaks, Vehicle Tweaks, Weapon Tweaks, World Tweaks, HUD Overlays.
- Full classic menu tree: Player, Network, Protections, Teleport, Weapon, Vehicle, Spawner, World, Miscellaneous, Settings.
- `Smackd Style`: animated pink/blue header, six palettes.
- Opens in game with **L1 + Circle**.
- Saves config in `/data/GetSmackd/config.json`, log in `/data/GetSmackd.log`.

## Build

Needs the OpenOrbis PS4 toolchain v0.5.4 plus the GoldHEN Plugin SDK
(`libGoldHEN_Hook.a`, `crtprx.o`, includes under `include/GoldHEN`).

```bash
bash smackdmenu/build.sh
# output: smackdmenu/build/GetSmackd.prx
```

## Install

Copy `GetSmackd.prx` to `/data/GoldHEN/plugins/GetSmackd.prx` and add it under
`[CUSA00419]` (or `[CUSA00411]`) in `/data/GoldHEN/plugins.ini`, or copy the mod
folder to `/data/SmackdModLoader/mods/CUSA00419/` and use the Smackd Mod Loader app.

## Notes

- Native addresses are the GTA V PS4 v1.57 addresses used by the OptiMenu-Classic source.
- Only the US GTA V title ID (CUSA00419) is bundled with the loader; the PRX can be added for other regions in `plugins.ini`.
- Not tested on a console from here.
