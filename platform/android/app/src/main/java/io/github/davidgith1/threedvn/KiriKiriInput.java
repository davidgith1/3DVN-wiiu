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
 * that moves drags with the left button (sliders, scrollbars).
 *
 * Keys (KAG 3's own: Enter next / choose, Esc as a right click, A auto mode, F skip to the
 * next choice, held Ctrl skips; the arrows move between buttons; the wheel opens the backlog):
 *
 *   remote centre, Enter, controller A          Enter
 *   Back, Menu, controller B / START            Esc
 *   Back held (remote), controller SELECT held  quit the game (it asks first)
 *   controller X, left shoulder, rewind         mouse wheel up (backlog, in KAG and in games
 *                                               that move it to another key, like G-Senjou)
 *   controller Y, play / pause                  A (auto mode)
 *   right shoulder / trigger, fast-forward      Ctrl, held (skip)
 *   left trigger, controller SELECT             F (skip to the next choice)
 *   D-pad                                       the arrow keys
 *
 * Controllers' buttons are turned into these keys too (instead of SDL's controller buttons), so
 * every device behaves the same; the sticks still reach SDL.
 */
final class KiriKiriInput {

    private static final int BUTTON_PRIMARY = MotionEvent.BUTTON_PRIMARY;
    private static final int BUTTON_SECONDARY = MotionEvent.BUTTON_SECONDARY;
    private static final long LONG_PRESS_MS = 500;
    private static final long QUIT_HOLD_MS = 1500;
    /** Keys stay down at least this long: KAG checks System.getKeyState(VK_RETURN) when it
     * handles the key, and a remote's quick press (or adb's) is already up by then. */
    private static final long MIN_PRESS_MS = 150;

    private final SDLActivity activity;
    private final Handler handler = new Handler(Looper.getMainLooper());
    private final int slop;

    // touch: one gesture at a time
    private boolean touching, dragging, decided, twoFingers;
    private float downX, downY, lastX, lastY;
    private final Runnable longPress = () -> {
        if (touching && !decided) {
            decided = true;
            click(BUTTON_SECONDARY, lastX, lastY);
        }
    };

    // the key that quits when held (Back, SELECT)
    private int quitKey;
    private boolean quitSent;
    private final Runnable quitHeld = () -> {
        quitSent = true;
        SDLActivity.nativeSendQuit();   // the game's own "quit?" question (KAG's onCloseQuery)
    };

    KiriKiriInput(SDLActivity activity) {
        this.activity = activity;
        this.slop = ViewConfiguration.get(activity).getScaledTouchSlop();
    }

    // ------------------------------------------------------------------------------- touch --

    /** Returns true when the event was handled here (a finger on the touch screen). */
    boolean onTouch(MotionEvent event, View surface) {
        if (!event.isFromSource(InputDevice.SOURCE_TOUCHSCREEN)
                || event.getToolType(0) != MotionEvent.TOOL_TYPE_FINGER) {
            return false;   // mouse, stylus...: SDL as usual
        }
        int[] at = new int[2];
        surface.getLocationInWindow(at);
        float x = event.getX(0) - at[0], y = event.getY(0) - at[1];
        switch (event.getActionMasked()) {
            case MotionEvent.ACTION_DOWN:
                touching = true;
                dragging = decided = twoFingers = false;
                downX = lastX = x;
                downY = lastY = y;
                SDLActivity.onNativeMouse(0, MotionEvent.ACTION_MOVE, x, y, false);
                handler.postDelayed(longPress, LONG_PRESS_MS);
                break;
            case MotionEvent.ACTION_POINTER_DOWN:
                if (!decided && !dragging) twoFingers = true;
                break;
            case MotionEvent.ACTION_MOVE:
                lastX = x;
                lastY = y;
                if (!decided && !dragging && !twoFingers
                        && Math.hypot(x - downX, y - downY) > slop) {
                    // a drag: press where the finger came down, then follow it
                    handler.removeCallbacks(longPress);
                    dragging = decided = true;
                    SDLActivity.onNativeMouse(BUTTON_PRIMARY, MotionEvent.ACTION_DOWN, downX, downY, false);
                }
                SDLActivity.onNativeMouse(0, MotionEvent.ACTION_MOVE, x, y, false);
                break;
            case MotionEvent.ACTION_UP:
            case MotionEvent.ACTION_CANCEL:
                handler.removeCallbacks(longPress);
                boolean cancel = event.getActionMasked() == MotionEvent.ACTION_CANCEL;
                if (dragging) {
                    SDLActivity.onNativeMouse(0, MotionEvent.ACTION_UP, x, y, false);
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

    private static void click(int button, float x, float y) {
        SDLActivity.onNativeMouse(button, MotionEvent.ACTION_DOWN, x, y, false);
        SDLActivity.onNativeMouse(0, MotionEvent.ACTION_UP, x, y, false);
    }

    // -------------------------------------------------------------------------------- keys --

    /** mapKey: not a key but the mouse wheel turned up once. */
    private static final int WHEEL_UP = -1;

    /** The key KiriKiri gets for an Android key, 0 to leave it to SDL / Android. */
    private static int mapKey(int keyCode) {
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
                return KeyEvent.KEYCODE_ESCAPE;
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
            case KeyEvent.KEYCODE_DPAD_UP:
            case KeyEvent.KEYCODE_DPAD_DOWN:
            case KeyEvent.KEYCODE_DPAD_LEFT:
            case KeyEvent.KEYCODE_DPAD_RIGHT:
                return keyCode;   // as they are, but held long enough (KAG checks them too)
            default:
                return 0;
        }
    }

    /** Returns true when the event was handled here. */
    boolean onKey(KeyEvent event) {
        int code = event.getKeyCode();
        int mapped = mapKey(code);
        if (mapped == 0) return false;
        if (mapped == WHEEL_UP) {
            if (event.getAction() == KeyEvent.ACTION_DOWN) {
                SDLActivity.onNativeMouse(0, MotionEvent.ACTION_SCROLL, 0f, 1f, false);
            }
            return true;
        }
        boolean quits = code == KeyEvent.KEYCODE_BACK || code == KeyEvent.KEYCODE_BUTTON_SELECT;
        if (event.getAction() == KeyEvent.ACTION_DOWN) {
            if (event.getRepeatCount() == 0) {
                if (quits) {
                    // Back / SELECT act on release: held, they quit instead
                    quitKey = code;
                    quitSent = false;
                    handler.postDelayed(quitHeld, QUIT_HOLD_MS);
                } else {
                    SDLActivity.onNativeKeyDown(mapped);
                    downAt = event.getEventTime();
                }
            } else if (mapped != KeyEvent.KEYCODE_ESCAPE) {
                SDLActivity.onNativeKeyDown(mapped);   // held: KAG's own repeat handling
            }
        } else if (event.getAction() == KeyEvent.ACTION_UP) {
            if (quits) {
                if (code == quitKey) {
                    handler.removeCallbacks(quitHeld);
                    quitKey = 0;
                    if (!quitSent && !event.isCanceled()) press(mapped);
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

    /** Back as a gesture (Android 13+ hands it to the app as a callback, not a key): Esc. */
    void onBackGesture() {
        press(KeyEvent.KEYCODE_ESCAPE);
    }

    private void press(int key) {
        SDLActivity.onNativeKeyDown(key);
        release(key, MIN_PRESS_MS);
    }
}
