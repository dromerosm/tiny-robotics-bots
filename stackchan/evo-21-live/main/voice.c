#include "voice.h"
#include "codec.h"
#include "esp_opus_dec.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/idf_additions.h"
#include "freertos/task.h"
#include <math.h>
#include <stdio.h>
#include <string.h>

#define RING 16384 // their voice, 16 kHz samples: about 1 s (a power of two)
// Playback buffer. Wi-Fi delivers in bursts: a stall of 100 ms or more, then the packets it held.
// The target grows by a block at each underrun (up to TGT_MAX) and comes back by half a block after
// 10 s without one. Over the target by DRAIN, quiet blocks are skipped (no voice is cut); a jump
// back to the target is kept for a buffer over CUT.
// 160 ms, not evo-06-video's 100: on the StackChan the voice came 60 to 140 ms late two or three
// times a minute, and each time a 100 ms buffer ran dry in the middle of a word.
#define START   2560 // 160 ms buffered before playing starts: the target at the start of a talk
#define TGT_MAX 4160 // 260 ms
#define DRAIN   1600 // 100 ms over the target: skip quiet blocks
#define CUT     8000 // 500 ms buffered: jump back to the target (peer clock far off)
#define QUIET   300  // a block whose peak is below this is silence
#define PKTS    16   // Opus packets waiting for the decoder (320 ms at 20 ms each)
#define PKT_MAX 600  // the largest Opus packet kept (a 20 ms voice packet is 40 to 160 bytes)
#define PLC_MAX 3    // lost packets concealed in one gap (60 ms); a longer gap empties the buffer
#define PCM_MAX 960  // 60 ms at 16 kHz: the longest frame the decoder may give
#define BLK     320  // 20 ms at 16 kHz: what voice_tx and the player handle at once
#define L       128  // echo canceller taps at 16 kHz: 8 ms (the path measured is about 2 ms)
#define MU      0.6f // NLMS step of the background filter
#define FLOOR2                                                                                     \
    (200.0f * 200.0f) // regularisation: a reference this weak (rms) barely moves the filter
#define ADAPT2 (100.0f * 100.0f) // adapt only while the reference is above this (rms squared)
#define IDLE2                                                                                      \
    (30.0f * 30.0f)     // below this (rms squared) in the history and the block: speaker silent
#define COPY       0.7f // the foreground takes the background when its error is this much lower...
#define K_BETTER   3    // ...for this many blocks in a row
#define G_MIN      0.3f // residual echo suppression: at most -10 dB, to keep double talk intact
#define AGC_MAX    8.0f // uplink automatic gain: at most +18 dB...
#define AGC_PEAK   10000.0f // ...towards speech peaks of this size
#define AGC_SPEECH 500.0f   // peaks below this are noise: the gain does not follow them
#define AGC_START  4.0f     // +12 dB until the first speech says otherwise
#define NH         41       // 16 <-> 8 kHz low-pass (Kaiser, cut-off 3.7 kHz): -38 dB at 4.4 kHz
#define NX         ((NH + 1) / 2) // 8 kHz samples the interpolator reads: 21

static const float hlp[(NH + 1) / 2] = {
    // first half; the filter is symmetric
    -0.00006675f, 0.00016007f,  0.00045502f,  -0.00040199f, -0.00150850f, 0.00048143f,
    0.00365872f,  0.00020685f,  -0.00726250f, -0.00272256f, 0.01241189f,  0.00867048f,
    -0.01877900f, -0.02051160f, 0.02557861f,  0.04309990f,  -0.03169651f, -0.09250704f,
    0.03596481f,  0.31353301f,  0.46247131f,
};

// Downlink: their voice at 16 kHz, one producer (the network task, or the Opus task), one consumer
// (the playback task). PCMU is made 16 kHz as it arrives (voice_rx); Opus is decoded straight to 16
// kHz.
static int16_t *ring;
static volatile uint32_t wr, rd;
static volatile int run;
static TaskHandle_t player;
static int16_t
    rx_x[2 * NX]; // the interpolator's last 8 kHz samples, written twice: a window is contiguous
