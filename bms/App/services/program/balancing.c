#include "balancing.h"
#include "bms.h"
#include "cmsis_os2.h"
#include "config.h"
#include "ic_diag.h"
#include "segment.h"
#include <string.h>

extern osMutexId_t bms_mutex_id;

/* 6830 cell codes: 150 uV per bit (20 / 3 codes per mV), 0 = 1.5 V */
#define MV_TO_CODES(mv) (((int32_t)(mv) * 20 + 1) / 3)
#define CELL_MV_TO_RAW(mv) MV_TO_CODES((int32_t)(mv) - 1500)

_Static_assert(CB_TARGET_DELTA_DEFAULT_MV >= CB_TARGET_DELTA_MIN_MV &&
                   CB_TARGET_DELTA_DEFAULT_MV <= CB_BALANCE_ABOVE_DEFAULT_MV &&
                   CB_BALANCE_ABOVE_DEFAULT_MV <= CB_TARGET_DELTA_MAX_MV,
               "the default deltas must pass cb_set_charge_deltas()");

#define NO_VALUE INT16_MIN

typedef struct {
  int16_t min;
  int16_t max;
  uint16_t delta;
} cell_range_t;

/* Which cells to drain. */
typedef struct {
  uint8_t target_mv;    /* only cells more than this above the lowest */
  uint16_t min_cell_mv; /* and not below this... */
  bool large_exception; /* ...except from CB_LARGE_IMBALANCE_MV of spread on */
} cb_limits_t;

/* Requests from other tasks, taken by cb_run(). Under bms_mutex_id. */
static struct {
  bool start;
  cb_source_t source;
  uint32_t duration_s;
  cb_limits_t limits;
  bool stop;
  cb_stop_reason_t stop_reason;
} s_request;

static cb_status_t s_status = {
    .stop_reason = CB_STOP_NONE,
    .start_max_cell = NO_VALUE,
    .max_cell = NO_VALUE,
    .max_die = NO_VALUE,
    .avg_die = NO_VALUE,
};

/* From CM5_ChargeControl. Under bms_mutex_id. */
static uint8_t s_charge_target_mv = CB_TARGET_DELTA_DEFAULT_MV;
static uint8_t s_charge_above_mv = CB_BALANCE_ABOVE_DEFAULT_MV;

static cb_limits_t s_limits; /* the running session's */
static uint32_t s_start_tick;
static uint32_t s_duration_s;
static uint32_t s_last_update_tick;
static uint32_t s_last_cells_tick;
static bool s_have_start_values;

static uint16_t s_pwm_cells[NUM_IC_COUNT_CHAIN]; /* bit k = cell k+1 balancing */
static bool s_pwm_on;
static bool s_pwm_dirty;

static bool s_charger_retry_wait;
static uint32_t s_charger_retry_tick;

/* Recursive: fine if the caller already holds it. */
static bool lock(void) { return osMutexAcquire(bms_mutex_id, 1000U) == osOK; }
static void unlock(void) { (void)osMutexRelease(bms_mutex_id); }

/* ---- Cell choice ------------------------------------------------------------- */

/* Lowest and highest filtered cell over the ICs whose last reading was good.
 * False if there is none. */
static bool get_cell_range(cell_range_t *r) {
  bool any = false;

  r->min = INT16_MAX;
  r->max = INT16_MIN;
  for (uint8_t ic = 0; ic < NUM_IC_COUNT_CHAIN; ic++) {
    if (!bms_ic_cells_valid(ic)) {
      continue;
    }
    for (uint8_t cell = 0; cell < NUM_CELLS_PER_SEGMENT; cell++) {
      const int16_t v = hbms.asic[ic].filt_cell.filt_cell_voltages_array[cell];
      if (v == NO_VALUE) {
        continue;
      }
      r->min = (v < r->min) ? v : r->min;
      r->max = (v > r->max) ? v : r->max;
      any = true;
    }
  }
  r->delta = any ? (uint16_t)(r->max - r->min) : 0U;
  return any;
}

