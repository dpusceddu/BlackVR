# VR engineering notes

How the VR mod works, why it works that way, and what was measured, grouped by subsystem. Each section describes the code as it is now. When a change makes part of a section wrong, rewrite that part instead of appending a dated entry. The reason for each individual change belongs in its commit message.

Positions are metres and rotations are quaternions. The "gun frame" is the tracked gun pose (`drawn_aim` in the state file). Guest addresses are USA-release Xbox addresses.

## Platform, launch and audio

- **Linux base.** The native Vulkan/SDL3 platform comes from datfooldive/BLACK-XBERecomp-Linux (`37febd1`). It is integrated on upstream `10b8464` with the SDK at `91146ff` plus Linux additions. All 64 translated partitions compile natively.
- **Windows.** Windows draws with the same Vulkan renderer and OpenXR code (`src/d3d/vulkan.cpp`, `src/vr/openxr.*`), on a Win32 surface on the SDK's own window. `-DBLACK_D3D12=ON` builds the original D3D12 renderer instead, with HDR but no VR.
  - VR starts by default; `--no-vr` or `BLACK_VR=0` turns it off.
  - `src/vr/launch_options.cpp` turns `run-vr.sh`'s flags on the command line into the same environment switches.
  - CMake builds the Khronos OpenXR loader 1.1.65 and puts its DLL beside `BLACK.exe`.
  - `tools/build-windows.sh` cross-compiles the release zip on Linux. It uses clang, xwin's MSVC runtime and Windows SDK, LLVM's Windows `clang.exe` and `lld-link.exe` for the first start's compile, and Wine for the build's Windows tools. `tools/windows/toolchain.cmake` is its toolchain. The zip carries `licenses/` for everything linked in.
  - Under Wine 11.20 (desktop only), the packaged executable compiled `Black.dll` (65 files in about 40 s) and played the opening films at 60 fps.
  - Not yet run on Windows hardware or through any Windows OpenXR runtime.
- **OpenXR session.**
  - Terminal session or instance events, and fatal frame errors, quit the game, so no hidden desktop copy keeps the launch lock. Temporary STOPPING/IDLE transitions stay resumable.
  - WiVRn 26.9 sends the game nothing when the headset's WiVRn app is closed: the headset's own session goes to STOPPING and IDLE, the game's only from VISIBLE to SYNCHRONIZED, exactly as when the headset is taken off, and about 6 minutes later WiVRn pauses the session and waits for a new connection. A game started that way ran for 44 hours. The game now quits once it has not been shown (VISIBLE or FOCUSED) for 10 minutes.
  - A headset launch closes if OpenXR fails to initialise.
  - Relaunches wait up to 3 s for an exiting process to release the lock.
- **WiVRn launch.** `tools/install-vr-launcher.sh --wivrn` does three things:
  - installs an `X-WiVRn-VR` desktop entry;
  - sets WiVRn's launch-on-connection application, backing up the old setting first;
  - enables WiVRn's user service.

  Desktop and headset launches share one display-aware wrapper (`tools/launch-vr.sh`). `run-vr.sh` takes a flock before clearing diagnostics, so a duplicate launch leaves the running session's state alone.
- **Audio.** VR mode opens the WiVRn playback device through SDL, whatever the system default is, and switches to it if it appears or is recreated after start. Only the host output is reopened; the mixer keeps its state. `BLACK_AUDIO_DEVICE` selects another device by name.

## Rendering

- **Stereo.** The game simulates once and draws both eyes with one draw: each draw and clear into an eye target renders both of its layers at once (Vulkan multiview, view mask `0b11`), so the render thread replays the frame once rather than once per eye. Passes the renderer adds itself (blits, ambient occlusion, depth copies, SMAA) still run per layer. In VR each target the eyes draw is one image with a layer per eye, the left eye's first; the desktop and guest read-backs take that layer, and pixels the CPU writes go into both. A scope's view has targets of its own and is drawn as a separate, single-layer view after the eyes. Shaders take the view as an input: a pixel shader reads such a target as a 2D array at the layer of the view it draws (`kTexLayers`, `vr_layer` plus `SV_ViewID`), and the vertex shader takes `vr_clip` for a draw's first view and `vr_clip2` for its second. Model draw lists, direct level and lighting draws, and draws into scaled-down copies of the view all take the eye transform. The game camera is stamped before scene submission so direct draws use the right pose.
  - Scaled-down copies are a world or model pass into a target with the screen's aspect ratio, smaller than it. They take the projection of the last full-size world pass.
  - The glow buffers are a quarter and an eighth of the screen. Light shafts, lamps, fires and flashes are drawn into them, blurred and laid back over the view. Before scaled-down copies took the eye transform, glow was drawn from the game's single camera and sat at infinite depth.
  - Shadow and light views keep their own projections.
  - Lens flares placed in screen space by the CPU, if a level uses them, would still be wrong.
- **Eye image shape.** The eye's projection covers its whole field whatever the target's shape, and the picture is stretched into the eye's swapchain image, which the runtime sizes. In VR, targets of the screen's shape (the view and its scaled-down copies) take that image's shape, at the pixel count the render scale gives (`SetScale`). Shadow maps and other targets keep the uniform scale.
  - Before, every target was the guest's 640×480 times one scale: 1440×1080 per eye on a 1080p desktop. A Quest 3 eye image is about 0.95 wide per unit of height (WiVRn streams 1280×1344), so that had 40% more pixels per degree across than down. The same pixel count in the eye's shape is about 1217×1280.
  - Viewports, scissors, clears, copies and the half-pixel shift of render target reads (`rtshift` across, `rtshifty` down) scale each axis on its own. The D3D12 renderer sets both shifts the same.
  - Menus and films on the virtual screen draw into the same targets, so they lose a little detail across.
  - The preview's simulated eyes are square, so its targets are too.
