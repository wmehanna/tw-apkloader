# Architecture

How an iPhone program ends up running in an Android app.

```mermaid
flowchart TD
    ipa["The player's .ipa"] --> import["tw-apkloader on the computer: checks it, builds and signs the APK"]
    import --> storage["The app on the phone: unpacks it into its private storage"]
    storage --> loader["Loader: maps the program into memory"]
    loader --> game["The game's own ARM64 code"]
    game --> objc["Objective-C runtime"]
    game --> libc["C library wrappers"]
    objc --> port["Foundation, UIKit, OpenGL ES and audio replacements"]
    port --> android["Android: EGL, AAudio, MediaCodec, Choreographer"]
    libc --> android
```

## Building the app

`cli` is the program the player runs: a window, and the same job as a command. It carries the finished Android app without a game. `core` checks the `.ipa`: the program inside must be 64-bit ARM and must not be encrypted. The tool then adds the files the game needs to the app as `assets/game.ipa`, without the buyer's account details and signs the result with the player's own key.

On its first start after an install or update, the app unpacks that file (`GameFiles`). The game's files go to `files/game` and its program to `files/game.bin`. Saves live in `files/game/Documents` and `files/game/Library`, as they would on iOS, and an update leaves them alone.

## Loading

`src/loader` maps the program's segments, adjusts its pointers and connects every imported function to one of ours or to Android's. Functions with variable arguments, such as `sscanf`, need small assembly bridges because Apple passes those arguments differently.

## Objective-C

`src/runtime` keeps the class tables and sends messages, with the fast path in `objc_msgSend_arm64.S`. Our replacement classes are registered at start-up, and later registrations replace earlier ones. That is how `src/port` overrides the general versions with what Tiny Wings needs.

Names that start with `oh2_` come from [OH2Recomp](https://github.com/HanVian-06/OH2Recomp), the project this loader and runtime started from. Names that start with `tw_` belong to this port.

## The port

| File | Job |
|---|---|
| `tw_main.cpp` | The game thread, its event queue and the frame loop |
| `tw_ui.cpp` | App lifecycle, screen size, touches, alerts and the name field |
| `tw_gl.cpp` | OpenGL ES context, images and drawing into them |
| `tw_audio.cpp` | Mixer, sound decoding and streamed music |
| `tw_bridges.cpp` | Apple constants, classes and functions the general runtime does not have |
| `tw_foundation.cpp` | Strings, collections, dates, property lists and saves |
| `tw_jni.cpp` | The link between the game thread and `MainActivity` |
| `tw_selftest.cpp` | Checks of the Foundation code on the device |

## Threads

The game itself runs on one thread, apart from a small worker it uses for sound effects. Music is decoded and mixed on threads of our own. Android's main thread only posts events to it: touches, surface changes, alert answers and text. When the app goes to the background, Android's thread waits up to three seconds for the game to save, because the app can be closed right after.