static int rx_p;
static volatile int play_stack = -1,
                    dec_stack = -1; // each task's least unused stack, kept by the task itself

// Opus: the network task queues the packets, the opus task (core 0, priority 6 like the audio task,
// below the playback's 7) decodes them.
static struct pkt {
    uint16_t n; // 0: a lost packet, to conceal
    uint8_t b[PKT_MAX];
} *pkts;             // PSRAM
static int16_t *pcm; // the decoder's output, PSRAM
static volatile uint32_t pk_wr, pk_rd;
static void *dec;
static TaskHandle_t decoder;
static volatile int dec_run, opus_in; // opus_in: the last packet was Opus

// Uplink: two NLMS filters on the 16 kHz microphone, with the amplifier output as reference (same
// clock, same ADC: sample-aligned). The background filter always adapts; the foreground, whose
// error goes out, takes its weights only when it has done clearly better for K_BETTER blocks of
// far-end audio, so double talk (which disturbs the background) does not reach the output. A mild
// gain then lowers the echo left over.
static struct {
    float wb[L], wf[L],
        xh[2 * L]; // weights; reference history written twice, so a window is contiguous
} *a;              // 2 KB read 16000 times a second: internal RAM if there is room
static struct {
    float e[BLK];           // error of the current block
    float dh[NH - 1 + BLK]; // decimator input: history and this block
    int16_t out[BLK];       // playback block
} *m;                       // PSRAM: each sample is touched once or twice per block
static int xp, better, aec_mode;
static float leak = 1, g_s = 1, agc = AGC_START, a_out = AGC_START, env;
static int blocks; // since voice_start: the first half second (codec settling) is not learned
static struct {
    int played, under, drops, skips, cuts, tgt, blocks, us, dec_n, dec_us, dec_max, dec_err, plc,
        plc_ms;
    float pd, pe, g;
} vs;

static int16_t sat(float v)
{
    return v > 32767 ? 32767 : v < -32768 ? -32768 : (int16_t)lrintf(v);
}

static float dot(const float *a, const float *b)
{
    float s0 = 0, s1 = 0, s2 = 0, s3 = 0;
    for (int k = 0; k < L; k += 4) {
        s0 += a[k] * b[k];
        s1 += a[k + 1] * b[k + 1];
        s2 += a[k + 2] * b[k + 2];
        s3 += a[k + 3] * b[k + 3];
    }
    return (s0 + s1) + (s2 + s3);
}

static int quiet(uint32_t r)
{
    for (int k = 0; k < BLK; k++) {
        const int v = ring[(r + k) & (RING - 1)];
        if (v > QUIET || v < -QUIET)
            return 0;
    }
    return 1;
}

static void play_task(void *arg)
{
    int playing = 0, calm = 0;
    uint32_t target = START;
    for (unsigned n = 0; run; n++) {
        const uint32_t w = wr;
        __atomic_thread_fence(__ATOMIC_ACQUIRE); // the samples before w are written
        uint32_t r = rd;
        uint32_t have = w - r;
        if (!playing && have >= target)
            playing = 1;
        if (playing && have < BLK) {
            playing = 0;
            vs.under++;
            calm = 0;
            if (target < TGT_MAX)
                target += BLK;
        } else if (++calm >= 500) { // 10 s without an underrun
            calm = 0;
            if (target > START)
                target -= BLK / 2;
        }
        vs.tgt = target;
        if (playing && have > CUT) {
            r = w - target;
            vs.cuts++;
        } else if (playing && have > target + DRAIN && quiet(r)) {
            r += BLK; // a block of silence left out: the delay shrinks by 20 ms
            vs.skips++;
        }
        have = w - r;
        if (playing && have >= BLK) {
            const uint32_t i = r & (RING - 1), k = RING - i < BLK ? RING - i : BLK;
            memcpy(m->out, ring + i, k * sizeof *ring);
            memcpy(m->out + k, ring, (BLK - k) * sizeof *ring);
            __atomic_thread_fence(__ATOMIC_RELEASE); // read before the room is given back
            rd = r + BLK;
            vs.played++;
        } else {
            memset(m->out, 0, sizeof m->out);
        }
        codec_play(m->out, BLK); // blocks until the DMA has room: paces the task at 20 ms
        if (n % 50 == 0)
            play_stack = (int)uxTaskGetStackHighWaterMark(NULL); // once a second
    }
    play_stack = (int)uxTaskGetStackHighWaterMark(NULL);
    vTaskSuspend(NULL); // voice_stop deletes it once suspended
}

