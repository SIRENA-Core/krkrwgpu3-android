package org.tvp.sessiontest;

import android.os.Bundle;
import android.os.SystemClock;
import android.view.InputDevice;
import android.view.MotionEvent;
import android.os.Handler;
import android.os.Looper;
import org.tvp.krkrsdl3.KRKRActivity;

import java.io.File;
import java.util.ArrayList;
import java.util.Arrays;

/** Debug-only SDK host. Only run files in the test package's private directory. */
public final class Probe extends KRKRActivity {
    @Override
    protected void onCreate(Bundle state) {
        String renderer = getIntent().getStringExtra("renderer");
        if (!"software".equals(renderer) && !"vulkan".equals(renderer)) renderer = "opengl";
        String path = new File(getFilesDir(), "fixture").getAbsolutePath() + "/";
        String[] arguments = {path, "-render=" + renderer, "-savedir=" + path + "savedata"};
        if (getIntent().getBooleanExtra("array", false)) {
            getIntent().putExtra(EXTRA_GAME_ARGS, arguments);
        } else {
            getIntent().putStringArrayListExtra(EXTRA_GAME_ARGS, new ArrayList<>(Arrays.asList(arguments)));
        }
        super.onCreate(state);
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
            new Handler(Looper.getMainLooper()).postDelayed(this::finish, getIntent().getBooleanExtra("touch", false) ? 4600 : 2500);
        }
    }
}
