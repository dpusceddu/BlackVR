package org.blackvr.game;

import android.content.Context;
import android.content.SharedPreferences;
import android.content.pm.PackageInfo;
import android.content.res.AssetManager;
import android.database.Cursor;
import android.net.Uri;
import android.os.ParcelFileDescriptor;
import android.provider.OpenableColumns;
import android.system.ErrnoException;
import android.system.Os;
import android.system.StructStat;
import java.io.BufferedReader;
import java.io.File;
import java.io.FileOutputStream;
import java.io.FileReader;
import java.io.FileWriter;
import java.io.IOException;
import java.io.InputStream;
import java.io.InputStreamReader;

// Shared file/env/ISO helpers used by both BlackActivity (immersive VR) and SetupActivity (2D :setup panel).
final class QuestStorage {
    private static final String PREFS_NAME = "black_prefs";
    private static final String PREF_ISO_URI = "iso_uri";
    private static final String PREF_ISO_NAME = "iso_name";
    private static final String SAVED_ISO_FILE = "saved_iso.txt";

    private QuestStorage() {}

    static void setEnv(String key, String value) {
        if (value == null) return;
        try {
            Os.setenv(key, value, true);
        } catch (ErrnoException e) {
            android.util.Log.w("Black", "could not set " + key + ": " + e);
        }
    }

    static void exportCommonEnv(Context ctx) {
        setEnv("BLACK_NATIVE_LIB_DIR", ctx.getApplicationInfo().nativeLibraryDir);
        setEnv("BLACK_INTERNAL_DIR", ctx.getFilesDir().getAbsolutePath());
        setEnv("BLACK_CACHE_DIR", ctx.getCacheDir().getAbsolutePath());
        setEnv("TMPDIR", ctx.getCacheDir().getAbsolutePath());
        File ext = ctx.getExternalFilesDir(null);
        if (ext != null) setEnv("BLACK_EXTERNAL_DIR", ext.getAbsolutePath());
    }

