# Black VR alpha — Quest 3 / Linux

This branch runs the Xbox recomp natively through Vulkan and OpenXR on the Legion, streamed by WiVRn to Quest 3. The Mac is the development machine. The verified GPU is an **RTX 3060 Laptop, 6 GB**, with a Ryzen 7 5800H.

The implementation plan and unfinished work are in [VR_PLAN.md](VR_PLAN.md).

## Play on the Legion

1. Leave the Legion awake with its desktop session signed in.
2. Open **WiVRn** on the Quest and connect to the Legion.
3. **Black starts automatically.** If you quit it, select **Black VR** in WiVRn's headset application launcher to play again. The same entry is also in the Legion's application menu.

The installed checkout is `/home/valvey/src/black-vr`. WiVRn is enabled as a user service, so no laptop terminal command is needed for normal play. Its built-in application launcher manages the game as a separate user service. The launch wrapper supplies the display environment and writes `.local/vr-run.log`; the existing process lock prevents duplicate games.

Quitting Black from WiVRn closes the game process, its audio stream and its launch lock. A relaunch waits up to three seconds for the previous process to finish exiting. Headset launches also close if OpenXR cannot initialize, so a failed VR start does not leave a hidden desktop copy blocking the next attempt.

One-time installation on another Linux checkout:

```sh
tools/install-vr-launcher.sh --wivrn
```

This installs the `X-WiVRn-VR` application entry, configures WiVRn's [launch-on-connection setting](https://github.com/WiVRn/WiVRn/blob/master/docs/configuration.md#application), and enables its user service. Existing WiVRn settings are preserved, with a backup when changing the application. Without `--wivrn`, the installer only adds the application entry. Button-reload and virtual-screen alternatives remain in the desktop shortcut's actions. GameMode is used when installed; set `BLACK_VR_GAMEMODE=0` to disable it.

VR audio selects the **WiVRn / Quest** playback device when available, independently of the Legion's default speakers. The server speakers can stay muted. If WiVRn publishes its audio device after the game starts, Black switches to it automatically within about a second. It also detects a recreated device after reconnection, even when the device name stays the same. Only the host audio output is reopened; the game and its mixer keep their state.

Menus and films appear on a floating screen; gameplay switches to immersive stereo. The desktop mirrors the left eye. Close Black before launching another copy.

Useful alternatives:

```sh
./run-vr.sh --button-reload   # original timed reload as a fallback
./run-vr.sh --screen          # floating-screen presentation throughout
./run-vr.sh --smooth-turn     # 90 degrees/second at full stick
./run-vr.sh --hand-movement   # locomotion relative to the left controller
./run-vr.sh --auto-pump       # keep the SPAS's native automatic pump after ordinary shots
./run-vr.sh --plane-hud       # health and ammunition on the floating HUD plane instead of the wrist
```

Default turning is 30-degree snap turn. Set `BLACK_VR_SNAP_DEGREES=45` to change it (15–90). Default locomotion follows the head. Left grip + Y recenters the tracking origin, useful for standing/seated calibration. Recentring also matches your height: the game's camera stands 1.45 m above its floor, so the view (with your hands) is raised by the difference from your own eye height, measured from the headset's floor, and the game's floor lands on your real floor. Recentre standing up; seated, or below 1.45 m, the game's own height is kept. The original crouch control remains available.

Health and ammunition are worn on the back of the drawn left wrist, like a watch, health above ammunition, their text along the forearm: raise the forearm across the body, palm down, and look at it. It shows only while the back of the wrist faces your eyes (within 40 degrees) near the middle of your view (within 30), and stays until those reach 55 and 40, so it does not flicker; otherwise it is not drawn. The rest of the HUD (objectives and notices) stays on a floating plane ahead, brought in from the edges of the view. `--plane-hud` (`BLACK_VR_HUD=plane`) puts health and ammunition back on that plane, in its corners.

## Windows (unverified)

The Windows build draws with the same Vulkan renderer and OpenXR code as Linux, so it should run through any OpenXR runtime that takes Vulkan: Quest Link or Air Link (the Meta Horizon Link app), Virtual Desktop, Steam Link or SteamVR. Make that runtime the active OpenXR runtime, connect the headset, then start `BLACK.exe`. **No one has run it on Windows yet**: it is built on Linux, and under Wine on the Legion the release's first start compiled the game code (65 files in about 40 seconds) and played the opening films at 60 fps through Vulkan. VR on Windows is untried.

