package top.niunaijun.blackbox.closecode;

import android.app.Activity;
import android.content.Context;
import android.graphics.Canvas;
import android.graphics.LinearGradient;
import android.graphics.Paint;
import android.graphics.RectF;
import android.graphics.Shader;
import android.graphics.Typeface;
import android.os.SystemClock;
import android.view.Choreographer;
import android.view.MotionEvent;
import android.view.View;
import android.view.ViewGroup;

import java.util.ArrayList;
import java.util.Collections;
import java.util.List;
import java.util.Locale;
import java.util.Map;

/**
 * Addons overlay: nameplates over mobs / players and a damage meter, drawn on top of the game.
 * The data comes from the native side (ShaderFxNative.addonFrame, built on the game's main
 * thread from its own entity lists and damage reports); this view only draws it. Touches pass
 * through to the game except on the damage meter (drag to move it, tap its title to switch
 * between the current fight and overall, tap the reset mark to clear it).
 *
 * Look: nameplates follow the classic WoW nameplate addon layout (bar with the health % inside,
 * name below, level at the top right, target glow + corner brackets, other plates dimmed in
 * combat); the meter follows the classic damage meter window (toolbar with mode, segment and
 * timer, class-coloured bars, "rank. name" left, "total (dps, %)" right). Drawn by our own code.
 */
final class ShaderFxAddons extends View implements Choreographer.FrameCallback {

    static void attach(Activity activity) {
        try {
            ViewGroup content = activity.findViewById(android.R.id.content);
            if (content == null) return;
            for (int i = 0; i < content.getChildCount(); i++) {
                if (content.getChildAt(i) instanceof ShaderFxAddons) return;
            }
            content.addView(new ShaderFxAddons(activity), new ViewGroup.LayoutParams(
                    ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));
        } catch (Throwable ignored) {  // the game runs on without the overlay
        }
    }

    // ---- colours ------------------------------------------------------------------------------
    private static final int HOSTILE = 0xFFEA2112;
    private static final int HOSTILE_IDLE = 0xFFB51A10;   // not fighting anyone yet
    private static final int FRIENDLY = 0xFF06D206;
    private static final int NEUTRAL = 0xFFECCC44;
    private static final int PARTY = 0xFF36C95A;
    private static final int PLAYER = 0xFF4A90E2;
    private static final int BAR_BG = 0xE31D1D1D;
    private static final int BORDER = 0xD4000000;
    private static final int TARGET_GLOW = 0xBF0085FF;
    private static final int METER_BG = 0xB03E3C42;
    private static final int METER_TOOLBAR = 0xCC1E1E22;
    private static final int TEXT = 0xFFFFFFFF;
    private static final int TEXT_DIM = 0xFFB8BCC2;

    /** Class colours, by the game's own class names. */
    static int classColor(String cls) {
        if (cls == null) return 0xFF8C8C8C;
        String c = cls.toLowerCase(Locale.ROOT);
        if (c.contains("warrior")) return 0xFFC69B6D;
        if (c.contains("rogue")) return 0xFFFFF468;
        if (c.contains("ranger")) return 0xFFAAD372;
        if (c.contains("druid")) return 0xFFFF7C0A;
        if (c.contains("mage")) return 0xFF3FC7EB;
        return 0xFF8C8C8C;
    }

    // ---- data from native -----------------------------------------------------------------------
    private static final class Plate {
        char kind;       // E enemy, N friendly NPC, F other player, G party member
        float x, y, dist, hp;
        int level;
        int aggro;       // enemies: 3 on you, 2 on you but slipping, 1 you're about to pull it, 4 on someone else
        boolean combat, target;
        String cls, name;
        final List<Aura> auras = new ArrayList<>();
    }

    /** A status effect on an enemy (DoT, stun, debuff, buff ...). */
    private static final class Aura {
        String type, name;
        float left, duration, amount;
        int icon;
    }

    private static final class Row {
        String name, cls;
        long total;
        int hits, crits;
        boolean me;
    }

    /** A party frame: you or a party member (healing addon). */
    private static final class Member {
        boolean me, inRange, combat, empty;  // empty: a raid slot kept free so others don't move
        String cls, name;
        String banned;  // Epona ban list: why, or null
        List<String> noRoll;  // Epona No Roll check: why, or null (ShaderFxRoll)
        int level, id;
        int aggro, aggroCount;  // 3 a monster is on them, 2 about to lose it, 1 about to pull it; how many
        float hp, energy;
        final List<Aura> auras = new ArrayList<>();
        final RectF rect = new RectF();  // where its frame was drawn (for taps)
    }

    private final List<Member> party = new ArrayList<>();
    private int noteId = -1;          // "Out of range" / "Other zone" shown briefly on a frame after a tap
    private String noteText;
    private boolean noteSeen;
    private boolean partyOn;
    private float partyX = 0.22f, partyY = 0.56f;
    private final RectF partyHeader = new RectF();

    private final List<Plate> plates = new ArrayList<>();
    private final List<Row>[] rows = new List[]{new ArrayList<Row>(), new ArrayList<Row>()};
    private final float[] segDur = new float[2];
    private final long[] segTotal = new long[2];
    private boolean fightActive, inWorld, meInCombat;

    // ---- settings -----------------------------------------------------------------------------
    private boolean platesOn, meterOn;
    private float plateDistance = 40f;
    private float meterX = 0.02f, meterY = 0.30f;  // top-left corner, as a share of the screen
    private int segment;                           // 0 = current fight, 1 = overall
    private long nextConfigRead;

    // ---- drawing ------------------------------------------------------------------------------
    private float dp;              // density x the size of the addon being drawn
    private float platesDp, meterDp, partyDp, raidDp;  // each addon's own size setting
    private final float density;
    private boolean raid;          // party frames in raid mode (a grid of everyone around you)
    private boolean healMode;      // the meter shows healing done
    private boolean raidEffects = true;  // effect icons in the raid grid cells
    // aggro on the frames (addon_aggro*): which frames, early warnings, count badge, flash, tank mode
    private boolean aggroOn = true, aggroPlates = true, aggroParty, aggroWarn = true, aggroCount = true, aggroTankMe;
    private static final int AGGRO_RED = 0xFFE53935;
    // timers panel (addon_timer*): off until switched on
    private boolean timerOn, bossTimersOn;
    private boolean bansOn;  // Community page: Epona picked and "Banned players" on
    private boolean chatRollsOn;  // and "Mark their rolls in chat" on
    private String chatSent;  // the flag list last handed to the chat hook
    private boolean rollOn;  // Community page: Epona picked and "No Roll check" on
    private String rollSent;  // the watch list last handed to the game side
    private float timerX = 0.70f, timerY = 0.20f, timerDp;
    private final RectF timerRect = new RectF(), timerPauseRect = new RectF(), timerResetRect = new RectF();
    private final List<RectF> timerRows = new ArrayList<>();
    private final List<Integer> timerIndex = new ArrayList<>();  // panel row -> timer in the full list
    private int timerShown, timerPage, timerPages;
    private final List<Integer> checkedTimers = new ArrayList<>();
    private final RectF pageButton = new RectF();
    private final android.graphics.Path iconPath = new android.graphics.Path();
    private static final class TimerStyle {
        long seconds = -1;
        String label;
        int color;
        float y, height;
        LinearGradient gradient;
    }
    private final List<TimerStyle> styles = new ArrayList<>();
    private static final int TIMER_PAUSED = 0xFFFFD54A, TIMER_IDLE = 0xFF2A2A2E, TIMER_DONE = 0xFF7A1F1C,
            TIMER_READY = 0xFFFF6B5E, TIMER_WINDOW = 0xFFC98A12;
    private final Paint fill = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint stroke = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint text = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final RectF rect = new RectF();
    private final RectF meterRect = new RectF();
    private final RectF resetRect = new RectF();
    private final Typeface narrow = Typeface.create("sans-serif-condensed", Typeface.NORMAL);
    private final Typeface narrowBold = Typeface.create("sans-serif-condensed", Typeface.BOLD);
    private boolean running;

    private ShaderFxAddons(Context context) {
        super(context);
        density = context.getResources().getDisplayMetrics().density;
        dp = platesDp = meterDp = partyDp = raidDp = timerDp = density;
        stroke.setStyle(Paint.Style.STROKE);
        setWillNotDraw(false);
        setClickable(false);
        setFocusable(false);
    }

    // For the Performance page: processor time used here since the page last asked (UI thread only)
    static boolean sMeasure;
    private static final int PERF_PLATES = 0, PERF_METER = 1, PERF_PARTY = 2, PERF_TIMER = 3, PERF_SHARED = 4;
    private static final long[] sPerf = new long[5];

    static double[] takePerf() {  // milliseconds, in the order above
        double[] ms = new double[sPerf.length];
        for (int i = 0; i < ms.length; i++) {
            ms[i] = sPerf[i] / 1e6;
            sPerf[i] = 0;
        }
        return ms;
    }

