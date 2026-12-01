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
import android.widget.Toast;

import java.util.ArrayList;
import java.util.Arrays;
import java.util.List;
import java.util.Locale;
import java.util.Map;

final class ShaderFxMenu {
    private static final int BG = 0xFF12161C;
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
        window.addFlags(WindowManager.LayoutParams.FLAG_NOT_TOUCH_MODAL);

        window.setFlags(WindowManager.LayoutParams.FLAG_NOT_FOCUSABLE, WindowManager.LayoutParams.FLAG_NOT_FOCUSABLE);
        dialog.show();
        window.getDecorView().setSystemUiVisibility(activity.getWindow().getDecorView().getSystemUiVisibility());
        window.clearFlags(WindowManager.LayoutParams.FLAG_NOT_FOCUSABLE);
        sDialog = dialog;
        updateStats();
    }

    private void rebuild() {
        if (dialog == null || !dialog.isShowing()) {
            show();
            return;
        }
        dialog.setContentView(buildContent());
    }


    private View buildContent() {
        LinearLayout root = new LinearLayout(activity);
        root.setOrientation(LinearLayout.VERTICAL);
        root.setPadding(dp(16), dp(12), dp(16), dp(16));

        LinearLayout header = new LinearLayout(activity);
        header.setGravity(Gravity.CENTER_VERTICAL);
        TextView title = text("BlackBox FX", 20, TEXT);
        title.setTypeface(Typeface.DEFAULT_BOLD);
        header.addView(title, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1));
        TextView close = chip("Close", false);
        close.setOnClickListener(v -> dialog.dismiss());
        header.addView(close);
        root.addView(header);
        statsView = null;

        buildGraphicsTab(root);

        ScrollView scroll = new ScrollView(activity);
        scroll.addView(root);
        return scroll;
    }

    private void buildGraphicsTab(LinearLayout root) {
        statsView = text("", 13, DIM);
        statsView.setPadding(0, dp(8), 0, 0);
        root.addView(statsView);
        Map<String, String> cfg = ShaderFxFiles.readConfig();
        String preset = cfg.containsKey("preset") ? cfg.get("preset") : ShaderFxNative.currentPreset();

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

        section(root, "Effects");
        root.addView(switchRow("Anti-aliasing (FXAA, smooths jagged edges)", !"0".equals(cfg.get("fxaa")), on -> {
            ShaderFxFiles.setConfig("fxaa", on ? "1" : "0");
            ShaderFxNative.reload();
        }));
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

        section(root, "World");
        root.addView(slider("Entity view distance (m)", null,
                45f, 90f, parse(cfg.get("world_entity_distance"), 80f), 0, false,
                v -> ShaderFxFiles.setConfig("world_entity_distance", String.valueOf(Math.round(v)))));
        root.addView(slider("Entities drawn at once", null,
                25f, 1000f, parse(cfg.get("world_mob_draw"), 300f), 0, false, v -> {
                    int n = Math.round(v);
                    ShaderFxFiles.setConfig("world_mob_draw", String.valueOf(n));
                    ShaderFxFiles.setConfig("world_player_draw", String.valueOf(Math.min(n, 200)));
                }));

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
        root.addView(switchRow("HD textures", !"0".equals(cfg.get("texture_replace")), on -> {
            ShaderFxFiles.setConfig("texture_replace", on ? "1" : "0");
            askRestartIfPending();
        }));
        root.addView(switchRow("Dump game textures", "1".equals(cfg.get("texture_dump")),
                on -> ShaderFxFiles.setConfig("texture_dump", on ? "1" : "0")));

        section(root, "HD texture pack");
        TextView hdStatus = note("Checking...");
        root.addView(hdStatus);
        LinearLayout hdButtons = new LinearLayout(activity);
        root.addView(hdButtons);
        new Thread(() -> {
            String pack = ShaderFxHdPack.devicePack();
            handler.post(() -> fillHdPack(hdStatus, hdButtons, pack));
        }, "ShaderFxHdCheck").start();

        root.addView(note("3-finger tap or F9: open/close this menu · 4-finger tap or F10: effects on/off\n"
                + "Files: Download/ShaderFx"));
    }


    // "Restart game to apply" pop-up, shown only while the change hasn't been applied yet.
    private void askRestartIfPending() {
        if (!ShaderFxHdPack.restartPending()) return;
        android.app.AlertDialog d = new android.app.AlertDialog.Builder(activity,
                android.R.style.Theme_Material_Dialog_Alert)
                .setTitle("Restart game to apply textures")
                .setMessage("The HD texture change takes effect when the game restarts.")
                .setPositiveButton("Restart now", (x, w) -> {
                    if (!ShaderFxHdPack.requestRestart(activity))
                        Toast.makeText(activity, "Close and reopen the game to apply.", Toast.LENGTH_LONG).show();
                })
                .setNegativeButton("Later", null)
                .create();
        d.show();
    }

    // HD texture pack: offline install from the parts the player downloaded into Download/.
    private void fillHdPack(TextView status, LinearLayout buttons, String pack) {
        buttons.removeAllViews();
        int installed = ShaderFxHdPack.installedCount();
        StringBuilder sb = new StringBuilder(installed > 0 ? installed + " HD textures installed." : "Not installed.");
        if (ShaderFxHdPack.restartPending()) sb.append(" Restart the game to apply.");
        ShaderFxHdPack.Found found = null;
        if (pack == null || "none".equals(pack)) {
            sb.append("\nThis device's graphics can't use the HD pack.");
        } else {
            found = ShaderFxHdPack.findParts(pack);
            sb.append("\nThis device needs the ").append(pack).append(" pack.");
            if (found.complete()) {
                sb.append("\nIn Download: all ").append(found.total).append(" parts (")
                        .append(ShaderFxHdPack.gb(found.bytes())).append(").");
            } else if (!found.parts.isEmpty()) {
                sb.append("\nIn Download: ").append(found.parts.size()).append(" of ").append(found.total)
                        .append(" parts - download the rest.");
            } else if (installed == 0) {
                sb.append("\nDownload every BlackBoxFX-HD-").append(pack).append("-part file into Download.");
            }
            if (ShaderFxHdPack.otherPackPresent(pack)) sb.append("\nThe other pack in Download won't work here.");
        }
        status.setText(sb);
        if (ShaderFxHdPack.busy) return;
        final ShaderFxHdPack.Found f = found;
        if (f != null && f.complete()) {
            TextView install = chip("Install HD textures", false);
            install.setOnClickListener(v -> {
                buttons.removeAllViews();
                ShaderFxHdPack.install(f, (msg, finished, ok) -> handler.post(() -> {
                    status.setText(msg);
                    if (!finished) return;
                    buttons.removeAllViews();
                    if (!ok) return;
                    askRestartIfPending();
                    TextView del = chip("Delete downloaded parts (" + ShaderFxHdPack.gb(f.bytes()) + ")", false);
                    del.setOnClickListener(x -> {
                        long freed = ShaderFxHdPack.deleteParts(f);
                        status.setText(msg + "\nDeleted the downloaded parts, " + ShaderFxHdPack.gb(freed) + " freed.");
                        buttons.removeAllViews();
                    });
                    buttons.addView(del);
                }));
            });
            buttons.addView(install);
        }
        if (installed > 0) {
            TextView remove = chip("Remove HD textures", false);
            remove.setOnClickListener(v -> {
                if (!"Tap again to remove".equals(remove.getText().toString())) {
                    remove.setText("Tap again to remove");
                    return;
                }
                long freed = ShaderFxHdPack.removeInstalled();
                status.setText("HD textures removed, " + ShaderFxHdPack.gb(freed) + " freed.");
                buttons.removeAllViews();
                askRestartIfPending();
            });
            LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(
                    ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
            lp.leftMargin = dp(8);
            buttons.addView(remove, lp);
        }
    }

    private void updateStats() {
        if (dialog == null || !dialog.isShowing()) return;
        handler.postDelayed(this::updateStats, 1000);
        if (statsView == null) return;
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
    }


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
        if (label != null) column.addView(text(label, 15, TEXT));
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
        return slider(label, hint, min, max, value, decimals, true, listener);
    }

    private View slider(String label, String hint, float min, float max, float value, int decimals,
                        boolean reload, FloatListener listener) {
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
                    if (reload) ShaderFxNative.reload();
                }
            }

            @Override
            public void onStartTrackingTouch(SeekBar seekBar) {
            }

            @Override
            public void onStopTrackingTouch(SeekBar seekBar) {
                listener.on(current);
                if (reload) ShaderFxNative.reload();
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
