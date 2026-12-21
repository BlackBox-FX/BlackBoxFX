package top.niunaijun.blackbox.closecode;

import java.io.File;
import java.io.FileOutputStream;
import java.nio.charset.StandardCharsets;
import java.util.concurrent.Executors;
import java.util.concurrent.ExecutorService;
import java.util.ArrayList;
import java.util.List;
import java.util.Locale;

/**
 * The timers addon's list: each timer's name, length, colour and repeat setting, plus where it is
 * (not started, running, paused, in its window, done). A boss timer (ShaderFxBosses) runs for the
 * respawn time, then for its spawn window (WINDOW), then is done. Kept in Download/ShaderFx/timers.txt. A running timer is
 * stored as the wall-clock time it ends, so it keeps counting while the game is closed.
 * Shared by the panel (ShaderFxAddons) and the settings page (ShaderFxMenu).
 */
final class ShaderFxTimers {
    static final int IDLE = 0, RUNNING = 1, PAUSED = 2, DONE = 3, WINDOW = 4;
    static final int[] COLORS = {0xFF2E7DD1, 0xFF36C95A, 0xFF8E5BD6, 0xFFE08A2E, 0xFF26A69A, 0xFFD6589B};

    static final class Timer {
        String name;
        int seconds;       // its length
        int color;
        boolean repeat;    // starts again by itself when it runs out
        boolean shown = true;  // on the panel (ticked in the settings)
        int window;        // seconds of spawn window after it runs out (boss timers), 0 = none
        int state = IDLE;
        long endAt;        // RUNNING: wall-clock ms it runs out
        long left;         // PAUSED: ms left

        long msLeft(long now) {
            switch (state) {
                case RUNNING:
                case WINDOW: return Math.max(0, endAt - now);
                case PAUSED: return left;
                case DONE: return 0;
                default: return seconds * 1000L;
            }
        }
    }

    private static final File FILE = new File(ShaderFxFiles.DIR, "timers.txt");
    private static final List<Timer> LIST = new ArrayList<>();
    private static boolean loaded;

    private ShaderFxTimers() {
    }

    static synchronized List<Timer> all() {
        load();
        return new ArrayList<>(LIST);
    }

    private static void load() {
        if (loaded) return;
        loaded = true;
        LIST.clear();
        String text = ShaderFxFiles.read(FILE);
        if (text == null) return;
        for (String line : text.split("\n")) {
            String[] f = line.split("\t", -1);
            if (f.length < 7) continue;
            try {
                Timer t = new Timer();
                t.name = f[0];
                t.seconds = Math.max(1, Integer.parseInt(f[1]));
                t.color = (int) Long.parseLong(f[2], 16);
                t.repeat = "1".equals(f[3]);
                t.state = Integer.parseInt(f[4]);
                t.endAt = Long.parseLong(f[5]);
                t.left = Long.parseLong(f[6]);
                t.shown = f.length < 8 || !"0".equals(f[7]);
                t.window = f.length < 9 ? 0 : Math.max(0, Integer.parseInt(f[8].trim()));
                LIST.add(t);
            } catch (RuntimeException ignored) {
                // a damaged line: skip it
            }
        }
    }

    static synchronized void shownIndices(List<Integer> indices) {
        load();
        indices.clear();
        for (int i = 0; i < LIST.size(); ++i) if (LIST.get(i).shown) indices.add(i);
    }

    static synchronized Timer get(int i) { return LIST.get(i); }

    // One ordered writer. Keep the newest complete snapshot if storage falls behind.
    private static final ExecutorService WRITER = Executors.newSingleThreadExecutor();
    private static String pending;
    private static boolean writing;

    private static void drain() {
        for (;;) {
            String snapshot;
            synchronized (ShaderFxTimers.class) {
                if (pending == null) { writing = false; return; }
                snapshot = pending;
                pending = null;
            }
            File tmp = new File(FILE.getParentFile(), "timers.txt.tmp");
            try {
                try (FileOutputStream stream = new FileOutputStream(tmp)) {
                    stream.write(snapshot.getBytes(StandardCharsets.UTF_8));
                    stream.getFD().sync();
                }
                if (android.os.Build.VERSION.SDK_INT >= 26) {
                    java.nio.file.Files.move(tmp.toPath(), FILE.toPath(),
                            java.nio.file.StandardCopyOption.ATOMIC_MOVE,
                            java.nio.file.StandardCopyOption.REPLACE_EXISTING);
                } else if (!tmp.renameTo(FILE)) {
                    throw new java.io.IOException("Timer file rename failed");
                }
            } catch (java.io.IOException | SecurityException error) {
                System.err.println("ShaderFx timer save failed: " + error);
            }
        }
    }

    private static void save() {
        StringBuilder b = new StringBuilder();
        for (Timer t : LIST) {
            b.append(clean(t.name)).append('\t').append(t.seconds).append('\t')
                    .append(String.format(Locale.ROOT, "%08x", t.color)).append('\t').append(t.repeat ? 1 : 0).append('\t')
                    .append(t.state).append('\t').append(t.endAt).append('\t').append(t.left).append('\t')
                    .append(t.shown ? 1 : 0).append('\t').append(t.window).append('\n');
        }
        pending = b.toString();
        if (!writing) {
            writing = true;
            WRITER.execute(ShaderFxTimers::drain);
        }
    }

