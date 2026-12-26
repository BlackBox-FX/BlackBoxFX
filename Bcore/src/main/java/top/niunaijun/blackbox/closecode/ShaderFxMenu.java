package top.niunaijun.blackbox.closecode;

import android.app.Activity;
import android.app.Dialog;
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
import android.graphics.ColorFilter;
import android.graphics.PixelFormat;
import android.graphics.Rect;
import android.graphics.drawable.Drawable;
import android.view.KeyEvent;
import android.view.MotionEvent;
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
 * The BlackBox FX menu, an addon-style options window: categories on the left, the chosen one's
 * settings on the right, plus the effect lists (which effects the nameplates / party frames show).
 * Built in code, no layouts. Nothing here may wait for slow disk work: settings are saved by
 * ShaderFxFiles' own thread and the HD texture folder is looked at on another.
 */
final class ShaderFxMenu {
    // palette
    // the same look as the damage meter and the party frames (ShaderFxAddons): flat dark panels, thin
    // black edges, condensed white text, shaded colour bars
    private static final int TEXT = 0xFFFFFFFF;
    private static final int DIM = 0xFFB8BCC2;
    private static final int WINDOW = 0xE63E3C42, TOOLBAR = 0xF21E1E22, PANEL = 0xF01D1D1D, BUTTON = 0xFF2E2E33;
    private static final int GRAPHICS_COLOR = 0xFF3FC7EB, ADDONS_COLOR = 0xFFFF7C0A, PERFORMANCE_COLOR = 0xFFA335EE;
    private static final int CHIP = 0xFF282428;  // rounded(): a text field
    private static final long WRITE_INTERVAL_MS = 150;

    private static final Typeface LABEL = Typeface.create("sans-serif-condensed", Typeface.BOLD);
    private static final Typeface NARROW = Typeface.create("sans-serif-condensed", Typeface.NORMAL);

    // pages
    private static final int GENERAL = 0, PARTICLES = 1, IMAGE = 2, WORLD = 3, TUNING = 4, TEXTURES = 5,
            PLATES = 6, METER = 7, PARTY = 8, TIMER = 9, COMMUNITY = 10, PERFORMANCE = 11, EFFECTS = 12;
    private static final String[] PAGES = {"General", "Particles", "Image", "World", "Fine tuning", "Textures",
            "Nameplates", "Damage meter", "Party frames", "Timers", "Community", "Performance"};

    private static Dialog sDialog;
    private static int sPage = GENERAL;
    private static int sEffectsBack = PLATES;      // the settings page the effect list was opened from
    private static float sX = -1, sY = -1;          // where the window was dragged to

    private final Activity activity;
    private final Handler handler = new Handler(Looper.getMainLooper());
    private Dialog dialog, rollHelp;
    private TextView statsView, particleStatus;
    private PerformancePage performance;             // while that page is shown
    private long lastWrite;
    private LinearLayout content;
    private ScrollView scroll;
    private final TextView[] categories = new TextView[PAGES.length];
    private int shownPage = -1;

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
        Window window = dialog.getWindow();
        DisplayMetrics dm = activity.getResources().getDisplayMetrics();
        dialog.setContentView(buildWindow());
        dialog.setCanceledOnTouchOutside(false);
        dialog.setOnDismissListener(d -> {
            if (rollHelp != null) rollHelp.dismiss();
            handler.removeCallbacksAndMessages(null);
            closePerformance();
            if (sDialog == d) sDialog = null;
        });
        // the open window has the keyboard, so F9 / F10 arrive here and not at the game
        dialog.setOnKeyListener((d, code, e) -> {
            if (code != KeyEvent.KEYCODE_F9 && code != KeyEvent.KEYCODE_F10) return false;
            if (e.getAction() == KeyEvent.ACTION_UP) {
                if (code == KeyEvent.KEYCODE_F9) {
                    d.dismiss();
                } else {
                    ShaderFxNative.toggle();
                    if (sPage == GENERAL) rebuild();
                }
            }
            return true;
        });
        window.setBackgroundDrawable(flat(WINDOW));
        WindowManager.LayoutParams lp = window.getAttributes();
        lp.gravity = Gravity.TOP | Gravity.LEFT;
        lp.width = Math.min(dm.widthPixels - dp(16), (int) Math.max(dp(540), dm.widthPixels * 0.42f));
        lp.height = Math.min(dm.heightPixels - dp(12), (int) Math.max(dp(340), dm.heightPixels * 0.80f));
        int roomX = dm.widthPixels - lp.width, roomY = dm.heightPixels - lp.height;
        lp.x = sX < 0 ? roomX - dp(8) : Math.round(sX * roomX);
        lp.y = sY < 0 ? roomY / 2 : Math.round(sY * roomY);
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

    // fills the right side again; the window, the category list and the scroll position stay
    private void rebuild() {
        if (dialog == null || !dialog.isShowing()) {
            show();
            return;
        }
        fillPage();
    }

    private static void applySettings() {
        ShaderFxFiles.later(ShaderFxNative::reloadSettings);  // once the change is in the file
    }

