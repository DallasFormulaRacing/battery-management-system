#include "bms_soc.h"

#include "cmsis_os2.h"

static bms_soc_t s_out;

bms_soc_t bms_soc_get(void) {
  const int32_t lock = osKernelLock();
  const bms_soc_t out = s_out;
  (void)osKernelRestoreLock(lock);
  return out;
}

#if BMS_SOC_HAVE_TABLES

#include <math.h>

#include "config.h"
#include "ev27_bms_tables.h"

/* A cell starts after this many usable readings in a row (about 1 s), so the
 * 6830's filter has settled. */
#define START_READINGS 5U

/* Readings outside this are a missing or badly connected cell, not a P50B. */
#define CELL_V_MIN 2.0F
#define CELL_V_MAX 4.35F

#define ASSUMED_TEMP_C 25.0F

/* "Could be anything": started under load, or a long time without current. */
#define SIGMA_UNKNOWN 0.25F

_Static_assert(NUM_CELL_USING <= 144, "cell indexes are sent as 1..144");

/* The first s_count entries are in use, in the order the cells started. */
static ev27_soc_t s_est[NUM_CELL_USING];
static uint8_t s_cell_of[NUM_CELL_USING];
static uint32_t s_count;

static bool s_started[NUM_CELL_USING];
static uint8_t s_good_readings[NUM_CELL_USING];

static bool usable(float v) { return v > CELL_V_MIN && v < CELL_V_MAX; } /* false for NAN */

static float temp_or_assumed(float t) { return isnan(t) ? ASSUMED_TEMP_C : t; }

/* Time without current: any charge up to the cell's rated current may have
 * flowed, so trust the voltage more until the estimate has settled again. A gap
 * comes in one slice per pass and is one unknown current, so the slices add up
 * directly and not as squares. */
static void widen(ev27_soc_t *s, float lost_s) {
  const float dz = lost_s * EV27_LIMITS.I_dis_max / (3600.0F * EV27_TABLES.Q_Ah);
  const float sig = fminf(sqrtf(s->P[0]) + dz, SIGMA_UNKNOWN);

  if (sig * sig > s->P[0]) {
    s->P[0] = sig * sig;
    s->sig_z = sig;
  }
}

static void start_cell(uint32_t cell, float v, float t, const coulomb_step_t *cur) {
  const float cell_A = cur->sample.I_now / (float)EV27_LIMITS.n_parallel;
  ev27_soc_t *s = &s_est[s_count];

  ev27_soc_init(&EV27_TABLES, s, v, t, NAN, NAN); /* nothing saved: RAM only */
  if (!cur->valid || fabsf(cell_A) > EV27_TABLES.I_rest) {
    s->P[0] = SIGMA_UNKNOWN * SIGMA_UNKNOWN;
    s->sig_z = SIGMA_UNKNOWN;
  }
  s_cell_of[s_count] = (uint8_t)cell;
  s_started[cell] = true;
  s_count++;
}

void bms_soc_step(const float *V, const float *T, const float *bleed, const coulomb_step_t *cur) {
  const float n_parallel = (float)EV27_LIMITS.n_parallel;
  bms_soc_t out = {0};

  for (uint32_t i = 0; i < s_count; i++) {
    ev27_soc_t *s = &s_est[i];
    const uint32_t cell = s_cell_of[i];
    /* without the current the voltage says little about SOC */
    const float v = (cur->valid && usable(V[cell])) ? V[cell] : NAN;

    if (cur->lost_s > 0.0F) {
      widen(s, cur->lost_s);
    }
    if (cur->sample.dt > 0.0F) {
      /* I > 0 charges. I_now stays without the bleed: PWM is off while the
       * voltages are sampled. */
      ev27_soc_step(&EV27_TABLES, s, (cur->sample.I_avg - bleed[cell]) / n_parallel, v,
                    temp_or_assumed(T[cell]), cur->sample.dt,
                    cur->sample.I_now / n_parallel);
      if (fabsf(s->innov) > fabsf(out.voltage_error_V)) {
        out.voltage_error_V = s->innov;
      }
    }
  }

  for (uint32_t cell = 0; cell < (uint32_t)NUM_CELL_USING; cell++) {
    if (s_started[cell]) {
      continue;
    }
    s_good_readings[cell] = usable(V[cell]) ? (uint8_t)(s_good_readings[cell] + 1U) : 0U;
    if (s_good_readings[cell] >= START_READINGS) {
      start_cell(cell, V[cell], temp_or_assumed(T[cell]), cur);
    }
  }

  if (s_count > 0U) {
    const ev27_pack_soc_t pack = ev27_soc_pack(s_est, (int)s_count);
    uint32_t lo = 0U, hi = 0U;

    for (uint32_t i = 0; i < s_count; i++) {
      lo = (s_est[i].z < s_est[lo].z) ? i : lo;
      hi = (s_est[i].z > s_est[hi].z) ? i : hi;
      out.temp_assumed = out.temp_assumed || isnan(T[s_cell_of[i]]);
    }
    out.valid = true;
    out.cells = (uint8_t)s_count;
    out.min_index = (uint8_t)(s_cell_of[lo] + 1U);
    out.max_index = (uint8_t)(s_cell_of[hi] + 1U);
    out.pack = pack.display;
    out.min = pack.min;
    out.max = pack.max;
    out.avg = pack.mean;
    out.sigma = pack.sig;
  }

  const int32_t lock = osKernelLock();
  s_out = out;
  (void)osKernelRestoreLock(lock);
}

#else /* no cell tables in this build */

void bms_soc_step(const float *V, const float *T, const float *bleed, const coulomb_step_t *cur) {
  (void)V;
  (void)T;
  (void)bleed;
  (void)cur;
}

#endif
