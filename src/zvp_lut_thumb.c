#include "zvp_lut_thumb.h"

#include "zvp_color_shm.h"
#include "zvp_color_stock_tables.h"

#include <string.h>

/* The photo pipeline of tools/train_zve10_look.py (BionzLookForwardModel) in plain C:
 * matrix -> EC_Gamma -> coef8 -> 5x9x9 LUT. 255 colours per LUT instead of 6016 pixels,
 * because the camera has no FPU. */

static float clampf(float v, float lo, float hi)
{
    return v < lo ? lo : v > hi ? hi : v;
}

static float ec_eval(float x, const uint32_t *y96, const uint8_t exps[9])
{
    uint32_t base = 0u;
    x = clampf(x, 0.0f, 8191.0f);
    for (uint32_t s = 0u; s < 9u; ++s) {
        uint32_t n = 1u << exps[s];
        float start = (float)g_zvp_stock_ec_seg_start[s];
        float width = (float)g_zvp_stock_ec_seg_width[s];
        if (x < start + width) {
            float t = (x - start) * (float)n / width;
            uint32_t j = base + (uint32_t)t;
            if (j > 95u) j = 95u;
            float y0 = j > 0u ? (float)y96[j - 1u] : 0.0f;
            return y0 + (t - (float)(uint32_t)t) * ((float)y96[j] - y0);
        }
        base += n;
    }
    return (float)y96[95];
}

static float nl_inv(float v)
{
    float a = clampf(v < 0.0f ? -v : v, 0.0f, 511.99f);
    uint32_t i = (uint32_t)a;
    float r = (float)g_zvp_thumb_nl_inv[i] +
              (a - (float)i) * (float)(g_zvp_thumb_nl_inv[i + 1u] - g_zvp_thumb_nl_inv[i]);
    return v < 0.0f ? -r : r;
}

static float nl_fwd(float v)
{
    float a = clampf(v < 0.0f ? -v : v, 0.0f, 127.99f);
    uint32_t i = (uint32_t)a;
    float r = (float)g_zvp_thumb_nl_fwd[i] +
              (a - (float)i) * (float)(g_zvp_thumb_nl_fwd[i + 1u] - g_zvp_thumb_nl_fwd[i]);
    return v < 0.0f ? -r : r;
}

static float sext7(uint32_t v)
{
    v &= 0x7Fu;
    return (v & 0x40u) ? (float)v - 128.0f : (float)v;
}

static void lut3d_apply(const zvp_lut_slot_packet_t *pkt, float ycc[3])
{
    float cb = nl_inv(ycc[1] * 4.0f);
    float cr = nl_inv(ycc[2] * 4.0f);
    float pos[3] = {clampf(ycc[0] / 64.0f, 0.0f, 3.999f),
                    clampf((cb + 128.0f) / 32.0f, 0.0f, 7.999f),
                    clampf((cr + 128.0f) / 32.0f, 0.0f, 7.999f)};
    uint32_t i[3];
    float f[3], d[3] = {0};
    for (int k = 0; k < 3; ++k) {
        i[k] = (uint32_t)pos[k];
        f[k] = pos[k] - (float)i[k];
    }
    for (uint32_t c = 0u; c < 8u; ++c) {
        uint32_t a = c >> 2, b = (c >> 1) & 1u, e = c & 1u;
        float w = (a ? f[0] : 1.0f - f[0]) * (b ? f[1] : 1.0f - f[1]) * (e ? f[2] : 1.0f - f[2]);
        uint32_t g = pkt->grid1620[g_zvp_stock_lut3d_perm[(i[0] + a) * 81u + (i[1] + b) * 9u + i[2] + e]];
        d[0] += w * sext7(g >> 16);
        d[1] += w * sext7(g >> 8);
        d[2] += w * sext7(g);
    }
    float by = pkt->lut_blend_y ? (float)pkt->lut_blend_y / 32.0f : 1.0f;
    float bc = pkt->lut_blend_c ? (float)pkt->lut_blend_c / 32.0f : 1.0f;
    ycc[0] = clampf(ycc[0] + d[0] * by, 0.0f, 255.0f);
    ycc[1] = nl_fwd(cb + d[1] * 0.75f * bc) / 4.0f;
    ycc[2] = nl_fwd(cr + d[2] * 0.75f * bc) / 4.0f;
}

