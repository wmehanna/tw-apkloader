package io.github.wmehanna.twapkloader.window;

import java.awt.BasicStroke;
import java.awt.Dimension;
import java.awt.Graphics;
import java.awt.Graphics2D;
import java.awt.RadialGradientPaint;
import java.awt.RenderingHints;
import java.awt.Shape;
import java.awt.geom.AffineTransform;
import java.awt.geom.Area;
import java.awt.geom.Path2D;
import java.awt.geom.Rectangle2D;
import java.awt.geom.RoundRectangle2D;
import java.util.ArrayList;
import java.util.List;
import java.util.Locale;

import javax.swing.JPanel;

/** Everything inside the window. It always shows exactly one step. */
final class BuilderView extends JPanel {
    enum Step { EMPTY, HELD, BUILDING, DONE, REFUSED }

    static final int WIDTH = 760;
    static final int HEIGHT = 520;
    private static final int LEFT = 58;
    private static final int COLUMN = 372;
    private static final int WELL_HEIGHT = 58;
    private static final int GAP = 22;
    private static final int BIG_GAP = 30;
    private static final int KEY_GAP = 12;
    private static final double BYTES_PER_MB = 1e6;

    private final Key choose = new Key("Choose the file", true, 28);
    private final Key chooseAnother = new Key("Choose another file", true, 28);
    private final Key show = new Key("Show the file", true, 22);
    private final Key another = new Key("Build another", false, 22);
    private final List<Key> keys = List.of(choose, chooseAnother, show, another);

    private Step step = Step.EMPTY;
    private boolean dark;
    private double level;
    private Refusal refusal;
    private String fileName = "";
    private String fileSize = "";

    BuilderView(Runnable onChoose, Runnable onShow, Runnable onAnother) {
        setLayout(null);
        setPreferredSize(new Dimension(WIDTH, HEIGHT));
        choose.addActionListener(e -> onChoose.run());
        chooseAnother.addActionListener(e -> onChoose.run());
        show.addActionListener(e -> onShow.run());
        another.addActionListener(e -> onAnother.run());
        keys.forEach(this::add);
        arrange();
    }

    Step step() {
        return step;
    }

    void show(Step next) {
        step = next;
        arrange();
        repaint();
    }

    void showBuilding(double newLevel) {
        level = newLevel;
        if (step == Step.BUILDING) {
            repaint();
        } else {
            show(Step.BUILDING);
        }
    }

    void showDone(String name, long bytes) {
        fileName = name;
        fileSize = String.format(Locale.ROOT, "%d MB", Math.max(1, Math.round(bytes / BYTES_PER_MB)));
        show(Step.DONE);
    }

    void showRefused(Refusal reason) {
        refusal = reason;
        show(Step.REFUSED);
    }

    void setDark(boolean dark) {
        this.dark = dark;
        keys.forEach(key -> key.setDark(dark));
        repaint();
    }

    /** The one button to go on with, or null. */
    Key mainKey() {
        return switch (step) {
            case EMPTY -> choose;
            case REFUSED -> chooseAnother;
            case DONE -> show;
            case HELD, BUILDING -> null;
        };
    }

    private Type headlineType() {
        return switch (step) {
            case HELD -> Type.HEADLINE_HUGE;
            case REFUSED -> Type.HEADLINE_LONG;
            default -> Type.HEADLINE;
        };
    }

    private List<String> headline() {
        return switch (step) {
            case EMPTY -> List.of("Drop your", "Tiny Wings", "file here");
            case HELD -> List.of("Let go");
            case BUILDING -> List.of("Building", "your app");
            case DONE -> List.of("Your app", "is ready");
            case REFUSED -> refusal.headline();
        };
    }

    private List<String> details() {
        return switch (step) {
            case EMPTY -> List.of("The game is not included.", "You need your own .ipa file.");
            case HELD, BUILDING -> List.of();
            case DONE -> List.of("Copy it to your phone and open it there.", "Keep it to yourself: it contains your game.");
            case REFUSED -> Type.BODY.wrap(refusal.detail(), COLUMN);
        };
    }

    private double headlineHeight() {
        return headline().size() * headlineType().lineHeight();
    }

    private double detailsHeight() {
        return details().size() * Type.BODY.lineHeight();
    }

