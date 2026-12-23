package org.tvp.wgpu;

import android.util.Log;
import android.view.Surface;
import android.view.SurfaceHolder;
import android.view.SurfaceView;
import java.util.concurrent.atomic.AtomicLong;

/**
 * Presents the CPU software compositor through a SurfaceView surface without
 * SurfaceControl, so it works below API 29. The SurfaceHolder owns the Surface;
 * this class never calls Surface.release().
 */
public final class SoftwareOutput implements SurfaceHolder.Callback {
    private static final AtomicLong NEXT_ID = new AtomicLong();

    private static native boolean offer(long generation, Surface surface, int width, int height);
    private static native void withdraw(long generation);

    private final SurfaceView parent;
    private Surface currentSurface;
    private int width;
    private int height;
    private long generation;
    private boolean detached;

    private SoftwareOutput(SurfaceView parent) {
        this.parent = parent;
    }

    /** Registers callbacks and offers an already-valid surface immediately. */
    public static SoftwareOutput bind(SurfaceView parent) {
        SoftwareOutput output = new SoftwareOutput(parent);
        parent.getHolder().addCallback(output);
        output.attachFromView();
        return output;
    }

    /** Removes callbacks and withdraws the current generation without releasing the Surface. */
    public synchronized void detach() {
        detached = true;
        parent.getHolder().removeCallback(this);
        revokeLocked();
    }

    private synchronized void attachFromView() {
        if (detached) return;
        Surface surface = parent.getHolder().getSurface();
        int w = parent.getWidth();
        int h = parent.getHeight();
        if (surface != null && surface.isValid() && w > 0 && h > 0) {
            attachLocked(surface, w, h);
        }
    }

    @Override
    public synchronized void surfaceCreated(SurfaceHolder holder) {
        if (detached) return;
        Surface surface = holder.getSurface();
        int w = parent.getWidth();
        int h = parent.getHeight();
        if (surface != null && surface.isValid() && w > 0 && h > 0) {
            attachLocked(surface, w, h);
        }
    }

    @Override
    public synchronized void surfaceChanged(SurfaceHolder holder, int format, int w, int h) {
        if (detached) return;
        Surface surface = holder.getSurface();
        if (surface != null && surface.isValid() && w > 0 && h > 0) {
            attachLocked(surface, w, h);
        }
    }

    @Override
    public synchronized void surfaceDestroyed(SurfaceHolder holder) {
        if (detached) return;
        revokeLocked();
    }

    private void attachLocked(Surface surface, int w, int h) {
        if (surface == null || !surface.isValid() || w <= 0 || h <= 0) return;
        if (generation > 0 && surface == currentSurface && w == width && h == height) return;
        if (generation > 0) revokeLocked();
        long id = NEXT_ID.incrementAndGet();
        boolean accepted = false;
        try {
            accepted = offer(id, surface, w, h);
        } catch (UnsatisfiedLinkError ignored) {
            // Kernels without the software presenter reject the offer without crashing.
        }
        if (accepted) {
            generation = id;
            currentSurface = surface;
            width = w;
            height = h;
        } else {
            generation = 0;
            currentSurface = null;
            width = 0;
            height = 0;
        }
        Log.i("KRKRWGPU3", "SoftwareOutput attach generation=" + id + " " + w + "x" + h
                + " accepted=" + accepted);
    }

    private void revokeLocked() {
        long id = generation;
        generation = 0;
        currentSurface = null;
        width = 0;
        height = 0;
        if (id > 0) {
            withdrawQuiet(id);
            Log.i("KRKRWGPU3", "SoftwareOutput revoke generation=" + id);
        }
    }

    private static void withdrawQuiet(long id) {
        if (id <= 0) return;
        try {
            withdraw(id);
        } catch (UnsatisfiedLinkError ignored) {
        }
    }
}
