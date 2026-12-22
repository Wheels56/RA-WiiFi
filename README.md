# RA-WiiFi: RetroAchievements on a real Wii (prototype)

RetroAchievements on a real Wii, based on odelot's
[wii-ra-adapter](https://github.com/odelot/wii-ra-adapter). That project plugs an ESP32 board into
the Wii's USB port and the board talks to RetroAchievements. RA-WiiFi needs no extra hardware, and
comes in two forms:

- **Wii-only (v1.0.0, recommended):** the cIOS module talks to RetroAchievements itself over the
  Wii's Wi-Fi. A Homebrew Channel app handles sign-in and game hashes. No PC needed. See
  [Wii-only mode](#wii-only-mode-no-pc).
- **PC app (v0.1.0):** the Wii's Wi-Fi sends game memory to an app on a Windows PC, which does
  the RetroAchievements work.

The name comes from the first release, the PC-app version, which replaced the adapter's USB cable
with the Wii's Wi-Fi. The Wii-only version is newer, and it still uses the Wii's Wi-Fi: only the
PC is gone.

![RetroAchievements profile showing LEGO Star Wars: The Complete Saga on Wii, with the rich presence "On Real Hardware!"](docs/on_real_hardware.png)

**Status: prototype.** Both forms are tested on one Wii with LEGO Star Wars: The Complete Saga
(USA), loaded from USB Loader GX: the set loads, memory is tracked, and unlocks reach the
RetroAchievements server. Expect rough edges; see [Known issues](#known-issues).

Casual (softcore) mode only. RetroAchievements doesn't recognise RA-WiiFi as an approved emulator
(it shows an "Unknown Emulator" notice), so hardcore unlocks aren't possible.

## How it works (PC-app version)

- **Wii:** the wii-ra-adapter `ra-module` from odelot's d2x cIOS fork, with:
  - `wii_module/source/net_link.c`: a Wi-Fi link in place of `usb_link.c`. It implements the same
    five functions, so the RetroAchievements protocol code is unchanged;
  - a start gate for USB Loader GX: the module goes live once a game ID appears in memory,
    instead of waiting for WiiFlow's frame hook;
  - build changes for the current Arm GNU toolchain (`libgcc_be.c`, Thumb/ARM call stubs,
    memory sizes).

  It runs inside a cIOS built from d2x-v11-beta3, base 56, plus `RAWIFI.app`.
- **PC:** `RA-WiiFi.exe` (`pc_app/wiira.py`) does the ESP32's job. It signs in to RetroAchievements,
  loads the game's set with [rcheevos](https://github.com/RetroAchievements/rcheevos), tells the
  Wii which memory to send, and checks every snapshot. Pointer chains are followed by growing the
  watch list as pointers resolve.

## What you need (PC-app version)

- A Wii with the Homebrew Channel, the [d2x cIOS Installer](https://github.com/davebaol/d2x-cios)
  (v11 beta3) and USB Loader GX.
- A Windows PC on **the same network** as the Wii. Guest networks usually block devices from
  seeing each other, so they won't work.
- A RetroAchievements account, and a game whose version is in the **supported** list on its
  "Supported Game Files" page. Untested versions load no achievements.
- Python 3.11+ once, to add the cIOS to the installer (step 2 below).

## Install

These steps install the cIOS for either version. For the PC-app version, download `RAWIFI.zip` and
`RA-WiiFi.exe` from [v0.1.0](../../releases/tag/v0.1.0). For the Wii-only version, download
`RAWIFI_WiiOnly_v1.0.0.zip` from [v1.0.0](../../releases/tag/v1.0.0). Unzip `RAWIFI.app` into a
`release\` folder inside this repo's folder.

1. Back up the SD card's `apps\d2x-cios-installer` folder.
2. Add the RA-WiiFi cIOS to the installer. From this repo's folder, with the SD card in the PC
   (`D:` here) and `RAWIFI.app` in `release\`:
   ```
   python installer\make_installer.py D:\apps\d2x-cios-installer\ciosmaps.xml D:\apps\d2x-cios-installer\d2x-v11-beta3
   ```
   Copy the result, `release\sd_card\apps\d2x-cios-installer\`, onto the SD card. Its
   `ciosmaps.xml` is yours plus one new group, `d2x-v11-beta3-ra`; your other groups are kept as
   they were.
3. On the Wii, run the d2x cIOS Installer and install:
   - cIOS: `d2x-v11-beta3-ra`
   - revision: 65535
   - base: 56
   - slot: a free one, e.g. **246**. Don't overwrite the slots USB Loader GX uses (usually
     248–251).
4. In USB Loader GX, set the game's **Game IOS** to that slot.

## Use (PC-app version)

1. Double-click `RA-WiiFi.exe`. The first time, it asks you to sign in to RetroAchievements. Only a
   login token is saved, in `%APPDATA%\RA-WiiFi\settings.json`; your password is not.
2. Start the game from USB Loader GX. The disc-slot light shows the module's progress:
   1. **on, and stays on:** the module is running and waiting for the game;
   2. **off, then one short blip:** the game was detected;
   3. **one long flash (about 1 second):** Wi-Fi is up and the module is waiting for the PC app.
3. The first time you play a game, the app asks for its RetroAchievements hash. Copy it from the
   **supported** list on the game's "Supported Game Files" page, for your region. If the hash
   loads no achievements, the app says so and asks again. You can also drop a Wii `.iso` onto
   `RA-WiiFi.exe` to get its hash (`.wbfs` isn't supported).
4. Play. Unlocks show in the window, and the disc-slot light pulses three times. Logs are in
   `%APPDATA%\RA-WiiFi\logs`.

From source, `python pc_app\wiira.py` does the same; it also has `login`, `add-game GAMEID HASH`,
`hash FILE.iso` and `run --ip ADDRESS`.

## Wii-only mode (no PC)

Release [v1.0.0](../../releases/tag/v1.0.0) adds a module that talks to RetroAchievements by
itself over the Wii's Wi-Fi (HTTPS with BearSSL), plus a Homebrew Channel app,
**RA-WiiFi Hasher**. What you need: a Wii with the Homebrew Channel, the d2x cIOS Installer and
USB Loader GX, games in `sd:/wbfs`, a Wi-Fi connection set up in the Wii's settings, and a
RetroAchievements account.

1. Unzip `RA-WiiFi_Hasher_v1.0.0.zip` onto the SD card (it adds `apps/rawifi_hasher`) and run
   **RA-WiiFi Hasher** from the Homebrew Channel.
2. Press **1** to sign in. Only the token RetroAchievements returns is saved (NAND:
   `/shared2/rawifi.usr`); the password is not kept.
3. Press **A** to hash the games in `sd:/wbfs` (WBFS, split WBFS or ISO). The table goes to NAND
   (`/shared2/rawifi.txt`). Press **2** to check each game with RetroAchievements.
4. Install the cIOS as in [Install](#install), using the Wii-only `RAWIFI.app`, and set the game's
   **Game IOS** in USB Loader GX to that slot.
5. Play. The disc-slot light stays on while the module waits for a game, gives one long flash when
   the achievements are loaded, and blinks fast for 3 s on each unlock. Your RetroAchievements
   profile shows the game with "On Real Hardware!" as rich presence.

Adding a game later only needs another run of the hasher, not a reinstall.

### Frame lock and on-screen icons

The hasher also writes `sd:/codes/<game ID>.gct` for each game. In USB Loader GX, turn **Ocarina**
on for the game and set **Hook type** to **VBI**. The code does two things:

- it counts the game's frames, so achievements are checked once per frame;
- it shows small icons in the bottom right corner: gray dots while signing in and downloading, a
  green check mark for 5 seconds when the achievements are ready, and a gold trophy for 5 seconds
  when you unlock one.

Files that already hold other codes are left alone; those games get no icons, and codes count as
cheats. Without the code file everything still works, using a timer and the disc-slot light. The
Wii + PC version accepts the same file but doesn't drive the icons yet.

The module holds no account details or game list. Unlocks are shown by the disc-slot LED (fast
blinking for 3 s). Achievements you've already unlocked aren't loaded, to save memory. It maps
memory IOS leaves unused (about 2.9 MB) for the achievement data, so
even the largest Wii sets fit. Disc versions whose hash RetroAchievements doesn't list, or lists
without achievements, are skipped. Softcore only for now.

Sources: `wii_module/wiionly` (module), `wii_popup` (frame counter and icons; `bash wii_popup/build.sh`), `wii_hasher` (app; built with devkitPPC/libogc:
`bash wii_hasher/build.sh`), `wii_module/feas` (memory and feasibility tests),
`wii_hasher/wii_hash.py` (the same hash on a PC).

## Known issues

These were found with the PC-app version; the Wii-only version hasn't been played for long enough
to say whether the Wi-Fi drops affect it.

- **Wi-Fi drops every 3 to 5 minutes.** The Wii's Wi-Fi goes unsteady and the connection closes.
  The module rebuilds its connection (and restarts Wi-Fi if it has to), and the app reconnects by
  itself, usually within 1 to 3 minutes. Achievements earned during the gap can be missed. The
  cause isn't known yet; help welcome.
- **Speed:** about 12 to 19 memory checks a second (the module runs on a timer, without WiiFlow's
  frame hook). Plenty for most achievements, but very brief conditions could be missed.
- **"First time" achievements** watch your save file change, so they can't unlock for things your
  save already has done. Use a new save slot for those.
- **Exiting a game** hasn't been tested much. If it black-screens, hold the power button.
- **Only one PC app per Wii** (PC-app version). The module always switches to the newest
  connection, so a second app (or any other tool connecting to port 47831) takes over the link.
- **No overlays:** no on-screen trophies or leaderboards. The PC window (PC-app version) or the
  disc-slot light (Wii-only version) shows unlocks. The Wii-only version sets the rich presence
  to "On Real Hardware!".

## Build

```
python wii_module\build.py               # -> release\RAWIFI.app (needs arm-none-eabi GCC: set ARM_GCC)
python wii_module\wiionly\build_wo.py --public   # -> release\wii_only_public\RAWIFI.app (Wii-only module)
bash wii_hasher/build.sh                 # (in WSL/Linux, devkitPPC) -> release/sd_card/apps/rawifi_hasher
python installer\make_installer.py <ciosmaps.xml> <d2x-v11-beta3 module folder>
python pc_app\native\build_dll.py        # -> pc_app\wiira_rc.dll (Visual Studio + clang-cl)
python pc_app\tests\test_sim.py          # simulated Wii + fake RetroAchievements server
python -m PyInstaller --onefile --console --name RA-WiiFi --add-binary "pc_app\wiira_rc.dll;." --distpath release pc_app\wiira.py
```

The module was built with Arm GNU Toolchain 13.3 (arm-none-eabi).

## Network (PC-app version)

The PC app finds the Wii with a UDP broadcast on port 47830 and connects to it on TCP port 47831.
Messages are a 2-byte big-endian length followed by the same bytes the original adapter sends
over USB.

## Credits and licences

- [wii-ra-adapter](https://github.com/odelot/wii-ra-adapter) and its
  [d2x-cios fork](https://github.com/odelot/d2x-cios) by odelot: the RetroAchievements module,
  protocol and rcheevos fork (GPLv3; versions in `wii_module/UPSTREAM.txt`). RA-WiiFi is GPLv3 too.
- d2x cIOS and cios-lib: davebaol, Waninkoko and others (GPLv2+).
- [rcheevos](https://github.com/RetroAchievements/rcheevos): RetroAchievements (MIT).
- [BearSSL](https://bearssl.org/): Thomas Pornin (MIT). [SoftFloat 3e](http://www.jhauser.us/arithmetic/SoftFloat.html):
  John R. Hauser (BSD). [libogc](https://github.com/devkitPro/libogc) / devkitPPC: devkitPro (zlib/GPL).
