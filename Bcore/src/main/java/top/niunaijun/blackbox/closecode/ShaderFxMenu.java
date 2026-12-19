package top.niunaijun.blackbox.closecode;

import android.app.Activity;
import android.app.Dialog;
import android.content.res.ColorStateList;
import android.graphics.Bitmap;
import android.graphics.BitmapFactory;
import android.graphics.Typeface;
import android.graphics.drawable.GradientDrawable;
import android.os.Handler;
import android.os.Looper;
import android.os.SystemClock;
import android.text.Editable;
import android.text.TextWatcher;
import android.util.DisplayMetrics;
import android.util.LruCache;
import android.util.TypedValue;
import android.view.Gravity;
import android.view.View;
import android.view.ViewGroup;
import android.view.Window;
import android.view.WindowManager;
import android.widget.BaseAdapter;
import android.widget.EditText;
import android.widget.HorizontalScrollView;
import android.widget.ImageView;
import android.widget.LinearLayout;
import android.widget.ListView;
import android.widget.ScrollView;
import android.widget.SeekBar;
import android.widget.CheckBox;
import android.graphics.Canvas;
import android.graphics.Paint;
import android.graphics.Path;
import android.graphics.drawable.StateListDrawable;
import android.widget.TextView;
import android.widget.Toast;

import java.io.File;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.HashMap;
import java.util.List;
import java.util.Locale;
import java.util.Map;

/**
 * The BlackBox FX menu: Graphics and Addons tabs, each addon's settings page, and the effect
 * lists (which effects the nameplates / party frames show). Built in code, no layouts.
 */
final class ShaderFxMenu {
    // palette
    private static final int BG = 0xFA100F13;
    private static final int CARD = 0xFF19181C;
    private static final int TEXT = 0xFFF9EED9;
    private static final int DIM = 0xFFC5B8A6;
    private static final int ACCENT = 0xFFFFD473;
    private static final int ON_ACCENT = 0xFF241810;
    private static final int CHIP = 0xFF282428;
    private static final int DIVIDER = 0x42B99C66;
    private static final long WRITE_INTERVAL_MS = 150;

    private static final int BRASS = 0xFFAE8749, RIM = 0xFF625039;
    private static final Typeface LABEL = Typeface.create("sans-serif-condensed", Typeface.BOLD);
    private static final Typeface TITLE = Typeface.create("serif", Typeface.BOLD);

    // pages
    private static final int GRAPHICS = 0, ADDONS = 1, PLATES = 2, METER = 3, PARTY = 4, EFFECTS = 5, TIMER = 6;

    private static Dialog sDialog;
    private static int sPage = GRAPHICS;
    private static int sEffectsBack = PLATES;      // the settings page the effect list was opened from
    private static boolean sTuningOpen;

    private final Activity activity;
    private final Handler handler = new Handler(Looper.getMainLooper());
    private Dialog dialog;
    private TextView statsView, particleStatus;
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
        bg.setCornerRadius(dp(6));
        bg.setStroke(dp(2), BRASS);
        window.setBackgroundDrawable(bg);
        DisplayMetrics dm = activity.getResources().getDisplayMetrics();
        WindowManager.LayoutParams lp = window.getAttributes();
        lp.gravity = Gravity.END | Gravity.CENTER_VERTICAL;
        lp.width = Math.min(dm.widthPixels - dp(24), (int) Math.max(dp(358), dm.widthPixels * 0.36f));
        lp.height = (int) (dm.heightPixels * 0.94f);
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

    private void go(int page) {
        sPage = page;
        rebuild();
    }

    private void rebuild() {
        if (dialog == null || !dialog.isShowing()) {
            show();
            return;
        }
        dialog.setContentView(buildContent());
    }

    // ---- frame: header + page ---------------------------------------------------------------------
    private View buildContent() {
        statsView = particleStatus = null;
        LinearLayout frame = new LinearLayout(activity);
        frame.setOrientation(LinearLayout.VERTICAL);
        frame.setPadding(dp(9), dp(8), dp(9), dp(8));

        LinearLayout header = new LinearLayout(activity);
        header.setGravity(Gravity.CENTER_VERTICAL);
        header.setPadding(dp(9), dp(3), dp(3), dp(3));
        header.setBackground(bevel(0xFF51332A, 0xFF22181B, BRASS));
        boolean sub = sPage >= PLATES;
        if (sub) {
            TextView back = text("‹", 26, TEXT);
            back.setTextColor(ACCENT);
            back.setMinWidth(dp(38));
            back.setContentDescription("Back");
            back.setPadding(0, 0, dp(10), dp(2));
            back.setOnClickListener(v -> {
                if (sPage == TIMER && sTimerEdit != NOT_EDITING) {  // the timer form: back to the list
                    sTimerEdit = NOT_EDITING;
                    rebuild();
                } else {
                    go(sPage == EFFECTS ? sEffectsBack : ADDONS);
                }
            });
            header.addView(back);
        }
        TextView title = text(sub ? pageTitle(sPage) : "BlackBox FX", sub ? 17 : 20, ACCENT);
        title.setTypeface(TITLE);
        title.setShadowLayer(dp(2), 0, dp(2), 0xFF000000);
        header.addView(title, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1));
        if (sPage == GRAPHICS) {
            statsView = text("", 13, 0xFF9AD677);
            statsView.setTypeface(LABEL);
            statsView.setPadding(dp(4),0,dp(10),0);
            header.addView(statsView);
        }
        TextView close = text("\u00d7", 23, TEXT);
        close.setGravity(Gravity.CENTER);
        close.setContentDescription("Close BlackBox FX");
        close.setBackground(control(true));
        close.setOnClickListener(v -> dialog.dismiss());
        header.addView(close, new LinearLayout.LayoutParams(dp(38), dp(38)));
        frame.addView(header);

        if (!sub) frame.addView(tabs(), matchWrap(dp(5), 0));