    private static long spent(int part, long since) {
        if (!sMeasure) return 0;
        long now = android.os.Debug.threadCpuTimeNanos();
        sPerf[part] += now - since;
        return now;
    }

    @Override
    protected void onAttachedToWindow() {
        super.onAttachedToWindow();
        running = true;
        Choreographer.getInstance().postFrameCallback(this);
    }

    @Override
    protected void onDetachedFromWindow() {
        running = false;
        Choreographer.getInstance().removeFrameCallback(this);
        super.onDetachedFromWindow();
    }

    private int lastVersion = -1;
    private long nextDraw;

    @Override
    public void doFrame(long frameTimeNanos) {
        if (!running) return;
        Choreographer.getInstance().postFrameCallback(this);
        long began = sMeasure ? android.os.Debug.threadCpuTimeNanos() : 0;
        long now = SystemClock.uptimeMillis();
        if (now >= nextConfigRead) {
            nextConfigRead = now + 1000;
            readConfig();
        }
        if (timerOn) ShaderFxTimers.tick(System.currentTimeMillis());
        boolean had = !plates.isEmpty() || !rows[0].isEmpty() || !rows[1].isEmpty() || !party.isEmpty() || inWorld;
        if (!platesOn && !meterOn && !partyOn && !timerOn && !rollOn) {
            if (had) {
                plates.clear();
                rows[0].clear();
                rows[1].clear();
                party.clear();
                inWorld = false;
                invalidate();
            }
            return;
        }
        String frame;
        try {
            // Draw when the game made a new frame, not at every refresh of a faster screen. Now and then anyway:
            // things that blink or count down, and a game that stopped.
            int version = ShaderFxNative.addonVersion();
            if (version == lastVersion && now < nextDraw) return;
            lastVersion = version;
            nextDraw = now + (timerOn ? 50 : 200);
            frame = ShaderFxNative.addonFrame();
        } catch (Throwable t) {
            return;
        }
        parse(frame);
        invalidate();
        spent(PERF_SHARED, began);
    }

    private void readConfig() {
        Map<String, String> cfg = ShaderFxFiles.readConfig();
        platesOn = !"0".equals(cfg.get("addon_nameplates"));  // addons are on unless switched off
        meterOn = !"0".equals(cfg.get("addon_meter"));
        partyOn = !"0".equals(cfg.get("addon_party"));
        healMode = "healing".equals(cfg.get("addon_meter_mode"));
        raidEffects = !"0".equals(cfg.get("addon_raid_effects"));
        aggroOn = !"0".equals(cfg.get("addon_aggro"));
        aggroPlates = !"0".equals(cfg.get("addon_aggro_plates"));
        aggroParty = "1".equals(cfg.get("addon_aggro_party"));  // frames: off unless switched on
        aggroWarn = !"0".equals(cfg.get("addon_aggro_warn"));
        aggroCount = !"0".equals(cfg.get("addon_aggro_count"));
        aggroTankMe = "1".equals(cfg.get("addon_aggro_tank"));
        timerOn = "1".equals(cfg.get("addon_timer"));
        bossTimersOn = "1".equals(cfg.get("addon_timer_boss"));  // off unless switched on
        boolean epona = "epona".equals(cfg.get("community_server"));
        bansOn = epona && !"0".equals(cfg.get("community_bans"));
        rollOn = epona && !"0".equals(cfg.get("community_noroll"));
        chatRollsOn = (bansOn || rollOn) && !"0".equals(cfg.get("community_chat_rolls"));
        long nowUp = SystemClock.uptimeMillis();
        String watch = rollOn ? ShaderFxRoll.watchSpec(nowUp) : "";
        if (!watch.equals(rollSent)) {
            try {
                ShaderFxNative.addonRollWatch(watch);
                rollSent = watch;
            } catch (Throwable ignored) {
                // native side not there: try again next time
            }
        }
        // No Roll first, so a banned player's line says [BANNED] (the later entry wins)
        String flags = !chatRollsOn ? "" : (rollOn ? ShaderFxRoll.chatFlags(nowUp) : "")
                + (bansOn ? ShaderFxCommunity.chatFlags(nowUp) : "");
        if (!flags.equals(chatSent)) {
            try {
                ShaderFxNative.addonChatFlags(flags);
                chatSent = flags;
            } catch (Throwable ignored) {
                // native side not there: try again next time
            }
        }
        if (dragging != 4) {
            timerX = clamp(parse(cfg.get("addon_timer_x"), timerX), 0f, 0.95f);
            timerY = clamp(parse(cfg.get("addon_timer_y"), timerY), 0f, 0.95f);
        }
        if (dragging != 2) {
            partyX = clamp(parse(cfg.get("addon_party_x"), partyX), 0f, 0.95f);
            partyY = clamp(parse(cfg.get("addon_party_y"), partyY), 0f, 0.95f);
        }
        plateDistance = parse(cfg.get("addon_plate_distance"), 40f);
        float base = parse(cfg.get("addon_ui_scale"), 1f);  // the old shared size: each addon's default
        platesDp = density * clamp(parse(cfg.get("addon_plates_scale"), base), 0.5f, 2.5f);
        meterDp = density * clamp(parse(cfg.get("addon_meter_scale"), base), 0.5f, 2.5f);
        partyDp = density * clamp(parse(cfg.get("addon_party_scale"), base), 0.5f, 2.5f);
        raidDp = density * clamp(parse(cfg.get("addon_raid_scale"), base), 0.5f, 2.5f);
        timerDp = density * clamp(parse(cfg.get("addon_timer_scale"), base), 0.5f, 2.5f);
        if (dragging != 1) {
            meterX = clamp(parse(cfg.get("addon_meter_x"), meterX), 0f, 0.95f);
            meterY = clamp(parse(cfg.get("addon_meter_y"), meterY), 0f, 0.95f);
        }
        String seg = cfg.get("addon_meter_segment");
        if (seg != null) segment = "1".equals(seg) ? 1 : 0;
    }

    private void parse(String frame) {
        plates.clear();
        rows[0].clear();
        rows[1].clear();
        party.clear();
        raid = false;
        Member lastMember = null;
        noteSeen = false;
        inWorld = false;
        meInCombat = false;
        if (frame == null) return;
        Plate last = null;
        for (String line : frame.split("\n")) {
            if (line.length() < 2) continue;
            String[] f = line.split("\\|", -1);
            try {
                switch (f[0]) {
                    case "G":
                        raid = true;
                        break;
                    case "E": {  // an empty raid slot
                        Member e = new Member();
                        e.empty = true;
                        e.id = -1;
                        e.name = "";
                        party.add(e);
                        lastMember = null;
                        break;
                    }
                    case "W":
                        inWorld = true;
                        meInCombat = f.length > 2 && "1".equals(f[2]);
                        break;
                    case "P":
                        if (f.length < 11) break;
                        Plate p = new Plate();
                        p.kind = f[1].charAt(0);
                        p.x = Float.parseFloat(f[2]);
                        p.y = Float.parseFloat(f[3]);
                        p.dist = Float.parseFloat(f[4]);
                        p.hp = Float.parseFloat(f[5]);
                        p.level = Integer.parseInt(f[6]);
                        p.combat = "1".equals(f[7]);
                        p.target = "1".equals(f[8]);
                        p.cls = f[9];
                        p.name = f[10];
                        plates.add(p);
                        last = p;
                        break;
                    case "Q":  // aggro of the enemy plate above, seen from you
                        if (f.length < 2 || last == null) break;
                        last.aggro = Integer.parseInt(f[1]);
                        break;
                    case "A":
                        if (f.length < 7 || last == null) break;
                        Aura a = new Aura();
                        a.type = f[1];
                        a.left = Float.parseFloat(f[2]);
                        a.duration = Float.parseFloat(f[3]);
                        a.amount = Float.parseFloat(f[4]);
                        a.icon = Integer.parseInt(f[5]);
                        a.name = f[6];
                        last.auras.add(a);
                        break;
                    case "R":  // party frame: me|class|level|health|energy|in range|combat|id|name
                        if (f.length < 10) break;
                        Member m = new Member();
                        m.me = "1".equals(f[1]);
                        m.cls = f[2];
                        m.level = Integer.parseInt(f[3]);
                        m.hp = Float.parseFloat(f[4]);
                        m.energy = Float.parseFloat(f[5]);
                        m.inRange = "1".equals(f[6]);
                        m.combat = "1".equals(f[7]);
                        m.id = Integer.parseInt(f[8]);
                        m.name = f[9];
                        if (bansOn) m.banned = ShaderFxCommunity.banReason(m.name, SystemClock.uptimeMillis());
                        if (rollOn) m.noRoll = ShaderFxRoll.reasons(m.name, SystemClock.uptimeMillis());
                        party.add(m);
                        lastMember = m;
                        break;
                    case "T":  // aggro on the party member above: state|monsters on them
                        if (f.length < 3 || lastMember == null) break;
                        lastMember.aggro = Integer.parseInt(f[1]);
                        lastMember.aggroCount = Integer.parseInt(f[2]);
                        break;
                    case "XT":  // the No Roll check: a scan of the boss and the players near you
                    case "XA":
                    case "XB":
                    case "XG":
                    case "XI":
                    case "XE":
                        if (rollOn) ShaderFxRoll.line(f, SystemClock.uptimeMillis());
                        break;
                    case "K":  // a mob died in front of you: its template id (a boss starts its timer)
                        if (f.length >= 2 && timerOn && bossTimersOn)
                            ShaderFxBosses.killed(Integer.parseInt(f[1].trim()), System.currentTimeMillis());
                        break;
                    case "N":  // a selection that didn't happen: id|reason
                        if (f.length < 3) break;
                        noteId = Integer.parseInt(f[1]);
                        noteText = f[2];
                        noteSeen = true;
                        break;
                    case "B":  // an effect on the party member above
                        if (f.length < 7 || lastMember == null) break;
                        Aura b = new Aura();
                        b.type = f[1];
                        b.left = Float.parseFloat(f[2]);
                        b.duration = Float.parseFloat(f[3]);
                        b.amount = Float.parseFloat(f[4]);
                        b.icon = Integer.parseInt(f[5]);
                        b.name = f[6];
                        lastMember.auras.add(b);
                        break;
                    case "M":
                        if (f.length < 5) break;
                        int s = Integer.parseInt(f[1]);
                        segDur[s] = Float.parseFloat(f[2]);
                        segTotal[s] = Long.parseLong(f[3]);
                        if (s == 0) fightActive = "1".equals(f[4]);
                        break;
                    case "C":
                        if (f.length < 8) break;
                        Row r = new Row();
                        r.me = "1".equals(f[2]);
                        r.total = Long.parseLong(f[3]);
                        r.hits = Integer.parseInt(f[4]);
                        r.crits = Integer.parseInt(f[5]);
                        r.cls = f[6];
                        r.name = f[7];
                        rows[Integer.parseInt(f[1]) == 1 ? 1 : 0].add(r);
                        break;
                    default:
                        break;
                }
            } catch (RuntimeException ignored) {
                // a malformed line: skip it
            }
        }
    }

