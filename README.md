# Medal of Honor: Underground (PS1) VR

An unofficial mod that lets you play **Medal of Honor: Underground for the PlayStation (2000)** in virtual reality on
PC. The program runs the original game code and redraws the world in true stereoscopic 3D: look wherever you like, aim
and shoot with your hand, reload your weapons by hand, take grenades and Molotov cocktails from your belt and throw them
with your arm, light the bottle's rag with a lighter, look through the sniper scope, take photos with the camera and
steer mounted guns with both hands. Missions, enemies, damage and rules are the original game's.

> A fan project, not affiliated with or endorsed by Electronic Arts or DreamWorks Interactive. "Medal of Honor" is a
> trademark of its respective owners. This repository does **not** contain the game or any part of it.

☕ **Enjoying this mod?** If you'd like to say thanks, you can buy me a coffee on [Ko-fi](https://ko-fi.com/migcar69). Every coffee keeps the next PS1 game coming to VR. Thank you!

## Requirements

- **Your own copy of the game**: Medal of Honor: Underground, **US release (SLUS-01270)**, as a `.cue` + `.bin` disc
  image made from your CD. Other releases do not work: the program tells you at startup.
- Windows 10/11 64-bit, a DirectX 11 graphics card.
- A PC VR headset with two motion controllers and an **OpenXR runtime** (SteamVR, or the Meta / Oculus PC app for
  Meta headsets). Tested with **PS VR2** (Sense controllers, through SteamVR). Controller profiles are also set up for
  Meta Quest / Rift (Touch), Valve Index and HTC Vive.

No PlayStation BIOS is needed. The VR hands are drawn by the program itself: no extra downloads.

## Installation

1. Download the zip from the [Releases](../../releases) page and extract it to a folder.
2. Copy your disc image (`.cue` and `.bin`) into the same folder.
3. Start your VR runtime, turn on the headset and controllers, then run **`Play in VR.bat`**.

## Controls

| Controller | Action |
|---|---|
| Head | look anywhere, up and down too |
| Left stick | walk and strafe relative to where you look (fully pushed: run) |
| Weapon hand (right by default) | holds the weapon: the shot goes where the barrel points |
| Trigger | fire |
| Other hand, grip | hold long guns by the fore-end; work the Winchester's pump after each shot |
| Belt (right hip) | grenades and Molotov cocktails hang there: reach one with either hand and squeeze the grip to take it; swing your arm and **open the grip** to throw. After a quick throw your previous weapon comes back |
| Molotov cocktail | a lit trench lighter appears in your other hand: bring its flame to the rag to light it. Only a lit bottle can be thrown |
| Reload (option MANUAL) | with your free hand: take the magazine out, take a new one from the pouch at your hip and push it in (and work the cocking handle where the gun has one); the Winchester is loaded shell by shell; the Big Joe 5 crossbow is cocked with its windlass and loaded with a dart from the quiver at your hip |
| Sniper rifle | look through the scope: it magnifies, and the reticle's centre is where the shot lands |
| Camera | the trigger takes a photo; hold it up to your eye to use the viewfinder |
| Mounted guns | grab the two yellow cubes behind the gun with both hands (or press X next to it) and steer it with your hands; either trigger fires |
| Right stick left / right | snap turn (in the options: 30°, 45°, smooth or none) |
| Right stick up / down | next weapon / Select |
| A | jump |
| B | crouch |
| X | use (doors, switches); reload when the option is AUTOMATIC |
| Y | next weapon (grenades and bottles stay on the belt) |
| Left stick click | short: pause; held: VR options |
| Right stick click | short: save your game where you are (load it from the VR options); held: recentre the view |
| Walking around the room | your character follows you, with the game's collisions |

Menus, briefings and cutscenes appear on a virtual screen in front of you: the sticks work as the D-pad, A or the
trigger confirm, B goes back.

## VR options

Open them with X in a menu, or by holding the left stick click. They are saved in `vr_options.ini`.

| Option | Choices |
|---|---|
| Weapon hand | right / left |
| Aiming laser | off / on (a ray from the barrel and a dot where the shot lands) |
| Right stick turning | snap 30° / snap 45° / smooth / none |
| Game HUD | on / off |
| HUD position | normal / near / far (a panel below your view), or **left palm**: turn your left palm towards your face to read the compass with your health and the ammunition |
| Brightness | original / +1 ... +4 |
| Long guns | **2 hands**: hold rifles, submachine guns and the crossbow with both hands, or the barrel sinks. **1 or 2 hands**: one hand keeps the gun level too. The bazooka always rests on your shoulder |
| Reload | **manual**: reload with your hands (see Controls). **automatic**: X reloads, as in the original game |
| Hits loosen grip | on / off: a burst of hits makes your front hand lose its hold on a long gun |
| Load save | the games you saved with the right stick click, with their pictures |

While you play, a window on the desktop shows a view from your head (handy for recording videos); closing it closes the
game.

## Building from source

You need Visual Studio 2022 (C++) and CMake 3.20 or later:

```
cmake -S . -B build -G "Visual Studio 17 2022" -A x64
cmake --build build --config Release
```

The program is `build/Release/mohuvr.exe` (`Play in VR.bat` finds it). `tools/make_release.ps1 -Version x.y` builds it and
packs the release zip in `dist/`. Configuring with `-DPSXVR_DEV=ON` adds analysis tools for development (saving
states for analysis); release builds leave it off.

## Credits and license

The code of this project is released under the [MIT license](LICENSE). The OpenXR loader (`openxr_loader.dll`) is by
the Khronos Group, Apache 2.0 license (`third_party/openxr/share/doc/openxr/LICENSE`). The camera's proportions were
measured on "Zeiss Ikon 532/16 | WW2 Era Camera" by GrostyBoi (Sketchfab, CC BY 4.0); the model itself is not included.
The game belongs to its owners: do not share disc images.
