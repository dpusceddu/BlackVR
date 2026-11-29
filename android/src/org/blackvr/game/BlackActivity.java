package org.blackvr.game;

import android.os.Bundle;
import android.system.ErrnoException;
import android.system.Os;
import org.libsdl.app.SDLActivity;

// SDL's activity, loading libmain.so (SDL is linked into it) and starting the game through its SDL_main
public class BlackActivity extends SDLActivity {
    @Override
    protected String[] getLibraries() {
        return new String[] {"main"};
    }

    // A launch from a computer passes the game's switches, which a desktop gives as environment variables:
    // adb shell am start -n org.blackvr.game/.BlackActivity -e XBE_PERF 1
    @Override
    protected void onCreate(Bundle state) {
        Bundle extras = getIntent().getExtras();
        if (extras != null) {
            for (String key : extras.keySet()) {
                Object value = extras.get(key);
                if (value == null || !(key.startsWith("XBE_") || key.startsWith("BLACK_"))) continue;
                try {
                    Os.setenv(key, value.toString(), true);
                } catch (ErrnoException e) {
                    android.util.Log.w("Black", "could not set " + key + ": " + e);
                }
            }
        }
        super.onCreate(state);
    }
}
