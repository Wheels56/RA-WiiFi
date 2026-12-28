# RA-WiiFi: RetroAchievements on a real Wii (prototype)

RetroAchievements on a real Wii, over the Wii's own Wi-Fi, with no extra hardware. Based on odelot's
[wii-ra-adapter](https://github.com/odelot/wii-ra-adapter), which uses an ESP32 board in the Wii's
USB port. It comes in two versions:

- **Wii-only (recommended):** a cIOS module that talks to RetroAchievements by itself. A Homebrew
  Channel app handles sign-in and game hashes. No PC needed.
- **Wii + PC:** the Wii sends game memory over Wi-Fi to an app on a Windows PC, which does the
  RetroAchievements work.

**New in 1.3.1:** a fix for games that show as ["not on RA"](#every-game-says-not-on-ra).

**New in 1.3.0: [GameCube games](#gamecube-games-beta) (beta)**, with or without a PC.

![RetroAchievements profile showing LEGO Star Wars: The Complete Saga on Wii, with the rich presence "On Real Hardware!"](docs/on_real_hardware.png)

> **Before you try it**
>
> - **It's a prototype, tested on one Wii.** Expect bugs.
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
| Mario Kart Wii (USA), from SD | works | works |
| Call of Duty: Modern Warfare – Reflex Edition (USA), from disc | works | not tested |
| Games on a USB drive (FAT32) | connects (two games) | not tested |
| Other game discs | not tested | not tested |
| Other games, other regions | not tested | not tested |
| Wii U (vWii) | not tested, don't try it yet | not tested, don't try it yet |

GameCube (beta), from SD:

| | Without a PC | With a PC |
| --- | --- | --- |
| Mario Golf: Toadstool Tour (USA) | works | works |
| Super Smash Bros. Melee (USA) | works | not tested |
| Other games, other regions, USB drives, discs | not tested | not tested |

Reports for anything marked "not tested" are very welcome; see [Reporting](#reporting).

## Wii-only version

### What you need

- A Wii with the Homebrew Channel, BootMii (for the backup) and USB Loader GX.
- Your own Wii games: on disc, or your own copies on the SD card or a USB drive.
- A Wi-Fi connection set up in the Wii's settings.
- A RetroAchievements account.

### Set up

1. **Back up.** Make a NAND backup with BootMii if you don't have one.
2. **Copy the files.** Unzip both of these onto the SD card, so their `apps` folders merge with the
   card's:
   - [`d2x-v11-beta3.zip`](https://github.com/wiidev/d2x-cios/releases/tag/d2x-v11-beta3), the d2x cIOS
     Installer. Skip it if you already have the v11 beta3 one in `apps/d2x-cios-installer`;
   - `RA-WiiFi_WiiOnly` from the [latest release](../../releases/latest).
3. **Prepare the installer.** Open **RA-WiiFi** in the Homebrew Channel and choose **Tools** >
   **Set up the cIOS**. It adds the RA-WiiFi cIOS to the d2x installer's list. Nothing is installed yet.
4. **Install the cIOS.** Run the d2x cIOS Installer and choose:
   - cIOS: `d2x-v11-beta3-ra`
   - base: 56
   - slot: an empty one, e.g. **246**. Don't overwrite the slots USB Loader GX uses (usually
     248–251).
   - revision: 65535
5. **Sign in and add your games.** In RA-WiiFi again, under **Tools**:
   - **Sign in** to RetroAchievements;
   - **Hash new games** for the SD card and USB drive, or put a disc in and choose **Hash the disc**;
   - **Check my games** shows which ones RetroAchievements supports.

   Your games and achievements are then in the **Wii** tab.
6. **Set up each game.** In USB Loader GX, open the game's settings:
   - **Game IOS:** Custom, and **Custom Game IOS:** the slot you installed to;
   - **Ocarina:** On, and **Hook type:** VBI.
7. Start the game from USB Loader GX.

New games only need step 5's **Hash new games** or **Hash the disc**, and step 6.

### Updating

Unzip the new release over the old one, then open RA-WiiFi and choose **Hash new games**. If the release notes
say the module changed, also do steps 3 and 4 again, with the same slot.

If RetroAchievements ever changes who issues its website's security certificate, a new RA-WiiFi app is
enough: it saves the list of trusted certificate authorities on the Wii, and the module reads it from
there.

### While you play

Small icons show in the bottom right corner:

- **gray dots:** signing in and downloading (this starts about 30 seconds into the game);
- **green check mark**, 5 seconds: the achievements are ready;
- **gold trophy**, 5 seconds: you unlocked one.

The disc-slot light shows the same: one long flash when ready, fast blinking for 3 seconds on an
unlock.

An unlock also plays a short chime on the first Wii Remote's speaker. If you don't hear it, turn the
volume up in the HOME menu, under **Wii Remote Settings**. If the game is playing its own sound on the
remote, that sound is muted while the chime plays. Tested on a Wii in Mario Kart Wii and Call of Duty:
Modern Warfare – Reflex Edition so far; a game without the functions it needs just shows the trophy.

### SD, USB and disc games

- **SD card and USB drive:** games in `/wbfs` (WBFS, split WBFS or ISO). The USB drive can be FAT32
  or NTFS, or have a WBFS partition. NTFS and WBFS partitions are only ever read. exFAT and ext
  partitions are skipped.
- **Discs:** start them from USB Loader GX. The Wii's own Disc Channel doesn't use the RA-WiiFi
  cIOS, so achievements don't work from there.

USB and disc support has been tested in Dolphin and with drive images. On a Wii, one game has been hashed
and played from disc (Call of Duty: Modern Warfare – Reflex Edition), and two games have been played from a FAT32
USB drive.

#### Every game says "not on RA"

RetroAchievements recognises a Wii game partly by the disc's update partition. Many tools can leave it
out of their copies, and USB Loader GX does so by default. From version 1.3.1, **Hash new games**
repairs this if it can:

- Many games have the same update partition, so the app takes the missing part from another game on your
  drives that still has it.
- If none does, it lists which games need the same one. Put in the disc of any one of them, choose
  **Hash the disc**, then **Hash new games** again. This keeps 33 MB per update partition in
  `/rawifi/update`.
- A repaired hash is only used if RetroAchievements knows it. Your game files aren't changed.

This needs an internet connection. For new copies, keep every partition (in USB Loader GX, the
**Install Partitions** setting).

### The code files

The RA-WiiFi app writes `/codes/<game ID>.gct` for each game (on the SD card, and on a FAT32 USB drive that
has USB Loader GX on it). It's a small Gecko code that counts the game's frames, so achievements are
checked once per frame, draws the icons and plays the chime. It doesn't change anything in the game.

- Files that already hold other codes are left alone; those games get no icons.
- Any other code counts as a cheat. Casual unlocks carry on; a future hardcore mode would switch off.
- Without the code file, the module falls back to a timer and the disc-slot light.

## Wii + PC version

### What you need

- The same things as for the Wii-only version.
- A Windows PC on **the same network** as the Wii. Guest networks usually block devices from
  seeing each other, so they won't work.

### Set up and play

1. Follow the [Wii-only setup](#set-up), but with `RA-WiiFi_WiiPC` from the
   [latest release](../../releases/latest). Its `apps` folder has this version's module. In step 5 you
   only need to hash your games: the sign-in on the Wii is for its **Wii** tab.
2. Copy `RA-WiiFi.exe` from the same zip to the PC. Always use the module, the code files and the app
   from the same release: older ones don't match.
3. Double-click `RA-WiiFi.exe` and sign in to RetroAchievements under **Tools**.
4. Start the game from USB Loader GX. The app shows it when the Wii connects. The disc-slot light shows
   the module's progress:
   1. **on, and stays on:** the module is running and waiting for the game;
   2. **off, then one short blip:** the game was detected;
   3. **one long flash (about 1 second):** Wi-Fi is up and the module is waiting for the PC app.
5. Play. An unlock shows in the app and on the TV, with the same [icons and chime](#while-you-play) as the
   Wii-only version, and the disc-slot light pulses three times. **Test trophy**, under **Tools**, shows
   the trophy and plays the chime without unlocking anything.

The Wii sends the hash of a game you hashed there. For any other game, use **Hash a game file** or
**Enter a hash** under **Tools**. Logs are in `%APPDATA%\RA-WiiFi\logs`.

From source, `python pc_app\wiira.py` does the same; it also has `login`, `add-game GAMEID HASH`,
`hash FILE.iso` and `run --ip ADDRESS`.

## GameCube games (beta)

GameCube games can't use the cIOS. They run in a changed version of
[Nintendont](https://github.com/FIX94/Nintendont) instead, so there's no cIOS to install for them. It's a
beta: only two games have been played with it on a Wii so far, both with unlocks. Please back up any save
files you care about.

There are two downloads. Pick one: both use the folder `apps/Nintendont_RA`. It sits next to a normal
Nintendont, which isn't changed.

**Without a PC** (`RA-WiiFi_GameCube_NoPC_Beta`):

1. Unzip it onto the SD card. You also need the RA-WiiFi app from `RA-WiiFi_WiiOnly`, 1.3.0 or newer.
2. Open **RA-WiiFi** in the Homebrew Channel and sign in under **Tools**, if you haven't yet.
3. Put your own copies of your games at `/games/<name>/game.iso`, as for any Nintendont.
4. Open **Nintendont + RA-WiiFi** in the Homebrew Channel and start a game.

**With a PC** (`RA-WiiFi_GameCube_PC_Beta`): the same, but instead of signing in on the Wii, open
`RA-WiiFi.exe` 1.3.0 (from `RA-WiiFi_WiiPC`) on a PC on the same network before starting the game.

GameCube games don't need to be hashed: Nintendont works the hash out itself. The game starts once its
achievements have loaded. If something is missing (no Wi-Fi, not signed in, no achievements for that
game), it starts without them. The [icons](#while-you-play) are the same as for Wii games, and the chime
plays through the TV. Your progress shows in the **GameCube** tab of both apps.

**Leaving a game** takes a moment longer than in a normal Nintendont: its own way back can get stuck, and
RA-WiiFi then restarts the loader itself.

If something goes wrong, put an empty file named `ra_gc_report.txt` (without a PC) or `ra_exit.txt` (stuck
when leaving a game) in the root of the SD card and try again. Nintendont then fills it in, and you can attach
it to an [issue](../../issues/new). Neither contains your account.

To stop using it, delete `apps/Nintendont_RA`.

## Undo it

- **Stop using it:** set the game's **Game IOS** back in USB Loader GX. Your other cIOS slots aren't
  changed.
- **Restore the d2x installer's list:** the original is next to it, in
  `apps/d2x-cios-installer/ciosmaps-before-rawifi.xml`.

## Known issues

- **Wi-Fi drops.** The Wii's Wi-Fi goes unsteady now and then and the connection closes. Both versions
  reconnect by themselves. With the Wii-only version an unlock can show up on the site late; it's
  kept in memory until it's sent, so don't turn the Wii off right after one if you've had trouble.
  With the Wii + PC version, a very long drop can miss achievements.
- **Missed frames:** in Mario Kart Wii, the biggest set tried, the Wii-only version missed about 4
  frames in 110 seconds, and the Wii + PC version 1 in 12 minutes. An achievement that needs one exact
  frame could be missed.
- **Rich presence:** if a game's script is too big for the Wii, the profile shows "On Real Hardware!".
- **Some sets don't fit.** The Wii-only version should fit nearly every Wii set, but not Guitar Hero:
  Warriors of Rock.
- **"First time" achievements** watch your save file change, so they can't unlock for things your
  save already has done. Use a new save slot for those.
- **No achievement list, progress indicators or leaderboards** while you play. The RA-WiiFi app shows
  your achievements.
- **Unlocks earned while offline** are lost if the Wii is turned off before it reconnects.
- **Only one PC app per Wii** (Wii + PC version). The module switches to the newest connection.
- **GameCube:** some games may show no icons or play no chime. Unlocks don't depend on them.

## Reporting

Open an [issue](../../issues/new) with:

- the version (Wii-only, Wii + PC, or GameCube with or without a PC) and its release number;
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
  `/shared2/rawifi.usr` on the Wii's NAND, next to the game list (`rawifi.txt`) and the trusted
  certificate authorities (`rawifi.ca`). Wii + PC: `%APPDATA%\RA-WiiFi\settings.json`, with logs next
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
  Wii which memory to read, and checks every frame. The Wii follows the set's pointers itself, from a
  plan the app builds, and sends the values that changed.

The PC app finds the Wii with a UDP broadcast on port 47830 and connects to it on TCP port 47831.
Messages are a 2-byte big-endian length followed by the same bytes the original adapter sends
over USB, plus RA-WiiFi's own messages for streaming frames.

## Source folders

- `wii_module/source`: the Wii + PC module. `pc_app`: its PC app.
- `wii_module/wiionly`: the Wii-only module. It uses memory IOS leaves free (about 2.9 MB).
- `wii_hasher`: the RA-WiiFi app for the Homebrew Channel, and `wii_hash.py`, the same hash on a PC.
- `wii_popup`: the frame counter, icons and Wii Remote chime.
- `gamecube`: the changes to Nintendont, and the part that replaces the PC. How to build it is in its README.
- `wii_module/feas`: memory and feasibility tests.

## Build

```
python wii_module\build.py               # -> release\RAWIFI.app (needs arm-none-eabi GCC: set ARM_GCC)
python wii_module\wiionly\build_wo.py --public   # -> release\wii_only_public\RAWIFI.app (Wii-only module)
bash wii_popup/build.sh                  # (in WSL/Linux, devkitPPC) -> the code file: frame counter, icons, chime
bash wii_hasher/build.sh                 # (in WSL/Linux, devkitPPC) -> release/sd_card/apps/rawifi_hasher
python installer\make_installer.py <ciosmaps.xml> <d2x-v11-beta3 module folder>   # the app's cIOS setup, on a PC
python wii_module\wiionly\make_ca_list.py ...   # -> ca_list.h, the trusted certificate authorities (see the file)
python pc_app\native\build_dll.py        # -> pc_app\wiira_rc.dll (Visual Studio + clang-cl)
python pc_app\tests\test_sim.py          # simulated Wii + fake RetroAchievements server
python pc_app\build_exe.py release       # -> release\RA-WiiFi.exe (pip install pyinstaller pillow)
```

The module was built with Arm GNU Toolchain 13.3 (arm-none-eabi).

## Credits and licences

- [wii-ra-adapter](https://github.com/odelot/wii-ra-adapter) and its
  [d2x-cios fork](https://github.com/odelot/d2x-cios) by odelot: the RetroAchievements module,
  protocol and rcheevos fork (GPLv3; versions in `wii_module/UPSTREAM.txt`). RA-WiiFi is GPLv3 too.
- d2x cIOS and cios-lib: davebaol, Waninkoko and others (GPLv2+).
- [rcheevos](https://github.com/RetroAchievements/rcheevos): RetroAchievements (MIT). The copy in
  `third_party/rcheevos` is modified to use less memory and time on the Wii.
- [Nintendont](https://github.com/FIX94/Nintendont): FIX94, crediar and others, and
  [odelot's version](https://github.com/odelot/Nintendont) with RetroAchievements support (GPLv2). RA-WiiFi's
  changes to it (`gamecube/nintendont-wifi.patch`) are GPLv2 only.
- [BearSSL](https://bearssl.org/): Thomas Pornin (MIT). [SoftFloat 3e](http://www.jhauser.us/arithmetic/SoftFloat.html):
  John R. Hauser (BSD). [libogc](https://github.com/devkitPro/libogc) / devkitPPC: devkitPro (zlib/GPL).
