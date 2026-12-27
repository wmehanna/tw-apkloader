package io.github.wmehanna.twapkloader.cli;

import com.android.apksig.ApkSigner;
import com.android.apksig.KeyConfig;
import com.android.apksig.apk.ApkFormatException;

import io.github.wmehanna.twapkloader.core.GameCopy;

import java.io.File;
import java.io.IOException;
import java.io.InputStream;
import java.nio.file.Files;
import java.nio.file.Path;
import java.nio.file.StandardCopyOption;
import java.security.GeneralSecurityException;
import java.util.Enumeration;
import java.util.List;
import java.util.zip.ZipEntry;
import java.util.zip.ZipFile;
import java.util.zip.ZipOutputStream;

/** Puts the game inside the ready-made Android app and signs the result. */
final class ApkBuilder {
    /** Same name as in the app's GameFiles. */
    static final String GAME = "assets/game.ipa";

    private ApkBuilder() {
    }

    /** The APK appears only once it is complete. */
    static void build(GameCopy game, SigningKey key, Path apk) throws IOException {
        Path dir = apk.toAbsolutePath().getParent();
        Files.createDirectories(dir);
        Path app = Files.createTempFile("tw-apkloader", ".apk");
        Path unsigned = Files.createTempFile("tw-apkloader", ".apk");
        Path signed = Files.createTempFile(dir, ".tw-apkloader", ".tmp");
        for (Path temp : List.of(app, unsigned, signed)) {
            temp.toFile().deleteOnExit(); // also when the build is stopped with Ctrl+C
        }
        try {
            try (InputStream in = ApkBuilder.class.getResourceAsStream("/app.apk")) {
                if (in == null) {
                    throw new IOException("the Android app is missing from this tool");
                }
                Files.copy(in, app, StandardCopyOption.REPLACE_EXISTING);
            }
            try (ZipFile from = new ZipFile(app.toFile());
                    ZipOutputStream to = new ZipOutputStream(Files.newOutputStream(unsigned))) {
                copyApp(from, to, icon(game));
                to.putNextEntry(new ZipEntry(GAME));
                game.writeTo(to);
                to.closeEntry();
            }
            sign(unsigned.toFile(), key, signed.toFile());
            Files.move(signed, apk, StandardCopyOption.REPLACE_EXISTING);
        } finally {
            Files.deleteIfExists(app);
            Files.deleteIfExists(unsigned);
            Files.deleteIfExists(signed);
        }
    }

    /** The app has one PNG, the picture behind its icon. Android's build tools pick its name. */
    static boolean isIcon(String name) {
        return name.startsWith("res/") && name.endsWith(".png");
    }

    /** Null when this copy has no usable icon. The app then keeps the tool's own, because the game runs without it. */
    private static byte[] icon(GameCopy game) {
        try {
            byte[] icon = game.icon();
            return icon == null ? null : AppIcon.fromIphone(icon);
        } catch (IOException e) {
            return null;
        }
    }

    private static void copyApp(ZipFile from, ZipOutputStream to, byte[] icon) throws IOException {
        Enumeration<? extends ZipEntry> entries = from.entries();
        while (entries.hasMoreElements()) {
            ZipEntry entry = entries.nextElement();
            if (icon != null && isIcon(entry.getName())) {
                to.putNextEntry(new ZipEntry(entry.getName()));
                to.write(icon);
                to.closeEntry();
                continue;
            }
            ZipEntry copy = new ZipEntry(entry.getName());
            if (entry.getMethod() == ZipEntry.STORED) {
                // Android reads the native code and the resources straight from the APK.
                copy.setMethod(ZipEntry.STORED);
                copy.setSize(entry.getSize());
                copy.setCrc(entry.getCrc());
            }
            to.putNextEntry(copy);
            try (InputStream in = from.getInputStream(entry)) {
                in.transferTo(to);
            }
            to.closeEntry();
        }
    }

    private static void sign(File unsigned, SigningKey key, File signed) throws IOException {
        ApkSigner.SignerConfig signer = new ApkSigner.SignerConfig.Builder("tw-apkloader",
                new KeyConfig.Jca(key.key()), List.of(key.certificate())).build();
        try {
            new ApkSigner.Builder(List.of(signer)).setInputApk(unsigned).setOutputApk(signed).build().sign();
        } catch (ApkFormatException | GeneralSecurityException e) {
            throw new IOException("cannot sign the app", e);
        }
    }
}
