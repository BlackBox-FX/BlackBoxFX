package top.niunaijun.blackbox.closecode;

import android.app.Activity;
import android.app.Application;
import android.os.Bundle;
import android.view.KeyEvent;
import android.view.MotionEvent;
import android.view.Window;
import android.widget.Toast;

import java.lang.reflect.InvocationHandler;
import java.lang.reflect.InvocationTargetException;
import java.lang.reflect.Method;
import java.lang.reflect.Proxy;

import top.niunaijun.blackbox.utils.Slog;

final class ShaderFxGestures implements Application.ActivityLifecycleCallbacks {
    private static final String TAG = "ShaderFx";
    private static final long MAX_TAP_MS = 500;

    static void install(Application application) {
        application.registerActivityLifecycleCallbacks(new ShaderFxGestures());
        ShaderFxHdPack.snapshotApplied();  // what this game session loads, for "restart to apply"
        // The Discord bridge was removed: delete the login token / settings an older version saved,
        // and the boss timer / auto clicker / chat files it wrote.
        try {
            application.getSharedPreferences("shaderfx_discord", 0).edit().clear().commit();
            if (android.os.Build.VERSION.SDK_INT >= 24) application.deleteSharedPreferences("shaderfx_discord");
            for (String f : new String[]{"boss_timers.txt", "discord_last_message.json", "macro.txt", "chat_dump.txt",
                    "atak_dump.txt", "actk_dump.txt", "dump_chat", "dump_atak"}) {
                new java.io.File(ShaderFxFiles.DIR, f).delete();
            }
        } catch (Throwable ignored) {
        }
    }

    @Override
    public void onActivityResumed(Activity activity) {
        Window window = activity.getWindow();
        if (window == null) return;
        Window.Callback current = window.getCallback();
        if (current == null || isOurs(current)) return;
        window.setCallback((Window.Callback) Proxy.newProxyInstance(
                Window.Callback.class.getClassLoader(),
                new Class<?>[]{Window.Callback.class},
                new TouchObserver(activity, current)));
        Slog.d(TAG, "gesture controls attached to " + activity.getClass().getName());
        if (isUnityActivity(activity.getClass())) ShaderFxAddons.attach(activity);
    }

    private static boolean isOurs(Window.Callback callback) {
        return Proxy.isProxyClass(callback.getClass())
                && Proxy.getInvocationHandler(callback) instanceof TouchObserver;
    }

    private static final class TouchObserver implements InvocationHandler {
        private final Activity activity;
        private final Window.Callback original;
        private int maxPointers;
        private long downTime;

        TouchObserver(Activity activity, Window.Callback original) {
            this.activity = activity;
            this.original = original;
        }

        @Override
        public Object invoke(Object proxy, Method method, Object[] args) throws Throwable {
            if ("dispatchTouchEvent".equals(method.getName()) && args != null
                    && args.length == 1 && args[0] instanceof MotionEvent) {
                try {
                    observe((MotionEvent) args[0]);
                } catch (Throwable t) {
                    Slog.w(TAG, "gesture handling failed: " + t);
                }
            } else if ("dispatchKeyEvent".equals(method.getName()) && args != null
                    && args.length == 1 && args[0] instanceof KeyEvent) {
                // Keyboard alternative to the multi-finger taps (emulators such as
                // BlueStacks can't easily do a 3- or 4-finger tap).
                try {
                    if (onKey((KeyEvent) args[0])) return true;
                } catch (Throwable t) {
                    Slog.w(TAG, "key handling failed: " + t);
                }
            }
            try {
                return method.invoke(original, args);
            } catch (InvocationTargetException e) {
                throw e.getCause();
            }
        }

        /** F9 = settings menu (same as 3-finger tap), F10 = effects on/off (4-finger tap). */
        private boolean onKey(KeyEvent event) {
            int code = event.getKeyCode();
            if (code != KeyEvent.KEYCODE_F9 && code != KeyEvent.KEYCODE_F10) return false;
            if (event.getAction() == KeyEvent.ACTION_UP && event.getRepeatCount() == 0) {
                if (code == KeyEvent.KEYCODE_F9) {
                    activity.runOnUiThread(() -> ShaderFxMenu.toggle(activity));
                } else {
                    boolean on = ShaderFxNative.toggle();
                    show("ShaderFx " + (on ? "ON (" + ShaderFxNative.currentPreset() + ")" : "OFF"));
                }
            }
            return true;  // swallow both DOWN and UP so the game doesn't see the key
        }

        private void observe(MotionEvent event) {
            switch (event.getActionMasked()) {
                case MotionEvent.ACTION_DOWN:
                    maxPointers = 1;
                    downTime = event.getEventTime();
                    break;
                case MotionEvent.ACTION_POINTER_DOWN:
                    maxPointers = Math.max(maxPointers, event.getPointerCount());
                    break;
                case MotionEvent.ACTION_UP:
                    if (event.getEventTime() - downTime <= MAX_TAP_MS) {
                        if (maxPointers == 3) {
                            activity.runOnUiThread(() -> ShaderFxMenu.toggle(activity));
                        } else if (maxPointers == 4) {
                            boolean on = ShaderFxNative.toggle();
                            show("ShaderFx " + (on ? "ON (" + ShaderFxNative.currentPreset() + ")" : "OFF"));
                        }
                    }
                    maxPointers = 0;
                    break;
                case MotionEvent.ACTION_CANCEL:
                    maxPointers = 0;
                    break;
                default:
                    break;
            }
        }

        private void show(String message) {
            activity.runOnUiThread(() -> Toast.makeText(activity, message, Toast.LENGTH_SHORT).show());
        }
    }

    // Android 10+: runs before the activity's onCreate, the safest moment to set Unity's options.
    @Override
    public void onActivityPreCreated(Activity activity, Bundle savedInstanceState) {
        forceGles(activity);
    }

    // Older Android: runs inside super.onCreate(), still before Unity reads its command line.
    @Override
    public void onActivityCreated(Activity activity, Bundle savedInstanceState) {
        forceGles(activity);
    }

    /**
     * ShaderFx works on OpenGL ES; phones that support Vulkan may otherwise get Unity's Vulkan
     * renderer (same look, but none of the effects / HD textures). Unity reads extra command-line
     * options from the launch intent's "unity" string; -force-gles keeps it on OpenGL ES.
     * force_gles=0 in config.txt turns this off.
     */
    private static void forceGles(Activity activity) {
        try {
            if (!isUnityActivity(activity.getClass())) return;
            if ("0".equals(ShaderFxFiles.readConfig().get("force_gles"))) return;
            android.content.Intent intent = activity.getIntent();
            if (intent == null) return;
            String args = intent.getStringExtra("unity");
            if (args != null && args.contains("-force-gles")) return;
            intent.putExtra("unity", (args == null || args.isEmpty() ? "" : args + " ") + "-force-gles");
            android.util.Log.i("ShaderFx", "Unity launch options: " + intent.getStringExtra("unity"));
        } catch (Throwable t) {
            Slog.w(TAG, "could not set Unity launch options: " + t);
        }
    }

    private static boolean isUnityActivity(Class<?> c) {
        for (; c != null; c = c.getSuperclass()) {
            if (c.getName().startsWith("com.unity3d.player.")) return true;
        }
        return false;
    }

    @Override
    public void onActivityStarted(Activity activity) {
    }

    @Override
    public void onActivityPaused(Activity activity) {
    }

    @Override
    public void onActivityStopped(Activity activity) {
    }

    @Override
    public void onActivitySaveInstanceState(Activity activity, Bundle outState) {
    }

    @Override
    public void onActivityDestroyed(Activity activity) {
    }
}
