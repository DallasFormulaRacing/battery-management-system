/*
 * ev27_bms.c -- see ev27_bms.h. Port of the .m files in battery/bms; keep them in step.
 */
#include "ev27_bms.h"
#include <math.h>

/* ------------------------------------------------------------ lookups */

/* lut_bracket.m: cell index i (0-based) and fraction f in [0,1]. */
static void bracket(const float *g, int m, float x, int *i, float *f)
{
    int k, ii = 0;
    for (k = 1; k <= m - 2; ++k) {
        if (x >= g[k]) ii++;
    }
    float ff = (x - g[ii]) / (g[ii + 1] - g[ii]);
    if (ff < 0.0f) ff = 0.0f;
    if (ff > 1.0f) ff = 1.0f;
    *i = ii; *f = ff;
}

float ev27_lut1(const float *g, int n, const float *a, float x)
{
    int i; float f;
    bracket(g, n, x, &i, &f);
    return a[i] * (1.0f - f) + a[i + 1] * f;
}

float ev27_lut2(const float *xg, int nx, const float *yg, int ny,
                const float *A, float x, float y)
{
    int i, j; float fx, fy;
    bracket(xg, nx, x, &i, &fx);
    bracket(yg, ny, y, &j, &fy);
    return A[i     + j * nx]       * (1.0f - fx) * (1.0f - fy)
         + A[i + 1 + j * nx]       * fx          * (1.0f - fy)
         + A[i     + (j + 1) * nx] * (1.0f - fx) * fy
         + A[i + 1 + (j + 1) * nx] * fx          * fy;
}

/* lut3_weights.m: 8 corner indices and weights on one grid. */
static void weights3(const float *xg, int nx, const float *yg, int ny,
                     const float *zg, int nz, float x, float y, float z,
                     int idx[8], float w[8])
{
    int i, j, k, di, dj, dk, c = 0;
    float fx, fy, fz;
    bracket(xg, nx, x, &i, &fx);
    bracket(yg, ny, y, &j, &fy);
    bracket(zg, nz, z, &k, &fz);
    for (dk = 0; dk <= 1; ++dk) {
        float wz = dk ? fz : 1.0f - fz;
        for (dj = 0; dj <= 1; ++dj) {
            float wy = dj ? fy : 1.0f - fy;
            for (di = 0; di <= 1; ++di) {
                float wx = di ? fx : 1.0f - fx;
                idx[c] = (i + di) + (j + dj) * nx + (k + dk) * nx * ny;
                w[c] = wx * wy * wz;
                ++c;
            }
        }
    }
}

static float apply3(const float *A, const int idx[8], const float w[8])
{
    float v = 0.0f; int c;
    for (c = 0; c < 8; ++c) v += A[idx[c]] * w[c];
    return v;
}

/* cell_params.m for one cell. */
static void cell_params(const ev27_tables_t *tb, float z, float T, float I, int ch,
                        float *R0, float *R1, float *R2, float *t1, float *t2)
{
    int idx[8]; float w[8];
    float a = fabsf(I);
    if (ch > 0) {
        weights3(tb->soc, tb->n_soc, tb->T, tb->n_T, tb->I_ch, tb->n_I_ch, z, T, a, idx, w);
        *R0 = apply3(tb->R0_ch, idx, w);
        *R1 = apply3(tb->R1_ch, idx, w);
        *R2 = apply3(tb->R2_ch, idx, w);
        *t1 = ev27_lut2(tb->T, tb->n_T, tb->I_ch, tb->n_I_ch, tb->tau1_ch, T, a);
        *t2 = ev27_lut2(tb->T, tb->n_T, tb->I_ch, tb->n_I_ch, tb->tau2_ch, T, a);
    } else {
        weights3(tb->soc, tb->n_soc, tb->T, tb->n_T, tb->I_dis, tb->n_I_dis, z, T, a, idx, w);
        *R0 = apply3(tb->R0_dis, idx, w);
        *R1 = apply3(tb->R1_dis, idx, w);
        *R2 = apply3(tb->R2_dis, idx, w);
        *t1 = ev27_lut2(tb->T, tb->n_T, tb->I_dis, tb->n_I_dis, tb->tau1_dis, T, a);
        *t2 = ev27_lut2(tb->T, tb->n_T, tb->I_dis, tb->n_I_dis, tb->tau2_dis, T, a);
    }
}

/* cell_ocv.m */
static void cell_ocv(const ev27_tables_t *tb, float z, float T, float *U, float *H)
{
    *U = ev27_lut2(tb->ocv_soc, tb->n_ocv_soc, tb->ocv_T, tb->n_ocv_T, tb->ocv_mid, z, T);
    *H = ev27_lut2(tb->ocv_soc, tb->n_ocv_soc, tb->ocv_T, tb->n_ocv_T, tb->hyst, z, T);
}

