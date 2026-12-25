package io.github.wmehanna.twapkloader.window;

import javax.swing.Timer;

/** Fills the tile while the app is being built. A build tells no progress, so the last part waits for its end. */
final class BuildAnimation {
    private static final int FRAME_MS = 16;
    private static final double WORKING_PER_SECOND = 0.45;
    private static final double FINISHING_PER_SECOND = 1.1;
    private static final double WAITING_LEVEL = 0.92;
    /** Shorter would look like a flicker when a file is refused. */
    private static final double SHORTEST_SECONDS = 0.4;

    private final BuilderView view;
    private final Timer timer = new Timer(FRAME_MS, e -> step());
    private double level;
    private double seconds;
    private long last;
    private boolean finished;
    private Runnable whenOver;

    BuildAnimation(BuilderView view) {
        this.view = view;
    }

    void start() {
        last = System.nanoTime();
        view.showBuilding(0);
        timer.start();
    }

    /** Fills the rest, then goes on. */
    void finish(Runnable next) {
        finished = true;
        whenOver = next;
    }

    /** Goes on without filling the rest. */
    void stop(Runnable next) {
        whenOver = next;
    }

    private void step() {
        long now = System.nanoTime();
        advance((now - last) / 1e9);
        last = now;
    }

    void advance(double elapsed) {
        seconds += elapsed;
        level = finished ? Math.min(1, level + FINISHING_PER_SECOND * elapsed)
                : Math.min(WAITING_LEVEL, level + WORKING_PER_SECOND * elapsed);
        boolean over = whenOver != null && (finished ? level >= 1 : seconds >= SHORTEST_SECONDS);
        if (over) {
            timer.stop();
            whenOver.run();
        } else {
            view.showBuilding(level);
        }
    }
}
