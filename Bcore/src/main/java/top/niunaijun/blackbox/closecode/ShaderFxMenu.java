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
import android.text.InputType;
import android.widget.EditText;
import android.widget.HorizontalScrollView;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.SeekBar;
import android.widget.Switch;
import android.widget.TextView;
import android.widget.Toast;

import java.util.ArrayList;
import java.util.Arrays;
import java.util.HashMap;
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
    private static final String TAB_GRAPHICS = "Graphics";
    private static final String TAB_BOSSES = "Boss timers";
    private static final String TAB_TAPPER = "Auto clicker";
    private static final String TAB_DISCORD = "Discord";

    private static Dialog sDialog;
    private static String sTab = TAB_GRAPHICS;

    private final Activity activity;
    private final Handler handler = new Handler(Looper.getMainLooper());
    private Dialog dialog;
    private TextView statsView;
    private final Map<ShaderFxBossTimers.Boss, TextView> bossStatus = new HashMap<>();
    private List<ShaderFxDiscord.Item> discordGuilds, discordChannels;
    private String discordError;
    private boolean discordLoading;
    private TextView discordStatus, discordRecent;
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
        dialog.setOnDismissListener(d -> {
            handler.removeCallbacksAndMessages(null);
            if (!ShaderFxMacro.isCapturing()) ShaderFxMacro.hideMarkers();
        });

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

        root.addView(tabBar(Arrays.asList(TAB_GRAPHICS, TAB_BOSSES, TAB_TAPPER, TAB_DISCORD), sTab, tab -> {
            sTab = tab;
            rebuild();
        }));
        bossStatus.clear();
        discordStatus = discordRecent = null;
        if (TAB_BOSSES.equals(sTab)) buildBossTab(root);
        else if (TAB_TAPPER.equals(sTab)) buildTapperTab(root);
        else if (TAB_DISCORD.equals(sTab)) buildDiscordTab(root);
        else buildGraphicsTab(root);
        if (!TAB_TAPPER.equals(sTab)) ShaderFxMacro.hideMarkers();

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
    }


    private void buildBossTab(LinearLayout root) {
        section(root, "Boss timers");
        List<ShaderFxBossTimers.Boss> bosses = ShaderFxBossTimers.bosses();
        if (bosses.isEmpty()) root.addView(note("No bosses yet - add one below."));
        for (ShaderFxBossTimers.Boss boss : bosses) {
            LinearLayout card = new LinearLayout(activity);
            card.setOrientation(LinearLayout.VERTICAL);
            card.setPadding(dp(12), dp(8), dp(12), dp(10));
            GradientDrawable bg = new GradientDrawable();
            bg.setCornerRadius(dp(12));
            bg.setColor(0xFF1B232B);
            card.setBackground(bg);

            LinearLayout top = new LinearLayout(activity);
            top.setGravity(Gravity.CENTER_VERTICAL);
            TextView name = text(boss.name, 16, TEXT);
            name.setTypeface(Typeface.DEFAULT_BOLD);
            top.addView(name, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1));
            top.addView(text(boss.respawnMinutes + " min" + (boss.windowMinutes > 0
                    ? " + " + boss.windowMinutes + " min window" : ""), 12, DIM));
            card.addView(top);
            TextView status = text("", 14, DIM);
            bossStatus.put(boss, status);
            card.addView(status);

            LinearLayout actions = new LinearLayout(activity);
            actions.addView(button("Killed now", true, () -> {
                ShaderFxBossTimers.killed(boss);
                updateBossStatus();
            }));
            actions.addView(button("Clear", false, () -> {
                ShaderFxBossTimers.clear(boss);
                updateBossStatus();
            }));
            actions.addView(button("Delete", false, () -> {
                ShaderFxBossTimers.remove(boss);
                rebuild();
            }));
            card.addView(actions);

            LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(
                    ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
            lp.topMargin = dp(8);
            root.addView(card, lp);
        }
        updateBossStatus();

        section(root, "Add a boss");
        EditText name = input("Boss name", false);
        root.addView(name);
        LinearLayout numbers = new LinearLayout(activity);
        EditText respawn = input("Respawn (min)", true);
        EditText window = input("Window (min, optional)", true);
        LinearLayout.LayoutParams half = new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1);
        half.rightMargin = dp(6);
        numbers.addView(respawn, half);
        numbers.addView(window, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1));
        root.addView(numbers);
        TextView add = button("Add boss", true, () -> {
            String n = name.getText().toString().trim();
            int r = (int) parse(respawn.getText().toString().trim(), 0);
            if (n.isEmpty() || r <= 0) {
                Toast.makeText(activity, "Enter a name and a respawn time in minutes", Toast.LENGTH_SHORT).show();
                return;
            }
            ShaderFxBossTimers.add(n, r, (int) parse(window.getText().toString().trim(), 0));
            rebuild();
        });
        root.addView(add);
        root.addView(note("Tap \"Killed now\" when the boss dies. The window is the extra time it can take to "
                + "appear after the respawn time. You get an in-game alert when the window opens and closes.\n"
                + "Saved in Download/ShaderFx/boss_timers.txt"));
    }

    private void updateBossStatus() {
        for (Map.Entry<ShaderFxBossTimers.Boss, TextView> e : bossStatus.entrySet()) {
            TextView t = e.getValue();
            t.setText(ShaderFxBossTimers.status(e.getKey()));
            int state = ShaderFxBossTimers.state(e.getKey());
            t.setTextColor(state == 2 ? 0xFF81C784 : state == 1 ? ACCENT : DIM);
        }
    }


    private void buildDiscordTab(LinearLayout root) {
        ShaderFxDiscord.init(activity);
        section(root, "Discord");
        if (!ShaderFxDiscord.hasToken()) {
            root.addView(note("Reads one Discord channel and shows its messages while you play. Read only: "
                    + "it never posts or changes anything.\n\n"
                    + "It logs in with your own account token. That is against Discord's terms and Discord "
                    + "can disable the account - a separate account that's only in that server is safest.\n\n"
                    + "Your token gives full control of the account: never share it. It is stored only in "
                    + "this app's private storage and only sent to discord.com. Changing your Discord "
                    + "password makes it stop working."));
            EditText token = input("Discord account token", false);
            token.setInputType(InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_VARIATION_PASSWORD);
            root.addView(token);
            root.addView(button(discordLoading ? "Checking…" : "Log in", true, () -> {
                String t = token.getText().toString().trim();
                if (t.isEmpty() || discordLoading) return;
                discordLoading = true;
                discordError = null;
                ShaderFxDiscord.setToken(t);
                ShaderFxDiscord.verify((name, error) -> {
                    discordLoading = false;
                    if (error != null) {
                        ShaderFxDiscord.logout();
                        discordError = error;
                    }
                    rebuildIfShowing();
                });
                rebuild();
            }));
            if (discordError != null) root.addView(text(discordError, 13, 0xFFFF6B6B));
            return;
        }

        LinearLayout account = new LinearLayout(activity);
        account.setGravity(Gravity.CENTER_VERTICAL);
        String user = ShaderFxDiscord.user();
        account.addView(text(user.isEmpty() ? "Logged in" : "Logged in as " + user, 15, TEXT),
                new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1));
        account.addView(button("Log out", false, () -> {
            ShaderFxDiscord.logout();
            discordGuilds = discordChannels = null;
            discordError = null;
            rebuild();
        }));
        root.addView(account);
        root.addView(switchRow("Show channel messages in game", ShaderFxDiscord.enabled(), ShaderFxDiscord::setEnabled));
        String bridge;
        try {
            bridge = ShaderFxNative.chatBridgeStatus();
        } catch (Throwable e) {
            bridge = "off: ShaderFx not loaded";
        }
        root.addView(text("Game chat: " + ("ready".equals(bridge) ? "connected"
                : "starting".equals(bridge) ? "starting…" : bridge), 13,
                "ready".equals(bridge) ? 0xFF81C784 : bridge.startsWith("off") ? 0xFFFF6B6B : DIM));
        List<String> channelNames = Arrays.asList("System", "Clan", "Group", "Global", "Local");
        List<String> channelKeys = Arrays.asList("SYSTEM", "GUILD", "TEAM", "GLOBAL", "LOCAL");
        int current = Math.max(0, channelKeys.indexOf(ShaderFxDiscord.chatChannel()));
        root.addView(chooser("Show in game chat channel", channelNames, channelNames.get(current),
                name -> ShaderFxDiscord.setChatChannel(channelKeys.get(channelNames.indexOf(name)))));
        root.addView(note("Uses that channel's colour. If you hide a channel in the game's chat settings, "
                + "Discord lines in it are hidden too."));

        section(root, "Channel");
        String guild = ShaderFxDiscord.guildName();
        String channel = ShaderFxDiscord.channelName();
        root.addView(text("Server: " + (guild.isEmpty() ? "none" : guild), 15, TEXT));
        if (discordGuilds == null) {
            root.addView(button(discordLoading ? "Loading…" : "Choose server", guild.isEmpty(), () -> {
                if (discordLoading) return;
                discordLoading = true;
                ShaderFxDiscord.guilds((items, error) -> {
                    discordLoading = false;
                    discordGuilds = items;
                    discordError = error;
                    rebuildIfShowing();
                });
                rebuild();
            }));
        } else {
            root.addView(itemList(discordGuilds, ShaderFxDiscord.guildId(), item -> {
                ShaderFxDiscord.setGuild(item);
                discordGuilds = null;
                discordChannels = null;
                loadChannels(item.id);
            }));
        }
        if (!guild.isEmpty()) {
            root.addView(text("Channel: " + (channel.isEmpty() ? "none" : "#" + channel), 15, TEXT));
            if (discordChannels == null) {
                root.addView(button(discordLoading ? "Loading…" : "Choose channel", channel.isEmpty(),
                        () -> loadChannels(ShaderFxDiscord.guildId())));
            } else {
                root.addView(itemList(discordChannels, ShaderFxDiscord.channelId(), item -> {
                    ShaderFxDiscord.setChannel(item);
                    discordChannels = null;
                    rebuild();
                }));
            }
        }
        if (discordError != null) root.addView(text(discordError, 13, 0xFFFF6B6B));

        section(root, "Latest messages");
        discordStatus = text("", 13, DIM);
        root.addView(discordStatus);
        discordRecent = text("", 14, TEXT);
        discordRecent.setPadding(0, dp(4), 0, 0);
        root.addView(discordRecent);
        updateDiscordViews();
        root.addView(note("Checks for new messages every 5 seconds while the game is open, and stops when "
                + "the game goes to the background."));
    }

    private void loadChannels(String guildId) {
        if (discordLoading) return;
        discordLoading = true;
        ShaderFxDiscord.channels(guildId, (items, error) -> {
            discordLoading = false;
            discordChannels = items;
            discordError = error;
            rebuildIfShowing();
        });
        rebuild();
    }

    private interface IntListener {
        void on(int value);
    }

    private View msField(String label, int value, IntListener listener) {
        LinearLayout column = new LinearLayout(activity);
        column.setOrientation(LinearLayout.VERTICAL);
        column.setPadding(0, dp(4), 0, 0);
        column.addView(text(label, 13, DIM));
        EditText field = input("ms", true);
        field.setText(String.valueOf(value));
        field.addTextChangedListener(new android.text.TextWatcher() {
            @Override
            public void beforeTextChanged(CharSequence s, int start, int count, int after) {
            }

            @Override
            public void onTextChanged(CharSequence s, int start, int before, int count) {
            }

            @Override
            public void afterTextChanged(android.text.Editable s) {
                int v;
                try {
                    v = Integer.parseInt(s.toString().trim());
                } catch (NumberFormatException e) {
                    return;
                }
                listener.on(Math.max(10, Math.min(600_000, v)));
                ShaderFxMacro.changed();
            }
        });
        column.addView(field);
        return column;
    }

    private void rebuildIfShowing() {
        if (dialog != null && dialog.isShowing()) rebuild();
    }

    private void updateDiscordViews() {
        if (discordStatus == null || discordRecent == null) return;
        String status = ShaderFxDiscord.status();
        discordStatus.setText(status.isEmpty() ? (ShaderFxDiscord.channelId().isEmpty()
                ? "Pick a channel to start" : "Connecting…") : status);
        StringBuilder lines = new StringBuilder();
        List<ShaderFxDiscord.Message> recent = ShaderFxDiscord.recent();
        for (int i = Math.max(0, recent.size() - 8); i < recent.size(); i++) {
            ShaderFxDiscord.Message m = recent.get(i);
            if (lines.length() > 0) lines.append('\n');
            lines.append(m.author).append(": ").append(m.text);
        }
        discordRecent.setText(lines.length() == 0 ? "No messages yet" : lines);
    }

    private View itemList(List<ShaderFxDiscord.Item> items, String selectedId, ItemListener listener) {
        LinearLayout column = new LinearLayout(activity);
        column.setOrientation(LinearLayout.VERTICAL);
        column.setPadding(0, dp(4), 0, dp(4));
        if (items.isEmpty()) column.addView(note("Nothing to choose from."));
        for (ShaderFxDiscord.Item item : items) {
            boolean on = item.id.equals(selectedId);
            TextView row = text(item.name, 15, on ? ACCENT : TEXT);
            row.setPadding(dp(12), dp(10), dp(12), dp(10));
            GradientDrawable bg = new GradientDrawable();
            bg.setCornerRadius(dp(10));
            bg.setColor(on ? 0xFF1E3A4A : 0xFF1B232B);
            row.setBackground(bg);
            row.setOnClickListener(v -> listener.on(item));
            LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(
                    ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
            lp.topMargin = dp(4);
            column.addView(row, lp);
        }
        return column;
    }

    private interface ItemListener {
        void on(ShaderFxDiscord.Item item);
    }


    private void buildTapperTab(LinearLayout root) {
        List<ShaderFxMacro.Step> steps = ShaderFxMacro.steps();
        ShaderFxMacro.showMarkers(activity);
        section(root, "Auto clicker");
        if (ShaderFxMacro.isRunning()) {
            root.addView(button("■ Stop", true, () -> {
                ShaderFxMacro.stop();
                rebuild();
            }));
        } else {
            root.addView(button("▶ Start", true, () -> {
                if (steps.isEmpty()) {
                    Toast.makeText(activity, "Add at least one click point first", Toast.LENGTH_SHORT).show();
                    return;
                }
                dialog.dismiss();
                ShaderFxMacro.start(activity);
            }));
        }
        int loops = ShaderFxMacro.loops();
        root.addView(chooser("Repeat", Arrays.asList("Until stopped", "1", "5", "10", "50", "100"),
                loops == 0 ? "Until stopped" : String.valueOf(loops),
                v -> ShaderFxMacro.setLoops("Until stopped".equals(v) ? 0 : Integer.parseInt(v))));

        section(root, "Click points (clicked in order)");
        if (steps.isEmpty()) root.addView(note("No click points yet."));
        for (int i = 0; i < steps.size(); i++) {
            ShaderFxMacro.Step step = steps.get(i);
            LinearLayout row = new LinearLayout(activity);
            row.setGravity(Gravity.CENTER_VERTICAL);
            row.setPadding(0, dp(10), 0, 0);
            TextView label = text(String.format(Locale.ROOT, "Point %d  ·  at %.0f%%, %.0f%%", i + 1,
                    step.x * 100, step.y * 100), 15, TEXT);
            label.setTypeface(Typeface.DEFAULT_BOLD);
            row.addView(label, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1));
            row.addView(button("Remove", false, () -> {
                ShaderFxMacro.removeStep(step);
                rebuild();
            }));
            root.addView(row);
            LinearLayout times = new LinearLayout(activity);
            LinearLayout.LayoutParams half = new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1);
            half.rightMargin = dp(8);
            times.addView(msField("Press (ms)", step.holdMs, v -> step.holdMs = v), half);
            times.addView(msField("Pause after (ms)", step.delayMs, v -> step.delayMs = v),
                    new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1));
            root.addView(times);
        }

        LinearLayout actions = new LinearLayout(activity);
        actions.setPadding(0, dp(8), 0, 0);
        actions.addView(button("+ Add click point", true, () -> {
            if (ShaderFxMacro.isRunning()) return;
            ShaderFxMacro.capture((x, y) -> {
                ShaderFxMacro.addStep(x, y);
                sTab = TAB_TAPPER;
                activity.runOnUiThread(() -> new ShaderFxMenu(activity).show());
            });
            dialog.dismiss();
            Toast.makeText(activity, "Tap the spot the auto clicker should click", Toast.LENGTH_LONG).show();
        }));
        if (!steps.isEmpty()) {
            actions.addView(button("Clear all", false, () -> {
                ShaderFxMacro.clear();
                rebuild();
            }));
        }
        root.addView(actions);
        root.addView(note("While it runs, tap the floating bar or tap with 3 fingers to stop. It also stops "
                + "when the game goes to the background.\nSaved in Download/ShaderFx/macro.txt"));
    }

    private void updateStats() {
        if (dialog == null || !dialog.isShowing()) return;
        updateBossStatus();
        updateDiscordViews();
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

    private View tabBar(List<String> tabs, String selected, StringListener listener) {
        LinearLayout column = new LinearLayout(activity);
        column.setOrientation(LinearLayout.VERTICAL);
        LinearLayout row = new LinearLayout(activity);
        for (String tab : tabs) {
            boolean on = tab.equals(selected);
            LinearLayout cell = new LinearLayout(activity);
            cell.setOrientation(LinearLayout.VERTICAL);
            cell.setGravity(Gravity.CENTER_HORIZONTAL);
            TextView label = text(tab, 15, on ? ACCENT : DIM);
            label.setGravity(Gravity.CENTER);
            label.setPadding(dp(4), dp(10), dp(4), dp(8));
            if (on) label.setTypeface(Typeface.DEFAULT_BOLD);
            cell.addView(label, new LinearLayout.LayoutParams(
                    ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));
            View underline = new View(activity);
            underline.setBackgroundColor(on ? ACCENT : 0x00000000);
            cell.addView(underline, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, dp(3)));
            if (!on) cell.setOnClickListener(v -> listener.on(tab));
            row.addView(cell, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1));
        }
        column.addView(row);
        View divider = new View(activity);
        divider.setBackgroundColor(CHIP);
        column.addView(divider, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, dp(1)));
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        lp.topMargin = dp(8);
        column.setLayoutParams(lp);
        return column;
    }

    private TextView button(String label, boolean primary, Runnable action) {
        TextView c = chip(label, primary);
        c.setOnClickListener(v -> action.run());
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        lp.rightMargin = dp(6);
        lp.topMargin = dp(6);
        c.setLayoutParams(lp);
        return c;
    }

    private EditText input(String hint, boolean number) {
        EditText e = new EditText(activity);
        e.setHint(hint);
        e.setHintTextColor(DIM);
        e.setTextColor(TEXT);
        e.setTextSize(TypedValue.COMPLEX_UNIT_SP, 15);
        e.setSingleLine(true);
        e.setInputType(number ? InputType.TYPE_CLASS_NUMBER : InputType.TYPE_CLASS_TEXT);
        e.setPadding(dp(12), dp(8), dp(12), dp(8));
        GradientDrawable d = new GradientDrawable();
        d.setCornerRadius(dp(10));
        d.setColor(CHIP);
        e.setBackground(d);
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        lp.topMargin = dp(6);
        e.setLayoutParams(lp);
        return e;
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
