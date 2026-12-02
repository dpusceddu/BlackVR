package org.blackvr.game;

import android.content.Intent;
import android.content.SharedPreferences;
import android.content.pm.PackageInfo;
import android.content.res.AssetManager;
import android.database.Cursor;
import android.net.Uri;
import android.os.Bundle;
import android.os.ParcelFileDescriptor;
import android.provider.OpenableColumns;
import android.system.ErrnoException;
import android.system.Os;
import java.io.BufferedReader;
import java.io.File;
import java.io.FileOutputStream;
import java.io.FileReader;
import java.io.FileWriter;
import java.io.IOException;
import java.io.InputStream;
import java.util.concurrent.CountDownLatch;
import org.libsdl.app.SDLActivity;

// SDL's activity, loading libmain.so (SDL is linked into it) and starting the game through its SDL_main
public class BlackActivity extends SDLActivity {
    private static final int REQ_PICK_ISO = 4201;
    private static final String PREFS_NAME = "black_prefs";
    private static final String PREF_ISO_URI = "iso_uri";
    private static final String PREF_ISO_NAME = "iso_name";

    private volatile CountDownLatch pickLatch;
    private volatile int pickedFd = -1;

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

    private String queryDisplayName(Uri uri) {
        try (Cursor c = getContentResolver().query(uri, new String[] {OpenableColumns.DISPLAY_NAME}, null, null, null)) {
            if (c != null && c.moveToFirst()) {
                String name = c.getString(0);
                if (name != null && !name.isEmpty()) return name;
            }
        } catch (Exception ignored) {
        }
        String last = uri.getLastPathSegment();
        return (last != null && !last.isEmpty()) ? last : "game.iso";
    }

    // Called via JNI from native startup to reopen a previously picked SAF ISO without copying it.
    public int openSavedIsoFd() {
        SharedPreferences prefs = getSharedPreferences(PREFS_NAME, MODE_PRIVATE);
        String uriStr = prefs.getString(PREF_ISO_URI, null);
        if (uriStr == null || uriStr.isEmpty()) return -1;
        try {
            ParcelFileDescriptor pfd = getContentResolver().openFileDescriptor(Uri.parse(uriStr), "r");
            if (pfd == null) return -1;
            return pfd.detachFd();
        } catch (Exception e) {
            android.util.Log.w("Black", "openSavedIsoFd failed: " + e);
            return -1;
        }
    }

    public String getSavedIsoName() {
        SharedPreferences prefs = getSharedPreferences(PREFS_NAME, MODE_PRIVATE);
        String name = prefs.getString(PREF_ISO_NAME, null);
        return (name != null && !name.isEmpty()) ? name : "game.iso";
    }

    public void clearSavedIso() {
        getSharedPreferences(PREFS_NAME, MODE_PRIVATE).edit().remove(PREF_ISO_URI).remove(PREF_ISO_NAME).apply();
    }

    // Called via JNI from the SDL native thread when no ISO is present; launches Android's document picker and waits.
    public int pickIsoFd() {
        final CountDownLatch latch = new CountDownLatch(1);
        pickedFd = -1;
        pickLatch = latch;
        runOnUiThread(new Runnable() {
            @Override
            public void run() {
                try {
                    Intent intent = new Intent(Intent.ACTION_OPEN_DOCUMENT);
                    intent.addCategory(Intent.CATEGORY_OPENABLE);
                    intent.setType("*/*");
                    intent.addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION | Intent.FLAG_GRANT_PERSISTABLE_URI_PERMISSION);
                    startActivityForResult(intent, REQ_PICK_ISO);
                } catch (Exception e) {
                    android.util.Log.e("Black", "pickIsoFd could not start picker: " + e);
                    pickedFd = -1;
                    latch.countDown();
                }
            }
        });
        try {
            latch.await();
        } catch (InterruptedException e) {
            Thread.currentThread().interrupt();
            return -1;
        }
        return pickedFd;
    }

    @Override
    protected void onActivityResult(int requestCode, int resultCode, Intent data) {
        if (requestCode == REQ_PICK_ISO) {
            int fd = -1;
            if (resultCode == RESULT_OK && data != null && data.getData() != null) {
                Uri uri = data.getData();
                try {
                    getContentResolver().takePersistableUriPermission(uri, Intent.FLAG_GRANT_READ_URI_PERMISSION);
                } catch (Exception e) {
                    android.util.Log.w("Black", "takePersistableUriPermission failed: " + e);
                }
                try {
                    ParcelFileDescriptor pfd = getContentResolver().openFileDescriptor(uri, "r");
                    if (pfd != null) {
                        fd = pfd.detachFd();
                        String name = queryDisplayName(uri);
                        getSharedPreferences(PREFS_NAME, MODE_PRIVATE)
                                .edit()
                                .putString(PREF_ISO_URI, uri.toString())
                                .putString(PREF_ISO_NAME, name)
                                .apply();
                    }
                } catch (Exception e) {
                    android.util.Log.e("Black", "openFileDescriptor failed for picked ISO: " + e);
                }
            }
            pickedFd = fd;
            CountDownLatch latch = pickLatch;
            pickLatch = null;
            if (latch != null) latch.countDown();
            return;
        }
        super.onActivityResult(requestCode, resultCode, data);
    }

    @Override
    protected void onDestroy() {
        CountDownLatch latch = pickLatch;
        pickLatch = null;
        if (latch != null) latch.countDown();
        super.onDestroy();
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
