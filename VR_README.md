# Black VR alpha — Quest 3 / Linux

This branch runs the Xbox recomp natively through Vulkan and OpenXR on the Legion, streamed by WiVRn to Quest 3. The Mac is the development machine. The verified GPU is an **RTX 3060 Laptop, 6 GB**, with a Ryzen 7 5800H.

The implementation plan and unfinished work are in [VR_PLAN.md](VR_PLAN.md).

## Play on the Legion

1. Leave the Legion awake with its desktop session signed in.
2. Open **WiVRn** on the Quest and connect to the Legion.
3. **Black starts automatically.** If you quit it, select **Black VR** in WiVRn's headset application launcher to play again. The same entry is also in the Legion's application menu.

The installed checkout is `/home/valvey/src/black-vr`. WiVRn is enabled as a user service, so no laptop terminal command is needed for normal play. Its built-in application launcher manages the game as a separate user service. The launch wrapper supplies the display environment and writes `.local/vr-run.log`; the existing process lock prevents duplicate games.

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
./run-vr.sh --manual-pump     # experimental full hand-operated shotgun cycle after every shot
```

Default turning is 30-degree snap turn. Set `BLACK_VR_SNAP_DEGREES=45` to change it (15–90). Default locomotion follows the head. Left grip + Y recenters the tracking origin, useful for standing/seated calibration. The original crouch control remains available.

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
| Left grip + X | Toggle suppressor |
| Left grip + menu | Objectives |
| Left grip near weapon fore-end (or pistol grip) | Two-hand support; release grip to detach |

Motion aiming is currently right handed. The aim dot follows the tracked muzzle direction, including two-hand aim correction. It is a guide at 12 m, not a collision-tested impact prediction; native weapon spread still applies. The original arms use a bounded two-bone solve with shoulder anchors and tracked hands. Temporary pose changes preserve the original animation buffers, including when the engine aliases them. A brief loss of left-controller tracking retains the last valid hand pose. Aim assist is disabled during VR tracking. Reload blur is disabled and headset projection retains its own FOV while aiming. Quest button labels replace keyboard/Xbox prompts, and reload steps appear in the HUD. The HUD sits on a head-relative plane at 2.5 m rather than at infinite stereo depth.

Two-hand support has a generous attachment region and a wider retention region. A long gun keeps its existing aim when the left hand attaches; subsequent hand movement steers it, while the rendered support wrist stays at the weapon's fore-end attachment point. Pistol support keeps the right controller's aim and follows the left controller with the support hand. Gripping either weapon never ejects its magazine.

## Physical reload

For the pistol and magazine-fed weapons:

1. Hold right A for 0.35 seconds to eject. Retained rounds return to the ammunition pouch once.
2. Grip near the **left hip**, about 24 cm left, 53 cm below, and 10 cm behind the recentered head position, to take fresh ammunition.
3. Bring the left hand to the magazine well and release grip to insert.
4. After an empty reload, grip near the slide/bolt and pull backward about 8 cm.

A tactical reload does not require the last step. No ammunition is reserved invisibly: rounds transfer only on ejection and insertion, so weapon switches cannot duplicate them. Original timed automatic reloads and animation-driven ammo transfers are suppressed for the active physical weapon.

Tube-fed weapons take individual shells from the hip: grip at the pouch, move to the loading port under the gun and release. Shells appear only while held, and follow the left hand's position and rotation. Dropping fresh ammunition outside the loading port hides it without spending reserve rounds. The pistol magazine and shotgun shell use simple separate 3D reload props, avoiding the original animation's visibility changes. An empty reload needs the pump operated afterward. With `--manual-pump`, every subsequent shotgun shot also needs a full backward-and-forward stroke while holding left grip. Single-round loading also exists; its geometry remains provisional. Use `--button-reload` if a weapon's interaction does not align well.

| Weapon path | Evidence / current limitation |
| --- | --- |
| BG1_PST pistol | Live first-level preview: controller-directed shots, tactical/empty reload and slide operation checked. Grip at the magazine well preserves ammunition; A-hold ejects; the retrieved 3D magazine remains visible and rotates with the left hand |
| BG1_AK1 rifle | Picked up after dismissing the health-pack tutorial. Live two-hand support, firing and tactical magazine reload checked (`57 + 120 → 0 + 177 → 60 + 117`). Detailed hand/magazine alignment still needs a headset check |
| Other magazine-fed guns | Generic profiles implemented; individual offsets/rigs need gameplay and headset checks |
| BG1_SHG shotgun | Picked up through normal first-level gameplay. Two-hand attachment/retention, hidden idle shell, hip retrieval, dropping without spending reserve, and insertion checked (`5 + 24 → 6 + 23`). Optional manual pump was checked in the earlier pass: firing stayed blocked through the back stroke and unlocked on the forward stroke. Detailed hand alignment still needs a headset check |
| RPG / grenade launcher | Single-round loading path exists; projectile aiming and detailed loading mechanism remain unfinished |
| Scopes / suppressors / grenades | Original button actions retained; proper VR optics and hand gestures remain unfinished |

## Evidence and limitations

- The user verified **picture and Touch controls on Quest 3** at the floating-screen stage.
- The user subsequently tried immersive gameplay on Quest 3 and reported blocked tutorial confirmation, unstable arms and scenery appearing inside the first room. The polishing pass addresses all three causes below; **the revised build still needs a headset check**.
- Tutorial A now reaches the native game during manual reload mode. Tapping A confirms; holding A ejects. Timed weapon reloads remain blocked by the weapon hook. A live preview check reached the stored-health-pack notice through normal gameplay, dismissed it with simulated Touch A and continued moving with unchanged ammunition.
- The arm fix deduplicates aliased animation buffers, restores them exactly and preserves their auxiliary W values. The arm solve bounds reach and keeps bone lengths. Weapon, hand and game-camera calculations share one latched tracking sample. Neutral, raised/reaching left hand, tracking loss/recovery and head-lean captures were checked in the first room.
- Direct level geometry and lighting passes now receive the same eye correction as model draw lists. Previously those paths could use different projections in the same depth buffer.
- Weapon pickups can reuse the same guest object address. Reload profiles and hand calibration now also reset when the weapon type changes, preventing a picked-up rifle from retaining shotgun interactions.
- The weapon-following dot replaces the native centered crosshair during immersive play. It draws after the scene's post-processing with an independent eye projection and viewport. Separate pistol-magazine and shotgun-shell props draw with scene depth; the native reload mesh is hidden while the separate prop is held.
- The first level renders separately for both eyes with head pose correction. Simulation and ammunition run once.
- Live pistol test: `11 loaded + 30 reserve → 0 + 41 → 15 + 26`; empty test: `0 + 26 → 15 + 11`, with firing blocked until slide operation. Controller yaw changed recorded shot direction while head yaw stayed fixed.
- The focused check covers stereo disparity, head pitch, tutorial A forwarding, tap/hold separation, ammunition conservation, tactical/empty reload, chamber operation, interruption, a full pump cycle, aliased palette restoration and arm reach. It runs with `tools/check-vr.sh` on Mac or Linux.
- Initial three-view rendering measured roughly 27–30 fps in the first room, CPU limited. Two views with shared geometry and vertex constants measured about **51–54 fps** in the same room. This is desktop preview evidence, not a headset or combat benchmark. A stable 72 Hz combat target is still unfinished.
- Pausing switches back to a virtual screen and retains an interrupted reload. A live eject → pause → resume → insert check preserved all 45 rounds.
- Leaning has no world collision constraint yet. Extreme pitch, wall proximity, scopes, particles, shadow cameras, damage effects and scene transitions need further visual checks.
- Arm and hand alignment still needs headset assessment across different weapons. Magazine and slide names are discovered from the original rig; weapons with different naming/hierarchy can need adjustment.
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

Diagnostics write `.local/game-state.txt` and log frame timings, reload transfers and shot origin/direction. For scoped remote menu checks, write `START 250`, `A 250`, `LY=1 1000` or `RT 500` to `.local/pad-command`. This affects this game instance only. `XBE_SNAPSHOT=4` captures the desktop every four seconds; snapshots contain game imagery and remain ignored.

The original ISO is untouched. Extracted assets, compact ISO, saves, local captures and analysis dumps remain outside Git. The Linux SDK's provenance is recorded in [sdk/UPSTREAM.md](sdk/UPSTREAM.md).
