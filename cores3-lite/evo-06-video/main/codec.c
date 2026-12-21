#include "codec.h"
#include "tr_board.h"
#include "driver/i2s_tdm.h"
#include "freertos/FreeRTOS.h"
#include "esp_heap_caps.h"
#include <math.h>
#include <string.h>

#define ES7210_ADDR 0x40
#define AMP_ADDR    0x36 // AW88298
#define SLOTS       4
#define MAX_BLOCK   320 // frames per read or write, up to 20 ms at 16 kHz

static i2s_chan_handle_t rx, tx;
static i2c_master_dev_handle_t es, amp;
static int16_t *tdm, *tdm_out; // TDM frames in and out, PSRAM, only while started
// Everything played goes through a 4th-order Butterworth high-pass at 500 Hz (16 kHz): the small
// speaker cannot play lower, and what it gets there comes out as distortion, which no linear echo
// canceller can remove.
static const float hp_c[2][5] = {
    {0.839145155f, -1.678290310f, 0.839145155f, -1.662009960f, 0.694570660f},
    {0.921588815f, -1.843177630f, 0.921588815f, -1.825297781f, 0.861057479f}};
static float hp_z[2][2];
static int64_t out_sq; // input 1 (amplifier output): sum of squares and count since last asked
static int out_n;

static int wr(uint8_t r, uint8_t v)
{
    uint8_t b[2] = {r, v};
    return i2c_master_transmit(es, b, 2, 50) == ESP_OK ? 0 : -1;
}

// ES7210 as I2S slave, all four inputs on, 16-bit TDM. Register sequence from Espressif's
// esp_codec_dev ES7210 driver (open, then start), which is Apache-2.0; gain in 3 dB steps up to 30
// dB (0x0a).
static int es7210_start(int gain_db)
{
    uint8_t g = (uint8_t)(gain_db < 0 ? 0 : gain_db > 30 ? 10 : gain_db / 3);
    const uint8_t l[][2] = {
        {0x00, 0xff},
        {0x00, 0x41}, // reset
        {0x01, 0x3f}, // clocks off while setting up
        {0x09, 0x30},
        {0x0a, 0x30}, // chip and power-on state cycles
        {0x23, 0x2a},
        {0x22, 0x0a},
        {0x20, 0x0a},
        {0x21, 0x2a}, // high-pass filters
        {0x08, 0x10}, // slave (bit 0); bit 4 keeps its reset value: clearing it left 15 of 16
                      // samples at zero
        {0x40, 0x43}, // analog: vdda 3.3 V, VMID 5k start
        {0x41, 0x70},
        {0x42, 0x70}, // mic bias 2.87 V
        {0x07, 0x20}, // OSR
        {0x02, 0xc1}, // clock divider, DLL
        {0x11, 0x60}, // 16 bits, standard I2S
        {0x12, 0x02}, // TDM
        {0x06, 0x00}, // power up
        {0x47, 0x08},
        {0x48, 0x08},
        {0x49, 0x08},
        {0x4a, 0x08},
        {0x4b, 0x00},
        {0x4c, 0x00}, // bias, ADC and PGA on for all four inputs
        {0x43, 0x10 | g},
        {0x44, 0x10 | g},
        {0x45, 0x10 | g},
        {0x46, 0x10 | g},
        {0x01, 0x20}, // clocks on for all ADCs
        {0x40, 0x43},
        {0x00, 0x71},
        {0x00, 0x41}, // restart the state machine
    };
    for (size_t i = 0; i < sizeof l / sizeof l[0]; i++)
        if (wr(l[i][0], l[i][1]))
            return -1;
    return 0;
}

static int amp_wr(uint8_t r, uint16_t v)
{
    uint8_t b[3] = {r, v >> 8, v}; // 16-bit registers, MSB first
    return i2c_master_transmit(amp, b, 3, 50) == ESP_OK ? 0 : -1;
}

static int amp_rd(uint8_t r)
{
    uint8_t v[2];
    return i2c_master_transmit_receive(amp, &r, 1, v, 2, 50) == ESP_OK ? v[0] << 8 | v[1] : -1;
}

