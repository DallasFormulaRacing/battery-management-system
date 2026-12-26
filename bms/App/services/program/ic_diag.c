#include "ic_diag.h"
#include "bms.h"
#include "cmsis_os2.h"
#include "segment.h"
#include <string.h>

/* Cells 1-12 of each IC are wired (NUM_CELLS_PER_SEGMENT). */
#define CELL_MASK ((uint16_t)((1U << NUM_CELLS_PER_SEGMENT) - 1U))

static ic_diag_t s_diag[NUM_IC_COUNT_CHAIN];
static ic_flags_t s_flags[NUM_IC_COUNT_CHAIN];
static uint32_t s_last_read_tick;
static bool s_read_once;
static bool s_init_done;

static void init_once(void) {
  if (s_init_done) {
    return;
  }
  for (uint8_t ic = 0; ic < NUM_IC_COUNT_CHAIN; ic++) {
    s_diag[ic].valid = false;
    s_diag[ic].vref2 = IC_DIAG_NO_VALUE;
    s_diag[ic].itmp = IC_DIAG_NO_VALUE;
    s_diag[ic].good_tick = 0U;
  }
  s_init_done = true;
}

static uint16_t flags_from_stat_c(const bms_stat_reg_c_t *c) {
  uint16_t f = 0U;

  if (c->VA_OV)     { f |= IC_FLAG_VA_OV; }
  if (c->VA_UV)     { f |= IC_FLAG_VA_UV; }
  if (c->VD_OV)     { f |= IC_FLAG_VD_OV; }
  if (c->VD_UV)     { f |= IC_FLAG_VD_UV; }
  if (c->OTP1_ED)   { f |= IC_FLAG_CED; }
  if (c->OTP1_MED)  { f |= IC_FLAG_CMED; }
  if (c->OTP2_ED)   { f |= IC_FLAG_SED; }
  if (c->OTP2_MED)  { f |= IC_FLAG_SMED; }
  if (c->VDE)       { f |= IC_FLAG_VDE; }
  if (c->VDEL)      { f |= IC_FLAG_VDEL; }
  if (c->SPI_FLT)   { f |= IC_FLAG_SPI_FLT; }
  if (c->SLEEP)     { f |= IC_FLAG_SLEEP; }
  if (c->THSD)      { f |= IC_FLAG_THSD; }
  if (c->TMODE_CHK) { f |= IC_FLAG_TMODCHK; }
  if (c->OSC_CHK)   { f |= IC_FLAG_OSCCHK; }
  return f;
}

void ic_diag_run(void) {
  const uint32_t now = osKernelGetTickCount();
  bool all_read = true;

  init_once();
  if (s_read_once && (now - s_last_read_tick) < IC_DIAG_PERIOD_MS) {
    return;
  }
  s_last_read_tick = now;
  s_read_once = true;

  (void)adbms_read_status_a_c(hbms.asic);

  for (uint8_t ic = 0; ic < NUM_IC_COUNT_CHAIN; ic++) {
    const cell_asic_ctx_t *a = &hbms.asic[ic];
    const bool ok = (a->crc_err.status_channel_pec == 0U);

    s_diag[ic].valid = ok;
    if (!ok) {
      all_read = false;
      continue;
    }
    s_diag[ic].vref2 = (int16_t)a->stat_a.VREF2;
    s_diag[ic].itmp = (int16_t)a->stat_a.ITMP;
    if (s_diag[ic].itmp != IC_DIAG_NO_VALUE) {
      s_diag[ic].good_tick = now;
    }

    s_flags[ic].read = true;
    s_flags[ic].cs_flt |= (uint16_t)(a->stat_c.CSxFLT & CELL_MASK);
    s_flags[ic].flags |= flags_from_stat_c(&a->stat_c);
  }

  /* Clear only when every IC was read, so no IC loses a flag it never sent.
   * One that keeps failing leaves the others' flags latched meanwhile. */
  if (all_read) {
    (void)adbms_clear_status_flags(hbms.asic);
  }
}

void ic_diag_get(ic_diag_t out[NUM_IC_COUNT_CHAIN]) {
  init_once();
  memcpy(out, s_diag, sizeof(s_diag));
}

void ic_diag_take_flags(ic_flags_t out[NUM_IC_COUNT_CHAIN]) {
  memcpy(out, s_flags, sizeof(s_flags));
  memset(s_flags, 0, sizeof(s_flags));
}

bool ic_diag_die_temps(uint32_t max_age_ms, int16_t *max_raw, int16_t *avg_raw) {
  const uint32_t now = osKernelGetTickCount();
  int32_t sum = 0;
  int16_t max = INT16_MIN;

  init_once();
  for (uint8_t ic = 0; ic < NUM_IC_COUNT_CHAIN; ic++) {
    const ic_diag_t *d = &s_diag[ic];
    if (d->itmp == IC_DIAG_NO_VALUE || (now - d->good_tick) > max_age_ms) {
      return false;
    }
    if (d->itmp > max) {
      max = d->itmp;
    }
    sum += d->itmp;
  }
  *max_raw = max;
  *avg_raw = (int16_t)(sum / (int32_t)NUM_IC_COUNT_CHAIN);
  return true;
}
