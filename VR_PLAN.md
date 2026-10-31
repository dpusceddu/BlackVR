# Black Quest 3 VR implementation

## Product target and working approach

A Linux-first PC VR alpha on the Legion (Ryzen 7 5800H, RTX 3060 Laptop 6 GB), streamed to a Quest 3 with Touch controllers. The Mac is the development workstation. The user supplies the USA Xbox ISO in `.assets/`.

Product first: prioritize playable builds, visible progress and real game integration. Keep checks focused on graphics correctness, input, ammunition accounting, resource lifetime and crashes. Do not spend time testing trivial changes or building speculative frameworks. Preserve existing game improvements and saves. Keep assets, generated code and local captures out of Git.

## Implementation batch

1. **Linux baseline:** bring the native Vulkan/SDL platform work forward from datfooldive/BLACK-XBERecomp-Linux, pin the SDK, build on the Legion, establish desktop rendering, audio, input and saves. Preserve newer upstream fixes.
2. **Diagnostics:** add a desktop VR diagnostic mode, simulated/replayed poses, rendering capture and a portable interaction core. Use a small set of meaningful automated checks.
3. **OpenXR:** session lifecycle, runtime-compatible Vulkan device/queue, swapchains, frame pacing, predicted views, Touch actions, haptics, recentering and recovery. WiVRn is the first runtime to evaluate; SteamVR/ALVR is an alternative.
4. **Stereo:** simulate once and render both eyes with correct resource lifetimes, programmable/fixed shaders, separate eye targets, culling, transparency and effects. Menus/cinematics use a virtual screen.
5. **Player:** separate head, body and weapon orientation; configurable locomotion and snap/smooth turn; standing/seated calibration, crouching and collision-aware leaning; headset-oriented audio.
6. **Weapons:** inspect rigs/locators/animations, create individual profiles, aim and shoot from the tracked muzzle, align effects, implement one/two-handed grips, recoil, hand presentation and haptics. A first working magazine-fed rifle is an integration checkpoint, not the end of the batch.
7. **Reloads:** identify actual magazine/reserve ammunition and reload events; implement physical removal, retrieval, insertion and mechanism operation with game-authoritative ammunition. Handle interruption, switches, death, checkpoints and lost tracking. Preserve the existing reserve-ammunition economy.
8. **Arsenal:** extend profiles across verified loading mechanisms, then scopes, alternate fire, suppressor controls, grenades and motion-triggered melee using existing combat rules. Maintain an honest per-weapon support matrix.
9. **Presentation:** readable HUD/subtitles, pointer menus, pause/loading/death/cinematic transitions, VR settings and comfort adaptations for shake, sway, blur and zoom.
10. **Performance and delivery:** target 72 Hz with adjustable resolution; profile representative combat/destruction, frame pacing, latency, VRAM and memory. Package launch/setup tools and record evidence and remaining headset checks.

## Acceptance

- Correct stereo and responsive Quest 3 tracking.
- Independent weapon aiming and matching actual shot behavior.
- Verified physical reload profiles across the support matrix; unfinished entries remain unfinished.
- Usable campaign input, menus, subtitles, saves and transitions.
- Measured configuration on the Legion, reproducible builds and focused regression checks.
- Separate build/source verification from actual headset validation and subjective comfort testing.

Standalone Quest execution, native macOS gameplay, full-body IK and general world physics interaction are outside this batch. D3D12/Proton is a fallback if a reproducible native Linux blocker warrants it.

## Progress

