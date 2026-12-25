#ifndef COULOMB_H
#define COULOMB_H

/*
 * Counts the pack's charge from the CAB 500 frames (10 ms averages).
 *
 * RAM only: every restart starts from zero and nothing here writes flash.
 * Current > 0 charges the pack. No HAL or RTOS calls in here; api/current feeds
 * it from the tb bus and does the locking.
 *
 * A gap of more than COULOMB_STALE_MS between good frames is counted as lost
 * time, not as charge: nobody knows what flowed.
 */
#include <stdbool.h>
#include <stdint.h>

#include "ev27_bms.h"

#define COULOMB_STALE_MS 100U /* 10 missed frames */

/* All zero = just started. */
typedef struct {
  ev27_current_t step;    /* charge since the last coulomb_take() */
  uint64_t discharged_nC; /* totals, integer so that small steps are not lost */
  uint64_t charged_nC;
  uint32_t good_ms;       /* last good frame */
  uint32_t lost_until_ms; /* lost time is counted up to here (= good_ms: none) */
  uint32_t lost_ms;       /* total */
  uint32_t step_lost_ms;  /* since the last coulomb_take() */
} coulomb_t;

/* What the SOC estimator needs for one step. */
typedef struct {
  ev27_current_sample_t sample; /* pack current and the time it covers */
  float lost_s;                 /* time without a current reading in this step */
  bool valid;                   /* the latest frame is fresh */
} coulomb_step_t;

/* Every good CAB 500 frame. t_us and t_ms: when it arrived (1 MHz timer, tick). */
void coulomb_frame(coulomb_t *c, int32_t current_mA, uint32_t t_us, uint32_t t_ms);

/* Once per estimator step, when the cell voltages are read. */
coulomb_step_t coulomb_take(coulomb_t *c, uint32_t now_ms);

/* Counts lost time up to now. True if the latest frame is fresh. */
bool coulomb_service(coulomb_t *c, uint32_t now_ms);

float coulomb_ah(uint64_t nC);

#endif
