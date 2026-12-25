<p align="center"><img src="docs/images/logo.svg" width="128" alt="tw-apkloader logo"></p>

<h1 align="center">tw-apkloader</h1>

<p align="center">
  <b>The iPhone version of Tiny Wings, running natively on Android.</b>
</p>

<p align="center">
  <a href="#building-your-app"><img src="https://img.shields.io/badge/%E2%AC%87_Download-Mac,_Windows,_Linux-3ddc84?style=for-the-badge&labelColor=263238" alt="Download for Mac, Windows and Linux"></a>
  <a href="#your-copy-of-the-game"><img src="https://img.shields.io/badge/Game_files-not_included-e57373?style=for-the-badge&labelColor=263238" alt="Game files not included"></a>
  <a href="LICENSE"><img src="https://img.shields.io/badge/License-MIT-90a4ae?style=for-the-badge&labelColor=263238" alt="MIT license"></a>
</p>

<p align="center">
  <b><a href="#building-your-app">Building your app</a></b> ·
  <b><a href="https://github.com/wmehanna/tw-apkloader/releases">Releases</a></b> ·
  <a href="#something-not-working">Help</a> ·
  <a href="#working-on-the-code">Code</a> ·
  <a href="ARCHITECTURE.md">Architecture</a> ·
  <a href="CHANGELOG.md">Changelog</a> ·
  <a href="CONTRIBUTING.md">Contributing</a> ·
  <a href="https://github.com/wmehanna/tw-apkloader/issues">Issues</a>
</p>

*Tiny Wings* for iPhone (version 2.5.1) running on Android phones and tablets. tw-apkloader is a small program for your Mac, Windows or Linux computer: you drop your own copy of the game into its window and it builds the Android app. Nothing of the game is in this repository.

<p align="center">
  <picture>
    <source media="(prefers-color-scheme: dark)" srcset="docs/images/window-dark.png">
    <img src="docs/images/window.png" width="640" alt="The tw-apkloader window: drop your Tiny Wings file here">
  </picture>
</p>

**The app is a loader, not an emulator or a decompilation.** iPhones and most Android phones use the same kind of processor, so the game's own ARM64 code runs directly. The app loads that code into memory and provides Android versions of the Apple libraries it expects: graphics, sound, touch, text, saves and dialogs. Wine does something similar for Windows programs on Linux.

## Status

Playable (25/12/2026). Checked on Android 10 and Android 15 emulators, and an earlier build runs on a Galaxy Z Fold8.

| | |
|---|---|
| **Game modes** | Day Trip, Flight School and the two-player Hill Party (only on tablets with a screen close to 4:3) |
| **Speed** | 60 fps on the emulator, not measured on a phone yet |
| **Sound** | Music and effects |
| **Saves** | Kept on the device, and safe when Android closes the app |
| **Languages** | The game's own translations, following the phone's language |
| **Screens** | Phones from 720p up, tablets, and displays with a camera cutout. Wide tablets (16:10) get the phone layout |
| **Not available** | Game Center, iCloud, in-app purchases and the Apple TV controller, which need Apple's services |
| **Not tested** | Folding or unfolding a phone while the game runs. Restart the game if the picture looks wrong |

## Your copy of the game

- **You need an `.ipa` file whose program is not encrypted.** Apps downloaded from the App Store are encrypted, and tw-apkloader refuses them. It does not remove that protection, and this project gives no help with doing so.
- **Use a copy you are allowed to use.** Laws on personal copies, compatibility and copy protection differ between countries, and Apple's terms apply too. Nothing here is legal advice.
- **Keep it to yourself.** The `.ipa` and the app you build from it both contain the game, which belongs to its author. Please don't ask for them or link to them here.

If you like the game, please buy it on the App Store.

## Building your app

You need a computer, your `.ipa` file and a phone or tablet with Android 10 or newer. There is nothing else to install.

**1. Get tw-apkloader.** Open a terminal and paste the lines for your computer. The last one opens the window.

Mac with an Apple chip (M1 or newer):

```sh
curl -LO https://github.com/wmehanna/tw-apkloader/releases/latest/download/tw-apkloader-macos-arm64.tar.gz
tar -xf tw-apkloader-macos-arm64.tar.gz
open tw-apkloader/tw-apkloader.app
```

Linux (64-bit Intel or AMD):

```sh
curl -LO https://github.com/wmehanna/tw-apkloader/releases/latest/download/tw-apkloader-linux-x64.tar.gz
tar -xf tw-apkloader-linux-x64.tar.gz
tw-apkloader/tw-apkloader
```

Windows 10 or 11, in the Command Prompt:

```bat
curl -LO https://github.com/wmehanna/tw-apkloader/releases/latest/download/tw-apkloader-windows-x64.tar.gz
tar -xf tw-apkloader-windows-x64.tar.gz
tw-apkloader\tw-apkloader
```

