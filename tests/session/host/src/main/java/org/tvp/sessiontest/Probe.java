package org.tvp.sessiontest;

import android.os.Bundle;
import android.view.KeyEvent;
import android.view.View;
import android.view.ViewGroup;
import android.widget.AdapterView;
import android.widget.Button;
import android.widget.TextView;
import android.os.SystemClock;
import android.view.InputDevice;
import android.view.MotionEvent;
import android.os.Handler;
import android.os.Looper;
import org.tvp.krkrwgpu3.KRKRActivity;

import java.io.File;
import java.util.ArrayList;

/** Debug-only SDK host. Only run files in the test package's private directory. */
public final class Probe extends KRKRActivity {
    private boolean traceResume;
    private boolean resumedOnce;
    private boolean suppressEngineOutput;

    @Override
    protected boolean shouldBindEngineOutput() {
        return !suppressEngineOutput;
    }

    @Override
    protected void onResume() {
        long start = SystemClock.elapsedRealtime();
        super.onResume();
        if (traceResume && resumedOnce && mSurface != null) {
            android.util.Log.i("KRResume", "resumeMs=" + (SystemClock.elapsedRealtime() - start));
            new ResumeTrace(mSurface).run();
        }
        resumedOnce = true;
    }

    @Override
    protected void onCreate(Bundle state) {
        String test = getIntent().getStringExtra("test");
        suppressEngineOutput = "wgpu-no-output".equals(test);
        String renderer = getIntent().getStringExtra("renderer");
        if (!"software".equals(renderer) && !"vulkan".equals(renderer) && !"wgpu".equals(renderer)
                && !"default".equals(renderer))
            renderer = "opengl";
        String path = new File(getFilesDir(), "fixture").getAbsolutePath() + "/";
        ArrayList<String> argList = new ArrayList<>();
        // rawargs: String[] of raw game arguments. @fixture expands to the
        // private fixture directory (with trailing slash), @savedata expands to
        // fixture/savedata. Nothing is appended; omitted rawargs keeps defaults.
        String[] rawArgs = getIntent().getStringArrayExtra("rawargs");
        if (rawArgs != null) {
            for (String arg : rawArgs) {
                if (arg == null)
                    continue;
                argList.add(arg.replace("@fixture", path).replace("@savedata", path + "savedata"));
            }
        } else {
            argList.add(path);
            if (!"default".equals(renderer))
                argList.add("-render=" + renderer);
            argList.add("-savedir=" + path + "savedata");
            if ("vulkan".equals(renderer) && "B-cas".equals(test))
                argList.add("-vkfilter=cas");
        }
        String[] arguments = argList.toArray(new String[0]);
        if (getIntent().getBooleanExtra("array", false)) {
            getIntent().putExtra(EXTRA_GAME_ARGS, arguments);
        } else {
            getIntent().putStringArrayListExtra(EXTRA_GAME_ARGS, argList);
        }
        traceResume = getIntent().getBooleanExtra("traceResume", false);
        super.onCreate(state);
        Handler ui = new Handler(Looper.getMainLooper());
        if ("dialogs".equals(test)) {
            ui.postDelayed(() -> drive(new String[] {"OK", "Cancel", "Right"}, 0), 1000);
        }
        if ("submenu".equals(test)) {
            ui.postDelayed(() -> {
                if (isFinishing()) return;
                onNativeKeyDown(KeyEvent.KEYCODE_F1);
                onNativeKeyUp(KeyEvent.KEYCODE_F1);
                drive(new String[] {"Parent", "Leaf"}, 0);
            }, 2500);
        }
        if (getIntent().getBooleanExtra("touch", false)) {
            for (int i = 0; i < 4; i++) {
                final int index = i;
                new Handler(Looper.getMainLooper()).postDelayed(() -> {
                    if (isFinishing() || mSurface == null) return;
                    float w = mSurface.getWidth(), h = mSurface.getHeight();
                    float scale = Math.min(w / 640, h / 360);
                    float x = w / 2 + (index % 2 == 0 ? -280 : 280) * scale;
                    float y = h / 2 + (index < 2 ? -150 : 150) * scale;
                    long now = SystemClock.uptimeMillis();
                    for (int action : new int[] {MotionEvent.ACTION_DOWN, MotionEvent.ACTION_UP}) {
                        MotionEvent event = MotionEvent.obtain(now, now, action, x, y, 0);
                        event.setSource(InputDevice.SOURCE_TOUCHSCREEN);
                        mSurface.dispatchTouchEvent(event);
                        event.recycle();
                    }
                }, 3200 + i * 200);
            }
        }
        if (getIntent().getBooleanExtra("destroy", false)) {
            boolean extended = "dialogs".equals(test) || "submenu".equals(test);
            int timeout = getIntent().getBooleanExtra("touch", false) ? 4600 : 2500;
            ui.postDelayed(this::finish, extended ? 5500 : timeout);
        }
    }

    private static boolean textMatches(TextView view, String label) {
        CharSequence value = ((TextView) view).getText();
        if (value == null)
            return false;
        String text = value.toString();
        if (label.contentEquals(text))
            return true;
        // HostUiBridge decorates submenu captions with a trailing " ▸" marker.
        return text.length() > label.length()
                && text.regionMatches(false, 0, label, 0, label.length())
                && text.charAt(label.length()) == ' ';
    }

    private boolean click(View view, String label) {
        if (!view.isShown()) return false;
        if (view instanceof TextView && textMatches((TextView) view, label)) {
            if (view instanceof Button) return view.performClick();
            View row = view;
            while (row.getParent() instanceof View) {
                if (row.getParent() instanceof AdapterView) {
                    AdapterView<?> list = (AdapterView<?>) row.getParent();
                    int index = list.getPositionForView(row);
                    return index >= 0 && list.performItemClick(row, index, list.getItemIdAtPosition(index));
                }
                row = (View) row.getParent();
            }
        }
        if (view instanceof ViewGroup) {
            ViewGroup group = (ViewGroup) view;
            for (int i = 0; i < group.getChildCount(); i++) {
                if (click(group.getChildAt(i), label)) return true;
            }
        }
        return false;
    }

    private void drive(String[] labels, int index) {
        if (isFinishing() || index == labels.length) return;
        if (android.os.Build.VERSION.SDK_INT < 29) return;
        boolean clicked = false;
        for (View root : android.view.inspector.WindowInspector.getGlobalWindowViews()) {
            if (click(root, labels[index])) {
                clicked = true;
                break;
            }
        }
        int next = clicked ? index + 1 : index;
        new Handler(Looper.getMainLooper()).postDelayed(() -> drive(labels, next), 180);
    }
}
