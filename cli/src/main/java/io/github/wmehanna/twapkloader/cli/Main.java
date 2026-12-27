package io.github.wmehanna.twapkloader.cli;

import io.github.wmehanna.twapkloader.core.UnusableCopyException;
import io.github.wmehanna.twapkloader.window.BuilderWindow;

import java.awt.GraphicsEnvironment;
import java.io.IOException;
import java.io.PrintStream;
import java.nio.file.Files;
import java.nio.file.InvalidPathException;
import java.nio.file.Path;

/** The start of the tool: opens the window, or as a command builds an Android app from the player's own copy of the game. */
public final class Main {
    static final int OK = 0;
    static final int FAILED = 1;
    static final int WRONG_USAGE = 2;

    private static final String USAGE = """
            Builds an Android app from your own copy of Tiny Wings for iPhone.

            Usage:
              tw-apkloader                                    opens the window
              tw-apkloader build <file.ipa> [-o <file.apk>]   builds without it

            Options:
              -o, --output   where to write the app (default: tiny-wings.apk in this folder)
              -h, --help     show this help
              --version      show the version
            """;

    private final Path keyFile;
    private final PrintStream out;
    private final PrintStream err;

    Main(Path keyFile, PrintStream out, PrintStream err) {
        this.keyFile = keyFile;
        this.out = out;
        this.err = err;
    }

    public static void main(String[] args) {
        if (args.length > 0) {
            System.setProperty("java.awt.headless", "true"); // the command draws the icon, also without a screen
        }
        Path keyFile = Path.of(System.getProperty("user.home"), ".tw-apkloader", "signing-key.p12");
        if (args.length == 0 && !GraphicsEnvironment.isHeadless()) {
            BuilderWindow.open(keyFile);
            return;
        }
        System.exit(new Main(keyFile, System.out, System.err).run(args));
    }

    int run(String... args) {
        String command = args.length == 0 ? "--help" : args[0];
        switch (command) {
            case "-h", "--help", "help" -> out.print(USAGE);
            case "--version" -> out.println("tw-apkloader " + Main.class.getPackage().getImplementationVersion());
            case "build" -> {
                return build(args);
            }
            default -> {
                return wrongUsage("Unknown command: " + command);
            }
        }
        return OK;
    }

    private int build(String[] args) {
        String ipa = null;
        String apk = AppBuild.DEFAULT_APK;
        for (int i = 1; i < args.length; i++) {
            if (args[i].equals("-h") || args[i].equals("--help")) {
                out.print(USAGE);
                return OK;
            } else if (args[i].equals("-o") || args[i].equals("--output")) {
                if (++i == args.length) {
                    return wrongUsage("Missing file name after " + args[i - 1]);
                }
                apk = args[i];
            } else if (args[i].startsWith("-")) {
                return wrongUsage("Unknown option: " + args[i]);
            } else if (ipa != null) {
                return wrongUsage("Only one .ipa file, please. If its name has spaces, put it in quotes.");
            } else {
                ipa = args[i];
            }
        }
        if (ipa == null) {
            return wrongUsage("Which .ipa file?");
        }
        try {
            return build(Path.of(ipa), Path.of(apk));
        } catch (InvalidPathException e) {
            return failed("This is not a file name: " + e.getInput());
        }
    }

    private int build(Path ipa, Path apk) {
        if (!Files.isRegularFile(ipa)) {
            return failed("There is no file " + ipa);
        }
        if (!apk.toString().endsWith(".apk")) {
            return wrongUsage("The app's file name must end in .apk: " + apk);
        }
        try {
            AppBuild.build(ipa, apk, keyFile, this::report);
        } catch (UnusableCopyException e) {
            return failed(explain(e.reason()));
        } catch (IOException e) {
            return failed("That didn't work: " + AppBuild.describe(e));
        }
        out.println("Done: " + apk.toAbsolutePath().normalize());
        out.println("Copy it to your phone and open it there. It contains your copy of the game, so keep it to yourself.");
        return OK;
    }

    private void report(AppBuild.Stage stage) {
        if (stage == AppBuild.Stage.KEY_CREATED) {
            out.println("Created your signing key: " + keyFile);
            out.println("Keep it. Without it, a newer build can't replace the app on your phone.");
        } else {
            out.println("Building the app...");
        }
    }

    private static String explain(UnusableCopyException.Reason reason) {
        return switch (reason) {
            case NOT_IPA -> "This file is not an iPhone app (.ipa).";
            case NOT_TINY_WINGS -> "This is not Tiny Wings. Other apps and games can't be used.";
            case NOT_ARM64 -> "This copy has no 64-bit (arm64) version of the game.";
            case ENCRYPTED -> "This copy is encrypted by the App Store, so it can't be used."
                    + " tw-apkloader does not remove that protection.";
            case OTHER_VERSION -> "This is another version of Tiny Wings. Only version 2.5.1 can be used.";
        };
    }

    private int wrongUsage(String message) {
        err.println(message);
        err.println("Run tw-apkloader --help to see how it works.");
        return WRONG_USAGE;
    }

    private int failed(String message) {
        err.println(message);
        return FAILED;
    }
}