- Planning/source review completed at upstream `10b8464fa06ebd6e54e814b250e9e3554a48ef1c`.
- Linux reference: `datfooldive/BLACK-XBERecomp-Linux`, `37febd18e0040ae5ba64dfab4320231d3983b53c`.
- Plan saved and implementation branch: `codex/quest3-vr-alpha`.
- USA ISO prepared without changing the original: `assets/default.xbe`, SHA-1 `c5bfed25449c8212d7a976f15246e87ead57713f`; compact game partition in ignored `.assets/game.iso`.
- Linux platform port integrated while retaining upstream game changes; SDK updated to `91146ff` with Linux additions. Native Legion build succeeds, all 64 translated partitions compiled.
- Desktop Vulkan boot and title rendering confirmed on the RTX 3060 Laptop GPU. Isolated build/run directory: `/home/valvey/src/black-vr`.
- OpenXR Vulkan device/session, virtual-screen submission, Touch input and haptic plumbing implemented. Host development packages and WiVRn installed; server started with a temporary LAN firewall allowance.
- **User verified on Quest 3: picture and controls work** (2026-10-29). This verifies the virtual-screen stage, not immersive stereo or manual reloading.
- Immersive stereo implemented: per-eye render targets, eye projection and physical head pose correction, single simulation. First-level side-by-side desktop captures confirm distinct views; headset verification is pending.
- Added live-editable simulated poses and an input channel scoped to the running game for remote menu/combat checks.
- Tracked gun root and muzzle integrated with the original player render/shot functions; live pistol shots changed direction with the controller while the head stayed still. Original spread remains.
- Physical reload core and original hand/magazine/slide rig adjustments implemented. Live pistol tactical and empty reloads conserve ammo; empty insertion blocks firing until slide operation. Automatic/timed animation transfers suppressed for the active physical weapon.
- Added two-hand aim support, shot/reload haptics, recenter, snap/smooth turn and optional controller-relative locomotion. Generic profiles exist for the wider arsenal, with individual validation still outstanding.
- Initial three-view performance was about 27–30 fps in the first room. Removed the redundant desktop view and share geometry uploads/vertex constants; final measurements and further performance work remain necessary.
- Two-view preview measured about 51–54 fps in that room. Added finite-depth HUD, contextual reload instructions, Quest button prompts, missing health/suppressor/firing-mode/objective controls, and pause transition with reload-state preservation.
- Picked up BG1_SHG through normal first-level input. Live pellet firing and shell loading verified (`5 loaded + 24 reserve → 6 + 23`). Connected its shell and pump bones; added optional full manual pump cycling, with a focused back/forward-stroke check.
- Full optional pump cycle subsequently passed in live gameplay: the back stroke kept firing blocked, the forward stroke unlocked it, and shell loading conserved rounds. The alpha is built and the development preview is stopped after verification; WiVRn remains available for the next headset session.
- User subsequently tested immersive gameplay on Quest 3 and requested a focused polishing pass for tutorial A, unstable arms and scenery bleeding into the first room. Continue with focused preview and native gameplay checks; distinguish these from validation of the revised build in the headset. See [VR_README.md](VR_README.md) for controls, evidence, fallback modes and limitations.
- Remote current application PID is in `.local/black.pid`; preview logs are `.local/preview-run.log`. `XR_RUNTIME_JSON=/usr/share/openxr/1/openxr_wivrn.json` selects WiVRn when it has not selected its manifest automatically.

## First headset feedback: polishing pass (2026-10-30)

1. **Campaign input:** forward A during active gameplay so native tutorial notices can close. Keep timed reload suppression at the weapon hook. Require a 0.35-second hold for magazine ejection, leaving a tap for confirmation; rearm interaction edges across menus and tracking interruption.
2. **Arms:** handle aliased animation palettes once, preserve auxiliary matrix data and restore exact native values after submission. Replace independent joint translations with a bounded two-bone arm solve. Use one tracking snapshot for game camera, weapon and arm pose; retain a last valid left-hand render pose during tracking loss.
3. **Scenery:** apply the eye transform to direct depth-tested level and lighting draws as well as model lists. Stamp the game camera before scene submission so direct draws use the correct pose. Keep 2D, shadow targets and compositing paths distinct.
4. **Delivery:** build on the Legion, check representative poses and native weapon interactions, update the control guide and leave the installed Black VR launcher ready. Recheck tutorial dismissal, arm alignment and room occlusion in the headset on the next user session.

