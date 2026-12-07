package io.github.dtnprt.ember;

import org.libsdl.app.SDLActivity;

/** The game: SDL runs the C engine (libmain.so). */
public class EmberActivity extends SDLActivity {
    @Override
    protected String[] getLibraries() {
        return new String[] { "SDL2", "main" };
    }
}
