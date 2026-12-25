# Contributing

Bug reports and pull requests are welcome.

## The one firm rule

No game files, ever: no `.ipa`, program, art, music or icon, no screenshots of the game in the repository, and no links to copies or to tools that remove copy protection. Issues and pull requests that contain any of these will be closed.

## Reporting a bug

Please include your device, its Android version, what you did and what happened. A log helps a lot:

```sh
adb logcat -c                  # clear the old log, then make the bug happen
adb logcat -d > tw-apkloader.txt
```

Read through the log before posting it, since it can contain messages from other apps.

## Changing the code

Build the app with your own copy of the game, install it and try your change:

```sh
./gradlew :cli:run --args="build 'path/to/Tiny Wings.ipa'"
adb install -r tiny-wings.apk
```

[ARCHITECTURE.md](ARCHITECTURE.md) explains where things are. `./gradlew :core:test :cli:test` checks the tool without a phone or a game.

If you touch the Foundation code, run the self-test too. It needs an emulator with root access and the game installed:

```sh
adb root
adb shell touch /data/data/io.github.wmehanna.twapkloader/files/selftest
adb logcat -s TW_TEST          # then start the app
```

It should end with `0 failed`. If you fix a bug there, add a check for it in `src/port/tw_selftest.cpp`.

Keep pull requests to one topic, and use commit subjects like `fix: keep the music playing after an alert`.

## Making a release

Raise `version` in `gradle.properties` and `versionCode` in `app/build.gradle`, and describe the changes in `CHANGELOG.md`. After the merge, run the Build workflow on `main` and attach its three `.tar.gz` files to the release. No signing key is needed, because each player's own key signs the app.
