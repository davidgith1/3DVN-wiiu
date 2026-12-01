# 3DVN for Android (colour phones, tablets and Android TV)

The 3DS / Wii U / PC engine running on Android through SDL2: the same game folders, saves,
Continue and save sync, full screen. Landscape uses the PC's single-screen layout; portrait
stacks the two screens like a 3DS (tap the top screen for the next line). (The VNDS Android
e-ink reader is a separate app, for e-ink devices.)

Third-party code in the app (SDL2, SDL2_ttf, FreeType, stb): see
[THIRD_PARTY_NOTICES.md](../../THIRD_PARTY_NOTICES.md).

## Building

Needs the Android SDK with NDK 29.0.14206865 and CMake 3.22.1 (from the SDK manager).

    cd platform/android
    ./get-deps.sh                      # SDL2 2.32.10 and SDL2_ttf 2.24.0 into deps/ (not in git)
    echo "sdk.dir=$HOME/Android/Sdk" > local.properties
    ./gradlew assembleDebug            # app/build/outputs/apk/debug/app-debug.apk
    ./gradlew assembleRelease          # signed if keystore.properties is present

`keystore.properties` (not in git) names the release key: `storeFile`, `storePassword`,
`keyAlias`, `keyPassword`. Android 6.0 or newer; arm64, armv7 and x86_64.

## Games

The app keeps everything in its own folder, which a PC sees over USB:

    Android/data/io.github.davidgith1.threedvn/files/3dvn/
        games/<name>/      or games/<name>.3vp   the same game folders as on the consoles
        saves/  settings/                          as on the consoles (and synced)

With adb: `adb push games/mygame /sdcard/Android/data/io.github.davidgith1.threedvn/files/3dvn/games/`.
Start the app once first, so the folder exists.

NScripter games (e.g. Tsukihime) play unconverted in the ONScripter engine (its own process;
[../onscripter/README.md](../onscripter/README.md), "Android"): their folders go in
`3dvn/games/` or `Android/data/io.github.davidgith1.threedvn/files/onscripter/` (also on a
drive), with an optional `<name>.onscripter.txt` next to them.

## Layouts

Turn the phone to change the layout (it follows the phone's auto-rotate setting):

- **sideways**: one screen, the picture filling the display; the touch-screen menus appear
  over it when needed;
- **upright**: the two screens stacked, as on a 3DS: the story on top, the touch screen with
  its buttons (Menu, Backlog, Save, Load, Hide text, Auto, Quit) below.
- **upright, Reader** (Options > Display style > Reader): for reading on a phone, as in an
  e-book app. The scene across the top; below it the text as a page in large type that fills
  up line by line (with the speakers' names) and turns when the next line would not fit; a
  strip at the bottom with Skip (fast-forward until a choice), Auto, Log and Menu. Tap the
  page or the scene for the next line; choices are buttons on the page. Sideways it is ADV.

The game carries on where it is when the phone is turned.

## Controls

- Tap the picture (upright: the top screen): next line (A). Taps on the menus and on the
  lower screen work as on the 3DS touch screen.
- Back: the menu (Save, Load, Backlog, Sync Saves, Options, Quit), or back out of it.
- Leaving the app (Home, switching apps) saves where you are; Continue on the title
  brings you back.
- Sideways: swipe in from the right edge for a side panel (Skip, Auto, Log, Guide, Save,
  Load, Menu). Lists (Options, saves) scroll by dragging.
- Exit on the game list closes the app (press it twice). START on a controller never quits:
  it opens the menu.

## Android TV (NVIDIA Shield and others)

The app is in the TV launcher (with a banner) and is played from the sofa:

| Remote | | Controller | |
|---|---|---|---|
| centre | next line, choose | A | next line, choose |
| Back, Menu | the game menu, back | B, X, START | the menu (B: back) |
| D-pad | move | Y | auto mode |
| play / pause | auto mode | left shoulder | backlog |
| fast-forward (hold) | skip | right shoulder / trigger (hold) | fast-forward |
| rewind | backlog | | |

In every list the D-pad also stops on the button at its bottom (Exit, Game list, Close, Back,
No, keep playing): down past the last item, or up from the first. On the game list Back
selects Exit (it has nothing else to go back to); Exit then asks for a second press ("Press
Exit again to quit 3DVN") within 4 seconds before the app closes.

Games on a **USB drive or SD card**: put them in `3dvn/games/` on the drive. With a drive
plugged in, the app opens Android's folder picker once per drive: choose that folder, and the
app may read that folder only (no storage permission). Or put them in
`Android/data/io.github.davidgith1.threedvn/files/3dvn/games/` on the drive, which needs no
question at all. Saves and settings stay on the TV.

Save sync needs the server's address in Sync Saves; on Android 17 the app asks for the
"nearby devices" (local network) permission it needs to reach it.