- VR starts whenever the active runtime has a headset; without one, or with `--no-vr`, the game runs on the desktop. The headset's audio device is used when the runtime makes it the Windows default, as Link and Virtual Desktop do.
- `run-vr.sh`'s options go on `BLACK.exe`'s own command line, for example in a shortcut's target: `--screen`, `--button-reload`, `--smooth-turn`, `--hand-movement`, `--manual-pump`, `--auto-pump`, `--plane-hud`. The `BLACK_VR_*` environment variables work as on Linux.
- The first start compiles the game's code from the player's own game files, as the original Windows port does; nothing needs building.
- HDR output is not available in the Vulkan build; `-DBLACK_D3D12=ON` builds the original Direct3D 12 renderer instead, without VR.

The release zip is built on Linux: `tools/build-windows.sh --accept-microsoft-license` cross-compiles `BLACK.exe` with clang for `x86_64-pc-windows-msvc` and packages `BLACK-VR-Windows.zip`. It fetches the MSVC runtime and Windows SDK through [xwin](https://github.com/Jake-Shadle/xwin) (the flag accepts Microsoft's license for them), LLVM's Windows `clang.exe` and `lld-link.exe` for the first start's compile, the Vulkan import library and shaderc, all under `.local/windows`. Wine runs the Windows recompiler during the build. Put `msvcp140.dll`, `vcruntime140.dll` and `vcruntime140_1.dll` in `.local/windows/vcredist` to ship the Visual C++ runtime in the zip; otherwise players install the [Visual C++ Redistributable](https://aka.ms/vs/17/release/vc_redist.x64.exe). On a Windows PC, `build.bat` also works once the [Vulkan SDK](https://vulkan.lunarg.com/sdk/home#windows) is installed.

## Controls

| Quest control | Action |
| --- | --- |
| Left stick | Move / menu navigation |
| Right stick horizontal | Snap turn (or optional smooth turn) |
| Right trigger | Fire from the tracked muzzle |
| Right A tap | Confirm menus and tutorial notices |
| Right A hold (0.35 s) | Eject magazine in physical reload mode |
| Right B | Interact |
| Right B in menus | Back |
| Right stick click | Original melee action |
| Right stick up | Firing mode / scope zoom |
| Right stick down | Health pack |
| Left trigger | Aim / scope input |
| Left X | Original grenade action |
| Left Y | Change weapon |
| Left stick click | Crouch |
| Left menu | Start / pause |
| Left grip + Y | Recenter |
| Left grip + X | Fit or remove the suppressor with the game's own animation (it can also be done by hand) |
| Left grip + menu | Objectives |
| Left grip near the gun's support spot (fore-end, under a short gun's barrel, beside a pistol's grip) | Two-hand support, held until you release the grip |

Motion aiming is currently right handed. The aim dot follows the tracked muzzle direction, including two-hand aim correction. It is a guide at 12 m, not a collision-tested impact prediction; native weapon spread still applies. The original arms use a bounded two-bone solve with shoulder anchors and tracked hands. Temporary pose changes preserve the original animation buffers, including when the engine aliases them. A brief loss of left-controller tracking retains the last valid hand pose. Aim assist is disabled during VR tracking. Reload blur is disabled and headset projection retains its own FOV while aiming. Quest button labels replace keyboard/Xbox prompts, and reload steps appear in the HUD. The HUD sits on a head-relative plane at 2.5 m rather than at infinite stereo depth, each part kept at its size but brought halfway in from the screen's edges, so the corners sit about 20 degrees off the middle, and the plane is 15 cm low. A level's title card, and the black screen it opens on, cover the whole view instead. The gun and arms are never cut by the near plane, so a gun held up to the eye to aim down its sights stays whole.

The SPAS uses measured native palm references for both controller grips. Its rear palm stays at the right grip origin while the aim pose supplies barrel direction, including when two-hand steering rotates the gun. The free left wrist sits behind its controller's palm reference, and the fore-end target uses the native palm rather than the wrist. The resulting controller span at the closed fore-end is about 31.4 cm. Mesh scale and headset FOV are unchanged; these offsets use wrist/knuckle midpoint estimates and still need a headset comfort check.

Every gun can be held with two hands. Each has one **support spot**: the native support hand's place on the fore-end where the game draws one there; otherwise under the barrel 14 cm ahead of the shooting hand (the Uzi), or beside the grip where the left hand wraps the right (pistols and the revolver). The M9's is below and beside its grip, where the left hand cups the right's fingers, and the braced hand is drawn there at a fixed angle to the gun, its fist turned down under the shooting hand, whatever the controller's angle. The SM3's is its native support hand's, under the receiver just ahead of the trigger guard. Close the left grip within 12 cm of it to take hold (a fresh grip: a hand still closed from pushing ammunition home must open first); the hold then lasts until you open the grip, however far the hand drifts, and the drawn left hand stays on the support spot. The grenade launcher can also be held anywhere along its barrel, up to 28 cm ahead of its grip, and the drawn hand stays where you took hold; after a shot, holding it anywhere from its grip along the barrel, push it forward about 11 cm to open the breech (a loaded one is locked, as a pump gun's action is, unless you hold right A while pushing: the grenade goes back to the pouch); load a grenade, grip the barrel anywhere along it and pull it back, and the hand keeps hold there. On long guns and the Uzi the gun turns about the right palm so that its support line points at the left controller, at the offset across the barrel the hand had when it took hold, so attaching never jumps the aim and shouldering or sliding the hand along the gun never changes it; with the hands crossed the right hand aims alone. A pistol keeps the right controller's aim. After a shot the spent shell comes out on your back stroke, not by itself. A pump is worked by the supporting hand without letting go, and the drawn hand rides the pump: pull it back most of the way (overshooting is fine) and push it forward again; if you let go at the back, grip again and push forward. Gripping a gun never ejects its magazine.

## Suppressor

A gun you have a suppressor for has it fitted and taken off by hand: the Glock (`BG1_GK1`, which starts level 2 suppressed) and `BG1_SM3` come with one, and the AK takes one once you pick up its suppressor on level 2. Close the left grip anywhere along the fitted suppressor and pull it forward off the muzzle; it stays in your fist where you took it (a grip at the support hand's place still braces the gun); let go of it anywhere away from the muzzle and it goes to the left of your chest, about 40 cm below and 12 cm left of your eyes when looking ahead, where it stays upright while the gun has none. It hangs from your neck, not your eyes, and turns with your body: nodding or glancing around leaves it where it is; it is dragged along once your head is more than 30 degrees off it, settles in front of you a couple of seconds after you turn on the spot, and when you look down for it, it comes in front of your gaze within a quarter of a second. Grip it there to take it, bring it to the muzzle along the barrel (it is caught within about 4.5 cm of the line, at any roll) and push it back on, or let go once it is caught. Grip a fitted one and let go without pulling it off, and it stays on. It is fitted at once, without the game's unscrewing animation; left grip + X still plays that animation.

## VR debug

For trying things out without playing up to them, Options → RECOMP SETTINGS → **VR DEBUG**, in the pause menu or the main menu's options (and in the F10 panel), has five rows. Step a row with left, right or A; nothing is saved.

| Row | What it does |
| --- | --- |
| GIVE GUN | The gun chosen is put in your hands with full ammunition once you return to the game, then the row goes back to NONE. Any of the 17 guns can be given on any level |
| SUPPRESSOR | Whether the held gun (or the gun about to be given) has a suppressor, as if you had picked it up: on, it waits on your chest to be fitted by hand; off, it is taken off the gun |
| REFILL AMMO | Fills the held gun's magazine and its ammunition once you return to the game |
| NO DAMAGE | Keeps your health full while it is on, until the game is closed |
| AIM SMOOTHING | Steadies the held gun (see below); on each time the game starts, off until it is closed |

A suppressor only shows on levels that load its model, such as level 2.

The held gun's turning is smoothed: while your hand is nearly still, the small tremor of the controller, which a long gun turns into a visible wobble at the muzzle and a bigger one at the crosshair, is filtered out; as soon as you turn the gun deliberately the smoothing falls away, so swinging onto a target is not delayed. The gun's grip stays on the controller, and shots go where the drawn gun points. Each shot also kicks the drawn gun muzzle-up about your hand and back a little, settling within a fifth of a second: pistols short and sharp, the revolver and sniper rifle harder, shotguns and launchers hardest, half as much while braced with both hands. The kick is drawn only; shots keep following the controller.

## Physical reload

For the pistol and magazine-fed weapons:

1. Hold right A for 0.35 seconds to eject. The magazine drops out of the well and falls away; retained rounds return to the ammunition pouch once. On the AK, sniper rifle, heavy machine gun, P90, MP5 and assault rifle (G36), you can also take it out by hand: grip the seated magazine and pull it down out of the well. The P90's lies on top of the gun: hold it from above by its middle and lift it off; put a fresh one on as on the real gun, laid on the top a few centimetres behind its place and slid forward and down into it (lowering it straight on works too). It keeps its rounds: push it back in to reload with them, or let go of it clear of the gun to drop it (its rounds go back to the pouch) and take a fresh one.
2. Grip near the **left hip**, about 24 cm left, 53 cm below, and 10 cm behind the recentered head position, to take fresh ammunition. Every magazine is held as the pistol's is: the left hand closes on it with its top above the fist (the P90's lies under the fist).
3. Bring the magazine to the well. It is captured near the opening: push it in to load, or release partway to let it seat.
4. After an empty reload, grip near the slide/bolt and pull backward about 8 cm. You can also rack a loaded gun at any time: it throws out the chambered round (one fewer loaded) and feeds the next. A cocked pump gun's pump is locked, as on the real gun: hold right A (its slide release; A ejects nothing on a tube gun) and pump to throw out the chambered shell and feed the next. After a shot or an empty reload the pump is free, as before.

The revolver (`BG1_MGN`) and grenade launcher (`BG1_GRL`) load through an opened breech. Flick the revolver to the left (roll its top over to the left, quickly) or hold A to swing its cylinder out (any rounds left in it return to the pouch), take a speedloader from the hip, and push it into the back of the cylinder, pointing forward, at any roll; the cylinder swings shut once it is loaded. Grip the grenade launcher's barrel and push it 14 cm forward (holding A while you push, if it is still loaded), take a grenade from the hip, and push it nose first into the back of the barrel; then grip the barrel anywhere along it and pull it 14 cm back to close it. The drawn hand rides the barrel, and keeps hold of the gun once it is shut. The shot's own animation no longer moves the barrel. A dropped speedloader or grenade leaves the breech open.

The pistol, SPAS, AK (BG1_AK1), Uzi (BG1_SMG) and RPG (BG1_RPG) load through one **socket** model and operate their slide, bolt or pump through one **rail** model. Ammunition that arrives near the opening, roughly the right way round, is captured with a light haptic tick, eases onto its insertion path and then follows the hand's push along it, stopping at the seat. Reaching about 90% of the travel loads it while the grip is still closed; opening the hand on captured ammunition seats it from its current depth. Capture tolerates about 4.5 cm off the path and 50 degrees of tilt (65 for SPAS shells), keeps holding through 7.5 cm of drift, and releases when the ammunition is pulled back out or moved clearly away. Wrong-end-first ammunition is never captured. Releasing anything uncaptured drops it back to the pouch with a short buzz and spends nothing. Actions are grabbed anywhere near their rail and measured from where the hand took hold; a pump needs its back and forward strokes.

A BG1_PST pistol magazine now sits in an authored left-hand grasp, with separate relaxed, support and slide poses. Hand and magazine share one attachment through controller rotation and reach limiting. Bring the **top of the magazine** under the grip base, roughly facing the same direction as the pistol (within about 50 degrees, and within about 4.5 cm of the opening). The magazine is then captured: it eases onto the insertion path with a light haptic tick and follows your push along it, stopping at the seat. Pushing it to about 90% of its travel loads it without opening the hand; releasing a captured magazine at any depth finishes a short seating motion before rounds transfer. Small drift keeps the capture (up to 7.5 cm off the path or 75 degrees of twist); pulling it back out or moving clearly away releases it. Releasing an uncaptured, backwards or upside-down magazine drops it with a short buzz, without spending ammunition. The slide can be grabbed anywhere within 12 cm of it, and pulling 8 cm along it racks it; the palm follows the slide and its backward stroke.

A tactical reload does not require the last step. No ammunition is reserved invisibly: rounds transfer only on ejection and insertion, so weapon switches cannot duplicate them. Original timed automatic reloads and animation-driven ammo transfers are suppressed for the active physical weapon.

Tube-fed weapons take individual shells from the hip. For the SPAS (BG1_SHG), bring the shell's **crimp end** to the loading port under the middle of the receiver, in front of the trigger guard, held forward and somewhat upward; the gate aligns the rest. Push it in, or release once captured. Axial shell rotation is unrestricted, while brass-first or uncaptured releases drop the shell without spending ammunition. Several shells can be loaded before operating the pump after an empty reload. The RM1 (BG1_RM1) loads the same way through the gate under its receiver, with the shell tipped forward and up about 50 degrees, and is pumped by hand after every shot like the SPAS, with a 7 cm stroke; it fires again as soon as the pump is back, without waiting out the 1.4 seconds its shot animation takes to pump.

Every magazine weapon except the pistol and the revolver, the RPG and the grenade launcher take their geometry from the native rig while it is drawn: the inserted magazine or rocket, the bolt, and both palms (wrist/middle-knuckle midpoints). Every weapon without an authored grasp, whatever its loading, registers its shooting palm to the right controller grip, as on the SPAS. The native support palm, where it lies on the gun, is the support spot. A magazine enters straight up into its well; a rocket enters the front of the tube tail first, and a loaded launcher shows its rocket.

BG1_PST and BG1_SHG use their original textured ammunition meshes, materials and game lighting. The SPAS has a shell grasp and retains its artist-authored fore-end grasp, which follows the pump. The SPAS needs a full back-and-forward pump stroke after every shot and after an empty reload, worked by the supporting hand without letting go. `--auto-pump` restores the native automatic pump after ordinary shots (an empty reload still needs the physical stroke). Use `--button-reload` if a weapon's interaction does not align well.

| Weapon path | Evidence / current limitation |
| --- | --- |
| BG1_PST pistol | Native preview: authored finger grasp, shared hand/magazine attachment, rotated and extended poses, tracking loss/recovery, backwards-insertion rejection, tactical/empty seating and slide operation checked. Final alignment and comfort still need a headset check |
| BG1_AK1 rifle | Native preview: rig-measured seat, bolt and palms registered the rifle about 47 cm forward of its former placement; native-palm support and a tilted push-home tactical reload (`0 + 180 → 60 + 120`) passed. Final alignment still needs a headset check |
| BG1_SMG Uzi | One-handed, like the original. Same rig-driven socket/rail path as the AK; the weapon checks below pass grip registration, drawn-target tactical and empty reloads and the bolt. Not yet tried in the headset |
| BG1_SNR sniper, BG1_ASR assault rifle, BG1_HVY heavy machine gun, BG1_BNS rifle | Rig-driven socket/rail path. The weapon checks below pass grip registration, braced aiming with the drawn hand on the controller, drawn-target tactical and empty reloads and the bolt. Scopes, the heavy gun's belt and the BNS grenade launcher keep their original controls. Not yet tried in the headset |
| BG1_SM3, BG1_P90, BG1_M16, BG1_GK1, BG1_MP1 | Same rig-driven path; the weapon checks pass them like the rifles above (the SM3 and GK1 are one-handed). Not yet tried in the headset |
| BG1_MGN revolver | Swing-out cylinder and speedloader, sampled from the native reload animation; the open cylinder is drawn where the native animation draws it. The weapon checks pass grip registration, tactical and empty reloads with the cylinder drawn open and shut. Not yet tried in the headset |
| BG1_GRL grenade launcher | Sliding barrel (M203-style) pushed open and pulled shut by hand, locked while loaded unless A is held; the grenade seat and barrel rest come from the native rig, and a loaded grenade moves with the barrel. The weapon checks pass grip registration, braced aiming, drawn-target grenade loads and closing the barrel. Not yet tried in the headset |
| BG1_RM1 shotgun | Loading gate and pump sampled from the native reload animation; pumped by hand after every shot. The weapon checks pass grip registration, braced aiming, the pump and shell loads. Not yet tried in the headset |
| BG1_SHG shotgun | Native shell mesh/material, palm registration, shell grasp, fore-end support and complete physical pump checked in preview. The rear palm landmark stayed within 0.3 mm of the simulated right grip; 30-degree support steering stayed attached. Brass-first drops and tracking interruption preserve rounds; top-up `5 + 24 → 6 + 23` and empty multi-shell `0 + 23 → 1 + 22 → 2 + 21` passed, with firing blocked until both pump strokes. Final controller calibration still needs a headset check |
| BG1_RPG launcher | Rig-driven rocket socket (tail first into the tube front). The weapon checks below pass grip registration, braced aiming and drawn-target rocket loads; not yet tried in the headset. Projectile aiming remains unverified |
| Scopes / suppressors / grenades | Original button actions retained; proper VR optics and hand gestures remain unfinished. The suppressor is fitted and taken off by hand (see Suppressor). Left grip + X sends the game's Y, which plays its own animation: the drawn left hand does not follow it, and the suppressor appears or disappears when the animation reaches its event |

## Evidence and limitations

- The user verified **picture and Touch controls on Quest 3** at the floating-screen stage.
- The user subsequently tried immersive gameplay on Quest 3 and reported blocked tutorial confirmation, unstable arms and scenery appearing inside the first room. The polishing pass addresses all three causes below; **the revised build still needs a headset check**.
- Tutorial A now reaches the native game during manual reload mode. Tapping A confirms; holding A ejects. Timed weapon reloads remain blocked by the weapon hook. A live preview check reached the stored-health-pack notice through normal gameplay, dismissed it with simulated Touch A and continued moving with unchanged ammunition.
- The arm fix deduplicates aliased animation buffers, restores them exactly and preserves their auxiliary W values. The arm solve bounds reach and keeps bone lengths. Weapon, hand and game-camera calculations share one latched tracking sample. Neutral, raised/reaching left hand, tracking loss/recovery and head-lean captures were checked in the first room.
- Direct level geometry and lighting passes now receive the same eye correction as model draw lists. Previously those paths could use different projections in the same depth buffer.
- Weapon pickups can reuse the same guest object address. Reload profiles and hand calibration now also reset when the weapon type changes, preventing a picked-up rifle from retaining shotgun interactions.
- The weapon-following dot replaces the native centered crosshair during immersive play. It draws after the scene's post-processing with an independent eye projection and viewport. The BG1_PST magazine and BG1_SHG shell use their native mesh/material draw paths. The SPAS shell is hidden outside retrieval and insertion; other tube-fed guns retain the separate simple shell prop.
- The first level renders separately for both eyes with head pose correction. Simulation and ammunition run once.
- Live pistol test: `11 loaded + 30 reserve → 0 + 41 → 15 + 26`; empty test: `0 + 26 → 15 + 11`, with firing blocked until slide operation. Controller yaw changed recorded shot direction while head yaw stayed fixed.
- The focused check covers stereo disparity, head pitch, tutorial A forwarding, tap/hold separation, ammunition conservation, tactical/empty reload, chamber operation, interruption, a full pump cycle, aliased palette restoration and arm reach. It runs with `tools/check-vr.sh` on Mac or Linux.
- Initial three-view rendering measured roughly 27–30 fps in the first room, CPU limited. Two views with shared geometry and vertex constants measured about **51–54 fps** in the same room. This is desktop preview evidence, not a headset or combat benchmark. A stable 72 Hz combat target is still unfinished.
- Pausing switches back to a virtual screen and retains an interrupted reload. A live eject → pause → resume → insert check preserved all 45 rounds.
- Leaning has no world collision constraint yet. Extreme pitch, wall proximity, scopes, particles, shadow cameras, damage effects and scene transitions need further visual checks.
- Arm and hand alignment still needs headset assessment across different weapons. Magazine and slide names are discovered from the original rig; weapons with different naming/hierarchy can need adjustment.
- Socketed loading covers all 17 weapon types; no weapon uses the earlier release-near-the-well path any more. The authored finger grasps remain specific to BG1_PST and BG1_SHG; other magazines borrow the pistol's while held, and other ammunition (shells, rockets, grenades, the speedloader) is still held at a generic point ahead of the controller. Their drawn left hand and held ammunition share a 65 cm reach limit from the estimated shoulder, while interaction always reads the controller itself. Free-object physics and individually retained magazines are not implemented: an ejected magazine falls for a second and goes, since the game's floor is not at the tracked floor's height, and it disappears early if fresh ammunition is taken, which uses the same bones.
- Physical reloads play the native reload sounds as each step happens: the magazine coming out, ammunition entering and seating, the slide, bolt or pump pulled and returned, and the revolver's cylinder closing. They are the weapon's own sound events, recorded from its reload animation; the empty pistol's slide-lock sounds and the MP5's magazine tap have no physical step and are not played.
- Runtime loss/reconnection may require restarting Black. Do not infer tracking or controller alignment from a successful build.

## Development and diagnostics

```sh
python3 tools/prepare_assets.py '.assets/Black (USA).iso' --compact
cmake --preset release
cmake --build --preset release -j2
tools/check-vr.sh
./run-vr.sh --preview --diagnostics
```

`BLACK_AUDIO_DEVICE` can select another SDL playback device by name. VR mode otherwise prefers WiVRn; desktop preview uses the system default.

The preview works without a connected headset. Edit `.local/vr-preview.toml` while it runs: position is OpenXR meters, angles are degrees, `grip` and `trigger` range from zero to one. `primary`, `secondary`, `menu` and `stick_click` are booleans. Per-pose `valid = false` simulates tracking loss; `[preview] stereo = false` provides a monoscopic rendering comparison. It uses the same interaction code as OpenXR.

`BLACK_VR_GIVE=BG1_AK1` hands the player that weapon once gameplay starts, through the game's own pickup; set it to a file path instead to give whichever weapon the file names each time it changes. Every level folder on the disc keeps its own copies of the first-person guns it uses, so a gun the current level lacks is read from a level that has it, and any of the 17 weapon types can be given anywhere. A gun replaced through a give is released without dropping it into the world, since the level may have no world model for it.

`tools/vr-preview/weapons.py` handles all 17 weapon types in a private preview copy on Linux, about twelve minutes for all of them. It aims at what the game draws, not at the interaction's own constants, with hands that miss by up to 3 cm and 15 degrees and keep moving: grip registration across aims, bracing while aiming, shouldering and sliding along the fore-end, drawn-target tactical and empty reloads, racking, pumping, shell, rocket and grenade loads, and the revolver's and grenade launcher's breech drawn open and shut. The preview folder (`.local/weapon-preview` by default, or `BLACK_VR_PREVIEW_DIR`) needs its own `black.toml` and `hdd` copied from the build folder, so it never touches the installed game's saves. It restarts the preview each run (`--keep` reuses it); `--seed` and `--trials` vary the misses.

With `BLACK_VR_STATE` set, the state file also reports what is drawn, measured from the rendered rig in the gun frame: `drawn_rear_distance` (rendered rear palm to the right controller), `drawn_support_error`, `drawn_held_error` (rendered ammunition to the ammunition the interaction uses), `drawn_rigid_error` (spread of the parts drawn as ammunition) and `drawn_seat_error` (native inserted ammunition to the socket seat), plus the drawn poses the weapon checks aim at and `socket_reading` (the socket's alignment, key, depth and lateral distance for the held ammunition). Which bones count as ammunition is still decided by name, so a part the names miss is not caught.

Diagnostics write `.local/game-state.txt` and log frame timings, reload transfers and shot origin/direction. For scoped remote menu checks, write `START 250`, `A 250`, `LY=1 1000` or `RT 500` to `.local/pad-command`. This affects this game instance only. `XBE_SNAPSHOT=4` captures the desktop every four seconds; snapshots contain game imagery and remain ignored.

The original ISO is untouched. Extracted assets, compact ISO, saves, local captures and analysis dumps remain outside Git. The Linux SDK's provenance is recorded in [sdk/UPSTREAM.md](sdk/UPSTREAM.md).