On another kind of computer, such as an Intel Mac, [build it from the code](#working-on-the-code).

Next time on a Mac or Windows, open the `tw-apkloader` folder and double-click `tw-apkloader`. On Linux, run the last line again.

**2. Drop your `.ipa` file into the window.** After a few seconds there is a `tiny-wings.apk` next to it.

**3. Put it on your phone.** Copy `tiny-wings.apk` to the phone, for example through your own cloud storage, and open it there. Android asks once if that app may install other apps. With `adb` set up, `adb install -r tiny-wings.apk` does the same over a cable.

That's it. The game opens like any other app.

**Without the window:** the same program is a command too. On a Mac or Linux:

```sh
cd tw-apkloader
./tw-apkloader build "path/to/Tiny Wings.ipa"
```

On Windows:

```bat
cd tw-apkloader
bin\tw-apkloader build "path\to\Tiny Wings.ipa"
```

It writes `tiny-wings.apk` to the current folder. To write it somewhere else, add `-o "path/to/name.apk"`.

**Updating:** build again with the newer version and install the new APK over the old one. Your saves stay. This only works with the same signing key, which tw-apkloader creates the first time and keeps in the `.tw-apkloader` folder in your home folder. Copy that folder along if you switch computers.

Everything happens on your computer. The tool and the app never go online. The saves are in the app's private storage, so uninstalling the app or clearing its data deletes them.

## Something not working?

| What you see | What to do |
|---|---|
| "This copy is locked by the App Store" | It is an App Store download, which can't be used here. See [Your copy of the game](#your-copy-of-the-game) |
| "This is not Tiny Wings" | tw-apkloader only works with Tiny Wings for iPhone, no other app or game |
| "This is another version" | Only version 2.5.1 can be used, because the app was made for it |
| The computer won't open tw-apkloader | That happens after a download with the browser, because the program is not registered with Apple or Microsoft. Use the lines from [step 1](#building-your-app) instead |
| "App not installed" or "not compatible" | The app needs Android 10 or newer and a 64-bit ARM device |
| "App not installed" when updating | The app on the phone was built with another signing key. Use the computer that built it, or copy its `.tw-apkloader` folder. Uninstalling the old app also works, but deletes your saves |
| Play Protect warns about an unknown app | That is normal for apps from outside the Play Store, and you built this one yourself |
| The picture looks wrong after unfolding | Close the game and open it again |
| Anything else | [Report it](https://github.com/wmehanna/tw-apkloader/issues/new?template=bug.yml) |

## Working on the code

You need JDK 17 or newer and the [Android SDK](https://developer.android.com/studio). It works the same on macOS, Windows and Linux. In the Windows command prompt, leave out the `./`.

```sh
git clone https://github.com/wmehanna/tw-apkloader.git
cd tw-apkloader
./gradlew :cli:run --args="build 'path/to/Tiny Wings.ipa'"
```

This builds everything and leaves `tiny-wings.apk` in the project folder. `./gradlew :cli:bundle` makes the download for your kind of computer, in `cli/build/bundle`.

| Folder | Contents |
|---|---|
| [src/loader/](src/loader) | Loads the iPhone program and connects it to our functions |
| [src/runtime/](src/runtime) | Objective-C runtime and the basic Foundation and UIKit classes |
| [src/libc_wrapper/](src/libc_wrapper) | Translates between Apple's and Android's C libraries |
| [src/port/](src/port) | What Tiny Wings needs: graphics, audio, files, app lifecycle |
| [app/](app) | The Android app, still without a game |
| [cli/](cli) | The window and the command that add the game to the app and sign it |
| [core/](core) | Checks and unpacks the `.ipa`, used by both |

## Design decisions

| Topic | Decision | Why |
|---|---|---|
| Game code | Run as it is, in memory | Same processor family, so the physics and gameplay stay the original |
| Game files | Added by the player, on their own computer | Nothing of the game has to be shared to share the tool |
| Signing | Each player gets their own key | A shared key would let anyone replace your app with theirs |
| Graphics | The game's OpenGL ES 1.1 calls go to Android's own driver | Android still supports it, so nothing needs translating |
| Sound | Our own mixer on AAudio | The game changes pitch and loops sounds while they play |
| Speed | At most one frame per 60 Hz screen refresh | The game's physics run at a fixed 60 steps a second |
| Saves | Written to a new file, then swapped in | A crash while saving can't damage the previous save |

## License and credits

[MIT License](LICENSE). The downloads also contain Google's apksig (Apache License 2.0) and a small Java runtime (GPL with the Classpath Exception) and the font Bricolage Grotesque (SIL Open Font License). The loader and runtime started from [OH2Recomp](https://github.com/HanVian-06/OH2Recomp) (MIT), which does the same job for another game.

Tiny Wings was made by Andreas Illiger, who owns the game and its name. This project is not affiliated with or endorsed by Andreas Illiger or Apple, contains no game code or assets, and does not help to obtain them.
