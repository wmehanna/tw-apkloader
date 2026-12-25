package io.github.wmehanna.twapkloader.window;

import java.awt.BasicStroke;
import java.awt.Color;
import java.awt.Graphics2D;
import java.awt.GradientPaint;
import java.awt.LinearGradientPaint;
import java.awt.RadialGradientPaint;
import java.awt.Shape;
import java.awt.geom.AffineTransform;
import java.awt.geom.Ellipse2D;
import java.awt.geom.Path2D;
import java.awt.geom.Rectangle2D;
import java.awt.geom.RoundRectangle2D;

/** The picture in the window: a tile marked .apk with a slot, and the player's .ipa page. 300 x 400. */
final class Drawing {
    private static final double CENTER = 150;
    private static final double PAGE_CENTER = 94;
    private static final double TILE_TOP = 148;
    private static final double TILE_SIZE = 236;
    private static final double SLOT_MIDDLE = 205.5;
    /** How far the page has to go down to disappear, and how it speeds up on the way. */
    private static final double SINK_DEPTH = 195;
    private static final double SINK_CURVE = 1.78;

    private static final Shape TILE = rounded(32, TILE_TOP, TILE_SIZE, TILE_SIZE, 58);
    private static final Shape TILE_INSIDE = rounded(33.7, 149.7, 232.6, 232.6, 56.3);
    private static final Shape SLOT = rounded(64, 199, 172, 13, 6.5);
    private static final Shape SLOT_HALO = rounded(52, 191, 196, 29, 14.5);
    private static final Shape PAGE = page();
    private static final Path2D FOLD = fold();
    private static final BasicStroke LINE = line(3.4);
    private static final BasicStroke DASHES = new BasicStroke(3, BasicStroke.CAP_ROUND, BasicStroke.JOIN_ROUND, 10,
            new float[] {7.5f, 7.2f}, 0);

    private final Graphics2D g;
    private final boolean dark;

    Drawing(Graphics2D g, boolean dark) {
        this.g = g;
        this.dark = dark;
    }

    /** The outline of a page shows where the player's own file goes. */
    void empty() {
        tile(Tone.TILE, Tone.SLOT);
        AffineTransform before = move(0, 0, -8);
        fill(PAGE, Tone.TINT);
        stroke(PAGE, DASHES, Tone.INK);
        stroke(FOLD, DASHES, Tone.INK);
        centered(Type.PAGE, ".ipa", 118, Tone.INK);
        g.setTransform(before);
    }

    void held() {
        tile(Tone.TILE, Tone.ACCENT);
        AffineTransform before = move(0, 18, -4);
        castShadow();
        solidPage();
        centered(Type.PAGE, ".ipa", 118, Tone.INK);
        g.setTransform(before);
    }

    /** The tile fills up while the page sinks into the slot. Level goes from 0 to 1. */
    void building(double level) {
        ground();
        fill(TILE, Tone.TILE);
        centered(Type.TILE, ".apk", 330, Tone.INK);
        double surface = TILE_TOP + TILE_SIZE * (1 - level);
        Shape clip = g.getClip();
        g.clip(TILE_INSIDE);
        g.clip(new Rectangle2D.Double(0, surface, 300, 400));
        double bottom = Math.max(surface + 1, TILE_TOP + TILE_SIZE);
        g.setPaint(new LinearGradientPaint(0, (float) surface, 0, (float) bottom, new float[] {0, .46f, 1},
                new Color[] {tone(Tone.FILL_TOP), tone(Tone.FILL_MIDDLE), tone(Tone.FILL_LOW)}));
        g.fill(TILE);
        fill(new Rectangle2D.Double(32, surface, TILE_SIZE, 2.2), Tone.FILL_LINE);
        centered(Type.TILE, ".apk", 330, Tone.ON_ACCENT);
        g.setClip(clip);
        stroke(TILE, LINE, Tone.INK);
        fill(SLOT, Tone.SLOT);
        g.clip(new Rectangle2D.Double(0, -100, 300, 100 + SLOT_MIDDLE));
        AffineTransform before = move(0, SINK_DEPTH * Math.pow(level, SINK_CURVE), 0);
        solidPage();
        centered(Type.PAGE, ".ipa", 112, Tone.INK);
        g.setTransform(before);
        g.setClip(clip);
    }

    void done() {
        tile(Tone.TINT, Tone.SLOT);
        fill(new Ellipse2D.Double(219, 143, 54, 54), Tone.INK);
        Path2D check = new Path2D.Double();
        check.moveTo(234, 171);
        check.lineTo(242.5, 179.5);
        check.lineTo(259, 162);
        stroke(check, line(5.6), Tone.PAPER);
    }

