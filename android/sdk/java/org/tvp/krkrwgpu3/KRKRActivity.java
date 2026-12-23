package org.tvp.krkrwgpu3;

import android.content.Intent;
import android.content.pm.ActivityInfo;
import android.content.res.AssetManager;
import android.os.Build;
import android.os.Bundle;
import android.util.Log;
import android.view.View;

import org.libsdl3.app.SDLActivity;
import org.tvp.wgpu.EngineOutput;

import java.util.ArrayList;
import java.util.Objects;

public class KRKRActivity extends SDLActivity {
    public static final String EXTRA_GAME_ARGS = "gameargs";
    private ArrayList<String> m_gameargs;

    // override sdl functions
    static {
        System.loadLibrary("SDL3");
        System.loadLibrary("krkrwgpu3");
    }

    @Override
    protected String[] getLibraries() {
        return new String[] {
                "SDL3",
                "krkrwgpu3"
        };
    }

    @Override
    protected String[] getArguments() {
        if (m_gameargs == null)
            m_gameargs = readGameArgs(getIntent());
        if (m_gameargs != null && !m_gameargs.isEmpty())
            return m_gameargs.toArray(new String[0]);
        return new String[] { "" };
    }

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        SDLActivity.nativeSetenv("SDL_ANDROID_ALLOW_RECREATE_ACTIVITY", "1");
        m_gameargs = readGameArgs(getIntent());
        Log.i("KRKRActivity", "launch args=" + m_gameargs);
        super.onCreate(savedInstanceState);
        setNativeAssetManager(getAssets());
        this.fullscreen();
        RendererArgs.Selection selection = RendererArgs.select(m_gameargs, "wgpu");
        boolean bind = shouldBindEngineOutput() && requestsWgpuOutput();
        Log.i("KRKRActivity", "renderer requested="
                + (selection.requested == null ? "(none)" : selection.requested)
                + " effective=" + selection.effective + " bind=" + bind);
        if (bind) {
            try {
                EngineOutput.bind(mSurface);
            } catch (Throwable t) {
                Log.w("KRKRActivity", "wgpu output binding failed", t);
            }
        }
    }

    /** Subclasses that attach EngineOutput themselves can opt out of the automatic binding. */
    protected boolean shouldBindEngineOutput() {
        return true;
    }

    private boolean requestsWgpuOutput() {
        if (Build.VERSION.SDK_INT < 29 || mSurface == null)
            return false;
        return "wgpu".equals(RendererArgs.select(m_gameargs, "wgpu").effective);
    }

    private ArrayList<String> readGameArgs(Intent intent) {
        if (intent == null)
            return null;
        ArrayList<String> args = intent.getStringArrayListExtra(EXTRA_GAME_ARGS);
        if (args != null)
            return args;
        String[] arr = intent.getStringArrayExtra(EXTRA_GAME_ARGS);
        if (arr == null)
            return null;
        args = new ArrayList<>();
        for (String item : arr) {
            if (item != null)
                args.add(item);
        }
        return args;
    }

    @Override
    protected void onResume() {
        super.onResume();
        this.fullscreen();
    }

    public void onWindowFocusChanged (boolean hasFocus) {
        if(hasFocus) this.fullscreen();
    }

    private void fullscreen() {
        View decorView = getWindow().getDecorView();
        int uiOptions = View.SYSTEM_UI_FLAG_HIDE_NAVIGATION | View.SYSTEM_UI_FLAG_LAYOUT_HIDE_NAVIGATION | View.SYSTEM_UI_FLAG_FULLSCREEN ;
        decorView.setSystemUiVisibility(uiOptions);
        try {
            Objects.requireNonNull(this.getSupportActionBar()).hide();
        }
        catch (NullPointerException ignored){}
        setRequestedOrientation(ActivityInfo.SCREEN_ORIENTATION_LANDSCAPE);
    }

    @Override
    protected void onPause() {
        if (isFinishing()) stopSession();
        super.onPause();
    }

    private void stopSession() {
        if (SDLActivity.getContext() == this) {
            try {
                nativeRequestStop();
            } catch (UnsatisfiedLinkError legacy) {
                Log.d("KRKRActivity", "Legacy kernel without nativeRequestStop");
            }
            HostUiBridge.cancelAll(this);
        }
    }

    @Override
    protected void onActivityResult(int requestCode, int resultCode, Intent data) {
        if (HostUiBridge.onActivityResult(this, requestCode, resultCode, data))
            return;
        super.onActivityResult(requestCode, resultCode, data);
    }

    @Override
    protected void onDestroy() {
        stopSession();
        HostUiBridge.cancelAll(this);
        try {
            nativeReleaseHost();
        } catch (UnsatisfiedLinkError legacy) {
            Log.d("KRKRActivity", "Legacy kernel without nativeReleaseHost");
        }
        super.onDestroy();
    }

    private static native void nativeRequestStop();
    private native void nativeReleaseHost();

    public native void setNativeAssetManager(AssetManager assetManager);
}