        if (sPage == EFFECTS) {  // the list scrolls itself
            buildEffectsPage(frame);
            return frame;
        }
        LinearLayout body = new LinearLayout(activity);
        body.setOrientation(LinearLayout.VERTICAL);
        body.setPadding(0, 0, 0, dp(8));
        switch (sPage) {
            case ADDONS: buildAddonsPage(body); break;
            case PLATES: buildPlatesPage(body); break;
            case METER: buildMeterPage(body); break;
            case PARTY: buildPartyPage(body); break;
            case TIMER: buildTimerPage(body); break;
            default: buildGraphicsPage(body); break;
        }
        ScrollView scroll = new ScrollView(activity);
        scroll.setVerticalScrollBarEnabled(false);
        scroll.addView(body);
        frame.addView(scroll, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, 0, 1));
        return frame;
    }

    private static String pageTitle(int page) {
        switch (page) {
            case PLATES: return "Nameplates";
            case METER: return "Damage meter";
            case PARTY: return "Party frames";
            case TIMER: return "Timers";
            case EFFECTS: return sEffectsBack == PARTY ? "Party frame effects" : "Nameplate effects";
            default: return "";
        }
    }

    // segmented control: Graphics | Addons
    private View tabs() {
        LinearLayout bar = new LinearLayout(activity);
        bar.setPadding(dp(3), dp(3), dp(3), dp(3));
        bar.setBackground(bevel(0xFF100F11, 0xFF211E20, RIM));
        String[] names = {"Graphics", "Addons"};
        for (int i = 0; i < names.length; i++) {
            final int page = i;
            TextView t = text(names[i], 14, sPage == i ? ACCENT : DIM);
            t.setGravity(Gravity.CENTER);
            t.setTypeface(LABEL);
            t.setSelected(sPage == i);
            t.setMinHeight(dp(38));
            t.setBackground(control(sPage == i));
            t.setOnClickListener(v -> { if (sPage != page) go(page); });
            bar.addView(t, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1));
        }
        return bar;
    }

    // ---- Graphics ---------------------------------------------------------------------------------
    private void buildGraphicsPage(LinearLayout root) {
        updateFpsLabel();
        Map<String, String> cfg = ShaderFxFiles.readConfig();
        String preset = cfg.containsKey("preset") ? cfg.get("preset") : ShaderFxNative.currentPreset();

        LinearLayout fx = card(root, "Effects");
        toggle(fx, "Effects", null, ShaderFxNative.isEnabled(), on -> {
            ShaderFxFiles.setConfig("enabled", on ? "1" : "0");
            ShaderFxNative.reloadSettings();
        });
        List<String> presets = new ArrayList<>(Arrays.asList(ShaderFxNative.presets().split("\n")));
        presets.remove("");
        choice(fx, "Preset", presets, preset, name -> {
            ShaderFxFiles.setConfig("preset", name);
            ShaderFxNative.reloadSettings();
            rebuild();
        });
        choice(fx, "Frame rate", Arrays.asList("30", "45", "60", "90", "120"), get(cfg, "target_fps", "60"), v -> {
            ShaderFxFiles.setConfig("target_fps", v);
            ShaderFxNative.reloadSettings();
        });

        LinearLayout particles = card(root, "Particles");
        boolean active = "1".equals(cfg.get("particle_fx"));
        toggle(particles, "Enhanced particles", "Glow and softer edges for supported spell and gear effects",
                active, on -> { setLive("particle_fx", on); rebuild(); });
        if (active) {
            particleStatus = note(particles, "Checking for particle draws...");
            button(particles, "Highlight affected particles in pink for 5 seconds", v -> {
                if (!ShaderFxNative.isEnabled() || parse(ShaderFxFiles.readConfig().get("particle_strength"),80) <= 0) {
                    Toast.makeText(activity, "Enable Effects and raise intensity above zero", Toast.LENGTH_SHORT).show();
                    return;
                }
                ShaderFxNative.previewParticles();
                dialog.dismiss();
            });
            slider(particles, "Intensity", 0, 100, parse(cfg.get("particle_strength"), 80), 0, "%", true,
                    v -> ShaderFxFiles.setConfig("particle_strength", Integer.toString(Math.round(v))));
            toggle(particles, "Shimmer", "Animate the glow within each sprite",
                    !"0".equals(cfg.get("particle_flow")), on -> setLive("particle_flow", on));
        }

        LinearLayout img = card(root, "Image");
        boolean enhanced = "enhanced".equals(preset);
        if (enhanced) note(img, "SMAA smooths edges while preserving fine details. Choose FXAA for a lighter effect.");
        toggle(img, "Smooth edges", enhanced ? "Uses the method selected below" : "FXAA", !"0".equals(cfg.get("fxaa")), on -> {
            ShaderFxFiles.setConfig("fxaa", on ? "1" : "0");
            ShaderFxNative.reloadSettings();
        });
        if (enhanced) {
            choice(img, "Edge smoothing method", Arrays.asList("SMAA", "FXAA"),
                    "0".equals(cfg.get("enhanced_smaa")) ? "FXAA" : "SMAA",
                    v -> setLive("enhanced_smaa", "SMAA".equals(v)));
        }
        boolean bloom = "1".equals(cfg.get("bloom"));
        toggle(img, "Bloom", null, bloom, on -> {
            ShaderFxFiles.setConfig("bloom", on ? "1" : "0");
            ShaderFxNative.reloadSettings();
            rebuild();  // shows / hides its threshold
        });
        if (bloom) {
            slider(img, "Bloom threshold", 0.3f, 1.0f, parse(cfg.get("bloom_threshold"), 0.72f), 2, "", true,
                    v -> ShaderFxFiles.setConfig("bloom_threshold", ShaderFxFiles.formatFloat(v)));
        }
        toggle(img, "Depth effects", enhanced ? "Contact shadows and haze" : "Shadows, depth of field, haze", "1".equals(cfg.get("depth_effects")), on -> {
            ShaderFxFiles.setConfig("depth_effects", on ? "1" : "0");
            ShaderFxNative.reloadSettings();
        });
        toggle(img, "Zone fog correction", "Same fog on rocks, cliffs and ground in bright zones. Requires Depth effects and HUD exclusion.",
                !"0".equals(cfg.get("zone_fog_fix")), on -> {
            ShaderFxFiles.setConfig("zone_fog_fix", on ? "1" : "0");
            ShaderFxNative.reloadSettings();
        });
        List<String> luts = new ArrayList<>();
        luts.add("none");
        luts.addAll(ShaderFxFiles.luts());
        String lut = get(cfg, "lut", "");
        choice(img, "Colour grading", luts, lut.isEmpty() ? "none" : lut, name -> {
            ShaderFxFiles.setConfig("lut", "none".equals(name) ? "" : name);
            ShaderFxNative.reloadSettings();
            rebuild();
        });
        if (!lut.isEmpty()) {
            slider(img, "Grading strength", 0f, 1f, parse(cfg.get("lut_strength"), 0.6f), 2, "", true,
                    v -> ShaderFxFiles.setConfig("lut_strength", ShaderFxFiles.formatFloat(v)));
        }

        LinearLayout world = card(root, "World");
        slider(world, "View distance", 45f, 90f, parse(cfg.get("world_entity_distance"), 80f), 0, " m", false,
                v -> ShaderFxFiles.setConfig("world_entity_distance", String.valueOf(Math.round(v))));
        slider(world, "Characters on screen", 25f, 1000f, parse(cfg.get("world_mob_draw"), 300f), 0, "", false, v -> {
            int n = Math.round(v);
            ShaderFxFiles.setConfig("world_mob_draw", String.valueOf(n));
            ShaderFxFiles.setConfig("world_player_draw", String.valueOf(Math.min(n, 200)));
        });

        // preset fine tuning, folded away
        LinearLayout tune = card(root, null);
        LinearLayout head = row(tune);
        TextView th = text("Fine tuning · " + preset, 15, TEXT);
        head.addView(th, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1));
        head.addView(text(sTuningOpen ? "▾" : "▸", 16, DIM));
        head.setOnClickListener(v -> { sTuningOpen = !sTuningOpen; rebuild(); });
        if (sTuningOpen) {
            List<ShaderFxFiles.Param> params = ShaderFxFiles.readParams(preset);
            for (ShaderFxFiles.Param p : params) {
                float[] range = range(p.name, p.value);
                slider(tune, pretty(p.name), range[0], range[1], p.value, "FOG_DENSITY".equals(p.name) ? 3 : 2, "",
                        false, v -> {
                            ShaderFxFiles.setParam(preset, p.name, v);
                            ShaderFxNative.reload();
                        });
            }
            button(tune, "Reset " + (enhanced ? "Enhanced" : preset), v -> {
                ShaderFxNative.resetPreset(preset);
                rebuild();
            });
        }

        LinearLayout rs = card(root, "After a restart");
        choice(rs, "Anti-aliasing (MSAA)", Arrays.asList("0", "2", "4"), get(cfg, "msaa", "4"),
                v -> ShaderFxFiles.setConfig("msaa", v));
        choice(rs, "Texture filtering", Arrays.asList("0", "4", "8", "16"), get(cfg, "anisotropy", "16"),
                v -> ShaderFxFiles.setConfig("anisotropy", v));
        toggle(rs, "32-bit colour", null, !"16".equals(cfg.get("color_depth")),
                on -> ShaderFxFiles.setConfig("color_depth", on ? "32" : "16"));
        toggle(rs, "HD textures", null, !"0".equals(cfg.get("texture_replace")), on -> {
            ShaderFxFiles.setConfig("texture_replace", on ? "1" : "0");
            askRestartIfPending();
        });

        LinearLayout hd = card(root, "HD texture pack");
        TextView hdStatus = note(hd, "Checking...");
        LinearLayout hdButtons = new LinearLayout(activity);
        hd.addView(hdButtons, matchWrap(dp(6), dp(2)));
        new Thread(() -> {
            String pack = ShaderFxHdPack.devicePack();
            handler.post(() -> fillHdPack(hdStatus, hdButtons, pack));
        }, "ShaderFxHdCheck").start();

        TextView foot = text("F9 / 3-finger tap: menu   ·   F10 / 4-finger tap: effects on/off", 11, DIM);
        foot.setGravity(Gravity.CENTER);
        root.addView(foot, matchWrap(dp(14), 0));
    }

    // ---- Addons -----------------------------------------------------------------------------------
    private void buildAddonsPage(LinearLayout root) {
        Map<String, String> cfg = ShaderFxFiles.readConfig();
        LinearLayout list = card(root, "Addon settings");
        addonRow(list, "Nameplates", "Health bars, names and effects over enemies and players",
                "addon_nameplates", cfg, PLATES);
        addonRow(list, "Damage meter", "Damage and DPS of you and the players around you", "addon_meter", cfg, METER);
        addonRow(list, "Party frames", "Your party's health, HoTs and debuffs, for healing", "addon_party", cfg, PARTY);
        addonRow(list, "Timers", "Your own countdowns: tap to start, pause and reset", "addon_timer", cfg, TIMER, false);
    }

    // "Size  1.00x": this addon's own size; the old shared size is where it starts
    private void sizeSlider(LinearLayout card, String key, Map<String, String> cfg) {
        float start = parse(cfg.get(key), parse(cfg.get("addon_ui_scale"), 1f));
        slider(card, "Size", 0.5f, 2.5f, start, 2, "x", false,
                v -> ShaderFxFiles.setConfig(key, ShaderFxFiles.formatFloat(v)));
    }

    private void addonRow(LinearLayout list, String name, String desc, String key, Map<String, String> cfg, int page) {
        addonRow(list, name, desc, key, cfg, page, true);
    }

    private void addonRow(LinearLayout list, String name, String desc, String key, Map<String, String> cfg, int page,
                          boolean defaultOn) {
        LinearLayout r = row(list);
        LinearLayout texts = new LinearLayout(activity);
        texts.setOrientation(LinearLayout.VERTICAL);
        TextView n = text(name, 16, TEXT);
        n.setTypeface(LABEL);
        n.setTextColor(ACCENT);
        texts.addView(n);
        texts.addView(text(desc, 12, DIM));
        r.addView(texts, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1));
        TextView gear = text("⚙", 20, DIM);
        gear.setGravity(Gravity.CENTER);
        gear.setBackground(control(false));
        gear.setTextColor(ACCENT);
        gear.setContentDescription(name + " settings");
        texts.setOnClickListener(v -> go(page));
        gear.setOnClickListener(v -> go(page));
        LinearLayout.LayoutParams glp = new LinearLayout.LayoutParams(dp(40), dp(36));
        glp.leftMargin = dp(10);
        glp.rightMargin = dp(8);
        r.addView(gear, glp);
        r.addView(switchView(defaultOn ? !"0".equals(cfg.get(key)) : "1".equals(cfg.get(key)), on -> {
            ShaderFxFiles.setConfig(key, on ? "1" : "0");
            ShaderFxNative.reloadSettings();
        }));
        r.setPadding(0, dp(12), 0, dp(12));
    }

    private void buildPlatesPage(LinearLayout root) {
        Map<String, String> cfg = ShaderFxFiles.readConfig();
        LinearLayout c = card(root, "Show");
        toggle(c, "Other players", null, !"0".equals(cfg.get("addon_plates_players")), on -> setLive("addon_plates_players", on));
        toggle(c, "Friendly NPCs", null, "1".equals(cfg.get("addon_plates_npcs")), on -> setLive("addon_plates_npcs", on));
        toggle(c, "Hide the game's own names", null, !"0".equals(cfg.get("addon_hide_names")),
                on -> setLive("addon_hide_names", on));
        slider(c, "Distance", 10f, 90f, parse(cfg.get("addon_plate_distance"), 40f), 0, " m", false,
                v -> ShaderFxFiles.setConfig("addon_plate_distance", String.valueOf(Math.round(v))));
        sizeSlider(c, "addon_plates_scale", cfg);
        LinearLayout ag = card(root, "Aggro");
        toggle(ag, "Colour enemies by aggro", "Red: it's on you. Yellow: you're about to pull it. Blue: it's on someone else",
                !"0".equals(cfg.get("addon_aggro_plates")), on -> {
                    if (on) ShaderFxFiles.setConfig("addon_aggro", "1");
                    setLive("addon_aggro_plates", on);
                });
        toggle(ag, "Early warnings", "Yellow is worked out from damage; red and blue are always exact",
                !"0".equals(cfg.get("addon_aggro_warn")), on -> setLive("addon_aggro_warn", on));
        toggle(ag, "I'm the tank", "Blue: you hold it. Yellow: slipping. Red: someone else has it",
                "1".equals(cfg.get("addon_aggro_tank")), on -> setLive("addon_aggro_tank", on));
        LinearLayout e = card(root, "Effects");
        toggle(e, "Only my spells on players", "Hide other players' buffs and HoTs", "1".equals(cfg.get("addon_plates_mine")),
                on -> setLive("addon_plates_mine", on));
        toggle(e, "Only my spells on enemies", "Hide other players' DoTs and debuffs",
                "1".equals(cfg.get("addon_plates_mine_enemies")), on -> setLive("addon_plates_mine_enemies", on));
        effectsLink(e, "plates", PLATES);
    }

    private void buildMeterPage(LinearLayout root) {
        Map<String, String> cfg = ShaderFxFiles.readConfig();
        LinearLayout m = card(root, "Track");
        choice(m, "Show", Arrays.asList("Damage", "Healing"), "healing".equals(cfg.get("addon_meter_mode")) ? "Healing" : "Damage",
                v -> {
                    ShaderFxFiles.setConfig("addon_meter_mode", "Healing".equals(v) ? "healing" : "damage");
                    ShaderFxNative.reloadSettings();
                });
        sizeSlider(m, "addon_meter_scale", cfg);
        LinearLayout c = card(root, null);
        button(c, "Reset the meter", v -> {
            ShaderFxNative.addonMeterReset();
            Toast.makeText(activity, "Damage meter reset", Toast.LENGTH_SHORT).show();
        });
        button(c, "Move it back to the start position", v -> {
            ShaderFxFiles.setConfig("addon_meter_x", "0.02");
            ShaderFxFiles.setConfig("addon_meter_y", "0.3");
        });
        note(c, "Drag the meter to move it. Tap its title bar to switch between this fight and overall.");
    }

    private void buildPartyPage(LinearLayout root) {
        Map<String, String> cfg = ShaderFxFiles.readConfig();
        LinearLayout c = card(root, "Show");
        toggle(c, "My frame when not in a party", null, !"0".equals(cfg.get("addon_party_solo")),
                on -> setLive("addon_party_solo", on));
        sizeSlider(c, "addon_party_scale", cfg);
        button(c, "Move them back to the start position", v -> {
            ShaderFxFiles.setConfig("addon_party_x", "0.22");
            ShaderFxFiles.setConfig("addon_party_y", "0.56");
        });
        note(c, "Tap a frame to select that party member. Drag the small Party tab to move the frames.");
        toggle(c, "Hide the game's party list", null, "1".equals(cfg.get("addon_hide_game_party")),
                on -> setLive("addon_hide_game_party", on));
        LinearLayout raid = card(root, "Raid mode");
        toggle(raid, "Raid mode", "Everyone near you in a grid, closest first", "1".equals(cfg.get("addon_raid")),
                on -> setLive("addon_raid", on));
        slider(raid, "Raid range", 20f, 150f, parse(cfg.get("addon_raid_range"), 60f), 0, " m", true,
                v -> ShaderFxFiles.setConfig("addon_raid_range", String.valueOf(Math.round(v))));
        sizeSlider(raid, "addon_raid_scale", cfg);
        toggle(raid, "Show effects", "Up to 3 per player, harmful first", !"0".equals(cfg.get("addon_raid_effects")),
                on -> setLive("addon_raid_effects", on));
        toggle(raid, "Only my spells", "Same as for the party frames", "1".equals(cfg.get("addon_party_mine")),
                on -> setLive("addon_party_mine", on));
        LinearLayout ag = card(root, "Aggro");
        toggle(ag, "Show who has aggro", "A blinking red box over every player a monster is attacking",
                "1".equals(cfg.get("addon_aggro_party")), on -> {
                    if (on) ShaderFxFiles.setConfig("addon_aggro", "1");
                    setLive("addon_aggro_party", on);
                });
        toggle(ag, "Monster count", "How many are on that player, when more than one",
                !"0".equals(cfg.get("addon_aggro_count")), on -> setLive("addon_aggro_count", on));
        LinearLayout e = card(root, "Effects");
        toggle(e, "Only my spells", "Hide effects other players put on", "1".equals(cfg.get("addon_party_mine")),
                on -> setLive("addon_party_mine", on));
        effectsLink(e, "party", PARTY);
    }

    // ---- Timers ------------------------------------------------------------------------------------
    // The list (tap one to change it, + to add), then the panel's settings. Adding / changing opens a
    // form in place of the list: name, time with big steppers and quick picks, colour, repeat.
    private static final int NOT_EDITING = -2;
    private static int sTimerEdit = NOT_EDITING;  // -1 a new one, else the timer being changed

    private void buildTimerPage(LinearLayout root) {
        if (sTimerEdit != NOT_EDITING) {
            buildTimerForm(root);
            return;
        }
        Map<String, String> cfg = ShaderFxFiles.readConfig();
        List<ShaderFxTimers.Timer> timers = ShaderFxTimers.all();
        LinearLayout list = card(root, "Your timers");
        for (int i = 0; i < timers.size(); i++) {
            ShaderFxTimers.Timer t = timers.get(i);
            final int index = i;
            LinearLayout r = row(list);
            // on the panel or not: a big box, and the whole left end of the row is the button
            r.setPadding(0, 0, 0, 0);
            LinearLayout zone = new LinearLayout(activity);
            zone.setGravity(Gravity.CENTER);
            TextView box = text("", 22, ON_ACCENT);
            box.setGravity(Gravity.CENTER);
            box.setTypeface(Typeface.DEFAULT_BOLD);
            final boolean[] on = {t.shown};
            Runnable paint = () -> {
                GradientDrawable d = new GradientDrawable();
                d.setCornerRadius(dp(8));
                d.setColor(on[0] ? ACCENT : 0x00000000);
                d.setStroke(dp(2.5f), on[0] ? ACCENT : DIM);
                box.setBackground(d);
                box.setText(on[0] ? "✓" : "");
            };
            paint.run();
            zone.addView(box, new LinearLayout.LayoutParams(dp(34), dp(34)));
            zone.setOnClickListener(v -> {
                on[0] = !on[0];
                paint.run();
                ShaderFxTimers.setShown(index, on[0]);
            });
            r.addView(zone, new LinearLayout.LayoutParams(dp(64), dp(64)));
            View dot = new View(activity);
            dot.setBackground(rounded(t.color, 6));
            LinearLayout.LayoutParams dlp = new LinearLayout.LayoutParams(dp(12), dp(12));
            dlp.rightMargin = dp(12);
            r.addView(dot, dlp);
            LinearLayout texts = new LinearLayout(activity);
            texts.setOrientation(LinearLayout.VERTICAL);
            texts.addView(text(t.name, 15, TEXT));
            texts.addView(text(ShaderFxTimers.clock(t.seconds * 1000L, false) + (t.repeat ? "  ·  repeats" : ""), 12, DIM));
            r.addView(texts, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1));
            if (i > 0) {  // move up in the list
                TextView up = text("▲", 14, DIM);
                up.setPadding(dp(12), dp(6), dp(12), dp(6));
                up.setOnClickListener(v -> {
                    ShaderFxTimers.move(index, -1);
                    rebuild();
                });
                r.addView(up);
            }
            TextView edit = text("Edit", 14, ACCENT);
            edit.setPadding(dp(10), dp(6), dp(4), dp(6));
            r.addView(edit);
            r.setOnClickListener(v -> {
                sTimerEdit = index;
                rebuild();
            });
            edit.setOnClickListener(v -> {
                sTimerEdit = index;
                rebuild();
            });
        }
        if (timers.isEmpty()) note(list, "No timers yet.");
        button(list, "+  Add a timer", v -> {
            sTimerEdit = -1;
            rebuild();
        });

        LinearLayout c = card(root, "Panel");
        note(c, "Tap Next to cycle through pages. Pause and reset affect only the current page.");
        sizeSlider(c, "addon_timer_scale", cfg);
        button(c, "Move it back to the start position", v -> {
            ShaderFxFiles.setConfig("addon_timer_x", "0.7");
            ShaderFxFiles.setConfig("addon_timer_y", "0.2");
        });
    }

    private void buildTimerForm(LinearLayout root) {
        List<ShaderFxTimers.Timer> timers = ShaderFxTimers.all();
        boolean isNew = sTimerEdit < 0 || sTimerEdit >= timers.size();
        ShaderFxTimers.Timer t = isNew ? null : timers.get(sTimerEdit);
        final int[] secs = {t != null ? t.seconds : 300};
        final int[] color = {t != null ? t.color : ShaderFxTimers.COLORS[timers.size() % ShaderFxTimers.COLORS.length]};
        final boolean[] repeat = {t != null && t.repeat};

        LinearLayout c = card(root, isNew ? "New timer" : "Change timer");
        LinearLayout nr = row(c);
        nr.setOrientation(LinearLayout.VERTICAL);
        nr.setGravity(Gravity.START);
        nr.addView(text("Name", 15, TEXT));
        EditText name = new EditText(activity);
        name.setSingleLine(true);
        name.setText(t != null ? t.name : "Timer " + (timers.size() + 1));
        name.setSelectAllOnFocus(true);
        name.setTextColor(TEXT);
        name.setHintTextColor(DIM);
        name.setTextSize(TypedValue.COMPLEX_UNIT_SP, 16);
        name.setBackground(rounded(CHIP, 10));
        name.setPadding(dp(12), dp(10), dp(12), dp(10));
        nr.addView(name, matchWrap(dp(8), 0));

        // time: hours / minutes / seconds, each with big up and down buttons
        LinearLayout tr = row(c);
        tr.setOrientation(LinearLayout.VERTICAL);
        tr.setGravity(Gravity.START);
        tr.addView(text("Time", 15, TEXT));
        LinearLayout steppers = new LinearLayout(activity);
        steppers.setGravity(Gravity.CENTER);
        TextView[] vals = new TextView[3];
        Runnable show = () -> {
            vals[0].setText(String.valueOf(secs[0] / 3600));
            vals[1].setText(String.format(Locale.ROOT, "%02d", (secs[0] / 60) % 60));
            vals[2].setText(String.format(Locale.ROOT, "%02d", secs[0] % 60));
        };
        String[] units = {"hours", "min", "sec"};
        int[] step = {3600, 60, 1};
        for (int k = 0; k < 3; k++) {
            final int unit = k;
            LinearLayout col = new LinearLayout(activity);
            col.setOrientation(LinearLayout.VERTICAL);
            col.setGravity(Gravity.CENTER_HORIZONTAL);
            TextView up = stepButton("▲");
            vals[k] = text("0", 28, TEXT);
            vals[k].setTypeface(Typeface.DEFAULT_BOLD);
            vals[k].setGravity(Gravity.CENTER);
            TextView down = stepButton("▼");
            up.setOnClickListener(v -> {
                int h = secs[0] / 3600, m = (secs[0] / 60) % 60, s = secs[0] % 60;
                if (unit == 0) h = (h + 1) % 24; else if (unit == 1) m = (m + 1) % 60; else s = (s + 5) / 5 * 5 % 60;
                secs[0] = Math.max(1, h * 3600 + m * 60 + s);
                show.run();
            });
            down.setOnClickListener(v -> {
                int h = secs[0] / 3600, m = (secs[0] / 60) % 60, s = secs[0] % 60;
                if (unit == 0) h = (h + 23) % 24; else if (unit == 1) m = (m + 59) % 60; else s = ((s + 4) / 5 * 5 + 55) % 60;
                secs[0] = Math.max(1, h * 3600 + m * 60 + s);
                show.run();
            });
            col.addView(up, new LinearLayout.LayoutParams(dp(64), dp(40)));
            col.addView(vals[k], new LinearLayout.LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT));
            col.addView(down, new LinearLayout.LayoutParams(dp(64), dp(40)));
            col.addView(text(units[k], 11, DIM));
            LinearLayout.LayoutParams clp = new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1);
            steppers.addView(col, clp);
        }
        show.run();
        tr.addView(steppers, matchWrap(dp(8), 0));
        // quick picks
        LinearLayout quick = new LinearLayout(activity);
        String[] qn = {"30s", "1m", "2m", "5m", "10m", "15m", "30m", "1h"};
        int[] qs = {30, 60, 120, 300, 600, 900, 1800, 3600};
        for (int k = 0; k < qn.length; k++) {
            final int v = qs[k];
            TextView q = chip(qn[k], false);
            q.setOnClickListener(x -> {
                secs[0] = v;
                show.run();
            });
            LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT,
                    ViewGroup.LayoutParams.WRAP_CONTENT);
            lp.rightMargin = dp(6);
            quick.addView(q, lp);
        }
        HorizontalScrollView hs = new HorizontalScrollView(activity);
        hs.setHorizontalScrollBarEnabled(false);
        hs.addView(quick);
        tr.addView(hs, matchWrap(dp(10), 0));

        // colour
        LinearLayout cr = row(c);
        cr.setOrientation(LinearLayout.VERTICAL);
        cr.setGravity(Gravity.START);
        cr.addView(text("Colour", 15, TEXT));
        LinearLayout swatches = new LinearLayout(activity);
        List<View> sw = new ArrayList<>();
        for (int col : ShaderFxTimers.COLORS) {
            View s = new View(activity);
            s.setBackground(swatch(col, col == color[0]));
            s.setOnClickListener(v -> {
                color[0] = col;
                for (int k = 0; k < sw.size(); k++) sw.get(k).setBackground(swatch(ShaderFxTimers.COLORS[k], sw.get(k) == v));
            });
            sw.add(s);
            LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(dp(36), dp(36));
            lp.rightMargin = dp(10);
            swatches.addView(s, lp);
        }
        cr.addView(swatches, matchWrap(dp(8), 0));

        toggle(c, "Repeat", null, repeat[0], on -> repeat[0] = on);

        LinearLayout b = card(root, null);
        button(b, isNew ? "Add" : "Save", v -> {
            ShaderFxTimers.put(isNew ? -1 : sTimerEdit, name.getText().toString(), secs[0], color[0], repeat[0]);
            sTimerEdit = NOT_EDITING;
            rebuild();
        });
        if (!isNew) {
            LinearLayout r = row(b);
            TextView del = text("Delete this timer", 15, 0xFFFF6B5E);
            r.addView(del, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));
            r.setOnClickListener(v -> {
                ShaderFxTimers.remove(sTimerEdit);
                sTimerEdit = NOT_EDITING;
                rebuild();
            });
        }
        LinearLayout r = row(b);
        r.addView(text("Cancel", 15, DIM));
        r.setOnClickListener(v -> {
            sTimerEdit = NOT_EDITING;
            rebuild();
        });
    }

    private TextView stepButton(String s) {
        TextView t = text(s, 18, TEXT);
        t.setGravity(Gravity.CENTER);
        t.setBackground(rounded(CHIP, 10));
        return t;
    }

    private GradientDrawable swatch(int color, boolean selected) {
        GradientDrawable d = new GradientDrawable();
        d.setColor(color);
        d.setCornerRadius(dp(18));
        if (selected) d.setStroke(dp(3), TEXT);
        return d;
    }

    private void setLive(String key, boolean on) {
        ShaderFxFiles.setConfig(key, on ? "1" : "0");
        ShaderFxNative.reloadSettings();
    }

    // "Effects shown  1225 of 1569  ›"
    private void effectsLink(LinearLayout card, String kind, int from) {
        LinearLayout r = row(card);
        List<Effect> all = catalog();
        Map<String, Boolean> choice = loadChoices(kind);
        int shown = 0;
        for (Effect ef : all) if (shown(ef, choice)) shown++;
        LinearLayout t = new LinearLayout(activity);
        t.setOrientation(LinearLayout.VERTICAL);
        t.addView(text("Effects shown", 15, TEXT));
        t.addView(text(all.isEmpty() ? "Effect list not installed" : shown + " of " + all.size(), 12, DIM));
        r.addView(t, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1));
        r.addView(text("›", 22, DIM));
        if (!all.isEmpty()) {
            r.setOnClickListener(v -> {
                sEffectsBack = from;
                sEffectKind = kind;
                go(EFFECTS);
            });
        }
    }

    // ---- effect list ------------------------------------------------------------------------------
    // Every effect in the game (Download/ShaderFx/icons/status/catalog.txt), one row per name:
    // icon, name, duration and type, and a switch. The player's choices go to addon_effects_<kind>.txt;
    // anything not chosen follows the default: off when permanent or longer than 30 minutes.
    private static String sEffectKind = "plates";
    private static String sEffectQuery = "";
    private static int sEffectFilter;  // 0 all, 1 shown, 2 hidden, 3 DoTs, 4 healing, 5 permanent

    static final class Effect {
        String name, type, desc;
        int icon, duration;  // seconds, -1 = permanent
    }

    private static List<Effect> sCatalog;

    static List<Effect> catalog() {
        if (sCatalog != null) return sCatalog;
        List<Effect> out = new ArrayList<>();
        String s = ShaderFxFiles.read(new File(ShaderFxFiles.DIR, "icons/status/catalog.txt"));
        if (s != null) {
            for (String line : s.split("\n")) {
                String[] f = line.split("\t", -1);
                if (f.length < 4 || f[0].isEmpty()) continue;
                Effect e = new Effect();
                e.name = f[0];
                e.icon = parseInt(f[1], -1);
                e.duration = parseInt(f[2], -1);
                e.type = f[3];
                e.desc = f.length > 4 ? f[4] : "";
                out.add(e);
            }
        }
        if (!out.isEmpty()) sCatalog = out;
        return out;
    }

    static boolean defaultShown(Effect e) {
        return e.duration > 0 && e.duration <= 1800;
    }

    static boolean shown(Effect e, Map<String, Boolean> choice) {
        Boolean c = choice.get(e.name);
        return c != null ? c : defaultShown(e);
    }

    private static File choiceFile(String kind) {
        return new File(ShaderFxFiles.DIR, "addon_effects_" + kind + ".txt");
    }

    static Map<String, Boolean> loadChoices(String kind) {
        Map<String, Boolean> m = new HashMap<>();
        String s = ShaderFxFiles.read(choiceFile(kind));
        if (s == null) return m;
        for (String line : s.split("\n")) {
            int tab = line.lastIndexOf('\t');
            if (tab > 0 && tab + 1 < line.length()) m.put(line.substring(0, tab), line.charAt(tab + 1) == '1');
        }
        return m;
    }

    private static void saveChoices(String kind, Map<String, Boolean> m) {
        StringBuilder b = new StringBuilder();
        for (Map.Entry<String, Boolean> e : m.entrySet()) b.append(e.getKey()).append('\t').append(e.getValue() ? '1' : '0').append('\n');
        ShaderFxFiles.write(choiceFile(kind), b.toString());
    }

    private void buildEffectsPage(LinearLayout frame) {
        final List<Effect> all = catalog();
        final Map<String, Boolean> choice = loadChoices(sEffectKind);
        final List<Effect> visible = new ArrayList<>();

        EditText search = new EditText(activity);
        search.setSingleLine(true);
        search.setHint("Search effects");
        search.setHintTextColor(DIM);
        search.setTextColor(TEXT);
        search.setTextSize(TypedValue.COMPLEX_UNIT_SP, 14);
        search.setBackground(rounded(CHIP, 10));
        search.setPadding(dp(12), dp(8), dp(12), dp(8));
        search.setText(sEffectQuery);
        frame.addView(search, matchWrap(dp(12), 0));

        LinearLayout chips = new LinearLayout(activity);
        String[] names = {"All", "Shown", "Hidden", "DoTs", "Healing", "Permanent"};
        List<TextView> chipViews = new ArrayList<>();
        final BaseAdapter[] adapterRef = new BaseAdapter[1];
        final Runnable refresh = () -> {
            visible.clear();
            String q = sEffectQuery.toLowerCase(Locale.ROOT).trim();
            for (Effect e : all) {
                if (!q.isEmpty() && !e.name.toLowerCase(Locale.ROOT).contains(q)) continue;
                boolean on = shown(e, choice);
                switch (sEffectFilter) {
                    case 1: if (!on) continue; break;
                    case 2: if (on) continue; break;
                    case 3: if (!"Dot".equals(e.type)) continue; break;
                    case 4: if (!healing(e.type)) continue; break;
                    case 5: if (e.duration > 0) continue; break;
                    default: break;
                }
                visible.add(e);
            }
            if (adapterRef[0] != null) adapterRef[0].notifyDataSetChanged();
        };
        for (int i = 0; i < names.length; i++) {
            final int f = i;
            TextView c = chip(names[i], sEffectFilter == i);
            chipViews.add(c);
            c.setOnClickListener(v -> {
                sEffectFilter = f;
                for (int k = 0; k < chipViews.size(); k++) styleChip(chipViews.get(k), k == f);
                refresh.run();
            });
            LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT,
                    ViewGroup.LayoutParams.WRAP_CONTENT);
            lp.rightMargin = dp(6);
            chips.addView(c, lp);
        }
        HorizontalScrollView cs = new HorizontalScrollView(activity);
        cs.setHorizontalScrollBarEnabled(false);
        cs.addView(chips);
        frame.addView(cs, matchWrap(dp(8), dp(6)));

        ListView list = new ListView(activity);
        list.setDivider(null);
        list.setVerticalScrollBarEnabled(false);
        BaseAdapter adapter = new BaseAdapter() {
            @Override public int getCount() { return visible.size(); }
            @Override public Object getItem(int p) { return visible.get(p); }
            @Override public long getItemId(int p) { return p; }

            @Override
            public View getView(int position, View convert, ViewGroup parent) {
                EffectRow r = convert instanceof EffectRow ? (EffectRow) convert : new EffectRow();
                r.bind(visible.get(position), choice);
                return r;
            }
        };
        adapterRef[0] = adapter;
        list.setAdapter(adapter);
        frame.addView(list, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, 0, 1));

        LinearLayout bottom = new LinearLayout(activity);
        bottom.setGravity(Gravity.CENTER_VERTICAL);
        TextView hint = text("Permanent and 30 min+ effects start off", 11, DIM);
        bottom.addView(hint, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1));
        TextView defaults = chip("Defaults", false);
        defaults.setOnClickListener(v -> {
            choice.clear();
            saveChoices(sEffectKind, choice);
            refresh.run();
        });
        bottom.addView(defaults);
        frame.addView(bottom, matchWrap(dp(8), 0));

        search.addTextChangedListener(new TextWatcher() {
            @Override public void beforeTextChanged(CharSequence s, int a, int b, int c) { }
            @Override public void onTextChanged(CharSequence s, int a, int b, int c) { }
            @Override public void afterTextChanged(Editable s) {
                sEffectQuery = s.toString();
                refresh.run();
            }
        });
        refresh.run();
    }

    private static boolean healing(String t) {
        return t != null && (t.contains("HealthRegen") || t.contains("HealthAndEnergy") || t.contains("Shield"));
    }

    // one row of the effect list
    private final class EffectRow extends LinearLayout {
        final ImageView icon = new ImageView(activity);
        final TextView name = text("", 14, TEXT), info = text("", 11, DIM);
        final CheckBox sw = new RuneCheck();
        Effect effect;
        Map<String, Boolean> choice;

        EffectRow() {
            super(activity);
            setGravity(Gravity.CENTER_VERTICAL);
            setPadding(0, dp(6), 0, dp(6));
            addView(icon, new LayoutParams(dp(30), dp(30)));
            LinearLayout t = new LinearLayout(activity);
            t.setOrientation(VERTICAL);
            t.setPadding(dp(10), 0, dp(8), 0);
            name.setSingleLine(true);
            info.setSingleLine(true);
            t.addView(name);
            t.addView(info);
            addView(t, new LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1));
            addView(sw);
            sw.setOnCheckedChangeListener((b, on) -> {
                if (effect == null || choice == null) return;
                if (on == defaultShown(effect)) choice.remove(effect.name);  // back to the default
                else choice.put(effect.name, on);
                saveChoices(sEffectKind, choice);
            });
        }

        void bind(Effect e, Map<String, Boolean> choice) {
            this.effect = null;  // no saving while the switch is set
            this.choice = choice;
            name.setText(e.name);
            info.setText(duration(e.duration) + (e.type.isEmpty() ? "" : "  ·  " + readable(e.type)));
            Bitmap b = iconBitmap(e.icon);
            icon.setImageBitmap(b);
            icon.setBackground(b == null ? rounded(CHIP, 6) : null);
            sw.setChecked(shown(e, choice));
            this.effect = e;
        }
    }

    private static final LruCache<Integer, Bitmap> ICONS = new LruCache<>(200);

    private static Bitmap iconBitmap(int id) {
        if (id < 0) return null;
        Bitmap b = ICONS.get(id);
        if (b != null) return b;
        File f = new File(ShaderFxFiles.DIR, "icons/status/" + id + ".png");
        if (!f.exists()) return null;
        b = BitmapFactory.decodeFile(f.getPath());
        if (b != null) ICONS.put(id, b);
        return b;
    }

    private static String duration(int s) {
        if (s <= 0) return "Permanent";
        if (s < 60) return s + " s";
        if (s < 3600) return (s % 60 == 0 ? String.valueOf(s / 60) : String.format(Locale.ROOT, "%.1f", s / 60f)) + " min";
        return (s % 3600 == 0 ? String.valueOf(s / 3600) : String.format(Locale.ROOT, "%.1f", s / 3600f)) + " h";
    }

    // "HealthRegen" -> "Health regen", "Dot" -> "DoT"
    private static String readable(String type) {
        if ("Dot".equals(type)) return "DoT";
        StringBuilder b = new StringBuilder();
        for (int i = 0; i < type.length(); i++) {
            char c = type.charAt(i);
            if (i > 0 && Character.isUpperCase(c) && !Character.isUpperCase(type.charAt(i - 1))) b.append(' ').append(Character.toLowerCase(c));
            else b.append(c);
        }
        return b.toString();
    }

    // ---- HD texture pack --------------------------------------------------------------------------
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
            if (found.complete()) {
                sb.append("\nAll ").append(found.total).append(" ").append(pack).append(" parts are in Download (")
                        .append(ShaderFxHdPack.gb(found.bytes())).append(").");
            } else if (!found.parts.isEmpty()) {
                sb.append("\n").append(found.parts.size()).append(" of ").append(found.total).append(" ").append(pack)
                        .append(" parts in Download.");
            } else if (installed == 0) {
                sb.append("\nPut the BlackBoxFX-HD-").append(pack).append(" parts in Download.");
            }
            if (ShaderFxHdPack.otherPackPresent(pack)) sb.append("\nThe other pack in Download won't work here.");
        }
        status.setText(sb);
        if (ShaderFxHdPack.busy) return;
        final ShaderFxHdPack.Found f = found;
        if (f != null && f.complete()) {
            TextView install = chip("Install HD textures", true);
            install.setOnClickListener(v -> {
                buttons.removeAllViews();
                ShaderFxHdPack.install(f, (msg, finished, ok) -> handler.post(() -> {
                    status.setText(msg);
                    if (!finished) return;
                    buttons.removeAllViews();
                    if (!ok) return;
                    askRestartIfPending();
                    TextView del = chip("Delete the downloaded parts (" + ShaderFxHdPack.gb(f.bytes()) + ")", false);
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
            LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT,
                    ViewGroup.LayoutParams.WRAP_CONTENT);
            lp.leftMargin = dp(8);
            buttons.addView(remove, lp);
        }
    }

    private void updateStats() {
        if (dialog == null || !dialog.isShowing()) return;
        handler.postDelayed(this::updateStats, 1000);
        updateFpsLabel();
    }

    private void updateFpsLabel() {
        if (statsView == null) return;
        String[] s = ShaderFxNative.stats().split(";");
        if (particleStatus != null && s.length >= 13) {
            String msg = !s[8].equals("0") ? s[9] + " of " + s[8] + " matched draws enhanced this frame" :
                    s[6].equals("0") && s[12].equals("0") ? "No shader matches yet" : "No supported draw in this frame";
            particleStatus.setText(msg + "\nPrograms " + s[10] + "   Layouts " + s[11] + "   Linked matches " + s[12]
                    + "\nSource candidates " + s[5] + "   Matched " + s[6] + "   Rejected " + s[7]);
            particleStatus.setTextColor(s[9].equals("0") ? ACCENT : 0xFF9AD677);
        }
        statsView.setText(String.format(Locale.ROOT, "%.0f fps", parse(s.length > 0 ? s[0] : null, 0)));
    }

    // ---- building blocks ----------------------------------------------------------------------
    private interface BoolListener { void on(boolean value); }

    private interface StringListener { void on(String value); }

    private interface FloatListener { void on(float value); }

    // a rounded card with an optional small title above it; rows go inside
    private LinearLayout card(LinearLayout root, String title) {
        if (title != null) {
            TextView t = text(title.toUpperCase(Locale.ROOT), 13, ACCENT);
            t.setTypeface(LABEL);
            t.setPadding(dp(5),0,0,0);
            t.setShadowLayer(dp(1),0,dp(1),0xFF000000);
            t.setLetterSpacing(0.08f);
            root.addView(t, matchWrap(dp(11), dp(4)));
        }
        LinearLayout c = new LinearLayout(activity);
        c.setOrientation(LinearLayout.VERTICAL);
        c.setPadding(dp(14), dp(4), dp(14), dp(6));
        c.setBackground(bevel(0xFF222127, CARD, RIM));
        root.addView(c, matchWrap(title == null ? dp(14) : 0, 0));
        return c;
    }

    // a row inside a card (with a thin line above it when it isn't the first)
    private LinearLayout row(LinearLayout card) {
        if (card.getChildCount() > 0) {
            View line = new View(activity);
            line.setBackgroundColor(DIVIDER);
            card.addView(line, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, 1));
        }
        LinearLayout r = new LinearLayout(activity);
        r.setGravity(Gravity.CENTER_VERTICAL);
        r.setPadding(0, dp(10), 0, dp(10));
        card.addView(r, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));
        return r;
    }

    private void toggle(LinearLayout card, String label, String sub, boolean checked, BoolListener l) {
        LinearLayout r = row(card);
        LinearLayout t = new LinearLayout(activity);
        t.setOrientation(LinearLayout.VERTICAL);
        t.addView(text(label, 15, TEXT));
        if (sub != null) t.addView(text(sub, 12, DIM));
        r.addView(t, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1));
        CheckBox check = switchView(checked, l);
        check.setContentDescription(label);
        r.addView(check);
        r.setOnClickListener(v -> check.performClick());
    }

    private CheckBox switchView(boolean checked, BoolListener l) {
        CheckBox s = new RuneCheck();
        s.setChecked(checked);
        s.setOnCheckedChangeListener((b, on) -> l.on(on));
        return s;
    }

    private final class RuneCheck extends CheckBox {
        private final Paint ink = new Paint(Paint.ANTI_ALIAS_FLAG);
        private final Path tick = new Path();
        private final GradientDrawable empty = bevel(0xFF08080C, 0xFF2D2823, RIM);
        private final GradientDrawable filled = bevel(0xFF74422A, 0xFF351711, BRASS);
        RuneCheck() {
            super(ShaderFxMenu.this.activity);
            setButtonDrawable(null);
            setBackground(null);
            setPadding(0,0,0,0);
            setMinimumWidth(dp(42));
            setMinimumHeight(dp(42));
            ink.setStyle(Paint.Style.STROKE);
            ink.setStrokeCap(Paint.Cap.ROUND);
            ink.setStrokeJoin(Paint.Join.ROUND);
            ink.setStrokeWidth(dp(3));
        }
        @Override protected void onDraw(Canvas canvas) {
            int cx=getWidth()/2, cy=getHeight()/2, r=dp(12);
            GradientDrawable face = isChecked() ? filled : empty;
            face.setBounds(cx-r,cy-r,cx+r,cy+r);
            face.draw(canvas);
            if (isChecked()) {
                tick.reset();
                tick.moveTo(cx-dp(6),cy);
                tick.lineTo(cx-dp(2),cy+dp(5));
                tick.lineTo(cx+dp(7),cy-dp(6));
                ink.setColor(ACCENT);
                canvas.drawPath(tick,ink);
            }
            if (isPressed() || isFocused()) {
                ink.setColor(ACCENT);
                canvas.drawRect(cx-r,cy-r,cx+r,cy+r,ink);
            }
        }
    }

    private GradientDrawable bevel(int top, int bottom, int edge) {
        GradientDrawable d = new GradientDrawable(GradientDrawable.Orientation.TOP_BOTTOM,
                new int[]{top, bottom});
        d.setCornerRadius(dp(3));
        d.setStroke(Math.max(1,dp(1)),edge);
        return d;
    }

    private StateListDrawable control(boolean active) {
        StateListDrawable d = new StateListDrawable();
        d.addState(new int[]{android.R.attr.state_pressed}, bevel(0xFF35221B,0xFF704025,ACCENT));
        d.addState(new int[]{android.R.attr.state_focused}, bevel(CHIP,CARD,ACCENT));
        d.addState(new int[]{}, active ? bevel(0xFF87362A,0xFF431615,BRASS) : bevel(0xFF373238,0xFF1A191E,RIM));
        return d;
    }

    private void choice(LinearLayout card, String label, List<String> options, String selected, StringListener l) {
        LinearLayout r = row(card);
        r.setOrientation(LinearLayout.VERTICAL);
        r.setGravity(Gravity.START);
        r.addView(text(label, 15, TEXT));
        LinearLayout chips = new LinearLayout(activity);
        List<TextView> views = new ArrayList<>();
        for (String o : options) {
            TextView c = chip("enhanced".equals(o) ? "Enhanced" : o.endsWith(".cube") ? pretty(o.substring(0, o.length() - 5).toUpperCase(Locale.ROOT)) : o,
                    o.equals(selected));
            views.add(c);
            c.setOnClickListener(v -> {
                for (TextView other : views) styleChip(other, other == c);
                l.on(o);
            });
            LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT,
                    ViewGroup.LayoutParams.WRAP_CONTENT);
            lp.rightMargin = dp(6);
            chips.addView(c, lp);
        }
        HorizontalScrollView hs = new HorizontalScrollView(activity);
        hs.setHorizontalScrollBarEnabled(false);
        hs.addView(chips);
        r.addView(hs, matchWrap(dp(8), 0));
    }

    private void slider(LinearLayout card, String label, float min, float max, float value, int decimals, String unit,
                        boolean reload, FloatListener l) {
        LinearLayout r = row(card);
        r.setOrientation(LinearLayout.VERTICAL);
        LinearLayout top = new LinearLayout(activity);
        top.addView(text(label, 15, TEXT), new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1));
        String fmt = "%." + decimals + "f";
        TextView val = text(String.format(Locale.ROOT, fmt, value) + unit, 14, ACCENT);
        top.addView(val);
        r.addView(top, matchWrap(0, 0));
        SeekBar bar = new SeekBar(activity);
        bar.setMax(1000);
        bar.setProgress(Math.round((clamp(value, min, max) - min) / (max - min) * 1000));
        bar.setProgressTintList(ColorStateList.valueOf(ACCENT));
        bar.setThumbTintList(ColorStateList.valueOf(ACCENT));
        bar.setProgressBackgroundTintList(ColorStateList.valueOf(0x40FFFFFF));
        bar.setPadding(dp(4), dp(6), dp(4), dp(2));
        bar.setOnSeekBarChangeListener(new SeekBar.OnSeekBarChangeListener() {
            float current = value;

            @Override
            public void onProgressChanged(SeekBar s, int p, boolean fromUser) {
                if (!fromUser) return;
                current = min + (max - min) * p / 1000f;
                val.setText(String.format(Locale.ROOT, fmt, current) + unit);
                long now = SystemClock.uptimeMillis();
                if (now - lastWrite >= WRITE_INTERVAL_MS) {
                    lastWrite = now;
                    l.on(current);
                    if (reload) ShaderFxNative.reloadSettings();
                }
            }

            @Override public void onStartTrackingTouch(SeekBar s) { }

            @Override
            public void onStopTrackingTouch(SeekBar s) {
                l.on(current);
                if (reload) ShaderFxNative.reloadSettings();
            }
        });
        r.addView(bar, matchWrap(0, 0));
    }

    private void button(LinearLayout card, String label, View.OnClickListener l) {
        LinearLayout r = row(card);
        TextView b = text(label, 15, ACCENT);
        r.addView(b, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));
        r.setOnClickListener(l);
    }

    private TextView note(LinearLayout card, String s) {
        LinearLayout r = row(card);
        TextView t = text(s, 12, DIM);
        r.addView(t, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));
        return t;
    }

    private TextView chip(String label, boolean selected) {
        TextView c = text(label, 13, TEXT);
        c.setPadding(dp(12), dp(6), dp(12), dp(6));
        styleChip(c, selected);
        return c;
    }

    private void styleChip(TextView c, boolean selected) {
        c.setBackground(control(selected));
        c.setSelected(selected);
        c.setTypeface(LABEL);
        c.setTextColor(selected ? ACCENT : TEXT);
    }

    private GradientDrawable rounded(int color, float radiusDp) {
        GradientDrawable d = new GradientDrawable();
        d.setColor(color);
        d.setCornerRadius(dp(Math.min(radiusDp, 4)));
        if (color == CHIP) d.setStroke(dp(1), RIM);
        return d;
    }

    private TextView text(String s, int sp, int color) {
        TextView t = new TextView(activity);
        t.setText(s);
        t.setTypeface(Typeface.create("sans-serif-condensed", Typeface.NORMAL));
        t.setTextSize(TypedValue.COMPLEX_UNIT_SP, sp);
        t.setTextColor(color);
        return t;
    }

    private LinearLayout.LayoutParams matchWrap(int top, int bottom) {
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.WRAP_CONTENT);
        lp.topMargin = top;
        lp.bottomMargin = bottom;
        return lp;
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

    private static int parseInt(String s, int fallback) {
        try {
            return Integer.parseInt(s.trim());
        } catch (RuntimeException e) {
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
            case "GLOW": return "Glow";
            case "AO": return "Ambient occlusion";
            case "AO_RADIUS": return "AO radius";
            case "AO_THICKNESS": return "AO thickness";
            case "DOF": return "Depth of field";
            case "DOF_START": return "Depth of field start";
            case "DOF_RANGE": return "Depth of field range";
            case "FOG": return "Haze";
            case "FOG_START": return "Haze start";
            case "FOG_DENSITY": return "Haze density";
            case "BRIGHTNESS": return "Brightness";
            case "SATURATION": return "Saturation";
            case "VIBRANCE": return "Vibrance";
            case "CONTRAST": return "Contrast";
            case "VIGNETTE": return "Vignette";
            case "DITHER": return "Debanding";
            default:
                String s = name.toLowerCase(Locale.ROOT).replace('_', ' ');
                return Character.toUpperCase(s.charAt(0)) + s.substring(1);
        }
    }
}
