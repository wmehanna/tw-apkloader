package io.github.wmehanna.twapkloader;

import android.content.Context;
import android.content.SharedPreferences;
import android.content.pm.PackageManager;

import io.github.wmehanna.twapkloader.core.GameCopy;

import java.io.File;
import java.io.IOException;
import java.io.InputStream;
import java.nio.file.Files;
import java.nio.file.StandardCopyOption;

/** Unpacks the game that the builder put inside this app, once after each install or update. */
final class GameFiles {
    /** Same name as in ApkBuilder. */
    private static final String ASSET = "game.ipa";
    private static final String UNPACKED = "unpacked";

    private GameFiles() {
    }

    /** Also holds the saves, in Documents and Library, as on iOS. */
    static File bundleDir(Context context) {
        return new File(context.getFilesDir(), "game");
    }

    static File executable(Context context) {
        return new File(context.getFilesDir(), "game.bin");
    }

    static boolean isReady(Context context) {
        return prefs(context).getLong(UNPACKED, 0) == installTime(context) && executable(context).exists();
    }

    static void unpack(Context context) throws IOException {
        File ipa = new File(context.getCacheDir(), ASSET);
        try {
            try (InputStream in = context.getAssets().open(ASSET)) {
                Files.copy(in, ipa.toPath(), StandardCopyOption.REPLACE_EXISTING);
            }
            try (GameCopy game = GameCopy.open(ipa)) {
                game.unpack(bundleDir(context), executable(context));
            }
        } finally {
            ipa.delete();
        }
        // Only now, so an interrupted unpack starts again.
        if (!prefs(context).edit().putLong(UNPACKED, installTime(context)).commit()) {
            throw new IOException("cannot save the unpack state");
        }
    }

    private static SharedPreferences prefs(Context context) {
        return context.getSharedPreferences("game", Context.MODE_PRIVATE);
    }

    private static long installTime(Context context) {
        try {
            return context.getPackageManager().getPackageInfo(context.getPackageName(), 0).lastUpdateTime;
        } catch (PackageManager.NameNotFoundException e) {
            throw new IllegalStateException(e);
        }
    }
}