Polish evidence: native Linux build and focused Mac/Linux checks passed. Preview captures cover both separate and aliased bone palettes, neutral/raised/extended hands, left tracking loss/recovery and head leaning. A short simulated Touch A press dismissed the actual stored-health-pack tutorial, removed the blur and allowed continued movement without changing ammo. Normal gameplay reached the AK pickup, exposing a reused guest weapon address; profile/rig reset now includes a weapon generation. Revised headset alignment remains to be checked by the user.

The final build replayed the opening sequence and passed the tutorial again, then picked up BG1_AK1 in the reused shotgun object. Live two-hand support stayed active without ejecting the magazine. Rifle firing and tactical reload passed with guest ammunition `57 + 120 → 0 + 177 → 60 + 117`. Final preview logs/captures remain in the ignored `.local/` evidence directory on the Legion.

## Headset launch setup (2026-10-30)

The user should be able to play from the Quest without a laptop command. Install Black in WiVRn's headset launcher using the `X-WiVRn-VR` desktop category, configure automatic launch on headset connection, and enable the WiVRn user service. Use the same display-aware wrapper for desktop and headset launches. Refresh configuration without stopping the user's active game. Acquire the game lock before clearing diagnostics so a duplicate launch preserves the running session's state.

Installed on the Legion without restarting the active game. The WiVRn D-Bus configuration reads back the launch wrapper, the service is enabled, and the desktop entry passes validation. A duplicate launcher invocation was refused while preserving the running process and diagnostics file. Automatic launch on a new headset connection still needs the next natural reconnect; the active session was left alone.

## Quest audio routing (2026-10-30)

The live Black stream was linked to the Legion's muted analog speakers. Moved that stream to `wivrn.sink`; the user confirmed sound in the Quest. Native VR audio now selects the WiVRn playback device through SDL instead of opening the system-default device. The Linux build passed, and a silent probe using the production audio source opened `WiVRn` through the native PipeWire backend with two channels. The default server sink and speaker mute setting remain unchanged, and the user's running game was left active.

## Weapon interaction polish (2026-10-30)

Address the user's four follow-up reports together:

1. Replace the head-centered crosshair with a stereo dot on the tracked muzzle ray. Draw it over the finished scene, independent of the title's current viewport. Use a readable size before upscaling. This is a 12 m aim guide; collision-tested impact placement remains future work.
2. Hide the native SPAS reload shell outside the held-ammunition state. Retrieve a separate red/brass 3D shell from the left hip, follow the hand's position and rotation, and hide it on insertion or drop. Widen two-hand attachment/retention, avoid an aim snap on attachment, and anchor the long-gun support wrist to its fore-end profile instead of retaining the original animation's wrist position.
3. Remove grip-triggered magazine ejection. Pistol bracing preserves the shooting hand's aim; only right A held for 0.35 s ejects. A tap remains tutorial confirmation.
4. Render a separate visible pistol reload magazine because moving the native magazine bone alone does not override the original animation's visibility. Preserve native inserted magazines and button-reload animations.

The implementation uses a small tracked-geometry draw path with protected vertex storage and isolated render state. The native preview runs from a separate binary directory with cloned saves and dummy audio, leaving the user's game untouched during checks. Focused Mac/Linux checks pass for aim projection, safe pistol bracing, support hysteresis, shell visibility states, reload/drop ammunition conservation, existing pump/chamber behavior and palette restoration. Native gameplay checks passed pistol support and `15 + 30 → 0 + 45 → 15 + 30`; SPAS support survived hand drift, and shell retrieval/drop/insertion preserved `5 + 24` until insertion committed `6 + 23`. Captures cover held ammunition and both eye images. Final controller alignment and comfort still require the user's next Quest session.

## Pistol grasp and insertion (2026-10-30)

