package org.blackvr.game;

import android.content.pm.PackageInfo;
import android.content.res.AssetManager;
import android.os.Bundle;
import android.system.ErrnoException;
import android.system.Os;
import java.io.BufferedReader;
import java.io.File;
import java.io.FileOutputStream;
import java.io.FileReader;
import java.io.FileWriter;
import java.io.IOException;
import java.io.InputStream;
import org.libsdl.app.SDLActivity;

// SDL's activity, loading libmain.so (SDL is linked into it) and starting the game through its SDL_main
public class BlackActivity extends SDLActivity {
    @Override
    protected String[] getLibraries() {
        return new String[] {"main"};
    }

    private static void setEnv(String key, String value) {
        if (value == null) return;
        try {
            Os.setenv(key, value, true);
        } catch (ErrnoException e) {
            android.util.Log.w("Black", "could not set " + key + ": " + e);
        }
    }

    private void copyAssetTree(AssetManager am, String assetPath, File dst) throws IOException {
        String[] entries = am.list(assetPath);
        if (entries != null && entries.length > 0) {
            dst.mkdirs();
            for (String entry : entries) {
                copyAssetTree(am, assetPath + "/" + entry, new File(dst, entry));
            }
            return;
        }
        File parent = dst.getParentFile();
        if (parent != null) parent.mkdirs();
        try (InputStream in = am.open(assetPath); FileOutputStream out = new FileOutputStream(dst)) {
            byte[] buf = new byte[16384];
            int n;
            while ((n = in.read(buf)) > 0) out.write(buf, 0, n);
        }
    }

    private void extractCompilerAssets() {
        try {
            AssetManager am = getAssets();
            String[] top = am.list("compiler");
            if (top == null || top.length == 0) return;
            PackageInfo pi = getPackageManager().getPackageInfo(getPackageName(), 0);
            String stamp = pi.lastUpdateTime + ":" + pi.versionCode;
            File outDir = new File(getFilesDir(), "compiler");
            File stampFile = new File(outDir, ".apk_stamp");
            if (stampFile.isFile()) {
                try (BufferedReader br = new BufferedReader(new FileReader(stampFile))) {
                    if (stamp.equals(br.readLine())) return;
                } catch (IOException ignored) {
                }
            }
            copyAssetTree(am, "compiler", outDir);
            try (FileWriter fw = new FileWriter(stampFile)) {
                fw.write(stamp + "\n");
            }
        } catch (Exception e) {
            android.util.Log.w("Black", "extractCompilerAssets failed: " + e);
        }
    }

    // A launch from a computer passes the game's switches, which a desktop gives as environment variables:
    // adb shell am start -n org.blackvr.game/.BlackActivity -e XBE_PERF 1
    @Override
    protected void onCreate(Bundle state) {
        setEnv("BLACK_NATIVE_LIB_DIR", getApplicationInfo().nativeLibraryDir);
        setEnv("BLACK_INTERNAL_DIR", getFilesDir().getAbsolutePath());
        setEnv("BLACK_CACHE_DIR", getCacheDir().getAbsolutePath());
        setEnv("TMPDIR", getCacheDir().getAbsolutePath());
        extractCompilerAssets();
        Bundle extras = getIntent().getExtras();
        if (extras != null) {
            for (String key : extras.keySet()) {
                Object value = extras.get(key);
                if (value == null || !(key.startsWith("XBE_") || key.startsWith("BLACK_"))) continue;
                setEnv(key, value.toString());
            }
        }
        super.onCreate(state);
    }
}
