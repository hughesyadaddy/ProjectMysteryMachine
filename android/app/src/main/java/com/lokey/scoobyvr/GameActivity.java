package com.lokey.scoobyvr;

import android.os.Build;
import android.os.Bundle;
import android.os.Environment;
import android.util.Log;
import android.view.WindowManager;

import org.libsdl.app.SDLActivity;

import java.io.File;

/**
 * The game: SDL2's activity with libscooby.so as the main library. SDL calls
 * SDL_main (pc/src/main.cpp) on its own thread; platform_android.cpp then hands
 * the JavaVM and this activity to questvr (qvr_android_init_ex).
 *
 * Storage (pc/src/platform_android.cpp picks the first that has game data):
 *   1. /sdcard/Android/data/com.lokey.scoobyvr/files   (adb push, no permission)
 *   2. /sdcard/ScoobyVR                                (needs All files access)
 * Inside either: data/ (the extracted disc's files/ folder), scooby.ini,
 * vr.ini, save/, logs/.
 */
public class GameActivity extends SDLActivity {
    private static final String TAG = "scooby";

    // pc/src/platform_android.cpp
    private static native void nativeSetResumed(boolean resumed);
    private static native void nativeSetStoragePaths(String external, String shared, boolean sharedAccess);

    private static boolean sNativeReady;

    @Override
    protected String[] getLibraries() {
        // SDL2 first, then the game (which pulls libc++_shared, questvr, ...).
        return new String[] { "SDL2", "scooby" };
    }

    @Override
    protected String getMainSharedObject() {
        return "libscooby.so";
    }

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState); // loads the libraries
        getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        File ext = getExternalFilesDir(null); // creates Android/data/<pkg>/files
        File shared = new File(Environment.getExternalStorageDirectory(), "ScoobyVR");
        boolean sharedAccess = Build.VERSION.SDK_INT < 30 || Environment.isExternalStorageManager();
        Log.i(TAG, "storage: external " + ext + ", shared " + shared + (sharedAccess ? "" : " (no All files access)"));
        try {
            nativeSetStoragePaths(ext != null ? ext.getAbsolutePath() : null, shared.getAbsolutePath(), sharedAccess);
            sNativeReady = true;
        } catch (UnsatisfiedLinkError e) {
            // SDL failed to load the libraries and shows its own error dialog.
            Log.e(TAG, "libscooby.so not loaded: " + e);
        }
    }

    @Override
    protected void onResume() {
        super.onResume();
        if (sNativeReady) {
            nativeSetResumed(true);
        }
    }

    @Override
    protected void onPause() {
        if (sNativeReady) {
            nativeSetResumed(false);
        }
        super.onPause();
    }
}