static cb_limits_t charge_limits(void) {
  return (cb_limits_t){.target_mv = s_charge_target_mv,
                       .min_cell_mv = CB_CHARGE_MIN_CELL_MV,
                       .large_exception = true};
}

/* More than the target above the lowest cell, and not below the floor. */
static bool cell_should_balance(int16_t v, const cell_range_t *r, const cb_limits_t *lim) {
  if (v == NO_VALUE || (int32_t)v <= (int32_t)r->min + MV_TO_CODES(lim->target_mv)) {
    return false;
  }
  return (int32_t)v >= CELL_MV_TO_RAW(lim->min_cell_mv) ||
         (lim->large_exception && (int32_t)r->delta >= MV_TO_CODES(CB_LARGE_IMBALANCE_MV));
}

/* Fills cells[] with the cells to balance now. Returns how many. */
static uint8_t pick_cells(const cell_range_t *r, const cb_limits_t *lim,
                          uint16_t cells[NUM_IC_COUNT_CHAIN]) {
  uint8_t n = 0U;

  for (uint8_t ic = 0; ic < NUM_IC_COUNT_CHAIN; ic++) {
    cells[ic] = 0U;
    if (!bms_ic_cells_valid(ic)) {
      continue; /* no good reading: leave that IC's cells off */
    }
    for (uint8_t cell = 0; cell < NUM_CELLS_PER_SEGMENT; cell++) {
      if (cell_should_balance(hbms.asic[ic].filt_cell.filt_cell_voltages_array[cell], r, lim)) {
        cells[ic] |= (uint16_t)(1U << cell);
        n++;
      }
    }
  }
  return n;
}

/* Writes the PWM registers if the cells changed (or the 6830s lost them). */
static void set_pwm(const uint16_t cells[NUM_IC_COUNT_CHAIN]) {
  if (!s_pwm_dirty && memcmp(cells, s_pwm_cells, sizeof(s_pwm_cells)) == 0) {
    return;
  }
  for (uint8_t ic = 0; ic < NUM_IC_COUNT_CHAIN; ic++) {
    for (uint8_t cell = 0; cell < NUM_CELLS_PER_SEGMENT; cell++) {
      const bool on = (cells[ic] & (1U << cell)) != 0U;
      (void)adbms_set_cell_pwm(hbms.asic, cell, ic, on ? CB_PWM_DUTY : PWM_0_0_PERCENT_DUTY_CYCLE);
    }
  }
  if (adbms_send_pwm_commands(hbms.asic) == COMM_OK) {
    memcpy(s_pwm_cells, cells, sizeof(s_pwm_cells));
    s_pwm_dirty = false;
  }
  s_pwm_on = true; /* even after a failed write some IC may have taken it */
}

static void pwm_off(void) {
  (void)adbms_clear_all_pwm(hbms.asic);
  memset(s_pwm_cells, 0, sizeof(s_pwm_cells));
  s_pwm_on = false;
  s_pwm_dirty = false;
}

/* ---- Session ------------------------------------------------------------------ */

static void end_session(cb_stop_reason_t reason, uint32_t now) {
  pwm_off();
  s_status.active = false;
  s_status.stop_reason = reason;
  s_status.cells_balancing = 0U;
  s_status.stop_tick = now;

  if (s_status.started_by == CB_SOURCE_CHARGER && reason != CB_STOP_BALANCED &&
      reason != CB_STOP_NOTHING_TO_BALANCE) {
    s_charger_retry_wait = true;
    s_charger_retry_tick = now;
  }
}

/* A status with no readings yet. */
static void clear_status(cb_source_t source) {
  memset(&s_status, 0, sizeof(s_status));
  s_status.has_run = true;
  s_status.started_by = source;
  s_status.start_max_cell = NO_VALUE;
  s_status.max_cell = NO_VALUE;
  s_status.max_die = NO_VALUE;
  s_status.avg_die = NO_VALUE;
}

/* Answers a start that did not lead to a session. */
static void refuse_start(cb_source_t source, cb_stop_reason_t reason) {
  clear_status(source);
  s_status.stop_reason = reason;
  s_status.stop_tick = osKernelGetTickCount();
}

