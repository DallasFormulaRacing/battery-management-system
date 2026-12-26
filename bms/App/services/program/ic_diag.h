#ifndef IC_DIAG_H
#define IC_DIAG_H

/*
 * ADBMS6830 diagnostics: status register A (VREF2, ITMP die temperature) and
 * status register C (fault flags) of every IC, read once a second by the BMS
 * task. Sent as BMS_IcDiagnostics and BMS_IcStatC (ev27_device.c), and the
 * die temperatures protect cell balancing (balancing.c).
 *
 * The status C flags latch in the 6830. After each read the BMS clears them
 * (CLRFLAG) and ORs them into ic_flags_t until ev27_device takes them for the
 * next BMS_IcStatC, so a flag that came up once is sent once and not lost.
 */
#include "config.h"
#include <stdbool.h>
#include <stdint.h>

#define IC_DIAG_PERIOD_MS 1000U
#define IC_DIAG_NO_VALUE INT16_MIN /* 0x8000: the 6830's reset value */

/* ITMP to degC: (code x 150 uV + 1.5 V) / 7.5 mV per degC - 273 */
#define IC_DIAG_DIE_TEMP_C(raw) (((float)(raw) * 0.02f) - 73.0f)

/* ic_flags_t.flags bits, one per status register C flag */
#define IC_FLAG_VA_OV   (1U << 0)  /* analog supply over voltage */
#define IC_FLAG_VA_UV   (1U << 1)  /* analog supply under voltage */
#define IC_FLAG_VD_OV   (1U << 2)  /* digital supply over voltage */
#define IC_FLAG_VD_UV   (1U << 3)  /* digital supply under voltage */
#define IC_FLAG_CED     (1U << 4)  /* C-ADC trim memory error, corrected */
#define IC_FLAG_CMED    (1U << 5)  /* C-ADC trim memory multiple error */
#define IC_FLAG_SED     (1U << 6)  /* S-ADC trim memory error, corrected */
#define IC_FLAG_SMED    (1U << 7)  /* S-ADC trim memory multiple error */
#define IC_FLAG_VDE     (1U << 8)  /* supply rail delta */
#define IC_FLAG_VDEL    (1U << 9)  /* supply rail delta, latent */
#define IC_FLAG_SPI_FLT (1U << 10) /* SPI fault */
#define IC_FLAG_SLEEP   (1U << 11) /* the IC slept or was power cycled */
#define IC_FLAG_THSD    (1U << 12) /* thermal shutdown */
#define IC_FLAG_TMODCHK (1U << 13) /* test mode detected */
#define IC_FLAG_OSCCHK  (1U << 14) /* oscillator check failed */

typedef struct {
  bool valid;          /* the last read passed its PEC */
  int16_t vref2;       /* raw code of the last good read, IC_DIAG_NO_VALUE if none */
  int16_t itmp;        /* raw code of the last good read, IC_DIAG_NO_VALUE if none */
  uint32_t good_tick;  /* osKernelGetTickCount() of the last good read */
} ic_diag_t;

typedef struct {
  bool read;       /* status register C was read at least once since the last take */
  uint16_t cs_flt; /* bit k: C-ADC and S-ADC disagreed on cell k+1 */
  uint16_t flags;  /* IC_FLAG_* */
} ic_flags_t;

/* BMS task, holding bms_mutex_id: reads the status registers if a second has
 * passed since the last read. Call it once per measurement pass. */
void ic_diag_run(void);

/* Caller holds bms_mutex_id. */
void ic_diag_get(ic_diag_t out[NUM_IC_COUNT_CHAIN]);
/* Copies the flags seen since the last take, then clears them. Caller holds
 * bms_mutex_id. */
void ic_diag_take_flags(ic_flags_t out[NUM_IC_COUNT_CHAIN]);

/*
 * Hottest and mean ITMP (raw codes) over the chain. Returns false if any IC
 * has had no good reading in the last max_age_ms. Caller holds bms_mutex_id.
 */
bool ic_diag_die_temps(uint32_t max_age_ms, int16_t *max_raw, int16_t *avg_raw);

#endif
