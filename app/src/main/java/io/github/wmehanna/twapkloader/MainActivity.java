package io.github.wmehanna.twapkloader;

import android.app.Activity;
import android.app.AlertDialog;
import android.content.Context;
import android.graphics.Color;
import android.media.AudioAttributes;
import android.media.AudioManager;
import android.media.AudioPlaybackConfiguration;
import android.os.Bundle;
import android.text.Editable;
import android.text.InputType;
import android.text.TextWatcher;
import android.util.Log;
import android.view.DisplayCutout;
import android.view.KeyEvent;
import android.view.MotionEvent;
import android.view.SurfaceHolder;
import android.view.SurfaceView;
import android.view.View;
import android.view.WindowInsets;
import android.view.WindowManager;
import android.view.inputmethod.EditorInfo;
import android.view.inputmethod.InputMethodManager;
import android.widget.EditText;
import android.widget.FrameLayout;

import java.io.IOException;
import java.util.Locale;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;

public class MainActivity extends Activity implements SurfaceHolder.Callback {
    // Same order as TwEventType in tw_platform.h.
    private static final int TOUCH_DOWN = 0;
    private static final int TOUCH_MOVE = 1;
    private static final int TOUCH_UP = 2;
    private static final int TOUCH_CANCEL = 3;
    private static final int SURFACE = 4;
    private static final int RESUME = 5;
    private static final int PAUSE = 6;
    private static final int FOREGROUND = 7;
    private static final int BACKGROUND = 8;
    private static final int ALERT_BUTTON = 9;
    private static final int TEXT_CHANGED = 10;
    private static final int TEXT_DONE = 11;

    private static final int WAIT_MS = 3000;

    static {
        System.loadLibrary("twapkloader");
    }

    /** One at a time: the activity can be recreated while the game is unpacked. */
    private static final ExecutorService UNPACKER = Executors.newSingleThreadExecutor();

    private static MainActivity current;

    private FrameLayout root;
    private SurfaceView surfaceView;
    private NameInput nameInput;
    private AlertDialog alert;
    private boolean surfaceAttached;
    private boolean settingText;

    private static native void nativeStart(Object surface, String bundleRoot, String machoPath, String language,
                                           boolean tablet, int left, int top, int right, int bottom);
    private static native void nativeEvent(int type, int id, float x, float y, String text, int waitMs);