    @Override
    protected void onDraw(Canvas canvas) {
        int w = getWidth(), h = getHeight();
        long t = sMeasure ? android.os.Debug.threadCpuTimeNanos() : 0;
        if (platesOn) {
            dp = platesDp;
            // far ones first so near plates draw on top; the target last of all
            Collections.sort(plates, (a, b) -> a.target != b.target ? (a.target ? 1 : -1) : Float.compare(b.dist, a.dist));
            boolean anyTarget = false;
            for (Plate p : plates) anyTarget |= p.target;
            for (Plate p : plates) drawPlate(canvas, p, w, h, anyTarget && meInCombat && !p.target);
            t = spent(PERF_PLATES, t);
        }
        if (meterOn && inWorld) {
            dp = meterDp;
            drawMeter(canvas, w, h);
            t = spent(PERF_METER, t);
        }
        if (partyOn && inWorld && !party.isEmpty()) {
            dp = raid ? raidDp : partyDp;
            if (raid) drawRaid(canvas, w, h);
            else drawParty(canvas, w, h);
            t = spent(PERF_PARTY, t);
        }
        if (timerOn && inWorld) {
            dp = timerDp;
            drawTimers(canvas, w, h);
            spent(PERF_TIMER, t);
        }
    }

    // ---- nameplates -----------------------------------------------------------------------------
    // (cx, cy) is where the game draws this character's own name. The bar is centred there:
    // health % inside the bar, name below it, level at its top right.
    private void drawPlate(Canvas c, Plate p, int w, int h, boolean dimmed) {
        float near = clamp(1.1f - p.dist / Math.max(10f, plateDistance) * 0.35f, 0.75f, 1.1f);
        float s = dp * near;
        float cx = p.x * w, cy = p.y * h;
        int alpha = dimmed ? 153 : 255;  // others at 60% while you fight your target
        boolean bar = p.kind != 'N' && p.hp >= 0;
        boolean big = p.combat || p.target;
        float bw = (big ? 108 : 100) * s, bh = (big ? 13 : 10) * s;
        float left = cx - bw / 2, top = cy - bh / 2;

        int color;
        int threat = p.kind == 'E' ? plateAggroColor(p) : 0;
        if (threat != 0) color = threat;
        else if (p.kind == 'E') color = p.combat ? HOSTILE : HOSTILE_IDLE;
        else if (p.kind == 'G') color = PARTY;
        else if (p.kind == 'F') color = p.cls != null && !p.cls.isEmpty() ? classColor(p.cls) : PLAYER;
        else color = FRIENDLY;

        if (bar) {
            if (p.target) {  // soft glow behind the bar
                rect.set(left - 4 * s, top - 3 * s, left + bw + 4 * s, top + bh + 3 * s);
                fill.setShader(null);
                fill.setColor(withAlpha(TARGET_GLOW, alpha));
                c.drawRoundRect(rect, 4 * s, 4 * s, fill);
            }
            // background, fill (with a light top-to-bottom shade), border
            rect.set(left, top, left + bw, top + bh);
            fill.setShader(null);
            fill.setColor(withAlpha(BAR_BG, alpha));
            c.drawRect(rect, fill);
            if (p.hp > 0) {
                rect.set(left, top, left + bw * p.hp, top + bh);
                fill.setShader(new LinearGradient(0, top, 0, top + bh, shade(color, 1.18f), shade(color, 0.78f),
                        Shader.TileMode.CLAMP));
                fill.setAlpha(alpha);
                c.drawRect(rect, fill);
                fill.setShader(null);
            }
            rect.set(left, top, left + bw, top + bh);
            stroke.setColor(withAlpha(BORDER, alpha));
            stroke.setStrokeWidth(Math.max(1f, s * 0.8f));
            c.drawRect(rect, stroke);

            // health % inside the bar
            text.setTypeface(narrowBold);
            text.setTextSize((big ? 10 : 9) * s);
            text.setTextAlign(Paint.Align.CENTER);
            String pct = p.hp >= 0.995f ? "100%" : String.format(Locale.ROOT, "%.1f%%", p.hp * 100);
            outlined(c, pct, cx, top + bh / 2 + text.getTextSize() * 0.36f, 0xFFE6E6E6, alpha);

            // level, small, above the bar's top right
            if (p.level > 0) {
                text.setTypeface(narrow);
                text.setTextSize(8.5f * s);
                text.setTextAlign(Paint.Align.RIGHT);
                outlined(c, String.valueOf(p.level), left + bw, top - 2 * s, 0xB3FFFFFF, alpha);
            }
            if (p.target) drawBrackets(c, left - 6 * s, top - 5 * s, left + bw + 6 * s, top + bh + 5 * s, s, alpha);
            if (!p.auras.isEmpty()) drawAuras(c, p, cx, top - (p.level > 0 ? 11 : 3) * s, s, alpha);
        }

        // name below the bar (or on its own for friendly NPCs)
        text.setTypeface(narrow);
        text.setTextSize(11.5f * s);
        text.setTextAlign(Paint.Align.CENTER);
        float ny = bar ? top + bh + 3 * s + text.getTextSize() * 0.85f : cy + text.getTextSize() * 0.35f;
        int nameColor = p.kind == 'N' ? 0xFFB6F5B6 : p.target ? 0xFFFFFFFF : 0xFFF2F2F2;
        shadowed(c, p.name, cx, ny, nameColor, alpha);
    }

