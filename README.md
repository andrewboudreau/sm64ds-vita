# sm64ds-vita

An unofficial native PlayStation Vita port of Super Mario 64 DS, built from the community
decompilation. It is not affiliated with or endorsed by Nintendo or Sony.

> **This repository contains no game.** It has no ROM, no Nintendo code or assets, and no
> builds. The game code comes from the decompilation, and the game's data is read when the app
> runs from a cartridge dump you make yourself. Please don't ask for ROMs or prebuilt packages,
> and don't share packages you build: they contain the compiled game.

## Where the game code comes from

The game code is the [Super Mario 64 DS decompilation](https://github.com/tangosdev/sm64ds-decomp),
included here as the `decomp/` git submodule and pinned to commit
[`bddb9d36a`](https://github.com/tangosdev/sm64ds-decomp/tree/bddb9d36a60ef712d8805583c31c4d77381b5fbb).
The build only reads it. `tools/portify.py` copies it into `build/` and makes the changes GCC and the
Vita need, each listed in `tools/portify_fixes.py`. Nothing in this repository was taken from the
cartridge.

Much of the game's initialised data exists only in the ROM. `tools/gen_romdata.py` emits empty storage
and a table of where each piece lives. At startup the app opens your ROM, decompresses its code
images and copies that data into place (`port/sdk/romload.c`).

## Status

The game is playable on a real Vita: boot, menus, the castle, levels, sound and saving work, and
Bob-omb Battlefield has been played through to the King Bob-omb star. Every level loads. It is still
early: expect crashes and visual glitches. A crash leaves a dump in `ux0:data/` that
`.\tools\vita.ps1 crash` turns into a stack trace.

## You need

- A PS Vita with HENkaku/Ensō, and `libshacccg.suprx` extracted with
  [ShaRKF00D](https://github.com/Rinnegatamante/ShaRKF00D) (vitaGL compiles its shaders on the Vita).
- A dump of your own **Super Mario 64 DS (Europe)** cartridge, game code `ASMP`.
- Docker, for the dated VitaSDK image in `compose.yaml`. On Windows, PowerShell for `tools/vita.ps1`.

## Build and install

```sh
git clone --recursive <this repository>
cd sm64ds-vita
docker compose run --rm sdk          # or .\tools\vita.ps1 build
```

This produces `build/vita/sm64ds.vpk`. Install it with VitaShell, then copy your dump to
`ux0:data/sm64ds/rom.nds`.

For your own use only, `.\tools\vita.ps1 package path\to\rom.nds` builds
`build/private/sm64ds-private.vpk` with the ROM inside the app. It stays in the gitignored `build/`.

## Controls

| Vita | DS |
|---|---|
| Circle / Cross / Triangle / Square | A / B / X / Y |
| L / R, START, SELECT | L / R, START, SELECT |
| D-pad or left stick | D-pad |
| Front touch screen | Touch screen |
| SELECT + R | Swap the screens |
| SELECT + L | One screen / both screens |

## Developing on a Vita

`tools/vita.ps1` builds, deploys over FTP, launches, presses buttons, captures the screen over USB
video, and reads logs and crash dumps. It talks to
[VitaCompanion](https://github.com/devnoname120/vitacompanion) and the
[USB video plugin](https://github.com/xerpi/vita-udcd-uvc). Put your Vita's IP address in a `.vita-ip`
file in the repository root (gitignored), or set `VITA_IP`. The script's header lists its commands.

## Layout

```
decomp/     the decompilation (submodule, read-only)
platform/   the DS hardware stand-in and Vita shell, adapted from mkds-vita
port/       SM64DS glue: SDK replacements, ROM loader, symbol lists
tools/      portify, ROM-data generator, device control
cmake/      the game library and the Vita app
tests/      first-phase hardware tests (display probe)
PLAN.md     plan and status log
```

## Credits

- The [Super Mario 64 DS decompilation](https://github.com/tangosdev/sm64ds-decomp) and everyone in
  its CREDITS.md.
- [mkds-vita](https://github.com/PupueStudios/mkds-vita) (MIT): `platform/` is adapted from it, see
  `platform/LICENSE.mkds-vita`.
- [VitaSDK](https://vitasdk.org), [vitaGL](https://github.com/Rinnegatamante/vitaGL), VitaCompanion and
  the USB video plugin.

## License

The code in this repository is MIT licensed (`LICENSE`). `platform/` keeps mkds-vita's MIT notice. The
decompilation is under its own license. Super Mario 64 DS and its contents belong to Nintendo.