// AW88298 (datasheet V1.6, May 2022). The S3's TDM word select is high for half the frame, so the
// amplifier reads the 4 x 16-bit frame as plain I2S at 64 fs: two 32-bit channels, the left one
// starting with slot 0, of which it takes the top 16 bits. (Its own 4-slot TDM mode, which wants a
// one-slot sync pulse, stayed silent.) Philips, 16 bits; boost in pass-through (no extra current
// from USB); then the amplifier on.
static int amp_start(int rate, int vol_db)
{
    static const struct {
        int hz, code;
    } sr[] = {{8000, 0}, {16000, 3}, {24000, 5}, {32000, 6}, {48000, 8}};
    int code = -1;
    for (size_t i = 0; i < sizeof sr / sizeof sr[0]; i++)
        if (sr[i].hz == rate)
            code = sr[i].code;
    if (code < 0 || amp_rd(0x00) != 0x1852)
        return -3;
    vol_db = vol_db < 0 ? 0 : vol_db > 60 ? 60 : vol_db;
    uint16_t vol = (vol_db / 6) << 12 | ((vol_db % 6) * 2) << 8 |
                   0x64;               // -6 dB and -0.5 dB steps; hold time default
    if (amp_wr(0x61, 0x0673)           // BSTCTRL2: boost transparent
        || amp_wr(0x07, 0x0330)        // I2SCFG1: 2 slots (I2S), DOHZ, 8 mA
        || amp_wr(0x06, 0x1420 | code) // I2SCTRL: receiver on, left, Philips, 16 bits, 64 fs, rate
        || amp_wr(0x05, 0x0008)        // SYSCTRL2: no AGC, no hardware mute, peak current 3.5 A
        || amp_wr(0x0c, vol)           // volume
        || amp_wr(0x04, 0x4040))
        return -3; // SYSCTRL: I2S on, amplifier and system powered up
    return 0;
}

int codec_start(i2c_master_bus_handle_t bus, int rate, int gain_db, int vol_db)
{
    if (!es) {
        i2c_device_config_t dc = {.dev_addr_length = I2C_ADDR_BIT_LEN_7,
                                  .device_address = ES7210_ADDR,
                                  .scl_speed_hz = 400000};
        if (i2c_master_bus_add_device(bus, &dc, &es) != ESP_OK)
            return -2;
        dc.device_address = AMP_ADDR;
        if (i2c_master_bus_add_device(bus, &dc, &amp) != ESP_OK)
            return -3;
    }
    codec_stop();
    tdm = heap_caps_malloc(MAX_BLOCK * SLOTS * 2, MALLOC_CAP_SPIRAM);
    tdm_out = heap_caps_malloc(MAX_BLOCK * SLOTS * 2, MALLOC_CAP_SPIRAM);
    if (!tdm || !tdm_out) {
        codec_stop();
        return -1;
    }
    // AW9523: P0_2 high takes the AW88298 out of reset. Port 0 starts open-drain (GCR 0x11 bit 4 =
    // 0), where a "high" only floats and the amplifier stays in reset: switch port 0 to push-pull.
    // Its other outputs are low, and stay low. tr_board does it (port 0 push-pull, then P0_2 high),
    // under its lock: the screen and camera share the chip.
    if (tr_board_aw9523_on(0x04, 0) != ESP_OK)
        return -2;
    vTaskDelay(pdMS_TO_TICKS(5));
    // 20 ms of DMA per descriptor at 16 kHz; 4 descriptors give 80 ms of slack if a reader is late.
    i2s_chan_config_t cc = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_0, I2S_ROLE_MASTER);
    cc.dma_desc_num = 4; // 4 x 10 ms each way, internal RAM: 2 x 5 KB at 16 kHz
    cc.dma_frame_num = rate / 100;
    cc.auto_clear = true; // nothing to play: the amplifier gets zeros, not the last block
    i2s_tdm_config_t sc = {
        .clk_cfg = I2S_TDM_CLK_DEFAULT_CONFIG(rate),
        .slot_cfg = I2S_TDM_PHILIPS_SLOT_DEFAULT_CONFIG(
            I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_STEREO,
            I2S_TDM_SLOT0 | I2S_TDM_SLOT1 | I2S_TDM_SLOT2 | I2S_TDM_SLOT3),
        .gpio_cfg = {.mclk = GPIO_NUM_0,
                     .bclk = GPIO_NUM_34,
                     .ws = GPIO_NUM_33,
                     .dout = GPIO_NUM_13,
                     .din = GPIO_NUM_14},
    };
    // Both codecs need the clocks running before their start sequence (the amplifier's PLL locks on
    // BCLK).
    if (i2s_new_channel(&cc, &tx, &rx) != ESP_OK || i2s_channel_init_tdm_mode(tx, &sc) != ESP_OK ||
        i2s_channel_init_tdm_mode(rx, &sc) != ESP_OK || i2s_channel_enable(tx) != ESP_OK ||
        i2s_channel_enable(rx) != ESP_OK) {
        codec_stop();
        return -1;
    }
    vTaskDelay(pdMS_TO_TICKS(10));
    int e = es7210_start(gain_db) ? -2 : amp_start(rate, vol_db);
    if (e)
        codec_stop();
    out_sq = out_n = 0;
    memset(hp_z, 0, sizeof hp_z);
    return e;
}