- **Zoom.** In VR the game's zoom no longer narrows the field the world is culled to (the `FieldOfView` hook at `0x1BB2D6`; the zoom is the weapon data's +0xB4). Culled at the zoom's field, the eyes lost everything beside its middle. Level of detail and draw distance still follow the zoom.
- **Scopes.** A profile with a scope gives its eyepiece, objective and lens radius in the gun frame. The sniper rifle's were measured with `mesh.py`: the axis 6.2 cm above the bore, the eyepiece's rear face 76.5 cm and the objective 50 cm behind the muzzle, a 1.8 cm lens.
  - Each tick `vr::Scope` places them on the drawn gun and rates how squarely either eye sits behind the eyepiece (`at_eye`). It is full within 1.5 cm of the axis and 16 cm behind the lens, and none past 4.5 cm off or 22 cm behind. `ScopeEyeRelief` supplies the same distance fade to automatic aim and the lens compositor, so the image stays lit over that range too. Its distance limits are a headset calibration value.
  - While `at_eye` is above 0, every world draw is replayed in a third view from the objective. Its half field is the eyepiece's apparent 24 degrees over the zoom, at least 2. That is wider than the 14.5 degrees the lens covers from 7 cm, so an eye off the axis still finds the picture across the whole lens. The HUD, VR's own objects and the first-person list are left out.
  - At present, each eye's image gets the picture laid on the eyepiece (`kScopeHlsl`). Each pixel's ray meets the lens plane; inside the lens, the picture is sampled at the ray's own direction, so it holds still as the eye moves. A round field stop bounds the picture at the apparent field, a cross marks the middle, the lens's outer 15% fades, and the picture dims as the eye leaves the exit pupil, 8 to 25 mm off the axis.
  - `at_eye` over 0.5 holds the game's aim (pad `0x80`), and the right stick steps zoom as on the pad. In VR the sniper's selected step is retained separately from native aim easing: `sub_001BB110` restores `weapon+0x102` before re-entering aim, rather than losing it when the game clears it on leaving. The scope picture uses the selected data zoom (`+0xB4` or `+0xB8`) throughout lowering, firing and cycling the bolt. Other weapons and flat-screen aim retain their native transitions.
  - Aiming a scoped weapon sets `weapon+0x107`, and `sub_001D25D0` then leaves the gun out (`0x1D25E8`). The VR hook clears the flag while the gun is submitted.
  - The game also opens the front-end page `sniperhud` (`Export\FrontEnd\WpnScope.bin`, the mask and zoom marks) through `sub_00122330` at `0x1EF28A`. In VR it is never opened.
  - Cost in the first room (preview): 17 ms of renderer CPU and 1650 draws a frame at rest, 24 ms and 2550 with an eye at the scope.
- **Performance.** The render thread records every draw once for both eyes (twice with a scope at the eye). The first room in the stereo preview (1080p, MSAA 2x, SMAA, SSAO, 100% render scale, `XBE_PERF` off) runs at about 248 fps. No one part limits it there: the GPU is 75-87% busy, the title thread uses about 73% of a core and the render thread about 65%, at about 10.7 million cycles a frame. Drawing each eye separately it ran at about 92 fps. What the render thread avoids: a game-camera correction is kept for the frame by eye, projection and game head (`eye_corrections_`); `Hash` runs four lanes over 64-byte blocks; a P8 texture's palette is read and hashed once a frame (`palettes_`), again after a lock on it; a pipeline bind or dynamic state equal to what the command buffer holds is not recorded again (`recorded_`). What it still does on every draw: copy the vertex-shader constants (3 KB), the draw constants (2.3 KB) and its vertices into the upload ring. Reusing identical constants or vertices was tried and was no faster, as the cost is reading the guest's memory, which a comparison or hash also does. Putting the upload ring in host memory saved 14% of the render thread's cycles but slowed the GPU, which then reads vertices across PCIe. At 200% render scale the GPU is the limit.
  - The renderer's timing counters (`PerfNow`, and `Now` in the render thread's queue) read the clock only with `XBE_PERF`. A draw takes several readings. On the test laptop the kernel finds the cores' TSCs out of step at boot and falls back to HPET, where a reading costs 1.4 µs. With the counters always on, a frame made about 10,000 readings and ran at 51 fps.
  - Numbers taken with `XBE_PERF` on such a machine include that cost: the first room runs at about 123 fps with it rather than 230.
