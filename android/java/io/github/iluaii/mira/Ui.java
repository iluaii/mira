package io.github.iluaii.mira;

import android.content.Context;
import android.content.res.ColorStateList;
import android.graphics.Canvas;
import android.graphics.Color;
import android.graphics.LinearGradient;
import android.graphics.Outline;
import android.graphics.Paint;
import android.graphics.RectF;
import android.graphics.Shader;
import android.graphics.Typeface;
import android.graphics.drawable.Drawable;
import android.graphics.drawable.GradientDrawable;
import android.graphics.drawable.RippleDrawable;
import android.graphics.drawable.StateListDrawable;
import android.view.Gravity;
import android.view.View;
import android.view.ViewGroup;
import android.view.ViewOutlineProvider;
import android.widget.TextView;

/** The look: night colours from mira's own dusk palette, soft cards, pills and chips. */
final class Ui {
    static final int BG = 0xFF0A0A0F;
    static final int CARD = 0xFF15151D;
    static final int CARD2 = 0xFF1E1E29;
    static final int LINE = 0xFF2A2A38;
    static final int TEXT = 0xFFF1EEF5;
    static final int DIM = 0xFF9A96A8;
    static final int FAINT = 0xFF6B6779;
    static final int ACCENT = 0xFFFF8C52;     /* mira's dusk orange */
    static final int ACCENT2 = 0xFFA57BFF;    /* and its violet */

    static final Typeface MEDIUM = Typeface.create("sans-serif-medium", Typeface.NORMAL);
    static final Typeface LIGHT = Typeface.create("sans-serif-light", Typeface.NORMAL);
    static final Typeface MONO = Typeface.MONOSPACE;

    static int dp(Context c, float v) {
        return Math.round(v * c.getResources().getDisplayMetrics().density);
    }

    static GradientDrawable round(int color, float radius) {
        GradientDrawable g = new GradientDrawable();
        g.setColor(color);
        g.setCornerRadius(radius);
        return g;
    }

    static GradientDrawable gradient(float radius) {
        GradientDrawable g = new GradientDrawable(GradientDrawable.Orientation.TL_BR, new int[] {ACCENT, 0xFFE0567A, ACCENT2});
        g.setCornerRadius(radius);
        return g;
    }

    static Drawable ripple(Drawable content, float radius) {
        return new RippleDrawable(ColorStateList.valueOf(0x33FFFFFF), content, round(Color.WHITE, radius));
    }

    static TextView text(Context c, String s, float sp, int color, Typeface tf) {
        TextView t = new TextView(c);
        t.setText(s);
        t.setTextSize(sp);
        t.setTextColor(color);
        t.setTypeface(tf);
        t.setLineSpacing(0, 1.15f);
        return t;
    }

    /** a rounded button: filled (gradient), tonal or quiet */
    static TextView pill(Context c, String s, int style) {
        TextView t = text(c, s, 15, TEXT, MEDIUM);
        t.setGravity(Gravity.CENTER);
        t.setSingleLine(true);
        int r = dp(c, 26);
        t.setMinHeight(dp(c, 52));
        t.setPadding(dp(c, 16), 0, dp(c, 16), 0);
        Drawable bg = style == 0 ? gradient(r) : style == 1 ? round(CARD2, r) : round(0x00000000, r);
        if (style == 2) {
            GradientDrawable g = round(0x00000000, r);
            g.setStroke(dp(c, 1), LINE);
            bg = g;
        }
        t.setBackground(ripple(bg, r));
        t.setClickable(true);
        t.setFocusable(true);
        return t;
    }

    /** a round icon button */
    static TextView icon(Context c, String glyph, boolean strong) {
        TextView t = text(c, glyph, 20, TEXT, MEDIUM);
        t.setGravity(Gravity.CENTER);
        int s = dp(c, 56);
        t.setMinWidth(s);
        t.setMinHeight(s);
        GradientDrawable g = new GradientDrawable();
        g.setShape(GradientDrawable.OVAL);
        if (strong) {
            g.setColors(new int[] {ACCENT, ACCENT2});
            g.setOrientation(GradientDrawable.Orientation.TL_BR);
        } else {
            g.setColor(CARD2);
        }
        GradientDrawable mask = new GradientDrawable();
        mask.setShape(GradientDrawable.OVAL);
        mask.setColor(Color.WHITE);
        t.setBackground(new RippleDrawable(ColorStateList.valueOf(0x33FFFFFF), g, mask));
        t.setClickable(true);
        return t;
    }

