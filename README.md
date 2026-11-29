# Black VR

Black, the 2006 Xbox shooter, in VR. You aim with the gun in your hand, hold long guns with both hands, and reload by hand: magazines from your hip, pumps, bolts, the revolver's cylinder and the grenade launcher's barrel. It runs natively on Meta Quest, Linux and Windows through OpenXR and Vulkan.

It is built on [TGP482's native PC port](https://github.com/TGP482/BLACK-XBERecomp), made with the [Xbox XBE Recomp](https://github.com/TGP482/XboxXBE-Recomp) static recompiler, and [datfooldive's Linux port](https://github.com/datfooldive/BLACK-XBERecomp-Linux) of it.

> [!NOTE]
> No game files are included. You need your own copy of Black for the Xbox, USA or Europe release.

Black VR is developed and played on Meta Quest 3 (standalone) and Linux with a Quest 3 streamed through [WiVRn](https://github.com/WiVRn/WiVRn). Quest 2, Quest 3S, Quest Pro and Windows use the same renderer and VR code, but haven't been tried in a headset yet.

## Playing

1. Download the release for your system from the [Releases](../../releases) page and unpack it.
2. Start the game (see below). On first start, select your original Xbox Black disc image (`.iso`, USA or Europe) from anywhere on disk — or place the `.iso` (or extracted files with `default.xbe`) in the `assets` folder beforehand.
3. The first start recompiles the game's code for your PC, behind a setup window: under a minute on a fast PC, several on a slow one. It happens once; a different copy of the game recompiles again.

Saves (`hdd`), logs (`logs`) and settings (`black.toml`) are written in the game's folder.

### Meta Quest

No game files or recompiled game code are included in the Quest APK.

1. Enable Developer Mode on your Quest and install `black-vr-release.apk` from [Releases](../../releases) (via SideQuest, Meta Quest Developer Hub, `adb install`, or an on-headset file manager).
2. Copy your original Xbox Black disc image (`.iso`, USA or Europe) anywhere onto the headset — for example into `Download/` over USB.
3. Open **Black VR** from **Unknown Sources**. On first launch, a 2D setup panel opens in Passthrough: click **SELECT ISO FILE** and choose your `.iso`.
4. Wait once for on-headset recompilation to finish (about 2–3 minutes on Quest 3), then click **PLAY**. Every launch after that goes straight into immersive VR.

Saves (`hdd`), logs (`logs`) and settings (`black.toml`) live in `Android/data/org.blackvr.game/files/` on the headset and are preserved across in-place APK updates. You can also place an ISO or extracted files directly in `Android/data/org.blackvr.game/files/assets/` instead of using the file picker.

### Linux

The Linux release is self-contained (it bundles its own recompiler, so you don't need to install `clang` or `lld`).

- **AppImage (recommended):** download `BlackVR-x86_64.AppImage`, make it executable (`chmod +x`), and launch it. On first launch, setup offers to add **Black VR** to your app menu and WiVRn's in-headset launcher (you can also run `--install-launcher` later). It starts in VR whenever a headset runtime is active (or on the desktop otherwise, or with `--no-vr`). Saves, settings, and recompiled game code live in `~/.local/share/black-vr/` and are preserved when updating the AppImage.
- **Portable archive (`BLACK-VR-Linux.tar.xz`):** unpack it and start `./run-vr.sh` (`./black` alone plays on the desktop, without VR).

With WiVRn, install the launcher once:

```sh
tools/install-vr-launcher.sh --wivrn
```

It adds **Black VR** to WiVRn's headset launcher and the desktop's application menu, makes the game start when the headset connects, and enables WiVRn's user service where it has one (the Flathub app is started from its dashboard). Your WiVRn settings are kept, with a backup when they change. Without `--wivrn`, only the application menu entry is added. Then start WiVRn on the PC, connect from the headset, and Black starts by itself; after quitting, start it again from WiVRn's launcher.

With WiVRn, sound goes to the headset, whatever the PC's default output is. Quitting from WiVRn closes the game; so does leaving the headset off or closing WiVRn on it for 10 minutes. If OpenXR doesn't start, the launcher closes the game instead of leaving it on the desktop. GameMode is used when it is installed; `BLACK_VR_GAMEMODE=0` turns it off.

Other OpenXR runtimes with Vulkan support, such as Monado or SteamVR, should work with `./run-vr.sh` but haven't been tried.

### Windows (not yet tried in a headset)

Make your headset's runtime the active OpenXR runtime (Quest Link or Air Link, Virtual Desktop, Steam Link or SteamVR), connect the headset and start `BLACK.exe`. VR starts whenever the runtime has a headset; without one, or with `--no-vr`, the game runs on the desktop. Sound comes from the headset when the runtime makes it the Windows default, as Link and Virtual Desktop do.

### Options

The same options go on `./run-vr.sh` or on `BLACK.exe`'s command line (in a shortcut, for example):

| Option | Effect |
| --- | --- |
| `--button-reload` | The original timed reload on a button instead of reloading by hand |
| `--screen` | Play on the floating screen instead of in immersive stereo |
| `--smooth-turn` | Smooth turning, 90 degrees a second at full stick, instead of 30-degree snap turns |
| `--auto-pump` | The SPAS pumps itself after ordinary shots |
| `--plane-hud` | Health and ammunition on the floating HUD instead of your wrist |

`BLACK_VR_SNAP_DEGREES` sets the snap turn between 15 and 90 degrees.

## In the headset

Menus and films show on a large screen that stays in place in the room; gameplay is in immersive stereo. The screen comes up in front of you whenever play gives way to a menu, a film or loading. The desktop window mirrors the left eye.

**Recentre standing up** (left grip + Y, or hold the Meta button). Recentring also matches your height: the game's eyes are 1.45 m above its floor, so the view is raised by the difference to your own eye height. Seated, or below 1.45 m, the game's height is kept.

### Controls

| Control | Action |
| --- | --- |
| Left stick | Move, menu navigation |
| Left stick click | Crouch (crouching for real works too) |
| Left trigger | Aim or scope; on the M16A2, its grenade launcher |
| Left X | Grenade; on the M16A2, its grenade launcher |
| Left Y | Change weapon |
| Left menu | Start, pause |
| Left grip + Y, or hold Meta | Recentre |
| Left grip + X | Fit or remove the suppressor with the game's animation |
| Left grip + menu | Objectives |
| Left grip near the gun | Hold the gun with both hands, until you open the grip |
| Left grip closed, then punch | Melee with the left fist |
| Swing the gun's butt or a pistol's grip | Melee with the gun |
| Right stick left/right | Turn |
| Right stick up | Firing mode, scope zoom |
| Right stick down | Health pack |
| Right stick click | Melee |
| Right trigger | Fire |
| Right A tap | Confirm menus and notices; cock the revolver after a shot |
| Right A hold (0.35 s) | Eject the magazine; release a cocked pump |
| Right B | Interact; back in menus |

Aiming follows the right controller and is right-handed only. Aim with the gun's own sights; the game's spread still applies and aim assist is off. The sniper scope works as a real one: bring your eye 5 to 16 cm behind the eyepiece and the magnified picture shows in the lens. Right stick up steps the zoom from X2 to X5.

### Holding a gun

Your right hand holds the gun's grip. To hold it with both hands, close the left grip within 12 cm of the support spot: the fore-end on long guns, under the barrel on the Uzi, and beside the grip on pistols and the revolver. The hold lasts until you open your hand. On long guns and the Uzi the left hand steers, turning the gun about your right hand; pistols keep the right controller's aim. Two hands also halve the drawn recoil, which doesn't move where shots go.

Health and ammunition are on the back of your left forearm, like a watch. Crouch or kneel for real and your body in the game goes down with you, down to 60 cm below the height you recentred at. Look down and you see your body; if the headset sends body tracking (a Quest 3 through WiVRn does), it turns and leans with your chest.

### Reloading

Fresh ammunition comes from a pouch at your **left hip**: grip there to take a magazine, shell, rocket, grenade or speedloader. Ammunition you let go before it reaches the gun goes back to the pouch. An empty gun clicks when you pull the trigger. If you stay on a step for 5 seconds, a hint shows the next one (RELOAD HINTS in VR SETTINGS).

**Magazine guns**
1. Hold right A to eject the magazine, or grip it and pull it out (AK, sniper rifle, heavy machine gun, P90, MP5, G36, M16, M16A2). A magazine you pull out keeps its rounds.
2. Take a fresh one from your hip.
3. Bring it to the magazine well, top first, and push it in, or let go once it's caught and it seats itself. The P90's magazine lies on top of the gun: lay it on a few centimetres behind its place and slide it forward.
4. After an empty reload, grip the slide or bolt and pull it back about 8 cm. The sniper rifle needs this after every shot.

On the heavy machine gun, first lift the feed cover along the top of the receiver; the box under the left side comes out only with the cover up. Push the cover back down to fire again.

**Shotguns** (SPAS, RM1). Push shells in at the loading port under the receiver. After each shot, pump with your supporting hand: pull back, then push forward. Hold right A to release a cocked pump.

**Revolver.** Tap A to cock the hammer after each shot.
1. Flick the gun to the left, or hold A, to swing the cylinder out.
2. Tip the muzzle up to drop the old speedloader.
3. Push a speedloader from your hip into the back of the cylinder.
4. Flick the gun to the right to close it.

**Grenade launcher**
1. Grip it along the barrel and push forward about 14 cm to open it. While it is loaded, hold right A as you push.
2. Tip the muzzle up to drop the fired shell.
3. Push a grenade, nose first, into the back of the barrel.
4. Pull the barrel back to close it.

**M16A2's grenade launcher.** After a launch, push your left hand forward about 9 cm to slide the barrel open. Take a grenade from your hip (while the barrel is open the pouch gives grenades), bring it nose first to the back of the barrel, then pull the barrel back about 11 cm to close it.

**RPG.** Push the rocket into the front of the tube, tail first.

**Suppressor.** The Glock and SM3 come with one, the AK takes one from level 2, and the M16A2 has one on Black Ops difficulty. Pull it forward off the muzzle; let go of it and it waits on the left of your chest. Bring it back along the barrel to fit it.

**Hand grenades.** While you have any, one waits on the right of your chest. Grip it with your left hand to take it (the next one shows on your chest once it is gone), then throw it and let go: it flies at the speed of your hand and goes off 2 seconds after it leaves it. Let go of it on your chest and it goes back. Left X still throws one the game's way.

### VR settings

Options → **VR SETTINGS**, in the pause and main menus, or the F10 panel. They are saved with the other settings.

| Setting | Effect |
| --- | --- |
| MOVEMENT | What the left stick moves you along: where you look (the default), where you looked when you pushed the stick, or where the left controller points |
| AIM DOT | A dot 12 m ahead of the gun as an aim guide (off by default) |
| RELOAD HINTS | The next reload step after 5 seconds on one (on by default) |
| PLAYER BODY | Your body below the arms when you look down (on by default) |
| BODY TRACKING | HIGH has the headset follow your arms and chest with its cameras, LOW works them out from your head and hands, OFF stops it |

VR SETTINGS → **VR DEBUG** gives any gun, refills ammunition, turns damage off and tunes recoil per gun. Nothing there is saved.

The flat-screen port's display, graphics and input settings are under Options → RECOMP SETTINGS.

## What works

| Weapons | State |
| --- | --- |
| M9 pistol, SPAS, AK, Uzi, RPG, RM1, revolver, grenade launcher, P90, SM3, G36, sniper rifle, M16A2 | Played in the headset |
| Heavy machine gun, M16, Glock, MP5 | Work the same way; not yet played in the headset |
| Hand grenades | Thrown by hand; not yet played in the headset |
| Alternate fire | The original buttons |

Known limitations:
- About 51 to 54 fps in the first room on an RTX 3060 Laptop GPU, held back by the CPU; 72 fps is the goal.
- The latest recoil, smoothing and weapon changes, the sniper scope, and crouching behind cover have not been tried in the headset.
- Dropped magazines fall for a second and vanish.
- Only the pistol magazine and the SPAS shell are held with posed fingers.
- Nothing stops you leaning through walls.
- Losing the OpenXR runtime can need a restart of the game.
- Playing on the desktop, without VR, works but isn't what this port is for.

## Requirements

- **Meta Quest**: Quest 3 (tested standalone; Quest 2 / 3S / Pro targeted on Horizon OS / Android 14+, not yet tried in a headset), ~4 GB free storage for the ISO and saves.
- **Linux**: a 64-bit distribution with glibc 2.39 or newer (Ubuntu 24.04, Debian 13, Fedora 40, Arch or newer), with clang and lld installed. **Windows**: Windows 10 64-bit.
- A CPU with SSE4.2 and POPCNT (Intel Core 1st generation, AMD FX or newer).
- A GPU with a Vulkan 1.3 driver supporting `VK_KHR_push_descriptor` (Mesa 23, NVIDIA 535 or newer).
- 4 GB of memory, and 3 GB of disk for the game, its compiled code and saves.
- A PC VR headset and an OpenXR runtime that takes Vulkan.

## Building from source

Put the extracted game in `assets`, with `default.xbe` from the USA release. `tools/prepare_assets.py` extracts an ISO:

```sh
python3 tools/prepare_assets.py 'Black (USA).iso' --compact
```

**Linux.** Install Clang, LLD, CMake, Ninja, Git, pkg-config, the Vulkan loader and headers, shaderc and the OpenXR loader, plus SDL3's build dependencies. `./build.sh` lists the packages for Arch, Debian/Ubuntu and Fedora when something is missing. Run `./build.sh`, then `./run-vr.sh`. The first build recompiles the whole game, 15 to 60 minutes on a slower PC.

**Windows.** Install [Visual Studio 2022](https://visualstudio.microsoft.com/downloads/) with Desktop development with C++, C++ Clang tools and C++ CMake tools, and the [Vulkan SDK](https://vulkan.lunarg.com/sdk/home#windows). Run `build.bat`, then `out\build\release\BLACK.exe`.

**Meta Quest.** Install the Android SDK (platform, build-tools and NDK), JDK, CMake, Ninja, Git and Python 3.
- `./tools/build-quest.sh [install]` builds a fast dev APK (`out/build/quest/black-vr.apk`) carrying `libblack_code.so` (not redistributable).
- `./tools/build-quest.sh release [install]` cross-compiles an AArch64-only `clang` + `ld.lld` multicall binary and packages a redistributable APK (`out/build/quest/black-vr-release.apk`) with no game code. Set `BLACK_KEYSTORE`, `BLACK_KEY_ALIAS`, `BLACK_STORE_PASS` / `BLACK_KEY_PASS`, and optionally `BLACK_VERSION_CODE` / `BLACK_VERSION_NAME` to sign a public release.
- `./tools/build-quest.sh push-code` builds `libblack_code.so` on your computer and pushes it to `Android/data/org.blackvr.game/files/` on a connected Quest.

**Releases** are built on Linux. `tools/build-linux.sh` builds in a podman container, so the archive runs on older distributions too. `tools/build-windows.sh --accept-microsoft-license` cross-compiles the Windows zip; the flag accepts Microsoft's licence for the C++ runtime and Windows SDK it fetches through [xwin](https://github.com/Jake-Shadle/xwin). Neither archive contains game code: players' first start compiles it from their own copy.

`BLACK_VR_GIVE=BG1_AK1` hands a gun over once gameplay starts, for trying one quickly. The rules for changing this repository are in [AGENTS.md](AGENTS.md). The recompiler's provenance is in [sdk/UPSTREAM.md](sdk/UPSTREAM.md).

## Credits

- [TGP482](https://github.com/TGP482) for the [Xbox XBE Recomp](https://github.com/TGP482/XboxXBE-Recomp) tool and the original PC port.
- [datfooldive](https://github.com/datfooldive) for the [native Linux port](https://github.com/datfooldive/BLACK-XBERecomp-Linux) this one starts from.

## Licence

[MIT](LICENSE). Black belongs to Electronic Arts and Criterion Games; this project isn't affiliated with them.
