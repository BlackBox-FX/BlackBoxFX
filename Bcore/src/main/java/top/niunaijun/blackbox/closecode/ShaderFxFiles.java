package top.niunaijun.blackbox.closecode;

import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Locale;
import java.util.Map;
import java.util.regex.Matcher;
import java.util.regex.Pattern;

/** Reads and edits the ShaderFx config and preset files for the in-game menu. */
final class ShaderFxFiles {
    static final String DIR = "/sdcard/Download/ShaderFx";
    private static final File CONFIG = new File(DIR, "config.txt");
    private static final Pattern CONST_FLOAT = Pattern.compile(
            "(?m)^(\\s*const\\s+float\\s+)(\\w+)(\\s*=\\s*)([-+0-9.eE]+)(\\s*;)(.*)$");

    private ShaderFxFiles() {
    }

    /** A tunable `const float` in a preset file. */
    static final class Param {
        final String name;
        final float value;
        final String comment;

        Param(String name, float value, String comment) {
            this.name = name;
            this.value = value;
            this.comment = comment;
        }
    }

    static String read(File file) {
        // Read until EOF rather than trusting length(): sysfs files report 0 or 4096.
        try (InputStream in = new FileInputStream(file)) {
            java.io.ByteArrayOutputStream out = new java.io.ByteArrayOutputStream();
            byte[] buf = new byte[8192];
            int n;
            while ((n = in.read(buf)) > 0) out.write(buf, 0, n);
            return new String(out.toByteArray(), StandardCharsets.UTF_8);
        } catch (IOException e) {
            return null;
        }
    }

    static boolean write(File file, String text) {
        try (OutputStream out = new FileOutputStream(file)) {
            out.write(text.getBytes(StandardCharsets.UTF_8));
            return true;
        } catch (IOException e) {
            return false;
        }
    }

    // ---- config.txt

    static Map<String, String> readConfig() {
        Map<String, String> values = new LinkedHashMap<>();
        String text = read(CONFIG);
        if (text == null) return values;
        for (String line : text.split("\n")) {
            line = line.trim();
            if (line.isEmpty() || line.startsWith("#")) continue;
            int eq = line.indexOf('=');
            if (eq > 0) values.put(line.substring(0, eq).trim(), line.substring(eq + 1).trim());
        }
        return values;
    }

    /** Sets key=value, keeping comments and the order of the file. */
    static void setConfig(String key, String value) {
        String text = read(CONFIG);
        if (text == null) text = "";
        Pattern p = Pattern.compile("(?m)^\\s*" + Pattern.quote(key) + "\\s*=.*$");
        Matcher m = p.matcher(text);
        if (m.find()) {
            text = m.replaceFirst(Matcher.quoteReplacement(key + "=" + value));
        } else {
            text = text + (text.endsWith("\n") || text.isEmpty() ? "" : "\n") + key + "=" + value + "\n";
        }
        write(CONFIG, text);
    }

    // ---- presets

    static File presetFile(String preset) {
        return new File(DIR, preset + ".frag");
    }

    static List<Param> readParams(String preset) {
        List<Param> params = new ArrayList<>();
        String text = read(presetFile(preset));
        if (text == null) return params;
        Matcher m = CONST_FLOAT.matcher(text);
        while (m.find()) {
            try {
                String comment = m.group(6).trim();
                if (comment.startsWith("//")) comment = comment.substring(2).trim();
                params.add(new Param(m.group(2), Float.parseFloat(m.group(4)), comment));
            } catch (NumberFormatException ignored) {
            }
        }
        return params;
    }

    static void setParam(String preset, String name, float value) {
        File file = presetFile(preset);
        String text = read(file);
        if (text == null) return;
        Matcher m = CONST_FLOAT.matcher(text);
        StringBuffer out = new StringBuffer();
        while (m.find()) {
            String replacement = m.group(2).equals(name)
                    ? m.group(1) + m.group(2) + m.group(3) + formatFloat(value) + m.group(5) + m.group(6)
                    : m.group(0);
            m.appendReplacement(out, Matcher.quoteReplacement(replacement));
        }
        m.appendTail(out);
        write(file, out.toString());
    }

    static String formatFloat(float v) {
        String s = String.format(Locale.ROOT, "%.4f", v);
        s = s.replaceAll("0+$", "");
        return s.endsWith(".") ? s + "0" : s;
    }

    static List<String> luts() {
        List<String> names = new ArrayList<>();
        String[] files = new File(DIR).list();
        if (files != null) {
            Arrays.sort(files);
            for (String f : files) {
                if (f.toLowerCase(Locale.ROOT).endsWith(".cube")) names.add(f);
            }
        }
        return names;
    }

    /** Battery temperature in °C, or NaN when it can't be read. */
    static float batteryTemperature() {
        String[] paths = {"/sys/class/power_supply/battery/temp", "/sys/class/power_supply/battery/batt_temp"};
        for (String path : paths) {
            String text = read(new File(path));
            if (text == null) continue;
            try {
                return Integer.parseInt(text.trim()) / 10f;
            } catch (NumberFormatException ignored) {
            }
        }
        return Float.NaN;
    }
}
