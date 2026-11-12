# Black VR plan

The goal is a PC VR version of Black: Linux first, then Windows. Tracked aiming and physical reloads come first. The first target is a Quest 3 streamed through WiVRn from an RTX 3060 Laptop (6 GB) PC.

Product first. Prioritise playable builds and real game integration. Keep checks on graphics correctness, input, ammunition accounting, resource lifetime and crashes. Preserve the existing game improvements and saves. Keep game assets, generated code and local captures out of Git.

How the finished parts work is in [docs/vr-notes.md](docs/vr-notes.md); how to play is in [VR_README.md](VR_README.md).

## Workstreams

| # | Workstream | State |
| --- | --- | --- |
| 1 | **Linux baseline:** native Vulkan/SDL3, audio, input, saves | Done |
| 2 | **Diagnostics:** simulated poses, state file, preview copy, focused checks, weapon harness | Done |
| 3 | **OpenXR:** session lifecycle, swapchains, Touch actions, haptics, recentring, quit and relaunch | Done; recovery after a runtime loss may still need a restart |
| 4 | **Stereo:** per-eye targets, direct draws, glow buffers, first-person depth, menus and films on a virtual screen | Done; particles, shadow cameras, damage effects and scene transitions not yet checked visually |
| 5 | **Player:** snap and smooth turn, head- or hand-relative movement, eye height, physical crouch, arms | Done, except collision-aware leaning and going prone |
| 6 | **Weapons:** tracked aim and shots, registered grips, two hands on every gun, recoil, smoothing, effects on the drawn gun | Done; aim feel needs the headset |
| 7 | **Reloads:** physical removal, retrieval, insertion and actions for all 17 types, with game-authoritative ammunition | Done; five types have no headset reports yet |
| 8 | **Arsenal:** suppressor by hand; scopes, alternate fire, grenades and melee | Suppressor, sniper scope, the left punch and gun strikes done; grenades keep their original button, and the BNS's launcher also fires on the left trigger |
| 9 | **Presentation:** HUD plane, watch, title card, Quest prompts, VR settings and debug rows | Partly done; pointer menus, subtitles and comfort options open |
| 10 | **Performance and delivery:** 72 Hz, adjustable resolution, launcher, Windows release | Launcher and Windows build done; performance open |

## Acceptance

- Correct stereo and responsive tracking.
- Weapon aiming independent of the head, matching where shots actually go.
- Verified physical reloads across the support matrix in [VR_README.md](VR_README.md); anything unfinished is marked unfinished.
- Usable campaign input, menus, subtitles, saves and transitions.
- A measured configuration, reproducible builds and focused regression checks.
- Build and preview checks reported separately from headset validation and comfort.

Standalone Quest execution, native macOS gameplay, full-body IK and general world physics are out of scope.

## Open work

Needs the headset:
- The heavy machine gun, BNS rifle, M16, Glock and MP5, which have no headset reports yet.
- The latest fixes to the M9, grenade launcher, revolver and P90.
- The heavy machine gun's feed cover and its box held from the side.
- Recoil and smoothing feel.
- The revolver flick, tipping its old speedloader out, and flicking the loaded cylinder shut.
- Tipping the grenade launcher's fired shell out.
- The P90's slide-on magazine.
- The chest suppressor's position.
- The watch's readability.
- Gun strikes: whether a butt or grip strike lands on enemies, their 2.5 m/s threshold, and whether fast aiming sets one off.
- Eye height on WiVRn's stage floor.
- Physical crouching behind cover: whether enemies stop hitting.
- The sniper scope: the picture, where the eye has to be, and the aim it holds.
- The BNS's grenade launcher on the left trigger, with one hand and two.
- The idles without their flourishes: standing still with a gun through its loop, whether the jump back shows.
- The title card after a restart or a death, on the flat screen as on a first start (a death not reached in the preview).

Gameplay:
- Grenades by hand: taken from a pouch at the right hip and thrown when the grip opens, with the hand's speed and direction. Not started: the game's throw (where its grenade gets its start, speed and direction) is not yet found. The hand's grenade locators are `J_B_Grenade_Loc` and `Grenade_Loc`.
- Alternate fire. The BNS's launcher fires on the left trigger or left X, and reloads itself in each shot's clip. Reloading it by hand is open. As decided:
  - One shell at a time, through its sliding barrel, as on BG1_GRL. The barrel slides 10.7 cm in the game's clip.
  - The barrel stays locked while loaded, with no way to unload a live shell. Right A ejects the rifle's magazine, so it can't unlock the barrel as on the GRL.
  - After a shot, the support hand opens the barrel by sliding it forward.
  - Shells are taken from the suppressor's place on the left chest, always, with or without a suppressor. The game gives the BNS none: no pickup names it, and only BG1_SM3 is fitted when created (`0x1E2B16`).
  - Should a BNS own a suppressor, it is fitted and removed only by left grip + X, and is never drawn on the chest.
  - The hip pouch keeps giving rifle magazines.
  - The launcher fires whatever the rifle's reload is doing.
- Hand grenades with the BNS: it has no throw clip of its own, and with the fallback (`SH_AR_S_104`) the throw stays in weapon state 0xD and never leaves the hand.
- A left-handed mode.
- Collision-aware leaning.
- Going prone: the body stops at 60 cm, and standing up under something low isn't checked.
- The suppressor's twist when fitted.
- Free-object physics for dropped magazines and ammunition.
- Authored grasps for ammunition other than the pistol magazine and SPAS shell.
- Flourishes by hand, in place of the idles' skipped ones: spinning the revolver's open cylinder, racking a slide with nothing to clear, pulling a magazine out to look at it.

Rendering:
- 72 Hz in combat, and adjustable resolution.
- The scope's third view costs about 6.5 ms of CPU a frame; it could cull to its narrow field.
- Screen-space lens flares, if any level uses them.

Presentation: pointer menus, subtitles, and comfort options for shake, sway, blur and zoom.

Windows: a run on Windows hardware through Link, Virtual Desktop or SteamVR.

Tooling:
- Ammunition bones are chosen by name. Classifying them by skeleton or skinning would catch misnamed parts.
- `check-vr.sh` is not wired into ctest or CI.
