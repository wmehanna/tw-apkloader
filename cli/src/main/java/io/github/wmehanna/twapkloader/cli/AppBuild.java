package io.github.wmehanna.twapkloader.cli;

import io.github.wmehanna.twapkloader.core.GameCopy;

import java.io.IOException;
import java.nio.file.AccessDeniedException;
import java.nio.file.Files;
import java.nio.file.NoSuchFileException;
import java.nio.file.Path;
import java.util.function.Consumer;

/** One build from .ipa to .apk, the same for the command and the window. */
public final class AppBuild {
    static final String DEFAULT_APK = "tiny-wings.apk";
    private static final String OTHER_APK = "tiny-wings-android.apk";

    public enum Stage { KEY_CREATED, BUILDING }

    private AppBuild() {
    }

    /** Where the window writes the app: next to the .ipa, or in the home folder if that place is read-only. */
    public static Path besides(Path ipa) {
        Path folder = ipa.toAbsolutePath().getParent();
        if (folder == null || !Files.isWritable(folder)) {
            folder = Path.of(System.getProperty("user.home"));
        }
        Path apk = folder.resolve(DEFAULT_APK);
        return isSame(ipa, apk) ? folder.resolve(OTHER_APK) : apk;
    }

    public static void build(Path ipa, Path apk, Path keyFile, Consumer<Stage> progress) throws IOException {
        if (!Files.exists(ipa)) {
            throw new NoSuchFileException(ipa.toString());
        }
        if (isSame(ipa, apk)) {
            throw new IOException("the app would replace your copy of the game. Choose another name for it.");
        }
        try (GameCopy game = GameCopy.open(ipa.toFile())) {
            if (!Files.exists(keyFile)) {
                SigningKey.create(keyFile);
                progress.accept(Stage.KEY_CREATED);
            }
            progress.accept(Stage.BUILDING);
            ApkBuilder.build(game, SigningKey.load(keyFile), apk);
        }
    }

    private static boolean isSame(Path ipa, Path apk) {
        try {
            return Files.exists(apk) && Files.isSameFile(ipa, apk);
        } catch (IOException e) {
            return false; // one of them is gone, so nothing can be replaced
        }
    }

    /** Java describes some failures with nothing but the name of the file. */
    public static String describe(Throwable failure) {
        String message = failure.getMessage();
        if (failure instanceof NoSuchFileException) {
            return "There is no " + message;
        }
        if (failure instanceof AccessDeniedException) {
            return "No permission for " + message;
        }
        return message == null || message.isBlank() ? failure.getClass().getSimpleName() : message;
    }
}
