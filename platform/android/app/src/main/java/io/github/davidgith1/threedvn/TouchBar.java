package io.github.davidgith1.threedvn;

import android.app.Activity;
import android.content.pm.PackageManager;
import android.graphics.Canvas;
import android.graphics.Paint;
import android.graphics.Path;
import android.graphics.RectF;
import android.os.Build;
import android.os.Handler;
import android.os.Looper;
import android.view.HapticFeedbackConstants;
import android.view.KeyEvent;
import android.view.MotionEvent;
import android.view.View;
import android.view.ViewGroup;
import android.view.WindowInsets;

import java.io.BufferedReader;
import java.io.File;
import java.io.FileInputStream;
import java.io.InputStreamReader;
import java.nio.charset.StandardCharsets;

/**
 * Big buttons for touch screens in the black bars beside the picture of a game in another
 * engine (KiriKiriActivity, ONScripterActivity): a game made for a desktop window has buttons a
 * few millimetres tall on a phone. They send what the remote / controller mapping sends, through
 * the engine's Actions (KiriKiri: KiriKiriInput; ONScripter: ONScripterActivity's keys):
 *
 *   Skip     held: Ctrl while held (G-Senjou, NScripter games: skips); tapped: Ctrl stays
 *            down (the button lit) until Skip is tapped again or the game is touched
 *   Auto     auto mode on / off
 *   Log      the backlog (in it: further back)
 *   Menu     as Back on a remote (G-Senjou: Config; NScripter: the right-click menu; in a menu:
 *            back out; in a yes / no dialog: No)
 *   Q.Save, Q.Load  (KiriKiri only: G-Senjou's F4 / F5)
 *   Quit     the game's quit question
 *
 * Shown only where the screen is wider than the game (phones; not on a 16:9 TV), clear of the
 * display cutout and the edge gestures (TouchBarLayout); dimmed while unused. Turned off,
 * forced on or rearranged by a line "touchbar ..." in the game's settings file (<name>.kirikiri.txt,
 * <name>.onscripter.txt; or an intent extra "touchbar", for tests), see TouchBarLayout.parseSetting.
 */
final class TouchBar extends View {

    /** What the buttons do in an engine. */
    interface Actions {
        /** Skip held or latched: Ctrl down / up. */
        void keyDown(int keyCode);
        void keyUp(int keyCode);
        /** A tap on the button `name` ("auto", "history", "menu", "qsave", "qload", "quit"). */
        void button(String name);
    }

    static final String EXTRA_TOUCHBAR = "touchbar";

    private static final long HOLD_MS = 350;        // Skip held this long: Ctrl until released
    private static final long DIM_AFTER_MS = 4000;
    private static final float BRIGHT = 0.9f, DIM = 0.35f;

    private final Actions input;
    private final TouchBarLayout.Setting setting;
    private final String[] names;       // left buttons, then right
    private final float density;
    private final Handler handler = new Handler(Looper.getMainLooper());
    private final Paint frame = new Paint(Paint.ANTI_ALIAS_FLAG), fill = new Paint(Paint.ANTI_ALIAS_FLAG),
            icon = new Paint(Paint.ANTI_ALIAS_FLAG), label = new Paint(Paint.ANTI_ALIAS_FLAG);

    private float gameAspect = 16f / 9f;
    private int[] cutout = new int[4], gestures = new int[4];
    private TouchBarLayout.Result layout;

    // the finger on the bar (one at a time)
    private boolean tracking, holding;
    /** Skip tapped: Ctrl kept down until the next tap on Skip or on the game */
    private boolean skipLatched;
    private int pressed = -1;
    private final Runnable hold = this::held;

    /** Skip held: Ctrl down until the finger lifts. */
    private void held() {
        if (pressed >= 0 && "skip".equals(names[pressed]) && !skipLatched) {
            holding = true;
            input.keyDown(KeyEvent.KEYCODE_CTRL_LEFT);
            invalidate();
        }
    }
    private final Runnable dim = () -> animate().alpha(DIM).setDuration(600);