static void ring_put(const int16_t *s, int n)
{
    int16_t *r = ring;
    if (!r)
        return;
    const uint32_t w = wr;
    if (w - rd + n > RING) {
        vs.drops++;
        return;
    }
    const uint32_t i = w & (RING - 1), k = RING - i < (uint32_t)n ? RING - i : (uint32_t)n;
    memcpy(r + i, s, k * sizeof *s);
    memcpy(r, s + k, (n - k) * sizeof *s);
    __atomic_thread_fence(__ATOMIC_RELEASE); // the samples before the index
    wr = w + n;
}

// PCMU: 8 -> 16 kHz as it arrives. A zero after each sample, then the low-pass (gain 2): the first
// output of each pair takes the even taps t = 2j (the centre one among them), the second the odd
// ones t = 2j + 1, both on x[j], the 8 kHz sample j steps back. Tap t is hlp[t] up to the centre (t
// = 20), hlp[40 - t] after it.
void voice_rx(const uint8_t *u, int n)
{
    int16_t out[2 * 160];
    while (n > 0) {
        const int k = n > 160 ? 160 : n;
        for (int i = 0; i < k; i++) {
            rx_p = rx_p ? rx_p - 1 : NX - 1;
            rx_x[rx_p] = rx_x[rx_p + NX] = ulaw_dec(u[i]);
            const int16_t *x = &rx_x[rx_p];
            float a = 0, b = 0;
            for (int j = 0; j <= (NH - 1) / 4; j++)
                a += hlp[2 * j] * x[j]; // t = 0 .. 20
            for (int j = (NH - 1) / 4 + 1; j < NX; j++)
                a += hlp[NH - 1 - 2 * j] * x[j]; // t = 22 .. 40
            for (int j = 0; j < (NH - 1) / 4; j++)
                b += hlp[2 * j + 1] * x[j]; // t = 1 .. 19
            for (int j = (NH - 1) / 4; j < NX - 1; j++)
                b += hlp[NH - 2 - 2 * j] * x[j]; // t = 21 .. 39
            out[2 * i] = sat(2 * a);
            out[2 * i + 1] = sat(2 * b);
        }
        opus_in = 0;
        ring_put(out, 2 * k);
        u += k;
        n -= k;
    }
}

void voice_rx_opus(const uint8_t *p, int n)
{
    struct pkt *q = pkts;
    if (!p) { // n lost: a marker for each one concealed
        if (!q || !dec)
            return;
        for (int i = 0; i < n && i < PLC_MAX && pk_wr - pk_rd < PKTS; i++) {
            q[pk_wr % PKTS].n = 0;
            __atomic_thread_fence(__ATOMIC_RELEASE); // the marker before the index
            pk_wr++;
        }
    } else {
        if (!q || !dec || n <= 0 || n > PKT_MAX) {
            vs.dec_err++;
            return;
        }
        if (pk_wr - pk_rd >= PKTS) {
            vs.drops++;
            return;
        }
        struct pkt *s = &q[pk_wr % PKTS];
        memcpy(s->b, p, n);
        s->n = n;
        pk_wr++;
    }
    TaskHandle_t t = decoder;
    if (t)
        xTaskNotifyGive(t);
}

int voice_opus(void)
{
    return opus_in;
}

