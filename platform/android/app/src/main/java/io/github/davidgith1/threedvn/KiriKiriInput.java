package io.github.davidgith1.threedvn;

import android.os.Handler;
import android.os.Looper;
import android.view.InputDevice;
import android.view.KeyEvent;
import android.view.MotionEvent;
import android.view.View;
import android.view.ViewConfiguration;

import org.libsdl.app.SDLActivity;

/**
 * Touch, TV remote and controller for KiriKiri games (KiriKiriActivity): turned into the mouse
 * and keys a KAG game on a PC expects, before SDL sees them.
 *
 * Touch: a tap is a left click (on release); holding a finger still (half a second) or a tap
 * with two fingers is a right click (KAG: the menu, or hide the text, or back out); a finger
 * that moves sideways drags with the left button (sliders). A finger (or two) moving up or down
 * turns the mouse wheel, one step per SCROLL_STEP_DP: down = wheel up (opens the backlog, then
 * scrolls back in it), up = wheel down (forward in the backlog, closes it at its end; in the
 * game KAG takes it as a click, so a swipe up there gives one step only, unless the backlog
 * was opened in the last minute).
 *
 * The touch bar beside the picture (TouchBar) sends its actions through the methods
 * under "actions" below.
 *
 * Keys (KAG 3's own: Enter next / choose, A auto mode, F skip to the next choice, held Ctrl
 * skips; the arrows move between buttons; the wheel opens the backlog). "Back" is Android's Back
 * key handed on to the engine: its key script (platform/kirikiri/src/Builtin3dvn.cpp,
 * TVP3dvnPadScript) makes it the game's back / menu, a right click (G-Senjou: Config; in a
 * menu or the backlog: back out), and in a yes / no dialog Esc ("No"). Esc itself is not sent:
 * G-Senjou asks "Exit the game?" on Esc, even in its menus.
 *
 *   remote centre, Enter, controller A          Enter (in a menu: press the focused button)
 *   Back, Menu, controller B / START            Back (menu, back out, No)
 *   Back held (remote), controller SELECT held  quit the game (it asks first)
 *   Menu held                                   F4 (G-Senjou: quick save)
 *   play / pause held                           F5 (G-Senjou: quick load; it asks first)
 *   controller L3 / R3 (stick buttons)          F4 / F5 (quick save / quick load)
 *   (a game without quick save, `quicksave off` in its .kirikiri.txt: Menu held and L3 are F10,
 *   the game's menu bar (the engine shows Window.menu as a list: Fate/hollow ataraxia's patch
 *   options); play / pause held and R3 do nothing more, play / pause is plain A)
 *   controller X, left shoulder, rewind         mouse wheel up (backlog, in KAG and in games
 *                                               that move it to another key, like G-Senjou)
 *   controller Y, play / pause                  A (auto mode)
 *   right shoulder / trigger, fast-forward      Ctrl, held (skip)
 *   left trigger, controller SELECT             F (skip to the next choice)
 *   D-pad (keys, or a controller's hat)         the arrow keys
 *
 * Controllers' buttons are turned into these keys too (instead of SDL's controller buttons), so
 * every device behaves the same; the sticks still reach SDL.
 */
final class KiriKiriInput implements TouchBar.Actions {

    private static final int BUTTON_PRIMARY = MotionEvent.BUTTON_PRIMARY;
    private static final int BUTTON_SECONDARY = MotionEvent.BUTTON_SECONDARY;
    private static final long LONG_PRESS_MS = 500;
    /** Keys stay down at least this long: KAG checks System.getKeyState(VK_RETURN) when it
     * handles the key, and a remote's quick press (or adb's) is already up by then. */
    private static final long MIN_PRESS_MS = 150;

    private final SDLActivity activity;
    private final Handler handler = new Handler(Looper.getMainLooper());
    private final int slop;

    // touch: one gesture at a time
    private boolean touching, dragging, decided, twoFingers;
    private float downX, downY, lastX = -1, lastY = -1;

