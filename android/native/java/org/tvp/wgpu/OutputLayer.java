package org.tvp.wgpu;

import android.graphics.PixelFormat;
import android.view.Surface;
import android.view.SurfaceControl;
import android.view.SurfaceHolder;
import android.view.SurfaceView;
import java.util.concurrent.atomic.AtomicLong;

/** API 29+. The consumer owns each Surface until its swapchain has been destroyed. */
public final class OutputLayer implements SurfaceHolder.Callback {
    public interface Consumer {
        void attach(long id, Surface surface, int width, int height);
        void revoke(long id);
    }

    private static final AtomicLong NEXT_ID = new AtomicLong();
    private final SurfaceView parent;
    private final Consumer consumer;
    private SurfaceControl child;
    private long generation;
    private int width, height;

    public OutputLayer(SurfaceView parent, Consumer consumer) {
        this.parent = parent;
        this.consumer = consumer;
        parent.getHolder().addCallback(this);
    }

    @Override public void surfaceCreated(SurfaceHolder holder) {}

    @Override public void surfaceChanged(SurfaceHolder holder, int format, int w, int h) {
        if (child != null && width == w && height == h) return;
        detach();
        if (w <= 0 || h <= 0) return;
        width = w;
        height = h;
        child = new SurfaceControl.Builder().setName("TVP wgpu")
                .setBufferSize(w, h).setFormat(PixelFormat.RGBA_8888).build();
        try (SurfaceControl.Transaction tx = new SurfaceControl.Transaction()) {
            tx.reparent(child, parent.getSurfaceControl()).setLayer(child, 1).setVisibility(child, true).apply();
        }
        generation = NEXT_ID.incrementAndGet();
        consumer.attach(generation, new Surface(child), w, h);
    }

    @Override public void surfaceDestroyed(SurfaceHolder holder) {
        detach();
    }

    public void detach() {
        if (child == null) return;
        consumer.revoke(generation);
        try (SurfaceControl.Transaction tx = new SurfaceControl.Transaction()) {
            tx.setVisibility(child, false).reparent(child, null).apply();
        }
        child.release();
        child = null;
    }
}