BG1_PST now uses one explicit palm-to-magazine attachment for rendering and interaction. Authored poses drive its existing finger/thumb bones, independent of native reload animation, with a bounded shared hand/object reach and an exact wrist attachment. The feed end and two orientation axes determine whether the magazine can enter the well. Nearby valid approaches receive guidance; release starts a 140 ms seating motion, and ammunition transfers once at completion. Pause and tracking loss suspend seating. The slide grasp follows the slide in gun space, including its backward stroke. Other weapon profiles retain their existing interaction paths.

Portable checks cover rotated attachments, reach and bone lengths, actual finger articulation, invalid feed-end/orientation rejection, seating interruption and ammunition conservation, and slide completion. Native Linux preview checks cover tactical `15 + 30 → 0 + 45 → 15 + 30`, dropping a backwards magazine without transfer, and empty `0 + 30 → 15 + 15` with firing blocked until a complete slide pull. Stereo captures inspect relaxed, held, rotated, extended, tracking-loss/recovery, guided insertion and slide poses. These are desktop preview checks; final grasp alignment and comfort require Quest assessment.

The untextured box magazine was subsequently replaced by BG1_PST's original mesh, material and lighting. The held magazine joint receives an explicit rigid frame, retaining the native vertex skinning and texture path without inheriting animation-driven scale. Grasp/feed offsets use measured native vertices; seating travels from the grip-base opening to the original muzzle-relative magazine joint, avoiding a position change when native inserted presentation resumes. No extracted mesh or texture is added to Git.

## SPAS shell grasp and pump (2026-10-30)

BG1_SHG now renders its original shell mesh/material with a shared hand attachment and an authored shell grasp. Its original fore-end finger pose and measured wrist frame are retained for support and pumping. Shell dimensions and the closed pump joint come from the native skinned asset; loading-gate contact and orientation were sampled from the original reload animation. Crimp-first alignment guides a 180 ms insertion before transferring one round. Shell roll is unrestricted. Dropping, pause, tracking loss and weapon replacement retain the game's reserve-ammunition accounting.

Multiple shells can be loaded while a pump cycle is pending. An empty reload always requires a full back/forward cycle, and additional shells cannot clear that requirement. The optional every-shot manual mode uses the same cycle measured from the actual grip start. Default after-shot pumping retains its original animation, with the supported wrist following the pump displacement. Portable checks exercise both pump modes, rotated shell alignment, invalid insertion, interrupted seating and ammunition conservation; final headset alignment remains to be assessed.

Native preview checked support, shell rotation, tracking loss/recovery, brass-first dropping without reserve loss, top-up `5 + 24 → 6 + 23`, and empty multi-shell loading `0 + 23 → 1 + 22 → 2 + 21`. Firing stayed blocked until the final pump's forward stroke. Mesh/texture extraction and the original-animation sampling remain in ignored development evidence; no game assets are added to Git.

The final shell pinch leaves the cartridge body ahead of the index finger and thumb. A separate default-mode preview confirmed automatic post-shot pumping, original fore-end support, rotated shell visibility, brass-first rejection and top-up loading after this adjustment. The private preview is stopped after checks; the installed launcher build is retained.

## SPAS palm registration (2026-10-30)

The SPAS now derives its gun origin from the native rear palm landmark and the right controller grip origin, while retaining the aim pose's barrel direction. The left controller is also a palm reference: a measured wrist offset locates the rendered hand, and the native fore-end palm defines support and pump input. The nominal controller span is 31.4 cm. Two-hand steering pivots about the rear palm and reanchors the gun after rotation. Both SPAS wrists retain their attachments when resolving arm reach. The placement applies with physical or button reload; other weapon profiles, mesh scale and headset projection retain their existing behavior.

