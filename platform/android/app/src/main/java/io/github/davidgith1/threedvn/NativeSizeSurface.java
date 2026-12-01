package io.github.davidgith1.threedvn;

import android.content.Context;
import android.graphics.Point;
import android.view.MotionEvent;

import org.libsdl.app.SDLSurface;

/**
 * SDL's surface for the engines' activities (ONScripterActivity, KiriKiriActivity), drawn at the
 * display's real size when that is larger than the size apps are given.
 *
 * A TV box may run apps at 1080p on a 4K TV (the NVIDIA Shield: `wm size` physical 3840x2160,
 * override 1920x1080) and scale the whole screen up. The surface then gets buffers of the
 * display mode's real size (SurfaceHolder.setFixedSize, as Display.Mode's documentation says:
 * "render content through a SurfaceView using full size buffers"; Kodi does the same with
 * ANativeWindow_setBuffersGeometry): the system shows those pixels as they are, and SDL takes the
 * buffer's size as the window's (SDL_GetRendererOutputSize). Screens whose apps already get the
 * full size (1080p TVs, phones) are left as they were.
 *
 * Touch and mouse positions come in the view's (the UI's) pixels: those reaching the surface are
 * scaled to the buffer's here; positions an activity hands to SDL itself (KiriKiriInput) go
 * through toBufferX / toBufferY.
 */
public final class NativeSizeSurface extends SDLSurface {

    private final Point buffer;   // the buffers' size, or null (as SDL's: the view's)

    /** @param buffer the buffers' size (bufferSize), or null for SDL's own */
    NativeSizeSurface(Context context, Point buffer, String engine) {
        super(context);
        this.buffer = buffer;
        if (buffer != null) {
            getHolder().setFixedSize(buffer.x, buffer.y);
            Point app = appSize(context);
            android.util.Log.i("3DVN", engine + ": surface " + buffer.x + "x" + buffer.y
                    + " (apps get " + app.x + "x" + app.y + ")");
        }
    }

    /** The display's real size in pixels (landscape), which can be larger than what apps are
     * given (getRealMetrics); null when unknown. */
    static Point physicalSize(Context context) {
        android.view.Display display = ((android.view.WindowManager)
                context.getSystemService(Context.WINDOW_SERVICE)).getDefaultDisplay();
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
        return new Point(Math.max(w, h), Math.min(w, h));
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
    static Point appSize(Context context) {
        android.util.DisplayMetrics screen = new android.util.DisplayMetrics();
        ((android.view.WindowManager) context.getSystemService(Context.WINDOW_SERVICE))
                .getDefaultDisplay().getRealMetrics(screen);
        return new Point(Math.max(screen.widthPixels, screen.heightPixels),
                Math.min(screen.widthPixels, screen.heightPixels));
    }

    /** The engine's picture size: the display's real size when it is larger than the apps' (in
     * both directions; a 4K TV under a 1080p UI), else null (left as it is). */
    static Point bufferSize(Context context) {
        Point real = physicalSize(context), app = appSize(context);
        if (real == null || real.x <= app.x || real.y <= app.y) return null;
        return real;
    }

    /** A position in the view's pixels (x) in the buffer's, which SDL takes as the window's. */
    public float toBufferX(float x) {
        return buffer == null || getWidth() <= 0 ? x : x * buffer.x / getWidth();
    }

    /** As toBufferX, for y. */
    public float toBufferY(float y) {
        return buffer == null || getHeight() <= 0 ? y : y * buffer.y / getHeight();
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