void zvp_lut_thumb_palette(const zvp_lut_slot_packet_t *pkt, uint8_t out_bgra[256 * 4])
{
    static const int16_t k_stock_coef[8] = {-30, -45, -107, 11, 95, 90, 141, 89};
    static const uint8_t k_stock_exps[9] = {2, 2, 3, 4, 4, 4, 3, 3, 4};
    memset(out_bgra + 255 * 4, 0, 4); /* transparent corners */
    if (!pkt) {
        for (uint32_t i = 0u; i < 255u; ++i) {
            out_bgra[i * 4u] = g_zvp_thumb_rgb[i * 3u + 2u];
            out_bgra[i * 4u + 1u] = g_zvp_thumb_rgb[i * 3u + 1u];
            out_bgra[i * 4u + 2u] = g_zvp_thumb_rgb[i * 3u];
            out_bgra[i * 4u + 3u] = 255u;
        }
        return;
    }

    float m[3][3] = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
    if (pkt->ch_mask & ZVP_COLOR_CH_MATRIX) {
        double hw[3][3], srgb[3][3];
        for (int k = 0; k < 9; ++k) hw[k / 3][k % 3] = pkt->photo_matrix[k] / 1024.0;
        zvp_lut_hw_to_srgb_matrix3x3(hw, srgb);
        for (int k = 0; k < 9; ++k) m[k / 3][k % 3] = (float)srgb[k / 3][k % 3];
    }
    const int16_t *c = (pkt->ch_mask & ZVP_COLOR_CH_COEF8) ? pkt->photo_coef : k_stock_coef;
    uint32_t stock_y[96];
    const uint32_t *y96 = pkt->ec_sub1_y96;
    const uint8_t *exps = pkt->ec_sub1_exps;
    if (!(pkt->ch_mask & ZVP_COLOR_CH_GAMMA96)) {
        for (uint32_t i = 0u; i < 96u; ++i) stock_y[i] = g_zvp_thumb_stock_y96[i];
        y96 = stock_y;
        exps = k_stock_exps;
    }

    for (uint32_t i = 0u; i < 255u; ++i) {
        const uint16_t *x = &g_zvp_thumb_lin[i * 3u];
        float e[3], ycc[3];
        for (int k = 0; k < 3; ++k) {
            e[k] = ec_eval(m[k][0] * x[0] + m[k][1] * x[1] + m[k][2] * x[2], y96, exps) *
                   (255.0f / 65500.0f);
        }
        float cb = -0.168736f * e[0] - 0.331264f * e[1] + 0.5f * e[2];
        float cr = 0.5f * e[0] - 0.418688f * e[1] - 0.081312f * e[2];
        float cr_m = cr + (float)c[cb >= 0.0f ? 3 : 1] / 256.0f * cb;
        float cb_m = cb + (float)c[cr >= 0.0f ? 0 : 2] / 256.0f * cr;
        ycc[0] = 0.299f * e[0] + 0.587f * e[1] + 0.114f * e[2];
        ycc[1] = cb_m * (float)c[cb_m < 0.0f ? 5 : 7] / 64.0f;
        ycc[2] = cr_m * (float)c[cr_m >= 0.0f ? 4 : 6] / 64.0f;
        if (pkt->ch_mask & ZVP_COLOR_CH_LUT3D) lut3d_apply(pkt, ycc);
        out_bgra[i * 4u] = (uint8_t)clampf(ycc[0] + 1.772f * ycc[1] + 0.5f, 0.0f, 255.0f);
        out_bgra[i * 4u + 1u] = (uint8_t)clampf(ycc[0] - 0.344136f * ycc[1] - 0.714136f * ycc[2] + 0.5f,
                                                0.0f, 255.0f);
        out_bgra[i * 4u + 2u] = (uint8_t)clampf(ycc[0] + 1.402f * ycc[2] + 0.5f, 0.0f, 255.0f);
        out_bgra[i * 4u + 3u] = 255u;
    }
}
