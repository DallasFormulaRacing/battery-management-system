/*
 * ev27_bms.h -- EV27 accumulator: SOC estimator (EKF) and charge/discharge
 * current limits (CCL/DCL) for the BMS (STM32G474, single-precision FPU).
 *
 * Same maths as the MATLAB reference in battery/bms (soc_ekf_init.m,
 * soc_ekf_step.m, current_limits.m, soc_pack.m); test/run_c_test.sh checks
 * the two agree. Change the .m first, then port, then re-run the test.
 *
 * This file and ev27_bms.c hold NO cell data. The tables are a separate,
 * generated ev27_bms_tables.c (battery/bms/export_bms_tables.m) because
 * they are derived from licensed Batemo data: they may live in the team's
 * private repos, never in a public one.
 *
 * Conventions: current I > 0 CHARGES. Currents passed to the estimator are
 * PER CELL (pack current / n_parallel). Voltages are the group voltages
 * the ADBMS6830 reads. Temperatures in degC. SOC 0..1.
 *
 * Usage on the BMS (one estimator per series group, 144 of them):
 *   boot: for each group g: ev27_soc_init(&EV27_TABLES, &soc[g], V[g], T[g],
 *                                         saved.z[g], saved.h[g]);   (NAN = none)
 *   every CAB 500 frame (~10 ms, FDCAN receive interrupt):
 *       if (ev27_cab500_decode(data, &I)) ev27_current_push(&cur, SIGN * I, t_us);
 *       t_us from a free-running 1 MHz timer. SIGN = +1 or -1 so I > 0 charges.
 *   every 100 ms:
 *       send the ADBMS6830 SNAP command, and at that moment (interrupts off):
 *           s = ev27_current_take(&cur);
 *       read the frozen voltages of all ICs, send UNSNAP; V[g] = NAN if PEC failed
 *       for each g:
 *           I_bleed = duty[g] * V[g] / R_BLEED;           (0 unless balancing)
 *           ev27_soc_step(&EV27_TABLES, &soc[g], (s.I_avg - I_bleed) / N_PARALLEL,
 *                         V[g], T[g], s.dt, s.I_now / N_PARALLEL);
 *       pack = ev27_soc_pack(soc, 144);
 *       s.gap_max > 0.1 s, or no frame at all: current sensor lost -> fault
 *   every 50 ms (20 Hz CAN):
 *       ev27_limits(&EV27_TABLES, &EV27_LIMITS, soc, T, 144, &ccl, &dcl);
 *       if (pack.max >= EV27_LIMITS.regen_soc_max) ccl = 0;
 *   about once a minute and when the car stops: append soc[g].z and soc[g].h to
 *       a log in internal flash bank 2 (see battery/README.md).
 * Cost (estimate, not yet measured on the G474): ~2000 cycles per group per
 * step, mostly table searches, so 144 groups take ~1.7 ms of every 100 ms.
 */
#ifndef EV27_BMS_H
#define EV27_BMS_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Cell model tables (all arrays column-major, first index fastest). */
typedef struct {
    /* open-circuit voltage midline and hysteresis width: [n_ocv_soc x n_ocv_T] */
    int n_ocv_soc, n_ocv_T;
    const float *ocv_soc, *ocv_T, *ocv_mid, *hyst;
    /* ECM grid; R tables [n_soc x n_T x n_I], tau tables [n_T x n_I] */
    int n_soc, n_T, n_I_dis, n_I_ch;
    const float *soc, *T, *I_dis, *I_ch;
    const float *R0_dis, *R1_dis, *R2_dis, *tau1_dis, *tau2_dis;
    const float *R0_ch,  *R1_ch,  *R2_ch,  *tau1_ch,  *tau2_ch;
    float Q_Ah;        /* cell capacity, Ah */
    float gamma_hyst;  /* hysteresis rate */
    float R_ext;       /* cell-to-tap resistance (fusible necks + welds), Ohm */
    /* EKF tuning */
    float sig_V, k_V_I, sig_I, q_z, q_v, q_h;
    float P0[4];
    float P0_saved_z;
    float I_rest;
} ev27_tables_t;

