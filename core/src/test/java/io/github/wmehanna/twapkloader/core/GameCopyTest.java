package io.github.wmehanna.twapkloader.core;

import static org.junit.Assert.assertArrayEquals;
import static org.junit.Assert.assertEquals;
import static org.junit.Assert.assertFalse;
import static org.junit.Assert.assertNull;
import static org.junit.Assert.assertThrows;
import static org.junit.Assert.assertTrue;

import io.github.wmehanna.twapkloader.core.UnusableCopyException.Reason;

import org.junit.Before;
import org.junit.Rule;
import org.junit.Test;
import org.junit.rules.TemporaryFolder;

import java.io.ByteArrayInputStream;
import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.util.Arrays;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Map;
import java.util.zip.ZipEntry;
import java.util.zip.ZipFile;
import java.util.zip.ZipOutputStream;

/** Uses made-up files only: no part of the game is needed to run these. */
public class GameCopyTest {
    private static final String APP = "Payload/Tiny Wings.app/";
    private static final String PROGRAM = APP + "Tiny Wings";
    private static final int MAGIC_64 = 0xFEEDFACF;
    private static final int MAGIC_32 = 0xFEEDFACE;
    private static final int ARM64 = 0x0100000C;
    private static final int X86_64 = 0x01000007;
    private static final int LC_UUID = 0x1B;
    private static final int LC_ENCRYPTION_INFO_64 = 0x2C;

    @Rule
    public final TemporaryFolder folder = new TemporaryFolder();

    private File bundle;
    private File executable;

    @Before
    public void setUp() {
        bundle = new File(folder.getRoot(), "files/game");
        executable = new File(folder.getRoot(), "files/game.bin");
    }

    @Test
    public void unpacksAnUnencryptedCopy() throws IOException {
        byte[] program = program(MAGIC_64, ARM64, 0);
        Map<String, byte[]> files = new LinkedHashMap<>();
        files.put(PROGRAM, program);
        files.put(APP + "level.plist", bytes("level"));
        files.put(APP + "en.lproj/Localizable.strings", bytes("text"));
        files.put(APP + "SC_Info/Tiny Wings.sinf", bytes("skipped"));
        files.put("iTunesMetadata.plist", bytes("skipped"));

        unpack(ipa(files));

        assertArrayEquals(program, Files.readAllBytes(executable.toPath()));
        assertArrayEquals(bytes("level"), Files.readAllBytes(new File(bundle, "level.plist").toPath()));
        assertArrayEquals(bytes("text"),
                Files.readAllBytes(new File(bundle, "en.lproj/Localizable.strings").toPath()));
        String[] unpacked = bundle.list();
        Arrays.sort(unpacked);
        assertArrayEquals(new String[] {"en.lproj", "level.plist"}, unpacked);
    }

    @Test
    public void refusesAnEncryptedCopyAndWritesNothing() throws IOException {
        Map<String, byte[]> files = new LinkedHashMap<>();
        files.put(APP + "level.plist", bytes("level"));
        files.put(PROGRAM, program(MAGIC_64, ARM64, 1));

        assertRefused(Reason.ENCRYPTED, ipa(files));
    }

    @Test
    public void refusesAnotherApp() throws IOException {
        assertRefused(Reason.NOT_TINY_WINGS,
                ipa(Map.of("Payload/Other.app/Other", program(MAGIC_64, ARM64, 0))));
    }

    @Test
    public void refusesAFileThatIsNotAnIpa() throws IOException {
        File file = folder.newFile("photo.jpg");
        Files.write(file.toPath(), bytes("not a zip"));

        assertRefused(Reason.NOT_IPA, file);
    }

    @Test
    public void refusesOtherProcessors() throws IOException {
        assertRefused(Reason.NOT_ARM64, ipa(Map.of(PROGRAM, program(MAGIC_32, 12, 0))));
        assertRefused(Reason.NOT_ARM64, ipa(Map.of(PROGRAM, program(MAGIC_64, X86_64, 0))));
    }

    @Test
    public void refusesAProgramThatIsCutOff() {
        byte[] whole = program(MAGIC_64, ARM64, 0);
        for (int length : new int[] {0, 10, 31, 40}) {
            UnusableCopyException refusal = assertThrows(UnusableCopyException.class,
                    () -> check(Arrays.copyOf(whole, length)));
            assertEquals(Reason.NOT_ARM64, refusal.reason());
        }
    }