    /** The column is centred from top to bottom, like in the design. */
    private double top() {
        double keyHeight = Key.HEIGHT + Key.DEPTH;
        double height = headlineHeight() + switch (step) {
            case EMPTY -> BIG_GAP + keyHeight + GAP + detailsHeight();
            case DONE -> GAP + WELL_HEIGHT + GAP + keyHeight + GAP + detailsHeight();
            case REFUSED -> GAP - 6 + detailsHeight() + BIG_GAP + keyHeight;
            case HELD, BUILDING -> 0;
        };
        return (HEIGHT - height) / 2;
    }

    private double keyTop() {
        return top() + headlineHeight() + switch (step) {
            case DONE -> GAP + WELL_HEIGHT + GAP;
            case REFUSED -> GAP - 6 + detailsHeight() + BIG_GAP;
            default -> BIG_GAP;
        };
    }

    private double detailsTop() {
        return step == Step.REFUSED ? top() + headlineHeight() + GAP - 6
                : keyTop() + Key.HEIGHT + Key.DEPTH + GAP;
    }

    private void arrange() {
        List<Key> shown = switch (step) {
            case EMPTY -> List.of(choose);
            case REFUSED -> List.of(chooseAnother);
            case DONE -> List.of(show, another);
            case HELD, BUILDING -> List.of();
        };
        int x = LEFT;
        for (Key key : keys) {
            key.setVisible(shown.contains(key));
            if (key.isVisible()) {
                key.setLocation(x - Key.MARGIN, (int) Math.round(keyTop()) - Key.MARGIN);
                x += key.capWidth() + KEY_GAP;
            }
        }
        // The texts are painted, so a screen reader gets them from here.
        List<String> texts = new ArrayList<>(headline());
        texts.addAll(details());
        String spoken = String.join(" ", texts);
        getAccessibleContext().setAccessibleName(spoken);
        shown.forEach(key -> key.getAccessibleContext().setAccessibleDescription(spoken));
        focusMainKey();
    }

    /** Enter presses the main button, wherever the focus is. */
    private void focusMainKey() {
        if (getRootPane() != null) {
            getRootPane().setDefaultButton(mainKey());
        }
        if (mainKey() != null) {
            mainKey().requestFocusInWindow();
        }
    }

    @Override
    public void addNotify() {
        super.addNotify();
        focusMainKey();
    }

    /** The shadows of the two buttons overlap. */
    @Override
    public boolean isOptimizedDrawingEnabled() {
        return false;
    }

    static void smooth(Graphics2D g) {
        g.setRenderingHint(RenderingHints.KEY_ANTIALIASING, RenderingHints.VALUE_ANTIALIAS_ON);
        g.setRenderingHint(RenderingHints.KEY_TEXT_ANTIALIASING, RenderingHints.VALUE_TEXT_ANTIALIAS_ON);
        g.setRenderingHint(RenderingHints.KEY_FRACTIONALMETRICS, RenderingHints.VALUE_FRACTIONALMETRICS_ON);
        g.setRenderingHint(RenderingHints.KEY_STROKE_CONTROL, RenderingHints.VALUE_STROKE_PURE);
        g.setRenderingHint(RenderingHints.KEY_INTERPOLATION, RenderingHints.VALUE_INTERPOLATION_BILINEAR);
    }

    @Override
    protected void paintComponent(Graphics graphics) {
        Graphics2D g = (Graphics2D) graphics.create();
        smooth(g);
        paintPaper(g);
        paintFrame(g);
        paintTexts(g);
        if (step == Step.DONE) {
            paintWell(g, top() + headlineHeight() + GAP);
        }
        g.translate(WIDTH - 40 - 300, HEIGHT / 2 - 204);
        paintDrawing(new Drawing(g, dark));
        g.dispose();
    }

    private void paintDrawing(Drawing drawing) {
        switch (step) {
            case EMPTY -> drawing.empty();
            case HELD -> drawing.held();
            case BUILDING -> drawing.building(level);
            case DONE -> drawing.done();
            case REFUSED -> drawing.refused(refusal.locked());
        }
    }