static void opus_task(void *arg)
{
    int last = 0; // samples in the last frame decoded: a concealed one is made as long
    for (unsigned n = 0; dec_run; n++) {
        if (n % 50 == 0)
            dec_stack = (int)uxTaskGetStackHighWaterMark(NULL); // every 1 to 5 s
        ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(100));
        while (dec_run && pk_rd != pk_wr) {
            struct pkt *s = &pkts[pk_rd % PKTS];
            const int lost = s->n == 0;
            if (lost && !last) { // nothing to continue from yet
                pk_rd++;
                continue;
            }
            esp_audio_dec_in_raw_t raw = {.buffer = s->b,
                                          .len = s->n,
                                          .frame_recover = lost ? ESP_AUDIO_DEC_RECOVERY_PLC
                                                                : ESP_AUDIO_DEC_RECOVERY_NONE};
            esp_audio_dec_out_frame_t fr = {.buffer = (uint8_t *)pcm, .len = PCM_MAX * sizeof *pcm};
            esp_audio_dec_info_t info;
            const int64_t t0 = esp_timer_get_time();
            const int e = esp_opus_dec_decode(dec, &raw, &fr, &info);
            const int us = (int)(esp_timer_get_time() - t0);
            pk_rd++;
            if (e != ESP_AUDIO_ERR_OK) {
                vs.dec_err++;
                continue;
            }
            int got = fr.decoded_size / sizeof *pcm;
            if (lost) {
                vs.plc++;
                vs.plc_ms = got / 16; // as the decoder made it, before the cut below
                if (got > last)
                    got = last;
            } else {
                last = got;
                vs.dec_n++;
                vs.dec_us += us;
                if (us > vs.dec_max)
                    vs.dec_max = us;
            }
            opus_in = 1;
            ring_put(pcm, got);
        }
    }
    dec_stack = (int)uxTaskGetStackHighWaterMark(NULL);
    vTaskSuspend(NULL);
}