    @Test
    public void refusesADamagedHeader() {
        byte[] negativeSize = program(MAGIC_64, ARM64, 0);
        ByteBuffer.wrap(negativeSize).order(ByteOrder.LITTLE_ENDIAN).putInt(20, -1);
        assertThrows(IOException.class, () -> check(negativeSize));

        byte[] endlessCommand = program(MAGIC_64, ARM64, 0);
        ByteBuffer.wrap(endlessCommand).order(ByteOrder.LITTLE_ENDIAN).putInt(32 + 4, 0);
        assertThrows(IOException.class, () -> check(endlessCommand));
    }

    @Test
    public void neverWritesOutsideItsFolder() throws IOException {
        Map<String, byte[]> files = new LinkedHashMap<>();
        files.put(PROGRAM, program(MAGIC_64, ARM64, 0));
        files.put(APP + "../../../escaped.txt", bytes("bad"));
        File ipa = ipa(files);

        assertThrows(IOException.class, () -> unpack(ipa));

        assertFalse(new File(folder.getRoot(), "escaped.txt").exists());
        assertFalse(executable.exists());
    }

    @Test
    public void theSmallerCopyHasTheGameAndNoAccountDetails() throws IOException {
        Map<String, byte[]> files = new LinkedHashMap<>();
        files.put(PROGRAM, program(MAGIC_64, ARM64, 0));
        files.put(APP + "level.plist", bytes("level"));
        files.put(APP + "SC_Info/Tiny Wings.sinf", bytes("account"));
        files.put("iTunesMetadata.plist", bytes("account"));
        File smaller = folder.newFile();

        try (GameCopy game = GameCopy.open(ipa(files)); FileOutputStream out = new FileOutputStream(smaller)) {
            game.writeTo(out);
        }

        try (ZipFile zip = new ZipFile(smaller)) {
            assertEquals(List.of(PROGRAM, APP + "level.plist"), zip.stream().map(ZipEntry::getName).toList());
        }
        unpack(smaller);
        assertArrayEquals(bytes("level"), Files.readAllBytes(new File(bundle, "level.plist").toPath()));
    }

    @Test
    public void neverTouchesTheSaves() throws IOException {
        File save = new File(bundle, "Documents/gameState.plist");
        assertTrue(save.getParentFile().mkdirs());
        Files.write(save.toPath(), bytes("my save"));
        Map<String, byte[]> files = new LinkedHashMap<>();
        files.put(PROGRAM, program(MAGIC_64, ARM64, 0));
        files.put(APP + "Documents/gameState.plist", bytes("other"));
        files.put(APP + "Library/Preferences/other.plist", bytes("other"));

        unpack(ipa(files));

        assertArrayEquals(bytes("my save"), Files.readAllBytes(save.toPath()));
        assertFalse(new File(bundle, "Library").exists());
    }

    @Test
    public void refusesPathsThatHideWhereTheyLead() throws IOException {
        for (String path : List.of("./Documents/a", "/Documents/a", "x/../Documents/a")) {
            File ipa = ipa(Map.of(PROGRAM, program(MAGIC_64, ARM64, 0), APP + path, bytes("bad")));
            assertThrows(path, IOException.class, () -> unpack(ipa));
            assertFalse(path, bundle.exists());
        }
    }

    @Test
    public void refusesAFolder() throws IOException {
        assertRefused(Reason.NOT_IPA, folder.newFolder());
    }

    @Test
    public void aFileInPlaceOfTheSaveFolderIsLeftOut() throws IOException {
        unpack(ipa(Map.of(PROGRAM, program(MAGIC_64, ARM64, 0), APP + "Documents", bytes("bad"))));

        assertFalse(new File(bundle, "Documents").exists());
    }