    // ---- raid mode: a 5 x 8 grid of everyone around you (closest first, chosen natively) -----------
    // Each cell: class-coloured health, short name, health %, and the soonest-ending harmful effect.
    // Players outside your casting range are grey. Drag by the small Raid tab.
    private void drawRaid(Canvas c, int w, int h) {
        int cols = 5, n = Math.min(40, party.size());
        int rowsN = (n + cols - 1) / cols;
        float cw = 74 * dp, ch = 30 * dp, gap = 2 * dp, head = 14 * dp;
        float x = clamp(partyX * w, 0, w - cols * (cw + gap)), y = clamp(partyY * h, 0, h - head - rowsN * (ch + gap));
        partyHeader.set(x, y, x + 54 * dp, y + head);
        fill.setShader(null);
        fill.setColor(METER_TOOLBAR);
        c.drawRect(partyHeader, fill);
        text.setTypeface(narrowBold);
        text.setTextSize(10 * dp);
        text.setTextAlign(Paint.Align.LEFT);
        int count = 0;
        for (int i = 0; i < n; i++) if (!party.get(i).empty) count++;
        shadowed(c, "Raid " + count, x + 6 * dp, y + 10.5f * dp, TEXT_DIM, 255);
        for (int i = 0; i < n; i++) {
            Member m = party.get(i);
            float left = x + (i % cols) * (cw + gap), top = y + head + (i / cols) * (ch + gap);
            m.rect.set(left, top, left + cw, top + ch);
            if (m.empty) {  // keeps its place, drawn as a faint outline
                stroke.setColor(0x33FFFFFF);
                stroke.setStrokeWidth(1);
                c.drawRect(left, top, left + cw, top + ch, stroke);
                continue;
            }
            boolean far = !m.me && !m.inRange, dead = m.hp == 0, unknown = m.hp < 0;
            int cc = far ? 0xFF5A5F66 : classColor(m.cls);
            fill.setShader(null);
            fill.setColor(0xEB141416);
            c.drawRect(left, top, left + cw, top + ch, fill);
            if (!dead && !unknown) {
                fill.setShader(new LinearGradient(0, top, 0, top + ch, shade(cc, 0.95f), shade(cc, 0.6f), Shader.TileMode.CLAMP));
                c.drawRect(left, top, left + cw * m.hp, top + ch, fill);
                fill.setShader(null);
            }
            stroke.setColor(m.combat && !far ? 0xFFB03A2E : 0xFF000000);
            stroke.setStrokeWidth(m.combat && !far ? 1.5f * dp : 1);
            c.drawRect(left, top, left + cw, top + ch, stroke);
            drawAggro(c, m, left, top, cw, ch, 255, true);
            text.setTypeface(m.me ? narrowBold : narrow);
            text.setTextSize(10 * dp);
            text.setTextAlign(Paint.Align.LEFT);
            String nm = m.name.length() > 9 ? m.name.substring(0, 9) : m.name;
            outlined(c, nm, left + 3 * dp, top + 11 * dp, far ? 0xFFB0B0B0 : TEXT, 255);
            text.setTextAlign(Paint.Align.RIGHT);
            text.setTextSize(9 * dp);
            outlined(c, dead ? "Dead" : unknown ? "" : Math.round(m.hp * 100) + "%", left + cw - 3 * dp, top + ch - 4 * dp,
                    dead ? 0xFFFF6E6E : TEXT, 255);
            if (raidEffects && !m.auras.isEmpty()) {  // up to 3 effects, harmful first, soonest ending first
                List<Aura> list = new ArrayList<>(m.auras);
                Collections.sort(list, (a, b) -> harmful(a) != harmful(b) ? (harmful(a) ? -1 : 1) : Float.compare(a.left, b.left));
                float is = 12 * dp;
                for (int k = 0; k < Math.min(3, list.size()); k++)
                    drawEffect(c, list.get(k), left + 2 * dp + k * (is + 1 * dp), top + ch - is - 2 * dp, is, dp * 0.8f, 255);
            }
            if (m.banned != null) drawVerdict(c, "Banned", null, left, top, cw, ch, BANNED_TINT);
            else if (m.noRoll != null) drawVerdict(c, "No Roll", null, left, top, cw, ch, NO_ROLL_TINT);
        }
    }

    // ---- party frames (healing) -----------------------------------------------------------------
    // One frame per person (you first): class-coloured health, name top left, health % right,
    // your energy as a thin line; along the bottom, harmful effects on the left (DoTs, crowd
    // control, debuffs) and helpful ones on the right (HoTs, shields, buffs, consumables).
    private void drawParty(Canvas c, int w, int h) {
        float fw = 176 * dp, fh = 36 * dp, gap = 2 * dp, head = 14 * dp;
        int n = Math.min(10, party.size());
        float x = clamp(partyX * w, 0, w - fw), y = clamp(partyY * h, 0, h - head - n * (fh + gap));
        // small header: the drag handle
        partyHeader.set(x, y, x + 54 * dp, y + head);
        fill.setShader(null);
        fill.setColor(METER_TOOLBAR);
        c.drawRect(partyHeader, fill);
        text.setTypeface(narrowBold);
        text.setTextSize(10 * dp);
        text.setTextAlign(Paint.Align.LEFT);
        shadowed(c, "Party", x + 6 * dp, y + 10.5f * dp, TEXT_DIM, 255);

        for (int i = 0; i < n; i++) {
            Member m = party.get(i);
            float top = y + head + i * (fh + gap), left = x;
            m.rect.set(left, top, left + fw, top + fh);
            boolean unknown = m.hp < 0, dead = m.hp == 0;
            int alpha = (!m.me && (!m.inRange || unknown)) ? 115 : 255;  // far away / not nearby: dimmed
            int cc = classColor(m.cls);

            // background, then health
            fill.setShader(null);
            fill.setColor(withAlpha(0xFF141416, alpha * 235 / 255));
            c.drawRect(left, top, left + fw, top + fh, fill);
            if (!unknown && !dead) {
                fill.setShader(new LinearGradient(0, top, 0, top + fh, shade(cc, 0.95f), shade(cc, 0.6f), Shader.TileMode.CLAMP));
                fill.setAlpha(alpha);
                c.drawRect(left, top, left + fw * m.hp, top + fh, fill);
                fill.setShader(null);
            }
            if (m.me && m.energy >= 0) {  // your energy: a thin line along the bottom
                fill.setColor(withAlpha(0xFF2F6FE0, alpha));
                c.drawRect(left, top + fh - 2.5f * dp, left + fw * m.energy, top + fh, fill);
            }
            stroke.setColor(withAlpha(m.combat ? 0xFFB03A2E : 0xFF000000, alpha));
            stroke.setStrokeWidth(m.combat ? 1.5f * dp : 1);
            c.drawRect(left, top, left + fw, top + fh, stroke);
            drawAggro(c, m, left, top, fw, fh, alpha, false);

            // name and health %
            text.setTypeface(m.me ? narrowBold : narrow);
            text.setTextSize(11.5f * dp);
            text.setTextAlign(Paint.Align.LEFT);
            outlined(c, m.name, left + 5 * dp, top + 12.5f * dp, dead ? 0xFF9E9E9E : TEXT, alpha);
            text.setTypeface(narrowBold);
            text.setTextSize(10.5f * dp);
            text.setTextAlign(Paint.Align.RIGHT);
            String hpText = dead ? "Dead" : unknown ? "Far away" : Math.round(m.hp * 100) + "%";
            outlined(c, hpText, left + fw - 5 * dp, top + 12.5f * dp, dead ? 0xFFFF6E6E : TEXT, alpha);

            // effects: harmful on the left, helpful on the right, soonest to end first
            List<Aura> bad = new ArrayList<>(), good = new ArrayList<>();
            for (Aura a : m.auras) (harmful(a) ? bad : good).add(a);
            Collections.sort(bad, (a, b) -> Float.compare(a.left, b.left));
            Collections.sort(good, (a, b) -> Float.compare(a.left, b.left));
            float is = 16 * dp, ig = 2 * dp, iy = top + fh - is - 3.5f * dp;
            int maxBad = Math.min(bad.size(), 4), maxGood = Math.min(good.size(), 6);
            for (int k = 0; k < maxBad; k++) drawEffect(c, bad.get(k), left + 4 * dp + k * (is + ig), iy, is, dp, alpha);
            for (int k = 0; k < maxGood; k++)
                drawEffect(c, good.get(k), left + fw - 4 * dp - (k + 1) * is - k * ig, iy, is, dp, alpha);

            if (m.banned != null) drawVerdict(c, "Banned", m.banned, left, top, fw, fh, BANNED_TINT);
            else if (m.noRoll != null) drawVerdict(c, "No Roll", null, left, top, fw, fh, NO_ROLL_TINT);  // why: Community page

            if (noteSeen && noteId == m.id && noteText != null) {  // why tapping didn't select them
                fill.setShader(null);
                fill.setColor(0xCC000000);
                c.drawRect(left, top, left + fw, top + fh, fill);
                text.setTypeface(narrowBold);
                text.setTextSize(12 * dp);
                text.setTextAlign(Paint.Align.CENTER);
                outlined(c, noteText, left + fw / 2, top + fh / 2 + 4 * dp, 0xFFFFB74D, 255);
            }
        }
    }

    // ---- Community: a word over the whole frame ("Banned"; later "No Roll"), the reason under it
    private static final int BANNED_TINT = 0xFF7A0F14;  // solid: the name under it must not show through
    private static final int NO_ROLL_TINT = 0xFF8A3F00;  // dark orange: not the same as Banned

