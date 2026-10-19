package top.niunaijun.blackbox.closecode;

import android.app.Activity;
import android.app.Dialog;
import android.graphics.Canvas;
import android.graphics.Paint;
import android.graphics.drawable.GradientDrawable;
import android.os.Handler;
import android.os.Looper;
import android.os.SystemClock;
import android.util.TypedValue;
import android.view.Gravity;
import android.view.InputDevice;
import android.view.MotionEvent;
import android.view.View;
import android.view.ViewGroup;
import android.view.Window;
import android.view.WindowManager;
import android.widget.TextView;
import android.widget.Toast;

import java.io.File;
import java.util.ArrayList;
import java.util.List;
import java.util.Locale;

final class ShaderFxMacro {
    private static final File FILE = new File(ShaderFxFiles.DIR, "macro.txt");

    static final class Step {
        float x, y;
        int holdMs;
        int delayMs;

        Step(float x, float y, int holdMs, int delayMs) {
            this.x = x;
            this.y = y;
            this.holdMs = holdMs;
            this.delayMs = delayMs;
        }
    }

    interface CaptureListener {
        void captured(float x, float y);
    }

    private static final Handler sHandler = new Handler(Looper.getMainLooper());
    private static final List<Step> sSteps = new ArrayList<>();
    private static boolean sLoaded;
    private static int sLoops;
    private static CaptureListener sCapture;

    private static Activity sActivity;
    private static boolean sRunning;
    private static int sStepIndex, sLoopsDone;
    private static boolean sFingerDown;
    private static long sDownTime;
    private static float sDownX, sDownY;
    private static Dialog sControl;
    private static TextView sControlText;

    private ShaderFxMacro() {
    }


    static List<Step> steps() {
        load();
        return sSteps;
    }

    static int loops() {
        load();
        return sLoops;
    }

    static void setLoops(int loops) {
        load();
        sLoops = Math.max(0, loops);
        save();
    }

    static void addStep(float x, float y) {
        load();
        Step last = sSteps.isEmpty() ? null : sSteps.get(sSteps.size() - 1);
        sSteps.add(new Step(x, y, last != null ? last.holdMs : 60, last != null ? last.delayMs : 500));
        save();
    }

    static void removeStep(Step step) {
        sSteps.remove(step);
        save();
    }

    static void clear() {
        sSteps.clear();
        save();
    }

    static void changed() {
        save();
    }


    static void capture(CaptureListener listener) {
        sCapture = listener;
    }

    static boolean isCapturing() {
        return sCapture != null;
    }

    static boolean onRealTouch(Activity activity, MotionEvent event) {
        if (sCapture == null) return false;
        if (event.getActionMasked() == MotionEvent.ACTION_UP) {
            View decor = activity.getWindow().getDecorView();
            float x = event.getX() / Math.max(1, decor.getWidth());
            float y = event.getY() / Math.max(1, decor.getHeight());
            CaptureListener listener = sCapture;
            sCapture = null;
            listener.captured(clamp01(x), clamp01(y));
        } else if (event.getActionMasked() == MotionEvent.ACTION_CANCEL) {
            sCapture = null;
            hideMarkers();
        }
        return true;
    }


    static boolean isRunning() {
        return sRunning;
    }

    static void start(Activity activity) {
        load();
        if (sRunning || sSteps.isEmpty()) return;
        sActivity = activity;
        sRunning = true;
        sStepIndex = 0;
        sLoopsDone = 0;
        showControl();
        sHandler.post(ShaderFxMacro::playStep);
    }

    static void stop() {
        if (!sRunning) return;
        sRunning = false;
        sHandler.removeCallbacksAndMessages(null);
        if (sFingerDown && sActivity != null) release();
        if (sControl != null) {
            sControl.dismiss();
            sControl = null;
        }
        if (sActivity != null) {
            Toast.makeText(sActivity, "Auto clicker stopped", Toast.LENGTH_SHORT).show();
        }
        sActivity = null;
    }

    static void onActivityPaused(Activity activity) {
        if (activity == sActivity) stop();
        if (sCapture != null) hideMarkers();
        sCapture = null;
    }

    private static void playStep() {
        if (!sRunning || sActivity == null) return;
        if (sStepIndex >= sSteps.size()) {
            sStepIndex = 0;
            sLoopsDone++;
            if (sLoops > 0 && sLoopsDone >= sLoops) {
                stop();
                return;
            }
        }
        Step step = sSteps.get(sStepIndex);
        View decor = sActivity.getWindow().getDecorView();
        float x = step.x * decor.getWidth();
        float y = step.y * decor.getHeight();
        sDownTime = SystemClock.uptimeMillis();
        sDownX = x;
        sDownY = y;
        sFingerDown = true;
        inject(sDownTime, sDownTime, MotionEvent.ACTION_DOWN, x, y);
        sHandler.postDelayed(() -> {
            release();
            sStepIndex++;
            updateControl();
            sHandler.postDelayed(ShaderFxMacro::playStep, Math.max(10, step.delayMs));
        }, Math.max(10, step.holdMs));
    }

    private static void release() {
        sFingerDown = false;
        inject(sDownTime, SystemClock.uptimeMillis(), MotionEvent.ACTION_UP, sDownX, sDownY);
    }

    private static void inject(long downTime, long eventTime, int action, float x, float y) {
        MotionEvent e = MotionEvent.obtain(downTime, eventTime, action, x, y, 0);
        e.setSource(InputDevice.SOURCE_TOUCHSCREEN);
        try {
            sActivity.dispatchTouchEvent(e);
        } finally {
            e.recycle();
        }
    }


    private static View sMarkers;

