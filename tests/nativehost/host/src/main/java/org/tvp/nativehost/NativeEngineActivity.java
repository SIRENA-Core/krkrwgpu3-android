package org.tvp.nativehost;

import android.app.Activity;
import android.app.AlertDialog;
import android.content.Context;
import android.content.Intent;
import android.content.res.AssetManager;
import android.graphics.Color;
import android.graphics.PixelFormat;
import android.net.Uri;
import android.os.Build;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.os.SystemClock;
import android.text.InputType;
import android.util.Log;
import android.view.Gravity;
import android.view.InputDevice;
import android.view.KeyEvent;
import android.view.MotionEvent;
import android.view.SurfaceHolder;
import android.view.SurfaceView;
import android.view.View;
import android.view.ViewGroup;
import android.view.ViewParent;
import android.view.Window;
import android.view.WindowManager;
import android.view.inputmethod.BaseInputConnection;
import android.view.inputmethod.EditorInfo;
import android.view.inputmethod.InputConnection;
import android.view.inputmethod.InputConnectionWrapper;
import android.view.inputmethod.InputMethodManager;
import android.widget.AdapterView;
import android.widget.Button;
import android.widget.EditText;
import android.widget.FrameLayout;
import android.widget.TextView;

import org.tvp.krkrwgpu3.RendererArgs;
import org.tvp.wgpu.EngineOutput;
import org.tvp.wgpu.OutputLayer;
import org.tvp.wgpu.SoftwareOutput;

import java.io.File;
import java.util.ArrayList;
import java.util.HashMap;
import java.util.Map;
import java.util.concurrent.atomic.AtomicBoolean;

/**
 * Debug-only standalone native test host (group C). It never references the
 * legacy SDL Java activity/thread glue: the engine runs its own Rust-driven
 * loop and wgpu output, while this Activity only delivers input, lifecycle,
 * surface size and request-based UI callbacks over JNI.
 */
public final class NativeEngineActivity extends Activity {
    private static final String TAG = "NativeHost";
    private static final int KIND_INPUT = 0;
    private static final int KIND_MESSAGE = 1;
    private static final int KIND_MENU = 2;
    private static final int KIND_FILE = 3;
    private static final int FILE_REQUEST_BASE = 1000;

    static {
        // The group C host is SDL-free and loads only the engine library.
        System.loadLibrary("krkrwgpu3");
    }

    private static final class RequestState {
        final int kind;
        final AtomicBoolean completed = new AtomicBoolean(false);
        AlertDialog dialog;

        RequestState(int kind) {
            this.kind = kind;
        }
    }

    private final Map<Long, RequestState> requests = new HashMap<>();
    private final Map<Integer, Long> fileRequests = new HashMap<>();
    private int nextFileRequestCode = FILE_REQUEST_BASE;

    private Handler ui;
    private volatile long hostGen;
    private boolean hostDestroyed;
    private boolean resumed;
    private boolean surfaceAdded;
    private String fixturePath;
    private FrameLayout root;
    private SurfaceView surfaceView;
    private EditText inputEdit;
    private Object gpuOutput;
    private SoftwareOutput softwareOutput;
    private RendererArgs.Selection rendererSelection;

    /** API 29+ output classes stay out of the Activity's main class resolution. */
    private static final class Api29Outputs {
        static Object bind(SurfaceView parent) {
            return new OutputLayer(parent, new EngineOutput());
        }

        static void detach(Object output) {
            if (output instanceof OutputLayer)
                ((OutputLayer) output).detach();
        }
    }

    private static native String nativeDefaultRenderer();
    private native long nativeHostAttach(AssetManager assets);
    private native boolean nativeHostStart(long gen, String[] argv);
    private native void nativeHostDestroy(long gen);
    private native void nativePointer(long gen, int phase, int deviceId, int pointerId,
                                      float x, float y, long timestampNs);
    private native void nativeKey(long gen, boolean down, int scancode);
    private native void nativeText(long gen, String text);
    private native void nativeBack(long gen);
    private native void nativeForeground(long gen, boolean foreground);
    private native void nativeSurface(long gen, int width, int height, boolean destroyed);
    private native void nativeOnUiResult(long gen, long request, int kind, int code, String text);

