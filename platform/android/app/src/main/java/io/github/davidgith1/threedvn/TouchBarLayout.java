package io.github.davidgith1.threedvn;

/**
 * Where TouchBar's buttons go (plain Java, no Android classes: checked on the PC too).
 *
 * The engine draws the game letterboxed in the middle of the screen (SDL's logical size): on a
 * screen wider than the game (a 20:9 phone and a 16:9 game) black bars are left and right. The
 * buttons go into those bars, clear of the display cutout and, when there is room, of the
 * system's edge gestures; one column per side, stacked in the middle. A side too narrow for
 * buttons hands them to the other side; with neither, there is no bar (unless forced: then the
 * columns lie over the picture's edges).
 */
final class TouchBarLayout {

    /** Sizes in dp (multiplied by the screen's density). */
    static final float MIN_WIDTH_DP = 36;       // narrower than this: no buttons on that side
    static final float ROOMY_WIDTH_DP = 56;     // room enough to keep clear of edge gestures too
    static final float MAX_WIDTH_DP = 96;
    static final float MAX_HEIGHT_DP = 76;
    static final float GAP_DP = 8;
    static final float FORCED_WIDTH_DP = 64;

    /** A rectangle in screen pixels. */
    static final class Box {
        final float left, top, right, bottom;

        Box(float left, float top, float right, float bottom) {
            this.left = left;
            this.top = top;
            this.right = right;
            this.bottom = bottom;
        }

        boolean contains(float x, float y) {
            return x >= left && x < right && y >= top && y < bottom;
        }

        float width() {
            return right - left;
        }

        float height() {
            return bottom - top;
        }

        @Override
        public String toString() {
            return "[" + (int) left + "," + (int) top + " - " + (int) right + "," + (int) bottom + "]";
        }
    }

    /** The outcome: the game's picture, the two side areas (null when unused) and one box per
     * button, in the order of `left` then `right` as given (null for a button left out). */
    static final class Result {
        Box game;
        Box leftArea, rightArea;
        Box[] buttons;
        /** buttons[i] sits on the left (true) or the right side */
        boolean[] onLeft;

        boolean visible() {
            return leftArea != null || rightArea != null;
        }
    }

    /**
     * @param width       screen (view) width, px
     * @param height      screen height, px
     * @param gameAspect  the game's width / height (16/9 for G-Senjou's 1280x720)
     * @param cutout      safe insets of the display cutout {left, top, right, bottom}, px
     * @param gestures    system gesture insets {left, top, right, bottom}, px
     * @param density     px per dp
     * @param nLeft       buttons wanted on the left
     * @param nRight      buttons wanted on the right
     * @param force       show buttons even without side bars (over the picture's edges)
     */
    static Result compute(int width, int height, float gameAspect, int[] cutout, int[] gestures,
                          float density, int nLeft, int nRight, boolean force) {
        Result result = new Result();
        float gameW = Math.min(width, height * gameAspect);
        float gameH = gameW / gameAspect;
        float gameL = (width - gameW) / 2, gameT = (height - gameH) / 2;
        result.game = new Box(gameL, gameT, gameL + gameW, gameT + gameH);
        result.buttons = new Box[nLeft + nRight];
        result.onLeft = new boolean[nLeft + nRight];

        float margin = 2 * density;
        float top = Math.max(Math.max(cutout[1], gestures[1]), GAP_DP * density);
        float bottom = height - Math.max(Math.max(cutout[3], gestures[3]), GAP_DP * density);
        // the left bar runs from the screen's edge to the picture, the right one likewise
        Box left = side(0, gameL - margin, cutout[0], gestures[0], true, top, bottom, density);
        Box right = side(gameL + gameW + margin, width, cutout[2], gestures[2], false, top, bottom, density);
        if (left == null && right == null && force) {
            float w = FORCED_WIDTH_DP * density;
            left = new Box(cutout[0], top, cutout[0] + w, bottom);
            right = new Box(width - cutout[2] - w, top, width - cutout[2], bottom);
        }
        if (left == null && right == null) return result;

        // a side that can't take its buttons hands them over
        int onLeft = nLeft, onRight = nRight;
        if (left == null) {
            onRight += onLeft;
            onLeft = 0;
        } else if (right == null) {
            onLeft += onRight;
            onRight = 0;
        }
        if (onLeft > 0) result.leftArea = left;
        if (onRight > 0) result.rightArea = right;
        int n = nLeft + nRight;
        for (int i = 0; i < n; i++) result.onLeft[i] = i < onLeft;
        stack(result, left, 0, onLeft, density);
        stack(result, right, onLeft, onRight, density);
        return result;
    }

