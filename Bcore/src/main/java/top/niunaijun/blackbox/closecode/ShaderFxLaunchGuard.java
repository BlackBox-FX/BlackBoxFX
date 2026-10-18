package top.niunaijun.blackbox.closecode;

import java.io.File;

import top.niunaijun.blackbox.utils.Slog;

/**
 * Protects against crash loops after a game update. Each launch is marked as pending until
 * libshaderfx reports ~20 seconds of healthy rendering (it deletes the marker). If two
 * launches in a row end before that, ShaderFx switches itself to safe mode: only the plain
 * swap-time shader pass is installed, none of the engine / render-target / texture hooks.
 */
final class ShaderFxLaunchGuard {
    private static final String TAG = "ShaderFx";
    private static final int FAILURES_FOR_SAFE_MODE = 2;

    static final File PENDING = new File(ShaderFxFiles.DIR, ".launch_pending");
    static final File FAILURES = new File(ShaderFxFiles.DIR, ".launch_failures");
    static final File SAFE_MODE = new File(ShaderFxFiles.DIR, "safe_mode");

    private ShaderFxLaunchGuard() {
    }

    /** Called before the library loads. */
    static void onLaunch(String packageName, String gameVersion) {
        new File(ShaderFxFiles.DIR).mkdirs();
        int failures = readInt(FAILURES);
        if (PENDING.exists()) {
            failures++;
            Slog.w(TAG, "previous launch of " + packageName + " ended early (" + failures + " in a row)");
        }
        ShaderFxFiles.write(FAILURES, String.valueOf(failures));
        ShaderFxFiles.write(PENDING, packageName + " " + gameVersion + " " + System.currentTimeMillis());
        if (failures >= FAILURES_FOR_SAFE_MODE && !SAFE_MODE.exists()) {
            ShaderFxFiles.write(SAFE_MODE, "Safe mode was switched on automatically because " + failures
                    + " launches in a row of " + packageName + " (version " + gameVersion + ") ended within\n"
                    + "about 20 seconds - possibly a game update that doesn't get along with one of the deeper hooks.\n\n"
                    + "In safe mode only the shader pass at the end of each frame runs (HUD included).\n"
                    + "Leave safe mode from the in-game menu, or delete this file.\n");
            Slog.w(TAG, "entering safe mode after " + failures + " early exits");
        }
    }

    static boolean isSafeMode() {
        return SAFE_MODE.exists();
    }

    static void leaveSafeMode() {
        SAFE_MODE.delete();
        ShaderFxFiles.write(FAILURES, "0");
    }

    private static int readInt(File file) {
        String s = ShaderFxFiles.read(file);
        try {
            return s == null ? 0 : Integer.parseInt(s.trim());
        } catch (NumberFormatException e) {
            return 0;
        }
    }
}
