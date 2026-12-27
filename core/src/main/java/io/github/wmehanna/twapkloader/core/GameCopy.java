package io.github.wmehanna.twapkloader.core;

import io.github.wmehanna.twapkloader.core.UnusableCopyException.Reason;

import java.io.DataInputStream;
import java.io.EOFException;
import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.util.Enumeration;
import java.util.List;
import java.util.zip.Deflater;
import java.util.zip.ZipEntry;
import java.util.zip.ZipException;
import java.util.zip.ZipFile;
import java.util.zip.ZipOutputStream;

/** The player's own copy of the game: an .ipa file, checked before anything is taken out of it. */
public final class GameCopy implements AutoCloseable {
    private static final String APP_DIR = "Payload/Tiny Wings.app/";
    private static final String EXECUTABLE = APP_DIR + "Tiny Wings";

    /** Account details, and the folders that hold the saves on the phone. */
    private static final List<String> NOT_GAME_DATA = List.of("SC_Info/", "Documents/", "Library/");

    /** The only version the loader was made for. Another one can need functions that it does not have. */
    private static final String VERSION = "2.5.1";
    private static final int MAX_PLIST_SIZE = 1 << 20;
    private static final int MAX_ICON_SIZE = 1 << 20;

    private static final int MACHO_MAGIC_64 = 0xFEEDFACF;
    private static final int CPU_TYPE_ARM64 = 0x0100000C;
    private static final int LC_ENCRYPTION_INFO_64 = 0x2C;
    private static final int MACHO_HEADER_SIZE = 32;
    private static final int MAX_COMMANDS_SIZE = 1 << 20;

    private final ZipFile zip;
    private final ZipEntry program;

    private GameCopy(ZipFile zip) throws IOException {
        this.zip = zip;
        program = zip.getEntry(EXECUTABLE);
        if (program == null) {
            throw new UnusableCopyException(Reason.NOT_TINY_WINGS);
        }
        checkPaths(zip);
        try (InputStream in = zip.getInputStream(program)) {
            checkExecutable(in);
        }
        checkVersion();
    }

    /** Fails unless the program inside can run. */
    public static GameCopy open(File ipa) throws IOException {
        if (ipa.isDirectory()) {
            throw new UnusableCopyException(Reason.NOT_IPA);
        }
        ZipFile zip;
        try {
            zip = new ZipFile(ipa);
        } catch (ZipException e) {
            throw new UnusableCopyException(Reason.NOT_IPA);
        }
        try {
            return new GameCopy(zip);
        } catch (IOException | RuntimeException e) {
            zip.close();
            throw e;
        }
    }

    @Override
    public void close() throws IOException {
        zip.close();
    }

    /** Writes a smaller .ipa with only what the game needs. The buyer's Apple account details stay out. */
    public void writeTo(OutputStream out) throws IOException {
        ZipOutputStream copy = new ZipOutputStream(out);
        copy.setLevel(Deflater.NO_COMPRESSION); // the APK around it is compressed
        Enumeration<? extends ZipEntry> entries = zip.entries();
        while (entries.hasMoreElements()) {
            ZipEntry entry = entries.nextElement();
            if (isGameData(entry) || entry.getName().equals(EXECUTABLE)) {
                copy.putNextEntry(new ZipEntry(entry.getName()));
                try (InputStream in = zip.getInputStream(entry)) {
                    copy(in, copy);
                }
                copy.closeEntry();
            }
        }
        copy.finish();
    }

    public void unpack(File bundleDir, File executable) throws IOException {
        Enumeration<? extends ZipEntry> entries = zip.entries();
        while (entries.hasMoreElements()) {
            ZipEntry entry = entries.nextElement();
            if (isGameData(entry)) {
                extract(entry, new File(bundleDir, entry.getName().substring(APP_DIR.length())));
            }
        }
        extract(program, executable);
    }