    /** a chip that can be on or off */
    static TextView chip(Context c, String s) {
        TextView t = text(c, s, 14, TEXT, MEDIUM);
        t.setGravity(Gravity.CENTER);
        t.setSingleLine(true);
        int r = dp(c, 18);
        t.setPadding(dp(c, 14), dp(c, 8), dp(c, 14), dp(c, 8));
        StateListDrawable sl = new StateListDrawable();
        GradientDrawable on = round(0x33FF8C52, r);
        on.setStroke(dp(c, 1), ACCENT);
        GradientDrawable off = round(CARD2, r);
        off.setStroke(dp(c, 1), LINE);
        sl.addState(new int[] {android.R.attr.state_selected}, on);
        sl.addState(new int[] {}, off);
        t.setBackground(new RippleDrawable(ColorStateList.valueOf(0x33FFFFFF), sl, round(Color.WHITE, r)));
        t.setTextColor(new ColorStateList(new int[][] {{android.R.attr.state_selected}, {}}, new int[] {TEXT, DIM}));
        t.setClickable(true);
        return t;
    }

    static void rounded(View v, final float radius) {
        v.setOutlineProvider(new ViewOutlineProvider() {
            @Override
            public void getOutline(View view, Outline o) {
                o.setRoundRect(0, 0, view.getWidth(), view.getHeight(), radius);
            }
        });
        v.setClipToOutline(true);
    }

    /** children laid out left to right, wrapping into rows */
    static class Flow extends ViewGroup {
        private final int gap;

        Flow(Context c) {
            super(c);
            gap = dp(c, 8);
        }

        @Override
        protected void onMeasure(int ws, int hs) {
            int width = MeasureSpec.getSize(ws), x = 0, y = 0, row = 0;
            for (int i = 0; i < getChildCount(); i++) {
                View ch = getChildAt(i);
                if (ch.getVisibility() == GONE) continue;
                measureChild(ch, MeasureSpec.makeMeasureSpec(width, MeasureSpec.AT_MOST), MeasureSpec.UNSPECIFIED);
                int w = ch.getMeasuredWidth(), h = ch.getMeasuredHeight();
                if (x > 0 && x + w > width) {
                    x = 0;
                    y += row + gap;
                    row = 0;
                }
                x += w + gap;
                row = Math.max(row, h);
            }
            setMeasuredDimension(width, y + row);
        }

        @Override
        protected void onLayout(boolean changed, int l, int t, int r, int b) {
            int width = r - l, x = 0, y = 0, row = 0;
            for (int i = 0; i < getChildCount(); i++) {
                View ch = getChildAt(i);
                if (ch.getVisibility() == GONE) continue;
                int w = ch.getMeasuredWidth(), h = ch.getMeasuredHeight();
                if (x > 0 && x + w > width) {
                    x = 0;
                    y += row + gap;
                    row = 0;
                }
                ch.layout(x, y, x + w, y + h);
                x += w + gap;
                row = Math.max(row, h);
            }
        }
    }

    /** four glowing bars: bass, mid, treble, beat */
    static class Meter extends View {
        private final float[] v = new float[4], shown = new float[4];
        private final Paint bar = new Paint(Paint.ANTI_ALIAS_FLAG), back = new Paint(Paint.ANTI_ALIAS_FLAG),
                label = new Paint(Paint.ANTI_ALIAS_FLAG);
        private final String[] names = {"бас", "середина", "верх", "бит"};
        private final RectF rf = new RectF();

        Meter(Context c) {
            super(c);
            back.setColor(CARD2);
            label.setColor(DIM);
            label.setTextSize(dp(c, 12));
            label.setTypeface(MEDIUM);
            setMinimumHeight(dp(c, 120));
        }

        void set(float bass, float mid, float treble, float beat) {
            v[0] = bass;
            v[1] = mid;
            v[2] = treble;
            v[3] = beat;
            postInvalidateOnAnimation();
        }

        @Override
        protected void onDraw(Canvas cv) {
            int n = 4, w = getWidth(), h = getHeight();
            float pad = dp(getContext(), 10), lh = dp(getContext(), 20);
            float bw = (w - pad * (n - 1)) / n, top = 0, bottom = h - lh;
            boolean moving = false;
            for (int i = 0; i < n; i++) {
                float target = Math.min(Math.max(v[i], 0), 1.2f) / 1.2f;
                shown[i] += (target - shown[i]) * 0.35f;
                if (Math.abs(target - shown[i]) > 0.002f) moving = true;
                float x = i * (bw + pad);
                rf.set(x, top, x + bw, bottom);
                cv.drawRoundRect(rf, bw / 4, bw / 4, back);
                float y = bottom - (bottom - top) * shown[i];
                rf.set(x, y, x + bw, bottom);
                bar.setShader(new LinearGradient(0, bottom, 0, top, ACCENT, ACCENT2, Shader.TileMode.CLAMP));
                if (shown[i] > 0.01f) cv.drawRoundRect(rf, bw / 4, bw / 4, bar);
                float tw = label.measureText(names[i]);
                cv.drawText(names[i], x + (bw - tw) / 2, h - dp(getContext(), 4), label);
            }
            if (moving) postInvalidateOnAnimation();
        }
    }

    private Ui() {}
}
