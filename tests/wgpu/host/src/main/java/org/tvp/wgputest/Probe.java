package org.tvp.wgputest;

import android.content.Context;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.view.SurfaceHolder;
import android.view.View;
import org.libsdl3.app.SDLActivity;
import org.libsdl3.app.SDLSurface;

public final class Probe extends SDLActivity {
    private static native long beginOutput();
    private static native void endOutput(long generation);

    @Override
    protected String[] getLibraries() {
        return new String[] {"SDL3", "surfaceprobe"};
    }

    @Override
    protected SDLSurface createSDLSurface(Context context) {
        return new SDLSurface(context) {
            private long generation;

            @Override
            public void surfaceChanged(SurfaceHolder holder, int format, int w, int h) {
                super.surfaceChanged(holder, format, w, h);
                if (generation == 0 && mIsSurfaceReady && w > 0 && h > 0) {
                    generation = beginOutput();
                }
            }

            @Override
            public void surfaceDestroyed(SurfaceHolder holder) {
                // No SDL activity lock while invalidating the old native window.
                if (generation != 0) endOutput(generation);
                generation = 0;
                super.surfaceDestroyed(holder);
            }
        };
    }

    @Override
    protected void onCreate(Bundle state) {
        super.onCreate(state);
        Handler ui = new Handler(Looper.getMainLooper());
        View surface = mSurface;
        if (surface == null) return;
        ui.postDelayed(() -> surface.setVisibility(View.INVISIBLE), 3500);
        ui.postDelayed(() -> surface.setVisibility(View.VISIBLE), 4600);
        ui.postDelayed(this::finish, 8500);
    }
}
