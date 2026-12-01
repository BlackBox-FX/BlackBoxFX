package top.niunaijun.blackbox.utils;

public class StackTraceFilter {
    static {
        install();
    }

    public static void install() {
        try {
            Thread.setDefaultUncaughtExceptionHandler((t, e) -> {
                StackTraceElement[] original = e.getStackTrace();
                e.setStackTrace(filterStackTrace(original));
            });
        } catch (Throwable ignored) {}
    }

    private static StackTraceElement[] filterStackTrace(StackTraceElement[] stack) {
        java.util.List<StackTraceElement> kept = new java.util.ArrayList<>(stack.length);  // streams need Android 7
        for (StackTraceElement element : stack) {
            if (!isSuspicious(element.getClassName())) kept.add(element);
        }
        return kept.toArray(new StackTraceElement[0]);
    }

    private static boolean isSuspicious(String className) {
        return className.toLowerCase().contains("xposed") ||
               className.toLowerCase().contains("epic") ||
               className.toLowerCase().contains("virtual") ||
               className.toLowerCase().contains("blackbox") ||
               className.toLowerCase().contains("hook");
    }
}
