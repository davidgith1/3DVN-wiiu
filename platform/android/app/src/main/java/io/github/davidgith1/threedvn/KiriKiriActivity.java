package io.github.davidgith1.threedvn;

import java.io.File;

import org.libsdl.app.SDLActivity;
import org.libsdl.app.SDLSurface;

/**
 * A KiriKiri game (branch kirikiri-engine): Kirikiri SDL2 (libkrkr.so, on this app's SDL) in a
 * process of its own (SDL runs one game per process; 3DVN's own engine stays in the main one).
 *
 * Started by 3DVN's game list (ThreeDvnActivity.startKiriKiri) with the game's folder (the
 * unpacked game, see platform/kirikiri/prepare_game.py, or its data.xp3 / .exe), the folder for
 * its saves and the options from games/<name>.kirikiri.txt; or by hand:
 *   adb shell am start -n io.github.davidgith1.threedvn/.KiriKiriActivity --es game FOLDER
 * The KAGParser plugin is loaded from the app's native library folder; the default font is
 * Liberation Serif from the APK's assets (as on PC, copied to the app's files folder), else
 * one of the system's. The process ends with the game (the engine runs once per process).
 *
 * Resolution: on a 4K TV under a 1080p UI (the NVIDIA Shield) the engine draws into the display's
 * real 4K size (NativeSizeSurface): the game's 1280x720 at 3x, sharp, its text at 4K (hi-res
 * text). -native4k=no in the args draws at the apps' 1080p size instead (the TV box scales it
 * up), in case 4K is too slow.
 */
public class KiriKiriActivity extends SDLActivity {

    public static final String EXTRA_GAME = "game";
    public static final String EXTRA_DATAPATH = "datapath";   // -datapath (3DVN's saves/kirikiri/<name>/)
    public static final String EXTRA_ARGS = "args";           // more options, separated by spaces

    private KiriKiriInput input;
    private TouchBar touchBar;   // big buttons in the side bars (phones), or null

    @Override
    protected String[] getLibraries() {
        return new String[]{"SDL2", "krkr"};
    }

    /** The option that keeps the engine at the apps' size (1080p) on a 4K TV under a 1080p UI. */
    static final String NATIVE_4K_OFF = "-native4k=no";
    /** The touch bar of a game without quick save (`quicksave off`). */
    static final String NO_QUICKSAVE_BAR = "quit history | menu auto skip";

    @Override
    protected SDLSurface createSDLSurface(android.content.Context context) {
        String more = getIntent().getStringExtra(EXTRA_ARGS);
        boolean off = more != null && java.util.Arrays.asList(more.trim().split("\\s+")).contains(NATIVE_4K_OFF);
        if (off) android.util.Log.i("3DVN", "KiriKiri: " + NATIVE_4K_OFF + ": the apps' size");
        return new NativeSizeSurface(context, off ? null : NativeSizeSurface.bufferSize(context), "KiriKiri");
    }

    @Override
    protected void onCreate(android.os.Bundle savedInstanceState) {
        debugSwitches(getIntent().getStringExtra(EXTRA_ARGS));   // before the engine is loaded
        super.onCreate(savedInstanceState);
        String game = getIntent().getStringExtra(EXTRA_GAME);
        // `quicksave off` in the game's .kirikiri.txt: no F4 / F5 quick save / load (G-Senjou's)
        boolean quickSave = !"off".equalsIgnoreCase(TouchBar.settingLine(game, ".kirikiri.txt", "quicksave"));
        input = new KiriKiriInput(this, quickSave);
        touchBar = TouchBar.attach(this, input, game, ".kirikiri.txt", quickSave ? null : NO_QUICKSAVE_BAR);
        // Android 13+ hands Back to the app as a callback (no key event): the game's back / menu
        if (android.os.Build.VERSION.SDK_INT >= 33) {
            getOnBackInvokedDispatcher().registerOnBackInvokedCallback(
                    android.window.OnBackInvokedDispatcher.PRIORITY_DEFAULT, () -> input.onBackGesture());
        }
    }

    /** The game has ended (the engine finishes the activity): end the process before 3DVN is
     * back in front, which waits for it (ThreeDvnActivity.kiriKiriRunning); the engine's state
     * would not survive a second game in it anyway. */
    @Override
    protected void onPause() {
        super.onPause();
        if (isFinishing()) System.exit(0);
    }

    @Override
    public boolean dispatchTouchEvent(android.view.MotionEvent event) {
        if (touchBar != null && touchBar.onTouch(event)) return true;
        if (input != null && mSurface != null && input.onTouch(event, mSurface)) return true;
        return super.dispatchTouchEvent(event);
    }

    @Override
    public boolean dispatchKeyEvent(android.view.KeyEvent event) {
        if (input != null && input.onKey(event)) return true;
        return super.dispatchKeyEvent(event);
    }

