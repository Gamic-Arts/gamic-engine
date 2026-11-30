// The Android activity of a shipping Gamic game: SDL's activity (window, input, audio, lifecycle) running the
// engine in libmain.so. The engine reads assets as plain files, so the APK's bundle/ (the game's assets and the
// engine's shaders) is unpacked into internal storage the first time each build of the app starts.
package dev.gamic.app;

import android.content.res.AssetManager;
import android.os.Build;
import android.os.Bundle;
import android.os.VibrationEffect;
import android.os.Vibrator;
import android.util.Log;
import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import org.libsdl.app.SDLActivity;

public class GamicActivity extends SDLActivity {
    @Override
    protected String[] getLibraries() {
        return new String[] {"main"};  // SDL3 is linked into the game
    }

    @Override
    protected void onCreate(Bundle state) {
        unpackBundle();
        super.onCreate(state);
    }

    // Game::haptic (engine/src/platform/haptics_android.cpp): 0 light, 1 medium, 2 heavy
    public void haptic(int kind) {
        Vibrator v = (Vibrator) getSystemService(VIBRATOR_SERVICE);
        if (v == null || !v.hasVibrator()) return;
        if (Build.VERSION.SDK_INT >= 29) {
            int[] effects = {VibrationEffect.EFFECT_TICK, VibrationEffect.EFFECT_CLICK, VibrationEffect.EFFECT_HEAVY_CLICK};
            v.vibrate(VibrationEffect.createPredefined(effects[Math.max(0, Math.min(2, kind))]));
        } else {
            int[] ms = {10, 20, 40};
            v.vibrate(VibrationEffect.createOneShot(ms[Math.max(0, Math.min(2, kind))], VibrationEffect.DEFAULT_AMPLITUDE));
        }
    }

    private void unpackBundle() {
        File root = new File(getFilesDir(), "bundle");
        File stamp = new File(root, ".stamp");
        String version;
        try {
            version = Long.toString(getPackageManager().getPackageInfo(getPackageName(), 0).lastUpdateTime);
        } catch (Exception e) {
            version = "unknown";
        }
        if (stamp.exists() && version.equals(readText(stamp))) return;
        long t0 = System.currentTimeMillis();
        deleteTree(root);
        try {
            copyTree(getAssets(), "bundle", root);
            writeText(stamp, version);
        } catch (IOException e) {
            Log.e("gamic", "unpacking the game's assets failed: " + e);
        }
        Log.i("gamic", "unpacked assets in " + (System.currentTimeMillis() - t0) + " ms");
    }

    private static void copyTree(AssetManager am, String path, File out) throws IOException {
        String[] children = am.list(path);
        if (children != null && children.length > 0) {
            out.mkdirs();
            for (String c : children) copyTree(am, path + "/" + c, new File(out, c));
            return;
        }
        try (InputStream in = am.open(path); OutputStream o = new FileOutputStream(out)) {
            byte[] buf = new byte[1 << 16];
            for (int n; (n = in.read(buf)) > 0;) o.write(buf, 0, n);
        }
    }

    private static void deleteTree(File f) {
        File[] kids = f.listFiles();
        if (kids != null) for (File k : kids) deleteTree(k);
        f.delete();
    }

    private static String readText(File f) {
        try (InputStream in = new java.io.FileInputStream(f)) {
            return new String(in.readAllBytes(), "UTF-8");
        } catch (IOException e) {
            return "";
        }
    }

    private static void writeText(File f, String s) throws IOException {
        try (OutputStream o = new FileOutputStream(f)) {
            o.write(s.getBytes("UTF-8"));
        }
    }
}
