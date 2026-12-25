package io.github.wmehanna.twapkloader.cli;

import java.io.File;
import java.io.IOException;
import java.io.InputStream;
import java.nio.charset.StandardCharsets;
import java.nio.file.FileAlreadyExistsException;
import java.nio.file.FileSystemException;
import java.nio.file.Files;
import java.nio.file.Path;
import java.security.GeneralSecurityException;
import java.security.KeyStore;
import java.security.PrivateKey;
import java.security.cert.X509Certificate;

/**
 * The player's own signing key. Android installs an update only if it has the same key as the app it
 * replaces, so the key is created once and kept.
 */
record SigningKey(X509Certificate certificate, PrivateKey key) {
    private static final String ALIAS = "tw-apkloader";
    /** Not a secret: Java wants a password, the file's permissions protect the key. */
    private static final String PASSWORD = "tw-apkloader";

    static void create(Path file) throws IOException {
        Path dir = file.toAbsolutePath().getParent();
        Files.createDirectories(dir);
        // The key appears only once it is complete: a damaged one would block every later build.
        Path tempDir = Files.createTempDirectory(dir, "new-key");
        Path temp = tempDir.resolve("key.p12");
        try {
            runKeytool(temp);
            publish(temp, file);
        } finally {
            Files.deleteIfExists(temp);
            Files.deleteIfExists(tempDir);
        }
    }

    /** If another build was faster, its key stays, or the app it signed could never be updated. */
    private static void publish(Path temp, Path file) throws IOException {
        try {
            Files.createLink(file, temp); // unlike a move, never replaces a file
        } catch (FileAlreadyExistsException e) {
            return;
        } catch (UnsupportedOperationException | FileSystemException e) {
            moveIfAbsent(temp, file); // a disk without links
        }
    }

    private static void moveIfAbsent(Path temp, Path file) throws IOException {
        try {
            Files.move(temp, file);
        } catch (FileAlreadyExistsException e) {
            // Another build was faster here too.
        }
    }

    private static void runKeytool(Path file) throws IOException {
        // Java can only create a certificate through its own keytool, which is part of every Java.
        Process keytool = new ProcessBuilder(Path.of(System.getProperty("java.home"), "bin", "keytool").toString(),
                "-genkeypair", "-keystore", file.toString(), "-storetype", "PKCS12", "-storepass", PASSWORD,
                "-alias", ALIAS, "-keyalg", "RSA", "-keysize", "3072", "-validity", "36500",
                "-dname", "CN=tw-apkloader").redirectErrorStream(true).start();
        String output = new String(keytool.getInputStream().readAllBytes(), StandardCharsets.UTF_8);
        try {
            if (keytool.waitFor() != 0) {
                throw new IOException("cannot create the signing key: " + output.strip());
            }
        } catch (InterruptedException e) {
            Thread.currentThread().interrupt();
            throw new IOException("interrupted", e);
        }
        File key = file.toFile();
        key.setReadable(false, false);
        key.setReadable(true, true);
    }

    static SigningKey load(Path file) throws IOException {
        try (InputStream in = Files.newInputStream(file)) {
            KeyStore store = KeyStore.getInstance("PKCS12");
            store.load(in, PASSWORD.toCharArray());
            if (store.getKey(ALIAS, PASSWORD.toCharArray()) instanceof PrivateKey key
                    && store.getCertificate(ALIAS) instanceof X509Certificate certificate) {
                return new SigningKey(certificate, key);
            }
            throw new IOException("no key inside");
            // A damaged file gives an IOException, often without a message.
        } catch (GeneralSecurityException | IOException e) {
            throw new IOException("the signing key " + file + " can't be read. If it is damaged, restore it from a"
                    + " copy. Without a copy, delete it, but then the next app can't replace the one on your phone.", e);
        }
    }
}
