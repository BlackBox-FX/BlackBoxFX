package top.niunaijun.blackbox.closecode;

import android.app.Activity;
import android.app.Dialog;
import android.content.res.ColorStateList;
import android.graphics.Typeface;
import android.graphics.drawable.GradientDrawable;
import android.os.Handler;
import android.os.Looper;
import android.os.SystemClock;
import android.util.DisplayMetrics;
import android.util.TypedValue;
import android.view.Gravity;
import android.view.View;
import android.view.ViewGroup;
import android.view.Window;
import android.view.WindowManager;
import android.widget.HorizontalScrollView;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.SeekBar;
import android.widget.Switch;
import android.widget.TextView;

import java.util.ArrayList;
import java.util.Arrays;
import java.util.List;
import java.util.Locale;
import java.util.Map;

/**
 * In-game ShaderFx settings panel (3-finger tap). A non-modal side panel: the game stays
 * visible and playable next to it, and every change is applied live.
 */
final class ShaderFxMenu {
    private static final int BG = 0xF012161C;
    private static final int TEXT = 0xFFE8EAED;
    private static final int DIM = 0xFF9AA0A6;
    private static final int ACCENT = 0xFF4FC3F7;
    private static final int CHIP = 0xFF263038;
    private static final long WRITE_INTERVAL_MS = 150;

    private static Dialog sDialog;

    private final Activity activity;
    private final Handler handler = new Handler(Looper.getMainLooper());
    private Dialog dialog;
    private TextView statsView;
    private long lastWrite;

    private ShaderFxMenu(Activity activity) {
        this.activity = activity;
    }

    /** Opens the panel, or closes it if it is already open. */
    static void toggle(Activity activity) {
        if (sDialog != null && sDialog.isShowing()) {
            sDialog.dismiss();
            sDialog = null;
            return;
        }
        new ShaderFxMenu(activity).show();
    }

    private void show() {
        dialog = new Dialog(activity, android.R.style.Theme_Material_Dialog_NoActionBar);
        dialog.requestWindowFeature(Window.FEATURE_NO_TITLE);
        dialog.setContentView(buildContent());
        dialog.setCanceledOnTouchOutside(false);
        dialog.setOnDismissListener(d -> handler.removeCallbacksAndMessages(null));

        Window window = dialog.getWindow();
        GradientDrawable bg = new GradientDrawable();
        bg.setColor(BG);
        bg.setCornerRadius(dp(16));
        window.setBackgroundDrawable(bg);
        DisplayMetrics dm = activity.getResources().getDisplayMetrics();
        WindowManager.LayoutParams lp = window.getAttributes();
        lp.gravity = Gravity.END | Gravity.CENTER_VERTICAL;
        lp.width = (int) (Math.max(dm.widthPixels, dm.heightPixels) * 0.40f);
        lp.height = (int) (Math.min(dm.widthPixels, dm.heightPixels) * 0.94f);
        lp.x = dp(12);
        lp.dimAmount = 0f;
        window.setAttributes(lp);
        window.clearFlags(WindowManager.LayoutParams.FLAG_DIM_BEHIND);
        // Touches outside the panel still reach the game.
        window.addFlags(WindowManager.LayoutParams.FLAG_NOT_TOUCH_MODAL);

        // Show without stealing focus first so the game's immersive mode isn't broken.
        window.setFlags(WindowManager.LayoutParams.FLAG_NOT_FOCUSABLE, WindowManager.LayoutParams.FLAG_NOT_FOCUSABLE);
        dialog.show();
        window.getDecorView().setSystemUiVisibility(activity.getWindow().getDecorView().getSystemUiVisibility());
        window.clearFlags(WindowManager.LayoutParams.FLAG_NOT_FOCUSABLE);
        sDialog = dialog;
        updateStats();
    }

    /** Recreates the panel (after a preset change, so the tuning sliders match). */
    private void rebuild() {
        if (dialog != null) dialog.dismiss();
        handler.postDelayed(this::show, 50);
    }

