# GameCube support (beta)

GameCube games don't run under a cIOS, so this is a changed Nintendont instead of a RA-WiiFi module.

- `nintendont-wifi.patch`: changes to [odelot/Nintendont](https://github.com/odelot/Nintendont) at commit
  `77ee07e`. That version identifies the game, reads its memory every frame and talks to odelot's adapter.
  The patch replaces the adapter link with one over Wi-Fi to the RA-WiiFi PC app
  (`kernel/ra_net_link.c`) and lets the game start without achievements if something is missing.
  It also draws RA-WiiFi's icons in the bottom right corner (loading dots, check mark, trophy) and
  mixes the unlock chime into the game's sound (`kernel/rappc/ra_show.c`). A game whose sound
  function isn't recognised plays no chime.
  On exit the game's processor can stop before the loader is started again; the kernel then starts the
  loader itself (`kernel/ra_exit.c`). If `ra_exit.txt` is already on the SD card, it writes what happened there.
- `engine/`: the version that needs no PC. The whole of rcheevos, HTTPS and the requests to
  RetroAchievements run on the Wii as a separate program that the changed Nintendont loads next to itself
  (`kernel/ra_alone.h` starts it, `ra_engine.h` and `ra_follow.h` are what they agree on; the copies in
  the patch must be the same). It signs in with the account saved by the RA-WiiFi app on the Wii. If
  `ra_gc_report.txt` is already on the SD card, it writes a report there after a game (never the account).
  - `gc_update.c` only checks achievements that read a value that changed, so big sets keep up.
  - `ra_follow.h`: when a pointer moves, the code that samples the game's memory follows it in the same
    instant and adds the bytes it leads to to that frame, so the frame can be checked although they
    weren't on the list. A frame with a byte that is still unknown is never checked.
  - The site doesn't resume TLS sessions by ID, so one connection is kept open for all requests.
- Nintendont is licensed under the GPL, version 2 only. The patch is too. Don't copy GPLv3 code
  from the rest of this repository into it.
- Build with devkitARM r60 / devkitPPC r41 / libogc 2.4 (Docker image `devkitpro/devkitppc:20230417`):
  apply the patch, then `make`. Newer toolchains break the return to Nintendont's menu.
  Without a PC: `engine/build.sh OUT` first, copy `OUT/engine.zip` to `loader/data/`, then
  `RA_FLAGS=-DRA_ALONE=1 make` in a clean tree.

Tried on a Wii with two games so far. Mario Golf: Toadstool Tour works with and without the PC; without
it, 124,470 frames (35 minutes) were checked, none missed, 1.0 ms a check. Super Smash Bros. Melee (338
achievements) works without the PC: 14,505 frames (4 minutes), none missed, 4.9 ms a check. Achievements
unlocked in both.
