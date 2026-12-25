package io.github.wmehanna.twapkloader.window;

import static org.junit.Assert.assertEquals;
import static org.junit.Assert.assertFalse;
import static org.junit.Assert.assertNull;
import static org.junit.Assert.assertTrue;

import io.github.wmehanna.twapkloader.core.UnusableCopyException.Reason;
import io.github.wmehanna.twapkloader.window.BuilderView.Step;

import org.junit.Test;

import java.awt.Color;
import java.awt.Component;
import java.awt.Graphics2D;
import java.awt.image.BufferedImage;
import java.io.File;
import java.io.IOException;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.List;

import javax.swing.JButton;

/** The window without a screen: what each step shows, and in which order the steps come. */
public class WindowTest {
    private static final int COLUMN = 372;
    private static final int MOST_LINES = 3;

    private final List<String> pressed = new ArrayList<>();
    private final BuilderView view = new BuilderView(() -> pressed.add("choose"), () -> pressed.add("show"),
            () -> pressed.add("another"));

    @Test
    public void eachStepHasItsOwnButtons() {
        assertEquals(List.of("Choose the file"), buttons());
        view.show(Step.HELD);
        assertEquals(List.of(), buttons());
        assertNull(view.mainKey());
        view.showBuilding(0.5);
        assertEquals(List.of(), buttons());
        view.showDone("tiny-wings.apk", 36_832_073);
        assertEquals(List.of("Show the file", "Build another"), buttons());
        view.showRefused(Refusal.of(Reason.ENCRYPTED));
        assertEquals(List.of("Choose another file"), buttons());
    }

    @Test
    public void theMainButtonDoesWhatItSays() {
        view.mainKey().doClick(0);
        view.showRefused(Refusal.of(Reason.NOT_IPA));
        view.mainKey().doClick(0);
        view.showDone("tiny-wings.apk", 1);
        view.mainKey().doClick(0);

        assertEquals(List.of("choose", "choose", "show"), pressed);
    }

    @Test
    public void everyRefusalFitsNextToTheDrawing() {
        List<Refusal> refusals = new ArrayList<>();
        Arrays.stream(Reason.values()).map(Refusal::of).forEach(refusals::add);
        refusals.add(Refusal.of(new IOException("/a/very long/path to a file/with a name: No space left on device")));
        for (Refusal refusal : refusals) {
            for (String line : refusal.headline()) {
                assertTrue(line, Type.HEADLINE_LONG.width(line) <= COLUMN);
            }
            int lines = Type.BODY.wrap(refusal.detail(), COLUMN).size();
            assertTrue(refusal.detail() + ": " + lines, lines <= MOST_LINES);
        }
    }

    @Test
    public void onlyALockedCopyShowsTheLock() {
        for (Reason reason : Reason.values()) {
            assertEquals(reason == Reason.ENCRYPTED, Refusal.of(reason).locked());
        }
    }

    @Test
    public void screenReadersGetTheTexts() {
        view.showRefused(Refusal.of(Reason.OTHER_VERSION));

        String spoken = view.mainKey().getAccessibleContext().getAccessibleDescription();
        assertEquals("This is another version Only version 2.5.1 can be used.", spoken);
    }

    @Test
    public void theTileFillsWithTheBuild() {
        view.showBuilding(0.25);
        assertFalse(isBlue(pixelInTile()));
        view.showBuilding(0.75);
        assertTrue(isBlue(pixelInTile()));
    }

    @Test
    public void theTileIsFullOnlyWhenTheAppIsThere() {
        BuildAnimation animation = new BuildAnimation(view);
        animation.advance(60);
        assertTrue("nearly full", isBlue(pixel(490, 235)));
        assertFalse("but still building", isBlue(pixel(490, 211)));
        animation.finish(() -> view.showDone("tiny-wings.apk", 1));
        animation.advance(0.01);
        assertEquals(Step.BUILDING, view.step());
        animation.advance(1);

        assertEquals(Step.DONE, view.step());
    }

    @Test
    public void aRefusedFileDoesNotFlicker() {
        BuildAnimation animation = new BuildAnimation(view);
        animation.stop(() -> view.showRefused(Refusal.of(Reason.NOT_IPA)));
        animation.advance(0.02);
        assertEquals(Step.BUILDING, view.step());
        animation.advance(0.5);

        assertEquals(Step.REFUSED, view.step());
    }

    @Test
    public void fromSeveralFilesTheIpaIsTaken() {
        File ipa = new File("Tiny Wings.IPA");

        assertEquals(ipa, Builds.pick(List.of(new File("notes.txt"), ipa)));
        assertEquals(new File("a.zip"), Builds.pick(List.of(new File("a.zip"), new File("b.txt"))));
    }

    private List<String> buttons() {
        return Arrays.stream(view.getComponents()).filter(Component::isVisible)
                .map(button -> ((JButton) button).getText()).toList();
    }

    private Color pixelInTile() {
        return pixel(BuilderView.WIDTH - 260, 340);
    }

    private Color pixel(int x, int y) {
        BufferedImage image = new BufferedImage(BuilderView.WIDTH, BuilderView.HEIGHT, BufferedImage.TYPE_INT_RGB);
        Graphics2D g = image.createGraphics();
        view.setSize(BuilderView.WIDTH, BuilderView.HEIGHT);
        view.printAll(g);
        g.dispose();
        return new Color(image.getRGB(x, y));
    }

    private static boolean isBlue(Color color) {
        return color.getBlue() > 150 && color.getRed() < 100;
    }
}
