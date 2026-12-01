package io.github.davidgith1.threedvn;

import android.view.KeyEvent;
import android.view.MotionEvent;

import java.io.File;
import java.util.ArrayList;
import java.util.List;

import org.libsdl.app.SDLActivity;
import org.libsdl.app.SDLSurface;

/**
 * An NScripter game (platform/onscripter): ONScripter-Yuri (libonsyuri.so, GPL-2.0-or-later, on
 * this app's SDL2 / SDL2_ttf) in a process of its own, ":onscripter". 3DVN's own code never
 * links or loads it; 3DVN's game list starts this activity (ThreeDvnActivity.startONScripter)
 * with the engine's command line, as the PC build starts the onsyuri program:
 *   --root GAME --save-dir 3dvn/saves/onscripter/NAME --enc:sjis [--english] [--font F] [args]
 * (source/onscripter.c), or by hand:
 *   adb shell am start -n io.github.davidgith1.threedvn/.ONScripterActivity --es game GAME
 * Added here: --render-scale N from the screen's real height (an args' --render-scale only when
 * it comes without a PC window's --width / --height) and --sharp-pixels; --width / --height are
 * left out (the engine fills the screen on Android).
 *
 * Resolution: a TV box may run apps at 1080p on a 4K TV (the NVIDIA Shield: `wm size` physical
 * 3840x2160, override 1920x1080) and scale the whole screen up. The engine's surface gets buffers
 * of the display mode's real size (SurfaceHolder.setFixedSize, as Display.Mode's documentation
 * says: "render content through a SurfaceView using full size buffers"; Kodi does the same with
 * ANativeWindow_setBuffersGeometry): the system then shows those pixels as they are. Screens whose
 * apps already get the full size (1080p TVs, phones) are left as they were.
 *
 * Keys: none of its own. The remote's keys and a controller reach the engine through SDL as
 * they are; the engine maps them (patches/onsyuri-tvcontrols.patch: Back = the right-click
 * menu, held = the quit question, ...). Only what SDL would not hand on is passed here: the
 * Menu key and Android 13+'s back gesture. Phones get the touch bar (TouchBar) in the side bars.
 * The process ends with the game (the engine exits; it runs once per process).
 */
public class ONScripterActivity extends SDLActivity {

    public static final String EXTRA_GAME = "game";
    /** The engine's arguments, one per line (from source/onscripter.c). */
    public static final String EXTRA_ARGS = "args";
    /** Tests: environment variables for the engine and SDL, "NAME=VALUE;NAME=VALUE" (e.g.
     * SDL_AUDIODRIVER=disk;SDL_DISKAUDIOFILE=/data/data/<app>/files/audio.raw to check the
     * sound it makes; ONSYURI_FRAMELOG=1 the frame times; ONSCRIPTER_RENDER_SCALE=N this render
     * scale instead of the screen's). Only through am start by hand. */
    public static final String EXTRA_ENV = "env";
    /** The game's settings file next to its folder (TouchBar's "touchbar" line). */
    static final String SETTINGS = ".onscripter.txt";
    /** The touch bar's buttons (quick save / load: NScripter has no keys for them). */
    static final String TOUCHBAR_DEFAULT = "quit history | menu auto skip";
    /** Largest --render-scale chosen by itself: 4 (2560x1920) for a 4K screen. */
    static final int MAX_RENDER_SCALE = 4;
    /** NScripter's usual height (640x480 games); the scale is the screen's height over it. */
    static final int GAME_HEIGHT = 480;

    private TouchBar touchBar;   // big buttons in the side bars (phones), or null
    private final android.os.Handler handler = new android.os.Handler(android.os.Looper.getMainLooper());