int voice_tx(const int16_t *lr, const int16_t *ref, int frames, uint8_t *out)
{
    if (!m || !a || frames != BLK)
        return 0;
    int64_t t0 = esp_timer_get_time();
    float eb2 = 0, ef2 = 0, pd = 0, py = 0, pr = 0, xpow = 0, rb = 0;
    if (aec_mode) {
        for (int k = 0; k < L; k++)
            xpow += a->xh[xp + k] * a->xh[xp + k]; // exact, no drift
        for (int i = 0; i < BLK; i++)
            rb += (float)ref[i] * ref[i];
    }
    // Speaker silent (history and block): no echo to estimate; only keep the history (most of a
    // call).
    int idle = aec_mode && xpow < L * IDLE2 && rb < BLK * IDLE2;
    for (int i = 0; i < BLK; i++) {
        float d = lr[2 * i], ef = d;
        if (idle) {
            xp = xp ? xp - 1 : L - 1;
            a->xh[xp] = a->xh[xp + L] = ref[i];
        } else if (aec_mode) {
            float r = ref[i];
            xp = xp ? xp - 1 : L - 1;
            float old = a->xh[xp];
            a->xh[xp] = a->xh[xp + L] = r;
            xpow += r * r - old * old;
            const float *v = &a->xh[xp]; // v[k]: the reference k samples ago
            float yf = dot(a->wf, v), eb = d - dot(a->wb, v);
            ef = d - yf;
            if (xpow > L * ADAPT2) {
                float g = MU * eb / (xpow + L * FLOOR2);
                for (int k = 0; k < L; k++)
                    a->wb[k] += g * v[k];
            }
            eb2 += eb * eb;
            py += yf * yf;
            pr += r * r;
        }
        ef2 += ef * ef;
        pd += d * d;
        m->e[i] = ef;
    }
    float g = 1;
    if (aec_mode) {
        if (pr > BLK * ADAPT2) { // decide only while the speaker plays
            better = eb2 < COPY * ef2 && eb2 < pd ? better + 1 : 0;
            if (better >= K_BETTER) {
                memcpy(a->wf, a->wb, sizeof a->wf);
                better = 0;
            } else if (eb2 > 4 * pd && ef2 < pd)
                memcpy(a->wb, a->wf, sizeof a->wb); // background ran away
            if (ef2 > 2 * pd) {
                memset(a->wb, 0, sizeof a->wb);
                memset(a->wf, 0, sizeof a->wf);
            } // start over
        }
        if (py > BLK * 100.0f) { // residual echo: leak = error / echo estimate, echo alone
            float ratio = ef2 / py;
            leak = ratio < 2 * leak ? 0.9f * leak + 0.1f * ratio : fminf(1, leak * 1.01f);
            if (aec_mode == 2)
                g = fmaxf(G_MIN, fminf(1, 1 - 2 * leak * py / (ef2 + 1)));
        }
    }
    float g0 = g_s;
    g_s = g < g_s ? g : 0.5f * g_s + 0.5f * g; // down at once, up over a few blocks
    // Uplink level: the peak envelope of what goes out (before this gain) sets a slow gain towards
    // AGC_PEAK. It learns only while the speaker is silent (never from echo) and only in blocks
    // that hold speech-level peaks (never from noise or pauses, so it does not creep up between
    // phrases), and it comes down at once if the block would clip.
    float pk = 0;
    for (int i = 0; i < BLK; i++)
        pk = fmaxf(pk, fabsf(m->e[i]));
    env = pk > env ? pk : env * 0.995f;
    // Loud near speech lowers the learned gain for good; a loud block while the speaker plays (echo
    // left by the canceller) only limits that block, so the model's own voice never pulls the gain
    // down.
    if (++blocks > 25 && (idle || !aec_mode) && pk > AGC_SPEECH) {
        agc += 0.05f * (fminf(AGC_MAX, AGC_PEAK / env) - agc);
        if (pk * agc > 30000)
            agc = 30000 / pk;
        if (agc < 1)
            agc = 1;
    }
    float a0 = a_out;
    a_out = pk * agc * g_s > 30000 ? fmaxf(1, 30000 / (pk * g_s)) : agc;
    // Gain ramped over the block, then 16 -> 8 kHz through the low-pass.
    float *h = m->dh + NH - 1;
    memmove(m->dh, m->dh + BLK, (NH - 1) * sizeof *m->dh);
    for (int i = 0; i < BLK; i++) {
        float f = (float)(i + 1) / BLK;
        h[i] = m->e[i] * (g0 + (g_s - g0) * f) * (a0 + (a_out - a0) * f);
    }
    for (int o = 0; o < BLK / 2; o++) {
        const float *x = h + 2 * o + 1; // x[0]: newest input of this output
        float s = hlp[(NH - 1) / 2] * x[-(NH - 1) / 2];
        for (int k = 0; k < (NH - 1) / 2; k++)
            s += hlp[k] * (x[-k] + x[-(NH - 1) + k]);
        out[o] = ulaw_enc(sat(s));
    }
    if (pr > BLK * ADAPT2) {
        vs.pd += pd;
        vs.pe += ef2;
    }
    vs.g += g_s;
    vs.blocks++;
    vs.us += esp_timer_get_time() - t0;
    return BLK / 2;
}

int voice_stack_free(void)
{
    return play_stack;
}

void voice_stats(char *line, int size)
{
    float erle = vs.pe > 0 && vs.pd > 0 ? 10 * log10f(vs.pd / vs.pe) : 0;
    int n = vs.blocks ? vs.blocks : 1;
    snprintf(line, size,
             "spk=%d out=%d under=%d drop=%d skip=%d cut=%d target=%dms buf=%dms aec=%.1fdB g=%.2f "
             "agc=%.1fdB aec_us=%d "
             "rx=%s opus=%d dec_us=%d dec_max=%d dec_err=%d dec_stack=%d plc=%d (%d ms)",
             vs.played, codec_out_level(), vs.under, vs.drops, vs.skips, vs.cuts, vs.tgt / 16,
             (int)((wr - rd) / 16), erle, vs.g / n, 20 * log10f(agc), vs.us / n,
             opus_in ? "opus" : "pcmu", vs.dec_n, vs.dec_n ? vs.dec_us / vs.dec_n : 0, vs.dec_max,
             vs.dec_err, dec_stack, vs.plc, vs.plc_ms);
    memset(&vs, 0, sizeof vs);
}

