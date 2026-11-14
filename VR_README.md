# Black VR

Black in PC VR, with tracked aiming and physical reloads, through OpenXR and the Vulkan renderer. It was developed on Linux with a Quest 3 streamed through [WiVRn](https://github.com/WiVRn/WiVRn), on an RTX 3060 Laptop GPU. Windows builds exist but have not been tried in a headset.

What is planned and unfinished is in [VR_PLAN.md](VR_PLAN.md), and how it works is in [docs/vr-notes.md](docs/vr-notes.md).

## Play on Linux with WiVRn

1. Build the game (see [README.md](README.md#building-on-linux)).
2. Install the launcher once:

   ```sh
   tools/install-vr-launcher.sh --wivrn
   ```

   This adds a **Black VR** entry to WiVRn's headset launcher and the desktop's application menu, and a **Black VR (frame timings)** entry that also logs frame timings to `.local/vr-run.log`. The timings read the clock several times a draw, which can cost frames on a PC whose kernel has fallen back to the HPET clock, so play with the first entry. It also makes Black start when the headset connects, and enables WiVRn's user service. Your existing WiVRn settings are kept, with a backup when the application changes. Without `--wivrn`, only the application entry is added.
3. Start WiVRn on the PC, open WiVRn on the headset and connect. Black starts by itself. After quitting it, start it again from WiVRn's launcher. The PC can stay at its login screen: the launcher uses a private X display when no accessible desktop display exists. Install `xvfb-run` and `xauth` for this mode. To make WiVRn available before desktop sign-in, enable user lingering with your system's login manager.

Sound goes to the headset's WiVRn playback device, whatever the PC's default output is. Black switches to it if it appears or reconnects after the game starts. Quitting from WiVRn closes the game. Closing WiVRn on the headset, or leaving the headset off, closes it after 10 minutes: WiVRn can't tell the game which of the two happened. Only one copy runs at a time, and a relaunch waits up to 3 s for the last one to exit. If OpenXR doesn't start, the game closes instead of staying open on the desktop. GameMode is used when installed; `BLACK_VR_GAMEMODE=0` turns it off.

Menus and films appear on a large screen that stays where it is in the room, and gameplay is in immersive stereo. The screen comes up in front of you whenever play gives way to a menu, a film or loading. To bring it in front of you again, hold the Meta button or press left grip + Y. The desktop mirrors the left eye.

## Windows (untested in a headset)

The Windows build uses the same Vulkan renderer and OpenXR code, so it should work with any OpenXR runtime that takes Vulkan: Quest Link or Air Link, Virtual Desktop, Steam Link or SteamVR. Make that runtime the active OpenXR runtime, connect the headset and start `BLACK.exe`.

- VR starts whenever the runtime has a headset. Without one, or with `--no-vr`, the game runs on the desktop.
- The options below go on `BLACK.exe`'s command line, for example in a shortcut. The `BLACK_VR_*` environment variables work too.
- The headset's audio is used when the runtime makes it the Windows default, as Link and Virtual Desktop do.
- HDR output is only in the Direct3D 12 build (`-DBLACK_D3D12=ON`), which has no VR.

To build the release zip on Linux, run `tools/build-windows.sh --accept-microsoft-license`. It cross-compiles `BLACK.exe` and packages `BLACK-VR-Windows.zip`. The flag accepts Microsoft's license for the MSVC runtime and Windows SDK it fetches through [xwin](https://github.com/Jake-Shadle/xwin). To ship the Visual C++ runtime in the zip, put `msvcp140.dll`, `vcruntime140.dll` and `vcruntime140_1.dll` in `.local/windows/vcredist`; otherwise players install the [Visual C++ Redistributable](https://aka.ms/vs/17/release/vc_redist.x64.exe). On Windows, `build.bat` works once the [Vulkan SDK](https://vulkan.lunarg.com/sdk/home#windows) is installed.

## Options

```sh
./run-vr.sh --button-reload   # the original timed reload instead of physical reloads
./run-vr.sh --screen          # the floating screen throughout
./run-vr.sh --smooth-turn     # smooth turning, 90 degrees a second at full stick
./run-vr.sh --auto-pump       # the SPAS pumps itself after ordinary shots
./run-vr.sh --plane-hud       # health and ammunition on the floating HUD instead of the wrist
```

Snap turn is 30 degrees by default; `BLACK_VR_SNAP_DEGREES` sets 15–90. Which way the left stick moves you is the MOVEMENT row in [VR settings](#vr-settings).

**Recentring.** Recentre (left grip + Y, or hold the Meta button) standing up. Recentring also matches your height: the game's eyes are 1.45 m above its floor, so the view and hands are raised by the difference to your eye height above the real floor. Seated, or below 1.45 m, the game's height is kept.

## Controls

| Quest control | Action |
| --- | --- |
| Left stick | Move, menu navigation |
| Left stick click | Crouch (crouching for real works too) |
| Left trigger | Aim, scope; on the M16A2, its grenade launcher instead |
| Left X | Grenade; on the M16A2, its grenade launcher, as in the game |
| Left Y | Change weapon |
| Left menu | Start, pause |
| Left grip + Y, or hold Meta | Recentre |
| Left grip + X | Fit or remove the suppressor with the game's own animation |
| Left grip + menu | Objectives |
| Left grip near the gun | Hold the gun with two hands, until you open the grip |
| Left grip closed, then punch | Melee with the left fist, knuckles first |
| Swing the gun's butt or a pistol's grip | Melee with the gun: a long gun's stock or a launcher's rear end leading, a pistol's grip downwards |
| Right stick left/right | Snap turn, or smooth turn |
| Right stick up | Firing mode, scope zoom |
| Right stick down | Health pack |
| Right stick click | Melee, with the gun as on the pad |
| Right trigger | Fire |
| Right A tap | Confirm menus and tutorial notices; cock the revolver's hammer after a shot |
| Right A hold (0.35 s) | Eject the magazine; on a cocked pump gun, release the pump |
| Right B | Interact; back in menus |

Aiming follows the right controller and is right-handed only. Aim with the gun's own sights; the game's own spread still applies. Aim assist is off.

The sniper rifle's scope works as a real one. Bring an eye 5–16 cm behind its eyepiece and the magnified picture shows in the lens, with a cross; it fades out by 22 cm. Holding your eye there aims, as the left trigger does, and right stick up steps the zoom from X2 to X5. Your selection stays set when you lower the rifle or cycle the bolt between shots. The game's flat scope screen isn't shown.

## Holding a gun

Your right hand's grip is where the gun's grip is. Each gun has one **support spot** for the left hand:
- on the fore-end where the game draws its support hand;
- under the barrel 14 cm ahead of your right hand on the Uzi;
- beside the grip on pistols and the revolver, where the left hand cups the right.

Picking up or switching to a weapon cuts directly to its holding pose in VR. Once its assets are loaded, you can take the support grip without waiting for a draw or cocking animation, including when the weapon is empty.

Close the left grip within 12 cm of the spot to take hold. A hand still closed from pushing ammunition home must open first. The hold lasts until you open the grip, however far your hand drifts.

On long guns and the Uzi, the left hand steers: the gun turns about your right hand to point along the line to your left hand. Taking hold never jumps the aim, and shouldering the gun or sliding your hand along it never changes it. Pistols keep the right controller's aim.

While your hand is nearly still, the controller's small tremor is smoothed out of the gun's turning. Deliberate turns pass straight through. Looking through the sniper scope, the smoothing grows with the zoom, so at X5 the picture shakes about as much as the bare gun does; the gun follows a quick turn a little later there. Each shot kicks the drawn gun muzzle-up and back a little, half as much with two hands. The kick is only drawn, so shots keep going where you point.

## Reloading

An empty gun clicks when you pull the trigger: with its magazine empty or out, and after a reload until you work the action. It doesn't click while a pump or bolt waits to be cycled after a shot.

Fresh ammunition comes from a pouch at your **left hip**, about 24 cm left of, 53 cm below and 10 cm behind your recentred head. Grip there to take a magazine, shell, rocket, grenade or speedloader.

**Magazine guns**
1. **Take out the old magazine.** Hold right A for 0.35 s to eject it; it falls out. On the AK, sniper rifle, heavy machine gun, P90, MP5, G36, M16 and M16A2 you can also grip the seated magazine and pull it out. It keeps its rounds: push it back in to reload with them, or let go of it away from the gun to drop it (its rounds go back to the pouch).
   On the P90, open the support grip first, then close your hand around the magazine body and lift it freely. Letting go before lifting leaves it seated. Bring an extracted magazine back towards its place to engage the loading guide.
   On the heavy machine gun, first lift the feed cover: grip it anywhere along the top of the receiver, back to just above your right hand, and swing it up and forward. Let go once it's a third of the way up and it springs open. The box under the left side comes out only with the cover up: hold it from the left, palm on its side, and pull it down. To put one back, bring it up under the gun until it catches, and push it up. Holding A ejects the box and opens the cover too. The gun fires again once you push the cover back down until it latches.
2. **Take a fresh one** from the hip. The P90 magazine lies across your closed hand, flat with its feed end pointing left when your palm faces down.
3. **Bring it to the well, top first.** It is caught when it's near the opening and roughly lined up. Push it in, or let go once it's caught and it seats itself. The P90's magazine sits on top of the gun: lay it on the top a few centimetres behind its place and slide it forward and down, or lower it straight on.
4. **After an empty reload, work the action:** grip the slide or bolt and pull it back about 8 cm. On the P90, reach for the exposed charging handle on the left side. Racking a loaded gun throws out the chambered round.
   The sniper rifle also needs this bolt pull after every shot. It ejects the fired case without discarding another live round. You can replace its magazine before cycling the bolt; insertion does not bypass the required pull.
   Use the front of your left hand to catch the sniper's exposed left-side handle; your wrist can stay clear of the receiver. Its magazine is grabbed around the body below the receiver.

**Shotguns** (SPAS, RM1)
- Push shells in, crimp end first, at the loading port under the receiver. You can load several before pumping.
- After every shot, pump with the supporting hand without letting go: pull most of the way back, then push forward. If you let go at the back, grip again and push forward.
- A cocked pump is locked, as on the real gun. Hold right A to release it.

**Revolver**

After each shot the hammer stays down: tap A to cock it before the next one. Holding A cocks it and swings the cylinder out.

1. Flick it to the left, or hold A, to swing the cylinder out. A flick rolls the gun's top over quickly by 30 degrees or more and stops, swinging the muzzle further than the gun rolls, from a hand that wasn't already rolling that way; turning the gun over to look at it doesn't count; a small wind-up the other way is fine, and rolling your hand back afterwards doesn't count.
2. Tip the muzzle up, past 45 degrees, to let the old speedloader fall out. Until it does, you can't take a new one.
3. Take a speedloader from the hip and push it into the back of the cylinder. The cylinder stays open.
4. Flick it to the right to swing the cylinder shut. Only then can it fire.

A flick to the right also shuts the cylinder without loading. If the old speedloader is still in, the revolver keeps its rounds; if you tipped it out, the revolver is empty.

**Grenade launcher**
1. After a shot, grip anywhere from its grip along the barrel and push forward about 14 cm to open it. While it is loaded, hold right A as you push.
2. After a shot, tip the muzzle up, past 45 degrees, to let the fired shell fall out. Until it does, you can't take a new grenade.
3. Push a grenade, nose first, into the back of the barrel.
4. Pull the barrel back to close it. Your hand keeps hold of the gun afterwards.

**M16A2's grenade launcher.** It holds one grenade, and its barrel is locked while loaded.
1. After a launch, brace the rifle and push your left hand forward about 9 cm. The barrel slides open, the fired case falls out, and your hand keeps hold of the barrel. Open your hand to leave the barrel open; pulling it back shuts it, empty.
2. Take a grenade from your left hip. While the barrel is open, the pouch gives grenades instead of magazines.
3. Bring it, nose first, to the back of the open barrel. It slides in by itself.
4. Grip the barrel and pull it back about 11 cm to close it. Your hand keeps hold of the rifle.

The launcher fires on the left trigger or left X once it is closed on a grenade, whatever the rifle's reload is doing; otherwise it clicks. To take a magazine while the barrel is open, shut it first, loaded or empty.

**RPG.** Push the rocket into the front of the tube, tail first.

Ammunition let go before it's caught goes back to the pouch with a short buzz, and nothing is spent. Rounds move only when ammunition leaves or enters the gun, so switching weapons can't duplicate them. Pausing keeps a reload in progress. Each step plays the gun's own reload sound.

## Suppressor

The Glock and SM3 come with a suppressor. The AK takes one once you pick up its suppressor on level 2. The M16A2 comes with one on Black Ops difficulty.

- **Take it off.** Grip it anywhere along its length and pull it forward off the muzzle. It stays in your fist.
- **Store it.** Let go of it away from the muzzle and it goes to the left of your chest, about 40 cm below your eyes. It turns with your body, not your head: glances leave it in place, and it settles in front of you a couple of seconds after you turn. When you look down for it, it comes in front within a quarter of a second.
- **Fit it.** Grip it on your chest, bring it to the muzzle along the barrel and push it on, or let go once it's caught.

## Crouching

Crouch or kneel for real and your body in the game goes down with your head: enemies aim lower, and their shots have to reach the lower body to hit you. Whether that keeps you safe behind cover hasn't been tried in a headset yet. It follows your head down to 60 cm, measured from the highest you have stood since recentring, so recentre standing. Walking speed doesn't change. The stick crouch still works on its own or together with a real crouch.

## Health and ammunition

Health and ammunition are on the back of your left forearm, like a watch: raise the forearm across your body, palm down, and look at it. The rest of the HUD (objectives and notices) floats ahead of you, kept away from the edges of the view.

## VR settings

Options → **VR SETTINGS**, directly below RECOMP SETTINGS in the pause and main menus, or the VR SETTINGS tab in the F10 panel. These are saved with the other settings.

| Row | What it does |
| --- | --- |
| MOVEMENT | What pushing the left stick forward moves you along. HEAD (the default): where you look, changing as you look around. HEAD, LATCHED: where you looked as you pushed the stick, kept until you let it go back to the centre, so you can look around while moving; turning with the right stick still turns it. LEFT HAND: where the left controller points. Pointed within 30 degrees of straight up or down, as when taking a magazine from the hip, it keeps the way it last pointed |
| AIM DOT | Off by default. On, a dot floats 12 m ahead of the gun as an aim guide. It isn't a predicted hit |
| RELOAD HINTS | On by default. If you stay on a step of a physical reload for 5 seconds, the next thing to do is written below the view, such as TAKE A MAGAZINE FROM YOUR LEFT HIP. With an empty gun, the 5 seconds start when you pull the trigger. Off, no hints are shown |
| PLAYER BODY | On by default. On, you see a body below the first-person arms when you look down. Off, only the arms are drawn, and the headset's body tracking is stopped |
| BODY TRACKING | HIGH by default. If your headset sends body tracking, the body you see when looking down turns and leans with your chest, and the arms hang from your shoulders and bend at your elbows. HIGH asks a headset that can follow your arms and chest with its cameras, such as the Quest 3, to do so; it uses more of the headset's processor. LOW works them out from your head and hands. Where the headset or runtime offers no choice of quality, the row is ON or OFF instead. OFF stops body tracking, and the body follows your head. A headset that doesn't send body tracking shows OFF (UNSUPPORTED HEADSET) |

## VR debug

Options → VR SETTINGS → **VR DEBUG**, in the pause or main menu. In the F10 panel, open VR DEBUG from the VR SETTINGS tab. Back returns to VR SETTINGS. Step a row with left, right or A. Nothing is saved.

| Row | What it does |
| --- | --- |
| GIVE GUN | NONE, then each of the 17 guns. Choose one to receive it with full ammunition on resume. An already-owned gun is refilled and selected, without recreating it. Separate from the recoil tuning selector |
| SUPPRESSOR | Gives the held (or about-to-be-given) gun a suppressor, waiting on your chest, or takes it away. It shows only on levels that load its model, such as level 2 |
| REFILL AMMO | Fills the held gun's magazine and reserve |
| NO DAMAGE | Keeps your health full until the game closes |
| AIM SMOOTHING | Switches the gun's smoothing off to compare, until the game closes |
| DISABLE FLOURISHES | On by default. Standing still, a gun's idle breathes and then, every 9 to 37 seconds, plays a flourish: the hands rack the slide, check the magazine or spin the revolver's cylinder. In VR your hands don't do it, so the parts would move by themselves; on, the idle skips it. Off plays them, until the game closes |

The **RECOIL: PER GUN** rows keep separate values for each weapon until the game closes. Selecting another gun does not equip it; changes to the held gun apply as soon as you resume, without re-equipping. The drawn gun and the hands gripping it recoil together on every weapon; bullet aim stays on the tracked muzzle.

| Row | What it does |
| --- | --- |
| GUN | Selects the weapon to tune, starting with the held gun if available. Remembers your selection |
| MUZZLE LIFT | Peak upward rotation from one shot, about the shooting hand. 0–30 degrees, stepped by 0.25 degrees |
| PUSHBACK | Peak backward movement from one shot. 0–15 cm, stepped by 0.1 cm |
| SPRING SPEED | Higher means a sharper kick and faster recovery, keeping the same isolated-shot peak. Peaks after roughly 1 / speed seconds. Starts at 18 on the SPAS, 14 on the pump shotgun and 30 on other guns; range 5–100, stepped by 1 |
| RESET THIS GUN | Restores the selected gun's lift, pushback and spring speed; other guns and shared values stay as they are |

The **RECOIL: ALL GUNS** rows apply to every weapon:

| Row | What it does |
| --- | --- |
| TWO-HAND STRENGTH | Percentage of lift and pushback while braced. Starts at 50%; 0–100%, stepped by 5%. 100% gives no reduction |
| ACCUMULATION CAP | Successive shots can stack before the kick settles. Limits the resulting strength to a multiple of one full kick, before the two-hand reduction. Starts at 1.5x; 1.0–5.0x, stepped by 0.1x |
| RESET SHARED VALUES | Restores 50% two-hand strength and a 1.5x cap; per-gun values stay as they are |

Record the values you prefer before closing the game; debug tuning is not saved. RESET THIS GUN returns to that weapon's current built-in defaults, including its spring speed.

## Support

| Weapon | State |
| --- | --- |
| M9 pistol, SPAS, AK, Uzi, RPG, RM1, revolver, grenade launcher, P90, SM3, G36, sniper rifle, M16A2 | Played in the headset, and pass the preview weapon checks; the latest fixes are not yet re-checked in the headset |
| Heavy machine gun, M16, Glock, MP5 | Pass the preview weapon checks; no headset reports yet |
| Melee | A punch of the free left hand strikes where the fist is, as the game's melee does. A long gun's butt, a launcher's rear end and a pistol's or the revolver's grip strike too |
| Grenades, alternate fire | Original button actions. The M16A2's grenade launcher also fires on the left trigger, with one hand or two, and is loaded by hand. It can't throw hand grenades |

## Your body

Look down and you see a body below the first-person arms, in every level. It crouches with your head. If your headset sends body tracking, it turns and leans with your chest, and the arms hang from your shoulders and bend towards your elbows. Otherwise it follows your head, turning whenever you look aside, and the arms hang from the base of your neck. Its legs step as you move with the stick, and with body tracking also as you walk in the room. PLAYER BODY in VR SETTINGS turns it off, and BODY TRACKING chooses the tracking's quality or turns it off. Body tracking has been tried on a Quest 3 through WiVRn; other headsets and runtimes haven't been tried.

## Known limitations

- Recoil, smoothing and the latest weapon fixes have not yet been tried in the headset.
- The sniper scope hasn't been tried in a headset yet. With an eye at it, the world is drawn a third time, which costs about 6.5 ms of CPU a frame in the first room.
- Dropped magazines fall for a second and vanish; nothing rests on the floor.
- Only the pistol magazine and SPAS shell are held with authored fingers.
- Leaning into walls isn't prevented.
- Losing the OpenXR runtime may need a restart of the game.
- About 51–54 fps in the first room on an RTX 3060 Laptop (CPU limited); the 72 Hz target is open.

## Development

```sh
python3 tools/prepare_assets.py '.assets/Black (USA).iso' --compact
cmake --preset release
cmake --build --preset release
tools/check-vr.sh
./run-vr.sh --preview --diagnostics
```

- **Preview.** `--preview` runs without a headset. It reads controller poses from `.local/vr-preview.toml`, which you can edit while it runs:
  - positions are OpenXR metres and angles are degrees;
  - `grip` and `trigger` range from 0 to 1, and the buttons are booleans;
  - `valid = false` on a pose simulates losing tracking;
  - `[preview] stereo = false` renders one view.
- **Diagnostics.** `--diagnostics` writes `.local/game-state.txt` and logs reloads and shots; `--perf` logs frame timings once a second. To press buttons in that game only, write commands such as `START 250`, `A 250`, `LY=1 1000` or `RT 500` to `.local/pad-command`.
- **Testing a weapon.** `BLACK_VR_GIVE=BG1_AK1` hands that gun over once gameplay starts. Set it to a file path to give whichever gun the file names each time it changes.
- **`BLACK_AUDIO_DEVICE`** selects another SDL playback device by name.
- **Weapon harness.** `tools/vr-preview/weapons.py` runs every weapon type through a private preview copy on Linux (see [docs/vr-notes.md](docs/vr-notes.md#testing)).
  `tools/vr-slot.sh run` supplies a private X display when needed. For a direct
  run without a desktop, use `tools/with-display.sh python3 tools/vr-preview/weapons.py ...`.
- **Rules.** Working rules for changes are in [AGENTS.md](AGENTS.md).

The original ISO is never modified. Extracted assets, saves, captures and analysis dumps stay out of Git. The Linux SDK's provenance is in [sdk/UPSTREAM.md](sdk/UPSTREAM.md).