SPAS support capture/retention is now 6/10 cm, measured against the posed fore-end palm. Moving away from a pump stroke releases its grasp without completing the cycle. Portable Mac/Linux checks cover distinct aim/grip poses, arbitrary rotations, free-hand palm registration, steering, capture/stretch limits, tracking interruption and both reload modes. The live native rear-palm audit measured at most 0.3 mm of error against the simulated grip origin. Native preview checked rejection of the old wrist target, 30-degree support steering, stretch detachment and the existing manual shell-loading/pump sequence. The palm landmarks are wrist/knuckle midpoint estimates; controller calibration and comfort still require a Quest check.

## Socket and rail interaction primitives (2026-10-30)

Headset feedback: pistol insertion needed one exact spot and a grip release, pushing further failed, and SPAS shells never loaded. Both acceptance tests ran only at the release instant and excluded the inserted position itself (pistol: feed end within 2.5 cm of the opening against 8.5 cm of travel; SPAS: 2 cm against 5 cm). The SPAS gate's sampled axis is also mostly vertical in gun space, with a 45 degree cone against a shell held along the controller.

`src/vr/interaction.h` adds two gun-space primitives evaluated every frame. A socket captures held ammunition generously (50 degrees from its insertion axis, 60 degrees of key/roll for keyed items, 4.5 cm off the path, from 4 cm outside to 3 cm past the seat), then constrains it to a one-axis path with hysteresis (75 degrees, 7.5 cm). Depth follows the hand's projection and clamps at the seat; 90% loads while still held, and releasing captured ammunition seats it from its current depth. A rail measures a grasped mechanism from where the hand took hold, latches a full stroke for pumps, and releases beyond its retention distance. Interaction reads the raw controller; the 65 cm reach limit only shapes the drawn hand.

`WeaponProfile` now carries the socket, rail, held-item grasp and palm registration as data, and `UpdateWeapon` runs one flow for every socketed weapon. BG1_PST and BG1_SHG use their measured geometry (SPAS shells accept 65 degrees, since the sampled gate points mostly upward). BG1_AK1, BG1_SMG and BG1_RPG take their seat, action and both palms from the native rig while it is drawn: rendering converts bone positions relative to the muzzle locator into the tracked gun frame and publishes them once stable for ten frames. Registered weapons place the rear palm on the right controller grip, steer about it, brace at the native support palm, and keep the native support wrist. Unsocketed weapons keep the earlier release-near-the-well path.

Checks: portable Mac/Linux sweeps cover all five weapons with 1,000 random orientations each, tilt up to 40 degrees (55 for SPAS), 3.5 cm of lateral offset and 3 cm of overshoot, and require wrong-end-first rejection at every depth; live UpdateWeapon sequences cover push-to-load, partial-depth seating, uncaptured drops, off-centre/drifting action pulls, pump return strokes, rig registration, support and steering. The native preview (private copy, cloned saves) passed the pistol (tilted capture, push-home, partial seating, drop, empty load with offset slide), SPAS (forward-held shell captured and pushed home, brass-first rejected, `5 + 24 → 6 + 23`) and AK (rig registration, native-palm support, tilted push-home `0 + 180 → 60 + 120`). The runtime rig measurement reproduced the hand-measured SPAS rear palm within 5 mm and its fore-end palm within 6 mm. The Uzi and RPG were not reached in the preview; headset comfort and alignment for all five remain to be assessed.

## Two-handed holding and AK registration (2026-10-30)

Headset feedback on the socket build: two-handed support released as soon as the gun was shouldered, the AK sat far back with its magazine and reload in the wrong place, and per-shot SPAS pumping was wanted but depended on reliable support.