static void set_limits(const cb_limits_t *lim) {
  s_limits = *lim;
  s_status.target_mv = lim->target_mv;
  s_status.min_cell_mv = lim->min_cell_mv;
}

static void start_session(cb_source_t source, uint32_t duration_s, const cb_limits_t *lim,
                          uint32_t now) {
  if (duration_s == 0U) {
    duration_s = CB_SESSION_DEFAULT_S;
  }
  if (duration_s > CB_SESSION_MAX_S) {
    duration_s = CB_SESSION_MAX_S;
  }

  clear_status(source);
  s_status.active = true;
  s_status.stop_reason = CB_STOP_NONE;
  s_status.pwm_duty = CB_PWM_DUTY;
  s_status.remaining_s = (uint16_t)duration_s;
  set_limits(lim);

  s_start_tick = now;
  s_duration_s = duration_s;
  s_last_cells_tick = now;
  s_last_update_tick = now - CB_UPDATE_PERIOD_MS; /* first update right away */
  s_have_start_values = false;
  s_pwm_dirty = true;
}

/* Once a second while a session runs. */
static void update_session(uint32_t now) {
  const uint32_t elapsed_s = (now - s_start_tick) / 1000U;
  uint16_t cells[NUM_IC_COUNT_CHAIN];
  cell_range_t range;
  int16_t max_die, avg_die;

  s_last_update_tick = now;
  if (s_status.started_by == CB_SOURCE_CHARGER) {
    const cb_limits_t lim = charge_limits(); /* the dashboard may have changed them */
    set_limits(&lim);
  }
  s_status.elapsed_s = (uint16_t)elapsed_s;
  s_status.remaining_s = (uint16_t)((elapsed_s < s_duration_s) ? (s_duration_s - elapsed_s) : 0U);

  /* Die temperature first. No PWM until every IC has reported one. */
  if (ic_diag_die_temps(CB_DATA_TIMEOUT_MS, &max_die, &avg_die)) {
    s_status.max_die = max_die;
    s_status.avg_die = avg_die;
    if (IC_DIAG_DIE_TEMP_C(max_die) > CB_DIE_TEMP_LIMIT_C) {
      end_session(CB_STOP_DIE_OVER_TEMP, now);
      return;
    }
  } else {
    s_status.max_die = NO_VALUE;
    s_status.avg_die = NO_VALUE;
    pwm_off();
    s_status.cells_balancing = 0U;
    if ((now - s_start_tick) > CB_DATA_TIMEOUT_MS) {
      end_session(CB_STOP_NO_DIE_TEMP, now);
    }
    return;
  }

  if (!get_cell_range(&range)) {
    pwm_off();
    s_status.cells_balancing = 0U;
    if ((now - s_last_cells_tick) > CB_DATA_TIMEOUT_MS) {
      end_session(CB_STOP_NO_CELL_DATA, now);
    }
    return;
  }
  s_last_cells_tick = now;
  if (!s_have_start_values) {
    s_status.start_max_cell = range.max;
    s_status.start_delta = range.delta;
    s_have_start_values = true;
  }
  s_status.max_cell = range.max;
  s_status.delta = range.delta;

  if (elapsed_s >= s_duration_s) {
    end_session(CB_STOP_TIMEOUT, now);
    return;
  }

  const uint8_t n = pick_cells(&range, &s_limits, cells);
  if (n == 0U) {
    end_session((int32_t)range.delta <= MV_TO_CODES(s_limits.target_mv) ? CB_STOP_BALANCED
                                                                        : CB_STOP_NOTHING_TO_BALANCE,
                now);
    return;
  }
  s_status.cells_balancing = n;
  set_pwm(cells);
}

void cb_run(void) {
  const uint32_t now = osKernelGetTickCount();

  if (s_request.stop) {
    s_request.stop = false;
    if (s_status.active) {
      end_session(s_request.stop_reason, now);
    }
  }
  if (s_request.start) {
    s_request.start = false;
    if (!s_status.active) {
      start_session(s_request.source, s_request.duration_s, &s_request.limits, now);
    }
  }

  if (s_status.active && (now - s_last_update_tick) >= CB_UPDATE_PERIOD_MS) {
    update_session(now);
  }
}

