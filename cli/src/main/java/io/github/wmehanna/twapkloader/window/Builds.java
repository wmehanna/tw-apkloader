package io.github.wmehanna.twapkloader.window;

import io.github.wmehanna.twapkloader.cli.AppBuild;
import io.github.wmehanna.twapkloader.window.BuilderView.Step;

import java.io.File;
import java.io.IOException;
import java.nio.file.Files;
import java.nio.file.InvalidPathException;
import java.nio.file.Path;
import java.util.List;
import java.util.Locale;
import java.util.concurrent.ExecutionException;

import javax.swing.SwingWorker;

/** Leads from one step to the next. Every way in ends with an app or with a reason why there is none. */
final class Builds {
    private final Path keyFile;
    private final BuilderView view;
    private Step beforeDrag = Step.EMPTY;
    private Path app;

    Builds(Path keyFile, Runnable onChoose) {
        this.keyFile = keyFile;
        view = new BuilderView(onChoose, this::showApp, () -> view().show(Step.EMPTY));
    }

    BuilderView view() {
        return view;
    }

    /** A file is over the window. Only the steps with the dashed frame take one. */
    boolean hold() {
        if (view.step() != Step.EMPTY && view.step() != Step.REFUSED) {
            return false;
        }
        beforeDrag = view.step();
        view.show(Step.HELD);
        return true;
    }

    /** The file left the window again. */
    void letGo() {
        if (view.step() == Step.HELD) {
            view.show(beforeDrag);
        }
    }

    void drop(List<File> files) {
        if (files.isEmpty()) {
            letGo();
        } else {
            start(pick(files));
        }
    }

    static File pick(List<File> files) {
        return files.stream().filter(file -> isIpa(file.getName())).findFirst().orElse(files.get(0));
    }

    static boolean isIpa(String name) {
        return name.toLowerCase(Locale.ROOT).endsWith(".ipa");
    }

    void start(File file) {
        Path ipa;
        try {
            ipa = file.toPath();
        } catch (InvalidPathException e) {
            view.showRefused(Refusal.of(e));
            return;
        }
        BuildAnimation animation = new BuildAnimation(view);
        animation.start();
        new SwingWorker<Long, Void>() {
            private Path target;

            @Override
            protected Long doInBackground() throws IOException {
                target = AppBuild.besides(ipa);
                AppBuild.build(ipa, target, keyFile, stage -> { });
                return Files.size(target);
            }

            @Override
            protected void done() {
                try {
                    long size = get();
                    app = target;
                    animation.finish(() -> view.showDone(app.getFileName().toString(), size));
                } catch (ExecutionException e) {
                    animation.stop(() -> view.showRefused(Refusal.of(e.getCause())));
                } catch (InterruptedException e) {
                    Thread.currentThread().interrupt();
                }
            }
        }.execute();
    }

    private void showApp() {
        try {
            Desktops.showInFolder(app);
        } catch (IOException e) {
            view.showRefused(Refusal.noFolder(app));
        }
    }
}