Support was retained against one point on the gun (10 cm SPAS, 14 cm rifles) while steering only followed the direction between the hands, so shouldering, which changes their spacing, detached it; it was also forced off outside the ready phase, so any pump dropped it. Support on registered weapons is now a line parallel to the barrel through the native support palm. The hand's offset across the barrel is fixed when it takes hold, and the gun turns about the rear palm so the line passes through the hand at whatever distance it is along it: spacing changes leave the aim unchanged. It releases only on opening the hand or moving past either end of the fore-end window (SPAS 12 cm behind to 25 cm ahead; rifles 12 cm to 30 cm). Pump weapons keep support through the stroke, and the supporting hand takes the pump wherever it sits; pump rails measure retention against the stroke that starts at the grab point. Socketed pumps now cycle by hand after every shot by default (`--auto-pump` / `BLACK_VR_MANUAL_PUMP=0` restores the native automatic pump).

BG1_AK1 carries its rig-measured seat, bolt and palms as profile defaults, so it is registered from the first frame; the live rig report still refines them. The rig measurement had stayed settled under continuous head yaw/pitch, gun-hand motion and walking in the preview. Its top-round bone (`Bullets`) now travels with the magazine instead of floating in the empty receiver, and held socketed ammunition takes its native orientation from the muzzle locator. A seat-pose comparison confirmed the held-magazine transform reproduces the native magazine matrix exactly on the SPAS and AK.

Checks: new portable sequences shoulder each braced long gun by 15 cm, slide the support hand, and cycle a braced SPAS pump after a shot, requiring continuous support and unchanged aim. Native preview: braced SPAS shouldered 12 cm, fired, pumped and fired again twice with support held throughout and the second trigger pull blocked until the pump; AK registered at pickup, stayed supported through 18 cm of shouldering, and loaded with a push-home reload (`0 + 180 → 60 + 120`). Headset feel, and why the AK's live registration had not taken effect in the headset, remain to be confirmed on the Quest.

## Drawn-geometry checks and weapon give (2026-10-30)

The AK problems reported from the headset (placed far back, reload impossible) had passed the earlier preview checks because those scripts derived hand poses from the same constants the interaction code uses, one still frame at a time. The checks now close the loop through rendering.

Rendering re-reads the patched rig after drawing and reports, in the tracked gun frame, the rendered palms against both controllers, the held ammunition against the pose the interaction reads, the spread of the bones drawn as ammunition, and the native inserted ammunition against the socket seat, together with the drawn poses to aim at. `BLACK_VR_GIVE` queues the inventory's own pickup (type name key, type and rounds at `player+0x278`+0x30/+0x44/+0x40, state 1 at +0x38): the player's tick streams the first-person assets and builds, slots and equips the weapon, so the whole arsenal is reachable from the level start in one session. The preview pose file also takes quaternions.

`tools/vr-preview/weapons.py` aims every first-level weapon's ammunition at its drawn seat (the logic seat for the SPAS, whose shells are drawn only in the hand), with up to 15 degrees and 1.2 cm of miss, steps it through the well while held, and braces long guns through twelve frames of aiming, 15 cm of shouldering and sliding along the fore-end with 1.5 cm of hand jitter. Its first run found two faults no headset session had reached: the Uzi's native left hand hangs 57 cm from the gun, so its registered "support palm" made two-handed holding unreachable; and the RPG's palms are only 17.5 cm apart, so the 12 cm fore-end window let the hands close to 5 cm and hand jitter swung the aim by 11 degrees. Registration now offers support only for a support palm on the gun (within 15 cm of the barrel line and over 12 cm ahead of the rear palm) and limits the window to keep the hands 10 cm apart. A run takes 161 s; seeds 1–5 each pass 88 of 88 checks. With the AK's palm registration removed again, the run fails with the drawn rear palm 47.2 cm from the right grip, the headset fault.

Limits: ammunition bones are still chosen by name, so the AK's floating `Bullets` fault would not have been caught; classifying them by the skeleton or skinning would close that. The drawn support hand on registered long guns keeps its native wrist and sits up to about 10 cm along the barrel from a sliding left controller; the checks report this rather than fail on it. Comfort, real tracking noise and occlusion with the hands together still need the headset.

## Every streamable weapon, and suppressors (2026-10-30)