- **First-person depth.** The VR projection keeps the game's 8 cm near plane, and an eye aiming down the sights is nearer than that to the receiver. In VR, the first-person list (gun, arms, muzzle flash) is drawn unclipped. Its pixel shader writes anything nearer than 8 cm into a small front share of the depth range, linear in view depth. An eye physically inside the gun's geometry still sees its inside.
- **Eye height.** The game camera stands 1.45 m above the player's feet, and the game works in metres. The session creates a stage space. At recentring, or once the stage first reports a floor, the tracking origin is lowered by the player's eye height minus 1.45 m, at most 60 cm, so the game floor lands on the real floor. A head lower than 1.45 m keeps the game's height.
- **The gun on the hand.** `sub_001D25D0` draws the first-person model; the VR hook moves its muzzle locator onto the tracked muzzle.
  - `VrOntoGun` applies the same rigid move to everything the game places on the gun:
    - the muzzle flash (`sub_0016B1E0` at `0x16B312`, which uses the locator's world matrix `[[anim+0x44]+0x40]`);
    - `GunEffect` and `GunEffectStart` effects;
    - a tracer's start.
  - The fitted suppressor is queued with a pointer to the locator matrix and drawn later. While the gun is submitted, the animation's locator pointer is swapped for a stand-in guest block holding the tracked muzzle, and it stays valid until the next frame.
- **Gun parts.** The rig parks props about 30 cm below the gun, out of its camera's sight: the revolver's spent speedloader and the BNS's `GrenadeShell`. Any part more than 20 cm below the bore is not drawn, unless it is ammunition in the hand.
- **The sniper rifle's open side.** Its gun part, the first of the mesh's two (the arms are the second), has 946 cm² of faces turned left and 163 turned right (`mesh.py`).
  - Each tick the game publishes the part's vertex data address and the plane through the drawn bore, upright in the gun (`vr::OpenSide`).
  - The Vulkan renderer draws a first-person draw from that vertex data a second time in each eye. That draw is reflected across the plane in the game's view space (`GameViewReflection`), with its culling turned over. The right side is therefore the left's mirror image.
  - The magazine is skinned into the same part, so out of the gun it was mirrored too: a second magazine across the bore from the one in the hand or falling. Once a gun, the game reads the part's strip into a triangle list without any triangle on a bone named for a magazine, clip or round (a vertex's two bone registers, three a bone in the mesh's order, at bytes 16 and 18). While the ammunition isn't seated, the mirrored copy draws that list (3,606 of the strip's triangles) instead of the part's own indices. A seated magazine is still mirrored.

## HUD

- **The plane.** Objectives and notices go on a head-relative plane at 2.5 m, 15 cm low. Each HUD part keeps its size but moves halfway from its place towards the screen's middle as its vertices are emitted, so the corners sit about 20 degrees off centre. Moving the vertices as they are emitted matters: the game batches 2D quads across HUD parts, so moving whole draws displaced text.
- **The watch.** By default, health (components `0x290F90`, `0x290FC4`, `0x290FB8`) and ammunition (`0x290F28`) are drawn on the back of the drawn left forearm.
  - The posed arm publishes its wrist and elbow (`PublishLeftForearm`). The face sits 3 cm up the forearm from the wrist and 3 cm out towards the back of the hand. Without a posed arm for 0.25 s, it falls back to the grip's axes.
  - Each group's points are boxed as they are emitted. The next frame stacks the boxes: health above the face's centre and ammunition below it, 4 px apart. The watch is about 5 cm by 2.5 cm.
  - It shows while the face is within 40 degrees of facing the eyes and within 30 degrees of the view's centre, and stays shown until those reach 55 and 40.
  - It is drawn in VR space 4, a plane through a tracked face. Whenever the next HUD part goes to a different place, the HUD flushes the 2D batch (`sub_000D4C50`).
  - `--plane-hud` (`BLACK_VR_HUD=plane`) puts health and ammunition back in the plane's corners.
- **The title card.** The level's title card (vtable `0x290EEC`) and the black screen it opens on (`0x290F1C`) draw over the whole view, not on the plane. The game head is forgotten whenever the world state is not `1C` (a level loading, or no world), and the camera's next look recentres on the head. A level's first start and a restart therefore both show the card on the flat screen, in stereo only once the game's camera control looks with the head. Before this, a restart kept the previous run's head, so the card was drawn in stereo at the same pixels in each eye, which do not fuse.
- **Prompts.** Quest button labels replace keyboard and Xbox prompts, and the next physical reload step is written below the view (`DrawOverlay`) unless `vr_reload_hints` is off (VR SETTINGS → RELOAD HINTS). `vr::ReloadHint` words each step once for every gun, but for what it loads (magazine, shell, rocket, grenade, speedloader) and where that goes. `ShownReloadHint` shows it once the step has lasted 5 s (`display_seconds`); an empty gun's step starts at the first pull past `kTriggerPulled`, so carrying an empty gun shows nothing. Seating has no hint. The game's "to reload your weapon" notice (string `0x31FF1522`) is looked up as an empty string in VR, and the notice slot moves on to the next one.

## Body

- **Arms.** A bounded two-bone solve from shoulder anchors to the tracked hands keeps bone lengths. Aliased animation palettes are handled once, including their auxiliary W values, and restored exactly after submission. Weapon, hands and game camera share one latched tracking sample. A brief left-controller loss keeps the last valid hand pose.
- **The left forearm's roll.** The tracked left wrist's twist about the forearm comes from a swing-twist split, so bending the wrist adds nothing.
  - The twist is taken on a range from −90 to 270 degrees, so palm down reads 180 and doesn't flip sign.
  - The elbow takes the twist, the twist joint (`Joint_wrist_twist`) follows it, and the upper arm takes half.
  - The right wrist keeps the native orientation, which already matches its forearm.
- **Crouching.** The player's height (player+0x2E0) is its eye height above its feet: 1.65 m standing, eased to 1.2 m while the game's crouch is held (sub_001F08D0, rate player+0x2F4). Each frame the game builds the player's collision capsule from it (sub_001BE010), tests hits as a cylinder from the feet to that height (0x1C5430, 0x1DC102), and enemies aim at a share of it (0x1AFD42, 0x1A25B2).
  - The real head drives it: 1.65 m less how far the head is below the highest it has stood since recentring, down to 0.6 m and never above the game's own value. Physical crouching therefore lowers the body enemies aim at and hit, without the game's crouch.
  - The game's own value is kept apart and put back before the game eases it, so the stick crouch still works and stacks with the real one.
  - The game camera follows the lowered height, so the game head's origin is lowered by the same amount and the eyes stay on the real head.
  - Movement speed and the crouch flags (player+0x3A1, +0x3A2) stay the game's: crouching for real doesn't slow walking.
- **Turning and moving.** Snap turn is 30 degrees by default (`BLACK_VR_SNAP_DEGREES`, 15–90), or smooth turn with `--smooth-turn`. Locomotion follows the head, or the left controller with `--hand-movement`. Left grip + Y recentres. Aim assist is off while tracking. Leaning has no world collision.

## Holding a gun

- **Equipping.** In immersive VR, the player's first-person animation command 6 (draw) is replaced with the selector's normal idle (`vtable+4`, request `0x27`). `sub_0017F270` selects it through `sub_0017E130` and installs it immediately through `sub_0017B130`; a scoped rejection of `sub_00097240` makes the native play routine use its direct cut instead of blending from a draw pose. Native draw state 9 becomes idle. Command 7 while the inventory is switching or picking up releases the holster latch (`inventory+0x45/+0x46`) and presentation timer (`+0x3C`), leaving asset readiness and slot selection to the original inventory code. Firing/reload waits and ammunition are not edited. Fire and scope input wait only until a subsequent VR tick has latched the new gun's ammunition and shooting palm, so a held trigger cannot fire with the preceding gun's muzzle or lose the sniper's first spent-case cycle. A level draws its first gun with command 6 about half a second into immersive play, in native state 0 and outside any inventory transition; the first command after each level load is therefore treated as a draw too. A draw already in progress when immersive play begins is handled once at that boundary. Other actor controllers, scripted actions outside inventory transitions and flat-screen play retain their original path.
- **Registration.** Every weapon without an authored grasp registers its rear palm (the wrist/middle-knuckle midpoint) to the right controller's grip. The game's rig is measured while it is drawn: rendering converts bone positions relative to the muzzle locator into the gun frame. Two matching shooting-palm samples publish the initial grip (`PublishRig`), independently of ammunition and reload phase. This places empty guns and incoming draw/pickup animations on the hand without waiting for their support hand or action to settle. Subsequent palm refinements need 10 stable samples in native weapon state 0 (idle, `weapon+0xD8`). A still interval in a draw or reload animation resets that count, so it cannot qualify a temporary support pose as settled. Loaded, ready magazine and action measurements need the same idle stability together; a palm-only report preserves any known socket data. The sniper and P90 freeze their action only after its own measurement, rather than after early palm registration.
  - A freshly installed direct-cut idle can settle after two matching evaluated poses. Its one-use stamp must match the weapon, controller, clip node and animation, and rendering must be in a later native frame than the cut. Other animation commands clear the stamp. This permits immediate support without treating an unevaluated or blended draw palette as a resting grasp; the ordinary ten-sample guard remains for all other refinements.
  - Early placement reports are marked unsettled. They place the shooting hand, but cannot anchor the support hand. A fresh support-grip attempt during this interval is remembered while the hand stays closed; the attempt is classified once against settled support, magazine and bolt regions, so a temporary bolt location cannot steal a fore-end grip. It captures only within the settled support region, with normal magazine/bolt priority. Opening the hand, tracking/focus loss, a weapon change or another interaction clears the attempt. Refinement stops while the gun is braced, an action is held, or a seat holds captured ammunition.
  - Preview diagnostics tag the drawn mesh with its own `drawn_two_handed` state. Early-grip checks wait for a rendered attachment before measuring its palm; the interaction state is published before drawing and can otherwise be paired with the preceding frame's free hand.
  - The drawn shooting palm is pinned to the rear palm.
  - The AK carries its measured palms as profile defaults. The Uzi carries its measured shooting palm `(0.0279,−0.0398,0.0212)` m and authored support grasp from the first equip frame. Unsettled draw reports cannot replace a known grasp. Every weapon generation clears its support span, steering offsets and barrel-hold offset.
  - The pistol (`BG1_PST`) and SPAS (`BG1_SHG`) have authored grasps measured in the headset. The pistol's drawn palm sits 5.7 cm from the grip by design.
- **Support.** Every gun has one support palm. It is the native support palm where that lies on the gun, more than `native_reach` ahead of the rear palm (12 cm by default, 10 cm for the SM3).
  - The Uzi (`BG1_SMG`) has an authored support grasp under its handguard, 16.5 cm ahead of and 3.7 cm above the shooting palm, with its palm centre 5 mm left of the bore. The wrist points diagonally forward; its gun-frame rotation is `(−0.2705981, −0.2705981, 0.6532815, 0.6532815)`. Finger bases span `z` −0.190 to −0.147 m. A two-bone solve wraps the fingers around the right side and the opposing thumb around the left, preserving each reference bone length. The rig omits `Finger4_Tip_lft`; an adjacent finger supplies its reference length. Empty hands relax, and a hand on the bolt follows its controller with its fingers closed in the slide grasp; magazine poses retain their existing sparse fingers. The grasp follows rear-palm refinement; releasing it restores controller tracking.
  - Otherwise a fallback palm lies under the barrel 14 cm ahead of the shooting hand, or beside the grip (pistols and the revolver).
  - The M9's is 5 cm left of and 5 cm below the grip. Its braced hand is drawn at a fixed angle to the gun, `aim × (−0.383, 0, 0, 0.924)`.
  - A fresh left grip within 12 cm takes hold. A hand still closed from pushing ammunition home must open first.
  - The hold lasts until the grip opens, through any drift.
  - While bracing the Uzi, the forearm follows the wrist-to-palm axis with a slight upward component. Elbow bend is bounded to 65 degrees; the virtual shoulder yields to preserve both native arm lengths. The rendered checks measure hand/forearm alignment and elbow bend, rather than just an isolated forearm direction. Other poses use the normal arm solver.
  - The grenade launcher can also be held anywhere along its bore up to 28 cm ahead (`support_ahead`).
- **Steering.** On long guns and the Uzi, the gun turns about the rear palm so that its support line, at the offset across the barrel captured on taking hold, points at the left controller. Attaching therefore never jumps the aim, and shouldering or sliding the hand along the gun never changes it.
  - Pistols keep the right controller's aim.
  - Hands crossed behind the shooting hand stop steering.
- **Smoothing.** The gun's rotation goes through a One Euro filter. The cutoff is 2 Hz plus 8 Hz per rad/s of filtered turning speed, and that speed is itself filtered at 4 Hz.
  - An 8 Hz tremor of a quarter degree is cut to under half.
  - A 2 rad/s turn trails by under 2 degrees.
  - With an eye at a scope, both terms are divided by `1 + (zoom − 1) × at_eye`, taking the view from the tick before. At X5 the same tremor shows 0.10 degrees in the scope, against 0.08 on the bare gun and 0.40 without the division. A 2 rad/s turn then trails by 2.4 degrees.
  - The palm stays on the controller.
  - It is on by default; the AIM SMOOTHING debug row switches it off.
- **Recoil.** Each shot strikes a critically damped spring (rate 30) that peaks about 1/30 s later and settles within 0.2 s. It turns the drawn gun muzzle-up about the rear palm and moves it back.
  - Per-profile `kick_turn` and `kick_back`:
    - rifles 2.6 degrees and 1.2 cm;
    - pistols 4 degrees and 1.5 cm;
    - revolver and sniper 6 degrees;
    - launchers 7 degrees and 3 cm;
    - shotguns 9 degrees and 4 cm.

    All are halved while braced.
  - The kick is drawn only (`DrawnAim`). Shots, tracers and the aim dot keep the tracked muzzle, so automatic fire does not climb.
- **Aiming and shots.** Shots use the tracked muzzle. The hit-scan target, and the rocket launch's target (`sub_001E8540`, `weapon+0x10`), are set along the tracked gun. The aim dot is drawn after post-processing at 12 m, as a guide; native spread still applies. It is off unless `vr_aim_dot` is set (VR SETTINGS → AIM DOT); the game's own reticle is hidden in immersive play.
  - The sniper's native scoped path replaces its bullet origin with the player's eye (`0x1DBFED`, `player+0x100`). Its `sub_001CEF40` hook writes the tracked muzzle into the caller's scoped origin before calculating direction. Unscoped shots already obtain that muzzle through the owner's locator query and keep their native path. The caller keeps that origin for its collision ray; changing only the target leaves the ray beside the drawn barrel near cover. The original spread calculation and vector W lane are preserved. Preview diagnostics report the actual shot origin/direction and the native origin; the sniper harness fires with lateral head offsets and opposite gun yaws in both aim modes.

## Loading

- **Sockets and rails** (`src/vr/interaction.h`). A socket captures ammunition near its opening, eases it onto a one-axis path and follows the hand's push to the seat.
  - Capture: within 50 degrees (65 for shotgun shells), 4.5 cm off the path, from 4 cm outside to 3 cm past the seat.
  - Hold: through 75 degrees and 7.5 cm of drift.
  - Loading: reaching 90% of the travel loads while still held. Releasing captured ammunition seats it from its depth over `seating_seconds`.
  - Wrong-end-first ammunition is never captured. An uncaptured release drops it back to the pouch.

  A rail measures a grasped mechanism from where the hand took hold. Interaction reads the raw controller; the 65 cm reach limit only shapes the drawn hand.
  The P90 charging-handle wrist target sits 6 cm left, 4.5 cm below and 3 cm behind its native action pivot, so the fist meets the exposed front of the left-side handle. Capture is 14 cm and retention 20 cm, with the existing 8 cm stroke. Its target is calibrated once from the resting rig, keeping transient action poses out of the grab test. A 3.5 cm core protects the foregrip centre. Outside it, reaches at least 2 cm above and 1 cm left of the support palm prefer the handle within its capture range; elsewhere the nearer target wins. Magazine-body contact keeps its existing priority, and an already-held brace remains latched until release.
  The Uzi bolt uses its measured resting target (`−0.0252, 0.0545, −0.0757` m). Native action reports from transient reload poses do not recalibrate that target, which could put it beside the rear handguard and let support win a bolt reach. The hand racking it is drawn from the left controller's tracked wrist, not from a native wrist aligned at the grab, so its bend does not depend on how both hands were turned when it took hold.
  The sniper (`BG1_SNR`, `bolt_action`) enters `NeedsRack` after every shot, including the last. Its 8 cm bolt pull clears the spent case without decrementing live ammunition again. Support stays latched until released; magazine removal remains available, and insertion preserves the pending cycle. Its action target is calibrated once from the resting rig. The drawn bolt uses that resting pose plus the manual stroke; native shot-animation bolt sounds and shell ejection are suppressed.
  Sniper contact uses `SniperGrasp`: the front-of-hand probe `(0.045,0.010,−0.120)` m reaches the visible left-side handle, offset `(−0.025,−0.001,−0.028)` m from its action pivot. Capture is 6 cm and retention 12 cm. The tracked hand uses a loose half-closed slide grasp while racking. Magazine pickup instead checks a palm probe against the exposed body, with 2.5 cm side/bottom tolerance and a flat ceiling 1 cm below the seated pivot. A high receiver/bolt reach cannot take the magazine through its top; the carried magazine puts that body in the fist.
- **Ammunition accounting.** Rounds move only on ejection and insertion, so switching weapons can't duplicate them. Timed reloads and animation-driven transfers are suppressed for the active physical weapon, and pausing keeps an interrupted reload. A trigger pulled on an empty magazine (`0x1EFCB1`) plays the dry click `sub_0014C6F0` only when no reserve is left, and otherwise starts the timed reload; a gun that can't fire never passes the trigger on. So `VrWeaponUpdate` plays the click itself (on `[[0x2D0D60]+0xD3C8]+0xC`) on each update the right trigger is past 0.6 while the weapon frame is `dry`; it reads the controller, because a gun that can't fire has its trigger zeroed in `game_input.cpp`. It is `dry` with an empty magazine, with the ammunition out or on its way in, and with a fresh load whose action or cylinder is still open. It is not `dry` while a fired case waits for its pump or bolt, or while the action is held back. The click has its own guard (`+0x1320`, set to 3 on each call), so a held trigger clicks once. Weapon pickups can reuse a guest object address, so profiles reset on a new weapon generation.
- **Free left hand.** An empty, unbraced hand uses the tracked wrist basis and relaxed fingers, including the Uzi's 14 visible joints. It does not retain the native fore-end grasp. Braced native hands keep their authored pose; ammunition and actions use their existing grasps.
- **Held ammunition.** Fresh ammunition is taken by a grip at the left hip pouch. The pistol magazine and SPAS shell have authored finger grasps. Other magazines borrow the pistol's grasp, with a measured offset for the MP5's curved body. The P90's fresh magazine runs along the thumb, across the curled fingers. Palm down, it lies flat with its feed end pointing left. Its body centre stays at the fist point. A P90 magazine taken from the gun keeps its exact attachment relative to the tracked hand. Other ammunition is held at a generic point ahead of the controller. Held ammunition takes the orientation it had while seated.
- **Ejected magazines** fall along the insertion path at 0.6 m/s, under gravity, for one second. They are not laid on the floor, because the game floor isn't at the tracked floor's height.
- **Magazines by hand** (`magazine_by_hand`). On the AK, sniper rifle, heavy machine gun, P90, MP5 and G36, a fresh grip on the seated magazine takes it out with the gun's rounds. It counts when the magazine carried by the tracked hand lies within 7 cm of the seat. The hand's rotation enters this test; the same distance resolves priority against the foregrip and bolt.
  - The P90 uses a body-contact grasp instead: a fist point is within 3 cm of the magazine's main body, 2.5–28.5 cm behind its front pivot. The feed connector is excluded so the bolt remains distinct. The hand and magazine retain their poses at pickup and move freely during extraction. After clearing the seat by 6 cm, returning at least 3 cm engages the insertion socket. Opening the hand before lifting, within 3 cm of the seat, leaves the magazine seated. The P90 keeps the same tracked wrist basis while reaching and carrying.
  - Pushed back in, it reloads exactly those rounds.
  - Let go clear of the gun, it drops and its rounds return to the pouch.
  - Magazines that drop free on a button (pistols, Uzis, M16s) keep the eject button.
- **Actions.**
  - **Racking a ready gun.** Pulling the slide or bolt throws out the chambered round, and the gun can't fire while the slide is more than 10% back. A hand nearer the slide or bolt than the support palm works the action instead of bracing.
  - **Pumps** are worked by the supporting hand for as long as it holds the gun. The back stroke latches at 85% of the travel, and the cycle finishes within 30% of the front. Overshooting stops at the ends. Letting go at the back leaves the pump back.
  - **Pump lock.** A cocked pump moves only while right A is held, as on a real slide release. After a shot or an empty reload it is free.
  - For a hand-worked pump, the shot animation's shell eject (`sub_001E8830`, keys `0xB22EDCC0`/`0xB76B1021`) and its pump sounds are skipped. The shell is thrown out on the hand's back stroke through `sub_00162FE0`, for types whose data marks them as ejecting (`+0x6C`).
  - A hand-worked pump other than the SPAS's is drawn from its measured rest position plus the hand's stroke, not from the native bones.
- **Breeches** (`breech`, `breech_shift`, `breech_swing`).
  - **Revolver.** The cylinder swings a quarter turn about its crane (`Pistol_Magazine_Pin`). The cylinder bone `Pistol_Magazine` is drawn from palette slot 46, past the arm mesh's 44 bones. It opens on A held, or on a flick: a roll of the gun's top to the left, started from a hand that hasn't rolled faster than 3 rad/s that way for 0.15 s, or has rolled the other way since (so a flick can start as the roll turns out of a wind-up), going on through pauses below 3 rad/s of up to 0.06 s, passing 6 rad/s within 0.08 s of rolling faster than 3, that has rolled 0.52 rad (30 degrees) with two updates or more above 6 rad/s. At 0.7 rad (40 degrees), the headset log showed ten flicks of 33 to 39 degrees, each with 4 to 7 fast updates in about 0.1 s, refused, while ordinary handling rolled 27 degrees or less with 1 to 3. The whole roll counts: when only the part above 6 rad/s counted, a hand's 45 degree flick in 0.16 s (peak near 10 rad/s) came to under 40 and the flick didn't work in the headset. Each roll that passes 6 rad/s is logged (`VR flick`) with its angle, fast updates, length and peak, counted or not. The same roll to the right shuts an open cylinder with nothing in the hand, empty or loaded. Opening moves the cylinder's rounds to the pouch; shut again before its speedloader is tipped out, they are loaded again (`cylinder_rounds`). A seated speedloader leaves the cylinder open in `NeedsRack`, the speedloader drawn at its seat (`SocketPose(feed,aim,1)`), and only that flick readies it; the rack path is off for a cylinder. Only a flick that does something counts: to the left in `Ready`, to the right in `Removed` or `NeedsRack`. No flick counts for 0.5 s after one, so the hand rolling back doesn't undo it. A flick the other way used to count too, and its 0.5 s held off the flick after it: the headset log showed a counted left flick 0.4 s after a speedloader seated, a second 0.6 s later, and the right flick that shut it 0.9 s after that. A fast roll that is ignored, already rolling that way or too soon after the last, is logged once (`VR flick ignored`). After that, right flicks still failed: the log showed fast right rolls ignored as already rolling that way when the hand had rolled right, then left, within 0.15 s, and a right flick ended at 23 degrees with the rest of it ignored 0.05 s later. With 0.35 rad and no rest or pause, ordinary handling and the hand's return after a flick counted. A single-update jump doesn't count either, because tracking glitches look like one; the weapon harness makes flicks with `turn_seconds`.
  - **Revolver hammer.** A shot (`fired`, phase `Ready`) leaves `hammer_down` set: the trigger is blocked and not `dry`, and the next press of right A clears it at once; held on to 0.35 s, the same press opens the cylinder as an eject, so an emptied revolver opens with one hold. Opening the cylinder clears it too. A two-handed hold lasts while the hammer is down, as through a pump's stroke. The shot is one first-person animation (native weapon state 1), its frame at the animation instance (`anim+0x54`) `+0x14` and `+0x18`, counting 60 a second from 2 to 108. Sampled from the bones: the hammer falls and the gun recoils until frame 30, the thumb reaches the hammer by 45, pulls it back until 73 (the cylinder turns at 70) and returns by 108. The wait (`weapon+0xDC`, 1.8 s) runs down with it. `RevolverShot` holds the frame and the wait at 30 while the hammer is down, and otherwise adds 50% to each of the game's steps, so the animation and its wait run at 1.5 times. Measured in the preview: held at 30 with the wait unchanged for 1.5 s; after A, 90 frames and 1.5 s of wait a second, ready to fire 0.95 s after the press.
  - **Grenade launcher.** `sliding_barrel`: a hold anywhere from the grip pushes the barrel 14 cm forward to open the breech, at 80% of the travel.
    - It is locked while loaded unless right A is held.
    - Opened after a shot, it keeps the fired grenade's case at the seat (`spent_in`, as the revolver's speedloader) until the muzzle tips 45 degrees up, when it falls out of the back. The game's own ejected case (`ThrowOut`) is no longer thrown on opening. A loaded grenade taken out with right A goes back to the pouch and leaves nothing in.
    - The closing hand is drawn on the barrel and keeps hold once it is shut.
    - The barrel's rest is frozen while it slides, and the drawn seat is recorded only with the breech shut.
- **Shot wait.** A shot sets the weapon's wait (`weapon+0xDC`) to the length of its animated pump, 1.37 s on the RM1. When the hand's pump stroke returns, the wait is cleared.
- **Reload sounds.** The animation event dispatcher (`sub_00179830`) turns an event name into a base-40 64-bit key and calls the sound handler `sub_0014D600`. Each weapon's events follow `UNLD`, `LD` and `COCK` names. `UpdateWeapon` reports the physical steps it took on each update (`WeaponSound`), and `VrTick` plays the matching events 0.25 s apart.

## Weapons

| Weapon | Notes |
| --- | --- |
| `BG1_PST` M9 | Authored grasp, original magazine mesh. The slide grabs within 12 cm and racks over 8 cm. |
| `BG1_SHG` SPAS | Authored shell grasp and fore-end grasp. The gate is under the middle of the port, 8 cm behind the sampled crimp contact. The span between the controllers is 31.4 cm. `--auto-pump` keeps the native pump after ordinary shots. |
| `BG1_RM1` | Gate under the receiver, shell tipped about 50 degrees. 7 cm hand pump after every shot. The bolt (`Shotgun_Door`) is drawn moving with the pump. |
| `BG1_MGN` revolver | Swing-out cylinder; the speedloader enters along the bore at any roll. Native cylinder pose sampled from the reload animation. |
| `BG1_GRL` | M203-style sliding barrel (`Shotgun_Pumpgrip`), one grenade, loaded nose first. `Shotgun_Clip` is not ammunition. |
| `BG1_RPG` | Rocket enters the tube's front, tail first. The rocket's target follows the tracked launcher. |
| `BG1_P90` | Magazine along the top (rig seat `0,0.0757,-0.0871`). Body-contact pickup and a recorded hand attachment for free extraction. Fresh magazine held across the curled fingers, feed end left when palm down, body centre at the fist point. Insertion path 30 degrees below level, 8 cm travel, caught within 6 cm. Its socket poses are valid tracked poses for the rendered magazine and hand. |
| `BG1_MP1` | Curved magazine grasp: the rear half of the body, 5.5 cm below and 3.5 cm ahead of its seated pivot, lies in the fist. The attachment places the hand 3.4 cm forward and 4.7 cm down from the borrowed pistol grasp. Pickup still uses the carried-pivot distance and the existing insertion socket. |
| `BG1_SM3` | Native support hand under the receiver, 11 cm ahead (`native_reach` 10 cm). Comes suppressed. |
| `BG1_AK1`, `BG1_SNR`, `BG1_HVY`, `BG1_P90`, `BG1_MP1`, `BG1_ASR` | Magazine by hand. The AK's `Bullets` bone travels with its magazine. |
| Others | Rig-seated socket and bolt rail with no weapon-specific geometry. |

Every first-person gun is kept in each level folder that uses it (`levels/level_NN/fpguns`). Black serves a gun missing from the current level from any folder that has it, so all 17 can be given anywhere.

- `BLACK_VR_GIVE` queues the inventory's own pickup: the type key, type and rounds at `player+0x278` +0x30/+0x44/+0x40, and state 1 at +0x38.
- While a give is pending, the drop of the replaced gun (`sub_001E0EB0` returning to `0x1E2A4A`) is skipped.

## Suppressor

- **The game's side.**
  - Y on the pad reaches `sub_001BB2F0`. It acts only if the inventory's suppressor table (inventory `player+0x278`, table at `+0x14`, one byte per type) has the gun's byte. The Glock and `BG1_SM3` start with theirs; the AK's is set by picking up its suppressor on level 2.
  - Y sets the weapon state `0x17` (fit) or `0x18` (remove). The animation events in `sub_001E8830` then call `sub_001C29A0` and set `weapon+0x108`.
  - The player draws its attachment model (`player+0x26C`) while `player+0x3A5` is set.
- **By hand.**
  - **Taking it off.** A fresh left grip within 6 cm of the fitted tube, with the wrist more than 4 cm ahead of the support palm, takes it off along a socket from 4 cm ahead of the muzzle. It stays in the fist where it was taken.
  - **The chest.** Let go away from the muzzle, it goes to the chest at an offset of (−0.12, −0.30, −0.19) from a neck point 10 cm below and 9 cm behind the eyes. It faces the body's yaw (`BodyYaw`):
    - dragged along when the head turns more than 30 degrees away from it;
    - otherwise easing toward the head's yaw over about 2 s;
    - over 0.25 s while looking down more than 35 degrees.
  - **Fitting it.** Caught on the muzzle path and pushed home, or let go there, it is fitted. `VrTick` commits the change as the animation events would.
  - **Drawing.** In the hand or on the chest, it is drawn as if fitted, with the stand-in locator at its own pose.
- **Left grip + X** sends the game's Y, which plays the native animation. The drawn hand doesn't follow it.

## Debug rows

RECOMP SETTINGS → VR DEBUG (`src/common/menu.cpp`) makes requests that `VrTick` applies (`game/debug.h`). Nothing is saved.

- **Refill:** the magazine (`weapon+0xF4`, +0x18) and three magazines of reserve.
- **No damage:** holds health (`player+0x2F0`) at full each tick: 1200 on the two easier difficulties, 750 on the two harder (`[0x2D45F0]+0x2014C`). A single hit larger than full health can still kill.

## Testing

- **`tools/check-vr.sh`** builds `tools/vr-check.cpp` against the interaction code and runs it three ways: physical reload, `--auto-pump` and `--button-reload`. It takes seconds and needs neither a game nor a GPU. It reports every failure, then exits non-zero. It doesn't cover the drawn rig.
- **The preview** is a second copy of the game in its own folder, with its own `black.toml` and `hdd`. Simulated controller poses come from a file. It can run without a headset.
  - `run-vr.sh --preview` reads `.local/vr-preview.toml`.
  - `tools/vr-preview/preview.py` drives `BLACK_VR_POSES`, `BLACK_VR_STATE`, `BLACK_PAD_COMMAND` and `BLACK_VR_GIVE`.
  - The state file reports what is drawn as well as what the logic uses (`drawn_*`, `socket_reading`). It is written to a temporary file and renamed, as the pose file is.
  - Poses are read at most every 100 ms and snap, so a quick turn arrives as a single-update jump. A hand's `turn_seconds` makes the game ease it to its new rotation over that long, sampled each frame, which is how the weapon harness makes a flick.
  - `XBE_SNAPSHOT=N` saves the window every N seconds and keeps the last 32 (`XBE_SNAPSHOT_KEEP`). `Preview.snapshot()` waits for the first one saved after the last pose was sent, so a picture can't show an earlier state.
- **`tools/vr-preview/weapons.py`** drives all 17 weapon types the way a player does, in about 12 minutes per seed. It aims at what the game draws, never at the logic's own constants, with hands that miss by up to 3 cm and 15 degrees and glide between poses. It stops its preview when it ends.
- **`tools/vr-preview/mesh.py`** reads a held gun's first-person mesh, skinned with its posed palette, in the muzzle frame VR draws it in. It prints each bone's bounds, a side profile along the barrel, and each part's vertex buffer with the area its faces turn each way.
- **Lessons.**
  - Checks that derive targets from the interaction's constants passed a gun placed 47 cm off. Aim at the drawn geometry.
  - Teleported hands and half-written pose files caused false strokes and dropped holds. Glide, and write files by renaming.
  - A missing measurement must count as a failure, not a pass.
  - Preview scripts written for one feature (scope, revolver flick, crouch) took more fixing than they caught: a roll-back sent late and pictures two seconds old. They couldn't judge feel either, so they were removed. Feel is tried in the headset.
  - Snapshots every 2 s can't show a recoil kick, and the preview has no audio. Those need the headset.