void cb_stop(cb_stop_reason_t reason) {
  const bool locked = lock();

  s_request.start = false;
  s_request.stop = false;
  if (s_status.active) {
    end_session(reason, osKernelGetTickCount());
  } else {
    pwm_off();
  }
  if (locked) {
    unlock();
  }
}

void cb_pwm_cleared(void) { s_pwm_dirty = true; }

/* ---- Requests and queries ------------------------------------------------------ */

/* Holding bms_mutex_id, with no session running. */
static void request_start(cb_source_t source, uint32_t duration_s, cb_limits_t limits) {
  if (hbms.state.current_state == BMS_STATE_FAULT) {
    /* nothing runs in Fault: say so instead of leaving the request hanging */
    refuse_start(source, CB_STOP_BMS_FAULT);
    return;
  }
  s_request.start = true;
  s_request.source = source;
  s_request.duration_s = duration_s;
  s_request.limits = limits;
}

void cb_request_start(uint32_t duration_s, uint8_t target_mv, uint16_t min_cell_mv) {
  if (!lock()) {
    return;
  }
  if (!s_status.active) {
    if (target_mv < CB_TARGET_DELTA_MIN_MV || target_mv > CB_TARGET_DELTA_MAX_MV ||
        min_cell_mv < CB_MIN_CELL_LOW_MV || min_cell_mv > CB_MIN_CELL_HIGH_MV) {
      if (!s_request.start) {
        refuse_start(CB_SOURCE_COMMAND, CB_STOP_INVALID_SETTING);
      }
    } else {
      request_start(CB_SOURCE_COMMAND, duration_s,
                    (cb_limits_t){.target_mv = target_mv, .min_cell_mv = min_cell_mv});
    }
  }
  unlock();
}

void cb_request_charger_session(void) {
  if (!lock()) {
    return;
  }
  if (!cb_busy()) {
    request_start(CB_SOURCE_CHARGER, 0U, charge_limits());
  }
  unlock();
}

bool cb_set_charge_deltas(uint8_t target_mv, uint8_t above_mv) {
  if (target_mv < CB_TARGET_DELTA_MIN_MV || above_mv > CB_TARGET_DELTA_MAX_MV ||
      above_mv < target_mv || !lock()) {
    return false;
  }
  s_charge_target_mv = target_mv;
  s_charge_above_mv = above_mv;
  unlock();
  return true;
}

void cb_request_stop(cb_stop_reason_t reason) {
  if (!lock()) {
    return;
  }
  s_request.start = false;
  s_request.stop = true;
  s_request.stop_reason = reason;
  unlock();
}

void cb_request_stop_charger_session(void) {
  if (!lock()) {
    return;
  }
  if (s_request.start && s_request.source == CB_SOURCE_CHARGER) {
    s_request.start = false;
  }
  if (s_status.active && s_status.started_by == CB_SOURCE_CHARGER) {
    s_request.stop = true;
    s_request.stop_reason = CB_STOP_CHARGING_STOPPED;
  }
  unlock();
}

bool cb_busy(void) { return s_status.active || s_request.start; }

bool cb_pwm_on(void) { return s_pwm_on; }

bool cb_pack_needs_balancing(void) {
  const cb_limits_t lim = charge_limits();
  uint16_t cells[NUM_IC_COUNT_CHAIN];
  cell_range_t range;

  return get_cell_range(&range) && (int32_t)range.delta > MV_TO_CODES(s_charge_above_mv) &&
         pick_cells(&range, &lim, cells) > 0U;
}

bool cb_charger_may_start(void) {
  return !s_charger_retry_wait ||
         (osKernelGetTickCount() - s_charger_retry_tick) >= (CB_CHARGER_RETRY_S * 1000U);
}

cb_status_t cb_get_status(void) {
  cb_status_t st;
  const bool locked = lock();

  st = s_status;
  if (locked) {
    unlock();
  }
  return st;
}