    // vertical swipes: the mouse wheel
    private static final float SCROLL_STEP_DP = 40;
    private static final float WHEEL_NOTCH = 120;
    /** After the backlog was opened (a wheel step up), swipes up scroll on for this long. */
    private static final long HISTORY_RECENT_MS = 60000;
    private final float scrollStep;
    private boolean scrolling;
    private float scrolledTo;
    private int wheelDownsInGesture;
    private long wheelUpAt = -HISTORY_RECENT_MS;
    private View surface;
    private final Runnable longPress = () -> {
        if (touching && !decided) {
            decided = true;
            click(BUTTON_SECONDARY, lastX, lastY);
        }
    };

    // a key with another action when held (Back, SELECT: quit; Menu, play / pause: quick
    // save / load): it acts on release, or once held long enough
    private int heldKey;
    private boolean heldDone;
    private final Runnable held = () -> {
        heldDone = true;
        int action = withoutQuickSave(holdAction(heldKey));
        if (action == QUIT) SDLActivity.nativeSendQuit();   // the game's own "quit?" question
        else if (action != 0) press(action);
    };

    /** The game has quick save / load on F4 / F5 (G-Senjou); `quicksave off` in the game's
     * .kirikiri.txt (Fate/hollow ataraxia: none): Menu held / L3 are F10 (the game's menu bar),
     * play-pause held / R3 do nothing more. */
    private final boolean quickSave;

    KiriKiriInput(SDLActivity activity, boolean quickSave) {
        this.activity = activity;
        this.quickSave = quickSave;
        this.slop = ViewConfiguration.get(activity).getScaledTouchSlop();
        this.scrollStep = SCROLL_STEP_DP * activity.getResources().getDisplayMetrics().density;
    }

    // ------------------------------------------------------------------------------- touch --

    /** Returns true when the event was handled here (a finger on the touch screen). */
    boolean onTouch(MotionEvent event, View surface) {
        if (!event.isFromSource(InputDevice.SOURCE_TOUCHSCREEN)
                || event.getToolType(0) != MotionEvent.TOOL_TYPE_FINGER) {
            return false;   // mouse, stylus...: SDL as usual
        }
        this.surface = surface;
        int[] at = new int[2];
        surface.getLocationInWindow(at);
        float x = event.getX(0) - at[0], y = event.getY(0) - at[1];
        switch (event.getActionMasked()) {
            case MotionEvent.ACTION_DOWN:
                touching = true;
                dragging = decided = twoFingers = scrolling = false;
                wheelDownsInGesture = 0;
                downX = lastX = x;
                downY = lastY = y;
                mouse(0, MotionEvent.ACTION_MOVE, x, y);
                handler.postDelayed(longPress, LONG_PRESS_MS);
                break;
            case MotionEvent.ACTION_POINTER_DOWN:
                if (!decided && !dragging) twoFingers = true;
                break;
            case MotionEvent.ACTION_MOVE:
                lastX = x;
                lastY = y;
                if (!decided && !dragging && Math.hypot(x - downX, y - downY) > slop
                        && Math.abs(y - downY) > 1.5f * Math.abs(x - downX)) {
                    // up or down (one finger or two): the wheel
                    handler.removeCallbacks(longPress);
                    scrolling = decided = true;
                    scrolledTo = downY;
                }
                if (scrolling) {
                    scroll(y);
                    break;
                }
                if (!decided && !dragging && !twoFingers
                        && Math.hypot(x - downX, y - downY) > slop) {
                    // a drag: press where the finger came down, then follow it
                    handler.removeCallbacks(longPress);
                    dragging = decided = true;
                    mouse(BUTTON_PRIMARY, MotionEvent.ACTION_DOWN, downX, downY);
                }
                mouse(0, MotionEvent.ACTION_MOVE, x, y);
                break;
            case MotionEvent.ACTION_UP:
            case MotionEvent.ACTION_CANCEL:
                handler.removeCallbacks(longPress);
                boolean cancel = event.getActionMasked() == MotionEvent.ACTION_CANCEL;
                if (dragging) {
                    mouse(0, MotionEvent.ACTION_UP, x, y);
                } else if (!decided && !cancel) {
                    click(twoFingers ? BUTTON_SECONDARY : BUTTON_PRIMARY, downX, downY);
                }
                touching = false;
                break;
            default:
                break;
        }
        return true;
    }

