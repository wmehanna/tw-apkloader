package io.github.wmehanna.twapkloader.cli;

import static org.junit.Assert.assertArrayEquals;
import static org.junit.Assert.assertEquals;
import static org.junit.Assert.assertFalse;
import static org.junit.Assert.assertTrue;

import com.android.apksig.ApkVerifier;

import io.github.wmehanna.twapkloader.core.GameCopy;

import org.junit.Before;
import org.junit.Rule;
import org.junit.Test;
import org.junit.rules.TemporaryFolder;

import java.io.ByteArrayOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.PrintStream;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.Path;
import java.security.cert.X509Certificate;
import java.util.Arrays;
import java.util.Collections;
import java.util.HashSet;
import java.util.List;
import java.util.Set;
import java.util.concurrent.Callable;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;
import java.util.concurrent.Future;
import java.util.zip.ZipEntry;
import java.util.zip.ZipFile;
import java.util.zip.ZipOutputStream;

/** Builds real APKs around a made-up game: no part of the real one is needed to run these. */
public class MainTest {
    private static final String APP = "Payload/Tiny Wings.app/";
    private static final String NATIVE_CODE = "lib/arm64-v8a/libtwapkloader.so";
    private static final int PAGE = 16384;

    @Rule
    public final TemporaryFolder folder = new TemporaryFolder();

    private final ByteArrayOutputStream out = new ByteArrayOutputStream();
    private final ByteArrayOutputStream err = new ByteArrayOutputStream();
    private Path keyFile;
    private Path apk;

    @Before
    public void setUp() {
        keyFile = folder.getRoot().toPath().resolve("home/.tw-apkloader/signing-key.p12");
        apk = folder.getRoot().toPath().resolve("my apps/tiny wings.apk");
    }

    @Test
    public void buildsAnAppThatAndroidAccepts() throws Exception {
        assertEquals(text(err), Main.OK, run("build", ipa(0).toString(), "-o", apk.toString()));

        ApkVerifier.Result result = new ApkVerifier.Builder(apk.toFile()).build().verify();
        assertTrue(result.getAllErrors().toString(), result.isVerified());
        assertTrue(text(out).contains(apk.toString()));
        try (ZipFile zip = new ZipFile(apk.toFile())) {
            assertEquals(ZipEntry.STORED, zip.getEntry("resources.arsc").getMethod());
            assertEquals(ZipEntry.STORED, zip.getEntry(NATIVE_CODE).getMethod());
            byte[] code = zip.getInputStream(zip.getEntry(NATIVE_CODE)).readAllBytes();
            assertEquals("Android maps the code from the APK", 0, indexOf(Files.readAllBytes(apk), code) % PAGE);
        }
        try (var files = Files.list(apk.getParent())) {
            assertEquals("nothing left behind", 1, files.count());
        }
    }

    @Test
    public void theAppCanUnpackTheGame() throws Exception {
        run("build", ipa(0).toString(), "-o", apk.toString());

        Path game = folder.newFile("game.ipa").toPath();
        try (ZipFile zip = new ZipFile(apk.toFile()); InputStream in = zip.getInputStream(zip.getEntry(ApkBuilder.GAME))) {
            Files.write(game, in.readAllBytes());
        }
        Path bundle = folder.getRoot().toPath().resolve("files/game");
        Path program = folder.getRoot().toPath().resolve("files/game.bin");
        try (GameCopy copy = GameCopy.open(game.toFile())) {
            copy.unpack(bundle.toFile(), program.toFile());
        }
        assertArrayEquals(program(0), Files.readAllBytes(program));
        assertEquals("level", Files.readString(bundle.resolve("level.plist")));
    }

    @Test
    public void theAppHasTheIconFromThePlayersCopy() throws Exception {
        byte[] icon = AppIconTest.appleIcon(8);

        assertArrayEquals(AppIcon.fromIphone(icon), iconAfterBuilding(ipa(0, icon)));
    }

    @Test
    public void aCopyWithoutAUsableIconStillBuilds() throws Exception {
        byte[] own = iconAfterBuilding(ipa(0));

        assertArrayEquals(own, iconAfterBuilding(ipa(0, new byte[] {1, 2, 3})));
    }

    private byte[] iconAfterBuilding(Path ipa) throws Exception {
        assertEquals(text(err), Main.OK, run("build", ipa.toString(), "-o", apk.toString()));
        Files.delete(ipa);
        assertTrue(new ApkVerifier.Builder(apk.toFile()).build().verify().isVerified());
        try (ZipFile zip = new ZipFile(apk.toFile())) {
            var icons = zip.stream().filter(entry -> ApkBuilder.isIcon(entry.getName())).toList();
            assertEquals("the app has one picture", 1, icons.size());
            return zip.getInputStream(icons.get(0)).readAllBytes();
        }
    }

    @Test
    public void everyBuildHasTheSameKey() throws Exception {
        String ipa = ipa(0).toString();
        run("build", ipa, "-o", apk.toString());
        var first = new ApkVerifier.Builder(apk.toFile()).build().verify().getSignerCertificates();
        run("build", ipa, "-o", apk.toString());

        assertEquals(first, new ApkVerifier.Builder(apk.toFile()).build().verify().getSignerCertificates());
        assertEquals("the key is announced once", 2, text(out).split("Created your signing key", -1).length);
    }

    @Test
    public void refusesAnEncryptedCopyAndWritesNothing() throws IOException {
        assertEquals(Main.FAILED, run("build", ipa(1).toString(), "-o", apk.toString()));

        assertTrue(text(err).contains("encrypted by the App Store"));
        assertFalse(Files.exists(apk));
        assertFalse(Files.exists(keyFile));
    }