    /** The usable part of one side bar, or null if it is too narrow. */
    private static Box side(float from, float to, int cutoutInset, int gestureInset, boolean isLeft,
                            float top, float bottom, float density) {
        float edge = Math.max(cutoutInset, gestureInset);
        Box box = trim(from, to, edge, isLeft, top, bottom);
        if (box.width() < ROOMY_WIDTH_DP * density) {   // too tight: taps work in the gesture strip
            box = trim(from, to, cutoutInset, isLeft, top, bottom);
        }
        if (box.width() < MIN_WIDTH_DP * density || box.height() < MIN_WIDTH_DP * density) return null;
        return box;
    }

    private static Box trim(float from, float to, float edgeInset, boolean isLeft, float top, float bottom) {
        if (isLeft) from = Math.max(from, edgeInset);
        else to -= edgeInset;   // `to` is the screen's right edge
        return new Box(from, top, Math.max(from, to), bottom);
    }

    // -------------------------------------------------------------------------- setting --

    /** The buttons, by the names a "touchbar" line uses. */
    static final String[] BUTTONS = {"skip", "auto", "history", "menu", "qsave", "qload", "quit"};
    static final String DEFAULT_LEFT = "quit qsave qload history";
    static final String DEFAULT_RIGHT = "menu auto skip";

    /** A "touchbar" setting: off / on, and the buttons (left | right). */
    static final class Setting {
        /** "off": no bar; "on": even without side bars; "" (default): only in side bars */
        String mode = "";
        java.util.List<String> left = new java.util.ArrayList<>(), right = new java.util.ArrayList<>();
    }

    /**
     * The value of a line "touchbar ..." (null or empty: the defaults: a bar where the screen
     * leaves room beside the picture), e.g.
     *   off
     *   on
     *   quit qsave qload history | menu auto skip
     *   on skip auto | menu
     * Button names: BUTTONS ("log" for history too); "|" ends the left column. Without "|" the
     * buttons are shared out, the first half left. Unknown words are ignored.
     */
    static Setting parseSetting(String value) {
        return parseSetting(value, null);
    }

    /** As parseSetting(value), with the engine's own buttons when the value names none
     * (`defaults`: "left ... | right ...", as a setting line; null: KiriKiri's DEFAULT_LEFT /
     * DEFAULT_RIGHT). */
    static Setting parseSetting(String value, String defaults) {
        Setting setting = new Setting();
        java.util.List<String> left = new java.util.ArrayList<>(), right = new java.util.ArrayList<>();
        boolean bar = false;
        java.util.List<String> into = left;
        String text = value == null ? "" : value.trim().toLowerCase(java.util.Locale.ROOT);
        for (String word : text.replace("|", " | ").split("[\\s,]+")) {
            if (word.equals("off") || word.equals("on")) {
                setting.mode = word;
            } else if (word.equals("|")) {
                bar = true;
                into = right;
            } else {
                if (word.equals("log") || word.equals("backlog")) word = "history";
                if (java.util.Arrays.asList(BUTTONS).contains(word) && !left.contains(word)
                        && !right.contains(word)) {
                    into.add(word);
                }
            }
        }
        if (left.isEmpty() && right.isEmpty()) {
            if (defaults == null) {
                left.addAll(java.util.Arrays.asList(DEFAULT_LEFT.split(" ")));
                right.addAll(java.util.Arrays.asList(DEFAULT_RIGHT.split(" ")));
            } else {
                Setting fallback = parseSetting(defaults, null);
                left.addAll(fallback.left);
                right.addAll(fallback.right);
            }
        } else if (!bar) {   // no "|": first half left, the rest right
            int half = (left.size() + 1) / 2;
            right.addAll(left.subList(half, left.size()));
            left.subList(half, left.size()).clear();
        }
        setting.left = left;
        setting.right = right;
        return setting;
    }

    /** count buttons from index `first` in a column centred in `area`. */
    private static void stack(Result result, Box area, int first, int count, float density) {
        if (count == 0 || area == null) return;
        float gap = GAP_DP * density;
        float w = Math.min(area.width(), MAX_WIDTH_DP * density);
        float h = Math.min(MAX_HEIGHT_DP * density, (area.height() - gap * (count - 1)) / count);
        float x = area.left + (area.width() - w) / 2;
        float y = area.top + (area.height() - (h * count + gap * (count - 1))) / 2;
        for (int i = 0; i < count; i++) {
            result.buttons[first + i] = new Box(x, y, x + w, y + h);
            y += h + gap;
        }
    }
}
