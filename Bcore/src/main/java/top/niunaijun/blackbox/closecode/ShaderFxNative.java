package top.niunaijun.blackbox.closecode;

/** JNI bridge to libshaderfx.so (only callable after the library has been loaded). */
public final class ShaderFxNative {
    private ShaderFxNative() {
    }

    /** Toggles the effect; returns the new enabled state. */
    public static native boolean toggle();

    public static native boolean isEnabled();

    /** Switches to the next preset found in /sdcard/Download/ShaderFx; returns its name. */
    public static native String nextPreset();

    public static native String currentPreset();

    /** Newline-separated preset names. */
    public static native String presets();

    /** "fps;gpuMs;cpuMs" from the latest 5-second window (gpu -1 = unknown). */
    public static native String stats();

    /** Re-reads config.txt and the current preset/LUT on the next frame. */
    public static native void reload();

    /** Restores a bundled preset to its default; false if the name isn't bundled. */
    public static native boolean resetPreset(String name);
}