    /** The display's real size in pixels (landscape), which can be larger than what apps are
     * given (getRealMetrics); null when unknown. */
    static android.graphics.Point physicalSize(android.content.Context context) {
        android.view.Display display = ((android.view.WindowManager)
                context.getSystemService(android.content.Context.WINDOW_SERVICE)).getDefaultDisplay();
        int w = 0, h = 0;
        if (android.os.Build.VERSION.SDK_INT >= 23) {
            android.view.Display.Mode mode = display.getMode();
            w = mode.getPhysicalWidth();
            h = mode.getPhysicalHeight();
        }
        // TVs whose mode reports the UI's size (androidx DisplayCompat's workaround): the vendor's
        // display-size property
        String property = systemProperty(android.os.Build.VERSION.SDK_INT >= 28 ? "vendor.display-size"
                : "sys.display-size");
        if (property != null && context.getPackageManager().hasSystemFeature(
                android.content.pm.PackageManager.FEATURE_LEANBACK)) {
            String[] parts = property.trim().split("x");
            try {
                int pw = Integer.parseInt(parts[0]), ph = Integer.parseInt(parts[1]);
                if (parts.length == 2 && (long) pw * ph > (long) w * h) {
                    w = pw;
                    h = ph;
                }
            } catch (RuntimeException ignored) {
                // not a size
            }
        }
        if (w <= 0 || h <= 0) return null;
        return new android.graphics.Point(Math.max(w, h), Math.min(w, h));
    }

    private static String systemProperty(String name) {
        try {
            Class<?> properties = Class.forName("android.os.SystemProperties");
            String value = (String) properties.getMethod("get", String.class).invoke(null, name);
            return value == null || value.isEmpty() ? null : value;
        } catch (Exception e) {
            return null;
        }
    }

    /** The size apps are given (the UI's), landscape. */
    static android.graphics.Point appSize(android.content.Context context) {
        android.util.DisplayMetrics screen = new android.util.DisplayMetrics();
        ((android.view.WindowManager) context.getSystemService(android.content.Context.WINDOW_SERVICE))
                .getDefaultDisplay().getRealMetrics(screen);
        return new android.graphics.Point(Math.max(screen.widthPixels, screen.heightPixels),
                Math.min(screen.widthPixels, screen.heightPixels));
    }

    /** The engine's picture size: the display's real size when it is larger than the apps' (in
     * both directions; a 4K TV under a 1080p UI), else null (left as it is). */
    static android.graphics.Point nativeBufferSize(android.content.Context context) {
        android.graphics.Point real = physicalSize(context), app = appSize(context);
        if (real == null || real.x <= app.x || real.y <= app.y) return null;
        return real;
    }

    @Override
    protected SDLSurface createSDLSurface(android.content.Context context) {
        return new NativeSizeSurface(context, nativeBufferSize(context));
    }

    /** SDL's surface, with buffers of the display's real size when it is larger than the UI's
     * (null: as SDL's). Touch and mouse positions come in the view's (UI's) pixels: they are
     * scaled to the buffer's, which SDL takes as the window's. */
    static final class NativeSizeSurface extends SDLSurface {
        private final android.graphics.Point buffer;

        NativeSizeSurface(android.content.Context context, android.graphics.Point buffer) {
            super(context);
            this.buffer = buffer;
            if (buffer != null) {
                getHolder().setFixedSize(buffer.x, buffer.y);
                android.util.Log.i("3DVN", "ONScripter: surface " + buffer.x + "x" + buffer.y
                        + " (apps get " + appSize(context).x + "x" + appSize(context).y + ")");
            }
        }

        private MotionEvent toBuffer(MotionEvent event) {
            if (buffer == null || getWidth() <= 0 || getHeight() <= 0) return null;
            MotionEvent scaled = MotionEvent.obtain(event);
            android.graphics.Matrix matrix = new android.graphics.Matrix();
            matrix.setScale((float) buffer.x / getWidth(), (float) buffer.y / getHeight());
            scaled.transform(matrix);
            return scaled;
        }

        @Override
        public boolean dispatchTouchEvent(MotionEvent event) {
            MotionEvent scaled = toBuffer(event);
            if (scaled == null) return super.dispatchTouchEvent(event);
            boolean handled = super.dispatchTouchEvent(scaled);
            scaled.recycle();
            return handled;
        }

        @Override
        public boolean dispatchGenericMotionEvent(MotionEvent event) {
            MotionEvent scaled = toBuffer(event);
            if (scaled == null) return super.dispatchGenericMotionEvent(event);
            boolean handled = super.dispatchGenericMotionEvent(scaled);
            scaled.recycle();
            return handled;
        }
    }

