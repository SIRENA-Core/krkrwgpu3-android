package org.tvp.wgpu;

import android.util.Log;
import android.view.Surface;
import android.view.SurfaceView;

/** For the arm64 wgpu game build only. Register before the first Surface callback. */
public final class EngineOutput implements OutputLayer.Consumer {
    private static native boolean offer(long generation, Surface surface, int width, int height);
    private static native void withdraw(long generation);

    public static void bind(SurfaceView parent) {
        new OutputLayer(parent, new EngineOutput());
    }

    @Override public void attach(long id, Surface surface, int width, int height) {
        boolean accepted = false;
        try {
            accepted = offer(id, surface, width, height);
        } catch (UnsatisfiedLinkError ignored) {
            // Non-wgpu kernels keep the parent SurfaceView; the engine falls back to software.
        }
        Log.i("KRWgpu", "EngineOutput attach generation=" + id + " " + width + "x" + height
                + " accepted=" + accepted);
        if (!accepted) surface.release();
    }

    @Override public void revoke(long id) {
        try {
            withdraw(id);
        } catch (UnsatisfiedLinkError ignored) {
        }
        Log.i("KRWgpu", "EngineOutput revoke generation=" + id);
    }
}