    // ------------------------------------------------------------------ content

    private View buildContent() {
        Map<String, String> cfg = ShaderFxFiles.readConfig();
        String preset = cfg.containsKey("preset") ? cfg.get("preset") : ShaderFxNative.currentPreset();

        LinearLayout root = new LinearLayout(activity);
        root.setOrientation(LinearLayout.VERTICAL);
        root.setPadding(dp(16), dp(12), dp(16), dp(16));

        LinearLayout header = new LinearLayout(activity);
        header.setGravity(Gravity.CENTER_VERTICAL);
        TextView title = text("ShaderFx", 20, TEXT);
        title.setTypeface(Typeface.DEFAULT_BOLD);
        header.addView(title, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1));
        TextView close = chip("Close", false);
        close.setOnClickListener(v -> dialog.dismiss());
        header.addView(close);
        root.addView(header);
        statsView = text("", 13, DIM);
        root.addView(statsView);

        if (ShaderFxLaunchGuard.isSafeMode()) {
            TextView safe = text("SAFE MODE: the game closed early twice in a row (often right after a game "
                    + "update), so only the basic shader pass is running - no 60 fps, MSAA, texture "
                    + "filtering, depth effects or HUD exclusion.", 13, 0xFFFFB74D);
            safe.setPadding(0, dp(8), 0, dp(4));
            root.addView(safe);
            TextView leave = chip("Leave safe mode (applies next launch)", false);
            leave.setOnClickListener(v -> {
                ShaderFxLaunchGuard.leaveSafeMode();
                leave.setText("Safe mode off - restart the game");
            });
            root.addView(leave);
        }

        section(root, "General");
        root.addView(switchRow("Effects", ShaderFxNative.isEnabled(), on -> {
            ShaderFxFiles.setConfig("enabled", on ? "1" : "0");
            ShaderFxNative.reload();
        }));
        List<String> presets = new ArrayList<>(Arrays.asList(ShaderFxNative.presets().split("\n")));
        for (int i = presets.size() - 1; i >= 0; i--) {
            if (presets.get(i).isEmpty()) presets.remove(i);
        }
        root.addView(chooser("Preset", presets, preset, name -> {
            ShaderFxFiles.setConfig("preset", name);
            ShaderFxNative.reload();
            rebuild();
        }));
        root.addView(chooser("Frame rate", Arrays.asList("30", "45", "60", "90", "120"),
                get(cfg, "target_fps", "60"), fps -> {
                    ShaderFxFiles.setConfig("target_fps", fps);
                    ShaderFxNative.reload();
                }));
        root.addView(note("Lower frame rates run cooler and save battery."));
        root.addView(switchRow("Heat guard", !"0".equals(cfg.get("thermal_guard")), on -> {
            ShaderFxFiles.setConfig("thermal_guard", on ? "1" : "0");
            ShaderFxNative.reload();
        }));
        root.addView(slider("Heat guard limit (°C)", "Battery temperature where it steps down to 45 fps (30 fps at +2°C)",
                38f, 48f, parse(cfg.get("thermal_limit"), 43f), 1,
                v -> ShaderFxFiles.setConfig("thermal_limit", ShaderFxFiles.formatFloat(v))));

