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
    public static native void previewParticles();

    public static native void reload();

    public static native void reloadSettings();

    public static native boolean resetPreset(String name);

    /** Addons overlay data: nameplates + damage meter lines (see WorldFx.cpp addonsSnapshot). */
    public static native String addonFrame();

    /** Another number whenever addonFrame has something new: about once per frame of the game. */
    public static native int addonVersion();

    /** What each addon and graphics setting cost since the last call (Perf.cpp). Only measured while this is being called. */
    public static native String performance();

    public static native void addonMeterReset();

    /** A party frame was tapped: select that member (in your zone and within the game's selection range). */
    public static native void addonSelectMember(int serverId);

    /** Names to flag when they roll in chat: one "name\tLABEL" a line; replaces the list (WorldFx.cpp chat). */
    public static native void addonChatFlags(String list);

    /** Roll check: "B <boss template ids>\nH <haste effect ids>\n"; "" stops it. */
    public static native void addonRollWatch(String spec);
}