    @Test
    public void acceptsOnlyTheVersionTheLoaderWasMadeFor() throws IOException {
        byte[] program = program(MAGIC_64, ARM64, 0);
        for (boolean binary : new boolean[] {true, false}) {
            GameCopy.open(ipa(Map.of(PROGRAM, program, APP + "Info.plist", plist("2.5.1", binary)))).close();
            assertRefused(Reason.OTHER_VERSION,
                    ipa(Map.of(PROGRAM, program, APP + "Info.plist", plist("1.2", binary))));
        }
        GameCopy.open(ipa(Map.of(PROGRAM, program, APP + "Info.plist", bytes("bplist00 damaged")))).close();
    }

    @Test(timeout = 5000)
    public void aDamagedInfoFileNeverHangs() {
        // Two billion keys, and references of size 0 that all lead to the same text.
        byte[] plist = ByteBuffer.allocate(60).put(bytes("bplist00"))
                .put((byte) 0xDF).put((byte) 0x12).putInt(Integer.MAX_VALUE)
                .put((byte) 0x59).put(bytes("AAAAAAAAA")).put((byte) 14).put((byte) 8)
                .position(34).put((byte) 1).put((byte) 0).putLong(2).putLong(1).putLong(24).array();

        assertNull(InfoPlist.text(plist, "CFBundleShortVersionString"));
    }

    /** The two formats Apple uses. The binary one has a dictionary with two keys. */
    private static byte[] plist(String version, boolean binary) {
        if (!binary) {
            return bytes("<plist><dict><key>CFBundleShortVersionString</key>\n\t<string>" + version
                    + "</string></dict></plist>");
        }
        String name = "CFBundleShortVersionString";
        ByteBuffer out = ByteBuffer.allocate(200);
        out.put(bytes("bplist00"));
        int[] offsets = new int[5];
        offsets[0] = out.position();
        out.put((byte) 0xD2).put(new byte[] {1, 2, 3, 4});
        offsets[1] = out.position();
        out.put((byte) 0x51).put(bytes("A"));
        offsets[2] = out.position();
        out.put((byte) 0x5F).put((byte) 0x10).put((byte) name.length()).put(bytes(name));
        offsets[3] = out.position();
        out.put((byte) 0x51).put(bytes("B"));
        offsets[4] = out.position();
        out.put((byte) (0x50 | version.length())).put(bytes(version));
        int table = out.position();
        for (int offset : offsets) {
            out.put((byte) offset);
        }
        out.put(new byte[6]).put((byte) 1).put((byte) 1).putLong(offsets.length).putLong(0).putLong(table);
        return Arrays.copyOf(out.array(), out.position());
    }

    private void unpack(File ipa) throws IOException {
        try (GameCopy game = GameCopy.open(ipa)) {
            game.unpack(bundle, executable);
        }
    }

    private void assertRefused(Reason reason, File ipa) {
        UnusableCopyException refusal = assertThrows(UnusableCopyException.class,
                () -> unpack(ipa));
        assertEquals(reason, refusal.reason());
        assertFalse(bundle.exists());
        assertFalse(executable.exists());
    }

    private static void check(byte[] program) throws IOException {
        GameCopy.checkExecutable(new ByteArrayInputStream(program));
    }

    /** A program header with two load commands, the second one about encryption. */
    private static byte[] program(int magic, int processor, int encryption) {
        ByteBuffer out = ByteBuffer.allocate(32 + 24 + 24 + 100).order(ByteOrder.LITTLE_ENDIAN);
        out.putInt(magic).putInt(processor).putInt(0).putInt(2);
        out.putInt(2).putInt(48).putInt(0).putInt(0);
        out.putInt(LC_UUID).putInt(24).putLong(1).putLong(2);
        out.putInt(LC_ENCRYPTION_INFO_64).putInt(24).putInt(0).putInt(100).putInt(encryption).putInt(0);
        return out.array();
    }

    private File ipa(Map<String, byte[]> files) throws IOException {
        File file = folder.newFile();
        try (ZipOutputStream zip = new ZipOutputStream(new FileOutputStream(file))) {
            for (Map.Entry<String, byte[]> entry : files.entrySet()) {
                zip.putNextEntry(new ZipEntry(entry.getKey()));
                zip.write(entry.getValue());
                zip.closeEntry();
            }
        }
        assertTrue(file.length() > 0);
        return file;
    }

    private static byte[] bytes(String text) {
        return text.getBytes(StandardCharsets.UTF_8);
    }
}