    private void paintPaper(Graphics2D g) {
        g.setPaint(Tone.PAPER.in(dark));
        g.fillRect(0, 0, getWidth(), getHeight());
        java.awt.Color light = Tone.PAPER_LIGHT.in(dark);
        java.awt.Color none = new java.awt.Color(light.getRed(), light.getGreen(), light.getBlue(), 0);
        AffineTransform before = g.getTransform();
        g.translate(WIDTH * .75, HEIGHT / 2.0);
        g.scale(360, 330);
        g.setPaint(new RadialGradientPaint(0, 0, 1, new float[] {0, 1}, new java.awt.Color[] {light, none}));
        g.fill(new Rectangle2D.Double(-1, -1, 2, 2));
        g.setTransform(before);
    }

    /** Dashed where a file can be dropped, a solid line while one is held over the window. */
    private void paintFrame(Graphics2D g) {
        Shape frame = new RoundRectangle2D.Double(15, 15, WIDTH - 30, HEIGHT - 30, 44, 44);
        if (step == Step.HELD) {
            g.setPaint(Tone.ACCENT_WASH.in(dark));
            g.fill(frame);
            g.setPaint(Tone.ACCENT.in(dark));
            g.setStroke(new BasicStroke(3));
            g.draw(frame);
        } else if (step == Step.EMPTY || step == Step.REFUSED) {
            g.setPaint(Tone.DASH.in(dark));
            g.setStroke(new BasicStroke(2, BasicStroke.CAP_ROUND, BasicStroke.JOIN_ROUND, 10,
                    new float[] {5.2f, 9.814f}, 0));
            g.draw(frame);
        }
    }

    private void paintTexts(Graphics2D g) {
        g.setPaint(Tone.INK.in(dark));
        paintLines(g, headline(), headlineType(), top());
        g.setPaint(Tone.INK_SOFT.in(dark));
        paintLines(g, details(), Type.BODY, detailsTop());
    }

    private static void paintLines(Graphics2D g, List<String> lines, Type type, double top) {
        double y = top;
        for (String line : lines) {
            type.draw(g, line, LEFT, y);
            y += type.lineHeight();
        }
    }

    /** A sunk field: something to read, not to press. */
    private void paintWell(Graphics2D g, double top) {
        Shape well = new RoundRectangle2D.Double(LEFT, top, COLUMN, WELL_HEIGHT, 34, 34);
        AffineTransform before = g.getTransform();
        g.translate(0, 1.5);
        g.setPaint(Tone.WELL_LIP.in(dark));
        g.fill(well);
        g.setTransform(before);
        g.setPaint(Tone.WELL.in(dark));
        g.fill(well);
        Area around = new Area(new Rectangle2D.Double(LEFT - 10, top - 10, COLUMN + 20, WELL_HEIGHT + 20));
        around.subtract(new Area(well));
        Shape clip = g.getClip();
        g.clip(well);
        new Shadow(around, 4, Tone.WELL_SHADE.in(dark)).paint(g, 0, 2);
        g.setPaint(Tone.WELL_RIM.in(dark));
        g.setStroke(new BasicStroke(2));
        g.draw(well);
        g.setClip(clip);
        double middle = top + WELL_HEIGHT / 2.0;
        g.setPaint(Tone.INK.in(dark));
        Type.FILE.draw(g, fileName, LEFT + 46, middle - Type.FILE.lineHeight() / 2);
        paintFileIcon(g, LEFT + 15, middle - 12);
        g.setPaint(Tone.INK_SOFT.in(dark));
        Type.META.draw(g, fileSize, LEFT + COLUMN - 18 - Type.META.width(fileSize), middle - Type.META.lineHeight() / 2);
    }

    private static void paintFileIcon(Graphics2D g, double x, double y) {
        Path2D icon = new Path2D.Double();
        icon.moveTo(4, 2);
        icon.lineTo(12, 2);
        icon.lineTo(17, 7);
        icon.lineTo(17, 20);
        icon.quadTo(17, 22, 15, 22);
        icon.lineTo(4, 22);
        icon.quadTo(2, 22, 2, 20);
        icon.lineTo(2, 4);
        icon.quadTo(2, 2, 4, 2);
        icon.moveTo(12, 2);
        icon.lineTo(12, 5);
        icon.quadTo(12, 7, 14, 7);
        icon.lineTo(17, 7);
        icon.transform(AffineTransform.getTranslateInstance(x, y));
        g.setStroke(new BasicStroke(2, BasicStroke.CAP_ROUND, BasicStroke.JOIN_ROUND));
        g.draw(icon);
    }
}
