package top.niunaijun.blackbox.closecode;

import android.app.Activity;
import android.os.Handler;
import android.os.Looper;
import android.widget.Toast;

import java.io.File;
import java.lang.ref.WeakReference;
import java.util.ArrayList;
import java.util.List;
import java.util.Locale;

final class ShaderFxBossTimers {
    private static final File FILE = new File(ShaderFxFiles.DIR, "boss_timers.txt");
    private static final long CHECK_INTERVAL_MS = 1000;
    private static final long MINUTE_MS = 60_000L;

    static final class Boss {
        String name;
        int respawnMinutes;
        int windowMinutes;
        long killedAt;
        boolean openAlerted, closeAlerted;

        Boss(String name, int respawnMinutes, int windowMinutes, long killedAt) {
            this.name = name;
            this.respawnMinutes = respawnMinutes;
            this.windowMinutes = windowMinutes;
            this.killedAt = killedAt;
        }

        long windowStart() {
            return killedAt + respawnMinutes * MINUTE_MS;
        }

        long windowEnd() {
            return windowStart() + windowMinutes * MINUTE_MS;
        }
    }

    private static final Handler sHandler = new Handler(Looper.getMainLooper());
    private static final List<Boss> sBosses = new ArrayList<>();
    private static WeakReference<Activity> sActivity = new WeakReference<>(null);
    private static boolean sLoaded, sTicking;

    private ShaderFxBossTimers() {
    }


    static synchronized List<Boss> bosses() {
        load();
        return new ArrayList<>(sBosses);
    }

    static synchronized void add(String name, int respawnMinutes, int windowMinutes) {
        load();
        sBosses.add(new Boss(name, Math.max(1, respawnMinutes), Math.max(0, windowMinutes), 0));
        save();
    }

    static synchronized void remove(Boss boss) {
        sBosses.remove(boss);
        save();
    }

    static synchronized void killed(Boss boss) {
        boss.killedAt = System.currentTimeMillis();
        boss.openAlerted = boss.closeAlerted = false;
        save();
    }

    static synchronized void clear(Boss boss) {
        boss.killedAt = 0;
        save();
    }

    static String status(Boss boss) {
        if (boss.killedAt == 0) return "Not tracked";
        long now = System.currentTimeMillis();
        if (now < boss.windowStart()) return "Spawns in " + duration(boss.windowStart() - now);
        if (boss.windowMinutes > 0 && now < boss.windowEnd()) {
            return "Window open · " + duration(boss.windowEnd() - now) + " left";
        }
        return boss.windowMinutes > 0 ? "Window passed " + duration(now - boss.windowEnd()) + " ago"
                : "Up since " + duration(now - boss.windowStart()) + " ago";
    }

    static int state(Boss boss) {
        if (boss.killedAt == 0) return 0;
        long now = System.currentTimeMillis();
        if (now < boss.windowStart()) return 1;
        if (boss.windowMinutes == 0 || now < boss.windowEnd()) return 2;
        return 3;
    }

    static String duration(long ms) {
        long s = Math.max(0, ms / 1000);
        long h = s / 3600, m = (s / 60) % 60, sec = s % 60;
        return h > 0 ? String.format(Locale.ROOT, "%d:%02d:%02d", h, m, sec)
                : String.format(Locale.ROOT, "%d:%02d", m, sec);
    }


    static synchronized void onActivityResumed(Activity activity) {
        sActivity = new WeakReference<>(activity);
        if (!sTicking) {
            sTicking = true;
            sHandler.postDelayed(ShaderFxBossTimers::tick, CHECK_INTERVAL_MS);
        }
    }

    private static void tick() {
        List<String> alerts = new ArrayList<>();
        synchronized (ShaderFxBossTimers.class) {
            load();
            long now = System.currentTimeMillis();
            for (Boss b : sBosses) {
                if (b.killedAt == 0) continue;
                if (!b.openAlerted && now >= b.windowStart()) {
                    b.openAlerted = true;
                    if (b.windowMinutes == 0 || now < b.windowEnd()) {
                        alerts.add(b.windowMinutes > 0 ? b.name + ": spawn window open ("
                                + b.windowMinutes + " min)" : b.name + " has respawned");
                    } else {
                        b.closeAlerted = true;
                    }
                }
                if (b.windowMinutes > 0 && b.openAlerted && !b.closeAlerted && now >= b.windowEnd()) {
                    b.closeAlerted = true;
                    alerts.add(b.name + ": spawn window closed");
                }
            }
        }
        Activity activity = sActivity.get();
        if (activity != null && !activity.isFinishing()) {
            for (String alert : alerts) Toast.makeText(activity, "⚔ " + alert, Toast.LENGTH_LONG).show();
        }
        sHandler.postDelayed(ShaderFxBossTimers::tick, CHECK_INTERVAL_MS);
    }


    private static void load() {
        if (sLoaded) return;
        sLoaded = true;
        String text = ShaderFxFiles.read(FILE);
        if (text == null) return;
        long now = System.currentTimeMillis();
        for (String line : text.split("\n")) {
            line = line.trim();
            if (line.isEmpty() || line.startsWith("#")) continue;
            String[] f = line.split("\\|");
            if (f.length < 2) continue;
            try {
                Boss b = new Boss(f[0].trim(), Integer.parseInt(f[1].trim()),
                        f.length > 2 ? Integer.parseInt(f[2].trim()) : 0,
                        f.length > 3 ? Long.parseLong(f[3].trim()) : 0);
                b.openAlerted = b.killedAt != 0 && now >= b.windowStart();
                b.closeAlerted = b.killedAt != 0 && now >= b.windowEnd();
                sBosses.add(b);
            } catch (NumberFormatException ignored) {
            }
        }
    }

    private static void save() {
        StringBuilder out = new StringBuilder(
                "# Boss timers: name|respawn minutes|spawn window minutes|kill time (ms, 0 = not tracked)\n");
        for (Boss b : sBosses) {
            out.append(b.name.replace('|', '/')).append('|').append(b.respawnMinutes).append('|')
                    .append(b.windowMinutes).append('|').append(b.killedAt).append('\n');
        }
        ShaderFxFiles.write(FILE, out.toString());
    }
}
