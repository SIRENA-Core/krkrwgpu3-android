package org.tvp.nativewgpu;

import android.app.Activity;
import android.os.Bundle;
import android.os.Handler;
import android.os.HandlerThread;
import android.util.Log;
import android.view.MotionEvent;
import android.view.Surface;
import android.view.SurfaceView;
import org.tvp.wgpu.OutputLayer;

public final class Probe extends Activity implements OutputLayer.Consumer {
    static { System.loadLibrary("nativeprobe"); }
    private static native long open(Surface output, int width, int height);
    private static native int draw(long handle, int quadrant);
    private static native void close(long handle);

    private final HandlerThread owner = new HandlerThread("TVP Output");
    private Handler worker;
    private OutputLayer output;
    private volatile long active;
    private long handle;
    private Surface held;

    @Override protected void onCreate(Bundle state) {
        super.onCreate(state);
        owner.start();
        worker = new Handler(owner.getLooper());
        SurfaceView view = new SurfaceView(this);
        output = new OutputLayer(view, this);
        view.setOnTouchListener((v, e) -> {
            if (e.getActionMasked() == MotionEvent.ACTION_DOWN) {
                long id = active;
                int q = (e.getX() < v.getWidth()/2f ? 0 : 1)
                        + (e.getY() < v.getHeight()/2f ? 0 : 2);
                if (id != 0) worker.post(() -> render(id, q));
            }
            return true;
        });
        setContentView(view);
    }

    @Override public void attach(long id, Surface surface, int w, int h) {
        active = id;
        worker.post(() -> {
            held = surface;
            if (active != id) return;
            handle = open(surface, w, h);
            render(id, -1);
        });
    }

    private void render(long id, int q) {
        for (int i = 0; i < 3 && active == id; ++i) {
            int result = handle == 0 ? -1 : draw(handle, q);
            if (result == 1) {
                Log.i("NativeProbe", "present " + id + " " + q);
                return;
            }
            if (result < 0) break;
        }
        if (active == id) {
            Log.e("NativeProbe", "failed " + id);
            runOnUiThread(this::finish);
        }
    }

    @Override public void revoke(long id) {
        active = 0;
        worker.post(() -> {
            if (handle != 0) close(handle);
            handle = 0;
            held.release();
            held = null;
            Log.i("NativeProbe", "closed " + id);
        });
    }

    @Override protected void onDestroy() {
        output.detach();
        owner.quitSafely();
        super.onDestroy();
    }
}
