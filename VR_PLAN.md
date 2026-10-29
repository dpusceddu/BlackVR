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
- User is unavailable for headset tests tonight. Continue with preview checks; do not treat desktop evidence as headset comfort/alignment validation. See [VR_README.md](VR_README.md) for controls, evidence, fallback modes and limitations.
- Remote current application PID is in `.local/black.pid`; preview logs are `.local/preview-run.log`. `XR_RUNTIME_JSON=/usr/share/openxr/1/openxr_wivrn.json` selects WiVRn when it has not selected its manifest automatically.
