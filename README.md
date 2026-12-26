<p align="center"><img src="docs/images/logo.svg" width="112" alt=""></p>

<h1 align="center">tw-apkloader</h1>

<p align="center">
  <b>Play your own copy of Tiny Wings for iPhone on Android.</b><br>
  Drop the file in, get an Android app. On a Mac, Windows or Linux computer.
</p>

<p align="center">
  <a href="#building-your-app"><img src="https://img.shields.io/badge/Get_it-Mac_%C2%B7_Windows_%C2%B7_Linux-2B37EE?style=for-the-badge&labelColor=121318" alt="Get it for Mac, Windows and Linux"></a>
  <a href="#your-copy-of-the-game"><img src="https://img.shields.io/badge/Game-not_included-555862?style=for-the-badge&labelColor=121318" alt="The game is not included"></a>
  <a href="LICENSE"><img src="https://img.shields.io/badge/License-MIT-555862?style=for-the-badge&labelColor=121318" alt="MIT license"></a>
</p>

<p align="center">
  <picture>
    <source media="(prefers-color-scheme: dark)" srcset="docs/images/window-dark.gif">
    <img src="docs/images/window.gif" width="820" alt="A file is dragged into the tw-apkloader window. The window says Let go, then Building your app, then Your app is ready.">
  </picture>
</p>

iPhones and most Android phones have the same kind of processor. tw-apkloader uses that: it is neither an emulator nor a decompilation, the game's own ARM64 code runs directly on your phone. Around it, the app provides Android versions of the Apple libraries the game expects: graphics, sound, touch, text, saves and dialogs. Wine does something similar for Windows programs on Linux.

Nothing of the game is in this repository or in the downloads. You bring your own copy.

## Building your app

