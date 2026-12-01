package top.niunaijun.blackbox.closecode;

import java.io.File;

import top.niunaijun.blackbox.utils.Slog;

final class ShaderFxLaunchGuard {
    private static final String TAG = "ShaderFx";
    private static final int FAILURES_FOR_SAFE_MODE = 2;

    static final File PENDING = new File(ShaderFxFiles.DIR, ".launch_pending");
    static final File FAILURES = new File(ShaderFxFiles.DIR, ".launch_failures");
    static final File SAFE_MODE = new File(ShaderFxFiles.DIR, "safe_mode");

    private ShaderFxLaunchGuard() {
    }

    static void onLaunch(String packageName, String gameVersion) {
        new File(ShaderFxFiles.DIR).mkdirs();
        int failures = readInt(FAILURES);
        if (PENDING.exists()) {
            failures++;
            Slog.w(TAG, "previous launch of " + packageName + " ended early (" + failures + " in a row)");
        }
        ShaderFxFiles.write(FAILURES, String.valueOf(failures));
        ShaderFxFiles.write(PENDING, packageName + " " + gameVersion + " " + System.currentTimeMillis());
        // Safe mode has been removed: never switch it on, and clear a leftover file.
        if (SAFE_MODE.exists()) SAFE_MODE.delete();
        if (false) {
            ShaderFxFiles.write(SAFE_MODE, "Safe mode was switched on automatically because " + failures
                    + " launches in a row of " + packageName + " (version " + gameVersion + ") ended within\n"
                    + "about 20 seconds - possibly a game update that doesn't get along with one of the deeper hooks.\n\n"
                    + "In safe mode only the shader pass at the end of each frame runs (HUD included).\n"
                    + "Leave safe mode from the in-game menu, or delete this file.\n");
            Slog.w(TAG, "entering safe mode after " + failures + " early exits");
        }
    }

    static boolean isSafeMode() {
        return false;  // safe mode removed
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