    @Override
    protected String[] getLibraries() {
        return new String[]{"SDL2", "SDL2_ttf", "SDL2_image", "SDL2_mixer", "onsyuri"};
    }

    @Override
    protected void onCreate(android.os.Bundle savedInstanceState) {
        String env = getIntent().getStringExtra(EXTRA_ENV);   // before SDL starts
        for (String pair : env != null ? env.split(";") : new String[0]) {
            int eq = pair.indexOf('=');
            if (eq <= 0) continue;
            try {
                android.system.Os.setenv(pair.substring(0, eq), pair.substring(eq + 1), true);
            } catch (Exception e) {
                android.util.Log.w("3DVN", "ONScripter: setenv " + pair + ": " + e);
            }
        }
        super.onCreate(savedInstanceState);
        touchBar = TouchBar.attach(this, new Keys(), getIntent().getStringExtra(EXTRA_GAME), SETTINGS,
                TOUCHBAR_DEFAULT);
        // Android 13+ hands Back to the app as a callback (no key event): a short Back for SDL
        if (android.os.Build.VERSION.SDK_INT >= 33) {
            getOnBackInvokedDispatcher().registerOnBackInvokedCallback(
                    android.window.OnBackInvokedDispatcher.PRIORITY_DEFAULT, this::pressBack);
        }
    }

    /** The game has ended: end the process before 3DVN is back in front (it waits for it:
     * ThreeDvnActivity.onscripterRunning). */
    @Override
    protected void onPause() {
        super.onPause();
        if (isFinishing()) System.exit(0);
    }

    @Override
    public boolean dispatchTouchEvent(android.view.MotionEvent event) {
        if (touchBar != null && touchBar.onTouch(event)) return true;
        return super.dispatchTouchEvent(event);
    }

    /** A TV remote's Menu key: Android would open its own menu; the engine takes it as Back
     * (the right-click menu). */
    @Override
    public boolean dispatchKeyEvent(KeyEvent event) {
        if (event.getKeyCode() == KeyEvent.KEYCODE_MENU) {
            if (event.getAction() == KeyEvent.ACTION_DOWN && event.getRepeatCount() == 0) {
                SDLActivity.onNativeKeyDown(KeyEvent.KEYCODE_MENU);
            } else if (event.getAction() == KeyEvent.ACTION_UP) {
                SDLActivity.onNativeKeyUp(KeyEvent.KEYCODE_MENU);
            }
            return true;
        }
        return super.dispatchKeyEvent(event);
    }

    @Override
    public void onBackPressed() {   // Android 12 and older, when Back did not come as a key
        pressBack();
    }

    private void pressBack() {
        SDLActivity.onNativeKeyDown(KeyEvent.KEYCODE_BACK);
        handler.postDelayed(() -> SDLActivity.onNativeKeyUp(KeyEvent.KEYCODE_BACK), 50);
    }

    /** Always sideways (the manifest's sensorLandscape): SDL would turn the screen upright for
     * a window taller than wide. */
    @Override
    public void setOrientationBis(int w, int h, boolean resizable, String hint) {
        setRequestedOrientation(android.content.pm.ActivityInfo.SCREEN_ORIENTATION_SENSOR_LANDSCAPE);
        if (touchBar != null) touchBar.setGameSize(4, 3);   // the engine's window is the screen's size
    }

