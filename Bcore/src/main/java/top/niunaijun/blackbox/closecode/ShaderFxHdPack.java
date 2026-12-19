package top.niunaijun.blackbox.closecode;

import android.opengl.EGL14;
import android.opengl.EGLConfig;
import android.opengl.EGLContext;
import android.opengl.EGLDisplay;
import android.opengl.EGLSurface;
import android.opengl.GLES20;
import android.os.Environment;

import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.util.ArrayList;
import java.util.Collections;
import java.util.List;
import java.util.Locale;
import java.util.regex.Matcher;
import java.util.regex.Pattern;
import java.util.zip.ZipEntry;
import java.util.zip.ZipInputStream;

/**
 * Offline install of the HD texture pack. Nothing is downloaded by the app: the player downloads
 * the pack parts (BlackBoxFX-HD-PC-partXofN.zip or BlackBoxFX-HD-Phone-partXofN.zip) with their
 * browser into Download/, and this unpacks them into Download/ShaderFx/textures/replace.
 * PC = BC7 (BlueStacks and other PC emulators), Phone = ASTC (phone GPUs have no BC7).
 */
final class ShaderFxHdPack {
    interface Progress {
        void on(String message, boolean finished, boolean ok);
    }

    static final File REPLACE = new File(ShaderFxFiles.DIR, "textures/replace");
    private static final Pattern PART = Pattern.compile("BlackBoxFX-HD-(PC|Phone)-part(\\d+)of(\\d+)\\.zip",
            Pattern.CASE_INSENSITIVE);
    private static volatile String sGpuPack;
    static volatile boolean busy;

    private ShaderFxHdPack() {
    }

    // ---- what the running game actually applied (taken when the game process starts) ----------
    private static boolean sAppliedOn;
    private static volatile int sAppliedCount = -1;
    private static volatile boolean sFilesChanged;  // a pack was installed during this session

    /** Called once at game start: HD on/off and installed textures as the game loads them. */
    static void snapshotApplied() {
        sAppliedOn = !"0".equals(ShaderFxFiles.readConfig().get("texture_replace"));
        // the pack is thousands of files and takes over a second to list: don't hold up the game's start
        new Thread(() -> sAppliedCount = installedCount(), "ShaderFxHdCount").start();
    }

    /** True when the HD switch or the installed textures differ from what this game session uses.
     *  May list the texture folder: never call it on the UI thread. */
    static boolean restartPending() {
        if (sAppliedCount < 0) return false;
        boolean on = !"0".equals(ShaderFxFiles.readConfig().get("texture_replace"));
        if (on != sAppliedOn) return true;
        return on && (sFilesChanged || installedCount() != sAppliedCount);
    }

    /**
     * Asks BlackBox (its launcher's ShortcutActivity, in the host app) to stop this game and start
     * it again. The "_B_|_target_" extra makes BlackBox pass the intent through untouched.
     */
    static boolean requestRestart(android.app.Activity activity) {
        ShaderFxFiles.flush();  // a setting changed a moment ago
        try {
            android.content.Intent i = new android.content.Intent();
            i.setComponent(new android.content.ComponentName(top.niunaijun.blackbox.BlackBoxCore.getHostPkg(),
                    "top.niunaijun.blackboxa.view.main.ShortcutActivity"));
            i.putExtra("pkg", activity.getPackageName());
            i.putExtra("userId", top.niunaijun.blackbox.app.BActivityThread.getUserId());
            i.putExtra("restart", true);
            i.putExtra("_B_|_target_", new android.content.Intent());
            i.addFlags(android.content.Intent.FLAG_ACTIVITY_NEW_TASK);
            activity.startActivity(i);
            return true;
        } catch (Throwable t) {
            android.util.Log.w("ShaderFx", "restart request failed: " + t);
            return false;
        }
    }

    /** "PC" if the GPU takes BC7, "Phone" if it takes ASTC, null if it can't tell. */
    static String devicePack() {
        if (sGpuPack != null) return sGpuPack;
        String ext = glExtensions();
        if (ext == null) return null;
        if (ext.contains("GL_EXT_texture_compression_bptc")) sGpuPack = "PC";
        else if (ext.contains("GL_KHR_texture_compression_astc_ldr")) sGpuPack = "Phone";
        else sGpuPack = "none";
        return sGpuPack;
    }

