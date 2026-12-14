package io.github.iluaii.mira;

import android.view.Surface;

/** The C side (jni/android.c): mira's engine, one render thread per surface. */
final class Native {
    static {
        System.loadLibrary("mira");
    }

    static native void init(String filesDir);
    static native long create(Surface surface);
    static native void resize(long h);
    static native void visible(long h, boolean v);
    /** action: 0 down, 1 move, 2 up, 3 double tap */
    static native void touch(long h, int action, float x, float y);
    static native void destroy(long h);
    static native void set(String key, float value);
    static native void setWall(int[] argb, int w, int h, float[] pal);
    /** 0 next, 1 favourite, 2 previous, 4 shake the numbers, 6 a random scene, 7 a paper visitor */
    static native void command(int c);
    /** new value for one gene: 0 formula, 1 bending, 2 colour, 3 behaviour, 4 all but the kind */
    static native void mutate(int gene);
    /** "0x..." or decimal; false if not a seed */
    static native boolean showSeed(String seed);
    static native void show(String kind);
    static native String now();
    /** samples -1..1 at rate Hz; below floor (RMS) it is silence */
    static native void audio(float[] pcm, int n, float rate, float floor);
    /** bass, mid, treble, level, beat */
    static native float[] audioLevels();
    /** "name|category" per kind; 0 abstract, 1 wallpaper, 2 simulation, 3 space, 4 labyrinth */
    static native String[] kinds();

    private Native() {}
}
