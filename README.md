<p align="center">
  <img src="android/res/mipmap-xxxhdpi/ic_launcher.png" alt="Black VR" width="96" />
</p>

<h1 align="center">Black VR</h1>

<p align="center">
  <strong>Black</strong> (2006), rebuilt as an immersive Virtual Reality experience.<br />
</p>

<p align="center">
  <a href="https://github.com/dpusceddu/BlackVR/releases/latest"><img alt="Meta Quest" src="https://img.shields.io/badge/Meta%20Quest-1C2B33?logo=meta&amp;logoColor=white" /></a>
  <a href="https://github.com/dpusceddu/BlackVR/releases/latest"><img alt="Linux" src="https://img.shields.io/badge/Linux-FCC624?logo=linux&amp;logoColor=black" /></a>
  <a href="https://github.com/dpusceddu/BlackVR/releases/latest"><img alt="Windows" src="https://img.shields.io/badge/Windows-0078D4" /></a>
</p>

<p align="center">
  <a href="#features">Features</a> ·
  <a href="#installation">Installation</a> ·
  <a href="#ai-disclosure">AI Disclosure</a> ·
  <a href="#credits">Credits</a> ·
  <a href="#license">License</a>
</p>

---

## Features

- **Motion-Controlled Aiming:** Aim with the weapon in your hand using its real sights, and grab the fore-end with your off hand to stabilize long guns and reduce recoil.
- **Manual Reloading:** Swap magazines, rack slides and charging handles, load shotgun shells and work the pump, swing out and speedload the revolver's cylinder, crack open grenade launchers, and front-load RPG rockets.
- **Body-Mounted Gear:** Grab fresh ammo from your left hip, pull hand grenades off your right chest and throw them physically, and detach and stow suppressors on your left chest.
- **Physical Melee:** Close your left fist to punch, or swing your rifle's stock or pistol to strike enemies up close.
- **Physical Crouching:** Crouching in real life changes your hitbox in-game too.
- **Wrist HUD:** Check your health and ammo on the back of your left forearm.
- **Picture-in-Picture Sniper Scope:** Bring your eye behind the eyepiece for a live magnified sight picture with adjustable zoom.
- **Rich Settings:** Choose your movement direction (head, latched head, or left hand), switch between smooth and snap turning, toggle an optional reticle (dot or crosshair), choose how hard guns recoil, and more.

## Installation

Download the build for your platform from [Releases](https://github.com/dpusceddu/BlackVR/releases/latest), launch it, and follow the setup prompt to select your Xbox **Black** `.iso` (USA or Europe). Recompilation runs once locally; every launch afterwards opens straight into VR.

- **Meta Quest (Standalone):** Sideload `black-vr-release.apk`, copy your `.iso` onto the headset (setup can copy it into app data so the original can be deleted, or read it in place), and open **Black VR** from **Unknown Sources**.
- **Linux (PCVR):** Make `BlackVR-x86_64.AppImage` executable (`chmod +x`) and run it. Setup can add it to your app menu and WiVRn's in-headset launcher; saves persist in `~/.local/share/black-vr/`.
- **Windows (PCVR):** Unpack `BLACK-VR-Windows.zip` and run `BLACK.exe`. BlackVR uses OpenXR. **Virtual Desktop:** set OpenXR Runtime to VDXR; **SteamVR:** set SteamVR as your active OpenXR runtime. Saves, settings and the compiled game persist in `%LOCALAPPDATA%\BlackVR\`; to keep them beside `BLACK.exe` instead, put an empty `portable.txt` there.

## AI Disclosure

Frontier AI models were used extensively to implement this port. Even so, significant human time went into hands-on headset testing, steering good engineering practices, and packaging clean releases. In particular, dialing in weapon alignment, hand poses, aiming, and reload feel took extensive in-headset iteration. The first release followed over a month of frequent work and hundreds of commits.

## Credits

- [TGP482](https://github.com/TGP482) for [Xbox XBE Recomp](https://github.com/TGP482/XboxXBE-Recomp) and the [BLACK-XBERecomp](https://github.com/TGP482/BLACK-XBERecomp) native PC port.
- [datfooldive](https://github.com/datfooldive) for [BLACK-XBERecomp-Linux](https://github.com/datfooldive/BLACK-XBERecomp-Linux), which this port builds upon.

## License

[MIT](LICENSE). *Black* is the property of Electronic Arts and Criterion Games. This project is an unofficial fan port and is not affiliated with or endorsed by them. No game files or recompiled game code are included in this repository or its releases.