static float clampf(float x, float lo, float hi) { return x < lo ? lo : (x > hi ? hi : x); }

/* ------------------------------------------------------------ init */

void ev27_soc_init(const ev27_tables_t *tb, ev27_soc_t *s,
                   float V_rest, float T, float z_saved, float h_saved)
{
    int it, k;
    int h_known = !isnan(h_saved);
    float h0 = h_known ? h_saved : 0.0f;
    float lo = 0.0f, hi = 1.0f, mid, u, zi, a, b, slope, Hh, sv, var_v;

    /* soc_from_rest: bisection on OCV + h*H/2 */
    for (it = 0; it < 30; ++it) {
        mid = 0.5f * (lo + hi);
        u = ev27_lut2(tb->ocv_soc, tb->n_ocv_soc, tb->ocv_T, tb->n_ocv_T, tb->ocv_mid, mid, T)
          + h0 * ev27_lut2(tb->ocv_soc, tb->n_ocv_soc, tb->ocv_T, tb->n_ocv_T, tb->hyst, mid, T) * 0.5f;
        if (u < V_rest) lo = mid; else hi = mid;
    }
    zi = 0.5f * (lo + hi);
    a = zi - 0.02f; if (a < 0.0f) a = 0.0f;
    b = zi + 0.02f; if (b > 1.0f) b = 1.0f;
    slope = (ev27_lut2(tb->ocv_soc, tb->n_ocv_soc, tb->ocv_T, tb->n_ocv_T, tb->ocv_mid, b, T)
           - ev27_lut2(tb->ocv_soc, tb->n_ocv_soc, tb->ocv_T, tb->n_ocv_T, tb->ocv_mid, a, T)) / (b - a);
    if (slope < 0.05f) slope = 0.05f;
    Hh = ev27_lut2(tb->ocv_soc, tb->n_ocv_soc, tb->ocv_T, tb->n_ocv_T, tb->hyst, zi, T);
    sv = 0.005f;
    if (!h_known) sv = sqrtf(sv * sv + 0.25f * Hh * Hh);
    var_v = (sv / slope) * (sv / slope);
    if (var_v > 0.0625f) var_v = 0.0625f;

    s->z = zi; s->v1 = 0.0f; s->v2 = 0.0f; s->h = h0;
    for (k = 0; k < 16; ++k) s->P[k] = 0.0f;
    s->P[0]  = var_v;
    s->P[5]  = tb->P0[1];
    s->P[10] = tb->P0[2];
    s->P[15] = h_known ? 0.01f : tb->P0[3];
    s->dir = -1;

    if (!isnan(z_saved)) {
        float var_s = tb->P0_saved_z;
        float d = z_saved - zi;
        if (fabsf(d) <= 3.0f * sqrtf(var_s + var_v)) {
            float w = var_v / (var_s + var_v);
            s->z = zi + w * d;
            s->P[0] = var_s * var_v / (var_s + var_v);
        }
    }
    s->innov = 0.0f;
    s->sig_z = sqrtf(s->P[0]);
}

/* ------------------------------------------------------------ step */

