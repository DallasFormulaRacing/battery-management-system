#ifndef BALANCING_H
#define BALANCING_H

/*
 * Built-in cell balancing session.
 *
 * A session is started by CM5_BalanceControl (ev27_device.c) or by the
 * charging state machine (supervisor.c), and runs inside the normal
 * measurement loop: every cell more than the target delta above the lowest cell
 * gets CB_PWM_DUTY. Once a second the BMS picks the cells again from the
 * filtered C-ADC voltages, checks the ADBMS6830 die temperatures (ITMP) and
 * updates BMS_CellBalancingStatus. The session ends when the cells are within
 * the target, on its time limit, a die over CB_DIE_TEMP_LIMIT_C, a BMS fault
 * or a Stop command.
 *
 * The dashboard sets the limits. CM5_BalanceControl brings them for its own
 * session. CM5_ChargeControl brings a target and the spread that makes the
 * charger stop and balance (cb_set_charge_deltas()). Values out of range are
 * refused, never clamped.
 *
 * Cell voltages stay right while balancing: the cell read is a redundant
 * ADCV with DCP = 0, during which the 6830 pauses the PWM itself
 * (adbms_read_fcell_voltages_dcp_off()). The S-ADC does read the drop across
 * the 20 ohm balance resistors, so the S-ADC open wire checks also run with
 * DCP = 0, and only once a second while balancing (bms.c).
 */
#include "bms_enums.h"
#include <stdbool.h>
#include <stdint.h>

/* ---- Built-in settings ---------------------------------------------------- */

/* PWM duty of every balancing cell. 50 % is not a 6830 step: code 8 = 52.8 %. */
#define CB_PWM_DUTY PWM_52_8_PERCENT_DUTY_CYCLE
/* Target delta: balance every cell more than this above the lowest cell.
 * Whole mV. 1 mV is 7 of the 6830's 150 uV codes. */
#define CB_TARGET_DELTA_MIN_MV 1U
#define CB_TARGET_DELTA_MAX_MV 100U
/* While charging, until the dashboard sends its own: the target, and the pack
 * spread above which the charger stops to balance. */
#define CB_TARGET_DELTA_DEFAULT_MV 10U
#define CB_BALANCE_ABOVE_DEFAULT_MV 30U
/* Lowest cell voltage CM5_BalanceControl can ask to drain cells to. */
#define CB_MIN_CELL_LOW_MV 3000U
#define CB_MIN_CELL_HIGH_MV 4200U
/* Sessions the charger starts leave cells below this alone: the P50B's curve is
 * flat down there, so a voltage difference says little about SoC... */
#define CB_CHARGE_MIN_CELL_MV 3600U
/* ...unless the pack spread is at least this. */
#define CB_LARGE_IMBALANCE_MV 100U
/* Any ADBMS6830 die above this stops the session. */
#define CB_DIE_TEMP_LIMIT_C 110.0f
/* Session time limit when CM5_BalanceControl gives none, and the most it can ask for. */
#define CB_SESSION_DEFAULT_S 1800U
#define CB_SESSION_MAX_S 14400U
/* How often the cells are picked again and the status is updated. */
#define CB_UPDATE_PERIOD_MS 1000U
/* No good cell voltages, or no die temperature, for this long ends the session. */
#define CB_DATA_TIMEOUT_MS 5000U
/* A session the charger started that ended without finishing (time limit, die
 * temperature, ...): the charger charges this long before it starts another. */
#define CB_CHARGER_RETRY_S 300U

/* ---- Session ------------------------------------------------------------- */

/* BMS_CellBalancingStatus.StopReason */
typedef enum {
  CB_STOP_NONE = 0, /* running */
  CB_STOP_BALANCED,
  CB_STOP_NOTHING_TO_BALANCE,
  CB_STOP_TIMEOUT,
  CB_STOP_DIE_OVER_TEMP,
  CB_STOP_BMS_FAULT,
  CB_STOP_COMMAND,
  CB_STOP_CHARGING_STOPPED,
  CB_STOP_NO_CELL_DATA,
  CB_STOP_NO_DIE_TEMP,
  CB_STOP_INVALID_SETTING, /* a Start with a value out of range: nothing ran */
} cb_stop_reason_t;

/* BMS_CellBalancingStatus.StartedBy */
typedef enum {
  CB_SOURCE_NONE = 0,
  CB_SOURCE_COMMAND,
  CB_SOURCE_CHARGER,
} cb_source_t;

/* What BMS_CellBalancingStatus sends. Voltages and die temperatures are raw
 * 6830 codes, INT16_MIN when not known yet. */
typedef struct {
  bool has_run;                 /* a session was started since boot */
  bool active;
  cb_stop_reason_t stop_reason;
  cb_source_t started_by;
  pwm_duty_cycle_t pwm_duty;
  uint8_t cells_balancing;
  uint16_t elapsed_s;
  uint16_t remaining_s;
  int16_t start_max_cell;
  int16_t max_cell;
  uint16_t start_delta;
  uint16_t delta;
  int16_t max_die;
  int16_t avg_die;
  uint8_t target_mv;            /* the limits in use */
  uint16_t min_cell_mv;
  uint32_t stop_tick;           /* when the last session ended */
} cb_status_t;

/* Any task. CM5_BalanceControl Start: a session with its own limits. Ignored
 * while a session runs. Limits out of range end it at once with
 * CB_STOP_INVALID_SETTING, a faulted BMS with CB_STOP_BMS_FAULT. Taken by the
 * next cb_run(). */
void cb_request_start(uint32_t duration_s, uint8_t target_mv, uint16_t min_cell_mv);
/* Any task. The same for the charger, with the cb_set_charge_deltas() limits. */
void cb_request_charger_session(void);
/* Any task. Balancing while charging: the target, and the spread that starts a
 * session. A running charger session takes them at its next update. Returns
 * false and keeps the last pair if either is out of range or above < target. */
bool cb_set_charge_deltas(uint8_t target_mv, uint8_t above_mv);
/* Any task. Ends the session at the next cb_run(). */
void cb_request_stop(cb_stop_reason_t reason);
/* Any task. Ends the session at the next cb_run() if the charger started it. */
void cb_request_stop_charger_session(void);

/* BMS task, holding bms_mutex_id, after every measurement pass with no fault. */
void cb_run(void);
/* BMS task. Ends the session now and clears the PWM (BMS fault). */
void cb_stop(cb_stop_reason_t reason);
/* BMS task. The 6830s' PWM was cleared behind the session's back (chain
 * re-init): write it again at the next update. */
void cb_pwm_cleared(void);

/* A session is running or about to start. */
bool cb_busy(void);
/* Balance PWM may be on now: measure the cells the balancing way. */
bool cb_pwm_on(void);
/* With the latest readings, the charger should stop and balance. */
bool cb_pack_needs_balancing(void);
/* The charger may start a session (CB_CHARGER_RETRY_S after one that did not finish). */
bool cb_charger_may_start(void);

/* Copy of the status. Any task. */
cb_status_t cb_get_status(void);

#endif