        section(root, "Effects");
        root.addView(switchRow("Bloom", "1".equals(cfg.get("bloom")), on -> {
            ShaderFxFiles.setConfig("bloom", on ? "1" : "0");
            ShaderFxNative.reload();
        }));
        root.addView(slider("Bloom threshold", "How bright something must be to glow", 0.3f, 1.0f,
                parse(cfg.get("bloom_threshold"), 0.72f), 2,
                v -> ShaderFxFiles.setConfig("bloom_threshold", ShaderFxFiles.formatFloat(v))));
        root.addView(switchRow("Depth effects (shadows, depth of field, haze)", "1".equals(cfg.get("depth_effects")), on -> {
            ShaderFxFiles.setConfig("depth_effects", on ? "1" : "0");
            ShaderFxNative.reload();
        }));
        List<String> luts = new ArrayList<>();
        luts.add("none");
        luts.addAll(ShaderFxFiles.luts());
        String lut = get(cfg, "lut", "");
        root.addView(chooser("Colour LUT", luts, lut.isEmpty() ? "none" : lut, name -> {
            ShaderFxFiles.setConfig("lut", "none".equals(name) ? "" : name);
            ShaderFxNative.reload();
        }));
        root.addView(slider("LUT strength", null, 0f, 1f, parse(cfg.get("lut_strength"), 0.6f), 2,
                v -> ShaderFxFiles.setConfig("lut_strength", ShaderFxFiles.formatFloat(v))));

        section(root, "Preset tuning: " + preset);
        List<ShaderFxFiles.Param> params = ShaderFxFiles.readParams(preset);
        if (params.isEmpty()) root.addView(note("This preset has no adjustable values."));
        for (ShaderFxFiles.Param p : params) {
            float[] range = range(p.name, p.value);
            root.addView(slider(pretty(p.name), p.comment.isEmpty() ? null : p.comment, range[0], range[1], p.value,
                    "FOG_DENSITY".equals(p.name) ? 3 : 2, v -> ShaderFxFiles.setParam(preset, p.name, v)));
        }
        TextView reset = chip("Reset " + preset + " to default", false);
        reset.setOnClickListener(v -> {
            ShaderFxNative.resetPreset(preset);
            rebuild();
        });
        LinearLayout.LayoutParams resetLp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        resetLp.topMargin = dp(8);
        root.addView(reset, resetLp);

        section(root, "Applies next time the game starts");
        root.addView(chooser("Anti-aliasing (MSAA)", Arrays.asList("0", "2", "4"), get(cfg, "msaa", "4"),
                v -> ShaderFxFiles.setConfig("msaa", v)));
        root.addView(chooser("Texture filtering", Arrays.asList("0", "4", "8", "16"),
                get(cfg, "anisotropy", "16"), v -> ShaderFxFiles.setConfig("anisotropy", v)));
        root.addView(switchRow("32-bit colour", !"16".equals(cfg.get("color_depth")),
                on -> ShaderFxFiles.setConfig("color_depth", on ? "32" : "16")));
        root.addView(switchRow("Unity engine tweaks (fps above 30, shadows, lights)",
                !"0".equals(cfg.get("unity_tweaks")), on -> ShaderFxFiles.setConfig("unity_tweaks", on ? "1" : "0")));
        root.addView(note("Off = no hooks inside the game engine at all; the game keeps its own 30 fps cap."));

        root.addView(note("3-finger tap: open/close this menu · 4-finger tap: effects on/off\n"
                + "Files: Download/ShaderFx"));

