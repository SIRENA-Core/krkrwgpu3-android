package org.tvp.sessiontest;

import android.graphics.Bitmap;
import android.os.Handler;
import android.os.Looper;
import android.os.SystemClock;
import android.util.Log;
import android.view.PixelCopy;
import android.view.SurfaceView;

/** Sample only the test SurfaceView, never write a bitmap or game text. */
final class ResumeTrace implements Runnable {
    private final Handler ui = new Handler(Looper.getMainLooper());
    private final SurfaceView view;
    private final Bitmap bitmap = Bitmap.createBitmap(64, 40, Bitmap.Config.ARGB_8888);
    private final int[] pixels = new int[64 * 40];
    private final long start = SystemClock.elapsedRealtime();
    private int empty, invalid, other, dark, good;
    private long first = -1, firstLit = -1;

    ResumeTrace(SurfaceView view) {
        this.view = view;
    }

    @Override
    public void run() {
        if (SystemClock.elapsedRealtime() - start >= 1500) {
            Log.i("KRResume", "empty=" + empty + " invalid=" + invalid + " other=" + other
                    + " dark=" + dark + " lit=" + good + " first=" + first + " firstLit=" + firstLit);
            return;
        }
        try {
            PixelCopy.request(view, bitmap, this::sample, ui);
        } catch (IllegalArgumentException unavailable) {
            sample(PixelCopy.ERROR_SOURCE_INVALID);
        }
    }

    private void sample(int result) {
        if (result == PixelCopy.SUCCESS) {
            long elapsed = SystemClock.elapsedRealtime() - start;
            if (first < 0) first = elapsed;
            bitmap.getPixels(pixels, 0, 64, 0, 0, 64, 40);
            int black = 0;
            for (int y = 10; y < 30; ++y) {
                for (int x = 16; x < 48; ++x) {
                    int c = pixels[y * 64 + x];
                    if (77 * ((c >> 16) & 255) + 150 * ((c >> 8) & 255) + 29 * (c & 255)
                            <= 8 * 256) ++black;
                }
            }
            if (black >= 628) {
                ++dark;
            } else {
                if (firstLit < 0) firstLit = elapsed;
                ++good;
            }
        } else if (result == PixelCopy.ERROR_SOURCE_NO_DATA) {
            ++empty;
        } else if (result == PixelCopy.ERROR_SOURCE_INVALID) {
            ++invalid;
        } else {
            ++other;
        }
        ui.postDelayed(this, 8);
    }
}
