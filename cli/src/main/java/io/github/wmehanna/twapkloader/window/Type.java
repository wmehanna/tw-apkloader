package io.github.wmehanna.twapkloader.window;

import java.awt.Font;
import java.awt.FontFormatException;
import java.awt.Graphics2D;
import java.awt.font.FontRenderContext;
import java.awt.font.LineBreakMeasurer;
import java.awt.font.LineMetrics;
import java.awt.font.TextAttribute;
import java.awt.font.TextLayout;
import java.io.IOException;
import java.io.InputStream;
import java.io.UncheckedIOException;
import java.text.AttributedString;
import java.util.ArrayList;
import java.util.List;
import java.util.Map;

/** The texts of the window: one font family, Bricolage Grotesque, in the four cuts that the window needs. */
enum Type {
    HEADLINE("display", 68, 1.0, -0.018),
    HEADLINE_LONG("display", 52, 1.02, -0.018),
    HEADLINE_HUGE("display", 124, 0.9, -0.03),
    TILE("display", 58, 1.0, -0.02),
    PAGE("display", 30, 1.0, -0.01),
    PAGE_SMALL("display", 23, 1.0, -0.01),
    KEY("key", 19, 1.0, -0.012),
    FILE("key", 17.5, 1.0, -0.008),
    BODY("body", 15.5, 1.42, 0),
    META("meta", 15, 1.0, 0);

    private static final FontRenderContext CONTEXT = new FontRenderContext(null, true, true);

    private final Font font;
    private final double lineHeight;

    Type(String file, double size, double lineHeight, double tracking) {
        this.font = load(file).deriveFont((float) size).deriveFont(Map.of(
                TextAttribute.TRACKING, tracking, TextAttribute.KERNING, TextAttribute.KERNING_ON));
        this.lineHeight = size * lineHeight;
    }

    private static Font load(String file) {
        try (InputStream in = Type.class.getResourceAsStream(file + ".ttf")) {
            return Font.createFont(Font.TRUETYPE_FONT, in);
        } catch (IOException e) {
            throw new UncheckedIOException(e);
        } catch (FontFormatException e) {
            throw new IllegalStateException(e);
        }
    }

    double lineHeight() {
        return lineHeight;
    }

    double width(String text) {
        return new TextLayout(text, fontFor(text), CONTEXT).getAdvance();
    }

    /** Draws one line whose box starts at x and top. */
    void draw(Graphics2D g, String text, double x, double top) {
        LineMetrics metrics = font.getLineMetrics(text, CONTEXT);
        double spare = lineHeight - metrics.getAscent() - metrics.getDescent();
        drawAt(g, text, x, top + spare / 2 + metrics.getAscent());
    }

    void drawAt(Graphics2D g, String text, double x, double baseline) {
        new TextLayout(text, fontFor(text), CONTEXT).draw(g, (float) x, (float) baseline);
    }

    List<String> wrap(String text, double width) {
        AttributedString styled = new AttributedString(text, fontFor(text).getAttributes());
        LineBreakMeasurer measurer = new LineBreakMeasurer(styled.getIterator(), CONTEXT);
        List<String> lines = new ArrayList<>();
        while (measurer.getPosition() < text.length()) {
            int start = measurer.getPosition();
            measurer.nextLayout((float) width);
            lines.add(text.substring(start, measurer.getPosition()).strip());
        }
        return lines;
    }

    /** File names can be in any language, the font of the window covers only the Latin ones. */
    private Font fontFor(String text) {
        return font.canDisplayUpTo(text) < 0 ? font : new Font(Font.DIALOG, Font.PLAIN, 1).deriveFont(font.getSize2D());
    }
}