    static void showMarkers(Activity activity) {
        load();
        View decor = activity.getWindow().getDecorView();
        if (!(decor instanceof ViewGroup)) return;
        if (sMarkers != null && sMarkers.getParent() == decor) {
            sMarkers.invalidate();
            return;
        }
        hideMarkers();
        sMarkers = new MarkerView(activity);
        ((ViewGroup) decor).addView(sMarkers, new ViewGroup.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));
    }

    static void hideMarkers() {
        if (sMarkers == null) return;
        if (sMarkers.getParent() instanceof ViewGroup) ((ViewGroup) sMarkers.getParent()).removeView(sMarkers);
        sMarkers = null;
    }

    private static final class MarkerView extends View {
        private final Paint fill = new Paint(Paint.ANTI_ALIAS_FLAG);
        private final Paint ring = new Paint(Paint.ANTI_ALIAS_FLAG);
        private final Paint label = new Paint(Paint.ANTI_ALIAS_FLAG);
        private final float radius;

        MarkerView(Activity activity) {
            super(activity);
            float density = activity.getResources().getDisplayMetrics().density;
            radius = 16 * density;
            fill.setColor(0x994FC3F7);
            ring.setColor(0xFFFFFFFF);
            ring.setStyle(Paint.Style.STROKE);
            ring.setStrokeWidth(2 * density);
            label.setColor(0xFF0B1A22);
            label.setTextSize(14 * density);
            label.setTextAlign(Paint.Align.CENTER);
            label.setFakeBoldText(true);
            setClickable(false);
            setFocusable(false);
        }

        @Override
        public boolean onTouchEvent(MotionEvent event) {
            return false;
        }

        @Override
        protected void onDraw(Canvas canvas) {
            for (int i = 0; i < sSteps.size(); i++) {
                Step s = sSteps.get(i);
                float x = s.x * getWidth(), y = s.y * getHeight();
                canvas.drawCircle(x, y, radius, fill);
                canvas.drawCircle(x, y, radius, ring);
                canvas.drawText(String.valueOf(i + 1), x, y - (label.descent() + label.ascent()) / 2, label);
            }
        }
    }


    private static void showControl() {
        Activity a = sActivity;
        Dialog d = new Dialog(a, android.R.style.Theme_Material_Dialog_NoActionBar);
        d.requestWindowFeature(Window.FEATURE_NO_TITLE);
        TextView t = new TextView(a);
        t.setTextSize(TypedValue.COMPLEX_UNIT_SP, 14);
        t.setTextColor(0xFF0B1A22);
        int pad = Math.round(10 * a.getResources().getDisplayMetrics().density);
        t.setPadding(pad * 2, pad, pad * 2, pad);
        t.setOnClickListener(v -> stop());
        d.setContentView(t);
        d.setCancelable(false);

        Window w = d.getWindow();
        GradientDrawable bg = new GradientDrawable();
        bg.setColor(0xF04FC3F7);
        bg.setCornerRadius(pad * 2);
        w.setBackgroundDrawable(bg);
        WindowManager.LayoutParams lp = w.getAttributes();
        lp.gravity = Gravity.TOP | Gravity.CENTER_HORIZONTAL;
        lp.y = pad;
        lp.width = WindowManager.LayoutParams.WRAP_CONTENT;
        lp.height = WindowManager.LayoutParams.WRAP_CONTENT;
        lp.dimAmount = 0f;
        w.setAttributes(lp);
        w.clearFlags(WindowManager.LayoutParams.FLAG_DIM_BEHIND);
        w.addFlags(WindowManager.LayoutParams.FLAG_NOT_TOUCH_MODAL | WindowManager.LayoutParams.FLAG_NOT_FOCUSABLE);
        d.show();
        sControl = d;
        sControlText = t;
        updateControl();
    }

    private static void updateControl() {
        if (sControlText == null) return;
        String loop = sLoops > 0 ? String.format(Locale.ROOT, "loop %d/%d", sLoopsDone + 1, sLoops)
                : String.format(Locale.ROOT, "loop %d", sLoopsDone + 1);
        sControlText.setText(String.format(Locale.ROOT, "■  Stop auto clicker  ·  %s  ·  click %d/%d",
                loop, Math.min(sStepIndex + 1, sSteps.size()), sSteps.size()));
    }


    private static void load() {
        if (sLoaded) return;
        sLoaded = true;
        String text = ShaderFxFiles.read(FILE);
        if (text == null) return;
        for (String line : text.split("\n")) {
            line = line.trim();
            if (line.isEmpty() || line.startsWith("#")) continue;
            try {
                if (line.startsWith("loops=")) {
                    sLoops = Math.max(0, Integer.parseInt(line.substring(6).trim()));
                    continue;
                }
                String[] f = line.split("\\|");
                if (f.length < 4) continue;
                sSteps.add(new Step(clamp01(Float.parseFloat(f[0])), clamp01(Float.parseFloat(f[1])),
                        Integer.parseInt(f[2].trim()), Integer.parseInt(f[3].trim())));
            } catch (NumberFormatException ignored) {
            }
        }
    }

    private static void save() {
        StringBuilder out = new StringBuilder("# Auto clicker: loops (0 = until stopped), then x|y|hold ms|delay ms\n");
        out.append("loops=").append(sLoops).append('\n');
        for (Step s : sSteps) {
            out.append(String.format(Locale.ROOT, "%.4f|%.4f|%d|%d\n", s.x, s.y, s.holdMs, s.delayMs));
        }
        ShaderFxFiles.write(FILE, out.toString());
    }

    private static float clamp01(float v) {
        return Math.max(0f, Math.min(1f, v));
    }
}
