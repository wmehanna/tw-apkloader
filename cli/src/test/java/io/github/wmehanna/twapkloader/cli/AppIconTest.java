package io.github.wmehanna.twapkloader.cli;

import static org.junit.Assert.assertEquals;
import static org.junit.Assert.assertThrows;

import org.junit.Test;

import java.awt.image.BufferedImage;
import java.io.ByteArrayInputStream;
import java.io.ByteArrayOutputStream;
import java.io.DataOutputStream;
import java.io.IOException;
import java.nio.charset.StandardCharsets;
import java.util.Arrays;
import java.util.zip.Deflater;
import java.util.zip.DeflaterOutputStream;

import javax.imageio.ImageIO;

/** Uses made-up icons, red on the left and blue on the right. */
public class AppIconTest {
    private static final int RED = 0xFFFF0000;
    private static final int BLUE = 0xFF0000FF;
    private static final int SIDE = 8;

    @Test
    public void readsApplesKindOfPng() throws IOException {
        assertRedAndBlue(AppIcon.fromIphone(appleIcon(SIDE)));
    }

    @Test
    public void readsAnOrdinaryPng() throws IOException {
        BufferedImage icon = new BufferedImage(SIDE, SIDE, BufferedImage.TYPE_INT_RGB);
        for (int i = 0; i < SIDE * SIDE; i++) {
            icon.setRGB(i % SIDE, i / SIDE, i % SIDE < SIDE / 2 ? RED : BLUE);
        }
        ByteArrayOutputStream png = new ByteArrayOutputStream();
        ImageIO.write(icon, "png", png);

        assertRedAndBlue(AppIcon.fromIphone(png.toByteArray()));
    }

    @Test
    public void refusesDamagedIcons() throws IOException {
        byte[] icon = appleIcon(SIDE);
        assertThrows(IOException.class, () -> AppIcon.fromIphone(new byte[0]));
        assertThrows(IOException.class, () -> AppIcon.fromIphone("not a picture".getBytes(StandardCharsets.UTF_8)));
        for (int length = 0; length < icon.length - 12; length++) { // the last 12 bytes only mark the end
            byte[] cut = Arrays.copyOf(icon, length);
            assertThrows("cut at " + length, IOException.class, () -> AppIcon.fromIphone(cut));
        }
        assertThrows(IOException.class, () -> AppIcon.fromIphone(appleIcon(100_000, new byte[0])));
    }

    private static void assertRedAndBlue(byte[] png) throws IOException {
        BufferedImage picture = ImageIO.read(new ByteArrayInputStream(png));
        assertEquals(432, picture.getWidth());
        assertEquals(432, picture.getHeight());
        assertEquals("the edge goes on outside", RED, picture.getRGB(0, 0));
        assertEquals(RED, picture.getRGB(100, 216));
        assertEquals(BLUE, picture.getRGB(330, 216));
        assertEquals(BLUE, picture.getRGB(431, 431));
    }

    /** Blue comes before red in Apple's files, and the compressed pixels have no zlib header. */
    static byte[] appleIcon(int side) throws IOException {
        byte[] rows = new byte[(side * 4 + 1) * side];
        for (int y = 0; y < side; y++) {
            for (int x = 0; x < side; x++) {
                int at = y * (side * 4 + 1) + 1 + x * 4;
                rows[x < side / 2 ? at + 2 : at] = (byte) 0xFF;
                rows[at + 3] = (byte) 0xFF;
            }
        }
        ByteArrayOutputStream packed = new ByteArrayOutputStream();
        try (DeflaterOutputStream out = new DeflaterOutputStream(packed, new Deflater(Deflater.BEST_COMPRESSION, true))) {
            out.write(rows);
        }
        return appleIcon(side, packed.toByteArray());
    }

    private static byte[] appleIcon(int side, byte[] pixels) throws IOException {
        ByteArrayOutputStream png = new ByteArrayOutputStream();
        DataOutputStream out = new DataOutputStream(png);
        out.write(new byte[] {(byte) 0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n'});
        chunk(out, "CgBI", new byte[4]);
        ByteArrayOutputStream header = new ByteArrayOutputStream();
        DataOutputStream size = new DataOutputStream(header);
        size.writeInt(side);
        size.writeInt(side);
        size.write(new byte[] {8, 6, 0, 0, 0});
        chunk(out, "IHDR", header.toByteArray());
        // In two parts, like in the game.
        chunk(out, "IDAT", Arrays.copyOfRange(pixels, 0, pixels.length / 2));
        chunk(out, "IDAT", Arrays.copyOfRange(pixels, pixels.length / 2, pixels.length));
        chunk(out, "IEND", new byte[0]);
        return png.toByteArray();
    }

    private static void chunk(DataOutputStream out, String type, byte[] content) throws IOException {
        out.writeInt(content.length);
        out.writeBytes(type);
        out.write(content);
        out.writeInt(0); // Apple's checksum is not used
    }
}
