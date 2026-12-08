# FFController

![FFController](images/header.jpg)

Xbox controller support for the PC version of **Freedom Fighters** (Epic Games Store), plus a HUD that is readable on modern screens, an over-the-shoulder camera and adjustable gameplay tweaks. It is one DLL and one settings file, and it doesn't change any of the game's own files.

## Features

- Full controller support: movement, aiming, squad orders, menus and the map
- On-screen prompts show Xbox buttons instead of keyboard keys
- HUD, text and menus scaled up for high-resolution screens, with a separate crosshair size
- Picture no longer runs off the screen when Windows display scaling is on
- Over-the-shoulder camera; tap the left stick to switch shoulder
- Your character is hidden during precision aim so he doesn't block the view
- Bullets go where the crosshair points, from either shoulder
- Adjustable weapon spread, damage, enemy damage, enemy spread, tracers and impact flash
- Every feature can be changed or switched off in `FFController.ini`

![Features](images/features.jpg)

## Installing (players)

1. Download `FFController_v1.8.zip` from [Releases](https://github.com/HerbalZebra/FFController/releases) (not the green Code > Download ZIP button, which is source code only).
2. Extract `xinput9_1_0.dll` and `FFController.ini` into the game folder, next to `Freedom.exe`
   (usually `C:\Program Files\Epic Games\FreedomFighters`).
3. Connect your controller and start the game.

To uninstall, delete `xinput9_1_0.dll`, `FFController.ini` and `FFController.log` from the game folder.

Tested on the Epic Games Store version at 2560x1440 with an Xbox controller. Other versions are untested.

## Controls

| Button | Action | Button | Action |
|---|---|---|---|
| Left stick | Move | Right stick | Aim |
| RT | Fire | LT | Precision aim |
| A | Jump | RB | Use / interact |
| X | Squad: follow | LB | Crouch |
| Y | Squad: attack | R3 | Melee |
| B | Squad: defend | L3 tap | Switch shoulder |
| Back | Map | L3 hold | Drop item |
| Start | Pause | | |

Change them under `[GameButtons]` in `FFController.ini`.

## Gameplay changes are on by default

The included settings make the game easier than the original. To keep the original balance and only use the controller, display and camera features, set these in `FFController.ini`:

| Section | Setting | Included | Original |
|---|---|---|---|
| `[Weapons]` | `Damage` | 1.5 | 1 |
| `[Weapons]` | `Spread` | 0 | 1 |
| `[Weapons]` | `Tracers` | 0 | 2 |
| `[Weapons]` | `HitFlash` | 0 | 1 |
| `[Enemies]` | `DamageToYou` | 0.5 | 1 |

For the original camera, set `ShoulderOffset=0`, `Distance=1` and `HidePlayerWhenAiming=0` under `[Camera]`.

## What the DLL does

- The game loads `xinput9_1_0.dll` from its own folder. The DLL passes controller calls on to the real XInput in the Windows system folder.
- It changes a small number of bytes and function pointers **inside the running game's memory** with `VirtualProtect`, to feed in the sticks and buttons and to adjust the HUD, camera and weapons.
- The memory changes check the original bytes or pointers first and are skipped if they don't match.
- It has **no network code** and starts no other programs. The only file it writes is `FFController.log` in the game folder, a short text log for troubleshooting.

Loading a DLL from the game folder and patching memory is how most game fixes work, and it is why some antivirus programs may flag it.

## Building

You need MinGW-w64 for 32-bit Windows. On Linux or WSL (Ubuntu/Debian):

```
sudo apt install gcc-mingw-w64-i686
cd src
sh build.sh
```

The output is `src/xinput9_1_0.dll`.

## Repository layout

- `src/` - source (one C file), export list and build script
- `FFController.ini` - default settings
- `images/` - artwork for this page

## Credits

Freedom Fighters is by IO Interactive. This is an unofficial fan mod, not connected with IO Interactive, Epic Games or Microsoft, and it contains no game files. Made with AI assistance (Claude).

## Changelog

- **v1.8** - First public release.
