package org.blackvr.game;

import android.content.Intent;
import android.net.Uri;
import android.os.Bundle;
import android.os.ParcelFileDescriptor;
import java.util.concurrent.CountDownLatch;
import org.libsdl.app.SDLActivity;

// SDL's activity, loading libmain.so (SDL is linked into it) and starting the game through its SDL_main
public class BlackActivity extends SDLActivity {
    private static final int REQ_PICK_ISO = 4201;

    private volatile CountDownLatch pickLatch;
    private volatile int pickedFd = -1;
    private boolean redirectedToSetup = false;

    @Override
    protected String[] getLibraries() {
        return new String[] {"main"};
    }

    // Called via JNI from native startup to reopen a previously picked SAF ISO without copying it.
    public int openSavedIsoFd() {
        return QuestStorage.openSavedIsoFd(this);
    }

    public String getSavedIsoName() {
        return QuestStorage.getSavedIsoName(this);
    }

    public void clearSavedIso() {
        QuestStorage.clearSavedIso(this);
    }

    // Fallback JNI picker if BlackActivity ever needs to pick an ISO directly.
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
                        QuestStorage.saveIso(this, uri, QuestStorage.queryDisplayName(this, uri));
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
    protected void main() {
        if (redirectedToSetup) return;
        super.main();
    }

    @Override
    protected void onDestroy() {
        CountDownLatch latch = pickLatch;
        pickLatch = null;
        if (latch != null) latch.countDown();
        super.onDestroy();
        if (redirectedToSetup) {
            android.os.Process.killProcess(android.os.Process.myPid());
        }
    }

    // A launch from a computer passes the game's switches, which a desktop gives as environment variables:
    // adb shell am start -n org.blackvr.game/.BlackActivity -e XBE_PERF 1
    @Override
    protected void onCreate(Bundle state) {
        // If first-time ISO selection or recompilation is needed, hand off to the 2D :setup panel (all 6 CPU cores).
        if (!getIntent().getBooleanExtra("skip_setup", false) && QuestStorage.needsSetup(this)) {
            redirectedToSetup = true;
            super.onCreate(state);
            Intent setup = new Intent(this, SetupActivity.class);
            setup.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK | Intent.FLAG_ACTIVITY_CLEAR_TASK);
            Bundle extras = getIntent().getExtras();
            if (extras != null) setup.putExtras(extras);
            startActivity(setup);
            finish();
            return;
        }
        QuestStorage.exportCommonEnv(this);
        QuestStorage.extractCompilerAssets(this);
        Bundle extras = getIntent().getExtras();
        if (extras != null) {
            for (String key : extras.keySet()) {
                Object value = extras.get(key);
                if (value == null || !(key.startsWith("XBE_") || key.startsWith("BLACK_"))) continue;
                QuestStorage.setEnv(key, value.toString());
            }
        }
        super.onCreate(state);
    }
}
