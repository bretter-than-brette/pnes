package io.github.brette0.pnes;

import org.libsdl.app.SDLActivity;

public class PnesActivity extends SDLActivity {
    // SDL is linked statically into libmain.so.
    @Override
    protected String[] getLibraries() {
        return new String[] { "main" };
    }

    // The process outlives SDL_main, and the engine's statics would carry over
    // into the next launch (QUIT would quit again at once).
    @Override
    protected void onDestroy() {
        super.onDestroy();
        System.exit(0);
    }
}