    private static void send(int type) {
        nativeEvent(type, 0, 0, 0, null, 0);
    }

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        current = this;
        setVolumeControlStream(AudioManager.STREAM_MUSIC);
        WindowManager.LayoutParams params = getWindow().getAttributes();
        params.layoutInDisplayCutoutMode = WindowManager.LayoutParams.LAYOUT_IN_DISPLAY_CUTOUT_MODE_SHORT_EDGES;
        params.preferredRefreshRate = 60f;
        getWindow().setAttributes(params);
        getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);

        if (!GameFiles.isReady(this)) {
            unpackGame();
            return;
        }
        showGame();
    }

    /**
     * The screen stays black meanwhile, for about a second. Holding back the first frame to keep Android's
     * launch screen up also holds back the rotation to landscape, and Android then shrinks the game.
     */
    private void unpackGame() {
        Context app = getApplicationContext();
        UNPACKER.execute(() -> {
            boolean unpacked = GameFiles.isReady(app);
            if (!unpacked) {
                try {
                    GameFiles.unpack(app);
                    unpacked = true;
                } catch (IOException | RuntimeException e) {
                    Log.e("tw-apkloader", "cannot unpack the game", e);
                }
            }
            boolean ready = unpacked;
            runOnUiThread(() -> {
                if (isDestroyed()) {
                    return;
                }
                if (ready) {
                    showGame();
                } else {
                    showErrorAndClose(R.string.error_unpack);
                }
            });
        });
    }

    private void showErrorAndClose(int message) {
        if (alert != null) {
            alert.dismiss();
        }
        alert = new AlertDialog.Builder(this).setMessage(message).setCancelable(false)
                .setPositiveButton(R.string.close, (dialog, which) -> finishAndRemoveTask()).show();
    }

    private void showGame() {
        root = new FrameLayout(this);
        nameInput = new NameInput(this);
        root.addView(nameInput, new FrameLayout.LayoutParams(1, 1));
        surfaceView = new SurfaceView(this);
        surfaceView.setOnTouchListener((v, event) -> onGameTouch(event));
        surfaceView.getHolder().addCallback(this);
        root.addView(surfaceView);
        setContentView(root);
        hideSystemBars();
        // A question may have been open when the previous activity was destroyed.
        nativeEvent(ALERT_BUTTON, -1, 0, 0, null, 0);
    }

    // --- Lifecycle ---------------------------------------------------------

    @Override
    protected void onStart() {
        super.onStart();
        send(FOREGROUND);
    }

    @Override
    protected void onResume() {
        super.onResume();
        hideSystemBars();
        send(RESUME);
    }

    @Override
    protected void onPause() {
        send(PAUSE);
        super.onPause();
    }

    @Override
    protected void onStop() {
        // Wait for the game to save: the process can be killed once this returns.
        nativeEvent(BACKGROUND, 0, 0, 0, null, WAIT_MS);
        super.onStop();
    }

    @Override
    protected void onDestroy() {
        if (alert != null) {
            alert.dismiss();
            alert = null;
        }
        if (current == this) {
            current = null;
        }
        super.onDestroy();
    }

    @Override
    public void onBackPressed() {
        moveTaskToBack(true);
    }

    @Override
    public void onWindowFocusChanged(boolean hasFocus) {
        super.onWindowFocusChanged(hasFocus);
        if (hasFocus) {
            hideSystemBars();
        }
    }

    @SuppressWarnings("deprecation")
    private void hideSystemBars() {
        getWindow().getDecorView().setSystemUiVisibility(View.SYSTEM_UI_FLAG_IMMERSIVE_STICKY
                | View.SYSTEM_UI_FLAG_FULLSCREEN | View.SYSTEM_UI_FLAG_HIDE_NAVIGATION
                | View.SYSTEM_UI_FLAG_LAYOUT_STABLE | View.SYSTEM_UI_FLAG_LAYOUT_FULLSCREEN
                | View.SYSTEM_UI_FLAG_LAYOUT_HIDE_NAVIGATION);
    }

    // --- Surface -----------------------------------------------------------

    @Override
    public void surfaceCreated(SurfaceHolder holder) {
    }

    @Override
    public void surfaceChanged(SurfaceHolder holder, int format, int width, int height) {
        // The first layout can still be portrait while the device rotates.
        if (surfaceAttached || width < height) {
            return;
        }
        surfaceAttached = true;
        int left = 0, top = 0, right = 0, bottom = 0;
        WindowInsets insets = root.getRootWindowInsets();
        DisplayCutout cutout = insets == null ? null : insets.getDisplayCutout();
        if (cutout != null) {
            // Same on both sides, as on iOS: the game does not move its buttons when the phone is turned over.
            left = Math.max(cutout.getSafeInsetLeft(), cutout.getSafeInsetRight());
            top = cutout.getSafeInsetTop();
            right = left;
            bottom = cutout.getSafeInsetBottom();
        }
        nativeStart(holder.getSurface(), GameFiles.bundleDir(this).getAbsolutePath(), GameFiles.executable(this).getAbsolutePath(),
                Locale.getDefault().getLanguage(), getResources().getConfiguration().smallestScreenWidthDp >= 600,
                left, top, right, bottom);
    }

    @Override
    public void surfaceDestroyed(SurfaceHolder holder) {
        if (surfaceAttached) {
            surfaceAttached = false;
            nativeEvent(SURFACE, 0, 0, 0, null, WAIT_MS);
        }
    }

    // --- Input -------------------------------------------------------------

    private boolean onGameTouch(MotionEvent e) {
        int index = e.getActionIndex();
        switch (e.getActionMasked()) {
            case MotionEvent.ACTION_DOWN:
            case MotionEvent.ACTION_POINTER_DOWN:
                sendTouch(TOUCH_DOWN, e, index);
                break;
            case MotionEvent.ACTION_MOVE:
                for (int i = 0; i < e.getPointerCount(); i++) {
                    sendTouch(TOUCH_MOVE, e, i);
                }
                break;
            case MotionEvent.ACTION_POINTER_UP:
            case MotionEvent.ACTION_UP:
                sendTouch(TOUCH_UP, e, index);
                break;
            case MotionEvent.ACTION_CANCEL:
                send(TOUCH_CANCEL);
                break;
            default:
                break;
        }
        return true;
    }

    private void sendTouch(int type, MotionEvent e, int index) {
        nativeEvent(type, e.getPointerId(index), e.getX(index) / surfaceView.getWidth(),
                e.getY(index) / surfaceView.getHeight(), null, 0);
    }

    /** Invisible field that receives the keyboard; the game draws the text itself. */
    private final class NameInput extends EditText {
        NameInput(Context context) {
            super(context);
            setBackgroundColor(Color.TRANSPARENT);
            setInputType(InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_FLAG_CAP_WORDS
                    | InputType.TYPE_TEXT_FLAG_NO_SUGGESTIONS);
            setImeOptions(EditorInfo.IME_ACTION_DONE | EditorInfo.IME_FLAG_NO_EXTRACT_UI | EditorInfo.IME_FLAG_NO_FULLSCREEN);
            setFocusable(false);
            addTextChangedListener(new TextWatcher() {
                @Override
                public void beforeTextChanged(CharSequence s, int start, int count, int after) {
                }

                @Override
                public void onTextChanged(CharSequence s, int start, int before, int count) {
                }

                @Override
                public void afterTextChanged(Editable s) {
                    if (!settingText) {
                        nativeEvent(TEXT_CHANGED, 0, 0, 0, s.toString(), 0);
                    }
                }
            });
            setOnEditorActionListener((v, action, event) -> {
                send(TEXT_DONE);
                return true;
            });
        }

        @Override
        public boolean onKeyPreIme(int keyCode, KeyEvent event) {
            if (keyCode == KeyEvent.KEYCODE_BACK && event.getAction() == KeyEvent.ACTION_UP) {
                send(TEXT_DONE);
                return true;
            }
            return super.onKeyPreIme(keyCode, event);
        }
    }

    // --- Called from the game thread ---------------------------------------

    private static void onUi(java.util.function.Consumer<MainActivity> action) {
        MainActivity a = current;
        if (a != null) {
            a.runOnUiThread(() -> {
                if (!a.isFinishing() && !a.isDestroyed()) {
                    action.accept(a);
                }
            });
        }
    }

    static void startFailed() {
        onUi(a -> a.showErrorAndClose(R.string.error_start));
    }

    static void showAlert(String title, String message, String[] buttons) {
        onUi(a -> {
            if (a.alert != null) {
                a.alert.dismiss();
            }
            AlertDialog.Builder b = new AlertDialog.Builder(a)
                    .setCancelable(false)
                    .setTitle(title.isEmpty() ? null : title)
                    .setMessage(message.isEmpty() ? null : message);
            // iOS puts the first button on the left, which is Android's negative side.
            if (buttons.length == 1) {
                b.setPositiveButton(buttons[0], (d, w) -> a.answerAlert(0));
            } else if (buttons.length >= 2) {
                b.setNegativeButton(buttons[0], (d, w) -> a.answerAlert(0));
                b.setPositiveButton(buttons[1], (d, w) -> a.answerAlert(1));
            }
            if (buttons.length >= 3) {
                b.setNeutralButton(buttons[2], (d, w) -> a.answerAlert(2));
            }
            a.alert = b.show();
        });
    }

    private void answerAlert(int index) {
        alert = null;
        nativeEvent(ALERT_BUTTON, index, 0, 0, null, 0);
    }

    static void beginText(String text) {
        onUi(a -> {
            if (!a.nameInput.getText().toString().equals(text)) {
                a.settingText = true;
                a.nameInput.setText(text);
                a.nameInput.setSelection(a.nameInput.length());
                a.settingText = false;
            }
            if (!a.nameInput.isFocused()) {
                a.nameInput.setFocusableInTouchMode(true);
                a.nameInput.requestFocus();
                a.keyboard().showSoftInput(a.nameInput, InputMethodManager.SHOW_IMPLICIT);
            }
        });
    }

    static void endText() {
        onUi(a -> {
            a.keyboard().hideSoftInputFromWindow(a.nameInput.getWindowToken(), 0);
            a.nameInput.clearFocus();
            a.nameInput.setFocusable(false);
            a.hideSystemBars();
        });
    }

    private InputMethodManager keyboard() {
        return (InputMethodManager) getSystemService(INPUT_METHOD_SERVICE);
    }

    /** The game stays silent while the player listens to something else, as on iOS. */
    static boolean isOtherAudioPlaying() {
        MainActivity a = current;
        if (a == null) {
            return false;
        }
        AudioManager audio = (AudioManager) a.getSystemService(AUDIO_SERVICE);
        for (AudioPlaybackConfiguration c : audio.getActivePlaybackConfigurations()) {
            if (c.getAudioAttributes().getUsage() == AudioAttributes.USAGE_MEDIA) {
                return true;
            }
        }
        return false;
    }
}