    /** The largest icon as it is in the file, in Apple's own kind of PNG. Null if there is none. */
    public byte[] icon() throws IOException {
        ZipEntry largest = null;
        Enumeration<? extends ZipEntry> entries = zip.entries();
        while (entries.hasMoreElements()) {
            ZipEntry entry = entries.nextElement();
            boolean isIcon = entry.getName().startsWith(APP_DIR + "AppIcon") && entry.getName().endsWith(".png");
            if (isIcon && entry.getSize() >= 0 && entry.getSize() <= MAX_ICON_SIZE && (largest == null || entry.getSize() > largest.getSize())) {
                largest = entry;
            }
        }
        return largest == null ? null : read(largest);
    }

    private byte[] read(ZipEntry entry) throws IOException {
        byte[] content = new byte[(int) entry.getSize()];
        try (DataInputStream in = new DataInputStream(zip.getInputStream(entry))) {
            in.readFully(content);
        }
        return content;
    }

    private static boolean isGameData(ZipEntry entry) {
        String name = entry.getName();
        return !entry.isDirectory() && name.startsWith(APP_DIR) && !name.equals(EXECUTABLE)
                && NOT_GAME_DATA.stream().noneMatch(dir -> (name + "/").startsWith(APP_DIR + dir));
    }

    /** Paths with "." or ".." in them could reach the saves or leave the game's folder. */
    private static void checkPaths(ZipFile zip) throws IOException {
        Enumeration<? extends ZipEntry> entries = zip.entries();
        while (entries.hasMoreElements()) {
            String name = entries.nextElement().getName();
            for (String part : name.split("/")) {
                if (part.isEmpty() || part.equals(".") || part.equals("..")) {
                    throw new IOException("unsafe path in the file: " + name);
                }
            }
        }
    }

    private void checkVersion() throws IOException {
        ZipEntry entry = zip.getEntry(APP_DIR + "Info.plist");
        if (entry == null || entry.getSize() < 0 || entry.getSize() > MAX_PLIST_SIZE) {
            return;
        }
        String version = InfoPlist.text(read(entry), "CFBundleShortVersionString");
        if (version != null && !version.equals(VERSION)) {
            throw new UnusableCopyException(Reason.OTHER_VERSION);
        }
    }

    private void extract(ZipEntry entry, File dest) throws IOException {
        File dir = dest.getParentFile();
        if (dir == null || (!dir.isDirectory() && !dir.mkdirs())) {
            throw new IOException("cannot create " + dir);
        }
        try (InputStream in = zip.getInputStream(entry); FileOutputStream out = new FileOutputStream(dest)) {
            copy(in, out);
            out.getFD().sync(); // or a power cut could leave an empty file behind that looks unpacked
        }
    }

    private static void copy(InputStream in, OutputStream out) throws IOException {
        byte[] buffer = new byte[1 << 16];
        int n;
        while ((n = in.read(buffer)) != -1) {
            out.write(buffer, 0, n);
        }
    }

    /** Accepts only an arm64 program whose code is not encrypted. */
    static void checkExecutable(InputStream stream) throws IOException {
        DataInputStream in = new DataInputStream(stream);
        try {
            ByteBuffer header = read(in, MACHO_HEADER_SIZE);
            if (header.getInt(0) != MACHO_MAGIC_64 || header.getInt(4) != CPU_TYPE_ARM64) {
                throw new UnusableCopyException(Reason.NOT_ARM64);
            }
            int count = header.getInt(16);
            int size = header.getInt(20);
            if (size < 0 || size > MAX_COMMANDS_SIZE) {
                throw new IOException("damaged program header");
            }
            ByteBuffer commands = read(in, size);
            int offset = 0;
            for (int i = 0; i < count && offset + 20 <= size; i++) {
                int length = commands.getInt(offset + 4);
                if (commands.getInt(offset) == LC_ENCRYPTION_INFO_64 && commands.getInt(offset + 16) != 0) {
                    throw new UnusableCopyException(Reason.ENCRYPTED);
                }
                if (length < 8 || length > size - offset) {
                    throw new IOException("damaged program header");
                }
                offset += length;
            }
        } catch (EOFException e) {
            throw new UnusableCopyException(Reason.NOT_ARM64);
        }
    }

    private static ByteBuffer read(DataInputStream in, int size) throws IOException {
        byte[] bytes = new byte[size];
        in.readFully(bytes);
        return ByteBuffer.wrap(bytes).order(ByteOrder.LITTLE_ENDIAN);
    }
}
