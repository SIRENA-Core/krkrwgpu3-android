package org.tvp.sessiontest;

import android.os.Bundle;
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
        if (getIntent().getBooleanExtra("destroy", false)) {
            new Handler(Looper.getMainLooper()).postDelayed(this::finish, 2500);
        }
    }
}
