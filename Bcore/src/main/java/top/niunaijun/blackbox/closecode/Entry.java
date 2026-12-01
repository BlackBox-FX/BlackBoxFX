// Modified for BlackBox FX (see CHANGES.md).
package top.niunaijun.blackbox.closecode;


import java.io.File;
import java.util.Arrays;
import java.util.HashSet;
import java.util.Set;

import top.niunaijun.blackbox.app.configuration.AppLifecycleCallback;
import top.niunaijun.blackbox.BlackBoxCore;

public class Entry {
    private static final String TAG = "Lib Injection";
    private static final String targetpackagename = "com.whatever";

    // Which guest apps get the client-side post-processing shader (libshaderfx.so):
    // "packages=" in ShaderFx/config.txt - "auto" (default) means every Unity game, otherwise a
    // comma-separated list of package names.
    private static Set<String> sShaderFxPackages;  // null = auto
    private static boolean sPackagesRead;
    private static final java.util.Map<String, Boolean> sUnityCache = new java.util.HashMap<>();

    private static synchronized boolean isShaderFxPackage(String packageName, ClassLoader loader) {
        if (packageName == null) return false;
        if (!sPackagesRead) {
            sPackagesRead = true;
            String list = ShaderFxFiles.readConfig().get("packages");
            if (list != null && !list.trim().isEmpty() && !"auto".equalsIgnoreCase(list.trim())) {
                sShaderFxPackages = new HashSet<>();
                for (String p : list.split(",")) {
                    if (!p.trim().isEmpty()) sShaderFxPackages.add(p.trim());
                }
            }
        }
        if (sShaderFxPackages != null) return sShaderFxPackages.contains(packageName);
        Boolean unity = sUnityCache.get(packageName);
        if (unity == null) {
            unity = isUnityGame(loader);
            sUnityCache.put(packageName, unity);
        }
        return unity;
    }

    private static boolean isUnityGame(ClassLoader loader) {
        if (loader == null) return false;
        try {
            Class.forName("com.unity3d.player.UnityPlayer", false, loader);
            return true;
        } catch (Throwable t) {
            return false;
        }
    }

    private static String gameVersion(android.content.Context context, String packageName) {
        try {
            android.content.pm.PackageInfo info = context.getPackageManager().getPackageInfo(packageName, 0);
            return info.versionName + " (" + info.versionCode + ")";
        } catch (Throwable t) {
            return "unknown";
        }
    }

    // Logs (and remembers) the game version, so a game update shows up clearly in the log.
    private static void noteGameVersion(String packageName, String version) {
        File file = new File(ShaderFxFiles.DIR, ".version_" + packageName);
        String previous = ShaderFxFiles.read(file);
        if (previous != null && !previous.trim().equals(version)) {
            top.niunaijun.blackbox.utils.Slog.w(TAG, packageName + " was updated: " + previous.trim() + " -> " + version);
        } else {
            top.niunaijun.blackbox.utils.Slog.d(TAG, packageName + " version " + version);
        }
        ShaderFxFiles.write(file, version);
    }

    public static void attach() {
        BlackBoxCore.get().addAppLifecycleCallback(new AppLifecycleCallback() {
            @Override
            public void beforeCreateApplication(String packageName, String processName, android.content.Context context, int userId) {
                // beforeMainApplicationAttach is never dispatched, so load here: this runs in the
                // guest process before its Application exists, well before the first GL frame.
                if (isShaderFxPackage(packageName, context != null ? context.getClassLoader() : null)) {
                    if (packageName.equals(processName)) {  // the game's main process only
                        String version = context != null ? gameVersion(context, packageName) : "unknown";
                        noteGameVersion(packageName, version);
                        ShaderFxLaunchGuard.onLaunch(packageName, version);
                    }
                    try {
                        System.loadLibrary("shaderfx");
                        top.niunaijun.blackbox.utils.Slog.d(TAG, "Loaded shaderfx for " + packageName + " (" + processName + ")");
                    } catch (Throwable t) {
                        top.niunaijun.blackbox.utils.Slog.e(TAG, "Failed to load shaderfx for " + packageName, t);
                    }
                }
            }

            @Override
            public void beforeApplicationOnCreate(String packageName, String processName, android.app.Application application, int userId) {
                if (application != null && isShaderFxPackage(packageName, application.getClassLoader())) {
                    // PlayerPrefs dump/override (ShaderFxPrefs) is disabled: launches became unstable
                    // in BlueStacks from the build that added it.
                    ShaderFxGestures.install(application);
                }
            }

            @Override
            public void beforeMainApplicationAttach(android.app.Application app, android.content.Context context) {
                if (app != null && app.getPackageName().equals(targetpackagename)) {
                    String dataDir = app.getFilesDir().getAbsolutePath();
                    String libPath = dataDir + "/" + "inject.so";
                    try {
                        java.io.File file = new File(libPath);
                        if (file.exists()){
                            System.load(libPath);
                            top.niunaijun.blackbox.utils.Slog.d(TAG, "Injected native lib before Application created: " + libPath + " for package: " + targetpackagename);
                        }else {
                            top.niunaijun.blackbox.utils.Slog.d(TAG, "Failed to inject because lib not found");
                        }
                    } catch (Throwable t) {
                        top.niunaijun.blackbox.utils.Slog.e(TAG, "Failed to inject native lib before Application created: " + libPath + " for package: " + targetpackagename, t);
                    }
                }
            }
            @Override
            public void afterMainActivityOnCreate(android.app.Activity activity) {
                if (activity != null && activity.getPackageName().equals(targetpackagename)) {
                    String dataDir = activity.getFilesDir().getAbsolutePath();
                    String libPath = dataDir + "/" + "inject.so";
                    try {
                        java.io.File file = new File(libPath);
                        if (file.exists()){
                            System.load(libPath);
                            top.niunaijun.blackbox.utils.Slog.d(TAG, "Injected native lib before Application created: " + libPath + " for package: " + targetpackagename);
                        }else {
                            top.niunaijun.blackbox.utils.Slog.d(TAG, "Failed to inject because lib not found");
                        }
                    } catch (Throwable t) {
                        top.niunaijun.blackbox.utils.Slog.e(TAG, "Failed to inject native lib after main activity onCreate: " + libPath + " for package: " + targetpackagename, t);
                    }
                }
            }

        });
        top.niunaijun.blackbox.utils.Slog.d(TAG, "Custom closed code initialized!");
    }
}
