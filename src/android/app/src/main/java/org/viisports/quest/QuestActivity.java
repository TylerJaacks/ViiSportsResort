package org.viisports.quest;

import android.app.AlertDialog;
import android.content.Context;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.os.Process;
import android.system.ErrnoException;
import android.system.Os;
import android.util.Log;

import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;

import org.libsdl.app.SDLActivity;
import org.libsdl.app.SDLSurface;

/**
 * The game: SDLActivity loads libSDL3.so and libmain.so (the WiiCompiled product, translated
 * Wii Sports Resort plus the runtime) from the APK and runs SDL_main.
 *
 * What it adds is what the native runtime cannot discover on its own, handed over through the
 * environment before SDLActivity loads the libraries (the runtime resolves these paths from
 * static initialisers):
 *  - MKW_ANDROID_DATA_DIR: Android/data/org.viisports.quest/files. The runtime appends
 *    ViiSportsResort; Config.toml, DATA (the extracted disc), NAND, Logs and the IPL font
 *    files live there, all pushed with adb (tools/quest_build.ps1).
 *  - MKW_ANDROID_RESOURCES_DIR: the bundled read-only resources, unpacked from the APK once.
 *
 * This activity lives in its own :game process, which ends with it: neither SDL nor the runtime
 * can start twice in one process.
 */
public class QuestActivity extends SDLActivity {
    private static final String TAG = "ViiSportsQuest";
    static final String APP_DIRECTORY = "ViiSportsResort"; // kApplicationDirectoryName

    @Override
    protected SDLSurface createSDLSurface(Context context) {
        return new QuestSurface(context);
    }

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        File dataRoot = getExternalFilesDir(null);
        if (dataRoot == null) {
            dataRoot = getFilesDir();
        }
        File game = new File(dataRoot, APP_DIRECTORY);
        //noinspection ResultOfMethodCallIgnored
        game.mkdirs();
        File resources = unpackRuntimeResources(game);
        try {
            Os.setenv("MKW_ANDROID_DATA_DIR", dataRoot.getAbsolutePath(), true);
            Os.setenv("MKW_ANDROID_RESOURCES_DIR", resources.getAbsolutePath(), true);
        } catch (ErrnoException e) {
            Log.e(TAG, "setenv failed", e);
        }

        super.onCreate(savedInstanceState);

        File disc = new File(game, "DATA");
        if (!new File(disc, "sys/main.dol").isFile() && !mBrokenLibraries) {
            Log.w(TAG, "No extracted disc at " + disc.getAbsolutePath());
            new AlertDialog.Builder(this)
                .setTitle("Game data missing")
                .setMessage("Push the extracted Wii Sports Resort disc to\n" + disc.getAbsolutePath()
                    + "\n(tools\\quest_build.ps1 -PushData)")
                .setCancelable(false)
                .setPositiveButton(android.R.string.ok, (d, w) -> finish())
                .show();
        }
    }

    @Override
    protected void onDestroy() {
        // SDLActivity asks SDL_main to quit and waits up to a second for it.
        super.onDestroy();
        Log.i(TAG, "Game activity destroyed; ending the game process");
        new Handler(Looper.getMainLooper()).post(() -> Process.killProcess(Process.myPid()));
    }

    /**
     * Copies runtime_resources/ from the APK assets into private storage the first time this
     * install runs (keyed on the install time, so a rebuilt APK refreshes the pipeline cache).
     */
    private File unpackRuntimeResources(File game) {
        File target = new File(getFilesDir(), "runtime_resources");
        File stamp = new File(target, ".version");
        String expected;
        try {
            long installedAt = getPackageManager().getPackageInfo(getPackageName(), 0).lastUpdateTime;
            expected = BuildConfig.VERSION_CODE + ":" + BuildConfig.VERSION_NAME + ":" + installedAt;
        } catch (Exception e) {
            expected = "unknown";
        }
        try {
            if (stamp.isFile() && readText(stamp).equals(expected)) {
                return target;
            }
            deleteRecursively(target);
            //noinspection ResultOfMethodCallIgnored
            target.mkdirs();
            copyAssetTree("runtime_resources", target);
            // The renderer looks for the hand hints in the user data folder.
            copyAssetTree("vr_callouts", new File(game, "vr_callouts"));
            try (OutputStream out = new FileOutputStream(stamp)) {
                out.write(expected.getBytes("UTF-8"));
            }
            Log.i(TAG, "Unpacked runtime resources into " + target.getAbsolutePath());
        } catch (IOException e) {
            Log.e(TAG, "Unpacking runtime resources failed", e);
        }
        return target;
    }

    private void copyAssetTree(String assetPath, File destination) throws IOException {
        String[] entries = getAssets().list(assetPath);
        if (entries == null || entries.length == 0) {
            try (InputStream in = getAssets().open(assetPath);
                 OutputStream out = new FileOutputStream(destination)) {
                byte[] buffer = new byte[1 << 16];
                int n;
                while ((n = in.read(buffer)) > 0) {
                    out.write(buffer, 0, n);
                }
            }
            return;
        }
        //noinspection ResultOfMethodCallIgnored
        destination.mkdirs();
        for (String entry : entries) {
            copyAssetTree(assetPath + "/" + entry, new File(destination, entry));
        }
    }

    private static String readText(File file) throws IOException {
        try (InputStream in = new java.io.FileInputStream(file)) {
            byte[] data = new byte[(int) file.length()];
            int off = 0;
            while (off < data.length) {
                int n = in.read(data, off, data.length - off);
                if (n < 0) break;
                off += n;
            }
            return new String(data, 0, off, "UTF-8");
        }
    }

    private static void deleteRecursively(File file) {
        File[] children = file.listFiles();
        if (children != null) {
            for (File child : children) {
                deleteRecursively(child);
            }
        }
        //noinspection ResultOfMethodCallIgnored
        file.delete();
    }
}