    private static void copyAssetTree(AssetManager am, String assetPath, File dst) throws IOException {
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

    static void extractCompilerAssets(Context ctx) {
        try {
            AssetManager am = ctx.getAssets();
            String[] top = am.list("compiler");
            if (top == null || top.length == 0) return;
            PackageInfo pi = ctx.getPackageManager().getPackageInfo(ctx.getPackageName(), 0);
            String stamp = pi.lastUpdateTime + ":" + pi.versionCode;
            File outDir = new File(ctx.getFilesDir(), "compiler");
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

    static String queryDisplayName(Context ctx, Uri uri) {
        try (Cursor c = ctx.getContentResolver().query(uri, new String[] {OpenableColumns.DISPLAY_NAME}, null, null, null)) {
            if (c != null && c.moveToFirst()) {
                String name = c.getString(0);
                if (name != null && !name.isEmpty()) return name;
            }
        } catch (Exception ignored) {
        }
        String last = uri.getLastPathSegment();
        return (last != null && !last.isEmpty()) ? last : "game.iso";
    }

    static void saveIso(Context ctx, Uri uri, String name) {
        File f = new File(ctx.getFilesDir(), SAVED_ISO_FILE);
        try (FileWriter fw = new FileWriter(f)) {
            fw.write(uri.toString() + "\n" + (name != null ? name : "game.iso") + "\n");
        } catch (IOException e) {
            android.util.Log.w("Black", "saveIso failed: " + e);
        }
    }

    static void clearSavedIso(Context ctx) {
        new File(ctx.getFilesDir(), SAVED_ISO_FILE).delete();
        ctx.getSharedPreferences(PREFS_NAME, Context.MODE_PRIVATE)
                .edit()
                .remove(PREF_ISO_URI)
                .remove(PREF_ISO_NAME)
                .apply();
    }

    private static String[] readSavedIso(Context ctx) {
        File f = new File(ctx.getFilesDir(), SAVED_ISO_FILE);
        if (f.isFile()) {
            try (BufferedReader br = new BufferedReader(new FileReader(f))) {
                String uri = br.readLine();
                String name = br.readLine();
                if (uri != null && !uri.isEmpty()) {
                    return new String[] {uri, (name != null && !name.isEmpty()) ? name : "game.iso"};
                }
            } catch (IOException ignored) {
            }
        }
        SharedPreferences prefs = ctx.getSharedPreferences(PREFS_NAME, Context.MODE_PRIVATE);
        String uri = prefs.getString(PREF_ISO_URI, null);
        if (uri != null && !uri.isEmpty()) {
            String name = prefs.getString(PREF_ISO_NAME, "game.iso");
            return new String[] {uri, (name != null && !name.isEmpty()) ? name : "game.iso"};
        }
        return null;
    }

    static int openSavedIsoFd(Context ctx) {
        String[] saved = readSavedIso(ctx);
        if (saved == null) return -1;
        try {
            ParcelFileDescriptor pfd = ctx.getContentResolver().openFileDescriptor(Uri.parse(saved[0]), "r");
            if (pfd == null) return -1;
            return pfd.detachFd();
        } catch (Exception e) {
            android.util.Log.w("Black", "openSavedIsoFd failed: " + e);
            return -1;
        }
    }

    static String getSavedIsoName(Context ctx) {
        String[] saved = readSavedIso(ctx);
        return saved != null ? saved[1] : "game.iso";
    }

    private static boolean hasGameFiles(Context ctx) {
        File ext = ctx.getExternalFilesDir(null);
        if (ext != null) {
            File assets = new File(ext, "assets");
            if (assets.isDirectory()) {
                if (new File(assets, "GlobData.bin").isFile() && new File(assets, "default.xbe").isFile()) return true;
                File[] files = assets.listFiles();
                if (files != null) {
                    for (File f : files) {
                        if (f.isFile() && f.getName().toLowerCase().endsWith(".iso")) return true;
                    }
                }
            }
        }
        String[] saved = readSavedIso(ctx);
        if (saved != null) {
            try (ParcelFileDescriptor pfd = ctx.getContentResolver().openFileDescriptor(Uri.parse(saved[0]), "r")) {
                if (pfd != null) return true;
            } catch (Exception ignored) {
            }
        }
        return false;
    }

    private static boolean hasCurrentGameCode(Context ctx) {
        File nativeDir = new File(ctx.getApplicationInfo().nativeLibraryDir);
        // Tier 1: APK-bundled libblack_code.so (dev build).
        if (new File(nativeDir, "libblack_code.so").isFile()) return true;
        // Tier 2: PC-prebuilt libblack_code.so in external storage.
        File ext = ctx.getExternalFilesDir(null);
        if (ext != null && (new File(ext, "libblack_code.so").isFile() ||
                            new File(new File(ext, "assets"), "libblack_code.so").isFile())) {
            return true;
        }
        // Tier 3: cached on-Quest build matching current compiler/ABI fingerprint (falls back to libmain.so size+mtime).
        File internalSo = new File(ctx.getFilesDir(), "libblack_code.so");
        File stampFile = new File(ctx.getFilesDir(), "Black.built.txt");
        if (!internalSo.isFile() || !stampFile.isFile()) return false;
        String expectedPrefix = null;
        try (InputStream in = ctx.getAssets().open("compiler/abi.txt");
             BufferedReader br = new BufferedReader(new InputStreamReader(in))) {
            String abi = br.readLine();
            if (abi != null && !abi.isEmpty()) expectedPrefix = abi.trim() + " ";
        } catch (IOException ignored) {
        }
        if (expectedPrefix == null) {
            File libMain = new File(nativeDir, "libmain.so");
            if (!libMain.isFile()) return false;
            try {
                StructStat st = Os.stat(libMain.getAbsolutePath());
                long mtimeNs = st.st_mtim.tv_sec * 1000000000L + st.st_mtim.tv_nsec;
                expectedPrefix = st.st_size + " " + mtimeNs + " ";
            } catch (Exception e) {
                return false;
            }
        }
        try (BufferedReader br = new BufferedReader(new FileReader(stampFile))) {
            String line = br.readLine();
            return line != null && line.startsWith(expectedPrefix);
        } catch (Exception e) {
            return false;
        }
    }

    static boolean needsSetup(Context ctx) {
        return !hasGameFiles(ctx) || !hasCurrentGameCode(ctx);
    }
}
