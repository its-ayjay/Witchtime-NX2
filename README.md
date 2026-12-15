# Witch Time on Switch 2: step 1 (probe)

This does **not** run the game. It checks your dump and the things a port needs from the console.

## Build
1. Make an empty GitHub repository and upload these files, keeping the folders (`.github` too).
2. Open the **Actions** tab, wait for "Build probe", and download the `witchtime-probe` artifact.

With devkitPro and ounce-devkit installed locally, `make` does the same.

## Run
1. Put your extracted dump (Bayonetta 3, update 1.2.0) here:

       sd:/switch/witchtime/b3-dump/exefs/   main sdk subsdk0 rtld main.npdm
       sd:/switch/witchtime/b3-dump/romfs/   *.pkz and movie/

2. Copy `witchtime-probe.nro` to `sd:/switch/witchtime/`.
3. Hold **R** while starting a game to open hbmenu, then start Witch Time Probe.
4. Send back `sd:/switch/witchtime/probe-report.txt`.

The app only reads the dump. It writes the report and creates the two folders if missing.
A crash on the last test is a result too: send the report anyway.

## Licence
GPL-3.0-or-later, as Witch Time (https://github.com/Zexyen/Witch-Time). The Makefile comes from
ounce-devkit's vulkan-clear example (MIT). No game data is included.
