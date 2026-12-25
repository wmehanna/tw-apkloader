package io.github.wmehanna.twapkloader.window;

import io.github.wmehanna.twapkloader.window.BuilderView.Step;

import java.awt.EventQueue;
import java.awt.FileDialog;
import java.awt.datatransfer.DataFlavor;
import java.awt.datatransfer.UnsupportedFlavorException;
import java.awt.dnd.DnDConstants;
import java.awt.dnd.DropTarget;
import java.awt.dnd.DropTargetAdapter;
import java.awt.dnd.DropTargetDragEvent;
import java.awt.dnd.DropTargetDropEvent;
import java.awt.dnd.DropTargetEvent;
import java.awt.event.WindowAdapter;
import java.awt.event.WindowEvent;
import java.io.File;
import java.io.IOException;
import java.nio.file.Path;
import java.util.List;
import java.util.concurrent.ExecutionException;

import javax.imageio.ImageIO;
import javax.swing.JFrame;
import javax.swing.SwingWorker;

/** The window: drop the .ipa, get the .apk next to it. */
public final class BuilderWindow {
    private final JFrame frame = new JFrame("tw-apkloader");
    private final BuilderView view;
    private final Builds builds;

    private BuilderWindow(Path keyFile) {
        builds = new Builds(keyFile, this::choose);
        view = builds.view();
    }

    public static void open(Path keyFile) {
        EventQueue.invokeLater(() -> new BuilderWindow(keyFile).open());
    }

    private void open() {
        frame.setDefaultCloseOperation(JFrame.EXIT_ON_CLOSE);
        frame.setContentPane(view);
        frame.setResizable(false);
        try {
            frame.setIconImage(ImageIO.read(BuilderWindow.class.getResource("icon.png")));
        } catch (IOException e) {
            throw new IllegalStateException(e);
        }
        frame.pack();
        frame.setLocationRelativeTo(null);
        new DropTarget(view, DnDConstants.ACTION_COPY, new FileDrop());
        frame.addWindowListener(new WindowAdapter() {
            @Override
            public void windowActivated(WindowEvent e) {
                followSystemColours();
            }
        });
        view.setDark(Desktops.isDark());
        frame.setVisible(true);
    }

    private void followSystemColours() {
        new SwingWorker<Boolean, Void>() {
            @Override
            protected Boolean doInBackground() {
                return Desktops.isDark();
            }

            @Override
            protected void done() {
                try {
                    view.setDark(get());
                } catch (InterruptedException | ExecutionException e) {
                    throw new IllegalStateException(e);
                }
            }
        }.execute();
    }

    private void choose() {
        FileDialog dialog = new FileDialog(frame, "Choose your Tiny Wings file", FileDialog.LOAD);
        dialog.setFilenameFilter((dir, name) -> Builds.isIpa(name));
        if (Desktops.IS_WINDOWS) {
            dialog.setFile("*.ipa"); // Windows ignores the filter above
        }
        dialog.setVisible(true);
        if (dialog.getFile() != null) {
            builds.start(new File(dialog.getDirectory(), dialog.getFile()));
        }
    }

    private final class FileDrop extends DropTargetAdapter {
        @Override
        public void dragEnter(DropTargetDragEvent event) {
            if (event.isDataFlavorSupported(DataFlavor.javaFileListFlavor) && builds.hold()) {
                event.acceptDrag(DnDConstants.ACTION_COPY);
            } else {
                event.rejectDrag();
            }
        }

        @Override
        public void dragExit(DropTargetEvent event) {
            builds.letGo();
        }

        @Override
        public void drop(DropTargetDropEvent event) {
            if (view.step() != Step.HELD) {
                event.rejectDrop();
                return;
            }
            event.acceptDrop(DnDConstants.ACTION_COPY);
            List<File> files = files(event);
            event.dropComplete(!files.isEmpty());
            builds.drop(files);
        }

        @SuppressWarnings("unchecked")
        private List<File> files(DropTargetDropEvent event) {
            try {
                return (List<File>) event.getTransferable().getTransferData(DataFlavor.javaFileListFlavor);
            } catch (UnsupportedFlavorException | IOException | RuntimeException e) {
                return List.of(); // the window goes back to the step before
            }
        }
    }
}
