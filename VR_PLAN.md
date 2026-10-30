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
