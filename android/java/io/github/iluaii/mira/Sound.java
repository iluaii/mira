package io.github.iluaii.mira;

import android.Manifest;
import android.content.Context;
import android.content.pm.PackageManager;
import android.media.AudioFormat;
import android.media.AudioRecord;
import android.media.MediaRecorder;
import android.media.audiofx.Visualizer;
import android.os.Build;

/**
 * Feeds the engine's sound analysis (audio.c's, in jni/android.c) while a
 * wallpaper is visible: mode 1 listens to what the phone plays (the
 * Visualizer on the output mix), mode 2 to the microphone. Both need the
 * RECORD_AUDIO permission. Nothing listens while the wallpaper is hidden.
 */
final class Sound {
    static final int OFF = 0, PLAYING = 1, MIC = 2;

    private static int visible;          /* visible wallpaper engines */
    private static int running = OFF;
    private static Visualizer vis;
    private static Thread mic;
    private static volatile boolean micOn;
    private static String status = "выключен";

    static synchronized String status() {
        return status;
    }

    static boolean allowed(Context c) {
        return Build.VERSION.SDK_INT < 23
                || c.checkSelfPermission(Manifest.permission.RECORD_AUDIO) == PackageManager.PERMISSION_GRANTED;
    }

    /** a wallpaper engine became visible (+1) or hidden (-1) */
    static synchronized void visible(Context c, boolean v) {
        visible = Math.max(0, visible + (v ? 1 : -1));
        update(c);
    }

    /** start, stop or switch to what the settings say */
    static synchronized void update(Context c) {
        int want = Math.round(Prefs.get(c, "sound"));
        if (visible == 0) want = OFF;
        if (want != OFF && !allowed(c)) {
            stop();
            status = "нет разрешения на запись звука";
            return;
        }
        if (want == running) return;
        stop();
        if (want == PLAYING) startVisualizer();
        else if (want == MIC) startMic();
        else status = Math.round(Prefs.get(c, "sound")) == OFF ? "выключен" : "ждёт, пока обои видны";
    }

    private static void stop() {
        if (vis != null) {
            try {
                vis.setEnabled(false);
                vis.release();
            } catch (RuntimeException e) {
                /* already gone */
            }
            vis = null;
        }
        if (mic != null) {
            micOn = false;
            try {
                mic.join(500);
            } catch (InterruptedException e) {
                Thread.currentThread().interrupt();
            }
            mic = null;
        }
        running = OFF;
    }

    private static void startVisualizer() {
        try {
            Visualizer v = new Visualizer(0);
            v.setEnabled(false);
            v.setCaptureSize(Visualizer.getCaptureSizeRange()[1]);
            v.setScalingMode(Visualizer.SCALING_MODE_NORMALIZED);
            v.setDataCaptureListener(new Visualizer.OnDataCaptureListener() {
                private float[] buf = new float[0];

                @Override
                public void onWaveFormDataCapture(Visualizer vz, byte[] w, int rateMilliHz) {
                    if (buf.length != w.length) buf = new float[w.length];
                    /* unsigned 8-bit around 128 */
                    for (int i = 0; i < w.length; i++) buf[i] = ((w[i] & 0xff) - 128) / 128f;
                    Native.audio(buf, buf.length, rateMilliHz / 1000f, 0.012f);
                }

                @Override
                public void onFftDataCapture(Visualizer vz, byte[] fft, int rate) {}
            }, Visualizer.getMaxCaptureRate(), true, false);
            v.setEnabled(true);
            vis = v;
            running = PLAYING;
            status = "слушаю, что играет на телефоне";
        } catch (RuntimeException e) {
            status = "этот телефон не даёт слушать системный звук; попробуйте микрофон";
        }
    }

    private static void startMic() {
        final int rate = 44100;
        int min = AudioRecord.getMinBufferSize(rate, AudioFormat.CHANNEL_IN_MONO, AudioFormat.ENCODING_PCM_16BIT);
        final AudioRecord r;
        try {
            r = new AudioRecord(MediaRecorder.AudioSource.MIC, rate, AudioFormat.CHANNEL_IN_MONO,
                    AudioFormat.ENCODING_PCM_16BIT, Math.max(min, 4096) * 2);
            if (r.getState() != AudioRecord.STATE_INITIALIZED) {
                r.release();
                status = "микрофон недоступен";
                return;
            }
            r.startRecording();
        } catch (RuntimeException e) {
            status = "микрофон недоступен";
            return;
        }
        micOn = true;
        mic = new Thread(new Runnable() {
            @Override
            public void run() {
                short[] s = new short[512];
                float[] f = new float[512];
                while (micOn) {
                    int n = r.read(s, 0, s.length);
                    if (n <= 0) break;
                    for (int i = 0; i < n; i++) f[i] = s[i] / 32768f;
                    Native.audio(f, n, rate, 0.002f);
                }
                try {
                    r.stop();
                } catch (RuntimeException e) {
                    /* stopped already */
                }
                r.release();
            }
        }, "mira-mic");
        mic.start();
        running = MIC;
        status = "слушаю микрофон";
    }

    private Sound() {}
}