    private void drawVerdict(Canvas c, String word, String why, float left, float top, float fw, float fh, int tint) {
        fill.setShader(null);
        fill.setColor(tint);
        c.drawRect(left, top, left + fw, top + fh, fill);
        stroke.setColor(0xFFFF4A4A);
        stroke.setStrokeWidth(Math.max(1f, 1.2f * dp));
        c.drawRect(left, top, left + fw, top + fh, stroke);
        text.setTypeface(narrowBold);
        text.setTextAlign(Paint.Align.CENTER);
        float cx = left + fw / 2;
        if (why == null || why.isEmpty()) {
            text.setTextSize(Math.min(13 * dp, fh * 0.5f));
            outlined(c, word, cx, top + fh / 2 + text.getTextSize() * 0.36f, 0xFFFFFFFF, 255);
            return;
        }
        text.setTextSize(12.5f * dp);
        outlined(c, word, cx, top + fh * 0.42f, 0xFFFFFFFF, 255);
        text.setTypeface(narrow);
        text.setTextSize(10 * dp);
        String line = why;
        while (line.length() > 4 && text.measureText(line) > fw - 8 * dp) line = line.substring(0, line.length() - 2);
        if (!line.equals(why)) line = line.trim() + "\u2026";
        outlined(c, line, cx, top + fh * 0.42f + 12 * dp, 0xFFFFD6D6, 255);
    }

    // ---- aggro on enemy nameplates, Plater's defaults: once a monster is fighting, its usual
    // hostile red is replaced, so red only ever means "it's on you".
    // Normal: red = on you, yellow = you're about to pull it, blue = it's on someone else.
    // Tank ("I'm the tank"): blue = you hold it, yellow = slipping, red = someone else has it.
    private static final int PLATE_AGGRO = 0xFFFF1C00, PLATE_PULLING = 0xFFFFCC00, PLATE_NOAGGRO = 0xFF8080FF,
            PLATE_TANK_SLIP = 0xFFFFFF00, PLATE_TANK_LOST = 0xFFFF0000;

    private int plateAggroColor(Plate p) {
        if (!aggroOn || !aggroPlates || p.aggro <= 0) return 0;
        int s = p.aggro;
        if (!aggroWarn) s = s == 2 ? 3 : s == 1 ? 4 : s;
        if (aggroTankMe) {
            if (s == 3) return PLATE_NOAGGRO;
            if (s == 2) return PLATE_TANK_SLIP;
            return PLATE_TANK_LOST;
        }
        if (s == 3 || s == 2) return PLATE_AGGRO;
        if (s == 1) return PLATE_PULLING;
        return PLATE_NOAGGRO;
    }

    // ---- aggro: a coloured border on the frame -------------------------------------------------
    // Red: a monster is on them (exact, from the server). Orange: on them, but someone is close to
    // taking it. Yellow: not on them, but close to pulling it. Tanks holding it are green instead.
    // a blinking red box over every player a monster is attacking (red is exact, from the server)
    private void drawAggro(Canvas c, Member m, float left, float top, float fw, float fh, int alpha, boolean raidCell) {
        if (!aggroOn || !aggroParty || m.empty || m.aggro < 2) return;
        if ((SystemClock.uptimeMillis() / 400) % 2 == 1) return;  // blink
        float sw = (raidCell ? 2f : 2.5f) * dp;
        stroke.setColor(withAlpha(AGGRO_RED, alpha));
        stroke.setStrokeWidth(sw);
        c.drawRect(left + sw / 2, top + sw / 2, left + fw - sw / 2, top + fh - sw / 2, stroke);
        if (aggroCount && m.aggroCount > 1) {  // how many monsters are on them
            float bs = 12 * dp, bx = raidCell ? left + fw - bs - 1 * dp : left + fw + 2 * dp, by = top + 1 * dp;
            fill.setShader(null);
            fill.setColor(withAlpha(AGGRO_RED, alpha));
            c.drawRect(bx, by, bx + bs, by + bs, fill);
            text.setTypeface(narrowBold);
            text.setTextSize(10 * dp);
            text.setTextAlign(Paint.Align.CENTER);
            outlined(c, String.valueOf(Math.min(9, m.aggroCount)), bx + bs / 2, by + bs - 2.5f * dp, TEXT, alpha);
        }
    }

    /** Harmful to the one who has it: DoTs, crowd control, or something lowered. */
    private static boolean harmful(Aura a) {
        String t = a.type == null ? "" : a.type;
        return t.equals("Dot") || t.startsWith("Stun") || t.equals("Root") || t.equals("Frozen") || t.equals("Silenced")
                || t.equals("Stasis") || t.equals("HalfAttackSpeed") || t.equals("IncAttackDecArmour") || a.amount < 0;
    }

    // one effect: its icon, a type-coloured border, time left, darkening from the bottom as it runs out
    private void drawEffect(Canvas c, Aura a, float l, float top, float size, float s, int alpha) {
        int border = auraColor(a);
        rect.set(l, top, l + size, top + size);
        fill.setShader(null);
        fill.setColor(withAlpha(0xFF141414, alpha * 230 / 255));
        c.drawRect(rect, fill);
        android.graphics.Bitmap ic = icon(a.icon);
        if (ic != null) {
            iconSrc.set(0, 0, ic.getWidth(), ic.getHeight());
            iconPaint.setAlpha(alpha);
            c.drawBitmap(ic, iconSrc, rect, iconPaint);
        } else {
            text.setTypeface(narrowBold);
            text.setTextSize(7.5f * s);
            text.setTextAlign(Paint.Align.CENTER);
            outlined(c, abbreviate(a.name), l + size / 2, top + size * 0.6f, 0xFFFFFFFF, alpha);
        }
        if (a.duration > 0) {
            float spent = clamp(1f - a.left / a.duration, 0f, 1f);
            fill.setColor(withAlpha(0xFF000000, alpha * 110 / 255));
            c.drawRect(l, top + size * (1 - spent), l + size, top + size, fill);
        }
        stroke.setColor(withAlpha(border, alpha));
        stroke.setStrokeWidth(Math.max(1f, 1.3f * s));
        c.drawRect(rect, stroke);
        if (a.left > 0.05f) {
            text.setTypeface(narrowBold);
            text.setTextSize(8 * s);
            text.setTextAlign(Paint.Align.RIGHT);
            String t = a.left >= 60 ? Math.round(a.left / 60) + "m"
                    : a.left >= 10 ? String.valueOf(Math.round(a.left)) : String.format(Locale.ROOT, "%.1f", a.left);
            outlined(c, t, l + size - 0.5f * s, top + size - 1.5f * s, a.left < 3 ? 0xFFFF5252 : 0xFFFFE082, alpha);
        }
    }

    // ---- auras: a row of effect squares above the plate (soonest to end first) ------------------
    private void drawAuras(Canvas c, Plate p, float cx, float bottom, float s, int alpha) {
        Collections.sort(p.auras, (a, b) -> Float.compare(a.left, b.left));
        int n = Math.min(6, p.auras.size());
        float iw = 20 * s, ih = 16 * s, gap = 2 * s;
        float x = cx - (n * iw + (n - 1) * gap) / 2, top = bottom - ih;
        for (int i = 0; i < n; i++) {
            Aura a = p.auras.get(i);
            float l = x + i * (iw + gap);
            int border = auraColor(a);
            // dark square, coloured border, coloured tint filling up as the effect runs out
            rect.set(l, top, l + iw, top + ih);
            fill.setShader(null);
            fill.setColor(withAlpha(0xFF141414, alpha * 230 / 255));
            c.drawRect(rect, fill);
            if (a.duration > 0) {
                float spent = clamp(1f - a.left / a.duration, 0f, 1f);
                fill.setColor(withAlpha(border, alpha * 70 / 255));
                c.drawRect(l, top + ih * (1 - spent), l + iw, top + ih, fill);
            }
            // the ability's own icon (the game's skill icon for this effect), cropped to the square
            android.graphics.Bitmap icon = icon(a.icon);
            if (icon != null) {
                float crop = (1f - ih / iw) / 2f * icon.getHeight();  // icons are square; the slot is wider than tall
                iconSrc.set(0, Math.round(crop), icon.getWidth(), Math.round(icon.getHeight() - crop));
                iconPaint.setAlpha(alpha);
                c.drawBitmap(icon, iconSrc, rect, iconPaint);
            }
            stroke.setColor(withAlpha(border, alpha));
            stroke.setStrokeWidth(Math.max(1f, 1.4f * s));
            c.drawRect(rect, stroke);
            if (icon == null) {  // no icon for this effect: its initials instead
                text.setTypeface(narrowBold);
                text.setTextSize(7.5f * s);
                text.setTextAlign(Paint.Align.CENTER);
                outlined(c, abbreviate(a.name), l + iw / 2, top + ih * 0.48f, 0xFFFFFFFF, alpha);
            }
            if (a.left > 0.05f) {
                text.setTextSize(8.5f * s);
                text.setTextAlign(Paint.Align.RIGHT);
                String t = a.left >= 60 ? Math.round(a.left / 60) + "m"
                        : a.left >= 10 ? String.valueOf(Math.round(a.left)) : String.format(Locale.ROOT, "%.1f", a.left);
                outlined(c, t, l + iw - 1 * s, top + ih - 1.5f * s, a.left < 3 ? 0xFFFF5252 : 0xFFFFE082, alpha);
            }
        }
    }

