package top.niunaijun.blackbox.closecode;

public final class ShaderFxNative {
    private ShaderFxNative() {
    }

    public static native boolean toggle();

    public static native boolean isEnabled();

    public static native String nextPreset();

    public static native String currentPreset();

    public static native String presets();

    public static native String stats();

    public static native void reload();

    public static native boolean resetPreset(String name);

    public static native void chatLine(String name, String text, String channel);

    public static native String chatBridgeStatus();
}