/* Current-limit policy (from ev27_params.m). */
typedef struct {
    float V_max, V_min;      /* cell voltage window the limits protect, V */
    float horizon;           /* s the limit must hold for */
    int   n_parallel;
    float I_ch_max, I_dis_max;   /* per cell, datasheet, A */
    int   n_derate;
    const float *derate_T, *derate_ch, *derate_dis;   /* fraction vs degC */
    float regen_soc_max;     /* no regen above this group SOC */
} ev27_lim_cfg_t;

/* Estimator state of one series group. */
typedef struct {
    float z, v1, v2, h;      /* SOC, RC voltages (V), hysteresis -1..1 */
    float P[16];             /* covariance, 4x4 column-major over [z v1 v2 h] */
    int8_t dir;              /* +1 last current charged, -1 discharged */
    float innov;             /* last voltage innovation, V (diagnostic) */
    float sig_z;             /* 1-sigma SOC uncertainty */
} ev27_soc_t;

typedef struct { float display, min, max, mean, sig; } ev27_pack_soc_t;

typedef struct { float sum; int32_t n; float offset; } ev27_zero_t;

/* ---- pack current from the CAB 500 -------------------------------------- */
typedef struct {
    bool started;
    uint32_t t_last_us, t_taken_us;
    float I_last, q_As, gap_max_s;
} ev27_current_t;

typedef struct {
    float I_avg;     /* average pack current since the previous take, A */
    float I_now;     /* latest frame, A */
    float dt;        /* time that average covers, s; pass it to ev27_soc_step */
    float gap_max;   /* longest gap between frames in it, s */
} ev27_current_sample_t;

/* CAN frame -> A in the sensor's own direction. false = sensor reports a fault. */
bool ev27_cab500_decode(const uint8_t data[8], float *I_A);

void ev27_current_init(ev27_current_t *c);
/* Every frame: adds I * (time since the previous frame) to the charge count, so
 * the 10 +/- 1 ms jitter and a missed frame need no special handling. */
void ev27_current_push(ev27_current_t *c, float I, uint32_t t_us);
/* Once per estimator step. Hands over the charge counted since the last call;
 * dt runs from frame to frame, so no charge is lost or counted twice. */
ev27_current_sample_t ev27_current_take(ev27_current_t *c);

/* Start one group. z_saved/h_saved: values stored at shutdown, or NAN. */
void ev27_soc_init(const ev27_tables_t *tb, ev27_soc_t *s,
                   float V_rest, float T, float z_saved, float h_saved);

/* One estimator step. Currents per cell, I > 0 charges.
 *   I_cell  average over dt (charge / dt): the amp-hour count
 *   V       group voltage, or NAN when there is no valid reading (the amp-hours
 *           are still counted, the voltage correction is skipped)
 *   I_v     current at the moment V was sampled: what the R0*I drop saw */
void ev27_soc_step(const ev27_tables_t *tb, ev27_soc_t *s,
                   float I_cell, float V, float T, float dt, float I_v);

/* Pack SOC from n groups (display = z_min / (1 - z_max + z_min)). */
ev27_pack_soc_t ev27_soc_pack(const ev27_soc_t *s, int n);

/* CCL / DCL for the pack, A, both >= 0. T: n group temperatures. */
void ev27_limits(const ev27_tables_t *tb, const ev27_lim_cfg_t *lim,
                 const ev27_soc_t *s, const float *T, int n,
                 float *CCL, float *DCL);

/* Average of raw samples with the contactors open. The CAB 500 needs no zeroing
 * (offset below 10 mA): use this as a check, and fault if it is not near 0. */
void ev27_current_zero_update(ev27_zero_t *zr, float I_raw);

/* Interpolation helpers (exposed for tests). Clamped, never extrapolate. */
float ev27_lut1(const float *g, int n, const float *a, float x);
float ev27_lut2(const float *xg, int nx, const float *yg, int ny,
                const float *A, float x, float y);

#ifdef __cplusplus
}
#endif
#endif /* EV27_BMS_H */
