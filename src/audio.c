/*
 * Listens to the sink monitor through libpulse-simple (PipeWire speaks it),
 * runs a 1024-point FFT every 512 samples and keeps three bands, a level and
 * a beat flag. Each band is divided by its own slowly falling peak, so quiet
 * films and loud music both land around 0..1.
 */
#include "audio.h"

#include <math.h>
#include <pthread.h>
#include <pulse/error.h>
#include <pulse/simple.h>
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>

#define RATE 48000
#define N 1024
#define HOP 512

static pthread_t thr;
static atomic_bool running;
static pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER;
static AudioState shared;
static float gain_ = 1.0f;
static char source_[128];

static void fft(float *re, float *im, int n) {
    for (int i = 1, j = 0; i < n; i++) {
        int bit = n >> 1;
        for (; j & bit; bit >>= 1) j ^= bit;
        j ^= bit;
        if (i < j) { float t = re[i]; re[i] = re[j]; re[j] = t; t = im[i]; im[i] = im[j]; im[j] = t; }
    }
    for (int len = 2; len <= n; len <<= 1) {
        float a = -2 * (float)M_PI / len;
        float wr = cosf(a), wi = sinf(a);
        for (int i = 0; i < n; i += len) {
            float cr = 1, ci = 0;
            for (int k = 0; k < len / 2; k++) {
                float ur = re[i + k], ui = im[i + k];
                float vr = re[i + k + len / 2] * cr - im[i + k + len / 2] * ci;
                float vi = re[i + k + len / 2] * ci + im[i + k + len / 2] * cr;
                re[i + k] = ur + vr; im[i + k] = ui + vi;
                re[i + k + len / 2] = ur - vr; im[i + k + len / 2] = ui - vi;
                float t = cr * wr - ci * wi;
                ci = cr * wi + ci * wr;
                cr = t;
            }
        }
    }
}

static float band(const float *mag, float f0, float f1) {
    int a = (int)(f0 * N / RATE), b = (int)(f1 * N / RATE);
    if (a < 1) a = 1;
    if (b > N / 2) b = N / 2;
    float s = 0;
    for (int i = a; i < b; i++) s += mag[i];
    return b > a ? s / (b - a) : 0;
}

static void *run(void *arg) {
    pa_sample_spec ss = {.format = PA_SAMPLE_FLOAT32LE, .rate = RATE, .channels = 1};
    pa_buffer_attr ba = {.maxlength = (uint32_t)-1, .fragsize = HOP * sizeof(float)};
    int err = 0;
    pa_simple *pa = pa_simple_new(NULL, "mira", PA_STREAM_RECORD, source_[0] ? source_ : NULL, "visuals", &ss, NULL,
                                  &ba, &err);
    if (!pa) {
        fprintf(stderr, "mira: audio off (%s)\n", pa_strerror(err));
        running = false;
        return NULL;
    }
    float ring[N] = {0}, buf[HOP], re[N], im[N], mag[N / 2 + 1], win[N];
    for (int i = 0; i < N; i++) win[i] = 0.5f - 0.5f * cosf(2 * (float)M_PI * i / (N - 1));
    float peak[4] = {1e-4f, 1e-4f, 1e-4f, 1e-4f}, sm[4] = {0};
    float bass_avg = 0, beat = 0, last_bass = 0;
    int beats = 0, cooldown = 0;
    while (running) {
        if (pa_simple_read(pa, buf, sizeof buf, &err) < 0) break;
        memmove(ring, ring + HOP, (N - HOP) * sizeof(float));
        memcpy(ring + N - HOP, buf, HOP * sizeof(float));
        for (int i = 0; i < N; i++) { re[i] = ring[i] * win[i]; im[i] = 0; }
        fft(re, im, N);
        for (int i = 0; i <= N / 2; i++) mag[i] = sqrtf(re[i] * re[i] + im[i] * im[i]);
        float v[4];
        v[0] = band(mag, 30, 160);
        v[1] = band(mag, 160, 2000);
        v[2] = band(mag, 2000, 12000);
        float rms = 0;
        for (int i = 0; i < HOP; i++) rms += buf[i] * buf[i];
        v[3] = sqrtf(rms / HOP);
        float g;
        pthread_mutex_lock(&mu);
        g = gain_;
        pthread_mutex_unlock(&mu);
        for (int k = 0; k < 4; k++) {
            /* auto gain: peaks fall slowly (~10 s), so the scale follows the material */
            peak[k] = fmaxf(peak[k] * 0.9995f, v[k]);
            if (peak[k] < 1e-4f) peak[k] = 1e-4f;
            float x = fminf(v[k] / peak[k] * g, 1.5f);
            /* silence must read as silence, not as noise blown up by auto gain */
            if (v[3] < 0.002f) x = 0;
            float a = x > sm[k] ? 0.5f : 0.12f;   /* fast attack, slower release */
            sm[k] += (x - sm[k]) * a;
        }
        /* a beat: bass jumps well above its recent average while rising */
        bass_avg += (sm[0] - bass_avg) * 0.05f;
        if (cooldown > 0) cooldown--;
        if (sm[0] > bass_avg * 1.35f + 0.08f && sm[0] > last_bass && cooldown == 0 && v[3] > 0.002f) {
            beat = 1;
            beats++;
            cooldown = 18; /* ~0.2 s at 94 analyses per second */
        }
        last_bass = sm[0];
        beat *= 0.9f;
        pthread_mutex_lock(&mu);
        shared.bass = sm[0];
        shared.mid = sm[1];
        shared.treble = sm[2];
        shared.level = sm[3];
        shared.beat = beat;
        shared.beats = beats;
        pthread_mutex_unlock(&mu);
    }
    pa_simple_free(pa);
    running = false;
    return NULL;
}

void audio_start(const char *source, float gain) {
    if (running) return;
    snprintf(source_, sizeof source_, "%s", source ? source : "");
    gain_ = gain;
    running = true;
    if (pthread_create(&thr, NULL, run, NULL) != 0) running = false;
    else pthread_detach(thr);
}

void audio_set_gain(float gain) {
    pthread_mutex_lock(&mu);
    gain_ = gain;
    pthread_mutex_unlock(&mu);
}

void audio_stop(void) { running = false; }

AudioState audio_get(void) {
    pthread_mutex_lock(&mu);
    AudioState s = shared;
    pthread_mutex_unlock(&mu);
    return s;
}