    private void click(int button, float x, float y) {
        mouse(button, MotionEvent.ACTION_DOWN, x, y);
        mouse(0, MotionEvent.ACTION_UP, x, y);
    }

    /** The mouse at a position in the surface view's pixels: in the surface's buffer's, which
     * SDL takes as the window's (larger on a 4K TV under a 1080p UI: NativeSizeSurface). */
    private void mouse(int button, int action, float x, float y) {
        if (surface instanceof NativeSizeSurface) {
            NativeSizeSurface sized = (NativeSizeSurface) surface;
            x = sized.toBufferX(x);
            y = sized.toBufferY(y);
        }
        SDLActivity.onNativeMouse(button, action, x, y, false);
    }

    /** A vertical swipe now at y: a wheel step for each SCROLL_STEP_DP moved. */
    private void scroll(float y) {
        while (y - scrolledTo >= scrollStep) {   // finger down: back in the text
            scrolledTo += scrollStep;
            wheel(true);
        }
        while (scrolledTo - y >= scrollStep) {   // finger up: forward
            scrolledTo -= scrollStep;
            if (allowWheelDown(wheelDownsInGesture, now() - wheelUpAt)) {
                wheelDownsInGesture++;
                wheel(false);
            }
        }
    }

    /** In the game a wheel step down is a click (the next line): one per swipe, unless the
     * backlog was opened lately (then the swipe is scrolling it). */
    static boolean allowWheelDown(int alreadyInGesture, long sinceWheelUp) {
        return alreadyInGesture == 0 || sinceWheelUp < HISTORY_RECENT_MS;
    }

    private static long now() {
        return android.os.SystemClock.uptimeMillis();
    }

    // ----------------------------------------------------------------------------- actions --
    // (TouchBar's buttons; the keys are G-Senjou's defaults, see the README)

    /** One step of the mouse wheel, where the mouse is. Kirikiri SDL2 hands SDL's wheel amount
     * to the scripts as it is, while KAG counts in Windows' units (120 a notch: the backlog
     * scrolls delta \ 120 lines, so 1 would open it but never scroll or close it). */
    void wheel(boolean up) {
        if (up) wheelUpAt = now();
        SDLActivity.onNativeMouse(0, MotionEvent.ACTION_SCROLL, 0f, up ? WHEEL_NOTCH : -WHEEL_NOTCH, false);
    }

    /** The game's back / menu, as Back on a remote (see the keys below): Config in G-Senjou,
     * backs out of its screens, "No" in a yes / no dialog. */
    void menu() {
        press(KeyEvent.KEYCODE_BACK);
    }

    /** A key pressed and released (held MIN_PRESS_MS). */
    void pressKey(int keyCode) {
        press(keyCode);
    }

    @Override
    public void keyDown(int keyCode) {
        SDLActivity.onNativeKeyDown(keyCode);
    }

    @Override
    public void keyUp(int keyCode) {
        SDLActivity.onNativeKeyUp(keyCode);
    }

    /** The touch bar's buttons (Skip is keyDown / keyUp of Ctrl). */
    @Override
    public void button(String name) {
        switch (name) {
            case "auto": pressKey(KeyEvent.KEYCODE_A); break;
            case "history": wheel(true); break;
            case "menu": menu(); break;   // as Back on a remote
            case "qsave": pressKey(KeyEvent.KEYCODE_F4); break;
            case "qload": pressKey(KeyEvent.KEYCODE_F5); break;
            case "quit": quit(); break;
            default: break;
        }
    }