    // Effect icons: Download/ShaderFx/icons/status/<IconId>.png (saved from the player's own game the
    // first time each is needed, see WorldFx.cpp captureIcon), loaded once each; the ones not
    // shown for longest are let go beyond a few MB (the files stay).
    private final android.util.LruCache<Integer, android.graphics.Bitmap> icons =
            new android.util.LruCache<Integer, android.graphics.Bitmap>((int) Math.min(24L << 20, Math.max(4L << 20, Runtime.getRuntime().maxMemory() / 32))) {
                @Override
                protected int sizeOf(Integer id, android.graphics.Bitmap b) {
                    return b.getAllocationByteCount();
                }
            };
    private final android.util.SparseLongArray noIcon = new android.util.SparseLongArray();  // id -> when it was missing
    private final android.graphics.Rect iconSrc = new android.graphics.Rect();
    private final Paint iconPaint = new Paint(Paint.FILTER_BITMAP_FLAG | Paint.ANTI_ALIAS_FLAG);

    private android.graphics.Bitmap icon(int id) {
        if (id < 0) return null;
        android.graphics.Bitmap b = icons.get(id);
        if (b != null) return b;
        long now = android.os.SystemClock.uptimeMillis(), missed = noIcon.get(id, -1);
        if (missed >= 0 && now - missed < 3000) return null;  // being saved from the game: look again shortly
        try {
            b = android.graphics.BitmapFactory.decodeFile(ShaderFxFiles.DIR + "/icons/status/" + id + ".png");
        } catch (Throwable t) {
            b = null;
        }
        if (b == null) noIcon.put(id, now);
        else icons.put(id, b);
        return b;
    }

    /** Border colour by the game's effect type: DoT green, crowd control orange, debuff red, buff blue. */
    private static int auraColor(Aura a) {
        String t = a.type == null ? "" : a.type;
        if (t.equals("Dot")) return 0xFF4CAF50;
        if (t.startsWith("Stun") || t.equals("Root") || t.equals("Frozen") || t.equals("Silenced") || t.equals("Stasis")
                || t.equals("HalfAttackSpeed")) return 0xFFFF9800;
        if (t.contains("Shield") || t.contains("Regen") || t.equals("Hide") || t.equals("Invisibility")
                || t.startsWith("Camouflage")) return 0xFF42A5F5;
        if (a.amount < 0 || t.equals("IncAttackDecArmour")) return 0xFFE53935;  // something lowered
        return 0xFF42A5F5;  // something raised: a buff on the enemy
    }

    private static String abbreviate(String name) {
        if (name == null || name.isEmpty()) return "?";
        String[] words = name.replace("'", "").trim().split("\\s+");
        if (words.length >= 2) {
            StringBuilder b = new StringBuilder();
            for (int i = 0; i < words.length && b.length() < 3; i++) {
                if (!words[i].isEmpty()) b.append(Character.toUpperCase(words[i].charAt(0)));
            }
            return b.toString();
        }
        return name.length() <= 3 ? name : name.substring(0, 3);
    }

    // silver corner brackets around the target's plate
    private void drawBrackets(Canvas c, float l, float t, float r, float b, float s, int alpha) {
        float len = 6 * s;
        stroke.setColor(withAlpha(0xFFD8DCE0, alpha));
        stroke.setStrokeWidth(1.6f * s);
        c.drawLine(l, t, l + len, t, stroke);
        c.drawLine(l, t, l, t + len, stroke);
        c.drawLine(r, t, r - len, t, stroke);
        c.drawLine(r, t, r, t + len, stroke);
        c.drawLine(l, b, l + len, b, stroke);
        c.drawLine(l, b, l, b - len, stroke);
        c.drawLine(r, b, r - len, b, stroke);
        c.drawLine(r, b, r, b - len, stroke);
    }

    // ---- damage meter ---------------------------------------------------------------------------
    private void drawMeter(Canvas c, int w, int h) {
        List<Row> list = rows[segment];
        int shown = Math.min(8, list.size());
        float pw = 250 * dp, rh = 18 * dp, gap = 1 * dp, tool = 20 * dp, pad = 3 * dp;
        float ph = tool + pad + Math.max(1, shown) * (rh + gap) + pad;
        float x = clamp(meterX * w, 0, w - pw), y = clamp(meterY * h, 0, h - ph);
        meterRect.set(x, y, x + pw, y + ph);

        // window + toolbar
        fill.setShader(null);
        fill.setColor(METER_BG);
        c.drawRect(meterRect, fill);
        fill.setColor(METER_TOOLBAR);
        c.drawRect(x, y, x + pw, y + tool, fill);
        stroke.setColor(0xFF000000);
        stroke.setStrokeWidth(1);
        c.drawRect(meterRect, stroke);

        float dur = Math.max(1f, segDur[segment]);
        text.setTypeface(narrowBold);
        text.setTextSize(12 * dp);
        text.setTextAlign(Paint.Align.LEFT);
        String seg = segment == 0 ? (fightActive ? "Current Fight" : "Last Fight") : "Overall";
        String mode = healMode ? "Healing Done" : "Damage Done";
        shadowed(c, mode, x + 6 * dp, y + 14 * dp, TEXT, 255);
        float tw = text.measureText(mode);
        text.setTypeface(narrow);
        text.setTextSize(11 * dp);
        shadowed(c, "·  " + seg + "  " + clock(dur), x + 12 * dp + tw, y + 14 * dp, TEXT_DIM, 255);
        // reset mark at the right of the toolbar
        resetRect.set(x + pw - tool, y, x + pw, y + tool);
        stroke.setColor(TEXT_DIM);
        stroke.setStrokeWidth(1.6f * dp);
        float rc = resetRect.centerX(), rcy = resetRect.centerY(), rr = 4.5f * dp;
        c.drawLine(rc - rr, rcy - rr, rc + rr, rcy + rr, stroke);
        c.drawLine(rc - rr, rcy + rr, rc + rr, rcy - rr, stroke);

        float by = y + tool + pad;
        if (shown == 0) {
            text.setTypeface(narrow);
            text.setTextSize(11 * dp);
            text.setTextAlign(Paint.Align.LEFT);
            shadowed(c, "No damage yet", x + 6 * dp, by + 13 * dp, TEXT_DIM, 255);
            return;
        }
        long top = list.get(0).total;
        for (int i = 0; i < shown; i++) {
            Row r = list.get(i);
            float ry = by + i * (rh + gap);
            float bl = x + 3 * dp, br = x + pw - 3 * dp;
            int cc = classColor(r.cls);
            // faint class-coloured background, then the bar
            fill.setShader(null);
            fill.setColor(withAlpha(cc, 40));
            c.drawRect(bl, ry, br, ry + rh, fill);
            float fillTo = bl + (br - bl) * (top > 0 ? (float) r.total / top : 0);
            fill.setShader(new LinearGradient(0, ry, 0, ry + rh, shade(cc, 1.12f), shade(cc, 0.72f), Shader.TileMode.CLAMP));
            c.drawRect(bl, ry, fillTo, ry + rh, fill);
            fill.setShader(null);
            // class marker
            fill.setColor(cc);
            c.drawRect(bl, ry, bl + 3 * dp, ry + rh, fill);

            text.setTextSize(12 * dp);
            text.setTypeface(r.me ? narrowBold : narrow);
            text.setTextAlign(Paint.Align.LEFT);
            outlined(c, (i + 1) + ". " + r.name, bl + 7 * dp, ry + 13.5f * dp, TEXT, 255);
            text.setTypeface(narrow);
            text.setTextAlign(Paint.Align.RIGHT);
            float share = segTotal[segment] > 0 ? 100f * r.total / segTotal[segment] : 0;
            outlined(c, short_(r.total) + " (" + short_(r.total / dur) + ", " + String.format(Locale.ROOT, "%.1f", share) + "%)",
                    br - 4 * dp, ry + 13.5f * dp, TEXT, 255);
        }
    }