    /** The bar for this game, added over the activity's views; null when turned off.
     * `settings`: the game's settings file's suffix (".kirikiri.txt"); `defaults`: its buttons
     * when the file names none ("left ... | right ..."). */
    static TouchBar attach(Activity activity, Actions input, String game, String settings, String defaults) {
        String value = activity.getIntent().getStringExtra(EXTRA_TOUCHBAR);
        if (value == null) value = settingLine(game, settings, "touchbar");
        TouchBarLayout.Setting setting = TouchBarLayout.parseSetting(value, defaults);
        if (setting.mode.equals("off")) return null;
        // TVs (no touch screen) have the remote / controller mapping instead
        if (!setting.mode.equals("on")
                && !activity.getPackageManager().hasSystemFeature(PackageManager.FEATURE_TOUCHSCREEN)) {
            return null;
        }
        TouchBar bar = new TouchBar(activity, input, setting);
        activity.addContentView(bar, new ViewGroup.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));
        return bar;
    }

    private TouchBar(Activity activity, Actions input, TouchBarLayout.Setting setting) {
        super(activity);
        this.input = input;
        this.setting = setting;
        java.util.List<String> all = new java.util.ArrayList<>(setting.left);
        all.addAll(setting.right);
        this.names = all.toArray(new String[0]);
        this.density = getResources().getDisplayMetrics().density;
        frame.setStyle(Paint.Style.STROKE);
        frame.setStrokeWidth(1.5f * density);
        frame.setColor(0xB0FFFFFF);
        fill.setColor(0x40FFFFFF);
        icon.setStyle(Paint.Style.STROKE);
        icon.setStrokeWidth(2.5f * density);
        icon.setStrokeCap(Paint.Cap.ROUND);
        icon.setStrokeJoin(Paint.Join.ROUND);
        icon.setColor(0xFFFFFFFF);
        label.setColor(0xFFFFFFFF);
        label.setTextAlign(Paint.Align.CENTER);
        label.setTextSize(12 * density);
        label.setFakeBoldText(true);
        setFocusable(false);
        setAlpha(BRIGHT);
        handler.postDelayed(dim, DIM_AFTER_MS);
        setOnApplyWindowInsetsListener((view, insets) -> {
            readInsets(insets);
            return insets;
        });
    }

    /** The size the engine made its window: the picture's aspect, if it is the game's size (a
     * full-screen window has the screen's: then 16:9 stays, G-Senjou's). Any thread. */
    void setGameSize(int width, int height) {
        if (width <= 0 || height <= 0) return;
        android.util.DisplayMetrics screen = new android.util.DisplayMetrics();
        ((Activity) getContext()).getWindowManager().getDefaultDisplay().getRealMetrics(screen);
        float aspect = (float) width / height;
        float screenAspect = (float) Math.max(screen.widthPixels, screen.heightPixels)
                / Math.max(1, Math.min(screen.widthPixels, screen.heightPixels));
        if (Math.abs(aspect / screenAspect - 1) < 0.02f) return;
        handler.post(() -> {
            gameAspect = (float) width / height;
            relayout();
        });
    }

    private void readInsets(WindowInsets insets) {
        if (insets == null) return;
        int[] cut = new int[4], gest = new int[4];
        if (Build.VERSION.SDK_INT >= 30) {
            android.graphics.Insets c = insets.getInsets(WindowInsets.Type.displayCutout());
            android.graphics.Insets g = insets.getInsets(WindowInsets.Type.systemGestures()
                    | WindowInsets.Type.mandatorySystemGestures());
            cut = new int[]{c.left, c.top, c.right, c.bottom};
            gest = new int[]{g.left, g.top, g.right, g.bottom};
        } else {
            if (Build.VERSION.SDK_INT >= 28 && insets.getDisplayCutout() != null) {
                android.view.DisplayCutout c = insets.getDisplayCutout();
                cut = new int[]{c.getSafeInsetLeft(), c.getSafeInsetTop(), c.getSafeInsetRight(), c.getSafeInsetBottom()};
            }
            if (Build.VERSION.SDK_INT >= 29) {
                android.graphics.Insets g = insets.getSystemGestureInsets();
                gest = new int[]{g.left, g.top, g.right, g.bottom};
            }
        }
        if (!java.util.Arrays.equals(cut, cutout) || !java.util.Arrays.equals(gest, gestures)) {
            cutout = cut;
            gestures = gest;
            relayout();
        }
    }

    @Override
    protected void onSizeChanged(int w, int h, int oldw, int oldh) {
        super.onSizeChanged(w, h, oldw, oldh);
        readInsets(getRootWindowInsets());   // in case the listener missed them
        relayout();
    }

    private void relayout() {
        if (getWidth() == 0 || getHeight() == 0) return;
        layout = TouchBarLayout.compute(getWidth(), getHeight(), gameAspect, cutout, gestures,
                density, setting.left.size(), setting.right.size(), setting.mode.equals("on"));
        android.util.Log.i("3DVN", "touch bar: " + getWidth() + "x" + getHeight()
                + " game " + layout.game + " left " + layout.leftArea + " right " + layout.rightArea);
        invalidate();
    }

    // ------------------------------------------------------------------------------- touch --

    /** From the activity, before the game sees it: true when the touch is the bar's. */
    boolean onTouch(MotionEvent event) {
        int action = event.getActionMasked();
        if (!tracking && action != MotionEvent.ACTION_DOWN) return false;
        int[] at = new int[2];
        getLocationInWindow(at);
        float x = event.getX(0) - at[0], y = event.getY(0) - at[1];
        switch (action) {
            case MotionEvent.ACTION_DOWN:
                if (!onBar(x, y)) {
                    releaseSkip();   // a touch on the game ends a latched skip (as KAG's click)
                    return false;
                }
                tracking = true;
                holding = false;
                pressed = buttonAt(x, y);
                brighten();
                if (pressed >= 0) {
                    performHapticFeedback(HapticFeedbackConstants.VIRTUAL_KEY);
                    handler.postDelayed(hold, HOLD_MS);
                }
                invalidate();
                break;
            case MotionEvent.ACTION_MOVE:
                if (pressed >= 0 && !holding && buttonAt(x, y) != pressed) {
                    handler.removeCallbacks(hold);   // slid off: nothing
                    pressed = -1;
                    invalidate();
                }
                break;
            case MotionEvent.ACTION_UP:
            case MotionEvent.ACTION_CANCEL:
                handler.removeCallbacks(hold);
                if (holding) {
                    input.keyUp(KeyEvent.KEYCODE_CTRL_LEFT);
                } else if (pressed >= 0 && action == MotionEvent.ACTION_UP) {
                    fire(names[pressed]);
                }
                tracking = holding = false;
                pressed = -1;
                brighten();
                invalidate();
                break;
            default:
                break;   // more fingers: still the bar's
        }
        return true;
    }

    /** In a side area that has buttons (the whole bar beside the picture is the bar's). */
    private boolean onBar(float x, float y) {
        TouchBarLayout.Result l = layout;
        if (l == null || !l.visible()) return false;
        if (l.leftArea != null && x < Math.max(l.leftArea.right, l.game.left)) return true;
        return l.rightArea != null && x >= Math.min(l.rightArea.left, l.game.right);
    }

    private int buttonAt(float x, float y) {
        TouchBarLayout.Result l = layout;
        if (l == null) return -1;
        float grow = 4 * density;   // a little beyond the frame counts
        for (int i = 0; i < l.buttons.length; i++) {
            TouchBarLayout.Box b = l.buttons[i];
            if (b != null && x >= b.left - grow && x < b.right + grow && y >= b.top - grow && y < b.bottom + grow) {
                return i;
            }
        }
        return -1;
    }

    private void fire(String name) {
        switch (name) {
            case "skip":   // S (skipToStop) only advanced a line here: Ctrl, latched
                if (skipLatched) {
                    releaseSkip();
                } else {
                    skipLatched = true;
                    input.keyDown(KeyEvent.KEYCODE_CTRL_LEFT);
                }
                break;
            default: input.button(name); break;
        }
    }

    private void releaseSkip() {
        if (!skipLatched) return;
        skipLatched = false;
        input.keyUp(KeyEvent.KEYCODE_CTRL_LEFT);
        invalidate();
    }

    /** Leaving the game (Home, a dialog of the system): no key stays down. */
    @Override
    public void onWindowFocusChanged(boolean hasFocus) {
        super.onWindowFocusChanged(hasFocus);
        if (!hasFocus) {
            releaseSkip();
            if (holding) {
                holding = false;
                input.keyUp(KeyEvent.KEYCODE_CTRL_LEFT);
            }
        }
    }

    private void brighten() {
        handler.removeCallbacks(dim);
        animate().cancel();
        setAlpha(BRIGHT);
        handler.postDelayed(dim, DIM_AFTER_MS);
    }

    // ------------------------------------------------------------------------------ drawing --

    @Override
    protected void onDraw(Canvas canvas) {
        TouchBarLayout.Result l = layout;
        if (l == null || !l.visible()) return;
        float radius = 10 * density;
        for (int i = 0; i < l.buttons.length; i++) {
            TouchBarLayout.Box b = l.buttons[i];
            if (b == null) continue;
            RectF r = new RectF(b.left, b.top, b.right, b.bottom);
            r.inset(frame.getStrokeWidth() / 2, frame.getStrokeWidth() / 2);
            boolean lit = "skip".equals(names[i]) && (skipLatched || (i == pressed && holding));
            if (i == pressed || lit) canvas.drawRoundRect(r, radius, radius, fill);
            canvas.drawRoundRect(r, radius, radius, frame);
            boolean withLabel = b.height() >= 52 * density;
            float iconSize = Math.min(b.width(), b.height()) * (withLabel ? 0.36f : 0.5f);
            float cx = b.left + b.width() / 2;
            float cy = withLabel ? b.top + b.height() * 0.40f : b.top + b.height() / 2;
            drawIcon(canvas, names[i], cx, cy, iconSize / 2, lit);
            if (withLabel) {
                String text = title(names[i]);   // smaller to fit a narrow button
                label.setTextSize(12 * density);
                float fits = (b.width() - 8 * density) / label.measureText(text);
                if (fits < 1) label.setTextSize(12 * density * Math.max(fits, 0.6f));
                canvas.drawText(text, cx, b.bottom - b.height() * 0.13f, label);
            }
        }
    }

    private static String title(String name) {
        switch (name) {
            case "skip": return "Skip";
            case "auto": return "Auto";
            case "history": return "Log";
            case "menu": return "Menu";
            case "qsave": return "Q.Save";
            case "qload": return "Q.Load";
            case "quit": return "Quit";
            default: return name;
        }
    }

    /** A line icon of half-size s around (x, y). */
    private void drawIcon(Canvas canvas, String name, float x, float y, float s, boolean active) {
        Path p = new Path();
        switch (name) {
            case "skip":   // two triangles
                triangle(p, x - s, y, s);
                triangle(p, x, y, s);
                if (active) icon.setStyle(Paint.Style.FILL_AND_STROKE);
                break;
            case "auto":   // one triangle
                triangle(p, x - s * 0.5f, y, s);
                break;
            case "history": {   // an arrow turning back round a clock
                RectF oval = new RectF(x - s, y - s, x + s, y + s);
                p.addArc(oval, 200, 290);
                float ax = x - s * 0.94f, ay = y - s * 0.34f;   // the arc's start (200 degrees)
                p.moveTo(ax - s * 0.35f, ay - s * 0.45f);
                p.lineTo(ax, ay);
                p.lineTo(ax + s * 0.45f, ay - s * 0.25f);
                p.moveTo(x, y - s * 0.55f);
                p.lineTo(x, y);
                p.lineTo(x + s * 0.4f, y + s * 0.3f);
                break;
            }
            case "menu":   // three lines
                for (int k = -1; k <= 1; k++) {
                    p.moveTo(x - s, y + k * s * 0.7f);
                    p.lineTo(x + s, y + k * s * 0.7f);
                }
                break;
            case "qsave":   // arrow down onto a tray
            case "qload": { // arrow up from a tray
                boolean down = name.equals("qsave");
                p.moveTo(x, y - s);
                p.lineTo(x, y + s * 0.4f);
                float tip = down ? y + s * 0.4f : y - s, back = down ? -s * 0.5f : s * 0.5f;
                p.moveTo(x - s * 0.5f, tip + back);
                p.lineTo(x, tip);
                p.lineTo(x + s * 0.5f, tip + back);
                p.moveTo(x - s, y + s * 0.4f);
                p.lineTo(x - s, y + s);
                p.lineTo(x + s, y + s);
                p.lineTo(x + s, y + s * 0.4f);
                break;
            }
            case "quit":   // a cross
                p.moveTo(x - s * 0.8f, y - s * 0.8f);
                p.lineTo(x + s * 0.8f, y + s * 0.8f);
                p.moveTo(x + s * 0.8f, y - s * 0.8f);
                p.lineTo(x - s * 0.8f, y + s * 0.8f);
                break;
            default:
                break;
        }
        canvas.drawPath(p, icon);
        icon.setStyle(Paint.Style.STROKE);
    }

    /** A triangle pointing right, its left side at x. */
    private static void triangle(Path p, float x, float y, float s) {
        p.moveTo(x, y - s * 0.8f);
        p.lineTo(x + s, y);
        p.lineTo(x, y + s * 0.8f);
        p.close();
    }

    // ----------------------------------------------------------------------------- setting --

    /** The value of a line "<key> <value>" in the game's <name><suffix> (<name>.kirikiri.txt next
     * to the game folder, as 3DVN reads it), or null. `game` is the folder, or a file in it
     * (KiriKiri's data.xp3 / .exe). */
    static String settingLine(String game, String suffix, String key) {
        if (game == null) return null;
        File path = new File(game);
        File folder = path.isFile() ? path.getParentFile() : path;
        if (folder == null || folder.getParentFile() == null) return null;
        File file = new File(folder.getParentFile(), folder.getName() + suffix);
        if (!file.isFile()) return null;
        try (BufferedReader in = new BufferedReader(new InputStreamReader(
                new FileInputStream(file), StandardCharsets.UTF_8))) {
            String line;
            while ((line = in.readLine()) != null) {
                line = line.trim();
                if (line.startsWith("﻿")) line = line.substring(1);
                String[] parts = line.split("[ \t]", 2);
                String word = parts[0];
                int space = parts.length < 2 ? -1 : word.length();
                if (word.equalsIgnoreCase(key)) return space < 0 ? "" : line.substring(space + 1).trim();
            }
        } catch (java.io.IOException failed) {
            android.util.Log.w("3DVN", "cannot read " + file, failed);
        }
        return null;
    }
}