    /** The game's own quit question (as closing its window on a PC). */
    void quit() {
        SDLActivity.nativeSendQuit();
    }

    // -------------------------------------------------------------------------------- keys --

    /** mapKey: not a key but the mouse wheel turned up once. */
    private static final int WHEEL_UP = -1;
    /** holdAction: the game's quit question. */
    private static final int QUIT = -2;
    private static final long QUIT_HOLD_MS = 1500;
    private static final long SAVE_HOLD_MS = 800;

    /** The key KiriKiri gets for an Android key, 0 to leave it to SDL / Android. */
    static int mapKey(int keyCode) {
        switch (keyCode) {
            case KeyEvent.KEYCODE_DPAD_CENTER:
            case KeyEvent.KEYCODE_ENTER:
            case KeyEvent.KEYCODE_NUMPAD_ENTER:
            case KeyEvent.KEYCODE_BUTTON_A:
                return KeyEvent.KEYCODE_ENTER;
            case KeyEvent.KEYCODE_BACK:
            case KeyEvent.KEYCODE_MENU:
            case KeyEvent.KEYCODE_BUTTON_B:
            case KeyEvent.KEYCODE_BUTTON_START:
                return KeyEvent.KEYCODE_BACK;   // SDL's AC_BACK: the engine's back / menu
            case KeyEvent.KEYCODE_BUTTON_X:
            case KeyEvent.KEYCODE_BUTTON_L1:
            case KeyEvent.KEYCODE_MEDIA_REWIND:
                return WHEEL_UP;
            case KeyEvent.KEYCODE_BUTTON_Y:
            case KeyEvent.KEYCODE_MEDIA_PLAY_PAUSE:
            case KeyEvent.KEYCODE_MEDIA_PLAY:
            case KeyEvent.KEYCODE_MEDIA_PAUSE:
                return KeyEvent.KEYCODE_A;
            case KeyEvent.KEYCODE_BUTTON_R1:
            case KeyEvent.KEYCODE_BUTTON_R2:
            case KeyEvent.KEYCODE_MEDIA_FAST_FORWARD:
                return KeyEvent.KEYCODE_CTRL_LEFT;
            case KeyEvent.KEYCODE_BUTTON_L2:
            case KeyEvent.KEYCODE_BUTTON_SELECT:
                return KeyEvent.KEYCODE_F;
            case KeyEvent.KEYCODE_BUTTON_THUMBL:
                return KeyEvent.KEYCODE_F4;   // G-Senjou's quick save
            case KeyEvent.KEYCODE_BUTTON_THUMBR:
                return KeyEvent.KEYCODE_F5;   // quick load
            case KeyEvent.KEYCODE_DPAD_UP:
            case KeyEvent.KEYCODE_DPAD_DOWN:
            case KeyEvent.KEYCODE_DPAD_LEFT:
            case KeyEvent.KEYCODE_DPAD_RIGHT:
                return keyCode;   // as they are, but held long enough (KAG checks them too)
            default:
                return 0;
        }
    }

    /** What an Android key does when held instead (0: nothing, it is an ordinary key). */
    static int holdAction(int keyCode) {
        switch (keyCode) {
            case KeyEvent.KEYCODE_BACK:
            case KeyEvent.KEYCODE_BUTTON_SELECT:
                return QUIT;
            case KeyEvent.KEYCODE_MENU:
                return KeyEvent.KEYCODE_F4;
            case KeyEvent.KEYCODE_MEDIA_PLAY_PAUSE:
                return KeyEvent.KEYCODE_F5;
            default:
                return 0;
        }
    }

    /** A key as this game takes it: without quick save, F4 (Menu held, L3) is F10, the menu bar
     * (platform/kirikiri/src/Builtin3dvn.cpp, TVP3dvnMenuBarScript), and F5 is nothing (0). */
    private int withoutQuickSave(int key) {
        if (quickSave) return key;
        if (key == KeyEvent.KEYCODE_F4) return KeyEvent.KEYCODE_F10;
        if (key == KeyEvent.KEYCODE_F5) return 0;
        return key;
    }