    // A throw-away 1x1 offscreen GL context, only to read which texture formats the GPU supports.
    private static String glExtensions() {
        EGLDisplay d = EGL14.eglGetDisplay(EGL14.EGL_DEFAULT_DISPLAY);
        if (d == EGL14.EGL_NO_DISPLAY) return null;
        int[] ver = new int[2];
        if (!EGL14.eglInitialize(d, ver, 0, ver, 1)) return null;
        int[] attr = {EGL14.EGL_RENDERABLE_TYPE, 0x40 /* EGL_OPENGL_ES3_BIT */, EGL14.EGL_SURFACE_TYPE,
                EGL14.EGL_PBUFFER_BIT, EGL14.EGL_NONE};
        EGLConfig[] cfg = new EGLConfig[1];
        int[] n = new int[1];
        if (!EGL14.eglChooseConfig(d, attr, 0, cfg, 0, 1, n, 0) || n[0] < 1) return null;
        EGLContext c = EGL14.eglCreateContext(d, cfg[0], EGL14.EGL_NO_CONTEXT,
                new int[]{EGL14.EGL_CONTEXT_CLIENT_VERSION, 3, EGL14.EGL_NONE}, 0);
        EGLSurface s = EGL14.eglCreatePbufferSurface(d, cfg[0],
                new int[]{EGL14.EGL_WIDTH, 1, EGL14.EGL_HEIGHT, 1, EGL14.EGL_NONE}, 0);
        String ext = null;
        if (c != EGL14.EGL_NO_CONTEXT && s != EGL14.EGL_NO_SURFACE && EGL14.eglMakeCurrent(d, s, s, c)) {
            ext = GLES20.glGetString(GLES20.GL_EXTENSIONS);
            EGL14.eglMakeCurrent(d, EGL14.EGL_NO_SURFACE, EGL14.EGL_NO_SURFACE, EGL14.EGL_NO_CONTEXT);
        }
        if (s != EGL14.EGL_NO_SURFACE) EGL14.eglDestroySurface(d, s);
        if (c != EGL14.EGL_NO_CONTEXT) EGL14.eglDestroyContext(d, c);
        return ext;
    }

    static final class Found {
        String pack;
        int total;
        final List<File> parts = new ArrayList<>();

        boolean complete() {
            return total > 0 && parts.size() == total;
        }

        long bytes() {
            long b = 0;
            for (File f : parts) b += f.length();
            return b;
        }
    }

    /** The pack parts in Download/ for `pack` ("PC" / "Phone"), in order. */
    static Found findParts(String pack) {
        Found found = new Found();
        found.pack = pack;
        // the real shared Download folder (inside BlackBox the "public directory" API points at the
        // app's virtual storage, so use the same fixed path as the ShaderFx files)
        File dl = new File(ShaderFxFiles.DIR).getParentFile();
        File[] files = dl != null ? dl.listFiles() : null;
        if (files == null) files = Environment.getExternalStoragePublicDirectory(Environment.DIRECTORY_DOWNLOADS).listFiles();
        if (files == null) return found;
        File[] byIndex = new File[0];
        for (File f : files) {
            Matcher m = PART.matcher(f.getName());
            if (!m.matches() || !m.group(1).equalsIgnoreCase(pack)) continue;
            int i = Integer.parseInt(m.group(2)), total = Integer.parseInt(m.group(3));
            if (total < 1 || total > 99 || i < 1 || i > total) continue;
            if (byIndex.length != total) byIndex = new File[total];
            byIndex[i - 1] = f;
            found.total = total;
        }
        for (File f : byIndex) if (f != null) found.parts.add(f);
        return found;
    }

    /** Pack parts of the other kind sitting in Download/ (to tell the player they got the wrong one). */
    static boolean otherPackPresent(String pack) {
        return findParts("PC".equals(pack) ? "Phone" : "PC").parts.size() > 0;
    }

    private static int sCount = -1;
    private static long sCountStamp;

