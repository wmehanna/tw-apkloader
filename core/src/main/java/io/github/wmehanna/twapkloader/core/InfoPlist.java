package io.github.wmehanna.twapkloader.core;

import java.nio.ByteBuffer;
import java.nio.charset.StandardCharsets;
import java.util.regex.Matcher;
import java.util.regex.Pattern;

/** Reads a text value from an app's Info.plist, which is either XML or Apple's binary format. */
final class InfoPlist {
    private static final String BINARY_MAGIC = "bplist00";
    private static final int TRAILER_SIZE = 32;
    private static final int TYPE_INT = 1;
    private static final int TYPE_ASCII = 5;
    private static final int TYPE_DICT = 13;
    private static final int LONG_COUNT = 15;

    private final ByteBuffer data;
    private final int offsetSize;
    private final int refSize;
    private final int offsetTable;

    private InfoPlist(ByteBuffer data) {
        this.data = data;
        int trailer = data.limit() - TRAILER_SIZE;
        offsetSize = data.get(trailer + 6);
        refSize = data.get(trailer + 7);
        offsetTable = (int) data.getLong(trailer + 24);
        if (offsetSize < 1 || refSize < 1) {
            throw new IllegalArgumentException("damaged trailer");
        }
    }

    /** Null when the value is missing or the file is damaged. */
    static String text(byte[] plist, String key) {
        if (!new String(plist, StandardCharsets.ISO_8859_1).startsWith(BINARY_MAGIC)) {
            Matcher xml = Pattern.compile("<key>" + Pattern.quote(key) + "</key>\\s*<string>([^<]*)</string>")
                    .matcher(new String(plist, StandardCharsets.UTF_8));
            return xml.find() ? xml.group(1) : null;
        }
        try {
            return new InfoPlist(ByteBuffer.wrap(plist)).find(key);
        } catch (RuntimeException e) { // an offset that leads nowhere
            return null;
        }
    }

    private String find(String key) {
        int dict = objectAt((int) data.getLong(data.limit() - TRAILER_SIZE + 16));
        if (type(dict) != TYPE_DICT) {
            return null;
        }
        int count = count(dict);
        int keys = contents(dict);
        for (int i = 0; i < count; i++) {
            if (key.equals(string(objectAt(number(keys + i * refSize, refSize))))) {
                return string(objectAt(number(keys + (count + i) * refSize, refSize)));
            }
        }
        return null;
    }

    private int objectAt(int index) {
        return number(offsetTable + index * offsetSize, offsetSize);
    }

    private int type(int at) {
        return (data.get(at) & 0xF0) >> 4;
    }

    private int count(int at) {
        int count = data.get(at) & 0x0F;
        return count == LONG_COUNT ? number(at + 2, longCountSize(at)) : count;
    }

    private int contents(int at) {
        return (data.get(at) & 0x0F) == LONG_COUNT ? at + 2 + longCountSize(at) : at + 1;
    }

    private int longCountSize(int at) {
        if (type(at + 1) != TYPE_INT) {
            throw new IllegalArgumentException("not a count");
        }
        return 1 << (data.get(at + 1) & 0x0F);
    }

    private String string(int at) {
        if (type(at) != TYPE_ASCII) {
            return null;
        }
        return new String(data.array(), contents(at), count(at), StandardCharsets.US_ASCII);
    }

    private int number(int at, int size) {
        int value = 0;
        for (int i = 0; i < size; i++) {
            value = value << 8 | data.get(at + i) & 0xFF;
        }
        return value;
    }
}