    @Test
    public void neverReplacesThePlayersCopy() throws IOException {
        Path copy = Files.move(ipa(0), folder.getRoot().toPath().resolve("game.apk"));
        byte[] before = Files.readAllBytes(copy);

        assertEquals(Main.FAILED, run("build", copy.toString(), "-o", copy.toString()));

        assertArrayEquals(before, Files.readAllBytes(copy));
        assertTrue(text(err).contains("would replace your copy"));
    }

    @Test
    public void saysWhichKeyIsDamagedAndKeepsIt() throws IOException {
        Files.createDirectories(keyFile.getParent());
        Files.write(keyFile, new byte[] {1, 2, 3});

        assertEquals(Main.FAILED, run("build", ipa(0).toString(), "-o", apk.toString()));

        assertTrue(text(err), text(err).contains("signing key " + keyFile + " can't be read"));
        assertEquals(3, Files.size(keyFile));
    }

    @Test
    public void neverReplacesAKey() throws IOException {
        SigningKey.create(keyFile);
        byte[] first = Files.readAllBytes(keyFile);

        SigningKey.create(keyFile);

        assertArrayEquals(first, Files.readAllBytes(keyFile));
    }

    @Test
    public void buildsStartedTogetherShareOneKey() throws Exception {
        List<Callable<SigningKey>> builds = Collections.nCopies(4, () -> {
            SigningKey.create(keyFile);
            return SigningKey.load(keyFile);
        });
        ExecutorService pool = Executors.newFixedThreadPool(builds.size());
        try {
            Set<X509Certificate> certificates = new HashSet<>();
            for (Future<SigningKey> build : pool.invokeAll(builds)) {
                certificates.add(build.get().certificate());
            }
            assertEquals(1, certificates.size());
        } finally {
            pool.shutdown();
        }
    }

    @Test
    public void leavesOnlyTheFinishedKey() throws IOException {
        assertEquals(text(err), Main.OK, run("build", ipa(0).toString(), "-o", apk.toString()));

        try (var files = Files.list(keyFile.getParent())) {
            assertEquals(List.of(keyFile), files.toList());
        }
    }

    @Test
    public void explainsWhatIsWrong() throws IOException {
        String ipa = ipa(0).toString();
        assertUsage("Which .ipa file?", "build");
        assertUsage("in quotes", "build", "Tiny", "Wings.ipa");
        assertUsage("Unknown option: --fast", "build", ipa, "--fast");
        assertUsage("Unknown command: make", "make");
        assertUsage("Missing file name after -o", "build", ipa, "-o");
        assertUsage("must end in .apk", "build", ipa, "-o", ipa);
        assertEquals(Main.FAILED, run("build", "missing.ipa"));
        assertTrue(text(err).contains("There is no file missing.ipa"));
        assertEquals(Main.FAILED, run("build", "bad\0name.ipa"));
        assertTrue(text(err).contains("This is not a file name"));
    }

    @Test
    public void showsHelp() {
        assertEquals(Main.OK, run());
        assertTrue(text(out).contains("tw-apkloader build <file.ipa>"));
    }

    private void assertUsage(String message, String... args) {
        err.reset();
        assertEquals(Main.WRONG_USAGE, run(args));
        assertTrue(text(err), text(err).contains(message));
    }

    private int run(String... args) {
        return new Main(keyFile, new PrintStream(out, true, StandardCharsets.UTF_8),
                new PrintStream(err, true, StandardCharsets.UTF_8)).run(args);
    }

    private static String text(ByteArrayOutputStream stream) {
        return stream.toString(StandardCharsets.UTF_8);
    }

    private static int indexOf(byte[] all, byte[] part) {
        for (int i = 0; i <= all.length - part.length; i++) {
            if (Arrays.equals(all, i, i + part.length, part, 0, part.length)) {
                return i;
            }
        }
        throw new AssertionError("not found");
    }

    /** An arm64 program header with one load command, about encryption. */
    private static byte[] program(int encryption) {
        ByteBuffer header = ByteBuffer.allocate(56).order(ByteOrder.LITTLE_ENDIAN);
        header.putInt(0xFEEDFACF).putInt(0x0100000C).putInt(0).putInt(2).putInt(1).putInt(24).putLong(0);
        header.putInt(0x2C).putInt(24).putInt(0).putInt(100).putInt(encryption).putInt(0);
        return header.array();
    }

    private Path ipa(int encryption) throws IOException {
        return ipa(encryption, null);
    }

    private Path ipa(int encryption, byte[] icon) throws IOException {
        Path file = folder.newFile("Tiny Wings é.ipa").toPath();
        try (ZipOutputStream zip = new ZipOutputStream(Files.newOutputStream(file))) {
            zip.putNextEntry(new ZipEntry(APP + "Tiny Wings"));
            zip.write(program(encryption));
            zip.putNextEntry(new ZipEntry(APP + "level.plist"));
            zip.write("level".getBytes(StandardCharsets.UTF_8));
            if (icon != null) {
                zip.putNextEntry(new ZipEntry(APP + "AppIcon-1.png"));
                zip.write(0); // smaller, so not the one to take
                zip.putNextEntry(new ZipEntry(APP + "AppIcon-1@2x.png"));
                zip.write(icon);
                zip.putNextEntry(new ZipEntry(APP + "AppIcon-1~ipad.png"));
                zip.write(0);
            }
            zip.closeEntry();
        }
        return file;
    }
}
