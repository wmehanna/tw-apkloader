import java.awt.Dimension;
import java.awt.EventQueue;
import java.awt.Rectangle;
import java.awt.Robot;
import java.awt.Toolkit;
import java.awt.datatransfer.DataFlavor;
import java.awt.datatransfer.Transferable;
import java.awt.dnd.DnDConstants;
import java.awt.dnd.DragSource;
import java.awt.event.InputEvent;
import java.io.File;
import java.io.IOException;
import java.util.List;

import javax.imageio.ImageIO;
import javax.swing.JFrame;
import javax.swing.JLabel;

/** Drags a file into the open tw-apkloader window with the real mouse. Needs a screen that nobody uses. */
public final class DropFile {
    private static final int STEPS = 40;

    private record FileList(List<File> files) implements Transferable {
        @Override
        public DataFlavor[] getTransferDataFlavors() {
            return new DataFlavor[] {DataFlavor.javaFileListFlavor};
        }

        @Override
        public boolean isDataFlavorSupported(DataFlavor flavor) {
            return flavor.equals(DataFlavor.javaFileListFlavor);
        }

        @Override
        public Object getTransferData(DataFlavor flavor) {
            return files;
        }
    }

    public static void main(String[] args) throws Exception {
        File file = new File(args[0]).getCanonicalFile();
        File pictures = new File(args[1]);
        File app = new File(file.getParentFile(), "tiny-wings.apk");
        pictures.mkdirs();
        Dimension screen = Toolkit.getDefaultToolkit().getScreenSize();
        Robot robot = new Robot();
        robot.setAutoDelay(25);
        picture(robot, pictures, "1-start");
        EventQueue.invokeAndWait(() -> showSource(file));
        robot.delay(1500);
        robot.mouseMove(50, 60);
        robot.mousePress(InputEvent.BUTTON1_DOWN_MASK);
        for (int i = 1; i <= STEPS; i++) {
            robot.mouseMove(50 + (screen.width / 2 - 50) * i / STEPS, 60 + (screen.height / 2 - 60) * i / STEPS);
        }
        robot.delay(1000);
        picture(robot, pictures, "2-held");
        robot.mouseRelease(InputEvent.BUTTON1_DOWN_MASK);
        robot.delay(700);
        picture(robot, pictures, "3-building");
        for (int i = 0; i < 20 && !app.exists(); i++) {
            robot.delay(500);
        }
        robot.delay(2000);
        picture(robot, pictures, "4-done");
        // "Show the file", seen from the middle of the screen, where the window opens.
        robot.mouseMove(screen.width / 2 - 247, screen.height / 2 + 95);
        robot.mousePress(InputEvent.BUTTON1_DOWN_MASK);
        robot.mouseRelease(InputEvent.BUTTON1_DOWN_MASK);
        robot.delay(4000);
        picture(robot, pictures, "5-folder");
        System.out.println(app.exists() ? "The app is there: " + app.length() + " bytes" : "There is no app");
        System.exit(app.exists() ? 0 : 1);
    }

    private static void showSource(File file) {
        JFrame frame = new JFrame();
        frame.setUndecorated(true);
        frame.setAlwaysOnTop(true);
        frame.add(new JLabel(file.getName()));
        frame.setBounds(0, 30, 110, 60);
        DragSource.getDefaultDragSource().createDefaultDragGestureRecognizer(frame.getContentPane().getComponent(0),
                DnDConstants.ACTION_COPY, event -> event.startDrag(null, new FileList(List.of(file))));
        frame.setVisible(true);
    }

    private static void picture(Robot robot, File folder, String name) throws IOException {
        Dimension screen = Toolkit.getDefaultToolkit().getScreenSize();
        ImageIO.write(robot.createScreenCapture(new Rectangle(screen)), "png", new File(folder, name + ".png"));
    }
}
