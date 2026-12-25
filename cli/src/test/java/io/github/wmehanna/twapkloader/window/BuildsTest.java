package io.github.wmehanna.twapkloader.window;

import static org.junit.Assert.assertArrayEquals;
import static org.junit.Assert.assertEquals;
import static org.junit.Assert.assertFalse;
import static org.junit.Assert.assertTrue;

import io.github.wmehanna.twapkloader.window.BuilderView.Step;

import org.junit.Before;
import org.junit.Rule;
import org.junit.Test;
import org.junit.rules.TemporaryFolder;

import java.awt.EventQueue;
import java.io.File;
import java.io.IOException;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.nio.file.Files;
import java.nio.file.Path;
import java.util.List;
import java.util.concurrent.Callable;
import java.util.concurrent.FutureTask;
import java.util.zip.ZipEntry;
import java.util.zip.ZipOutputStream;

/** Drops real files on a window without a screen. */
public class BuildsTest {
    private static final int PATIENCE_MS = 20_000;

    @Rule
    public final TemporaryFolder folder = new TemporaryFolder();

    private Path root;
    private Builds builds;

    @Before
    public void setUp() throws Exception {
        root = folder.getRoot().toPath();
        builds = onScreen(() -> new Builds(root.resolve("home/signing-key.p12"), () -> { }));
    }

    @Test
    public void theAppAppearsNextToTheDroppedFile() throws Exception {
        assertEquals(Step.DONE, drop(game("Tiny Wings.ipa")));
        assertTrue(Files.size(root.resolve("tiny-wings.apk")) > 0);
    }

    @Test
    public void aCopyWithTheNameOfTheAppIsNotReplaced() throws Exception {
        File copy = game("tiny-wings.apk");
        byte[] before = Files.readAllBytes(copy.toPath());

        assertEquals(Step.DONE, drop(copy));

        assertArrayEquals(before, Files.readAllBytes(copy.toPath()));
        assertTrue(Files.exists(root.resolve("tiny-wings-android.apk")));
    }

    @Test
    public void whateverIsDroppedTheWindowNeverGetsStuck() throws Exception {
        File text = Files.writeString(root.resolve("notes.txt"), "hello").toFile();
        File top = root.getRoot().toFile();
        for (File file : List.of(text, folder.newFolder(), top, new File(root.toFile(), "gone.ipa"), new File("a\0b"))) {
            assertEquals(file.toString(), Step.REFUSED, drop(file));
        }
        assertFalse(Files.exists(root.resolve("home")));
    }

    @Test
    public void aFileThatLeavesTheWindowChangesNothing() throws Exception {
        drop(new File(root.toFile(), "gone.ipa"));
        onScreen(() -> builds.hold());
        onScreen(() -> {
            builds.letGo();
            return null;
        });

        assertEquals(Step.REFUSED, builds.view().step());
    }

    @Test
    public void aFinishedWindowTakesNoFile() throws Exception {
        drop(game("Tiny Wings.ipa"));

        assertFalse(onScreen(() -> builds.hold()));
        assertEquals(Step.DONE, builds.view().step());
    }

    @Test
    public void evenAnErrorOfJavaIsShown() {
        builds.view().showRefused(Refusal.of(new IllegalStateException("")));
        assertTrue(builds.view().mainKey().getAccessibleContext().getAccessibleDescription().contains("IllegalState"));
        assertEquals("Java heap space", Refusal.of(new OutOfMemoryError("Java heap space")).detail());
    }

    /** Returns the step after the build. */
    private Step drop(File file) throws Exception {
        onScreen(() -> {
            builds.view().show(Step.EMPTY);
            builds.hold();
            builds.drop(List.of(file));
            return null;
        });
        long end = System.currentTimeMillis() + PATIENCE_MS;
        while (System.currentTimeMillis() < end) {
            Step step = onScreen(() -> builds.view().step());
            if (step != Step.BUILDING) {
                return step;
            }
            Thread.sleep(20);
        }
        return Step.BUILDING;
    }

    private static <T> T onScreen(Callable<T> action) throws Exception {
        FutureTask<T> task = new FutureTask<>(action);
        EventQueue.invokeAndWait(task);
        return task.get();
    }

    /** Just enough of a program to be accepted: an arm64 Mach-O header without encryption. */
    private File game(String name) throws IOException {
        ByteBuffer program = ByteBuffer.allocate(56).order(ByteOrder.LITTLE_ENDIAN);
        for (int word : new int[] {0xFEEDFACF, 0x0100000C, 0, 2, 1, 24, 0, 0, 0x2C, 24, 0, 100, 0, 0}) {
            program.putInt(word);
        }
        Path file = root.resolve(name);
        try (ZipOutputStream zip = new ZipOutputStream(Files.newOutputStream(file))) {
            zip.putNextEntry(new ZipEntry("Payload/Tiny Wings.app/Tiny Wings"));
            zip.write(program.array());
            zip.closeEntry();
        }
        return file.toFile();
    }
}