    /** The page comes back out, with a lock when that is the reason and a cross otherwise. */
    void refused(boolean locked) {
        tile(Tone.TILE, Tone.SLOT);
        AffineTransform before = move(38, 4, 13);
        castShadow();
        solidPage();
        if (locked) {
            lock();
        } else {
            cross();
        }
        centered(Type.PAGE_SMALL, ".ipa", 155, Tone.INK);
        g.setTransform(before);
    }

    private void tile(Tone face, Tone slot) {
        ground();
        fill(TILE, face);
        if (face == Tone.TILE) {
            g.setPaint(new GradientPaint(0, 266, new Color(0, true), 0, 382.3f, tone(Tone.TILE_SHADE)));
            g.fill(TILE_INSIDE);
        }
        stroke(TILE, LINE, Tone.INK);
        if (slot == Tone.ACCENT) {
            fill(SLOT_HALO, Tone.ACCENT_HALO);
        }
        fill(SLOT, slot);
        centered(Type.TILE, ".apk", 330, Tone.INK);
    }

    private void ground() {
        AffineTransform before = g.getTransform();
        g.translate(CENTER, 390);
        g.scale(118, 11);
        g.setPaint(new RadialGradientPaint(0, 0, 1, new float[] {0, .6f, 1},
                new Color[] {tone(Tone.GROUND), tone(Tone.GROUND_MIDDLE), new Color(0, true)}));
        g.fill(new Ellipse2D.Double(-1, -1, 2, 2));
        g.setTransform(before);
    }

    private void castShadow() {
        AffineTransform before = g.getTransform();
        g.translate(7, 9);
        fill(PAGE, Tone.PAGE_CAST);
        g.setTransform(before);
    }

    private void solidPage() {
        fill(PAGE, Tone.TINT);
        stroke(PAGE, LINE, Tone.INK);
        Path2D ear = new Path2D.Double(FOLD);
        ear.closePath();
        fill(ear, Tone.EAR);
        stroke(ear, LINE, Tone.INK);
    }

    private void lock() {
        Path2D shackle = new Path2D.Double();
        shackle.moveTo(136.5, 86);
        shackle.lineTo(136.5, 75.5);
        shackle.append(new java.awt.geom.Arc2D.Double(136.5, 62, 27, 27, 180, -180, java.awt.geom.Arc2D.OPEN), true);
        shackle.lineTo(163.5, 86);
        stroke(shackle, line(5.4), Tone.INK);
        fill(rounded(126, 84, 48, 37, 10), Tone.INK);
        Path2D keyhole = new Path2D.Double();
        keyhole.moveTo(150, 99);
        keyhole.lineTo(150, 107);
        stroke(keyhole, line(4.6), Tone.TINT);
    }

    private void cross() {
        Path2D cross = new Path2D.Double();
        cross.moveTo(134, 76);
        cross.lineTo(166, 108);
        cross.moveTo(166, 76);
        cross.lineTo(134, 108);
        stroke(cross, line(8), Tone.INK);
    }

    /** Returns the old position, to go back to. */
    private AffineTransform move(double dx, double dy, double degrees) {
        AffineTransform before = g.getTransform();
        g.translate(dx, dy);
        g.rotate(Math.toRadians(degrees), CENTER, PAGE_CENTER);
        return before;
    }

    private void centered(Type type, String text, double baseline, Tone tone) {
        g.setPaint(tone(tone));
        type.drawAt(g, text, CENTER - type.width(text) / 2, baseline);
    }

    private void fill(Shape shape, Tone tone) {
        g.setPaint(tone(tone));
        g.fill(shape);
    }

    private void stroke(Shape shape, BasicStroke stroke, Tone tone) {
        g.setPaint(tone(tone));
        g.setStroke(stroke);
        g.draw(shape);
    }

    private Color tone(Tone tone) {
        return tone.in(dark);
    }

    private static BasicStroke line(double width) {
        return new BasicStroke((float) width, BasicStroke.CAP_ROUND, BasicStroke.JOIN_ROUND);
    }

    private static Shape rounded(double x, double y, double width, double height, double radius) {
        return new RoundRectangle2D.Double(x, y, width, height, 2 * radius, 2 * radius);
    }

    private static Shape page() {
        Path2D page = new Path2D.Double();
        page.moveTo(100, 14);
        page.lineTo(182, 14);
        page.lineTo(212, 44);
        page.lineTo(212, 162);
        page.quadTo(212, 174, 200, 174);
        page.lineTo(100, 174);
        page.quadTo(88, 174, 88, 162);
        page.lineTo(88, 26);
        page.quadTo(88, 14, 100, 14);
        page.closePath();
        return page;
    }

    private static Path2D fold() {
        Path2D fold = new Path2D.Double();
        fold.moveTo(182, 14);
        fold.lineTo(182, 34);
        fold.quadTo(182, 44, 192, 44);
        fold.lineTo(212, 44);
        return fold;
    }
}