Giving each of the 17 weapon types on the first level: nine stream there (PST, SHG, SNR, SMG, ASR, AK1, RPG, HVY, BNS); the other eight (GRL, SM3, P90, MGN, M16, RM1, GK1, MP1) stop the game on its disc error screen, so they need a later level. The sniper, assault rifle, heavy machine gun and BNS still used the unregistered path, with the drawn grip 26–50 cm from the right controller, the AK's original fault. Every magazine weapon except the articulated pistol and the revolver now takes the rig-seated socket, bolt rail and palm registration; the checks found no weapon-specific geometry needed.

The extended run found that registered long guns drew the native animated support wrist: up to 10 cm along the barrel from a sliding left controller, and 15–19 cm off on the sniper and heavy gun when pulled in and swung right, where the native arm animation moves the hand. The drawn native hand now slides along its palm line on the gun to wherever the controller holds it; the SPAS keeps its hand on the pump. The checks now fail on the drawn support hand along the barrel as well as across it, scale the aim tolerance with the hands' closest spacing, and the state file is written to a temporary file and renamed so a reader never sees half of it.

Suppressors: the game fits one through first-person animation events (`sub_001E8830`: event `0x7DB30CD0`/`0xB796AC6F` sets `weapon+0x108` and shows the mesh through `sub_001C29A0`), gated by a per-type flag (`entry+0x10` → `+0x6C`) that 14 of the 17 types set; BG1_SM3 arrives suppressed. Left grip + X fitted nothing on any first-level weapon in the preview, so the input or a further native condition still has to be found before a physical muzzle socket can drive it.

Checks: `tools/check-vr.sh` passes on Mac and Linux. The weapon checks cover all nine streamable weapons in 301 s per run; seeds 1–3 passed 180 of 180 after the fixes. One earlier seed-2 run missed the RPG's second rocket (never captured at 12 degrees and 1.2 cm off); it did not recur in a rerun of seed 2 or in 24 further rocket loads over eight seeds. The state file now reports the socket's reading of held ammunition so a recurrence explains itself.

## Every weapon type in the preview (2026-10-31)

The disc keeps a copy of each first-person gun in every level folder that uses it (`levels/level_NN/fpguns`, identical sizes across levels), and the preview's first mission is `level_00`. The SDK's disc lookup now takes a game fallback for missing paths; with `BLACK_VR_GIVE` set, Black serves a missing gun from any level folder that has it, so all 17 types can be given on the first level. A pickup into a full inventory drops the replaced gun into the world, which crashed for guns with no world model on the level; the drop made by the inventory pickup (`sub_001E0EB0` returning to `0x1E2A4A`) is skipped while a give is pending, and the replaced gun is released as usual. A first version skipped whichever drop came next and let an unrelated drop take the skip; matching the return address fixed that.

Running all 17 found: socketed pistols other than the articulated one hid their held magazine (a rule for an older separate prop); a held magazine took the native bone's current rotation, which the MP5 (`BG1_MP1`) reload animation turns by 29 degrees, so the drawn magazine could not be aimed into its well; and the drawn seat was refreshed on frames where the rig had not settled. Held ammunition now takes the seated orientation recorded while the gun is loaded, and the drawn seat is recorded only once the rig holds still. Every weapon without an authored grasp now registers its palms from the rig whatever its loading, which put the revolver, grenade launcher and RM1 grips on the controller (they were 4.6, 5 and 24 cm off); their loading stays on the release-near-the-well path, with its offsets kept relative to the right grip. The SM3, P90, M16, GK1 and MP1 took the rig-seated path with no further changes.

The weapon checks now also require the drawn and logic seats to agree and the drawn grip to stay on the controller while braced, and report any exception per weapon instead of stopping.