    private static String clean(String s) {
        return s == null ? "" : s.replace('\t', ' ').replace('\n', ' ').trim();
    }

    /** Moves running timers on: one that ran out repeats or becomes done. */
    static synchronized void tick(long now) {
        load();
        boolean changed = false;
        for (Timer t : LIST) {
            if (t.state == WINDOW && now >= t.endAt) {
                t.state = DONE;
                changed = true;
                continue;
            }
            if (t.state != RUNNING || now < t.endAt) continue;
            changed = true;
            if (t.window > 0 && !t.repeat) {  // respawn time over: now its window
                t.endAt += t.window * 1000L;
                t.state = now < t.endAt ? WINDOW : DONE;
            } else if (t.repeat) {
                long len = t.seconds * 1000L;
                long behind = now - t.endAt;
                t.endAt += len * (behind / len + 1);
            } else {
                t.state = DONE;
            }
        }
        if (changed) save();
    }

    // ---- the panel's buttons ----
    /** Tap on a timer: start, pause, resume, or start again when done. */
    static synchronized void toggle(int i, long now) {
        tick(now);
        if (i < 0 || i >= LIST.size()) return;
        Timer t = LIST.get(i);
        switch (t.state) {
            case RUNNING:
                t.left = Math.max(0, t.endAt - now);
                t.state = PAUSED;
                break;
            case PAUSED:
                t.endAt = now + t.left;
                t.state = RUNNING;
                break;
            default:
                t.endAt = now + t.seconds * 1000L;
                t.state = RUNNING;
                break;
        }
        save();
    }

    static synchronized void reset(int i) {
        load();
        if (i < 0 || i >= LIST.size()) return;
        LIST.get(i).state = IDLE;
        save();
    }

    /** Resets the ones on the panel. */
    static synchronized void resetAll(List<Integer> page) {
        load();
        for (int i : page) if (i < LIST.size() && LIST.get(i).shown) LIST.get(i).state = IDLE;
        save();
    }

    static synchronized void setShown(int i, boolean shown) {
        load();
        if (i < 0 || i >= LIST.size()) return;
        LIST.get(i).shown = shown;
        save();
    }

    /** Pauses everything running on the panel; when nothing there is running, resumes what's paused. */
    static synchronized void pauseAll(long now, List<Integer> page) {
        tick(now);
        boolean anyRunning = false;
        for (int i : page) if (i < LIST.size()) anyRunning |= LIST.get(i).shown && LIST.get(i).state == RUNNING;
        for (int i : page) {
            if (i >= LIST.size()) continue;
            Timer t = LIST.get(i);
            if (!t.shown) continue;
            if (anyRunning && t.state == RUNNING) {
                t.left = Math.max(0, t.endAt - now);
                t.state = PAUSED;
            } else if (!anyRunning && t.state == PAUSED) {
                t.endAt = now + t.left;
                t.state = RUNNING;
            }
        }
        save();
    }

    // ---- the settings page ----
    /** Adds (index < 0) or changes a timer. A changed length starts it over. */
    static synchronized void put(int i, String name, int seconds, int color, boolean repeat) {
        load();
        Timer t;
        if (i < 0 || i >= LIST.size()) {
            t = new Timer();
            LIST.add(t);
        } else {
            t = LIST.get(i);
            if (t.seconds != seconds) t.state = IDLE;
        }
        t.name = clean(name).isEmpty() ? "Timer " + (LIST.indexOf(t) + 1) : clean(name);
        t.seconds = Math.max(1, seconds);
        t.color = color;
        t.repeat = repeat;
        save();
    }

    /**
     * A boss died in front of you: its timer (found by name, made if there isn't one) starts from the
     * full respawn time, then runs its window.
     */
    static synchronized void bossKilled(String name, int seconds, int window, long now) {
        tick(now);
        Timer t = null;
        for (Timer o : LIST) if (o.name != null && o.name.equalsIgnoreCase(name)) { t = o; break; }
        if (t == null) {
            t = new Timer();
            t.name = clean(name);
            t.color = COLORS[LIST.size() % COLORS.length];
            LIST.add(t);
        }
        t.seconds = Math.max(1, seconds);
        t.window = Math.max(0, window);
        t.repeat = false;
        t.endAt = now + t.seconds * 1000L;
        t.state = RUNNING;
        save();
    }

    static synchronized void remove(int i) {
        load();
        if (i < 0 || i >= LIST.size()) return;
        LIST.remove(i);
        save();
    }

    static synchronized void move(int i, int by) {
        load();
        int j = i + by;
        if (i < 0 || j < 0 || i >= LIST.size() || j >= LIST.size()) return;
        LIST.add(j, LIST.remove(i));
        save();
    }

    /** "1:05:00", "12:00", "0:45" */
    static String clock(long ms, boolean roundUp) {
        long s = roundUp ? (ms + 999) / 1000 : ms / 1000;
        if (s >= 3600) return String.format(Locale.ROOT, "%d:%02d:%02d", s / 3600, (s / 60) % 60, s % 60);
        return String.format(Locale.ROOT, "%d:%02d", s / 60, s % 60);
    }
}
