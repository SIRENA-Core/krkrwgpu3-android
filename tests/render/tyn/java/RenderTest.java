package probe;

import android.app.Activity;
import android.content.Intent;
import android.os.Bundle;

import com.core.engine.LaunchContract;
import com.core.krkrwgpu3.KrkrWgpu3Activity;
import com.core.nativeplugin.NativeRuntimePack;

import java.io.File;
import java.util.ArrayList;
import java.util.Arrays;

/** Isolated debug launcher for a fixed app-private test scene, invoked via adb. */
public final class RenderTest extends Activity {
    @Override
    protected void onCreate(Bundle state) {
        super.onCreate(state);
        boolean archive = getIntent().getBooleanExtra("archive", false);
        File dir = new File(getFilesDir(), archive ? "sample" : "fixture");
        File script = new File(dir, archive ? "data.xp3" : "startup.tjs");
        File save = new File(dir, "savedata");
        boolean software = getIntent().getBooleanExtra("sw", false);
        boolean vulkan = !software && getIntent().getBooleanExtra("vk", false);
        boolean filter = !software && getIntent().getBooleanExtra("cas", false);
        String entry = archive || getIntent().getBooleanExtra("direct", false)
                ? script.getAbsolutePath() : dir.getAbsolutePath() + "/";
        new Thread(() -> {
            if (!script.isFile() || (!save.mkdirs() && !save.isDirectory())
                    || !NativeRuntimePack.ensure(this, NativeRuntimePack.PACK_KRKRWGPU3)) {
                android.util.Log.e("RenderTest", "Missing fixture or runtime");
                runOnUiThread(this::finish);
                return;
            }
            Intent launch = new Intent(this, KrkrWgpu3Activity.class);
            launch.putStringArrayListExtra(LaunchContract.GAME_ARGS, new ArrayList<>(Arrays.asList(
                    entry, software ? "-render=software" : vulkan ? "-render=vulkan" : "-render=opengl",
                    "-savedir=" + save)));
            if (vulkan && filter) {
                ArrayList<String> args = launch.getStringArrayListExtra(LaunchContract.GAME_ARGS);
                args.add("-vkfilter=cas");
            }
            launch.putExtra(LaunchContract.GAME_PATH, entry);
            launch.putExtra(LaunchContract.PATH, dir.getAbsolutePath());
            launch.putExtra(LaunchContract.FOCUS, "true");
            if (filter && !vulkan) {
                launch.putExtra(LaunchContract.GRAPHICS_FILTER_CHAIN, "v1:cas");
                launch.putExtra(LaunchContract.GRAPHICS_FILTER_ENABLED, true);
                launch.putExtra(LaunchContract.GRAPHICS_FILTER_ANALYZER, true);
            }
            runOnUiThread(() -> {
                if (isFinishing() || isDestroyed()) return;
                startActivity(launch);
                finish();
            });
        }, "PrepareRenderTest").start();
    }
}