void ev27_soc_step(const ev27_tables_t *tb, ev27_soc_t *s,
                   float I, float V, float T, float dt, float I_v)
{
    const float Q = tb->Q_Ah;
    float R0, R1, R2, t1, t2, a1, a2, k, sg, z, v1, v2, h;
    float A[4], Qd[4], Pm[16], C[4], PC[4], K[4], Sv, Rv, innov;
    float U, H, Up, Hp, Un, Hn, zp, zn, span, dUdz, dHdz, Vhat, du;
    int r, c, moving;

    if (I > 0.0f) s->dir = 1; else if (I < 0.0f) s->dir = -1;

    /* predict */
    cell_params(tb, s->z, T, I, s->dir, &R0, &R1, &R2, &t1, &t2);
    a1 = expf(-dt / t1);
    a2 = expf(-dt / t2);
    k  = expf(-tb->gamma_hyst * fabsf(I) * dt / (3600.0f * Q));
    sg = (I > 0.0f) ? 1.0f : ((I < 0.0f) ? -1.0f : 0.0f);
    moving = (I != 0.0f);

    z  = s->z + I * dt / (3600.0f * Q);
    v1 = a1 * s->v1 + R1 * (1.0f - a1) * I;
    v2 = a2 * s->v2 + R2 * (1.0f - a2) * I;
    h  = moving ? sg + (s->h - sg) * k : s->h;

    A[0] = 1.0f; A[1] = a1; A[2] = a2; A[3] = moving ? k : 1.0f;
    du = tb->sig_I * dt / (3600.0f * Q);
    Qd[0] = du * du + tb->q_z * dt;
    Qd[1] = (R1 * (1.0f - a1) * tb->sig_I) * (R1 * (1.0f - a1) * tb->sig_I) + tb->q_v * dt;
    Qd[2] = (R2 * (1.0f - a2) * tb->sig_I) * (R2 * (1.0f - a2) * tb->sig_I) + tb->q_v * dt;
    Qd[3] = tb->q_h * dt;
    for (c = 0; c < 4; ++c)
        for (r = 0; r < 4; ++r) {
            int ij = r + 4 * c;
            Pm[ij] = A[r] * A[c] * s->P[ij] + (r == c ? Qd[r] : 0.0f);
        }

    /* correct */
    {
        float zc = clampf(z, 0.0f, 1.0f);   /* slope taken inside the table */
        zp = zc + 0.01f; if (zp > 1.0f) zp = 1.0f;
        zn = zc - 0.01f; if (zn < 0.0f) zn = 0.0f;
    }
    cell_ocv(tb, z, T, &U, &H);
    cell_ocv(tb, zp, T, &Up, &Hp);
    cell_ocv(tb, zn, T, &Un, &Hn);
    span = zp - zn;
    dUdz = (Up - Un) / span;
    dHdz = (Hp - Hn) / span;

    Vhat = U + h * H * 0.5f + (R0 + tb->R_ext) * I_v + v1 + v2;
    C[0] = dUdz + h * dHdz * 0.5f; C[1] = 1.0f; C[2] = 1.0f; C[3] = H * 0.5f;
    Rv = tb->sig_V * tb->sig_V + (tb->k_V_I * fabsf(I_v) * R0) * (tb->k_V_I * fabsf(I_v) * R0);

    Sv = Rv;
    for (r = 0; r < 4; ++r) {
        float acc = 0.0f;
        for (c = 0; c < 4; ++c) acc += Pm[r + 4 * c] * C[c];
        PC[r] = acc;
    }
    for (r = 0; r < 4; ++r) Sv += C[r] * PC[r];
    for (r = 0; r < 4; ++r) K[r] = PC[r] / Sv;
    innov = V - Vhat;
    if (isnan(V)) {                         /* no reading: predict only */
        for (r = 0; r < 4; ++r) K[r] = 0.0f;
        innov = 0.0f;
    }

    z  += K[0] * innov;
    v1 += K[1] * innov;
    v2 += K[2] * innov;
    h  += K[3] * innov;

    for (c = 0; c < 4; ++c)
        for (r = 0; r < 4; ++r) {
            int ij = r + 4 * c;
            s->P[ij] = Pm[ij] - K[r] * K[c] * Sv;
        }
    for (c = 0; c < 4; ++c)
        for (r = c + 1; r < 4; ++r) {
            float m = 0.5f * (s->P[r + 4 * c] + s->P[c + 4 * r]);
            s->P[r + 4 * c] = m; s->P[c + 4 * r] = m;
        }
    for (r = 0; r < 4; ++r)
        if (s->P[r + 4 * r] < 1e-12f) s->P[r + 4 * r] = 1e-12f;

    s->z  = clampf(z, -0.02f, 1.02f);
    s->v1 = v1; s->v2 = v2;
    s->h  = clampf(h, -1.0f, 1.0f);
    s->innov = innov;
    s->sig_z = sqrtf(s->P[0]);
}

/* ------------------------------------------------------------ pack */

ev27_pack_soc_t ev27_soc_pack(const ev27_soc_t *s, int n)
{
    ev27_pack_soc_t o;
    float zmin = s[0].z, zmax = s[0].z, sum = 0.0f, sig = 0.0f, den;
    int g;
    for (g = 0; g < n; ++g) {
        if (s[g].z < zmin) zmin = s[g].z;
        if (s[g].z > zmax) zmax = s[g].z;
        if (s[g].sig_z > sig) sig = s[g].sig_z;
        sum += s[g].z;
    }
    den = 1.0f - zmax + zmin; if (den < 1e-3f) den = 1e-3f;
    o.min = zmin; o.max = zmax; o.mean = sum / (float)n; o.sig = sig;
    o.display = clampf(zmin / den, 0.0f, 1.0f);
    return o;
}

/* ------------------------------------------------------------ limits */

