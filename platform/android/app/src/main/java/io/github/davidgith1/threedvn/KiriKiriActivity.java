package io.github.davidgith1.threedvn;

import java.io.File;

import org.libsdl.app.SDLActivity;

/**
 * A KiriKiri game (branch kirikiri-engine): Kirikiri SDL2 (libkrkr.so, on this app's SDL) in a
 * process of its own (SDL runs one game per process; 3DVN's own engine stays in the main one).
 *
 * Started with the game's folder (the unpacked game, see platform/kirikiri/prepare_game.py):
 *   adb shell am start -n io.github.davidgith1.threedvn/.KiriKiriActivity --es game FOLDER
 * The KAGParser plugin is loaded from the app's native library folder; the default font is one
 * of the system's.
 */
public class KiriKiriActivity extends SDLActivity {

    public static final String EXTRA_GAME = "game";

    @Override
    protected String[] getLibraries() {
        return new String[]{"SDL2", "krkr"};
    }

    @Override
    protected String[] getArguments() {
        String game = getIntent().getStringExtra(EXTRA_GAME);
        if (game == null || !insideOwnFolders(game)) {
            // only games in this app's own folders: another app may start this activity, and a
            // KiriKiri game is a program (its scripts run in this app)
            game = new File(getExternalFilesDir(null), "kirikiri").getAbsolutePath();
        }
        if (!game.endsWith("/")) game += "/";
        return new String[]{
                game,
                "-plugindir=" + getApplicationInfo().nativeLibraryDir,
                "-fontfile=" + systemFont(),
        };
    }

    private boolean insideOwnFolders(String path) {
        try {
            String game = new File(path).getCanonicalPath() + "/";
            for (File dir : getExternalFilesDirs(null)) {
                if (dir != null && game.startsWith(dir.getCanonicalPath() + "/kirikiri/")) return true;
            }
        } catch (java.io.IOException ignored) {
            // not a usable path
        }
        return false;
    }

    private static String systemFont() {
        String[] fonts = {
                "/system/fonts/Roboto-Regular.ttf", "/system/fonts/NotoSans-Regular.ttf",
                "/system/fonts/DroidSans.ttf", "/system/fonts/NotoSansCJK-Regular.ttc",
        };
        for (String font : fonts) {
            if (new File(font).isFile()) return font;
        }
        return fonts[0];
    }
}