    /** Returns true when the event was handled here. */
    boolean onKey(KeyEvent event) {
        int code = event.getKeyCode();
        int mapped = mapKey(code);
        if (mapped == 0) return false;
        if (mapped == WHEEL_UP) {
            if (event.getAction() == KeyEvent.ACTION_DOWN) {
                wheel(true);
            }
            return true;
        }
        int hold = withoutQuickSave(holdAction(code));
        mapped = withoutQuickSave(mapped);
        if (mapped == 0) return true;
        if (event.getAction() == KeyEvent.ACTION_DOWN) {
            if (event.getRepeatCount() == 0) {
                if (hold != 0) {
                    // acts on release: held, it does the other thing instead
                    heldKey = code;
                    heldDone = false;
                    handler.postDelayed(held, hold == QUIT ? QUIT_HOLD_MS : SAVE_HOLD_MS);
                } else {
                    SDLActivity.onNativeKeyDown(mapped);
                    downAt = event.getEventTime();
                }
            } else if (hold == 0 && mapped != KeyEvent.KEYCODE_BACK) {
                SDLActivity.onNativeKeyDown(mapped);   // held: KAG's own repeat handling
            }
        } else if (event.getAction() == KeyEvent.ACTION_UP) {
            if (hold != 0) {
                if (code == heldKey) {
                    handler.removeCallbacks(held);
                    heldKey = 0;
                    if (!heldDone && !event.isCanceled()) press(mapped);
                }
            } else {
                release(mapped, MIN_PRESS_MS - (event.getEventTime() - downAt));
            }
        }
        return true;
    }

    private long downAt;

    /** Key up now, or after `delay` ms. */
    private void release(int key, long delay) {
        if (delay <= 0) SDLActivity.onNativeKeyUp(key);
        else handler.postDelayed(() -> SDLActivity.onNativeKeyUp(key), delay);
    }

    /** Back as a gesture (Android 13+ hands it to the app as a callback, not a key). */
    void onBackGesture() {
        menu();
    }

    // a controller's D-pad as a hat (AXIS_HAT_X / Y; the Shield controller): the arrow keys
    private int hatX, hatY;

    /** Joystick motion (from dispatchGenericMotionEvent): the hat as the D-pad keys. Returns
     * true when the event was handled here. */
    boolean onMotion(MotionEvent event) {
        if (!event.isFromSource(InputDevice.SOURCE_JOYSTICK)
                || event.getActionMasked() != MotionEvent.ACTION_MOVE
                || event.getDevice() == null
                || event.getDevice().getMotionRange(MotionEvent.AXIS_HAT_X, event.getSource()) == null) {
            return false;
        }
        int x = Math.round(event.getAxisValue(MotionEvent.AXIS_HAT_X));
        int y = Math.round(event.getAxisValue(MotionEvent.AXIS_HAT_Y));
        hatX = hat(hatX, x, KeyEvent.KEYCODE_DPAD_LEFT, KeyEvent.KEYCODE_DPAD_RIGHT);
        hatY = hat(hatY, y, KeyEvent.KEYCODE_DPAD_UP, KeyEvent.KEYCODE_DPAD_DOWN);
        return true;   // (not SDL's: it opens no controllers for KiriKiri; no doubled keys either)
    }

    private int hat(int was, int now, int minusKey, int plusKey) {
        if (now == was) return now;
        if (was != 0) release(was < 0 ? minusKey : plusKey, MIN_PRESS_MS - (now() - hatAt));
        if (now != 0) {
            SDLActivity.onNativeKeyDown(now < 0 ? minusKey : plusKey);
            hatAt = now();
        }
        return now;
    }

    private long hatAt;

    private void press(int key) {
        SDLActivity.onNativeKeyDown(key);
        release(key, MIN_PRESS_MS);
    }
}