int codec_read(int16_t *lr, int16_t *ref, int frames)
{
    size_t got = 0;
    if (!rx || frames > MAX_BLOCK)
        return -1;
    if (i2s_channel_read(rx, tdm, frames * SLOTS * 2, &got, 200) != ESP_OK)
        return -1; // timeout in ms
    int n = (int)(got / (SLOTS * 2));
    int64_t sq = 0;
    for (int i = 0; i < n; i++) {
        lr[2 * i] = tdm[SLOTS * i];
        lr[2 * i + 1] = tdm[SLOTS * i + 2];
        sq += tdm[SLOTS * i + 1] * tdm[SLOTS * i + 1];
        if (ref)
            ref[i] = tdm[SLOTS * i + 1];
    }
    out_sq += sq;
    out_n += n;
    return n;
}

int codec_play(const int16_t *mono, int frames)
{
    size_t done = 0;
    if (!tx || frames > MAX_BLOCK)
        return -1;
    for (int i = 0; i < frames; i++) {
        float v = mono[i];
        for (int k = 0; k < 2; k++) { // biquads, transposed direct form II
            const float *c = hp_c[k];
            float y = c[0] * v + hp_z[k][0];
            hp_z[k][0] = c[1] * v - c[3] * y + hp_z[k][1];
            hp_z[k][1] = c[2] * v - c[4] * y;
            v = y;
        }
        tdm_out[SLOTS * i] =
            v > 32767    ? 32767
            : v < -32768 ? -32768
                         : (int16_t)v; // slot 0: the top half of the amplifier's left channel
        tdm_out[SLOTS * i + 1] = tdm_out[SLOTS * i + 2] = tdm_out[SLOTS * i + 3] = 0;
    }
    if (i2s_channel_write(tx, tdm_out, frames * SLOTS * 2, &done, 200) != ESP_OK)
        return -1;
    return (int)(done / (SLOTS * 2));
}

int codec_volume(int vol_db)
{
    if (!amp)
        return -1;
    vol_db = vol_db < 0 ? 0 : vol_db > 60 ? 60 : vol_db;
    return amp_wr(0x0c, (vol_db / 6) << 12 | ((vol_db % 6) * 2) << 8 | 0x64);
}

int codec_out_level(void)
{
    int r = out_n ? (int)sqrt((double)out_sq / out_n) : 0;
    out_sq = out_n = 0;
    return r;
}

void codec_stop(void)
{
    if (amp)
        amp_wr(0x04, 0x4003); // amplifier and system powered down, I2S off
    if (es) {                 // codec to power down
        wr(0x4b, 0xff);
        wr(0x4c, 0xff);
        wr(0x40, 0xc0);
        wr(0x01, 0x7f);
        wr(0x06, 0x07);
    }
    if (tx) {
        i2s_channel_disable(tx);
        i2s_del_channel(tx);
        tx = NULL;
    }
    if (rx) {
        i2s_channel_disable(rx);
        i2s_del_channel(rx);
        rx = NULL;
    }
    heap_caps_free(tdm);
    heap_caps_free(tdm_out);
    tdm = tdm_out = NULL;
}
