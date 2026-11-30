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

    private KiriKiriInput input;

    @Override
    protected String[] getLibraries() {
        return new String[]{"SDL2", "krkr"};
    }

    @Override
    protected void onCreate(android.os.Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        input = new KiriKiriInput(this);
        // Android 13+ hands Back to the app as a callback (no key event): Esc for KAG
        if (android.os.Build.VERSION.SDK_INT >= 33) {
            getOnBackInvokedDispatcher().registerOnBackInvokedCallback(
                    android.window.OnBackInvokedDispatcher.PRIORITY_DEFAULT, () -> input.onBackGesture());
        }
    }

    @Override
    public boolean dispatchTouchEvent(android.view.MotionEvent event) {
        if (input != null && mSurface != null && input.onTouch(event, mSurface)) return true;
        return super.dispatchTouchEvent(event);
    }

    @Override
    public boolean dispatchKeyEvent(android.view.KeyEvent event) {
        if (input != null && input.onKey(event)) return true;
        return super.dispatchKeyEvent(event);
    }

    @Override
    public void onBackPressed() {   // Android 12 and older, when Back did not come as a key
        if (input != null) input.onBackGesture();
    }

    /** Always sideways (the manifest's sensorLandscape): SDL would turn the screen upright when
     * the engine first creates its window at another size. */
    @Override
    public void setOrientationBis(int w, int h, boolean resizable, String hint) {
        setRequestedOrientation(android.content.pm.ActivityInfo.SCREEN_ORIENTATION_SENSOR_LANDSCAPE);
    }

    @Override
    protected String[] getArguments() {
        String game = getIntent().getStringExtra(EXTRA_GAME);
        if (game == null || !insideOwnFolders(game)) {
            // only games in this app's own folders: another app may start this activity, and a
            // KiriKiri game is a program (its scripts run in this app)
            game = new File(getExternalFilesDir(null), "kirikiri").getAbsolutePath();
        }
        // The engine lower-cases every path and finds each part again by listing its folder,
        // which fails in folders an app may not list (/data/app/~~Ab3.../lib, /storage/1A2B-3C4D
        // on a USB drive). So it gets lower-case links in the app's own files folder instead:
        // files/krkr/game (the game folder), libkagparser.so (the KAGParser plugin), font.ttf.
        File links = new File(getFilesDir(), "krkr");
        links.mkdirs();
        String nativeDir = getApplicationInfo().nativeLibraryDir;
        String linkedGame = link(links, "game", game);
        String linkedPlugin = link(links, "libkagparser.so", nativeDir + "/libkagparser.so");
        String linkedFont = link(links, "font.ttf", systemFont());
        String folder = linkedGame != null ? linkedGame : game;
        if (!folder.endsWith("/")) folder += "/";
        // Plugins.link finds a plugin by its file name in the search path (local folders, as
        // they are): the native library folder. The link above is what the prelude checks for.
        return new String[]{
                folder,
                "-krkrsdl2_pluginsearchpath=" + nativeDir,
                "-plugindir=" + (linkedPlugin != null ? links.getAbsolutePath() : nativeDir),
                "-fontfile=" + (linkedFont != null ? linkedFont : systemFont()),
        };
    }

    /** links/name -> target (replacing an older link); its path, or null if it failed. */
    private static String link(File links, String name, String target) {
        File link = new File(links, name);
        try {
            String now = null;
            try {
                now = android.system.Os.readlink(link.getPath());
            } catch (Exception none) {
                // no link yet
            }
            if (!target.equals(now)) {
                link.delete();
                android.system.Os.symlink(target, link.getPath());
            }
            return link.getAbsolutePath();
        } catch (Exception failed) {
            android.util.Log.w("3DVN", "KiriKiri: cannot link " + link + " -> " + target, failed);
            return null;
        }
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
        // a serif face first, like the PC's Liberation Serif (KiriKiri games' default look)
        String[] fonts = {
                "/system/fonts/NotoSerif-Regular.ttf", "/system/fonts/DroidSerif-Regular.ttf",
                "/system/fonts/Roboto-Regular.ttf", "/system/fonts/NotoSans-Regular.ttf",
                "/system/fonts/DroidSans.ttf", "/system/fonts/NotoSansCJK-Regular.ttc",
        };
        for (String font : fonts) {
            if (new File(font).isFile()) return font;
        }
        return fonts[0];
    }
}