    @Override
    public boolean dispatchGenericMotionEvent(android.view.MotionEvent event) {
        if (input != null && input.onMotion(event)) return true;
        return super.dispatchGenericMotionEvent(event);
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
        if (touchBar != null) touchBar.setGameSize(w, h);   // the picture's shape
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
        // a data.xp3 or .exe: its folder is linked, the file named in it
        File gameFile = new File(game);
        String file = gameFile.isFile() ? gameFile.getName() : null;
        String linkedGame = link(links, "game", file != null ? gameFile.getParent() : game);
        String linkedPlugin = link(links, "libkagparser.so", nativeDir + "/libkagparser.so");
        String font = bundledFont();
        if (font == null) font = systemFont();
        String linkedFont = link(links, "font.ttf", font);
        String target = linkedGame != null ? linkedGame + "/" + (file != null ? file : "") : game;
        if (file == null && !target.endsWith("/")) target += "/";
        java.util.List<String> args = new java.util.ArrayList<>();
        args.add(target);
        // Plugins.link finds a plugin by its file name in the search path (local folders, as
        // they are): the native library folder. The link above is what the prelude checks for.
        args.add("-krkrsdl2_pluginsearchpath=" + nativeDir);
        args.add("-plugindir=" + (linkedPlugin != null ? links.getAbsolutePath() : nativeDir));
        args.add("-fontfile=" + (linkedFont != null ? linkedFont : font));
        // Japanese text (a Japanese game names Windows fonts: "MS Gothic"): the system's CJK font
        String fontJa = systemFontJa();
        if (fontJa != null) {
            String linkedJa = link(links, fontJa.endsWith(".ttc") ? "font-ja.ttc" : "font-ja.otf", fontJa);
            args.add("-fontfileja=" + (linkedJa != null ? linkedJa : fontJa));
        }
        String data = getIntent().getStringExtra(EXTRA_DATAPATH);
        if (data != null && new File(data).isDirectory()) {   // saves: linked like the game
            String linkedData = link(links, "data", new File(data).getAbsolutePath());
            args.add("-datapath=" + (linkedData != null ? linkedData : data) + "/");
        }
        String more = getIntent().getStringExtra(EXTRA_ARGS);
        for (String word : more != null ? more.trim().split("\\s+") : new String[0]) {
            if (!word.isEmpty()) args.add(word);
        }
        return args.toArray(new String[0]);
    }

    /** The options -krkrlog[=yes] (the engine's log to logcat) and -krkrprof[=SECONDS] (the
     * frame profiler, logcat tag "krkrprof") as KRKR_LOG / KRKR_PROF for the engine
     * (src/Profile3dvn.cpp): both are off by default, the log costs CPU. They come in the args
     * (the game's .kirikiri.txt args line, or am start --es args). */
    private static void debugSwitches(String more) {
        for (String word : more != null ? more.trim().split("\\s+") : new String[0]) {
            String name = word.startsWith("-krkrlog") ? "KRKR_LOG" : word.startsWith("-krkrprof") ? "KRKR_PROF" : null;
            if (name == null) continue;
            int eq = word.indexOf('=');
            String value = eq < 0 ? "1" : word.substring(eq + 1);
            if (value.equals("yes")) value = "1";
            try {
                if (value.equals("no") || value.equals("0")) android.system.Os.unsetenv(name);
                else android.system.Os.setenv(name, value, true);
            } catch (Exception e) {
                android.util.Log.w("krkrprof", "setenv " + name + ": " + e);
            }
        }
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

    /** In the app's kirikiri/ or 3dvn/games/ folder (internal storage or a drive). */
    private boolean insideOwnFolders(String path) {
        try {
            String game = new File(path).getCanonicalPath() + "/";
            for (File dir : getExternalFilesDirs(null)) {
                if (dir == null) continue;
                String own = dir.getCanonicalPath();
                if (game.startsWith(own + "/kirikiri/") || game.startsWith(own + "/3dvn/games/")) return true;
            }
        } catch (java.io.IOException ignored) {
            // not a usable path
        }
        return false;
    }

    /** Liberation Serif (assets/kirikiri/, SIL OFL), the PC build's font.ttf: the text looks and
     * wraps as on PC (games' options such as -realfontscale are set for it). Copied to
     * files/kirikiri-font/ once (again when the APK's copy differs in size); null if that fails. */
    private String bundledFont() {
        final String asset = "kirikiri/LiberationSerif-Regular.ttf";
        File dir = new File(getFilesDir(), "kirikiri-font");
        File out = new File(dir, "LiberationSerif-Regular.ttf");
        try (android.content.res.AssetFileDescriptor fd = getAssets().openFd(asset)) {
            if (out.isFile() && out.length() == fd.getLength()) return out.getAbsolutePath();
        } catch (java.io.IOException compressed) {
            if (out.isFile() && out.length() > 0) return out.getAbsolutePath();
        }
        dir.mkdirs();
        File tmp = new File(dir, "font.tmp");
        try (java.io.InputStream in = getAssets().open(asset);
             java.io.OutputStream os = new java.io.FileOutputStream(tmp)) {
            byte[] buf = new byte[65536];
            for (int n; (n = in.read(buf)) > 0; ) os.write(buf, 0, n);
        } catch (java.io.IOException failed) {
            android.util.Log.w("3DVN", "KiriKiri: cannot copy the bundled font", failed);
            tmp.delete();
            return null;
        }
        return tmp.renameTo(out) ? out.getAbsolutePath() : null;
    }

    /** A Japanese font of the system (Android's Noto Sans CJK), null if none. */
    private static String systemFontJa() {
        String[] fonts = {
                "/system/fonts/NotoSansCJK-Regular.ttc", "/system/fonts/NotoSansJP-Regular.otf",
                "/system/fonts/DroidSansJapanese.ttf", "/system/fonts/DroidSansFallback.ttf",
        };
        for (String font : fonts) {
            if (new File(font).isFile()) return font;
        }
        return null;
    }

    private static String systemFont() {
        // (fallback) a serif face first, like Liberation Serif (KiriKiri games' default look)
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
