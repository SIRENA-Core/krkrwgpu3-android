package org.tvp.wgputest;

import android.content.Context;
import android.graphics.PixelFormat;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.os.SystemClock;
import android.util.Log;
import android.view.Surface;
import android.view.SurfaceControl;
import android.view.SurfaceHolder;
import android.view.View;
import org.libsdl3.app.SDLActivity;
import org.libsdl3.app.SDLSurface;

public final class Probe extends SDLActivity {
    private static native long beginOutput(Surface output, int width, int height);
    private static native void endOutput(long generation);
    private static native int checkpoint();
    private static native void activityGone();
    private static native void fallbackReady();

    private final Handler ui = new Handler(Looper.getMainLooper());
    private Runnable detach;
    private boolean fallback;
    private int completed;
    private int finishAt;

    @Override
    protected String[] getArguments() {
        return new String[] {Integer.toString(finishAt)};
    }

    @Override
    protected String[] getLibraries() {
        return new String[] {"SDL3", "surfaceprobe"};
    }

    @Override
    protected boolean joinSDLThreadOnDestroy() {
        return fallback;
    }

    @Override
    protected SDLSurface createSDLSurface(Context context) {
        return new SDLSurface(context) {
            { detach = this::revoke; }

            private long generation;
            private SurfaceControl child;
            private int width, height;

            private void revoke() {
                if (child == null) return;
                long start = SystemClock.elapsedRealtime();
                endOutput(generation);
                try (SurfaceControl.Transaction tx = new SurfaceControl.Transaction()) {
                    tx.setVisibility(child, false).reparent(child, null).apply();
                }
                child.release();
                child = null;
                Log.i("SurfaceProbe", "detach " + generation + " ms=" +
                        (SystemClock.elapsedRealtime() - start));
                generation = 0;
            }

            @Override
            public void surfaceChanged(SurfaceHolder holder, int format, int w, int h) {
                if (w != width || h != height || w <= 0 || h <= 0) revoke();
                super.surfaceChanged(holder, format, w, h);
                if (fallback || child != null || !mIsSurfaceReady || w <= 0 || h <= 0) return;
                width = w;
                height = h;
                child = new SurfaceControl.Builder().setName("R5 Vulkan")
                        .setBufferSize(w, h).setFormat(PixelFormat.RGBA_8888).build();
                try (SurfaceControl.Transaction tx = new SurfaceControl.Transaction()) {
                    tx.reparent(child, getSurfaceControl()).setLayer(child, 1).setVisibility(child, true).apply();
                }
                Surface output = new Surface(child);
                generation = beginOutput(output, w, h);
                // Native retains the wrapper until the final swapchain access.
                if (generation == 0) {
                    output.release();
                    revoke();
                    Log.e("SurfaceProbe", "attach failed");
                    finish();
                }
            }

            @Override
            public void surfaceDestroyed(SurfaceHolder holder) {
                revoke();
                super.surfaceDestroyed(holder);
            }
        };
    }

    private void advance() {
        if (isFinishing() || isDestroyed()) return;
        int phase = checkpoint();
        if (phase == -1) {
            fallback = true;
            detach.run();
            fallbackReady();
            return;
        }
        if (phase > completed) {
            completed = phase;
            if (phase == finishAt) {
                finish();
                return;
            }
            mSurface.setVisibility(View.INVISIBLE);
            ui.postDelayed(() -> mSurface.setVisibility(View.VISIBLE), 100);
        }
        ui.postDelayed(this::advance, 25);
    }

    @Override
    protected void onCreate(Bundle state) {
        finishAt = getIntent().getIntExtra("finishAt", 4);
        if (finishAt < 1 || finishAt > 9) finishAt = 4;
        super.onCreate(state);
        if (mBrokenLibraries || mSurface == null) return;
        ui.postDelayed(this::advance, 100);
        ui.postDelayed(this::finish, 18000);
    }

    @Override
    protected void onDestroy() {
        ui.removeCallbacksAndMessages(null);
        long start = SystemClock.elapsedRealtime();
        super.onDestroy();
        Log.i("SurfaceProbe", "destroy returned ms=" + (SystemClock.elapsedRealtime() - start));
        if (!mBrokenLibraries) activityGone();
    }
}
