# RA-WiiFi: RetroAchievements on a real Wii (prototype)

RetroAchievements on a real Wii, over the Wii's own Wi-Fi, with no extra hardware. Based on odelot's
[wii-ra-adapter](https://github.com/odelot/wii-ra-adapter), which uses an ESP32 board in the Wii's
USB port. It comes in two versions:

- **Wii-only (recommended):** a cIOS module that talks to RetroAchievements by itself. A Homebrew
  Channel app handles sign-in and game hashes. No PC needed.
- **Wii + PC:** the Wii sends game memory over Wi-Fi to an app on a Windows PC, which does the
  RetroAchievements work.

![RetroAchievements profile showing LEGO Star Wars: The Complete Saga on Wii, with the rich presence "On Real Hardware!"](docs/on_real_hardware.png)

> **Before you try it**
>
> - **It's a prototype, tested on one Wii.** Expect bugs, and possibly freezes.
> - **It installs a custom IOS (cIOS).** Installing one writes to the Wii's internal memory, and
>   that always carries some risk. Make a NAND backup with BootMii first, and use an empty slot.
> - **Casual mode only.** RA-WiiFi isn't approved by RetroAchievements for hardcore. It never sends
>   hardcore unlocks or leaderboard scores.
> - **Unofficial.** RA-WiiFi isn't made or endorsed by RetroAchievements or Nintendo.
> - **Report problems [here](../../issues), not on RetroAchievements.** Please don't open tickets
>   there for something that went wrong with RA-WiiFi.

## What's been tested

| | Wii-only | Wii + PC |
| --- | --- | --- |
| LEGO Star Wars: The Complete Saga (USA), from SD | works | works |
| Mario Kart Wii (USA), from SD | works | not tested |
| Games on a USB drive | not tested on a Wii | not tested |
| Game discs | not tested on a Wii | not tested |
| Other games, other regions | not tested | not tested |
| Wii U (vWii) | not tested, don't try it yet | not tested, don't try it yet |

Reports for anything marked "not tested" are very welcome; see [Reporting](#reporting).

## Wii-only version

### What you need

- A Wii with the Homebrew Channel, the [d2x cIOS Installer](https://github.com/davebaol/d2x-cios)
  (v11 beta3) and USB Loader GX.
- Your own Wii games: on disc, or your own copies on the SD card or a USB drive.
- A Wi-Fi connection set up in the Wii's settings.
- A RetroAchievements account.
- A PC with Python 3.11+, once, to add the cIOS to the installer.

### Set up

1. From the [latest release](../../releases/latest), unzip `RA-WiiFi_Hasher` onto the SD card (it
   adds `apps/rawifi_hasher`).
2. [Install the cIOS](#install-the-cios) with the `RAWIFI.app` from `RAWIFI_WiiOnly`.
3. Run **RA-WiiFi Hasher** from the Homebrew Channel:
   - press **1** to sign in to RetroAchievements;
   - press **A** to hash the games on the SD card and USB drive, or put a disc in and press **B**;
   - press **2** to check which games RetroAchievements supports.
4. In USB Loader GX, open the game's settings:
   - **Game IOS:** Custom, and **Custom Game IOS:** the slot you installed to;
   - **Ocarina:** On, and **Hook type:** VBI.
5. Start the game from USB Loader GX.

New games only need another run of the hasher, not a reinstall.

### While you play

Small icons show in the bottom right corner:

- **gray dots:** signing in and downloading (this starts about 30 seconds into the game);
- **green check mark**, 5 seconds: the achievements are ready;
- **gold trophy**, 5 seconds: you unlocked one.

The disc-slot light shows the same: one long flash when ready, fast blinking for 3 seconds on an
unlock.

### SD, USB and disc games

- **SD card and USB drive:** games in `/wbfs` (WBFS, split WBFS or ISO). The USB drive can be FAT32
  or NTFS, or have a WBFS partition. NTFS and WBFS partitions are only ever read. exFAT and ext
  partitions are skipped.
- **Discs:** start them from USB Loader GX. The Wii's own Disc Channel doesn't use the RA-WiiFi
  cIOS, so achievements don't work from there.

USB and disc support has been tested in Dolphin and with drive images, not yet on a Wii.

### The code files

The hasher writes `/codes/<game ID>.gct` for each game (on the SD card, and on a FAT32 USB drive that
has USB Loader GX on it). It's a small Gecko code that counts the game's frames, so achievements are
checked once per frame, and draws the icons. It doesn't change anything in the game.

- Files that already hold other codes are left alone; those games get no icons.
- Any other code counts as a cheat. Casual unlocks carry on; a future hardcore mode would switch off.
- Without the code file, the module falls back to a timer and the disc-slot light.

## Wii + PC version

### What you need

- The same Wii setup as above (no hasher app needed).
- A Windows PC on **the same network** as the Wii. Guest networks usually block devices from
  seeing each other, so they won't work.

### Set up and play

1. From the [latest release](../../releases/latest), unzip `RAWIFI_WiiPC`. Use the module and the app
   from the same release: older ones don't match.
2. [Install the cIOS](#install-the-cios) with its `RAWIFI.app`, and set the game's **Game IOS** as
   above.
3. Double-click `RA-WiiFi.exe`. The first time, it asks you to sign in to RetroAchievements.
4. Start the game from USB Loader GX. The disc-slot light shows the module's progress:
   1. **on, and stays on:** the module is running and waiting for the game;
   2. **off, then one short blip:** the game was detected;
   3. **one long flash (about 1 second):** Wi-Fi is up and the module is waiting for the PC app.
5. The first time you play a game, the app asks for its RetroAchievements hash. Copy it from the
   **supported** list on the game's "Supported Game Files" page, for your region. You can also drop a
   Wii `.iso` onto `RA-WiiFi.exe` to get its hash (`.wbfs` isn't supported).
6. Play. Unlocks show in the window, and the disc-slot light pulses three times. Logs are in
   `%APPDATA%\RA-WiiFi\logs`.

The code files from the hasher app also work here for the frame counter, but this version doesn't show
the icons yet.

From source, `python pc_app\wiira.py` does the same; it also has `login`, `add-game GAMEID HASH`,
`hash FILE.iso` and `run --ip ADDRESS`.

## Install the cIOS

1. Make a NAND backup with BootMii, and back up the SD card's `apps\d2x-cios-installer` folder.
2. Download this repo (**Code**, **Download ZIP**) and unzip it. Put the `RAWIFI.app` you want into a
   `release\` folder inside it.
3. Add the RA-WiiFi cIOS to the installer. From the repo's folder, with the SD card in the PC (`D:`
   here):
   ```
   python installer\make_installer.py D:\apps\d2x-cios-installer\ciosmaps.xml D:\apps\d2x-cios-installer\d2x-v11-beta3
   ```
   Copy the result, `release\sd_card\apps\d2x-cios-installer\`, onto the SD card. Its
   `ciosmaps.xml` is yours plus one new group, `d2x-v11-beta3-ra`; your other groups are kept as
   they were.
4. On the Wii, run the d2x cIOS Installer and install:
   - cIOS: `d2x-v11-beta3-ra`
   - revision: 65535
   - base: 56
   - slot: an empty one, e.g. **246**. Don't overwrite the slots USB Loader GX uses (usually
     248–251).

To stop using it, set the game's **Game IOS** back. Your other cIOS slots aren't changed.

## Known issues

- **Wi-Fi drops.** The Wii's Wi-Fi goes unsteady now and then and the connection closes. Both versions
  reconnect by themselves. With the Wii-only version an unlock can show up on the site late; it's
  kept in memory until it's sent, so don't turn the Wii off right after one if you've had trouble.
  With the Wii + PC version, a long drop can miss achievements.
- **Black screens and freezes** have happened a few times. The cause isn't confirmed. Hold the power
  button to turn the Wii off.
- **Missed frames:** in Mario Kart Wii, the biggest set tried, the Wii-only version missed about 4
  frames in 110 seconds. An achievement that needs one exact frame could be missed.
- **Rich presence:** if a game's script is too big for the Wii, the profile shows "On Real Hardware!".
- **Some sets don't fit.** The Wii-only version should fit nearly every Wii set, but not Guitar Hero:
  Warriors of Rock.
- **"First time" achievements** watch your save file change, so they can't unlock for things your
  save already has done. Use a new save slot for those.
- **No achievement list, progress indicators or leaderboards** on the Wii's screen.
- **Unlocks earned while offline** are lost if the Wii is turned off before it reconnects.
- **Only one PC app per Wii** (Wii + PC version). The module switches to the newest connection.

## Reporting

Open an [issue](../../issues/new) with:

- the version (Wii-only or Wii + PC) and its release number;
- the game, its region, and whether it was on SD, USB or disc;
- your Wii model, and the loader and cIOS slot you used;
- what you did, what you expected and what happened, including the icons or the disc-slot light.

Please don't post game files, links to them, or your `settings.json`, `rawifi.usr` or NAND backup: the
last three contain your RetroAchievements login token.

## Privacy

RA-WiiFi has no servers, ads or analytics, and nothing is sent to its author.

- **Sent to RetroAchievements**, over HTTPS: your username and password once when you sign in, then a
  login token; game hashes; unlocks; and what you're playing.
- **Kept on your devices:** your username and the login token, never the password. Wii-only:
  `/shared2/rawifi.usr` on the Wii's NAND. Wii + PC: `%APPDATA%\RA-WiiFi\settings.json`, with logs next
  to it. They aren't encrypted. Delete the files to remove them.
- **On your home network:** the Wii + PC version sends game memory to the PC unencrypted. The Wii-only
  module answers status requests on UDP port 47830 with technical details such as the game and the
  Wii's local address, but not your account. Use a network you trust.

What RetroAchievements does with the data is in [its privacy policy](https://retroachievements.org/terms#privacy-policy).

## How the Wii + PC version works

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

The PC app finds the Wii with a UDP broadcast on port 47830 and connects to it on TCP port 47831.
Messages are a 2-byte big-endian length followed by the same bytes the original adapter sends
over USB, plus RA-WiiFi's own messages for streaming frames.

## Source folders

- `wii_module/source`: the Wii + PC module. `pc_app`: its PC app.
- `wii_module/wiionly`: the Wii-only module. It uses memory IOS leaves free (about 2.9 MB).
- `wii_hasher`: the hasher app, and `wii_hash.py`, the same hash on a PC.
- `wii_popup`: the frame counter and icons.
- `wii_module/feas`: memory and feasibility tests.

## Build

```
python wii_module\build.py               # -> release\RAWIFI.app (needs arm-none-eabi GCC: set ARM_GCC)
python wii_module\wiionly\build_wo.py --public   # -> release\wii_only_public\RAWIFI.app (Wii-only module)
bash wii_popup/build.sh                  # (in WSL/Linux, devkitPPC) -> the code file: frame counter and icons
bash wii_hasher/build.sh                 # (in WSL/Linux, devkitPPC) -> release/sd_card/apps/rawifi_hasher
python installer\make_installer.py <ciosmaps.xml> <d2x-v11-beta3 module folder>
python pc_app\native\build_dll.py        # -> pc_app\wiira_rc.dll (Visual Studio + clang-cl)
python pc_app\tests\test_sim.py          # simulated Wii + fake RetroAchievements server
python -m PyInstaller --onefile --console --name RA-WiiFi --add-binary "pc_app\wiira_rc.dll;." --distpath release pc_app\wiira.py
```

The module was built with Arm GNU Toolchain 13.3 (arm-none-eabi).

## Credits and licences

- [wii-ra-adapter](https://github.com/odelot/wii-ra-adapter) and its
  [d2x-cios fork](https://github.com/odelot/d2x-cios) by odelot: the RetroAchievements module,
  protocol and rcheevos fork (GPLv3; versions in `wii_module/UPSTREAM.txt`). RA-WiiFi is GPLv3 too.
- d2x cIOS and cios-lib: davebaol, Waninkoko and others (GPLv2+).
- [rcheevos](https://github.com/RetroAchievements/rcheevos): RetroAchievements (MIT). The copy in
  `third_party/rcheevos` is modified to use less memory and time on the Wii.
- [BearSSL](https://bearssl.org/): Thomas Pornin (MIT). [SoftFloat 3e](http://www.jhauser.us/arithmetic/SoftFloat.html):
  John R. Hauser (BSD). [libogc](https://github.com/devkitPro/libogc) / devkitPPC: devkitPro (zlib/GPL).
