package io.github.wmehanna.twapkloader.window;

import io.github.wmehanna.twapkloader.cli.AppBuild;
import io.github.wmehanna.twapkloader.core.UnusableCopyException;

import java.nio.file.Files;
import java.nio.file.Path;
import java.util.List;

/** Why there is no app, in the words of the window. */
record Refusal(List<String> headline, String detail, boolean locked) {
    static Refusal of(UnusableCopyException.Reason reason) {
        return switch (reason) {
            case ENCRYPTED -> new Refusal(List.of("This copy is", "locked by the", "App Store"),
                    "It is encrypted, so it can't be used.", true);
            case NOT_IPA -> refusal("This is not", "an iPhone app", "Choose a file that ends in .ipa.");
            case NOT_TINY_WINGS -> refusal("This is not", "Tiny Wings", "Other apps and games can't be used.");
            case NOT_ARM64 -> refusal("This copy", "is too old", "It has no 64-bit version of the game.");
            case OTHER_VERSION -> refusal("This is", "another version", "Only version 2.5.1 can be used.");
        };
    }

    static Refusal of(Throwable failure) {
        return failure instanceof UnusableCopyException unusable ? of(unusable.reason())
                : refusal("That didn't", "work", AppBuild.describe(failure));
    }

    /** The app exists, but this computer can't show the folder. */
    static Refusal noFolder(Path app) {
        return refusal("Can't open", "the folder", Files.exists(app) ? "Your app is " + app : "There is no " + app);
    }

    private static Refusal refusal(String first, String second, String detail) {
        return new Refusal(List.of(first, second), detail, false);
    }
}