        ScrollView scroll = new ScrollView(activity);
        scroll.addView(root);
        return scroll;
    }

    private void updateStats() {
        if (dialog == null || !dialog.isShowing()) return;
        String[] s = ShaderFxNative.stats().split(";");
        float fps = parse(s.length > 0 ? s[0] : null, 0);
        float gpu = parse(s.length > 1 ? s[1] : null, -1);
        float temp = ShaderFxFiles.batteryTemperature();
        StringBuilder line = new StringBuilder();
        line.append(String.format(Locale.ROOT, "%.0f fps", fps));
        if (gpu >= 0) line.append(String.format(Locale.ROOT, "  ·  effects %.1f ms GPU", gpu));
        if (!Float.isNaN(temp)) line.append(String.format(Locale.ROOT, "  ·  battery %.1f°C", temp));
        int heat = (int) parse(s.length > 3 ? s[3] : null, 0);
        if (heat == 1) line.append("\nHeat guard active: capped at 45 fps");
        else if (heat >= 2) line.append("\nHeat guard active: capped at 30 fps, ambient occlusion off");
        statsView.setText(line);
        statsView.setTextColor(!Float.isNaN(temp) && temp >= 45 ? 0xFFFF6B6B
                : !Float.isNaN(temp) && temp >= 41 ? 0xFFFFB74D : DIM);
        handler.postDelayed(this::updateStats, 1000);
    }

    // ------------------------------------------------------------------ widgets

    private interface BoolListener {
        void on(boolean value);
    }

    private interface StringListener {
        void on(String value);
    }

    private interface FloatListener {
        void on(float value);
    }

    private void section(LinearLayout root, String title) {
        TextView t = text(title.toUpperCase(Locale.ROOT), 12, ACCENT);
        t.setTypeface(Typeface.DEFAULT_BOLD);
        t.setLetterSpacing(0.08f);
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        lp.topMargin = dp(18);
        lp.bottomMargin = dp(4);
        root.addView(t, lp);
    }

    private View switchRow(String label, boolean checked, BoolListener listener) {
        Switch s = new Switch(activity);
        s.setText(label);
        s.setTextColor(TEXT);
        s.setTextSize(TypedValue.COMPLEX_UNIT_SP, 15);
        s.setChecked(checked);
        if (android.os.Build.VERSION.SDK_INT >= 23) s.setThumbTintList(ColorStateList.valueOf(ACCENT));
        s.setPadding(0, dp(6), 0, dp(6));
        s.setOnCheckedChangeListener((b, on) -> listener.on(on));
        return s;
    }

    private View chooser(String label, List<String> options, String selected, StringListener listener) {
        LinearLayout column = new LinearLayout(activity);
        column.setOrientation(LinearLayout.VERTICAL);
        column.setPadding(0, dp(6), 0, dp(2));
        column.addView(text(label, 15, TEXT));
        LinearLayout row = new LinearLayout(activity);
        List<TextView> chips = new ArrayList<>();
        for (String option : options) {
            TextView c = chip(option, option.equals(selected));
            chips.add(c);
            c.setOnClickListener(v -> {
                for (TextView other : chips) styleChip(other, other == c);
                listener.on(option);
            });
            LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(
                    ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
            lp.rightMargin = dp(6);
            lp.topMargin = dp(4);
            row.addView(c, lp);
        }
        HorizontalScrollView scroll = new HorizontalScrollView(activity);
        scroll.setHorizontalScrollBarEnabled(false);
        scroll.addView(row);
        column.addView(scroll);
        return column;
    }

    private View slider(String label, String hint, float min, float max, float value, int decimals,
                        FloatListener listener) {
        LinearLayout column = new LinearLayout(activity);
        column.setOrientation(LinearLayout.VERTICAL);
        column.setPadding(0, dp(6), 0, 0);
        LinearLayout top = new LinearLayout(activity);
        top.addView(text(label, 15, TEXT), new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1));
        String fmt = "%." + decimals + "f";
        TextView valueView = text(String.format(Locale.ROOT, fmt, value), 15, ACCENT);
        top.addView(valueView);
        column.addView(top);
        if (hint != null) column.addView(text(hint, 12, DIM));

        SeekBar bar = new SeekBar(activity);
        bar.setMax(1000);
        bar.setProgress(Math.round((clamp(value, min, max) - min) / (max - min) * 1000));
        if (android.os.Build.VERSION.SDK_INT >= 21) {
            bar.setProgressTintList(ColorStateList.valueOf(ACCENT));
            bar.setThumbTintList(ColorStateList.valueOf(ACCENT));
        }
        bar.setOnSeekBarChangeListener(new SeekBar.OnSeekBarChangeListener() {
            float current = value;

            @Override
            public void onProgressChanged(SeekBar seekBar, int progress, boolean fromUser) {
                if (!fromUser) return;
                current = min + (max - min) * progress / 1000f;
                valueView.setText(String.format(Locale.ROOT, fmt, current));
                long now = SystemClock.uptimeMillis();
                if (now - lastWrite >= WRITE_INTERVAL_MS) {
                    lastWrite = now;
                    listener.on(current);
                    ShaderFxNative.reload();
                }
            }

            @Override
            public void onStartTrackingTouch(SeekBar seekBar) {
            }

            @Override
            public void onStopTrackingTouch(SeekBar seekBar) {
                listener.on(current);
                ShaderFxNative.reload();
            }
        });
        column.addView(bar);
        return column;
    }

    private TextView chip(String label, boolean selected) {
        TextView c = text(label, 14, TEXT);
        c.setPadding(dp(12), dp(6), dp(12), dp(6));
        styleChip(c, selected);
        return c;
    }

    private void styleChip(TextView c, boolean selected) {
        GradientDrawable d = new GradientDrawable();
        d.setCornerRadius(dp(14));
        d.setColor(selected ? ACCENT : CHIP);
        c.setBackground(d);
        c.setTextColor(selected ? 0xFF0B1A22 : TEXT);
    }

    private TextView note(String s) {
        TextView t = text(s, 12, DIM);
        t.setPadding(0, dp(4), 0, 0);
        return t;
    }

    private TextView text(String s, int sp, int color) {
        TextView t = new TextView(activity);
        t.setText(s);
        t.setTextSize(TypedValue.COMPLEX_UNIT_SP, sp);
        t.setTextColor(color);
        return t;
    }

    private int dp(float v) {
        return Math.round(v * activity.getResources().getDisplayMetrics().density);
    }

    // ------------------------------------------------------------------ helpers

    private static String get(Map<String, String> cfg, String key, String fallback) {
        String v = cfg.get(key);
        return v == null ? fallback : v;
    }

    private static float parse(String s, float fallback) {
        try {
            return s == null ? fallback : Float.parseFloat(s);
        } catch (NumberFormatException e) {
            return fallback;
        }
    }

    private static float clamp(float v, float min, float max) {
        return Math.max(min, Math.min(max, v));
    }

    private static float[] range(String name, float value) {
        switch (name) {
            case "SHARPEN": case "AO": case "DOF": case "FOG": case "VIBRANCE": case "CONTRAST": case "VIGNETTE":
                return new float[]{0f, 1f};
            case "GLOW": return new float[]{0f, 1.5f};
            case "AO_RADIUS": return new float[]{0f, 2f};
            case "AO_THICKNESS": return new float[]{0.05f, 1.5f};
            case "DOF_START": return new float[]{0.5f, 5f};
            case "DOF_RANGE": return new float[]{5f, 200f};
            case "FOG_START": return new float[]{0f, 150f};
            case "FOG_DENSITY": return new float[]{0f, 0.05f};
            case "BRIGHTNESS": return new float[]{0.6f, 1.5f};
            case "SATURATION": return new float[]{0f, 2f};
            case "DITHER": return new float[]{0f, 2f};
            default: return new float[]{Math.min(0f, value), Math.max(1f, Math.abs(value) * 3f)};
        }
    }

    private static String pretty(String name) {
        switch (name) {
            case "SHARPEN": return "Sharpen";
            case "GLOW": return "Glow (bloom strength)";
            case "AO": return "Ambient occlusion";
            case "AO_RADIUS": return "AO radius";
            case "AO_THICKNESS": return "AO thickness";
            case "DOF": return "Depth of field";
            case "DOF_START": return "Depth of field start";
            case "DOF_RANGE": return "Depth of field range";
            case "FOG": return "Haze";
            case "FOG_START": return "Haze start distance";
            case "FOG_DENSITY": return "Haze density";
            case "BRIGHTNESS": return "Brightness";
            case "SATURATION": return "Saturation";
            case "VIBRANCE": return "Vibrance";
            case "CONTRAST": return "Contrast";
            case "VIGNETTE": return "Vignette";
            case "DITHER": return "Debanding (dither)";
            default:
                String s = name.toLowerCase(Locale.ROOT).replace('_', ' ');
                return Character.toUpperCase(s.charAt(0)) + s.substring(1);
        }
    }
}