    @Override
    protected String[] getArguments() {
        String game = getIntent().getStringExtra(EXTRA_GAME);
        String lines = getIntent().getStringExtra(EXTRA_ARGS);
        List<String> args = new ArrayList<>();
        if (game == null || !insideOwnFolders(this, game)) {
            // only games in this app's own folders: another app may start this activity
            android.util.Log.w("3DVN", "ONScripter: not a game in the app's folders: " + game);
            game = new File(getExternalFilesDir(null), "onscripter").getAbsolutePath();
            lines = null;
        }
        if (lines == null) {   // started by hand: the game's folder only
            lines = "--root\n" + game + "\n--enc:sjis";
            // the engine opens default.ttf in the current folder ("/" here), not the game's
            if (new File(game, "default.ttf").isFile()) lines += "\n--font\n" + game + "/default.ttf";
        }
        // the render scale: the screen's. A settings file's --render-scale is used only when it
        // has no --width / --height: with them it is a PC window's ("--render-scale 2 --width 1280
        // --height 960"), and the TV gets its own (4 on a 4K TV); alone it is a choice for this
        // device too (e.g. 3 on a slow box)
        int scale = renderScale(), chosen = 0;
        boolean pcWindow = false;
        String[] words = lines.split("\n");
        for (int i = 0; i < words.length; i++) {
            String word = words[i];
            if (word.isEmpty()) continue;
            if (word.equals("--width") || word.equals("--height")) {   // the PC's window size
                pcWindow = true;
                i++;
                continue;
            }
            if (word.equals("--render-scale")) {
                if (++i < words.length && words[i].trim().matches("[1-4]")) {   // else "auto"
                    chosen = Integer.parseInt(words[i].trim());
                }
                continue;
            }
            args.add(word);
        }
        if (chosen > 0 && !pcWindow) scale = chosen;
        String forced = System.getenv("ONSCRIPTER_RENDER_SCALE");   // tests (env extra): this scale
        if (forced != null && forced.matches("[1-4]")) scale = Integer.parseInt(forced);
        args.add("--render-scale");
        args.add(String.valueOf(scale));
        // sharp pixels also with a scale from the settings file: smooth enlargement lets the
        // neighbouring cell of a button image bleed in (a thin line above Tsukihime's menu entries)
        if (!args.contains("--sharp-pixels")) args.add("--sharp-pixels");
        android.util.Log.i("3DVN", "ONScripter: " + args);
        return args.toArray(new String[0]);
    }

    /** The largest whole multiple of the game's height that fits the engine's picture (the
     * screen's real height on a 4K TV under a 1080p UI; 1080p: 2, 1440p: 3, 4K: 4), at least 1. */
    private int renderScale() {
        android.graphics.Point buffer = nativeBufferSize(this);
        int height = buffer != null ? buffer.y : appSize(this).y;
        return Math.max(1, Math.min(MAX_RENDER_SCALE, height / GAME_HEIGHT));
    }

    /** In the app's onscripter/, kirikiri/ or 3dvn/games/ folder (internal storage or a drive). */
    static boolean insideOwnFolders(android.content.Context context, String path) {
        try {
            String game = new File(path).getCanonicalPath() + "/";
            for (File dir : context.getExternalFilesDirs(null)) {
                if (dir == null) continue;
                String own = dir.getCanonicalPath();
                if (game.startsWith(own + "/onscripter/") || game.startsWith(own + "/kirikiri/")
                        || game.startsWith(own + "/3dvn/games/")) return true;
            }
        } catch (java.io.IOException ignored) {
            // not a usable path
        }
        return false;
    }

    /** The touch bar's buttons as the engine's keys (patches/onsyuri-tvcontrols.patch). */
    private final class Keys implements TouchBar.Actions {
        @Override
        public void keyDown(int keyCode) {   // Skip: Ctrl, skips while held
            SDLActivity.onNativeKeyDown(keyCode);
        }

        @Override
        public void keyUp(int keyCode) {
            SDLActivity.onNativeKeyUp(keyCode);
        }

        @Override
        public void button(String name) {
            switch (name) {
                case "auto": press(KeyEvent.KEYCODE_A, 80); break;                  // auto mode on / off
                case "history": press(KeyEvent.KEYCODE_MEDIA_REWIND, 80); break;    // the lookback
                case "menu": press(KeyEvent.KEYCODE_BACK, 80); break;               // right click
                case "quit": press(KeyEvent.KEYCODE_BACK, 1000); break;             // Back held: "Quit the game?"
                default: break;
            }
        }

        private void press(int keyCode, long ms) {
            SDLActivity.onNativeKeyDown(keyCode);
            handler.postDelayed(() -> SDLActivity.onNativeKeyUp(keyCode), ms);
        }
    }
}