    // ---- timers -------------------------------------------------------------------------------------
    // One row per timer, the whole row a button: tap to start / pause / resume (or start again
    // when done). The square at its right resets it. Toolbar: pause all (or resume all), reset all.
    private void drawTimers(Canvas c, int w, int h) {
        dp = Math.min(dp, Math.min(w / 200f, h / 61f));
        if (dp <= 0) return;
        ShaderFxTimers.shownIndices(checkedTimers);
        long now = System.currentTimeMillis();
        float pw = 200 * dp, rh = 30 * dp, gap = dp, tool = 24 * dp, pad = 3 * dp;
        int capacity = Math.max(1, Math.min(20, (int) ((h - tool - 2 * pad) / (rh + gap))));
        timerPages = Math.max(1, (checkedTimers.size() + capacity - 1) / capacity);
        timerPage = Math.min(timerPage, timerPages - 1);
        timerIndex.clear();
        int first = timerPage * capacity;
        for (int i = first; i < checkedTimers.size() && i < first + capacity; i++)
            timerIndex.add(checkedTimers.get(i));
        int shown = timerShown = timerIndex.size();
        float ph = tool + pad + Math.max(1, shown) * (rh + gap) + pad;
        float x = clamp(timerX * w, 0, Math.max(0, w - pw)), y = clamp(timerY * h, 0, Math.max(0, h - ph));
        timerRect.set(x, y, x + pw, y + ph);

        fill.setShader(null);
        fill.setColor(METER_BG);
        c.drawRect(timerRect, fill);
        fill.setColor(METER_TOOLBAR);
        c.drawRect(x, y, x + pw, y + tool, fill);
        stroke.setColor(0xFF000000);
        stroke.setStrokeWidth(1);
        c.drawRect(timerRect, stroke);

        int running = 0, paused = 0;
        for (int index : timerIndex) {
            ShaderFxTimers.Timer t = ShaderFxTimers.get(index);
            if (t.state == ShaderFxTimers.RUNNING) running++;
            else if (t.state == ShaderFxTimers.PAUSED) paused++;
        }
        text.setTypeface(narrowBold);
        text.setTextSize(13 * dp);
        text.setTextAlign(Paint.Align.LEFT);
        shadowed(c, "Timers", x + 6 * dp, y + 16.5f * dp, TEXT, 255);
        float tw = text.measureText("Timers");
        text.setTypeface(narrow);
        text.setTextSize(11.5f * dp);
        String sub = running > 0 ? running + " running" : paused > 0 ? paused + " paused" : "";
        pageButton.setEmpty();
        if (timerPages > 1) {
            pageButton.set(x + tw + 8 * dp, y, x + pw - tool * 2.6f, y + tool);
            sub = (timerPage + 1) + "/" + timerPages + "  Next >";
        }
        if (!sub.isEmpty()) shadowed(c, "·  " + sub, x + 12 * dp + tw, y + 16.5f * dp, TEXT_DIM, 255);
        // toolbar buttons: pause all / resume all, reset all
        timerResetRect.set(x + pw - tool * 1.3f, y, x + pw, y + tool);
        timerPauseRect.set(timerResetRect.left - tool * 1.3f, y, timerResetRect.left, y + tool);
        float ic = 5 * dp;
        if (running > 0) pauseIcon(c, timerPauseRect.centerX(), timerPauseRect.centerY(), ic, TEXT_DIM);
        else playIcon(c, timerPauseRect.centerX(), timerPauseRect.centerY(), ic, paused > 0 ? TEXT_DIM : 0xFF5C6066);
        resetIcon(c, timerResetRect.centerX(), timerResetRect.centerY(), ic, TEXT_DIM);

        float by = y + tool + pad;
        while (timerRows.size() < shown) timerRows.add(new RectF());
        if (shown == 0) {
            text.setTypeface(narrow);
            text.setTextSize(11.5f * dp);
            text.setTextAlign(Paint.Align.LEFT);
            shadowed(c, "Select or add timers in the menu", x + 6 * dp,
                    by + 19 * dp, TEXT_DIM, 255);
            return;
        }
        boolean blinkOn = (SystemClock.uptimeMillis() / 400) % 2 == 0;
        for (int i = 0; i < shown; i++) {
            ShaderFxTimers.Timer t = ShaderFxTimers.get(timerIndex.get(i));
            while (styles.size() <= i) styles.add(new TimerStyle());
            TimerStyle style = styles.get(i);
            float ry = by + i * (rh + gap);
            RectF row = timerRows.get(i);
            row.set(x + pad, ry, x + pw - pad, ry + rh);
            float bl = row.left, br = row.right - rh;  // the bar; the reset square after it
            long total = t.seconds * 1000L, left = t.msLeft(now);
            float frac = total > 0 ? clamp((float) left / total, 0f, 1f) : 0f;
            int nameCol = TEXT, timeCol = TEXT;
            long seconds = (left + 999) / 1000;
            if (style.seconds != seconds) {
                style.seconds = seconds;
                style.label = ShaderFxTimers.clock(left, true);
            }
            String time = style.label;

            fill.setShader(null);
            fill.setColor(BAR_BG);
            c.drawRect(bl, ry, br, ry + rh, fill);
            switch (t.state) {
                case ShaderFxTimers.RUNNING:
                    if (style.gradient == null || style.color != t.color || style.y != ry || style.height != rh) {
                        style.color = t.color;
                        style.y = ry;
                        style.height = rh;
                        style.gradient = new LinearGradient(0, ry, 0, ry + rh, shade(t.color, 1.12f),
                                shade(t.color, 0.72f), Shader.TileMode.CLAMP);
                    }
                    fill.setShader(style.gradient);
                    c.drawRect(bl, ry, bl + (br - bl) * frac, ry + rh, fill);
                    fill.setShader(null);
                    playIcon(c, bl + 12 * dp, ry + rh / 2, 5.5f * dp, TEXT);
                    break;
                case ShaderFxTimers.PAUSED:
                    fill.setColor(shade(t.color, 0.5f));
                    c.drawRect(bl, ry, bl + (br - bl) * frac, ry + rh, fill);
                    nameCol = timeCol = TIMER_PAUSED;
                    pauseIcon(c, bl + 12 * dp, ry + rh / 2, 5.5f * dp, TIMER_PAUSED);
                    break;
                case ShaderFxTimers.WINDOW: {  // a boss's spawn window: it can show up any moment
                    long win = t.window * 1000L;
                    float wf = win > 0 ? clamp((float) left / win, 0f, 1f) : 0f;
                    fill.setColor(shade(TIMER_WINDOW, 0.45f));
                    c.drawRect(bl, ry, br, ry + rh, fill);
                    fill.setColor(TIMER_WINDOW);
                    c.drawRect(bl, ry, bl + (br - bl) * wf, ry + rh, fill);
                    timeCol = TIMER_PAUSED;
                    time = "window " + time;
                    playIcon(c, bl + 12 * dp, ry + rh / 2, 5.5f * dp, TIMER_PAUSED);
                    break;
                }
                case ShaderFxTimers.DONE:
                    fill.setColor(TIMER_DONE);
                    c.drawRect(bl, ry, br, ry + rh, fill);
                    timeCol = TIMER_READY;
                    time = "READY";
                    checkIcon(c, bl + 12 * dp, ry + rh / 2, 5.5f * dp, TEXT);
                    break;
                default:
                    fill.setColor(TIMER_IDLE);
                    c.drawRect(bl, ry, br, ry + rh, fill);
                    nameCol = timeCol = TEXT_DIM;
                    playIcon(c, bl + 12 * dp, ry + rh / 2, 5.5f * dp, TEXT_DIM);
                    break;
            }
            // time at the right, the name in what's left (cut short if it doesn't fit)
            text.setTypeface(narrowBold);
            text.setTextSize(15 * dp);
            text.setTextAlign(Paint.Align.RIGHT);
            float timeW = text.measureText(time);
            outlined(c, time, br - 6 * dp, ry + rh / 2 + 5.5f * dp, timeCol, 255);
            text.setTextSize(13 * dp);
            text.setTextAlign(Paint.Align.LEFT);
            float room = br - 6 * dp - timeW - 8 * dp - (bl + 24 * dp);
            String name = t.name;
            int fit = text.breakText(name, true, Math.max(0, room), null);
            if (fit < name.length()) name = name.substring(0, Math.max(0, fit - 1)) + "…";
            outlined(c, name, bl + 24 * dp, ry + rh / 2 + 4.5f * dp, nameCol, 255);
            // reset square
            fill.setColor(0x66000000);
            c.drawRect(br, ry, row.right, ry + rh, fill);
            stroke.setColor(0x99000000);
            stroke.setStrokeWidth(1);
            c.drawLine(br, ry, br, ry + rh, stroke);
            resetIcon(c, br + rh / 2, ry + rh / 2, 6 * dp, TEXT_DIM);
            if (t.state == ShaderFxTimers.DONE && blinkOn) {  // done: the row blinks red
                stroke.setColor(AGGRO_RED);
                stroke.setStrokeWidth(2.5f * dp);
                c.drawRect(row.left + 1.25f * dp, ry + 1.25f * dp, row.right - 1.25f * dp, ry + rh - 1.25f * dp, stroke);
            }
        }
    }

    private void playIcon(Canvas c, float cx, float cy, float r, int color) {
        fill.setShader(null);
        fill.setColor(color);
        android.graphics.Path p = iconPath;
        p.rewind();
        p.moveTo(cx - r * 0.7f, cy - r);
        p.lineTo(cx + r, cy);
        p.lineTo(cx - r * 0.7f, cy + r);
        p.close();
        c.drawPath(p, fill);
    }