int voice_start(int aec)
{
    voice_stop();
    int16_t *r = heap_caps_calloc(RING, sizeof *r, MALLOC_CAP_SPIRAM);
    m = heap_caps_calloc(1, sizeof *m, MALLOC_CAP_SPIRAM);
    a = heap_caps_calloc(1, sizeof *a, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    if (!a)
        a = heap_caps_calloc(1, sizeof *a, MALLOC_CAP_SPIRAM);
    if (!r || !m || !a) {
        heap_caps_free(r);
        voice_stop();
        return -1;
    }
    wr = rd = 0;
    memset(&vs, 0, sizeof vs);
    xp = better = 0;
    leak = g_s = 1;
    agc = a_out = AGC_START;
    env = 0;
    blocks = 0;
    aec_mode = aec;
    memset(rx_x, 0, sizeof rx_x);
    rx_p = 0;
    opus_in = 0;
    play_stack = dec_stack = -1;
    // Opus to 16 kHz mono. Its state (about 20 KB) and the packets go to PSRAM (malloc above 2 KB
    // does). The decoder's task has its stack in PSRAM too: it never writes the flash. Without it a
    // peer that sends Opus would never be heard, so no decoder fails the start (it costs no more
    // than a working one).
    pk_wr = pk_rd = 0;
    pkts = heap_caps_malloc(PKTS * sizeof *pkts, MALLOC_CAP_SPIRAM);
    pcm = heap_caps_malloc(PCM_MAX * sizeof *pcm, MALLOC_CAP_SPIRAM);
    esp_opus_dec_cfg_t oc = ESP_OPUS_DEC_CONFIG_DEFAULT();
    oc.sample_rate = ESP_AUDIO_SAMPLE_RATE_16K;
    oc.channel = ESP_AUDIO_MONO;
    void *d = NULL;
    if (pkts && pcm && esp_opus_dec_open(&oc, sizeof oc, &d) == ESP_AUDIO_ERR_OK) {
        dec = d;
        dec_run = 1;
        // On core 1, with the video (evo-06-video has it on core 0). On core 0 the Wi-Fi, the
        // network task and the echo canceller run, and with the camera on the decoder left them
        // no time: 3 % of core 0 idle while the robot spoke, and voice lost all through its
        // answer. Here core 0 keeps 30 to 45 % idle. The video has a lower priority (3) and gives
        // way: 5 to 7.9 frames a second while the robot speaks.
        if (xTaskCreatePinnedToCoreWithCaps(opus_task, "opus", 16384, NULL, 6, &decoder, 1,
                                            MALLOC_CAP_SPIRAM) != pdPASS) {
            dec_run = 0;
            decoder = NULL;
        }
    }
    if (!decoder) {
        heap_caps_free(r);
        voice_stop();
        return -1;
    } // voice_stop closes the decoder, frees the rest
    ring = r; // last: voice_rx (network task) may already be calling
    run = 1;
    // Stack in PSRAM: the task only moves samples to the I2S driver.
    if (xTaskCreatePinnedToCoreWithCaps(play_task, "play", 3072, NULL, 7, &player, 0,
                                        MALLOC_CAP_SPIRAM) != pdPASS) {
        voice_stop();
        return -1;
    }
    return 0;
}

void voice_stop(void)
{
    dec_run = 0;
    if (decoder) {
        xTaskNotifyGive(decoder);
        while (eTaskGetState(decoder) != eSuspended)
            vTaskDelay(pdMS_TO_TICKS(5));
        vTaskDeleteWithCaps(decoder);
        decoder = NULL;
    }
    void *d = dec;
    dec = NULL;
    if (d)
        esp_opus_dec_close(d);
    struct pkt *q = pkts;
    pkts = NULL;
    heap_caps_free(q);
    heap_caps_free(pcm);
    pcm = NULL;
    run = 0;
    if (player) {
        while (eTaskGetState(player) != eSuspended)
            vTaskDelay(pdMS_TO_TICKS(5));
        vTaskDeleteWithCaps(player);
        player = NULL;
    }
    int16_t *r = ring;
    ring = NULL; // first: voice_rx stops writing
    heap_caps_free(r);
    heap_caps_free(m);
    heap_caps_free(a);
    m = NULL;
    a = NULL;
}