void ev27_limits(const ev27_tables_t *tb, const ev27_lim_cfg_t *lim,
                 const ev27_soc_t *s, const float *T, int n,
                 float *CCL, float *DCL)
{
    float th = lim->horizon, ch_min = 1e30f, dis_min = 1e30f;
    int g, it;
    for (g = 0; g < n; ++g) {
        float U, H, R0, R1, R2, t1, t2, a1, a2, E, Rh, Ich = 0.0f, Idis = 0.0f;
        float Igc = 10.0f, Igd = 30.0f, IchT, IdisT, Tg = T[g];
        cell_ocv(tb, s[g].z, Tg, &U, &H);
        for (it = 0; it < 2; ++it) {
            cell_params(tb, s[g].z, Tg, Igc, 1, &R0, &R1, &R2, &t1, &t2);
            a1 = expf(-th / t1); a2 = expf(-th / t2);
            E  = U + 0.5f * H + s[g].v1 * a1 + s[g].v2 * a2;
            Rh = R0 + R1 * (1.0f - a1) + R2 * (1.0f - a2) + tb->R_ext;
            Ich = (lim->V_max - E) / Rh; if (Ich < 0.0f) Ich = 0.0f;
            Igc = Ich > 5.0f ? Ich : 5.0f;
        }
        for (it = 0; it < 2; ++it) {
            cell_params(tb, s[g].z, Tg, Igd, -1, &R0, &R1, &R2, &t1, &t2);
            a1 = expf(-th / t1); a2 = expf(-th / t2);
            E  = U - 0.5f * H + s[g].v1 * a1 + s[g].v2 * a2;
            Rh = R0 + R1 * (1.0f - a1) + R2 * (1.0f - a2) + tb->R_ext;
            Idis = (E - lim->V_min) / Rh; if (Idis < 0.0f) Idis = 0.0f;
            Igd = Idis > 5.0f ? Idis : 5.0f;
        }
        IchT  = lim->I_ch_max  * ev27_lut1(lim->derate_T, lim->n_derate, lim->derate_ch,  Tg);
        IdisT = lim->I_dis_max * ev27_lut1(lim->derate_T, lim->n_derate, lim->derate_dis, Tg);
        if (IchT < Ich) Ich = IchT;
        if (IdisT < Idis) Idis = IdisT;
        if (Ich < ch_min) ch_min = Ich;
        if (Idis < dis_min) dis_min = Idis;
    }
    *CCL = (float)lim->n_parallel * ch_min;
    *DCL = (float)lim->n_parallel * dis_min;
}

/* ------------------------------------------------------------ pack current */

bool ev27_cab500_decode(const uint8_t d[8], float *I_A)
{
    /* CAB 500-C frame: bytes 0-3 = current, big-endian, mA, 0x80000000 = 0 A;
     * bit 0 of byte 4 = error (the current reads 0xFFFFFFFF then). */
    uint32_t raw = ((uint32_t)d[0] << 24) | ((uint32_t)d[1] << 16)
                 | ((uint32_t)d[2] << 8)  |  (uint32_t)d[3];
    if ((d[4] & 0x01u) != 0u || raw == 0xFFFFFFFFu) return false;
    *I_A = (float)((int32_t)(raw ^ 0x80000000u)) * 0.001f;
    return true;
}

void ev27_current_init(ev27_current_t *c)
{
    c->started = false;
    c->t_last_us = 0u; c->t_taken_us = 0u;
    c->I_last = 0.0f; c->q_As = 0.0f; c->gap_max_s = 0.0f;
}

void ev27_current_push(ev27_current_t *c, float I, uint32_t t_us)
{
    if (!c->started) {
        c->started = true;
        c->t_taken_us = t_us;
    } else {
        /* unsigned subtraction is correct across the 71-minute wrap */
        float dt = (float)(t_us - c->t_last_us) * 1e-6f;
        c->q_As += I * dt;      /* a frame is the average since the last one */
        if (dt > c->gap_max_s) c->gap_max_s = dt;
    }
    c->t_last_us = t_us;
    c->I_last = I;
}

ev27_current_sample_t ev27_current_take(ev27_current_t *c)
{
    ev27_current_sample_t s;
    s.dt = (float)(c->t_last_us - c->t_taken_us) * 1e-6f;
    s.I_avg = (s.dt > 0.0f) ? c->q_As / s.dt : c->I_last;
    s.I_now = c->I_last;
    s.gap_max = c->gap_max_s;
    c->t_taken_us = c->t_last_us;
    c->q_As = 0.0f;
    c->gap_max_s = 0.0f;
    return s;
}

/* ------------------------------------------------------------ sensor zero */

void ev27_current_zero_update(ev27_zero_t *zr, float I_raw)
{
    zr->sum += I_raw;
    zr->n += 1;
    zr->offset = zr->sum / (float)zr->n;
}
