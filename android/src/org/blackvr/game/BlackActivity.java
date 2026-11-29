package org.blackvr.game;

import org.libsdl.app.SDLActivity;

// SDL's activity, loading libmain.so (SDL is linked into it) and starting the game through its SDL_main
public class BlackActivity extends SDLActivity {
    @Override
    protected String[] getLibraries() {
        return new String[] {"main"};
    }
}