    // ---- window: title bar, categories, page ------------------------------------------------------
    private View buildWindow() {
        LinearLayout frame = new LinearLayout(activity);
        frame.setOrientation(LinearLayout.VERTICAL);
        int edge = Math.max(1, dp(0.7f));  // the window's black line stays visible
        frame.setPadding(edge, edge, edge, edge);

        LinearLayout bar = new LinearLayout(activity);
        bar.setGravity(Gravity.CENTER_VERTICAL);
        bar.setBackgroundColor(TOOLBAR);
        bar.setPadding(dp(9), 0, 0, 0);
        TextView title = heading("BlackBox FX", 15, TEXT);
        bar.addView(title);
        statsView = text("", 13, DIM);
        statsView.setShadowLayer(1, dp(1), dp(1), 0xFF000000);
        statsView.setPadding(dp(6), 0, 0, 0);
        bar.addView(statsView, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1));
        View close = new CloseMark();
        close.setContentDescription("Close BlackBox FX");
        close.setOnClickListener(v -> dialog.dismiss());
        bar.addView(close, new LinearLayout.LayoutParams(dp(36), ViewGroup.LayoutParams.MATCH_PARENT));
        dragWith(bar);
        frame.addView(bar, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, dp(30)));

        LinearLayout middle = new LinearLayout(activity);
        middle.setPadding(dp(5), dp(5), dp(5), dp(4));
        LinearLayout list = new LinearLayout(activity);
        list.setOrientation(LinearLayout.VERTICAL);
        for (int i = 0; i < PAGES.length; i++) {
            if (i == GENERAL || i == PLATES) {
                TextView h = heading(i == GENERAL ? "Graphics" : "Addons", 12, DIM);
                h.setPadding(dp(3), dp(i == GENERAL ? 1 : 9), 0, dp(3));
                list.addView(h);
            }
            final int page = i;
            TextView c = label(PAGES[i]);
            c.setSingleLine(true);
            c.setGravity(Gravity.CENTER_VERTICAL);
            c.setPadding(dp(10), 0, dp(4), 0);
            c.setOnClickListener(v -> {
                sTimerEdit = NOT_EDITING;
                go(page);
            });
            categories[i] = c;
            LinearLayout.LayoutParams rlp = new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, dp(30));
            rlp.bottomMargin = dp(1);
            if (i == PERFORMANCE) rlp.topMargin = dp(9);
            list.addView(c, rlp);
        }
        ScrollView side = new ScrollView(activity);
        side.addView(list);
        middle.addView(side, new LinearLayout.LayoutParams(dp(134), ViewGroup.LayoutParams.MATCH_PARENT));
        content = new LinearLayout(activity);
        content.setOrientation(LinearLayout.VERTICAL);
        LinearLayout.LayoutParams clp = new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.MATCH_PARENT, 1);
        clp.leftMargin = dp(6);
        middle.addView(content, clp);
        frame.addView(middle, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, 0, 1));

        TextView keys = text("F9 / 3-finger tap: menu   \u00b7   F10 / 4-finger tap: effects on/off", 11, DIM);
        keys.setPadding(dp(8), 0, dp(8), dp(5));
        frame.addView(keys);
        fillPage();
        return frame;
    }

    // drag the title bar to move the window
    private void dragWith(View bar) {
        bar.setOnTouchListener(new View.OnTouchListener() {
            float startX, startY;
            int fromX, fromY;

            @Override
            public boolean onTouch(View v, MotionEvent e) {
                Window w = dialog.getWindow();
                WindowManager.LayoutParams lp = w.getAttributes();
                if (e.getActionMasked() == MotionEvent.ACTION_DOWN) {
                    startX = e.getRawX();
                    startY = e.getRawY();
                    fromX = lp.x;
                    fromY = lp.y;
                } else if (e.getActionMasked() == MotionEvent.ACTION_MOVE) {
                    DisplayMetrics dm = activity.getResources().getDisplayMetrics();
                    int roomX = Math.max(1, dm.widthPixels - lp.width), roomY = Math.max(1, dm.heightPixels - lp.height);
                    lp.x = Math.round(clamp(fromX + e.getRawX() - startX, 0, roomX));
                    lp.y = Math.round(clamp(fromY + e.getRawY() - startY, 0, roomY));
                    sX = lp.x / (float) roomX;
                    sY = lp.y / (float) roomY;
                    w.setAttributes(lp);
                }
                return true;
            }
        });
    }

    private void fillPage() {
        final int y = scroll != null && shownPage == sPage ? scroll.getScrollY() : 0;
        shownPage = sPage;
        particleStatus = null;
        closePerformance();
        scroll = null;
        content.removeAllViews();
        int marked = sPage == EFFECTS ? sEffectsBack : sPage;
        for (int i = 0; i < categories.length; i++) {
            int color = colorOf(i);
            categories[i].setTypeface(i == marked ? LABEL : NARROW);
            categories[i].setBackground(new MeterRow(color, i == marked ? 1 : 0));
        }

        LinearLayout head = new LinearLayout(activity);
        head.setGravity(Gravity.CENTER_VERTICAL);
        boolean form = sPage == TIMER && sTimerEdit != NOT_EDITING;
        if (sPage == EFFECTS || form) {
            TextView back = button("\u2039 Back");
            back.setOnClickListener(v -> {
                if (sPage == EFFECTS) {
                    go(sEffectsBack);
                } else {
                    sTimerEdit = NOT_EDITING;
                    rebuild();
                }
            });
            LinearLayout.LayoutParams blp = new LinearLayout.LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT,
                    ViewGroup.LayoutParams.WRAP_CONTENT);
            blp.rightMargin = dp(10);
            head.addView(back, blp);
        }
        TextView title = heading(sPage == EFFECTS ? (sEffectsBack == PARTY ? "Party frame effects" : "Nameplate effects")
                : PAGES[sPage], 15, TEXT);
        head.addView(title);
        content.addView(head, matchWrap(0, dp(1)));

        if (sPage == EFFECTS) {  // the list scrolls itself
            buildEffectsPage(content);
            return;
        }
        LinearLayout body = new LinearLayout(activity);
        body.setOrientation(LinearLayout.VERTICAL);
        body.setPadding(0, 0, dp(4), dp(4));
        switch (sPage) {
            case PARTICLES: buildParticlesPage(body); break;
            case IMAGE: buildImagePage(body); break;
            case WORLD: buildWorldPage(body); break;
            case TUNING: buildTuningPage(body); break;
            case TEXTURES: buildTexturesPage(body); break;
            case PLATES: buildPlatesPage(body); break;
            case METER: buildMeterPage(body); break;
            case PARTY: buildPartyPage(body); break;
            case TIMER: buildTimerPage(body); break;
            case COMMUNITY: buildCommunityPage(body); break;
            case PERFORMANCE: performance = new PerformancePage(body); break;
            default: buildGeneralPage(body); break;
        }
        ScrollView s = new ScrollView(activity);
        s.addView(body);
        content.addView(s, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, 0, 1));
        scroll = s;
        if (y > 0) {  // back to the same place before it is drawn
            s.addOnLayoutChangeListener(new View.OnLayoutChangeListener() {
                @Override
                public void onLayoutChange(View v, int l, int t, int r, int b, int ol, int ot, int or, int ob) {
                    v.removeOnLayoutChangeListener(this);
                    v.scrollTo(0, y);
                }
            });
        }
    }

    // ---- Graphics ---------------------------------------------------------------------------------
    private static String preset(Map<String, String> cfg) {
        return cfg.containsKey("preset") ? cfg.get("preset") : ShaderFxNative.currentPreset();
    }

    private void buildGeneralPage(LinearLayout root) {
        Map<String, String> cfg = ShaderFxFiles.readConfig();
        LinearLayout fx = card(root, "Effects");
        toggle(fx, "Enable effects", null, ShaderFxNative.isEnabled(),
                on -> setLive("enabled", on));
        List<String> presets = new ArrayList<>(Arrays.asList(ShaderFxNative.presets().split("\n")));
        presets.remove("");
        choice(fx, "Preset", presets, preset(cfg), name -> {
            ShaderFxFiles.setConfig("preset", name);
            applySettings();
        });
        choice(card(root, "Game"), "Frame rate", Arrays.asList("30", "45", "60", "90", "120", "144", "165", "180", "200"), get(cfg, "target_fps", "60"), v -> {
            ShaderFxFiles.setConfig("target_fps", v);
            applySettings();
        });
    }

    private void buildParticlesPage(LinearLayout root) {
        Map<String, String> cfg = ShaderFxFiles.readConfig();
        LinearLayout card = card(root, "Spell and gear effects");
        boolean active = "1".equals(cfg.get("particle_fx"));
        LinearLayout[] more = new LinearLayout[1];
        toggle(card, "Enhanced particles", "Glow and softer edges for supported spell and gear effects", active, on -> {
            setLive("particle_fx", on);
            setShown(more[0], on);
        });
        LinearLayout p = more[0] = group(card, active);
        particleStatus = note(p, "Checking for particle draws...");
        slider(p, "Intensity", 0, 100, parse(cfg.get("particle_strength"), 80), 0, "%", true,
                v -> ShaderFxFiles.setConfig("particle_strength", Integer.toString(Math.round(v))));
        toggle(p, "Shimmer", "Animate the glow within each sprite",
                !"0".equals(cfg.get("particle_flow")), on -> setLive("particle_flow", on));
        button(p, "Highlight in pink for 5 seconds", v -> {
            if (!ShaderFxNative.isEnabled() || parse(ShaderFxFiles.readConfig().get("particle_strength"), 80) <= 0) {
                Toast.makeText(activity, "Enable Effects and raise intensity above zero", Toast.LENGTH_SHORT).show();
                return;
            }
            ShaderFxNative.previewParticles();
            dialog.dismiss();
        });
        LinearLayout show = card(root, "Show particles");
        String[][] whose = {{"Your player", "you"}, {"Other players", "others"}, {"Your spells", "spells"},
                {"Other players' spells", "other_spells"}, {"Mob spells", "mob_spells"}, {"Mounts and pets", "mounts"}, {"Scenery", "scenery"}};
        for (String[] w : whose) {
            String key = "show_particles_" + w[1];
            toggle(show, w[0], null, !"0".equals(cfg.get(key)), on -> setLive(key, on));
        }
        updateFpsLabel();
    }

    private void buildImagePage(LinearLayout root) {
        Map<String, String> cfg = ShaderFxFiles.readConfig();
        boolean enhanced = "enhanced".equals(preset(cfg));
        LinearLayout aa = card(root, "Edges");
        boolean smooth = !"0".equals(cfg.get("fxaa"));
        LinearLayout[] method = new LinearLayout[1];
        toggle(aa, "Smooth edges", enhanced ? "Uses the method selected below" : "FXAA", smooth, on -> {
            setLive("fxaa", on);
            if (method[0] != null) setShown(method[0], on);
        });
        if (enhanced) {
            method[0] = group(aa, smooth);
            choice(method[0], "Method", Arrays.asList("SMAA", "FXAA"),
                    "0".equals(cfg.get("enhanced_smaa")) ? "FXAA" : "SMAA",
                    v -> setLive("enhanced_smaa", "SMAA".equals(v)));
            note(method[0], "SMAA smooths edges while preserving fine details. Choose FXAA for a lighter effect.");
        }

        LinearLayout light = card(root, "Light and depth");
        boolean bloom = "1".equals(cfg.get("bloom"));
        LinearLayout[] threshold = new LinearLayout[1];
        toggle(light, "Bloom", "Bright areas glow", bloom, on -> {
            setLive("bloom", on);
            setShown(threshold[0], on);
        });
        threshold[0] = group(light, bloom);
        slider(threshold[0], "Bloom threshold", 0.3f, 1.0f, parse(cfg.get("bloom_threshold"), 0.72f), 2, "", true,
                v -> ShaderFxFiles.setConfig("bloom_threshold", ShaderFxFiles.formatFloat(v)));
        toggle(light, "Depth effects", enhanced ? "Contact shadows and haze" : "Shadows, depth of field, haze",
                "1".equals(cfg.get("depth_effects")), on -> setLive("depth_effects", on));

        LinearLayout colour = card(root, "Colour");
        List<String> luts = new ArrayList<>();
        luts.add("none");
        luts.addAll(ShaderFxFiles.luts());
        String lut = get(cfg, "lut", "");
        LinearLayout[] strength = new LinearLayout[1];
        choice(colour, "Colour grading", luts, lut.isEmpty() ? "none" : lut, name -> {
            boolean none = "none".equals(name);
            ShaderFxFiles.setConfig("lut", none ? "" : name);
            applySettings();
            setShown(strength[0], !none);
        });
        strength[0] = group(colour, !lut.isEmpty());
        slider(strength[0], "Grading strength", 0f, 1f, parse(cfg.get("lut_strength"), 0.6f), 2, "", true,
                v -> ShaderFxFiles.setConfig("lut_strength", ShaderFxFiles.formatFloat(v)));
    }

    private void buildWorldPage(LinearLayout root) {
        Map<String, String> cfg = ShaderFxFiles.readConfig();
        LinearLayout world = card(root, "Distance and crowds");
        slider(world, "View distance", 45f, 90f, parse(cfg.get("world_entity_distance"), 80f), 0, " m", false,
                v -> ShaderFxFiles.setConfig("world_entity_distance", String.valueOf(Math.round(v))));
        slider(world, "Characters on screen", 25f, 1000f, parse(cfg.get("world_mob_draw"), 300f), 0, "", false, v -> {
            int n = Math.round(v);
            ShaderFxFiles.setConfig("world_mob_draw", String.valueOf(n));
            ShaderFxFiles.setConfig("world_player_draw", String.valueOf(Math.min(n, 200)));
        });
        // not one of the effects: stays on when they are switched off
        toggle(card(root, "Fog"), "Zone fog correction", null,
                !"0".equals(cfg.get("zone_fog_fix")), on -> setLive("zone_fog_fix", on));
    }

    private void buildTuningPage(LinearLayout root) {
        String preset = preset(ShaderFxFiles.readConfig());
        String name = "enhanced".equals(preset) ? "Enhanced" : preset;
        LinearLayout tune = card(root, "Preset: " + name);
        for (ShaderFxFiles.Param p : ShaderFxFiles.readParams(preset)) {
            float[] range = range(p.name, p.value);
            // each change compiles the preset's shader again, so not while dragging
            slider(tune, pretty(p.name), range[0], range[1], p.value, "FOG_DENSITY".equals(p.name) ? 3 : 2, "",
                    false, false, v -> ShaderFxFiles.later(() -> {
                        ShaderFxFiles.setParam(preset, p.name, v);
                        ShaderFxNative.reload();
                    }));
        }
        button(tune, "Reset " + name, v -> ShaderFxFiles.later(() -> {
            ShaderFxNative.resetPreset(preset);
            handler.post(() -> {
                if (sPage == TUNING && dialog.isShowing()) rebuild();
            });
        }));
    }

    private void buildTexturesPage(LinearLayout root) {
        Map<String, String> cfg = ShaderFxFiles.readConfig();
        LinearLayout rs = card(root, "After a restart");
        toggle(rs, "HD textures", null, !"0".equals(cfg.get("texture_replace")), on -> {
            ShaderFxFiles.setConfig("texture_replace", on ? "1" : "0");
            askRestartIfPending();
        });
        toggle(rs, "32-bit colour", null, !"16".equals(cfg.get("color_depth")),
                on -> ShaderFxFiles.setConfig("color_depth", on ? "32" : "16"));
        choice(rs, "Anti-aliasing (MSAA)", Arrays.asList("0", "2", "4"), get(cfg, "msaa", "4"),
                v -> ShaderFxFiles.setConfig("msaa", v));
        choice(rs, "Texture filtering", Arrays.asList("0", "4", "8", "16"), get(cfg, "anisotropy", "16"),
                v -> ShaderFxFiles.setConfig("anisotropy", v));

        LinearLayout hd = card(root, "HD texture pack");
        TextView hdStatus = note(hd, "Checking...");
        LinearLayout hdButtons = new LinearLayout(activity);
        hd.addView(hdButtons, matchWrap(dp(6), dp(2)));
        background(() -> {
            HdState state = new HdState();
            handler.post(() -> fillHdPack(hdStatus, hdButtons, state));
        });
    }

    private static void background(Runnable r) {
        new Thread(r, "ShaderFxMenuWork").start();
    }

    // ---- Addons -----------------------------------------------------------------------------------
    // the addon's own switch, at the top of its page
    private void enable(LinearLayout root, String name, String desc, String key, Map<String, String> cfg, boolean defaultOn) {
        toggle(card(root, null), "Enable " + name, desc,
                defaultOn ? !"0".equals(cfg.get(key)) : "1".equals(cfg.get(key)), on -> setLive(key, on));
    }

    // "Size  1.00x": this addon's own size; the old shared size is where it starts
    private void sizeSlider(LinearLayout card, String key, Map<String, String> cfg) {
        float start = parse(cfg.get(key), parse(cfg.get("addon_ui_scale"), 1f));
        slider(card, "Size", 0.5f, 2.5f, start, 2, "x", false,
                v -> ShaderFxFiles.setConfig(key, ShaderFxFiles.formatFloat(v)));
    }

    private void buildPlatesPage(LinearLayout root) {
        Map<String, String> cfg = ShaderFxFiles.readConfig();
        enable(root, "nameplates", "Health bars, names and effects over enemies and players", "addon_nameplates", cfg, true);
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
        enable(root, "damage meter", "Damage and DPS of you and the players around you", "addon_meter", cfg, true);
        LinearLayout m = card(root, "Track");
        choice(m, "Show", Arrays.asList("Damage", "Healing"), "healing".equals(cfg.get("addon_meter_mode")) ? "Healing" : "Damage",
                v -> {
                    ShaderFxFiles.setConfig("addon_meter_mode", "Healing".equals(v) ? "healing" : "damage");
                    applySettings();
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
        enable(root, "party frames", "Your party's health, HoTs and debuffs, for healing", "addon_party", cfg, true);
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

    // ---- Community ---------------------------------------------------------------------------------
    // Your server, then that server's community tools. NA (no server picked) shows nothing anywhere.
    private void buildCommunityPage(LinearLayout root) {
        Map<String, String> cfg = ShaderFxFiles.readConfig();
        boolean epona = "epona".equals(cfg.get("community_server"));
        LinearLayout s = card(root, "Server");
        choice(s, "Server", Arrays.asList("NA", "Epona"), epona ? "Epona" : "NA", v -> {
            ShaderFxFiles.setConfig("community_server", "Epona".equals(v) ? "epona" : "na");
            applySettings();
            rebuild();
        });
        if (!epona) {
            note(s, "Pick your server to see its community tools. NA: none of them are shown.");
            return;
        }
        LinearLayout b = card(root, "Epona");
        toggle(b, "Banned players", "\"Banned\" over the party or raid frame of anyone on the Epona ban list",
                !"0".equals(cfg.get("community_bans")), on -> setLive("community_bans", on));
        toggle(b, "Mark rolls in chat", "Show [BANNED] or [NO ROLL] beside flagged rolls.",
                !"0".equals(cfg.get("community_chat_rolls")), on -> setLive("community_chat_rolls", on));
        note(b, "Ban list: Download/ShaderFx/epona_bans.txt. Edit it to add or remove names; temp bans end on their date.");
        LinearLayout r = card(root, "No Roll check");
        toggle(r, "No Roll check", "Show warnings on party and raid frames, including yours.",
                !"0".equals(cfg.get("community_noroll")), on -> setLive("community_noroll", on));
        LinearLayout actions = row(r);
        TextView help = button("How No Roll Works");
        help.setOnClickListener(v -> showRollHelp());
        actions.addView(help, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1));
        TextView reset = button("Reset Rollable");
        reset.setOnClickListener(v -> {
            ShaderFxRoll.resetRollable();
            rebuild();
        });
        LinearLayout.LayoutParams resetParams = new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1);
        resetParams.leftMargin = dp(6);
        actions.addView(reset, resetParams);
        note(r, ShaderFxRoll.spawnStatus());
        note(r, ShaderFxRoll.summary(SystemClock.uptimeMillis()));
        button(r, "Refresh", v -> rebuild());
    }

    private void rollHelpSection(LinearLayout body, String title, String explanation) {
        body.addView(heading(title, 14, ADDONS_COLOR), matchWrap(dp(12), dp(3)));
        TextView detail = text(explanation, 14, TEXT);
        detail.setLineSpacing(dp(2), 1f);
        body.addView(detail, matchWrap(0, dp(2)));
    }

    private void showRollHelp() {
        if (dialog == null || !dialog.isShowing() || rollHelp != null) return;
        Dialog help = new Dialog(activity, android.R.style.Theme_Material_Dialog_NoActionBar);
        help.requestWindowFeature(Window.FEATURE_NO_TITLE);
        LinearLayout panel = new LinearLayout(activity);
        panel.setOrientation(LinearLayout.VERTICAL);
        panel.setBackground(flat(0xFF202024));

        LinearLayout bar = row(panel);
        bar.setBackground(flat(TOOLBAR));
        bar.setPadding(dp(14), dp(6), dp(8), dp(6));
        bar.addView(heading("How No Roll Works", 16, TEXT),
                new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1));
        TextView close = button("Close");
        close.setMinHeight(dp(36));
        close.setOnClickListener(v -> help.dismiss());
        bar.addView(close);

        ScrollView viewport = new ScrollView(activity);
        viewport.setScrollbarFadingEnabled(false);
        LinearLayout body = new LinearLayout(activity);
        body.setOrientation(LinearLayout.VERTICAL);
        body.setPadding(dp(14), 0, dp(16), dp(16));
        viewport.addView(body, new ScrollView.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.WRAP_CONTENT));
        panel.addView(viewport, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, 0, 1));

        rollHelpSection(body, "Reading the frame",
                "No Roll means the addon found a violation. Tap Refresh on the Epona page to see why. "
                + "Players who pass keep their normal frame. A normal frame can also mean a check is pending or the player is out of range. "
                + "The addon marks rolls locally. It never blocks a roll or awards loot.");
        rollHelpSection(body, "Before the pull",
                "The addon checks you and visible players inside the same spawn area about once a second. "
                + "The default radius is 35 metres for the 155 to 215 sets and 80 metres for raids. "
                + "For Crom, Thymea and Doomsgail, it saves the spawn the first time it sees the boss idle at full health. "
                + "It checks gear on the first scan. Fixing gear clears the warning on the next scan, even if the boss is already up. "
                + "A placeholder can teach the spawn location but cannot start a fight or lock a result.");
        rollHelpSection(body, "When the boss engages",
                "The addon detects a pull when the real boss enters combat or loses health. "
                + "For each player, even a late arrival, the first combat scan records all gear except weapons. "
                + "Swapping gear after that cannot add or clear a gear warning for those slots.");
        rollHelpSection(body, "Main hand and offhand",
                "Both weapon slots get 30 seconds from the pull or the player's first combat scan, whichever comes later. "
                + "The first scan after that window records both slots. A player who joins 20 seconds into the fight "
                + "gets checked for weapons around 50 seconds in.");
        rollHelpSection(body, "Haste during combat",
                "Where haste applies, the addon counts observed time without the effect. Refreshing in time clears the gap. "
                + "Going over the grace period (60 seconds by default) locks in a warning, even if the player uses another elixir.");
        rollHelpSection(body, "After the kill",
                "When the addon sees the boss die, it locks the player list and all roll verdicts for 10 minutes. "
                + "Gear changes and new fights cannot replace those results. Reset Rollable ends the lock early and clears "
                + "everyone's No Roll warnings.");
        rollHelpSection(body, "Checking a disputed roll",
                "The kill report shows the last gear seen. A player may have swapped since the addon recorded the gear used "
                + "for the verdict. Check the No Roll reasons in the report to see what triggered the warning.");
        body.addView(text("Download/ShaderFx/roll_check.txt\nDownload/ShaderFx/epona_roll_rules.txt", 12, DIM),
                matchWrap(dp(6), 0));

        help.setContentView(panel);
        help.setCanceledOnTouchOutside(true);
        help.setOnDismissListener(d -> { if (rollHelp == d) rollHelp = null; });
        help.setOnKeyListener((d, code, event) -> {
            if (code != KeyEvent.KEYCODE_F9) return false;
            if (event.getAction() == KeyEvent.ACTION_UP) d.dismiss();
            return true;
        });
        Window win = help.getWindow();
        win.setBackgroundDrawable(flat(TOOLBAR));
        win.setDimAmount(0.35f);
        win.addFlags(WindowManager.LayoutParams.FLAG_NOT_FOCUSABLE);
        DisplayMetrics dm = activity.getResources().getDisplayMetrics();
        win.setLayout(Math.min(dp(480), dm.widthPixels - dp(24)),
                Math.min(dp(500), dm.heightPixels - dp(24)));
        rollHelp = help;
        help.show();
        win.getDecorView().setSystemUiVisibility(activity.getWindow().getDecorView().getSystemUiVisibility());
        win.clearFlags(WindowManager.LayoutParams.FLAG_NOT_FOCUSABLE);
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
        enable(root, "timers", "Your own countdowns: tap to start, pause and reset", "addon_timer", cfg, false);
        LinearLayout boss = card(root, "Boss timers");
        toggle(boss, "Start boss timers by themselves",
                "When you kill a boss or see one die, its timer starts: respawn time, then its window",
                "1".equals(cfg.get("addon_timer_boss")), on -> setLive("addon_timer_boss", on));
        note(boss, "Bosses and their mob ids: Download/ShaderFx/boss_timers.txt");
        LinearLayout list = card(root, "Your timers");
        for (int i = 0; i < timers.size(); i++) {
            ShaderFxTimers.Timer t = timers.get(i);
            final int index = i;
            LinearLayout r = row(list);
            // on the panel or not: a big box, and the whole left end of the row is the button
            r.setPadding(0, 0, 0, 0);
            LinearLayout zone = new LinearLayout(activity);
            zone.setGravity(Gravity.CENTER);
            TextView box = text("", 22, TEXT);
            box.setGravity(Gravity.CENTER);
            box.setTypeface(Typeface.DEFAULT_BOLD);
            final boolean[] on = {t.shown};
            Runnable paint = () -> {
                box.setBackground(new CheckArt(on[0]));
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
            texts.addView(label(t.name));
            texts.addView(text(ShaderFxTimers.clock(t.seconds * 1000L, false) + (t.repeat ? "  ·  repeats" : "")
                    + (t.window > 0 ? "  ·  window " + ShaderFxTimers.clock(t.window * 1000L, false) : ""), 12, DIM));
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
            TextView edit = text("Edit", 14, accent());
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
        nr.addView(label("Name"));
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
        tr.addView(label("Time"));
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
        cr.addView(label("Colour"));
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
        applySettings();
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
        t.addView(label("Effects shown"));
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
        background(() -> {
            if (ShaderFxHdPack.restartPending()) handler.post(this::askRestart);
        });
    }

    private void askRestart() {
        if (dialog == null || !dialog.isShowing()) return;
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

    // what the HD pack box shows; reads the texture and download folders, so make it off the UI thread
    private static final class HdState {
        final String pack = ShaderFxHdPack.devicePack();
        final int installed = ShaderFxHdPack.installedCount();
        final boolean pending = ShaderFxHdPack.restartPending();
        final boolean usable = pack != null && !"none".equals(pack);
        final ShaderFxHdPack.Found found = usable ? ShaderFxHdPack.findParts(pack) : null;
        final long bytes = found != null ? found.bytes() : 0;
        final boolean other = usable && ShaderFxHdPack.otherPackPresent(pack);
    }

    private void fillHdPack(TextView status, LinearLayout buttons, HdState state) {
        buttons.removeAllViews();
        final int installed = state.installed;
        final String pack = state.pack;
        final ShaderFxHdPack.Found found = state.found;
        StringBuilder sb = new StringBuilder(installed > 0 ? installed + " HD textures installed." : "Not installed.");
        if (state.pending) sb.append(" Restart the game to apply.");
        if (found == null) {
            sb.append("\nThis device's graphics can't use the HD pack.");
        } else {
            if (found.complete()) {
                sb.append("\nAll ").append(found.total).append(" ").append(pack).append(" parts are in Download (")
                        .append(ShaderFxHdPack.gb(state.bytes)).append(").");
            } else if (!found.parts.isEmpty()) {
                sb.append("\n").append(found.parts.size()).append(" of ").append(found.total).append(" ").append(pack)
                        .append(" parts in Download.");
            } else if (installed == 0) {
                sb.append("\nPut the BlackBoxFX-HD-").append(pack).append(" parts in Download.");
            }
            if (state.other) sb.append("\nThe other pack in Download won't work here.");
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
                    TextView del = chip("Delete the downloaded parts (" + ShaderFxHdPack.gb(state.bytes) + ")", false);
                    del.setOnClickListener(x -> {
                        buttons.removeAllViews();
                        background(() -> {
                            long freed = ShaderFxHdPack.deleteParts(f);
                            handler.post(() -> status.setText(msg + "\nDeleted the downloaded parts, "
                                    + ShaderFxHdPack.gb(freed) + " freed."));
                        });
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
                buttons.removeAllViews();
                status.setText("Removing HD textures...");
                background(() -> {
                    long freed = ShaderFxHdPack.removeInstalled();
                    handler.post(() -> {
                        status.setText("HD textures removed, " + ShaderFxHdPack.gb(freed) + " freed.");
                        askRestartIfPending();
                    });
                });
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
        if (performance != null) performance.update();
    }

    private void updateFpsLabel() {
        if (statsView == null) return;
        String[] s = ShaderFxNative.stats().split(";");
        if (particleStatus != null && s.length >= 11) {
            String msg = !s[6].equals("0") ? s[7] + " of " + s[6] + " matched draws enhanced this frame" :
                    s[4].equals("0") && s[10].equals("0") ? "No shader matches yet" : "No supported draw in this frame";
            particleStatus.setText(msg + "\nPrograms " + s[8] + "   Layouts " + s[9] + "   Linked matches " + s[10]
                    + "\nSource candidates " + s[3] + "   Matched " + s[4] + "   Rejected " + s[5]);
            particleStatus.setTextColor(s[7].equals("0") ? DIM : 0xFF9AD677);
        }
        statsView.setText(String.format(Locale.ROOT, "\u00b7  %.0f fps", parse(s.length > 0 ? s[0] : null, 0)));
    }

    // ---- Performance --------------------------------------------------------------------------------
    private void closePerformance() {
        if (performance != null) performance.close();
        performance = null;
    }

    private static final class Cost {
        String id, name;
        double cpu, gpu;    // busy milliseconds in a second; below 0: not measured
    }

    // Bars like the damage meter's, for everything that's switched on. Updated in place every second.
    private final class PerformancePage {
        private final CostBars cpu = new CostBars(), gpu = new CostBars();
        private final TextView gpuNote;
        private final Map<String, Cost> shown = new java.util.HashMap<>();
        private long last = System.nanoTime();
        // How long the GPU takes over the addons' own layer: Android 12 and up tell, but with the time spent waiting
        // behind the game in it, often most of it. The quickest frame of the last 15 s hardly waited: that's the cost.
        private Window.OnFrameMetricsAvailableListener metrics;
        private final long[] overlayBest = new long[15];  // the quickest of each second, 0: none
        private int overlayFrames, overlaySecond;

        PerformancePage(LinearLayout root) {
            card(root, "Processor (CPU)").addView(cpu);
            LinearLayout g = card(root, "Graphics card (GPU)");
            g.addView(gpu);
            gpuNote = note(g, "");
            setShown((View) gpuNote.getParent(), false);
            note(card(root, null), "100% is one processor core, or the graphics card, busy all the time. View distance, crowds, "
                    + "MSAA and texture filtering also make the game itself draw more. That part can't be told apart from the game.");
            ShaderFxAddons.takePerf();
            ShaderFxAddons.sMeasure = true;
            if (android.os.Build.VERSION.SDK_INT >= 31) {
                metrics = (w, m, dropped) -> {
                    long ns = m.getMetric(android.view.FrameMetrics.GPU_DURATION);
                    if (ns <= 0 || ns > 1000000000L) return;
                    long best = overlayBest[overlaySecond];
                    if (best == 0 || ns < best) overlayBest[overlaySecond] = ns;
                    overlayFrames++;
                };
                activity.getWindow().addOnFrameMetricsAvailableListener(metrics, handler);
            }
            update();
        }

        void close() {
            ShaderFxAddons.sMeasure = false;
            if (metrics != null) activity.getWindow().removeOnFrameMetricsAvailableListener(metrics);
            metrics = null;
        }

        // the addons' GPU time in milliseconds a second; -1: can't be told
        private double overlayCost(double seconds) {
            int frames = overlayFrames;
            overlayFrames = 0;
            long best = 0;
            for (long ns : overlayBest) if (ns > 0 && (best == 0 || ns < best)) best = ns;
            overlaySecond = (overlaySecond + 1) % overlayBest.length;
            overlayBest[overlaySecond] = 0;
            if (best == 0 || frames == 0 || seconds <= 0) return -1;
            double ms = best / 1e6 * frames / seconds;
            return ms < 1000 ? ms : -1;  // more than all of it: they waited every time
        }

        void update() {
            String[] lines = ShaderFxNative.performance().split("\n");
            double[] drawn = ShaderFxAddons.takePerf();
            long now = System.nanoTime();
            double seconds = (now - last) / 1e9;
            last = now;
            double overlay = overlayCost(seconds);
            String[] head = lines[0].split("\\|");
            if (head.length < 4 || seconds < 0.4) return;  // the first second is still being measured
            double fps = Math.max(1, Double.parseDouble(head[0]));
            List<Cost> costs = new ArrayList<>();
            boolean addons = false;
            for (int i = 1; i < lines.length; i++) {
                String[] f = lines[i].split("\\|");
                if (f.length < 4) continue;
                Cost c = new Cost();
                c.id = f[0];
                c.name = f[1];
                c.cpu = Double.parseDouble(f[2]);
                c.gpu = Double.parseDouble(f[3]);
                int own = Arrays.asList("plates", "meter", "party", "timer", "shared").indexOf(c.id);
                if (own >= 0) {  // what the overlay spent on drawing it
                    c.cpu += drawn[own] / seconds;
                    addons = true;
                }
                costs.add(c);
            }
            if (addons && overlay >= 0) {
                Cost c = new Cost();
                c.id = "overlay";
                c.name = "All addons together";
                c.cpu = -1;
                c.gpu = overlay;
                costs.add(c);
            }
            for (Cost c : costs) {  // steadier to read
                Cost old = shown.get(c.id);
                if (old == null) continue;
                if (c.cpu >= 0 && old.cpu >= 0) c.cpu = (c.cpu + old.cpu) / 2;
                if (old.gpu >= 0) c.gpu = c.gpu < 0 ? old.gpu : (c.gpu + old.gpu) / 2;
            }
            shown.clear();
            for (Cost c : costs) shown.put(c.id, c);
            cpu.show(costs, false, fps);
            gpu.show(costs, true, fps);
            gpuNote.setText("The game's own share can't be read here"
                    + (addons && !shown.containsKey("overlay") ? ", and neither can the addons'." : "."));
            setShown((View) gpuNote.getParent(), true);
        }
    }

    private final class CostBars extends View {
        private final Paint fill = new Paint(), ink = new Paint(Paint.ANTI_ALIAS_FLAG);
        private final GradientDrawable back = flat(0xFF141416), bar = shaded(PERFORMANCE_COLOR);
        private final List<String> names = new ArrayList<>(), values = new ArrayList<>();
        private final List<Double> parts = new ArrayList<>();

        CostBars() {
            super(activity);
            ink.setTextSize(TypedValue.applyDimension(TypedValue.COMPLEX_UNIT_SP, 13, getResources().getDisplayMetrics()));
        }

        void show(List<Cost> costs, boolean gpu, double fps) {
            int before = names.size();
            names.clear();
            values.clear();
            parts.clear();
            List<Cost> ours = new ArrayList<>();
            double total = 0;
            for (Cost c : costs) {
                double ms = gpu ? c.gpu : c.cpu;
                if (ms < 0) continue;
                if (c.id.startsWith("game")) {
                    add(c.name, ms, fps);
                } else {
                    ours.add(c);
                    total += ms;
                }
            }
            if (!ours.isEmpty()) add("All of BlackBox FX", total, fps);
            java.util.Collections.sort(ours, (a, b) -> gpu ? Double.compare(b.gpu, a.gpu) : Double.compare(b.cpu, a.cpu));
            for (Cost c : ours) add(c.name, gpu ? c.gpu : c.cpu, fps);
            if (names.size() != before) requestLayout();
            invalidate();
        }

        private void add(String name, double ms, double fps) {
            names.add(name);
            parts.add(Math.min(1, ms / 1000));
            values.add(String.format(Locale.ROOT, ms < 10 ? "%.3f ms   %.2f%%" : "%.2f ms   %.1f%%", ms / fps, Math.min(100, ms / 10)));
        }

        @Override
        protected void onMeasure(int w, int h) {
            setMeasuredDimension(MeasureSpec.getSize(w), Math.max(1, names.size()) * dp(25));
        }

        @Override
        protected void onDraw(Canvas c) {
            int w = getWidth(), row = dp(24);
            float base = row / 2f + ink.getTextSize() * 0.36f;
            if (names.isEmpty()) {
                ink.setTypeface(NARROW);
                ink.setTextAlign(Paint.Align.LEFT);
                outlined(c, ink, "Measuring...", dp(8), base);
            }
            for (int i = 0; i < names.size(); i++) {
                int top = i * dp(25), to = (int) Math.round(w * parts.get(i));
                back.setBounds(0, top, w, top + row);
                back.draw(c);
                fill.setColor(faint(PERFORMANCE_COLOR));
                c.drawRect(0, top, w, top + row, fill);
                if (to > 0) {
                    bar.setBounds(0, top, to, top + row);
                    bar.draw(c);
                }
                ink.setTypeface(NARROW);
                ink.setTextAlign(Paint.Align.LEFT);
                outlined(c, ink, names.get(i), dp(8), top + base);
                ink.setTypeface(LABEL);
                ink.setTextAlign(Paint.Align.RIGHT);
                outlined(c, ink, values.get(i), w - dp(7), top + base);
            }
        }
    }

    // ---- building blocks ----------------------------------------------------------------------
    private interface BoolListener { void on(boolean value); }

    private interface StringListener { void on(String value); }

    private interface FloatListener { void on(float value); }

    // ---- drawn like the overlays --------------------------------------------------------------------
    private int accent() {
        return colorOf(sPage);
    }

    private static int colorOf(int page) {
        return page == PERFORMANCE ? PERFORMANCE_COLOR : page >= PLATES ? ADDONS_COLOR : GRAPHICS_COLOR;
    }

    private static int faint(int color) {
        return 0x28000000 | (color & 0xFFFFFF);
    }

    // a plain box with a thin black line around it
    private GradientDrawable flat(int color) {
        GradientDrawable d = new GradientDrawable();
        d.setColor(color);
        d.setStroke(Math.max(1, dp(0.7f)), 0xFF000000);
        return d;
    }

    // the shading of a meter bar
    private GradientDrawable shaded(int color) {
        GradientDrawable d = new GradientDrawable(GradientDrawable.Orientation.TOP_BOTTOM,
                new int[]{ShaderFxAddons.shade(color, 0.95f), ShaderFxAddons.shade(color, 0.6f)});
        d.setStroke(Math.max(1, dp(0.7f)), 0xFF000000);
        return d;
    }

    private abstract static class Picture extends Drawable {
        @Override public void setAlpha(int a) { }
        @Override public void setColorFilter(ColorFilter f) { }
        @Override public int getOpacity() { return PixelFormat.TRANSLUCENT; }
    }

    // a row of the damage meter: dark, faintly tinted, the bar up to `part`, a solid mark at the left
    private final class MeterRow extends Picture {
        private final int color;
        private final float part;
        private final Paint fill = new Paint();
        private final GradientDrawable back = flat(PANEL), bar;

        MeterRow(int color, float part) {
            this.color = color;
            this.part = part;
            bar = shaded(color);
        }

        @Override
        public void draw(Canvas c) {
            Rect b = getBounds();
            back.setBounds(b);
            back.draw(c);
            fill.setColor(faint(color));
            c.drawRect(b, fill);
            if (part > 0) {
                bar.setBounds(b.left, b.top, b.left + Math.round(b.width() * part), b.bottom);
                bar.draw(c);
            }
            fill.setColor(color);
            c.drawRect(b.left, b.top, b.left + dp(3), b.bottom, fill);
        }
    }

    // the thin x at the right of a toolbar
    private final class CloseMark extends View {
        private final Paint line = new Paint(Paint.ANTI_ALIAS_FLAG);

        CloseMark() {
            super(activity);
        }

        @Override
        protected void drawableStateChanged() {
            super.drawableStateChanged();
            invalidate();
        }

        @Override
        protected void onDraw(Canvas c) {
            float x = getWidth() / 2f, y = getHeight() / 2f, r = dp(5);
            line.setColor(isPressed() ? TEXT : DIM);
            line.setStrokeWidth(dp(1.7f));
            c.drawLine(x - r, y - r, x + r, y + r, line);
            c.drawLine(x - r, y + r, x + r, y - r, line);
        }
    }

    // a small dark square, filled with the page's colour and ticked when on
    private final class CheckArt extends Picture {
        private final boolean on;
        private final GradientDrawable box;
        private final Paint line = new Paint(Paint.ANTI_ALIAS_FLAG);

        CheckArt(boolean on) {
            this.on = on;
            box = on ? shaded(accent()) : flat(0xFF141416);
            if (!on) box.setStroke(Math.max(1, dp(1)), 0xFF6A6D74);  // or it vanishes on the dark panel
            line.setStrokeCap(Paint.Cap.SQUARE);
        }

        @Override
        public void draw(Canvas c) {
            Rect b = getBounds();
            int r = dp(9), x = b.centerX(), y = b.centerY();
            box.setBounds(x - r, y - r, x + r, y + r);
            box.draw(c);
            if (!on) return;
            for (int pass = 0; pass < 2; pass++) {  // outlined, like the text on the bars
                line.setColor(pass == 0 ? 0xD9000000 : TEXT);
                line.setStrokeWidth(pass == 0 ? dp(4) : dp(2));
                c.drawLine(x - dp(4.5f), y + dp(0.5f), x - dp(1.5f), y + dp(3.5f), line);
                c.drawLine(x - dp(1.5f), y + dp(3.5f), x + dp(4.5f), y - dp(3.5f), line);
            }
        }
    }

    // a slider that looks like a meter bar, its name and value written on it
    private final class BarSlider extends SeekBar {
        private final String name;
        private final Paint fill = new Paint(), ink = new Paint(Paint.ANTI_ALIAS_FLAG);
        private final GradientDrawable back = flat(0xFF141416), bar = shaded(accent());
        private final int color = accent();
        private String value = "";

        BarSlider(String name) {
            super(activity);
            this.name = name;
            setThumb(null);
            setProgressDrawable(null);
            setBackground(null);
            setPadding(0, 0, 0, 0);
            setContentDescription(name);
            ink.setTextSize(TypedValue.applyDimension(TypedValue.COMPLEX_UNIT_SP, 13, getResources().getDisplayMetrics()));
        }

        void setValue(String v) {
            value = v;
            invalidate();
        }

        @Override
        protected synchronized void onMeasure(int w, int h) {
            setMeasuredDimension(MeasureSpec.getSize(w), dp(26));
        }

        @Override
        protected void drawableStateChanged() {
            super.drawableStateChanged();
            invalidate();
        }

        @Override
        protected synchronized void onDraw(Canvas c) {
            int w = getWidth(), h = getHeight();
            back.setBounds(0, 0, w, h);
            back.draw(c);
            fill.setColor(faint(color));
            c.drawRect(0, 0, w, h, fill);
            int to = Math.round(w * getProgress() / (float) getMax());
            if (to > 0) {
                bar.setBounds(0, 0, to, h);
                bar.draw(c);
            }
            int x = Math.max(0, Math.min(w - dp(2), to - dp(1)));
            fill.setColor(isPressed() ? TEXT : 0xB3FFFFFF);
            c.drawRect(x, 0, x + dp(2), h, fill);
            float y = h / 2f + ink.getTextSize() * 0.36f;
            ink.setTypeface(NARROW);
            ink.setTextAlign(Paint.Align.LEFT);
            outlined(c, ink, name, dp(8), y);
            ink.setTypeface(LABEL);
            ink.setTextAlign(Paint.Align.RIGHT);
            outlined(c, ink, value, w - dp(7), y);
        }
    }

    private void outlined(Canvas c, Paint ink, String s, float x, float y) {
        ink.setStyle(Paint.Style.STROKE);
        ink.setStrokeWidth(Math.max(1.5f, dp(1.4f)));
        ink.setColor(0xD9000000);
        c.drawText(s, x, y, ink);
        ink.setStyle(Paint.Style.FILL);
        ink.setColor(TEXT);
        c.drawText(s, x, y, ink);
    }

    private TextView heading(String s, int sp, int color) {
        TextView t = text(s, sp, color);
        t.setTypeface(LABEL);
        t.setShadowLayer(1, dp(1), dp(1), 0xFF000000);
        return t;
    }

    // what a setting is called
    private TextView label(String s) {
        TextView t = text(s, 14, TEXT);
        t.setShadowLayer(1, dp(1), dp(1), 0xFF000000);
        return t;
    }

    private TextView button(String label) {
        TextView b = heading(label, 13, TEXT);
        b.setGravity(Gravity.CENTER);
        b.setPadding(dp(12), dp(6), dp(12), dp(6));
        b.setBackground(control(false));
        return b;
    }

    // rows that belong to a switch: shown and hidden in place, the page isn't built again
    private LinearLayout group(LinearLayout card, boolean visible) {
        LinearLayout g = new LinearLayout(activity);
        g.setOrientation(LinearLayout.VERTICAL);
        g.setPadding(dp(18), 0, 0, 0);
        setShown(g, visible);
        card.addView(g, matchWrap(0, 0));
        return g;
    }

    private static void setShown(View v, boolean visible) {
        v.setVisibility(visible ? View.VISIBLE : View.GONE);
    }

    // a section: a small heading, then a dark panel; rows go inside
    private LinearLayout card(LinearLayout root, String title) {
        if (title != null) {
            TextView t = heading(title, 12, DIM);
            t.setPadding(dp(3), 0, 0, 0);
            root.addView(t, matchWrap(dp(8), dp(2)));
        }
        LinearLayout c = new LinearLayout(activity);
        c.setOrientation(LinearLayout.VERTICAL);
        c.setPadding(dp(8), dp(4), dp(8), dp(4));
        c.setBackground(flat(PANEL));
        root.addView(c, matchWrap(title == null ? dp(5) : 0, 0));
        return c;
    }

    // a row inside a section
    private LinearLayout row(LinearLayout card) {
        LinearLayout r = new LinearLayout(activity);
        r.setGravity(Gravity.CENTER_VERTICAL);
        r.setPadding(0, dp(3), 0, dp(3));
        card.addView(r, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));
        return r;
    }

    private void toggle(LinearLayout card, String label, String sub, boolean checked, BoolListener l) {
        LinearLayout r = row(card);
        LinearLayout t = new LinearLayout(activity);
        t.setOrientation(LinearLayout.VERTICAL);
        t.addView(label(label));
        if (sub != null) t.addView(text(sub, 12, DIM));
        CheckBox check = switchView(checked, l);
        check.setContentDescription(label);
        r.addView(check);
        LinearLayout.LayoutParams tlp = new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1);
        tlp.leftMargin = dp(8);
        r.addView(t, tlp);
        r.setOnClickListener(v -> check.performClick());
    }

    private CheckBox switchView(boolean checked, BoolListener l) {
        CheckBox s = new RuneCheck();
        s.setChecked(checked);
        s.setOnCheckedChangeListener((b, on) -> l.on(on));
        return s;
    }

    private final class RuneCheck extends CheckBox {
        private final Drawable off = new CheckArt(false), on = new CheckArt(true);
        private final Paint ink = new Paint();
        RuneCheck() {
            super(ShaderFxMenu.this.activity);
            setButtonDrawable(null);
            setBackground(null);
            setPadding(0,0,0,0);
            setMinimumWidth(dp(34));
            setMinimumHeight(dp(34));
            ink.setStyle(Paint.Style.STROKE);
            ink.setStrokeWidth(Math.max(1, dp(1)));
            ink.setColor(0x80FFFFFF);
        }
        @Override protected void drawableStateChanged() {
            super.drawableStateChanged();
            invalidate();  // the tick is painted here, so nothing else asks for a redraw
        }
        @Override protected void onDraw(Canvas canvas) {
            Drawable d = isChecked() ? on : off;
            d.setBounds(0, 0, getWidth(), getHeight());
            d.draw(canvas);
            if (isPressed() || isFocused()) {
                int cx = getWidth() / 2, cy = getHeight() / 2, r = dp(11);
                canvas.drawRect(cx - r, cy - r, cx + r, cy + r, ink);
            }
        }
    }

    private Drawable control(boolean active) {
        StateListDrawable d = new StateListDrawable();
        int color = accent();
        d.addState(new int[]{android.R.attr.state_pressed}, shaded(ShaderFxAddons.shade(color, 0.7f)));
        Drawable plain = active ? shaded(color) : flat(BUTTON), lit = active ? shaded(color) : flat(0xFF45454C);
        d.addState(new int[]{android.R.attr.state_hovered}, lit);
        d.addState(new int[]{android.R.attr.state_focused}, lit);
        d.addState(new int[]{}, plain);
        return d;
    }

    private void choice(LinearLayout card, String label, List<String> options, String selected, StringListener l) {
        LinearLayout r = row(card);
        r.setOrientation(LinearLayout.VERTICAL);
        r.setGravity(Gravity.START);
        r.addView(label(label));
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
        slider(card, label, min, max, value, decimals, unit, reload, true, l);
    }

    // live: also applied while dragging, not only on letting go
    private void slider(LinearLayout card, String label, float min, float max, float value, int decimals, String unit,
                        boolean reload, boolean live, FloatListener l) {
        LinearLayout r = row(card);
        String fmt = "%." + decimals + "f";
        BarSlider bar = new BarSlider(label);
        bar.setMax(1000);
        bar.setProgress(Math.round((clamp(value, min, max) - min) / (max - min) * 1000));
        bar.setValue(String.format(Locale.ROOT, fmt, value) + unit);
        bar.setOnSeekBarChangeListener(new SeekBar.OnSeekBarChangeListener() {
            float current = value;

            @Override
            public void onProgressChanged(SeekBar s, int p, boolean fromUser) {
                if (!fromUser) return;
                current = min + (max - min) * p / 1000f;
                bar.setValue(String.format(Locale.ROOT, fmt, current) + unit);
                long now = SystemClock.uptimeMillis();
                if (live && now - lastWrite >= WRITE_INTERVAL_MS) {
                    lastWrite = now;
                    l.on(current);
                    if (reload) applySettings();
                }
            }

            @Override public void onStartTrackingTouch(SeekBar s) { }

            @Override
            public void onStopTrackingTouch(SeekBar s) {
                l.on(current);
                if (reload) applySettings();
            }
        });
        r.addView(bar, matchWrap(0, 0));
    }

    private void button(LinearLayout card, String label, View.OnClickListener l) {
        LinearLayout r = row(card);
        TextView b = button(label);
        r.addView(b);
        b.setOnClickListener(l);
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
        c.setShadowLayer(1, dp(1), dp(1), 0xFF000000);
        c.setTextColor(selected ? TEXT : DIM);
    }

    private Drawable rounded(int color, float radiusDp) {
        if (color == CHIP) return flat(0xFF141416);
        GradientDrawable d = new GradientDrawable();
        d.setColor(color);
        d.setCornerRadius(dp(Math.min(radiusDp, 4)));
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