You need a computer, [your `.ipa` file](#your-copy-of-the-game) of Tiny Wings 2.5.1 and a phone or tablet with Android 10 or newer. There is nothing else to install.

### 1. Get tw-apkloader

Open a terminal and paste the lines for your computer. The last one opens the window.

**Mac** with an Apple chip (M1 or newer):

```sh
curl -LO https://github.com/wmehanna/tw-apkloader/releases/latest/download/tw-apkloader-macos-arm64.tar.gz
tar -xf tw-apkloader-macos-arm64.tar.gz
open tw-apkloader/tw-apkloader.app
```

**Windows** 10 or 11, in the Command Prompt:

```bat
curl -LO https://github.com/wmehanna/tw-apkloader/releases/latest/download/tw-apkloader-windows-x64.tar.gz
tar -xf tw-apkloader-windows-x64.tar.gz
tw-apkloader\tw-apkloader
```

**Linux**, 64-bit Intel or AMD:

```sh
curl -LO https://github.com/wmehanna/tw-apkloader/releases/latest/download/tw-apkloader-linux-x64.tar.gz
tar -xf tw-apkloader-linux-x64.tar.gz
tw-apkloader/tw-apkloader
```

Next time on a Mac or Windows, open the `tw-apkloader` folder and double-click `tw-apkloader`. On Linux, run the last line again. For another kind of computer, such as an Intel Mac, [build it from the code](#working-on-the-code).

### 2. Drop your `.ipa` file into the window

After a few seconds there is a `tiny-wings.apk` next to it.

### 3. Put it on your phone

Copy `tiny-wings.apk` to the phone, for example through your own cloud storage. Then open it there. Android asks once if that app may install other apps. With `adb` set up, `adb install -r tiny-wings.apk` does the same over a cable.

That's it. Look for the app called tw-apkloader and open it to play.

> [!IMPORTANT]
> Your first build creates your own signing key in the folder `.tw-apkloader` in your home folder. Keep a copy of it. Android only accepts an update that is signed with the same key. Uninstalling the app deletes your saves.

**Updating:** build again with the newer version of tw-apkloader and install the new APK over the old one. Your saves stay.

**Privacy:** everything happens on your computer and your phone. The tool and the app never go online.

<details>
<summary><b>Building from the command line</b></summary>

<br>

The same program is also a command. On a Mac or Linux:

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

</details>

## Your copy of the game

- **It has to be an `.ipa` file whose program is not encrypted.** Apps downloaded from the App Store are encrypted and tw-apkloader refuses them. It does not remove that protection. This project gives no help with doing so either.
- **Use a copy you are allowed to use.** Laws on personal copies, compatibility and copy protection differ between countries. Apple's terms apply too. Nothing here is legal advice.
- **Keep it to yourself.** The `.ipa` and the app you build from it both contain the game, which belongs to its author. Please don't ask for them or link to them here.

If you like the game, please buy it on the App Store.

## What works

| Part | On Android |
|---|---|
| **Game modes** | Day Trip, Flight School and the two-player Hill Party (only on tablets with a screen close to 4:3) |
| **Speed** | 60 frames a second, also on faster screens such as 90 Hz. Measured on emulators, not on a phone yet |
| **Sound** | Music and effects |
| **Saves** | Kept on the device and safe when Android closes the app |
| **Languages** | The game's own translations, following the phone's language |
| **Screens** | Phones from 720p up, tablets and displays with a camera cutout. Wide tablets (16:10) get the phone layout |
| **Not available** | Game Center, iCloud, in-app purchases and the Apple TV controller, which need Apple's services |
| **Not tested** | Folding or unfolding a phone while the game runs. Restart the game if the picture looks wrong |

Version 0.2.0 is checked on Android 10 and Android 15 emulators. An earlier build runs on a Galaxy Z Fold8.

## Something not working?

| What you see | What to do |
|---|---|
| "This copy is locked by the App Store" | It is an App Store download, which can't be used here. See [Your copy of the game](#your-copy-of-the-game) |
| "This is not Tiny Wings" | tw-apkloader only works with Tiny Wings for iPhone, no other app or game |
| "This is another version" | Only version 2.5.1 can be used, because the app was made for it |
| The computer won't open tw-apkloader | That happens after a download with the browser, because the program is not registered with Apple or Microsoft. Use the lines from [step 1](#1-get-tw-apkloader) instead |
| "App not installed" or "not compatible" | The app needs Android 10 or newer and a 64-bit ARM device |
| "App not installed" when updating | The app on the phone was built with another signing key. Use the computer that built it or copy its `.tw-apkloader` folder. Uninstalling the old app also works, but deletes your saves |
| Play Protect warns about an unknown app | That is normal for apps from outside the Play Store. You built this one yourself |
| The picture looks wrong after unfolding | Close the game and open it again |
| Anything else | [Report it](https://github.com/wmehanna/tw-apkloader/issues/new?template=bug.yml) |

## Working on the code

You need JDK 17 or newer and the [Android SDK](https://developer.android.com/studio). It works the same on macOS, Windows and Linux. In the Windows Command Prompt, leave out the `./`.

```sh
git clone https://github.com/wmehanna/tw-apkloader.git
cd tw-apkloader
./gradlew :cli:run
```

This builds everything and opens the window. `./gradlew :cli:bundle` makes the download for your kind of computer, in `cli/build/bundle`.

| Folder | Contents |
|---|---|
| [src/loader/](src/loader) | Loads the iPhone program and connects it to our functions |
| [src/runtime/](src/runtime) | Objective-C runtime and the basic Foundation and UIKit classes |
| [src/libc_wrapper/](src/libc_wrapper) | Translates between Apple's and Android's C libraries |
| [src/port/](src/port) | What Tiny Wings needs: graphics, audio, files, app lifecycle |
| [app/](app) | The Android app, still without a game |
| [cli/](cli) | The window and the command that add the game to the app and sign it |
| [core/](core) | Checks and unpacks the `.ipa`, used by both |

[ARCHITECTURE.md](ARCHITECTURE.md) explains how it all works together. [CONTRIBUTING.md](CONTRIBUTING.md) explains how to help.

## Design decisions

| Topic | Decision | Why |
|---|---|---|
| Game code | Run as it is, in memory | Same processor family, so the physics and gameplay stay the original |
| Game files | Added by the player, on their own computer | Nothing of the game has to be shared to share the tool |
| Signing | Each player gets their own key | A shared key would let anyone replace your app with theirs |
| Graphics | The game's OpenGL ES 1.1 calls go to Android's own driver | Android still supports it, so nothing needs translating |
| Sound | Our own mixer on AAudio | The game changes pitch and loops sounds while they play |
| Speed | 60 frames a second on every screen | The game's physics run at a fixed 60 steps a second |
| Saves | Written to a new file, then swapped in | A crash while saving can't damage the previous save |

## Support

I build tw-apkloader in my free time and it is free for everyone. If you enjoy it, you can support the work through Lucid Fabrics, my account for open source projects. Donations are for this tool only and have nothing to do with the game or its maker.

<p align="center">
  <a href="https://github.com/sponsors/lucid-fabrics"><img src="https://img.shields.io/badge/Sponsor-GitHub-2B37EE?style=for-the-badge&labelColor=121318" alt="Sponsor on GitHub"></a>
  <a href="https://ko-fi.com/lucidfabrics"><img src="https://img.shields.io/badge/Support-Ko--fi-555862?style=for-the-badge&labelColor=121318" alt="Support on Ko-fi"></a>
  <a href="https://buymeacoffee.com/lucidfabrics"><img src="https://img.shields.io/badge/Buy_me-a_coffee-555862?style=for-the-badge&labelColor=121318" alt="Buy me a coffee"></a>
</p>

## License and credits

tw-apkloader is available under the [MIT License](LICENSE). Its loader and Objective-C runtime started from [OH2Recomp](https://github.com/HanVian-06/OH2Recomp) (MIT, copyright 2026 Contributors), which does the same job for another game.

The downloads also contain:

- [apksig](https://android.googlesource.com/platform/tools/apksig/) by Google, which signs the app (Apache License 2.0)
- a small Java runtime by [Eclipse Temurin](https://github.com/adoptium/jdk21u) (GPL 2 with the Classpath Exception)
- the font [Bricolage Grotesque](https://github.com/ateliertriay/bricolage) (SIL Open Font License)

Tiny Wings was made by Andreas Illiger, who owns the game and its name. This project is not affiliated with or endorsed by Andreas Illiger or Apple. It contains no game code or assets and does not help to obtain them.