    @Override
    protected void onCreate(Bundle state) {
        super.onCreate(state);
        ui = new Handler(Looper.getMainLooper());
        fixturePath = new File(getFilesDir(), "fixture").getAbsolutePath() + "/";
        Window window = getWindow();
        if (window != null) {
            window.setSoftInputMode(WindowManager.LayoutParams.SOFT_INPUT_STATE_ALWAYS_HIDDEN
                    | WindowManager.LayoutParams.SOFT_INPUT_ADJUST_NOTHING);
            window.addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        }
        applyImmersive();
        hostGen = nativeHostAttach(getAssets());
        if (hostGen <= 0) {
            Log.e(TAG, "nativeHostAttach failed");
            finish();
            return;
        }

        root = new FrameLayout(this);
        root.setBackgroundColor(Color.BLACK);
        surfaceView = new SurfaceView(this);
        surfaceView.getHolder().addCallback(new SurfaceHolder.Callback() {
            @Override
            public void surfaceCreated(SurfaceHolder holder) {
            }

            @Override
            public void surfaceChanged(SurfaceHolder holder, int format, int w, int h) {
                final long gen = hostGen;
                if (gen != 0 && !hostDestroyed)
                    nativeSurface(gen, w, h, false);
            }

            @Override
            public void surfaceDestroyed(SurfaceHolder holder) {
                final long gen = hostGen;
                if (gen != 0 && !hostDestroyed)
                    nativeSurface(gen, 0, 0, true);
            }
        });
        inputEdit = new InputEditText(this);
        inputEdit.setAlpha(0f);
        inputEdit.setBackgroundColor(Color.TRANSPARENT);
        inputEdit.setFocusable(true);
        inputEdit.setFocusableInTouchMode(true);
        inputEdit.setInputType(InputType.TYPE_CLASS_TEXT
                | InputType.TYPE_TEXT_FLAG_NO_SUGGESTIONS);
        inputEdit.setImeOptions(EditorInfo.IME_FLAG_NO_EXTRACT_UI
                | EditorInfo.IME_FLAG_NO_FULLSCREEN);
        root.addView(inputEdit, new FrameLayout.LayoutParams(1, 1,
                Gravity.BOTTOM | Gravity.LEFT));

        final ArrayList<String> gameargs = buildGameArguments();
        String defaultRenderer = nativeDefaultRenderer();
        if (defaultRenderer == null)
            defaultRenderer = "software";
        rendererSelection = RendererArgs.select(gameargs, defaultRenderer);
        final ArrayList<String> argvList = new ArrayList<>();
        argvList.add("krkrwgpu3");
        argvList.addAll(gameargs);
        final String[] argv = argvList.toArray(new String[0]);
        final boolean wgpuOutput = "wgpu".equals(rendererSelection.effective);
        int surfaceDelayMs = getIntent().getIntExtra("surfaceDelayMs", 0);
        if (surfaceDelayMs <= 0 && getIntent().getBooleanExtra("delayedSurface", false))
            surfaceDelayMs = 1500;
        if (surfaceDelayMs > 0) {
            // Start the engine first; the Surface arrives later.
            setContentView(root);
            inputEdit.requestFocus();
            nativeHostStart(hostGen, argv);
            ui.postDelayed(() -> {
                if (hostDestroyed || isFinishing() || isDestroyed() || surfaceAdded)
                    return;
                attachSurface();
            }, surfaceDelayMs);
        } else {
            addSurfaceView();
            setContentView(root);
            inputEdit.requestFocus();
            if (wgpuOutput)
                bindWgpuOutput();
            nativeHostStart(hostGen, argv);
        }
        scheduleTestHooks();
    }