    /** Installed HD textures. Lists the folder only when something was added or removed since. */
    static synchronized int installedCount() {
        long stamp = REPLACE.lastModified();
        if (sCount >= 0 && stamp == sCountStamp) return sCount;
        String[] names = REPLACE.list();
        int n = 0;
        if (names != null) for (String s : names) if (s.endsWith(".ktx")) n++;
        sCount = n;
        sCountStamp = stamp;
        return n;
    }

    private static synchronized void recount() {
        sCount = -1;
    }

    static String gb(long bytes) {
        return String.format(Locale.ROOT, "%.1f GB", bytes / 1073741824.0);
    }

    /** Unpacks every part into textures/replace (runs on its own thread; progress on any thread). */
    static void install(Found found, Progress progress) {
        if (busy) return;
        busy = true;
        new Thread(() -> {
            try {
                if (!REPLACE.isDirectory() && !REPLACE.mkdirs()) throw new IOException("can't create " + REPLACE);
                long total = found.bytes(), done = 0;
                int files = 0;
                byte[] buf = new byte[1 << 20];
                for (int p = 0; p < found.parts.size(); p++) {
                    File part = found.parts.get(p);
                    long partDone = 0;
                    try (InputStream raw = new FileInputStream(part);
                         CountingStream counted = new CountingStream(raw);
                         ZipInputStream zip = new ZipInputStream(counted)) {
                        ZipEntry e;
                        while ((e = zip.getNextEntry()) != null) {
                            String name = new File(e.getName()).getName();
                            if (e.isDirectory() || !name.endsWith(".ktx") || name.contains("..")) continue;
                            File tmp = new File(REPLACE, name + ".part");
                            try (OutputStream out = new FileOutputStream(tmp)) {
                                int r;
                                while ((r = zip.read(buf)) > 0) out.write(buf, 0, r);
                            }
                            File dst = new File(REPLACE, name);
                            if (!tmp.renameTo(dst)) {
                                dst.delete();
                                if (!tmp.renameTo(dst)) throw new IOException("can't write " + dst);
                            }
                            files++;
                            if (files % 200 == 0) {
                                long now = done + counted.count;
                                progress.on(String.format(Locale.ROOT, "Installing part %d of %d... %d%% (%d textures)",
                                        p + 1, found.parts.size(), (int) (100 * now / Math.max(1, total)), files), false, true);
                            }
                        }
                        partDone = counted.count;
                    }
                    done += Math.max(partDone, part.length());
                }
                sFilesChanged = true;
                recount();
                progress.on("Installed " + files + " HD textures. Restart the game to see them.", true, true);
            } catch (IOException | RuntimeException e) {
                progress.on("Install failed: " + e.getMessage() + " (is there enough free space?)", true, false);
            } finally {
                busy = false;
            }
        }, "ShaderFxHdPack").start();
    }

    static long deleteParts(Found found) {
        long freed = 0;
        for (File f : found.parts) {
            long len = f.length();
            if (f.delete()) freed += len;
        }
        return freed;
    }

    static long removeInstalled() {
        File[] files = REPLACE.listFiles();
        if (files == null) return 0;
        long freed = 0;
        for (File f : files) {
            String n = f.getName();
            if (n.endsWith(".ktx") || n.endsWith(".png") || n.endsWith(".part")) {
                long len = f.length();
                if (f.delete()) freed += len;
            }
        }
        recount();
        return freed;
    }

    /** Counts the compressed bytes read, for progress. */
    private static final class CountingStream extends InputStream {
        private final InputStream in;
        long count;

        CountingStream(InputStream in) {
            this.in = in;
        }

        @Override
        public int read() throws IOException {
            int b = in.read();
            if (b >= 0) count++;
            return b;
        }

        @Override
        public int read(byte[] b, int off, int len) throws IOException {
            int n = in.read(b, off, len);
            if (n > 0) count += n;
            return n;
        }

        @Override
        public void close() throws IOException {
            in.close();
        }
    }

    static List<File> sorted(List<File> files) {
        List<File> out = new ArrayList<>(files);
        Collections.sort(out);
        return out;
    }
}
