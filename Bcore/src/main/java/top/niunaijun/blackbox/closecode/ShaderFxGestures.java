package top.niunaijun.blackbox.closecode;

import android.app.Activity;
import android.app.Application;
import android.os.Bundle;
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
    }

    @Override
    public void onActivityResumed(Activity activity) {
        ShaderFxBossTimers.onActivityResumed(activity);
        ShaderFxDiscord.onGameForeground(activity, true);
        Window window = activity.getWindow();
        if (window == null) return;
        Window.Callback current = window.getCallback();
        if (current == null || isOurs(current)) return;
        window.setCallback((Window.Callback) Proxy.newProxyInstance(
                Window.Callback.class.getClassLoader(),
                new Class<?>[]{Window.Callback.class},
                new TouchObserver(activity, current)));
        Slog.d(TAG, "gesture controls attached to " + activity.getClass().getName());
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
                    if (ShaderFxMacro.onRealTouch(activity, (MotionEvent) args[0])) return true;
                    observe((MotionEvent) args[0]);
                } catch (Throwable t) {
                    Slog.w(TAG, "gesture handling failed: " + t);
                }
            }
            try {
                return method.invoke(original, args);
            } catch (InvocationTargetException e) {
                throw e.getCause();
            }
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
                        if (maxPointers == 3 && ShaderFxMacro.isRunning()) {
                            activity.runOnUiThread(ShaderFxMacro::stop);
                        } else if (maxPointers == 3) {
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

    @Override
    public void onActivityCreated(Activity activity, Bundle savedInstanceState) {
    }

    @Override
    public void onActivityStarted(Activity activity) {
    }

    @Override
    public void onActivityPaused(Activity activity) {
        ShaderFxMacro.onActivityPaused(activity);
        ShaderFxDiscord.onGameForeground(activity, false);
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
