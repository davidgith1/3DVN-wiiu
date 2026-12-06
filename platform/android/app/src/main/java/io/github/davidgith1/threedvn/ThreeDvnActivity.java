package io.github.davidgith1.threedvn;

import android.content.Intent;
import android.content.SharedPreferences;
import android.content.pm.PackageManager;
import android.net.Uri;
import android.os.Build;
import android.os.Bundle;
import android.view.KeyEvent;
import android.view.View;
import android.view.WindowInsets;

import java.io.File;

import org.libsdl.app.SDLActivity;

/**
 * 3DVN for colour phones and tablets: the 3DS / Wii U / PC engine (libmain.so) running in SDL.
 * Games, saves and settings live in this app's files folder, under 3dvn/ (reachable over USB
 * as Android/data/io.github.davidgith1.threedvn/files/3dvn).
 *
 * Games can also be on a USB drive or SD card (Android TV boxes such as the Shield): in a
 * folder you choose once per drive in Android's folder picker (only that folder is shared with
 * the app), or in Android/data/io.github.davidgith1.threedvn/files/3dvn/games on the drive (no
 * permission needed), or, with All files access granted, in 3dvn/games at the drive's root. The
 * engine lists them with the internal ones (VN_GAMES_DIRS); saves and
 * settings stay in the internal folder.
 */
public class ThreeDvnActivity extends SDLActivity {

    private static final String LOCAL_NETWORK = "android.permission.ACCESS_LOCAL_NETWORK";

    @Override
    protected String[] getLibraries() {
        return new String[]{"SDL2", "SDL2_ttf", "main"};
    }

