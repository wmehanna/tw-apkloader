package io.github.wmehanna.twapkloader.window;

import java.awt.BasicStroke;
import java.awt.Cursor;
import java.awt.Dimension;
import java.awt.GradientPaint;
import java.awt.Graphics;
import java.awt.Graphics2D;
import java.awt.Shape;
import java.awt.event.FocusAdapter;
import java.awt.event.FocusEvent;
import java.awt.geom.Area;
import java.awt.geom.RoundRectangle2D;

import javax.swing.JButton;

/** A raised button that goes down when it is pressed. */
final class Key extends JButton {
    static final int HEIGHT = 58;
    static final int DEPTH = 6;
    /** Room around the button for its shadow. */
    static final int MARGIN = 44;
    private static final int RADIUS = 20;
    private static final int PRESSED_DEPTH = 2;

    private final boolean primary;
    private final int width;
    private boolean dark;
    private boolean reachedByKeyboard;
    private Shadow far;
    private Shadow near;

    Key(String label, boolean primary, int padding) {
        super(label);
        this.primary = primary;
        this.width = (int) Math.round(Type.KEY.width(label)) + 2 * padding;
        setBorderPainted(false);
        setContentAreaFilled(false);
        setFocusPainted(false);
        setOpaque(false);
        setRolloverEnabled(true);
        setCursor(Cursor.getPredefinedCursor(Cursor.HAND_CURSOR));
        setSize(getPreferredSize());
        setDark(false);
        addFocusListener(new FocusAdapter() {
            @Override
            public void focusGained(FocusEvent e) {
                reachedByKeyboard = switch (e.getCause()) {
                    case TRAVERSAL, TRAVERSAL_FORWARD, TRAVERSAL_BACKWARD -> true;
                    default -> false;
                };
                repaint();
            }

            @Override
            public void focusLost(FocusEvent e) {
                reachedByKeyboard = false;
                repaint();
            }
        });
    }

    int capWidth() {
        return width;
    }

    void setDark(boolean dark) {
        this.dark = dark;
        Tone farTone = primary ? Tone.ACCENT_GLOW : Tone.KEY_CAST;
        Tone nearTone = primary ? Tone.ACCENT_GLOW_NEAR : Tone.KEY_CAST_NEAR;
        far = new Shadow(cap(primary ? 6 : 8), primary ? 22 : 20, farTone.in(dark));
        near = new Shadow(cap(0), primary ? 5 : 4, nearTone.in(dark));
        repaint();
    }

    @Override
    public Dimension getPreferredSize() {
        return new Dimension(width + 2 * MARGIN, HEIGHT + 2 * MARGIN);
    }

    @Override
    public boolean contains(int x, int y) {
        return x >= MARGIN && x < MARGIN + width && y >= MARGIN && y < MARGIN + HEIGHT + DEPTH;
    }

    @Override
    protected void paintComponent(Graphics graphics) {
        Graphics2D g = (Graphics2D) graphics.create();
        BuilderView.smooth(g);
        int depth = getModel().isPressed() && getModel().isArmed() ? PRESSED_DEPTH : DEPTH;
        far.paint(g, 0, primary ? 18 : 15);
        near.paint(g, 0, primary ? 3 : 2);
        int down = DEPTH - depth;
        Shape cap = cap(0);
        g.translate(0, DEPTH + 1);
        g.setPaint(tone(primary ? Tone.ACCENT_EDGE : Tone.KEY_EDGE));
        g.fill(cap);
        g.translate(0, -1);
        g.setPaint(tone(primary ? Tone.ACCENT_SKIRT : Tone.KEY_SKIRT));
        g.fill(cap);
        g.fillRect(MARGIN, MARGIN + HEIGHT / 2 - depth, width, depth);
        g.translate(0, down - DEPTH);
        paintFace(g, cap);
        if (reachedByKeyboard) {
            g.setPaint(tone(Tone.INK));
            g.setStroke(new BasicStroke(2.5f));
            g.draw(new RoundRectangle2D.Double(MARGIN - 5, MARGIN - 5, width + 10, HEIGHT + 10,
                    2 * RADIUS + 10, 2 * RADIUS + 10));
        }
        g.dispose();
    }

    private void paintFace(Graphics2D g, Shape cap) {
        boolean hovered = getModel().isRollover();
        Tone low = primary ? Tone.ACCENT : Tone.KEY_LOW;
        Tone top = primary ? Tone.ACCENT_TOP : Tone.KEY;
        g.setPaint(hovered ? tone(top)
                : new GradientPaint(0, MARGIN, tone(top), 0, MARGIN + HEIGHT, tone(low)));
        g.fill(cap);
        Area lip = new Area(cap);
        Area lower = new Area(cap);
        lower.transform(java.awt.geom.AffineTransform.getTranslateInstance(0, 1.5));
        lip.subtract(lower);
        g.setPaint(tone(primary ? Tone.ACCENT_LIP : Tone.KEY_LIP));
        g.fill(lip);
        g.setPaint(tone(primary ? Tone.ON_ACCENT : Tone.INK));
        double left = MARGIN + (width - Type.KEY.width(getText())) / 2;
        Type.KEY.draw(g, getText(), left, MARGIN + (HEIGHT - Type.KEY.lineHeight()) / 2);
    }

    private java.awt.Color tone(Tone tone) {
        return tone.in(dark);
    }

    private Shape cap(int smaller) {
        return new RoundRectangle2D.Double(MARGIN + smaller, MARGIN + smaller, width - 2 * smaller,
                HEIGHT - 2 * smaller, 2 * (RADIUS - smaller), 2 * (RADIUS - smaller));
    }
}
