package top.niunaijun.blackbox.closecode;

import android.content.Context;
import android.content.SharedPreferences;

import java.io.File;
import java.net.URLDecoder;
import java.util.Map;
import java.util.TreeMap;

import top.niunaijun.blackbox.utils.Slog;

/**
 * Unity PlayerPrefs (the game's saved settings) live in the guest app's private
 * SharedPreferences, which nothing outside the game process can read. Before Unity starts:
 *  - every PlayerPrefs value is written to Download/ShaderFx/playerprefs.txt (to see them),
 *  - lines "KEY=value" in Download/ShaderFx/playerprefs_override.txt are written back into
 *    PlayerPrefs, keeping each key's existing type (int / float / string).
 * Only the game's own settings store is touched; nothing in memory is changed.
 */
final class ShaderFxPrefs {
    private static final String TAG = "ShaderFx";
    static final File DUMP = new File(ShaderFxFiles.DIR, "playerprefs.txt");
    static final File OVERRIDES = new File(ShaderFxFiles.DIR, "playerprefs_override.txt");

    private ShaderFxPrefs() {
    }

    static void apply(Context context, String packageName) {
        try {
            SharedPreferences prefs = context.getSharedPreferences(packageName + ".v2.playerprefs",
                    Context.MODE_PRIVATE);
            int changed = applyOverrides(prefs);
            dump(prefs, changed);
        } catch (Throwable t) {
            Slog.w(TAG, "playerprefs: " + t);
        }
    }

    private static String decode(String s) {
        try {
            return URLDecoder.decode(s, "UTF-8");
        } catch (Throwable t) {
            return s;
        }
    }

    private static int applyOverrides(SharedPreferences prefs) {
        String text = ShaderFxFiles.read(OVERRIDES);
        if (text == null) {
            ShaderFxFiles.write(OVERRIDES, "# PlayerPrefs overrides, applied every time the game starts (before it reads them).\n"
                    + "# Copy a line from playerprefs.txt and change the value, e.g.  SOME_KEY=2.5\n"
                    + "# Delete a line to stop overriding it (the game's own value is then kept from that point).\n");
            return 0;
        }
        Map<String, ?> all = prefs.getAll();
        SharedPreferences.Editor editor = prefs.edit();
        int changed = 0;
        for (String raw : text.split("\n")) {
            String line = raw.trim();
            if (line.isEmpty() || line.startsWith("#")) continue;
            int eq = line.indexOf('=');
            if (eq <= 0) continue;
            String key = line.substring(0, eq).trim();
            String value = line.substring(eq + 1).trim();
            // Keys are stored URL-encoded by Unity; accept either form.
            String storedKey = null;
            for (String k : all.keySet()) {
                if (k.equals(key) || decode(k).equals(key)) {
                    storedKey = k;
                    break;
                }
            }
            if (storedKey == null) {
                Slog.w(TAG, "playerprefs override: no key " + key + " (start the game once so it saves it)");
                continue;
            }
            Object current = all.get(storedKey);
            try {
                if (current instanceof Integer) editor.putInt(storedKey, Integer.parseInt(value));
                else if (current instanceof Float) editor.putFloat(storedKey, Float.parseFloat(value));
                else if (current instanceof Long) editor.putLong(storedKey, Long.parseLong(value));
                else if (current instanceof Boolean) editor.putBoolean(storedKey, Boolean.parseBoolean(value));
                else editor.putString(storedKey, java.net.URLEncoder.encode(value, "UTF-8"));
                changed++;
                Slog.i(TAG, "playerprefs override: " + key + " " + current + " -> " + value);
            } catch (Throwable t) {
                Slog.w(TAG, "playerprefs override " + key + "=" + value + " rejected: " + t);
            }
        }
        if (changed > 0) editor.commit();
        return changed;
    }

    // Games keep logins in PlayerPrefs (Celtic Heroes stores the password in plain text), and the
    // dump lands in shared storage, so anything that looks like a credential or id is never written.
    private static boolean sensitive(String key) {
        String k = key.toUpperCase(java.util.Locale.ROOT);
        return k.contains("PASS") || k.contains("TOKEN") || k.contains("USER") || k.contains("SECRET")
                || k.contains("SESSION") || k.contains("INSTALLATION") || k.contains("LOGIN") || k.contains("EMAIL")
                || k.contains("AUTH") || k.contains("CHAR_ID") || k.contains("ACCOUNT") || k.endsWith("_ID")
                || k.contains("CLOUD_USERID") || k.contains("-");  // per-account keys like FirstSettingsReported-<name>
    }

    private static void dump(SharedPreferences prefs, int changed) {
        TreeMap<String, String> sorted = new TreeMap<>();
        for (Map.Entry<String, ?> e : prefs.getAll().entrySet()) {
            if (sensitive(decode(e.getKey()))) continue;
            Object v = e.getValue();
            String type = v == null ? "null" : v.getClass().getSimpleName();
            String shown = v instanceof String ? decode((String) v) : String.valueOf(v);
            if (shown.length() > 200) shown = shown.substring(0, 200) + "...";
            sorted.put(decode(e.getKey()), shown + "    (" + type + ")");
        }
        StringBuilder out = new StringBuilder("# The game's saved settings (PlayerPrefs), read at the last launch.\n"
                + "# To change one, put KEY=value in playerprefs_override.txt.\n"
                + "# Overrides applied at this launch: " + changed + "\n\n");
        for (Map.Entry<String, String> e : sorted.entrySet()) {
            out.append(e.getKey()).append('=').append(e.getValue()).append('\n');
        }
        ShaderFxFiles.write(DUMP, out.toString());
    }
}