    private void pauseIcon(Canvas c, float cx, float cy, float r, int color) {
        fill.setShader(null);
        fill.setColor(color);
        c.drawRect(cx - r * 0.8f, cy - r, cx - r * 0.25f, cy + r, fill);
        c.drawRect(cx + r * 0.25f, cy - r, cx + r * 0.8f, cy + r, fill);
    }

    private void checkIcon(Canvas c, float cx, float cy, float r, int color) {
        stroke.setColor(color);
        stroke.setStrokeWidth(2f * dp);
        stroke.setStrokeCap(Paint.Cap.ROUND);
        c.drawLine(cx - r, cy, cx - r * 0.3f, cy + r * 0.7f, stroke);
        c.drawLine(cx - r * 0.3f, cy + r * 0.7f, cx + r, cy - r * 0.8f, stroke);
        stroke.setStrokeCap(Paint.Cap.BUTT);
    }

    // a circular arrow (reset)
    private void resetIcon(Canvas c, float cx, float cy, float r, int color) {
        stroke.setColor(color);
        stroke.setStrokeWidth(1.7f * dp);
        rect.set(cx - r, cy - r, cx + r, cy + r);
        c.drawArc(rect, -60, 290, false, stroke);
        // arrow head where the arc starts, pointing back along it
        double a = Math.toRadians(-60);
        float px = cx + (float) (r * Math.cos(a)), py = cy + (float) (r * Math.sin(a));
        float dx = (float) Math.sin(a), dy = (float) -Math.cos(a);  // the direction it points
        float hs = 3.2f * dp;
        android.graphics.Path p = iconPath;
        p.rewind();
        p.moveTo(px + dx * hs, py + dy * hs);
        p.lineTo(px - dy * hs * 0.8f, py + dx * hs * 0.8f);
        p.lineTo(px + dy * hs * 0.8f, py - dx * hs * 0.8f);
        p.close();
        fill.setShader(null);
        fill.setColor(color);
        c.drawPath(p, fill);
    }

    // Meter: drag it; tap its toolbar to switch current fight / overall; tap the x to reset.
    // Party frames: drag by the small "Party" header only (the frames themselves pass touches on).
    // Everything else goes to the game.
    private int dragging;  // 0 none, 1 the meter, 2 the party frames, 3 a tap on a party member's frame
    private Member tapMember;

    // the party member (not you) whose frame is under the finger
    private Member memberAt(float x, float y) {
        for (Member m : party) {
            if (!m.me && !m.empty && m.id >= 0 && m.rect.contains(x, y)) return m;  // party frame or raid cell
        }
        return null;
    }
    private boolean moved;
    private float downX, downY, startX, startY;

    @Override
    public boolean onTouchEvent(MotionEvent e) {
        if (!inWorld) return false;
        switch (e.getActionMasked()) {
            case MotionEvent.ACTION_DOWN:
                if (timerOn && timerRect.contains(e.getX(), e.getY())) {
                    dragging = 4;
                    startX = timerX;
                    startY = timerY;
                } else if (meterOn && meterRect.contains(e.getX(), e.getY())) {
                    dragging = 1;
                    startX = meterX;
                    startY = meterY;
                } else if (partyOn && !party.isEmpty() && partyHeader.contains(e.getX(), e.getY())) {
                    dragging = 2;
                    startX = partyX;
                    startY = partyY;
                } else if (partyOn && (tapMember = memberAt(e.getX(), e.getY())) != null) {
                    dragging = 3;  // a tap on a party member's frame: select them when the finger lifts
                } else {
                    return false;
                }
                moved = false;
                downX = e.getX();
                downY = e.getY();
                return true;
            case MotionEvent.ACTION_MOVE:
                if (dragging == 0) return false;
                float dx = e.getX() - downX, dy = e.getY() - downY;
                if (Math.abs(dx) + Math.abs(dy) > 10 * density) moved = true;
                if (moved && dragging != 3) {
                    float nx = clamp(startX + dx / getWidth(), 0f, 0.95f), ny = clamp(startY + dy / getHeight(), 0f, 0.95f);
                    if (dragging == 1) { meterX = nx; meterY = ny; }
                    else if (dragging == 4) { timerX = nx; timerY = ny; }
                    else { partyX = nx; partyY = ny; }
                    invalidate();
                }
                return true;
            case MotionEvent.ACTION_UP:
                if (dragging == 0) return false;
                int which = dragging;
                dragging = 0;
                if (which == 3) {
                    if (!moved && tapMember != null) ShaderFxNative.addonSelectMember(tapMember.id);
                    tapMember = null;
                } else if (which == 4) {
                    if (moved) {
                        ShaderFxFiles.setConfig("addon_timer_x", ShaderFxFiles.formatFloat(timerX));
                        ShaderFxFiles.setConfig("addon_timer_y", ShaderFxFiles.formatFloat(timerY));
                    } else {
                        timerTap(e.getX(), e.getY());
                    }
                    invalidate();
                } else if (moved) {
                    String p = which == 1 ? "addon_meter_" : "addon_party_";
                    ShaderFxFiles.setConfig(p + "x", ShaderFxFiles.formatFloat(which == 1 ? meterX : partyX));
                    ShaderFxFiles.setConfig(p + "y", ShaderFxFiles.formatFloat(which == 1 ? meterY : partyY));
                } else if (which == 1 && resetRect.contains(e.getX(), e.getY())) {
                    ShaderFxNative.addonMeterReset();
                } else if (which == 1 && e.getY() - meterRect.top < 20 * meterDp) {
                    segment = 1 - segment;
                    ShaderFxFiles.setConfig("addon_meter_segment", String.valueOf(segment));
                }
                return true;
            case MotionEvent.ACTION_CANCEL:
                dragging = 0;
                return true;
            default:
                return dragging != 0;
        }
    }

    private void timerTap(float x, float y) {
        long now = System.currentTimeMillis();
        if (pageButton.contains(x, y)) {
            timerPage = (timerPage + 1) % timerPages;
            return;
        }
        if (timerResetRect.contains(x, y)) {
            ShaderFxTimers.resetAll(timerIndex);
            return;
        }
        if (timerPauseRect.contains(x, y)) {
            ShaderFxTimers.pauseAll(now, timerIndex);
            return;
        }
        int n = Math.min(timerShown, Math.min(timerRows.size(), timerIndex.size()));
        for (int i = 0; i < n; i++) {
            RectF row = timerRows.get(i);
            if (!row.contains(x, y)) continue;
            int t = timerIndex.get(i);
            if (x >= row.right - row.height()) ShaderFxTimers.reset(t);
            else ShaderFxTimers.toggle(t, now);
            return;
        }
    }

    // ---- text helpers ---------------------------------------------------------------------------
    // 1 px black outline (the small outline both addons use for readable text over anything)
    private void outlined(Canvas c, String s, float x, float y, int color, int alpha) {
        text.setStyle(Paint.Style.STROKE);
        text.setStrokeWidth(Math.max(1.5f, dp));
        text.setColor(withAlpha(0xFF000000, (int) (alpha * 0.85f)));
        c.drawText(s, x, y, text);
        text.setStyle(Paint.Style.FILL);
        text.setColor(withAlpha(color, alpha * Color.alpha(color) / 255));
        c.drawText(s, x, y, text);
    }

    // drop shadow offset (1, -1) like the nameplate names
    private void shadowed(Canvas c, String s, float x, float y, int color, int alpha) {
        text.setStyle(Paint.Style.FILL);
        text.setColor(withAlpha(0xFF000000, alpha));
        c.drawText(s, x + dp, y + dp, text);
        text.setColor(withAlpha(color, alpha * Color.alpha(color) / 255));
        c.drawText(s, x, y, text);
    }

    private static final class Color {
        static int alpha(int c) {
            return c >>> 24;
        }
    }

    private static int withAlpha(int color, int alpha) {
        return (Math.max(0, Math.min(255, alpha)) << 24) | (color & 0xFFFFFF);
    }

    static int shade(int color, float k) {
        int r = Math.min(255, Math.round(((color >> 16) & 0xFF) * k));
        int g = Math.min(255, Math.round(((color >> 8) & 0xFF) * k));
        int b = Math.min(255, Math.round((color & 0xFF) * k));
        return 0xFF000000 | (r << 16) | (g << 8) | b;
    }

    private static String short_(double v) {
        if (v >= 1e9) return String.format(Locale.ROOT, "%.2fB", v / 1e9);
        if (v >= 1e6) return String.format(Locale.ROOT, "%.2fM", v / 1e6);
        if (v >= 1e4) return String.format(Locale.ROOT, "%.1fK", v / 1e3);
        return String.valueOf(Math.round(v));
    }

    private static String clock(float seconds) {
        int s = Math.round(seconds);
        return String.format(Locale.ROOT, "%d:%02d", s / 60, s % 60);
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
}