Repeated seeds found two registration faults that only some hand paths reached. The rig report republished whenever a pose held still for ten frames, so a native pose held while braced (the heavy gun pulled back from the room's wall) became the support palm and the hold let go; refinement now continues only while the gun is not braced. And the support window shortened by the 10 cm spacing rule was clamped against its own previous value, so an early measurement taken during the equip animation narrowed the grenade launcher's window to 0.5 cm for good; it is now derived from the designed reach each time.

Checks: `tools/check-vr.sh` passes on Mac and Linux. The weapon checks take about 490 s for all 17 types; with the final build seeds 3 and 8 pass 347 of 347, and seeds 2, 4, 6 and 7 passed 347 of 347 on the builds before the last two fixes. The revolver, grenade launcher and RM1 loading paths are not covered. Headset feel for every weapon beyond the first five remains untested.

## Revolver, grenade launcher and RM1 loading (2026-10-31)

The three weapons still on the release-near-the-well path now load through sockets, with their geometry sampled from the native reload animations in the preview (`BLACK_VR_MANUAL_RELOAD=0`, bone matrices taken relative to the gun's own root bone, since the muzzle locator moves during the animations).

- **BG1_GRL** is an M203-style launcher with one round: the barrel (`Shotgun_Pumpgrip`) slides 14 cm forward, the spent case drops out, a grenade goes in nose first, and the barrel slides back. A new **breech** in the weapon profile opens on the eject control, returning a loaded round to the pouch; the grenade's seat is the rig's closed seat carried 14 cm forward with the barrel, and the barrel closes by hand along a rail from its open position. The drawn barrel, and a grenade loaded in it, follow the hand. Its `Shotgun_Clip` bone had counted as ammunition (and, being first, as the measured seat); "Clip" now only names magazines.
- **BG1_MGN**'s cylinder swings out a quarter turn about its crane (`Pistol_Magazine_Pin`). The cylinder itself is `Pistol_Magazine`, drawn by the gun mesh from a palette slot (46) past the arm mesh's 44 bones, which the rig code had taken for an undrawn bone; patching only the crane rotated nothing visible. Both now turn about the crane's axis while the breech is open, matching the native open pose. A speedloader enters the back of the cylinder along the bore at any roll, loads six rounds, and the cylinder swings shut. The parked native speedloader no longer counts as a drawn seat (a drawn seat must lie within 10 cm of the logic's).
- **BG1_RM1** takes shells through the gate under the receiver along the animation's path (rising about 37 degrees, the shell tipping from 52 to 35 degrees), with the SPAS's 65-degree tolerance, and is pumped by hand after every shot over the measured 7 cm stroke. Its bolt (`Shotgun_Door`) is drawn moving with the pump. Rig weapons' actions are now drawn moved along their rail in the gun frame instead of along the model's z axis.

The reload hints name the speedloader, cylinder, grenade and barrel. Checks: `tools/check-vr.sh` adds socket sweeps and live reloads for the three (the breech opening, a dropped round leaving it open, the revolver closing by itself and the barrel following the closing hand). The preview weapon checks drive all three like the others and also require the drawn breech to stand open after the eject and shut after loading. Screenshots of the revolver against the native animation's open frame showed the same cylinder position once the cylinder bone was patched. With all 17 types, seeds 3 and 8 pass 406 of 406 in about 545 s each. None of the three has been tried in the headset.

## WiVRn quit and relaunch repair (2026-10-31)

A previous game process survived the end of its OpenXR session, continuing audio and retaining the single-instance lock. Stopped that stale WiVRn application service, backed up saves and cleared the failed duplicate launches; the separate development preview was left untouched.

Terminal session/instance events and fatal frame failures now request the host application to quit, rather than leaving desktop gameplay running. Temporary STOPPING/IDLE transitions remain resumable. Headset launches require a working OpenXR session and close on initialization failure. Relaunches wait up to three seconds for an exiting process to release the lock. The native build passed, and a focused probe exercised actual OpenXR event handling for quit, session/instance loss, polling/wait errors, positive loss-pending results and temporary stop followed by quit.