    /** 3DVN's own screens at the display's real size too (a 4K TV under a 1080p UI, as the
     * KiriKiri / ONScripter games): text drawn at 4K, Pictures > Pixel perfect at 3x instead
     * of 1x. Phones and 1080p TVs: unchanged (bufferSize is null there). */
    @Override
    protected org.libsdl.app.SDLSurface createSDLSurface(android.content.Context context) {
        return new NativeSizeSurface(context, NativeSizeSurface.bufferSize(context), "3DVN");
    }

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        // Android 17+: save sync talks to a server on the home network
        if (Build.VERSION.SDK_INT >= 37 && checkSelfPermission(LOCAL_NETWORK) != PackageManager.PERMISSION_GRANTED) {
            requestPermissions(new String[]{LOCAL_NETWORK}, 37);
        }
        // The status bar (and a camera cutout) at the top and the gesture bar at the bottom stay
        // over the app on recent Android: tell the engine how tall they are (VN_INSET_TOP /
        // VN_INSET_BOTTOM, window pixels), so the upright layouts keep clear of them.
        View decor = getWindow().getDecorView();
        decor.setOnApplyWindowInsetsListener((view, insets) -> {
            int top, bottom;
            if (Build.VERSION.SDK_INT >= 30) {
                android.graphics.Insets bars = insets.getInsets(WindowInsets.Type.statusBars()
                        | WindowInsets.Type.displayCutout() | WindowInsets.Type.navigationBars());
                top = bars.top;
                bottom = bars.bottom;
            } else {
                top = insets.getSystemWindowInsetTop();
                bottom = insets.getSystemWindowInsetBottom();
            }
            SDLActivity.nativeSetenv("VN_INSET_TOP", String.valueOf(top));
            SDLActivity.nativeSetenv("VN_INSET_BOTTOM", String.valueOf(bottom));
            return view.onApplyWindowInsets(insets);
        });
        askForDrives();
        // Back opens 3DVN's menu (or backs out of it). Android 13+ handles Back itself
        // ("predictive back") and would just close the app: take it and pass it on.
        if (Build.VERSION.SDK_INT >= 33) {
            getOnBackInvokedDispatcher().registerOnBackInvokedCallback(
                    android.window.OnBackInvokedDispatcher.PRIORITY_DEFAULT, this::sendBack);
        }
    }

    @Override
    protected void onResume() {
        super.onResume();
        publishGameFolders();   // a drive plugged in since, or the permission just granted
        // back in 3DVN while a KiriKiri game still runs (Home, then 3DVN's icon): 3DVN waits
        // for it (source/kirikiri.c), so the game comes to the front again
        getWindow().getDecorView().postDelayed(() -> {
            if (kirikiriSeen && kirikiriStarted != 0 && hasWindowFocus() && kirikiriProcessAlive()) {
                startActivity(new Intent(this, KiriKiriActivity.class));
            }
            if (onscripterSeen && onscripterStarted != 0 && hasWindowFocus() && processAlive(":onscripter")) {
                startActivity(new Intent(this, ONScripterActivity.class));
            }
        }, 1500);
    }

    // ---- KiriKiri games (branch kirikiri-engine), started from 3DVN's game list ----

    private volatile long kirikiriStarted;   // when Play started one (0: none playing)
    private volatile boolean kirikiriSeen;   // its process has been seen running

    /** Called by the engine (source/kirikiri.c, on its thread): KiriKiriActivity on the game
     * (its folder, data.xp3 or .exe), saves in `datapath`, options `args`. Returns null, or
     * why it could not start. */
    public String startKiriKiri(String game, String datapath, String args) {
        Intent intent = new Intent(this, KiriKiriActivity.class)
                .putExtra(KiriKiriActivity.EXTRA_GAME, game)
                .putExtra(KiriKiriActivity.EXTRA_DATAPATH, datapath)
                .putExtra(KiriKiriActivity.EXTRA_ARGS, args);
        kirikiriSeen = false;
        kirikiriStarted = android.os.SystemClock.uptimeMillis();
        try {
            startActivity(intent);
        } catch (Exception failed) {
            kirikiriStarted = 0;
            return "cannot start the KiriKiri engine: " + failed.getMessage();
        }
        return null;
    }

    /** Called by the engine while a KiriKiri game plays: true until the game's process
     * (":kirikiri", which ends with the game) is gone. */
    public boolean kiriKiriRunning() {
        if (kirikiriStarted == 0) return false;
        if (kirikiriProcessAlive()) {
            kirikiriSeen = true;
            return true;
        }
        if (!kirikiriSeen && android.os.SystemClock.uptimeMillis() - kirikiriStarted < 15000) {
            return true;   // still starting
        }
        kirikiriStarted = 0;
        return false;
    }

    private boolean kirikiriProcessAlive() {
        return processAlive(":kirikiri");
    }

    /** Whether this app's process named "<app><suffix>" runs. */
    private boolean processAlive(String suffix) {
        android.app.ActivityManager manager = getSystemService(android.app.ActivityManager.class);
        java.util.List<android.app.ActivityManager.RunningAppProcessInfo> processes =
                manager != null ? manager.getRunningAppProcesses() : null;
        for (int i = 0; processes != null && i < processes.size(); ++i) {
            if (processes.get(i).processName.endsWith(suffix)) return true;
        }
        return false;
    }

    // ---- NScripter games (platform/onscripter), started from 3DVN's game list ----

    private volatile long onscripterStarted;   // when Play started one (0: none playing)
    private volatile boolean onscripterSeen;   // its process has been seen running

    /** Called by the engine (source/onscripter.c, on its thread): ONScripterActivity on the
     * game folder with the engine's arguments `args` (one per line). Returns null, or why it
     * could not start. */
    public String startONScripter(String game, String args) {
        if (args.contains(ONSCRIPTER_FONT) && installONScripterFont() == null) {
            return "font smooth: cannot copy " + ONSCRIPTER_FONT;
        }
        Intent intent = new Intent(this, ONScripterActivity.class)
                .putExtra(ONScripterActivity.EXTRA_GAME, game)
                .putExtra(ONScripterActivity.EXTRA_ARGS, args);
        onscripterSeen = false;
        onscripterStarted = android.os.SystemClock.uptimeMillis();
        try {
            startActivity(intent);
        } catch (Exception failed) {
            onscripterStarted = 0;
            return "cannot start the ONScripter engine: " + failed.getMessage();
        }
        return null;
    }

    /** Called by the engine while an NScripter game plays: true until the game's process
     * (":onscripter", which ends with the game) is gone. */
    public boolean onscripterRunning() {
        if (onscripterStarted == 0) return false;
        if (processAlive(":onscripter")) {
            onscripterSeen = true;
            return true;
        }
        if (!onscripterSeen && android.os.SystemClock.uptimeMillis() - onscripterStarted < 15000) {
            return true;   // still starting
        }
        onscripterStarted = 0;
        return false;
    }

    /** The smooth font for NScripter games ("font smooth": M PLUS 1 Code made to fit Tsukihime's
     * cells, SIL OFL; platform/onscripter/make_font.py), from the APK's assets/onscripter/fonts/
     * to files/onscripter/fonts/, where source/onscripter.c names it (again when the APK's copy
     * differs in size). Its path, or null if that fails. */
    static final String ONSCRIPTER_FONT = "MPLUS1CodeNS-Regular.ttf";

    private synchronized String installONScripterFont() {
        final String asset = "onscripter/fonts/" + ONSCRIPTER_FONT;
        File dir = new File(getFilesDir(), "onscripter/fonts");
        File out = new File(dir, ONSCRIPTER_FONT);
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
            android.util.Log.w("3DVN", "ONScripter: cannot copy the smooth font", failed);
            tmp.delete();
            return null;
        }
        return tmp.renameTo(out) ? out.getAbsolutePath() : null;
    }

    /** VN_GAMES_DIRS: the game folders on removable drives, ";"-separated: the links to the
     * folders chosen in the folder picker (see linkPickedGames), then each drive's own app
     * folder (Android/data/<app>/files/3dvn/games, readable without any permission); then the
     * kirikiri/ and onscripter/ folders (KiriKiri and NScripter games, internal storage and
     * drives: Android/data/<app>/files/kirikiri, .../onscripter), where KiriKiriActivity and
     * ONScripterActivity also take games from. */
    private void publishGameFolders() {
        StringBuilder dirs = new StringBuilder();
        File links = linkPickedGames();
        if (links != null) append(dirs, links);
        File[] appDirs = getExternalFilesDirs(null);
        for (int i = 1; i < appDirs.length; ++i) {   // [0] is the internal storage
            if (appDirs[i] == null) continue;
            File inApp = new File(appDirs[i], "3dvn/games");
            inApp.mkdirs();   // so it can be found when the drive is plugged into a computer
            if (inApp.isDirectory()) append(dirs, inApp);
        }
        // with All files access (optional; TV boxes): each drive's own 3dvn/games at its root,
        // the folder a computer sees, with no folder picker needed
        if (Build.VERSION.SDK_INT >= 30 && android.os.Environment.isExternalStorageManager()) {
            for (int i = 1; i < appDirs.length; ++i) {
                if (appDirs[i] == null) continue;
                String path = appDirs[i].getAbsolutePath();
                int android = path.indexOf("/Android/");
                if (android <= 0) continue;
                File atRoot = new File(path.substring(0, android), "3dvn/games");
                if (atRoot.isDirectory()) append(dirs, atRoot);
            }
        }
        for (File appDir : appDirs) {
            File kirikiri = appDir != null ? new File(appDir, "kirikiri") : null;
            if (kirikiri != null && kirikiri.isDirectory()) append(dirs, kirikiri);
        }
        for (File appDir : appDirs) {
            File onscripter = appDir != null ? new File(appDir, "onscripter") : null;
            if (onscripter != null && onscripter.isDirectory()) append(dirs, onscripter);
        }
        SDLActivity.nativeSetenv("VN_GAMES_DIRS", dirs.toString());
    }

    private static void append(StringBuilder dirs, File dir) {
        if (dirs.length() > 0) dirs.append(';');
        dirs.append(dir.getAbsolutePath());
    }

    private static final int PICK_FOLDER = 3901;
    /** Files of the picked folders, open for as long as the app runs (the engine reads them
     * through /proc/self/fd links: a number must not be reused while a link points to it). */
    private static final java.util.Map<String, android.os.ParcelFileDescriptor> OPEN =
            new java.util.HashMap<>();

    /** The games in the folders granted with the folder picker (Android's access to one folder,
     * instead of all files): each .3vp and .txt in them is opened here, and linked by name from
     * files/usb-games/ (name -> /proc/self/fd/N), a folder the engine reads like any other.
     * Returns that folder, or null with nothing granted. */
    private File linkPickedGames() {
        java.util.List<android.content.UriPermission> granted =
                getContentResolver().getPersistedUriPermissions();
        if (granted.isEmpty()) return null;
        File links = new File(getFilesDir(), "usb-games");
        links.mkdirs();
        java.util.Set<String> listed = new java.util.HashSet<>();
        for (android.content.UriPermission permission : granted) {
            if (!permission.isReadPermission()) continue;
            Uri tree = permission.getUri();
            Uri children = android.provider.DocumentsContract.buildChildDocumentsUriUsingTree(tree,
                    android.provider.DocumentsContract.getTreeDocumentId(tree));
            String[] columns = {android.provider.DocumentsContract.Document.COLUMN_DOCUMENT_ID,
                    android.provider.DocumentsContract.Document.COLUMN_DISPLAY_NAME};
            try (android.database.Cursor cursor = getContentResolver().query(children, columns, null, null, null)) {
                while (cursor != null && cursor.moveToNext()) {
                    String id = cursor.getString(0), name = cursor.getString(1);
                    String lower = name.toLowerCase(java.util.Locale.ROOT);
                    if (!(lower.endsWith(".3vp") || lower.endsWith(".txt")) || name.contains("/")
                            || name.startsWith(".") || !listed.add(name)) continue;
                    try {
                        android.os.ParcelFileDescriptor fd = OPEN.get(id);
                        if (fd == null) {
                            fd = getContentResolver().openFileDescriptor(
                                    android.provider.DocumentsContract.buildDocumentUriUsingTree(tree, id), "r");
                            if (fd == null) continue;
                            OPEN.put(id, fd);
                        }
                        File link = new File(links, name);
                        String target = "/proc/self/fd/" + fd.getFd();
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
                    } catch (Exception unreadable) {
                        // a file that cannot be opened is left out
                    }
                }
            } catch (Exception gone) {
                // the drive is not plugged in: its games are not listed
            }
        }
        File[] old = links.listFiles();   // games no longer in the folder (or a drive unplugged)
        for (int i = 0; old != null && i < old.length; ++i) {
            if (!listed.contains(old[i].getName())) old[i].delete();
        }
        return links;
    }

    /** A USB drive or SD card plugged in: ask once per drive (folder picker) for the folder
     * with the games, 3dvn/games, so that only that folder is shared with the app. */
    private void askForDrives() {
        if (Build.VERSION.SDK_INT < 24) return;
        android.os.storage.StorageManager storage = getSystemService(android.os.storage.StorageManager.class);
        SharedPreferences prefs = getPreferences(MODE_PRIVATE);
        for (android.os.storage.StorageVolume volume : storage.getStorageVolumes()) {
            if (!volume.isRemovable() || volume.getUuid() == null) continue;
            String key = "asked_" + volume.getUuid();
            if (prefs.getBoolean(key, false)) continue;
            prefs.edit().putBoolean(key, true).apply();
            Intent pick = new Intent(Intent.ACTION_OPEN_DOCUMENT_TREE);
            if (Build.VERSION.SDK_INT >= 26) {   // start in the drive's 3dvn/games (or its root)
                pick.putExtra(android.provider.DocumentsContract.EXTRA_INITIAL_URI,
                        android.provider.DocumentsContract.buildDocumentUri(
                                "com.android.externalstorage.documents", volume.getUuid() + ":3dvn/games"));
            }
            try {
                startActivityForResult(pick, PICK_FOLDER);
            } catch (Exception noPicker) {
                // no folder picker on this device: the drive's Android/data folder still works
            }
            return;
        }
    }

    @Override
    protected void onActivityResult(int request, int result, Intent data) {
        super.onActivityResult(request, result, data);
        if (request == PICK_FOLDER && result == RESULT_OK && data != null && data.getData() != null) {
            getContentResolver().takePersistableUriPermission(data.getData(),
                    Intent.FLAG_GRANT_READ_URI_PERMISSION);
            publishGameFolders();
        }
    }

    /** A TV remote's Menu button (Shield): Android would open its own menu; it is 3DVN's game
     * menu instead (SDL passes it on as the MENU key). */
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
    public void onBackPressed() {   // Android 12 and older
        sendBack();
    }

    private void sendBack() {
        SDLActivity.onNativeKeyDown(KeyEvent.KEYCODE_BACK);
        SDLActivity.onNativeKeyUp(KeyEvent.KEYCODE_BACK);
    }
}