    private void addSurfaceView() {
        if (surfaceAdded || root == null || surfaceView == null)
            return;
        surfaceAdded = true;
        surfaceView.getHolder().setFormat(PixelFormat.RGBA_8888);
        root.addView(surfaceView, 0, new FrameLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));
    }

    private void bindWgpuOutput() {
        if (Build.VERSION.SDK_INT < 29 || gpuOutput != null || surfaceView == null)
            return;
        if (rendererSelection == null || !"wgpu".equals(rendererSelection.effective))
            return;
        gpuOutput = Api29Outputs.bind(surfaceView);
    }

    private void attachSurface() {
        addSurfaceView();
        bindWgpuOutput();
    }

    private String expandPath(String arg) {
        String expanded = arg;
        if (expanded.contains("@savedata"))
            expanded = expanded.replace("@savedata", fixturePath + "savedata");
        if (expanded.contains("@fixture"))
            expanded = expanded.replace("@fixture", fixturePath);
        return expanded;
    }

    private ArrayList<String> buildGameArguments() {
        ArrayList<String> args = new ArrayList<>();
        String[] rawArgs = getIntent().getStringArrayExtra("rawargs");
        if (rawArgs != null) {
            for (String arg : rawArgs) {
                if (arg == null)
                    continue;
                args.add(expandPath(arg));
            }
        } else {
            args.add(fixturePath);
            args.add("-savedir=" + fixturePath + "savedata");
        }
        return args;
    }

    private void applyImmersive() {
        Window window = getWindow();
        if (window == null)
            return;
        window.addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        View decor = window.getDecorView();
        decor.setSystemUiVisibility(View.SYSTEM_UI_FLAG_IMMERSIVE_STICKY
                | View.SYSTEM_UI_FLAG_FULLSCREEN
                | View.SYSTEM_UI_FLAG_HIDE_NAVIGATION
                | View.SYSTEM_UI_FLAG_LAYOUT_STABLE
                | View.SYSTEM_UI_FLAG_LAYOUT_FULLSCREEN
                | View.SYSTEM_UI_FLAG_LAYOUT_HIDE_NAVIGATION);
    }

    @Override
    protected void onResume() {
        super.onResume();
        resumed = true;
        applyImmersive();
        final long gen = hostGen;
        if (gen != 0 && !hostDestroyed)
            nativeForeground(gen, true);
    }

    @Override
    public void onWindowFocusChanged(boolean hasFocus) {
        super.onWindowFocusChanged(hasFocus);
        if (hasFocus && resumed)
            applyImmersive();
    }

    @Override
    protected void onPause() {
        final long gen = hostGen;
        if (isFinishing()) {
            shutdownHost();
        } else if (gen != 0 && !hostDestroyed) {
            nativeForeground(gen, false);
        }
        super.onPause();
    }

    @Override
    protected void onDestroy() {
        shutdownHost();
        hideIme();
        if (root != null) {
            ViewParent parent = root.getParent();
            if (parent instanceof ViewGroup)
                ((ViewGroup) parent).removeView(root);
        }
        if (ui != null)
            ui.removeCallbacksAndMessages(null);
        super.onDestroy();
    }

    private void shutdownHost() {
        if (hostDestroyed || hostGen == 0)
            return;
        hostDestroyed = true;
        if (ui != null)
            ui.removeCallbacksAndMessages(null);
        if (softwareOutput != null) {
            softwareOutput.detach();
            softwareOutput = null;
        }
        if (gpuOutput != null) {
            if (Build.VERSION.SDK_INT >= 29)
                Api29Outputs.detach(gpuOutput);
            gpuOutput = null;
        }
        hostCancelAll(hostGen);
        nativeHostDestroy(hostGen);
    }

    private void hideIme() {
        if (inputEdit == null)
            return;
        InputMethodManager imm = (InputMethodManager) getSystemService(
                Context.INPUT_METHOD_SERVICE);
        if (imm != null)
            imm.hideSoftInputFromWindow(inputEdit.getWindowToken(), 0);
    }

    // ------------------------------------------------------------------
    // Touch / key input
    // ------------------------------------------------------------------

    @Override
    public boolean dispatchTouchEvent(MotionEvent ev) {
        if (handleTouchEvent(ev))
            return true;
        return super.dispatchTouchEvent(ev);
    }

    private boolean handleTouchEvent(MotionEvent ev) {
        if (ev == null)
            return false;
        final long gen = hostGen;
        if (gen == 0 || hostDestroyed)
            return false;
        View sizeView = root;
        int width = sizeView != null ? sizeView.getWidth() : 0;
        int height = sizeView != null ? sizeView.getHeight() : 0;
        if ((width <= 0 || height <= 0) && getWindow() != null) {
            View decor = getWindow().getDecorView();
            if (decor != null) {
                width = decor.getWidth();
                height = decor.getHeight();
            }
        }
        if (width <= 0 || height <= 0)
            return true;
        final int action = ev.getActionMasked();
        final long timestampNs = ev.getEventTime() * 1000000L;
        final int deviceId = ev.getDeviceId();
        if (action == MotionEvent.ACTION_MOVE) {
            for (int i = 0; i < ev.getPointerCount(); ++i) {
                sendPointer(gen, 1, deviceId, ev.getPointerId(i),
                        ev.getX(i) / width, ev.getY(i) / height, timestampNs);
            }
            return true;
        }
        if (action == MotionEvent.ACTION_CANCEL) {
            for (int i = 0; i < ev.getPointerCount(); ++i) {
                sendPointer(gen, 3, deviceId, ev.getPointerId(i),
                        ev.getX(i) / width, ev.getY(i) / height, timestampNs);
            }
            return true;
        }
        if (action == MotionEvent.ACTION_DOWN || action == MotionEvent.ACTION_POINTER_DOWN
                || action == MotionEvent.ACTION_UP || action == MotionEvent.ACTION_POINTER_UP) {
            final int index = ev.getActionIndex();
            final boolean down = action == MotionEvent.ACTION_DOWN
                    || action == MotionEvent.ACTION_POINTER_DOWN;
            sendPointer(gen, down ? 0 : 2, deviceId, ev.getPointerId(index),
                    ev.getX(index) / width, ev.getY(index) / height, timestampNs);
            return true;
        }
        return true;
    }

    private void sendPointer(long gen, int phase, int deviceId, int pointerId,
                             float xNorm, float yNorm, long timestampNs) {
        final float x = Math.max(0f, Math.min(1f, xNorm));
        final float y = Math.max(0f, Math.min(1f, yNorm));
        nativePointer(gen, phase, deviceId, pointerId, x, y, timestampNs);
    }

    /** Android KeyEvent keyCode to SDL scancode numbering used by the engine. */
    private static int mapKeyCode(int keyCode) {
        if (keyCode >= KeyEvent.KEYCODE_A && keyCode <= KeyEvent.KEYCODE_Z)
            return 4 + (keyCode - KeyEvent.KEYCODE_A);
        if (keyCode >= KeyEvent.KEYCODE_0 && keyCode <= KeyEvent.KEYCODE_9) {
            if (keyCode == KeyEvent.KEYCODE_0)
                return 39;
            return 30 + (keyCode - KeyEvent.KEYCODE_1);
        }
        if (keyCode >= KeyEvent.KEYCODE_F1 && keyCode <= KeyEvent.KEYCODE_F12)
            return 58 + (keyCode - KeyEvent.KEYCODE_F1);
        switch (keyCode) {
            case KeyEvent.KEYCODE_ENTER:
                return 40;
            case KeyEvent.KEYCODE_ESCAPE:
                return 41;
            case KeyEvent.KEYCODE_DEL:
                return 42;
            case KeyEvent.KEYCODE_TAB:
                return 43;
            case KeyEvent.KEYCODE_SPACE:
                return 44;
            case KeyEvent.KEYCODE_DPAD_UP:
                return 82;
            case KeyEvent.KEYCODE_DPAD_DOWN:
                return 81;
            case KeyEvent.KEYCODE_DPAD_LEFT:
                return 80;
            case KeyEvent.KEYCODE_DPAD_RIGHT:
                return 79;
            default:
                return -1;
        }
    }

    @Override
    public boolean dispatchKeyEvent(KeyEvent event) {
        if (event != null) {
            final int keyCode = event.getKeyCode();
            final long gen = hostGen;
            if (keyCode == KeyEvent.KEYCODE_BACK) {
                // Android default back behavior finishes the Activity; onPause/onDestroy
                // then request the session stop and release the host generation.
                if (event.getAction() == KeyEvent.ACTION_UP && !isFinishing())
                    finish();
                return true;
            }
            if (gen != 0 && !hostDestroyed) {
                final int scancode = mapKeyCode(keyCode);
                if (scancode >= 0) {
                    if (event.getAction() == KeyEvent.ACTION_DOWN)
                        nativeKey(gen, true, scancode);
                    else if (event.getAction() == KeyEvent.ACTION_UP)
                        nativeKey(gen, false, scancode);
                    return true;
                }
            }
        }
        return super.dispatchKeyEvent(event);
    }

    // ------------------------------------------------------------------
    // IME
    // ------------------------------------------------------------------

    private final class InputEditText extends EditText {
        InputEditText(Context context) {
            super(context);
        }

        @Override
        public InputConnection onCreateInputConnection(EditorInfo outAttrs) {
            InputConnection base = super.onCreateInputConnection(outAttrs);
            if (base == null)
                base = new BaseInputConnection(this, true);
            return new HostInputConnection(base);
        }
    }

    private final class HostInputConnection extends InputConnectionWrapper {
        HostInputConnection(InputConnection target) {
            super(target, true);
        }

        @Override
        public boolean commitText(CharSequence text, int newCursorPosition) {
            if (text != null && text.length() > 0) {
                final long gen = hostGen;
                if (gen != 0 && !hostDestroyed)
                    nativeText(gen, text.toString());
            }
            return super.commitText(text, newCursorPosition);
        }

        @Override
        public boolean setComposingText(CharSequence text, int newCursorPosition) {
            return super.setComposingText(text, newCursorPosition);
        }

        @Override
        public boolean deleteSurroundingText(int beforeLength, int afterLength) {
            final long gen = hostGen;
            if (gen != 0 && !hostDestroyed) {
                final int count = Math.max(0, beforeLength) + Math.max(0, afterLength);
                for (int i = 0; i < count; ++i) {
                    nativeKey(gen, true, 42);
                    nativeKey(gen, false, 42);
                }
            }
            return super.deleteSurroundingText(beforeLength, afterLength);
        }

        @Override
        public boolean sendKeyEvent(KeyEvent event) {
            if (event != null) {
                final long gen = hostGen;
                if (gen != 0 && !hostDestroyed) {
                    final int keyCode = event.getKeyCode();
                    if (keyCode == KeyEvent.KEYCODE_BACK) {
                        if (event.getAction() == KeyEvent.ACTION_UP && !isFinishing())
                            finish();
                        return true;
                    }
                    final int scancode = mapKeyCode(keyCode);
                    if (scancode >= 0) {
                        if (event.getAction() == KeyEvent.ACTION_DOWN)
                            nativeKey(gen, true, scancode);
                        else if (event.getAction() == KeyEvent.ACTION_UP)
                            nativeKey(gen, false, scancode);
                        return true;
                    }
                }
            }
            return super.sendKeyEvent(event);
        }
    }

    // ------------------------------------------------------------------
    // Native -> Java UI requests
    // ------------------------------------------------------------------

    private static String buttonLabel(String[] buttons, int index, String fallback) {
        if (buttons != null && index >= 0 && index < buttons.length && buttons[index] != null)
            return buttons[index];
        return fallback;
    }

    private boolean isRequestActive(long request) {
        synchronized (requests) {
            RequestState state = requests.get(request);
            return state != null && !state.completed.get();
        }
    }

    private boolean attachDialog(long request, AlertDialog dialog) {
        synchronized (requests) {
            RequestState state = requests.get(request);
            if (state == null || state.completed.get() || state.dialog != null)
                return false;
            state.dialog = dialog;
            return true;
        }
    }

    private void finishRequest(long gen, long request, int code, String text) {
        final RequestState state;
        synchronized (requests) {
            state = requests.get(request);
            if (state == null || !state.completed.compareAndSet(false, true))
                return;
            requests.remove(request);
        }
        final AlertDialog dialog = state.dialog;
        state.dialog = null;
        if (dialog != null) {
            try {
                if (dialog.isShowing())
                    dialog.dismiss();
            } catch (RuntimeException ignored) {
            }
        }
        Log.i(TAG, "finish request=" + request + " kind=" + state.kind + " code=" + code);
        nativeOnUiResult(gen, request, state.kind, code, text == null ? "" : text);
    }

    public void hostShowInputBox(final long gen, final long request, final String title,
                                 final String prompt, final String text,
                                 final String[] buttons) {
        final RequestState state = new RequestState(KIND_INPUT);
        synchronized (requests) {
            requests.put(request, state);
        }
        runOnUiThread(() -> {
            if (hostDestroyed || gen != hostGen || isFinishing() || isDestroyed()) {
                finishRequest(gen, request, -1, "");
                return;
            }
            if (!isRequestActive(request))
                return;
            try {
                final EditText edit = new EditText(this);
                edit.setText(text == null ? "" : text);
                edit.setSelection(edit.getText().length());
                AlertDialog.Builder builder = new AlertDialog.Builder(this)
                        .setTitle(title == null ? "" : title)
                        .setMessage(prompt == null ? "" : prompt)
                        .setView(edit)
                        .setCancelable(true)
                        .setPositiveButton(buttonLabel(buttons, 0, "OK"),
                                (d, which) -> finishRequest(gen, request, 0,
                                        edit.getText().toString()))
                        .setNegativeButton(buttonLabel(buttons, 1, "Cancel"),
                                (d, which) -> finishRequest(gen, request, -1, ""));
                final AlertDialog dialog = builder.create();
                dialog.setOnCancelListener(d -> finishRequest(gen, request, -1, ""));
                dialog.setOnDismissListener(d -> finishRequest(gen, request, -1, ""));
                if (!attachDialog(request, dialog))
                    return;
                dialog.show();
                edit.requestFocus();
            } catch (RuntimeException failure) {
                Log.e(TAG, "hostShowInputBox failed", failure);
                finishRequest(gen, request, -1, "");
            }
        });
    }

    public void hostShowMessageBox(final long gen, final long request, final String title,
                                   final String text, final String[] buttons) {
        final RequestState state = new RequestState(KIND_MESSAGE);
        synchronized (requests) {
            requests.put(request, state);
        }
        runOnUiThread(() -> {
            if (hostDestroyed || gen != hostGen || isFinishing() || isDestroyed()) {
                finishRequest(gen, request, -1, "");
                return;
            }
            if (!isRequestActive(request))
                return;
            try {
                final String[] labels =
                        (buttons == null || buttons.length == 0)
                                ? new String[] {"确定"} : buttons;
                AlertDialog.Builder builder = new AlertDialog.Builder(this)
                        .setTitle(title == null ? "" : title)
                        .setMessage(text == null ? "" : text)
                        .setCancelable(true);
                if (labels.length == 1) {
                    builder.setPositiveButton(labels[0],
                            (d, which) -> finishRequest(gen, request, 0, ""));
                } else if (labels.length == 2) {
                    builder.setPositiveButton(labels[0],
                            (d, which) -> finishRequest(gen, request, 0, ""));
                    builder.setNegativeButton(labels[1],
                            (d, which) -> finishRequest(gen, request, 1, ""));
                } else if (labels.length == 3) {
                    builder.setPositiveButton(labels[0],
                            (d, which) -> finishRequest(gen, request, 0, ""));
                    builder.setNeutralButton(labels[1],
                            (d, which) -> finishRequest(gen, request, 1, ""));
                    builder.setNegativeButton(labels[2],
                            (d, which) -> finishRequest(gen, request, 2, ""));
                } else {
                    builder.setItems(labels,
                            (d, which) -> finishRequest(gen, request, which, ""));
                }
                final AlertDialog dialog = builder.create();
                dialog.setOnCancelListener(d -> finishRequest(gen, request, -1, ""));
                dialog.setOnDismissListener(d -> finishRequest(gen, request, -1, ""));
                if (!attachDialog(request, dialog))
                    return;
                dialog.show();
            } catch (RuntimeException failure) {
                Log.e(TAG, "hostShowMessageBox failed", failure);
                finishRequest(gen, request, -1, "");
            }
        });
    }

    public void hostShowMenu(final long gen, final long request, final int x, final int y,
                             final String[] captions, final int[] types,
                             final boolean[] checked) {
        final RequestState state = new RequestState(KIND_MENU);
        synchronized (requests) {
            requests.put(request, state);
        }
        runOnUiThread(() -> {
            if (hostDestroyed || gen != hostGen || isFinishing() || isDestroyed()) {
                finishRequest(gen, request, -1, "");
                return;
            }
            if (!isRequestActive(request))
                return;
            try {
                final String[] source = captions == null ? new String[0] : captions;
                final ArrayList<String> labelList = new ArrayList<>();
                final ArrayList<Integer> indexList = new ArrayList<>();
                for (int i = 0; i < source.length; ++i) {
                    final String caption = source[i] == null ? "" : source[i];
                    final int type = (types != null && i < types.length) ? types[i] : 0;
                    final boolean isChecked = checked != null && i < checked.length && checked[i];
                    if (type == 3)
                        continue; // SEPARATOR: skipped and not clickable
                    final String label;
                    if (type == 2) {
                        label = caption + " ▸";
                    } else if (type == 1) {
                        label = (isChecked ? "[x] " : "[ ] ") + caption;
                    } else {
                        label = caption;
                    }
                    labelList.add(label);
                    indexList.add(i);
                }
                final String[] labels = labelList.toArray(new String[0]);
                final int[] originIndex = new int[indexList.size()];
                for (int i = 0; i < originIndex.length; ++i)
                    originIndex[i] = indexList.get(i);
                AlertDialog.Builder builder = new AlertDialog.Builder(this)
                        .setCancelable(true)
                        .setItems(labels, (d, which) -> {
                            if (which < 0 || which >= originIndex.length)
                                return;
                            finishRequest(gen, request, originIndex[which], "");
                        });
                final AlertDialog dialog = builder.create();
                dialog.setOnCancelListener(d -> finishRequest(gen, request, -1, ""));
                dialog.setOnDismissListener(d -> finishRequest(gen, request, -1, ""));
                if (!attachDialog(request, dialog))
                    return;
                dialog.show();
            } catch (RuntimeException failure) {
                Log.e(TAG, "hostShowMenu failed", failure);
                finishRequest(gen, request, -1, "");
            }
        });
    }

    public void hostShowFileDialog(final long gen, final long request, final int mode,
                                   final String title, final String initial) {
        final RequestState state = new RequestState(KIND_FILE);
        synchronized (requests) {
            requests.put(request, state);
        }
        runOnUiThread(() -> {
            if (hostDestroyed || gen != hostGen || isFinishing() || isDestroyed()) {
                finishRequest(gen, request, -1, "");
                return;
            }
            if (!isRequestActive(request))
                return;
            int code = nextFileRequestCode++;
            if (nextFileRequestCode >= 65000)
                nextFileRequestCode = FILE_REQUEST_BASE;
            try {
                Intent intent;
                if (mode == 1) {
                    intent = new Intent(Intent.ACTION_CREATE_DOCUMENT);
                    intent.addCategory(Intent.CATEGORY_OPENABLE);
                    intent.setType("*/*");
                    if (initial != null && !initial.isEmpty())
                        intent.putExtra(Intent.EXTRA_TITLE, initial);
                } else if (mode == 2) {
                    intent = new Intent(Intent.ACTION_OPEN_DOCUMENT_TREE);
                } else {
                    intent = new Intent(Intent.ACTION_OPEN_DOCUMENT);
                    intent.addCategory(Intent.CATEGORY_OPENABLE);
                    intent.setType("*/*");
                }
                synchronized (requests) {
                    fileRequests.put(code, request);
                }
                startActivityForResult(intent, code);
            } catch (RuntimeException failure) {
                Log.e(TAG, "hostShowFileDialog failed", failure);
                synchronized (requests) {
                    fileRequests.remove(code);
                }
                finishRequest(gen, request, -1, "");
            }
        });
    }

    @Override
    protected void onActivityResult(int requestCode, int resultCode, Intent data) {
        super.onActivityResult(requestCode, resultCode, data);
        final Long request;
        synchronized (requests) {
            request = fileRequests.remove(requestCode);
        }
        if (request == null)
            return;
        String uri = "";
        int code = -1;
        if (resultCode == RESULT_OK && data != null) {
            Uri dataUri = data.getData();
            if (dataUri != null) {
                uri = dataUri.toString();
                if (!uri.isEmpty())
                    code = 0;
            }
        }
        finishRequest(hostGen, request, code, uri);
    }

    public void hostShowIme(final long gen, final boolean show) {
        runOnUiThread(() -> {
            if (hostDestroyed || gen != hostGen || inputEdit == null)
                return;
            InputMethodManager imm = (InputMethodManager) getSystemService(
                    Context.INPUT_METHOD_SERVICE);
            if (show) {
                inputEdit.setFocusable(true);
                inputEdit.setFocusableInTouchMode(true);
                inputEdit.requestFocus();
                if (imm != null)
                    imm.showSoftInput(inputEdit, InputMethodManager.SHOW_IMPLICIT);
            } else if (imm != null) {
                imm.hideSoftInputFromWindow(inputEdit.getWindowToken(), 0);
            }
        });
    }

    public void hostDismissRequest(final long gen, final long request) {
        runOnUiThread(() -> {
            if (gen != hostGen)
                return;
            finishRequest(gen, request, -1, "");
        });
    }

    public void hostCancelAll(final long gen) {
        runOnUiThread(() -> {
            if (gen != hostGen)
                return;
            final ArrayList<Long> ids;
            synchronized (requests) {
                ids = new ArrayList<>(requests.keySet());
                fileRequests.clear();
            }
            for (long request : ids)
                finishRequest(gen, request, -1, "");
        });
    }

    public void hostRequestSoftwareOutput(final long gen) {
        runOnUiThread(() -> {
            if (hostDestroyed || gen == 0 || gen != hostGen
                    || isFinishing() || isDestroyed())
                return;
            addSurfaceView();
            if (gpuOutput != null) {
                if (Build.VERSION.SDK_INT >= 29)
                    Api29Outputs.detach(gpuOutput);
                gpuOutput = null;
            }
            if (softwareOutput == null)
                softwareOutput = SoftwareOutput.bind(surfaceView);
        });
    }

    // ------------------------------------------------------------------
    // Test-only automatic driving hooks
    // ------------------------------------------------------------------

    private void scheduleTestHooks() {
        String drive = getIntent().getStringExtra("autoDrive");
        if (drive == null && getIntent().getBooleanExtra("autoDrive", false))
            drive = "dialogs";
        boolean imeScheduled = false;
        if (drive != null) {
            switch (drive) {
                case "dialogs":
                    ui.postDelayed(() -> driveClick(
                            new String[] {"OK", "Cancel", "Right"}, 0), 1200);
                    break;
                case "submenu":
                    ui.postDelayed(() -> {
                        if (hostDestroyed || isFinishing() || isDestroyed())
                            return;
                        dispatchKeyEvent(new KeyEvent(KeyEvent.ACTION_DOWN,
                                KeyEvent.KEYCODE_F1));
                        dispatchKeyEvent(new KeyEvent(KeyEvent.ACTION_UP,
                                KeyEvent.KEYCODE_F1));
                        driveClick(new String[] {"Parent", "Leaf"}, 0);
                    }, 2200);
                    break;
                case "menu":
                    ui.postDelayed(() -> driveClick(
                            new String[] {"Parent", "Leaf"}, 0), 800);
                    break;
                case "ime":
                    imeScheduled = true;
                    ui.postDelayed(this::runImeSequence, 2500);
                    break;
                case "touch2":
                    ui.postDelayed(this::runTouch2Sequence, 2500);
                    break;
                default:
                    break;
            }
        }
        if (!imeScheduled && getIntent().getBooleanExtra("imeTest", false))
            ui.postDelayed(this::runImeSequence, 2500);
        if (getIntent().getBooleanExtra("destroy", false)) {
            int delay = getIntent().getIntExtra("destroyDelayMs", 3500);
            if (delay < 0)
                delay = 0;
            ui.postDelayed(() -> {
                if (!isFinishing() && !isDestroyed())
                    finish();
            }, delay);
        }
    }

    private static boolean textMatches(TextView view, String label) {
        CharSequence text = view.getText();
        if (text == null)
            return false;
        final String value = text.toString();
        if (label.equalsIgnoreCase(value))
            return true;
        // Submenu captions are decorated with a trailing " ▸" marker.
        return value.length() > label.length()
                && value.regionMatches(true, 0, label, 0, label.length())
                && value.charAt(label.length()) == ' ';
    }

    private boolean clickView(View view, String label) {
        if (view == null || !view.isShown())
            return false;
        if (view instanceof TextView && textMatches((TextView) view, label)) {
            if (view instanceof Button)
                return view.performClick();
            View row = view;
            while (row.getParent() instanceof View) {
                if (row.getParent() instanceof AdapterView) {
                    AdapterView<?> list = (AdapterView<?>) row.getParent();
                    int index = list.getPositionForView(row);
                    return index >= 0
                            && list.performItemClick(row, index,
                                    list.getItemIdAtPosition(index));
                }
                row = (View) row.getParent();
            }
        }
        if (view instanceof ViewGroup) {
            ViewGroup group = (ViewGroup) view;
            for (int i = 0; i < group.getChildCount(); ++i) {
                if (clickView(group.getChildAt(i), label))
                    return true;
            }
        }
        return false;
    }

    private void driveClick(final String[] labels, final int index) {
        if (hostDestroyed || isFinishing() || isDestroyed())
            return;
        if (index >= labels.length)
            return;
        if (Build.VERSION.SDK_INT < 29)
            return;
        boolean clicked = false;
        for (View windowRoot : android.view.inspector.WindowInspector.getGlobalWindowViews()) {
            if (clickView(windowRoot, labels[index])) {
                clicked = true;
                break;
            }
        }
        final int next = clicked ? index + 1 : index;
        ui.postDelayed(() -> driveClick(labels, next), 180);
    }

    private void runImeSequence() {
        if (hostDestroyed || isFinishing() || isDestroyed() || inputEdit == null)
            return;
        final long gen = hostGen;
        if (gen == 0)
            return;
        EditorInfo info = new EditorInfo();
        info.inputType = inputEdit.getInputType();
        info.imeOptions = inputEdit.getImeOptions();
        InputConnection connection = inputEdit.onCreateInputConnection(info);
        if (connection == null)
            connection = new HostInputConnection(new BaseInputConnection(inputEdit, true));
        connection.commitText("中文テスト", 1);
        connection.setComposingText("変換", 1);
        connection.commitText("変換", 1);
        connection.deleteSurroundingText(1, 0);
        Log.i(TAG, "imeTest sequence sent");
    }

    private MotionEvent makeTouchEvent(long downTime, long eventTime, int action,
                                       int[] ids, float[] xs, float[] ys, int deviceId) {
        MotionEvent.PointerProperties[] props = new MotionEvent.PointerProperties[ids.length];
        MotionEvent.PointerCoords[] coords = new MotionEvent.PointerCoords[ids.length];
        for (int i = 0; i < ids.length; ++i) {
            MotionEvent.PointerProperties prop = new MotionEvent.PointerProperties();
            prop.id = ids[i];
            prop.toolType = MotionEvent.TOOL_TYPE_FINGER;
            props[i] = prop;
            MotionEvent.PointerCoords coord = new MotionEvent.PointerCoords();
            coord.x = xs[i];
            coord.y = ys[i];
            coord.pressure = 1f;
            coord.size = 1f;
            coords[i] = coord;
        }
        return MotionEvent.obtain(downTime, eventTime, action, ids.length, props, coords, 0, 0,
                1f, 1f, deviceId, 0, InputDevice.SOURCE_TOUCHSCREEN, 0);
    }

    private void dispatchSyntheticTouch(long downTime, long eventTime, int action,
                                        int[] ids, float[] xs, float[] ys) {
        MotionEvent event = makeTouchEvent(downTime, eventTime, action, ids, xs, ys, 0);
        try {
            dispatchTouchEvent(event);
        } finally {
            event.recycle();
        }
    }

    private void runTouch2Sequence() {
        if (hostDestroyed || isFinishing() || isDestroyed())
            return;
        View view = (root != null && root.getWidth() > 0) ? root : null;
        if (view == null && getWindow() != null)
            view = getWindow().getDecorView();
        if (view == null)
            return;
        final int w = view.getWidth();
        final int h = view.getHeight();
        if (w <= 0 || h <= 0)
            return;
        final float cx = w / 2f;
        final float cy = h / 2f;
        final long t = SystemClock.uptimeMillis();
        final int pointerDown = MotionEvent.ACTION_POINTER_DOWN
                | (1 << MotionEvent.ACTION_POINTER_INDEX_SHIFT);
        final int pointerUp = MotionEvent.ACTION_POINTER_UP
                | (1 << MotionEvent.ACTION_POINTER_INDEX_SHIFT);
        dispatchSyntheticTouch(t, t, MotionEvent.ACTION_DOWN,
                new int[] {0}, new float[] {cx}, new float[] {cy});
        dispatchSyntheticTouch(t, t, pointerDown,
                new int[] {0, 1}, new float[] {cx, cx}, new float[] {cy, cy});
        dispatchSyntheticTouch(t, t + 16, pointerUp,
                new int[] {0, 1}, new float[] {cx, cx}, new float[] {cy, cy});
        dispatchSyntheticTouch(t, t + 16, MotionEvent.ACTION_UP,
                new int[] {0}, new float[] {cx}, new float[] {cy});
        final long t2 = t + 100;
        dispatchSyntheticTouch(t2, t2, MotionEvent.ACTION_DOWN,
                new int[] {0}, new float[] {cx}, new float[] {cy});
        dispatchSyntheticTouch(t2, t2 + 16, MotionEvent.ACTION_CANCEL,
                new int[] {0}, new float[] {cx}, new float[] {cy});
        Log.i(TAG, "touch2 sequence sent");
    }
}
