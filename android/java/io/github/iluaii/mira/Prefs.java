package io.github.iluaii.mira;

import android.content.Context;
import android.content.SharedPreferences;
import android.graphics.Bitmap;
import android.graphics.BitmapFactory;
import android.util.DisplayMetrics;

import java.io.File;
import java.util.Arrays;
import java.util.Comparator;

/** Settings live in SharedPreferences; every change is passed straight to the engine. */
final class Prefs {
    /** key, default; the keys are what Native.set understands */
    static final String[] KEYS = {
        "duration", "transition", "scale", "fps", "speed",
        "abstract", "wallpaper", "simulation", "space", "labyrinth", "visitors",
        "touch", "night", "taste", "weather", "piles", "guard", "favorites",
        "sound", "sound_react", "sound_gain",
    };
    static final float[] DEFAULTS = {
        90, 6, 0.5f, 30, 1,
        1, 1, 0.7f, 0.8f, 0.6f, 300,
        1, 1, 1, 1, 1, 1, 0.25f,
        0, 1, 1,
    };

    private static boolean applied;

    static SharedPreferences sp(Context c) {
        return c.getSharedPreferences("mira", Context.MODE_PRIVATE);
    }

    static float get(Context c, String key) {
        for (int i = 0; i < KEYS.length; i++)
            if (KEYS[i].equals(key)) return sp(c).getFloat(key, DEFAULTS[i]);
        return sp(c).getFloat(key, 1);
    }

    static void put(Context c, String key, float v) {
        sp(c).edit().putFloat(key, v).apply();
        Native.set(key, v);
    }

    /** once per process: hand every setting and the picture to the engine */
    static synchronized void applyAll(Context c) {
        if (applied) return;
        applied = true;
        Native.init(c.getFilesDir().getAbsolutePath());
        SharedPreferences p = sp(c);
        for (int i = 0; i < KEYS.length; i++) Native.set(KEYS[i], p.getFloat(KEYS[i], DEFAULTS[i]));
        for (String k : Native.kinds()) {
            String name = k.substring(0, k.indexOf('|'));
            Native.set("kind:" + name, p.getBoolean("kind:" + name, true) ? 1 : 0);
        }
        loadWall(c);
    }

    static File wallFile(Context c) {
        return new File(c.getFilesDir(), "wall.img");
    }

    /** decodes the chosen picture, cropped to the screen's shape, and its palette */
    static void loadWall(Context c) {
        File f = wallFile(c);
        if (!f.exists()) {
            Native.setWall(null, 0, 0, null);
            return;
        }
        DisplayMetrics dm = c.getResources().getDisplayMetrics();
        int sw = Math.min(dm.widthPixels, dm.heightPixels), sh = Math.max(dm.widthPixels, dm.heightPixels);
        BitmapFactory.Options o = new BitmapFactory.Options();
        o.inJustDecodeBounds = true;
        BitmapFactory.decodeFile(f.getAbsolutePath(), o);
        if (o.outWidth <= 0 || o.outHeight <= 0) {
            Native.setWall(null, 0, 0, null);
            return;
        }
        int sample = 1;
        while (o.outWidth / (sample * 2) >= 720 && o.outHeight / (sample * 2) >= 720) sample *= 2;
        o = new BitmapFactory.Options();
        o.inSampleSize = sample;
        Bitmap b = BitmapFactory.decodeFile(f.getAbsolutePath(), o);
        if (b == null) {
            Native.setWall(null, 0, 0, null);
            return;
        }
        /* cover the screen: crop the middle to its aspect */
        float want = (float) sw / sh;
        int bw = b.getWidth(), bh = b.getHeight();
        int cw = bw, ch = bh;
        if ((float) bw / bh > want) cw = Math.round(bh * want);
        else ch = Math.round(bw / want);
        int tw = Math.min(cw, 720), th = Math.round(tw / want);
        Bitmap crop = Bitmap.createBitmap(b, (bw - cw) / 2, (bh - ch) / 2, cw, ch);
        Bitmap s = Bitmap.createScaledBitmap(crop, tw, th, true);
        int[] px = new int[tw * th];
        s.getPixels(px, 0, tw, 0, 0, tw, th);
        Native.setWall(px, tw, th, palette(s));
    }

    /** dark, mid, accent, light: what fwm reads from its theme, here from the picture */
    static float[] palette(Bitmap b) {
        Bitmap s = Bitmap.createScaledBitmap(b, 32, 32, true);
        int[] px = new int[32 * 32];
        s.getPixels(px, 0, 32, 0, 0, 32, 32);
        int n = px.length;
        float[][] c = new float[n][4];
        for (int i = 0; i < n; i++) {
            float r = ((px[i] >> 16) & 255) / 255f, g = ((px[i] >> 8) & 255) / 255f, bl = (px[i] & 255) / 255f;
            c[i][0] = r;
            c[i][1] = g;
            c[i][2] = bl;
            c[i][3] = 0.299f * r + 0.587f * g + 0.114f * bl;
        }
        Arrays.sort(c, new Comparator<float[]>() {
            @Override
            public int compare(float[] x, float[] y) {
                return Float.compare(x[3], y[3]);
            }
        });
        float[] out = new float[12];
        avg(c, 0, n / 8, out, 0, 0.6f);
        avg(c, n * 2 / 5, n * 3 / 5, out, 3, 1);
        avg(c, n * 7 / 8, n, out, 9, 1);
        /* accent: the most colourful of the brighter half */
        float best = -1;
        for (int i = n / 3; i < n; i++) {
            float mx = Math.max(c[i][0], Math.max(c[i][1], c[i][2])), mn = Math.min(c[i][0], Math.min(c[i][1], c[i][2]));
            float sat = (mx - mn) * (0.5f + mx);
            if (sat > best) {
                best = sat;
                out[6] = c[i][0];
                out[7] = c[i][1];
                out[8] = c[i][2];
            }
        }
        return out;
    }

    private static void avg(float[][] c, int from, int to, float[] out, int at, float k) {
        float r = 0, g = 0, b = 0;
        int n = Math.max(to - from, 1);
        for (int i = from; i < to; i++) {
            r += c[i][0];
            g += c[i][1];
            b += c[i][2];
        }
        out[at] = r / n * k;
        out[at + 1] = g / n * k;
        out[at + 2] = b / n * k;
    }

    private Prefs() {}
}
