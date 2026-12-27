package io.github.wmehanna.twapkloader.cli;

import java.awt.Graphics2D;
import java.awt.RenderingHints;
import java.awt.image.BufferedImage;
import java.io.ByteArrayInputStream;
import java.io.ByteArrayOutputStream;
import java.io.DataOutputStream;
import java.io.IOException;
import java.nio.ByteBuffer;
import java.nio.charset.StandardCharsets;
import java.util.Arrays;
import java.util.zip.CRC32;
import java.util.zip.DataFormatException;
import java.util.zip.Deflater;
import java.util.zip.DeflaterOutputStream;
import java.util.zip.Inflater;

import javax.imageio.ImageIO;

/** Turns the game's iPhone icon into the picture behind the Android icon. */
final class AppIcon {
    /** Android shows the middle 72 of 108 units and cuts them to the phone's icon shape. */
    private static final int SIZE = 432;
    private static final int VISIBLE = SIZE * 72 / 108;

    private static final byte[] SIGNATURE = {(byte) 0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n'};
    private static final int MAX_SIDE = 1024;
    private static final int BYTES_PER_PIXEL = 4;
    private static final int EIGHT_BIT_RGBA = 0x08060000;

    private AppIcon() {
    }

    static byte[] fromIphone(byte[] png) throws IOException {
        if (!Arrays.equals(png, 0, Math.min(png.length, SIGNATURE.length), SIGNATURE, 0, SIGNATURE.length)) {
            throw new IOException("the icon is not a PNG");
        }
        ByteBuffer data = ByteBuffer.wrap(png).position(SIGNATURE.length);
        byte[] header = null;
        boolean apple = false;
        ByteArrayOutputStream pixels = new ByteArrayOutputStream();
        while (data.remaining() >= 12) {
            int length = data.getInt();
            byte[] type = new byte[4];
            data.get(type);
            if (length < 0 || length > data.remaining() - 4) {
                throw new IOException("the icon is damaged");
            }
            byte[] content = new byte[length];
            data.get(content).getInt(); // the checksum
            switch (new String(type, StandardCharsets.US_ASCII)) {
                case "CgBI" -> apple = true;
                case "IHDR" -> header = content;
                case "IDAT" -> pixels.write(content);
                default -> { }
            }
        }
        if (header == null || header.length != 13) {
            throw new IOException("the icon has no header");
        }
        int width = ByteBuffer.wrap(header).getInt(0);
        int height = ByteBuffer.wrap(header).getInt(4);
        if (width < 1 || height < 1 || width > MAX_SIDE || height > MAX_SIDE) {
            throw new IOException("the icon has an unusual size");
        }
        BufferedImage icon = read(apple ? standard(header, pixels.toByteArray(), width, height) : png);
        ByteArrayOutputStream picture = new ByteArrayOutputStream();
        ImageIO.write(spread(icon, apple), "png", picture);
        return picture.toByteArray();
    }

    /** Apple leaves out the zlib header and checksum, which every other PNG reader needs. */
    private static byte[] standard(byte[] header, byte[] pixels, int width, int height) throws IOException {
        if (ByteBuffer.wrap(header).getInt(8) != EIGHT_BIT_RGBA || header[12] != 0) {
            throw new IOException("the icon has an unusual format");
        }
        byte[] rows = new byte[(width * BYTES_PER_PIXEL + 1) * height];
        Inflater inflater = new Inflater(true);
        try {
            inflater.setInput(pixels);
            int done = 0;
            while (done < rows.length) {
                int count = inflater.inflate(rows, done, rows.length - done);
                if (count == 0) {
                    throw new IOException("the icon is damaged");
                }
                done += count;
            }
        } catch (DataFormatException e) {
            throw new IOException("the icon is damaged", e);
        } finally {
            inflater.end();
        }
        ByteArrayOutputStream packed = new ByteArrayOutputStream();
        try (DeflaterOutputStream deflater = new DeflaterOutputStream(packed, new Deflater(), 1 << 13)) {
            deflater.write(rows);
        }
        ByteArrayOutputStream png = new ByteArrayOutputStream();
        png.write(SIGNATURE);
        DataOutputStream out = new DataOutputStream(png);
        writeChunk(out, "IHDR", header);
        writeChunk(out, "IDAT", packed.toByteArray());
        writeChunk(out, "IEND", new byte[0]);
        return png.toByteArray();
    }

    private static void writeChunk(DataOutputStream out, String type, byte[] content) throws IOException {
        byte[] name = type.getBytes(StandardCharsets.US_ASCII);
        CRC32 crc = new CRC32();
        crc.update(name);
        crc.update(content);
        out.writeInt(content.length);
        out.write(name);
        out.write(content);
        out.writeInt((int) crc.getValue());
    }

    private static BufferedImage read(byte[] png) throws IOException {
        BufferedImage image = ImageIO.read(new ByteArrayInputStream(png));
        if (image == null) {
            throw new IOException("the icon can't be read");
        }
        return image;
    }

    /** Fills the visible part with the icon and repeats its edge around it, which shows only when a launcher moves it. */
    private static BufferedImage spread(BufferedImage icon, boolean redAndBlueSwapped) {
        BufferedImage middle = new BufferedImage(VISIBLE, VISIBLE, BufferedImage.TYPE_INT_RGB);
        Graphics2D g = middle.createGraphics();
        g.setRenderingHint(RenderingHints.KEY_INTERPOLATION, RenderingHints.VALUE_INTERPOLATION_BICUBIC);
        g.drawImage(icon, 0, 0, VISIBLE, VISIBLE, null);
        g.dispose();
        BufferedImage picture = new BufferedImage(SIZE, SIZE, BufferedImage.TYPE_INT_RGB);
        for (int y = 0; y < SIZE; y++) {
            for (int x = 0; x < SIZE; x++) {
                int rgb = middle.getRGB(inside(x), inside(y));
                picture.setRGB(x, y, redAndBlueSwapped ? swapRedAndBlue(rgb) : rgb);
            }
        }
        return picture;
    }

    private static int inside(int position) {
        return Math.max(0, Math.min(VISIBLE - 1, position - (SIZE - VISIBLE) / 2));
    }

    private static int swapRedAndBlue(int rgb) {
        return rgb & 0xFF00FF00 | (rgb & 0xFF) << 16 | rgb >> 16 & 0xFF;
    }
}
