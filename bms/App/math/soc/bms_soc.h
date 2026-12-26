#ifndef BMS_SOC_H
#define BMS_SOC_H

/*
 * State of charge of every measured parallel group, one EKF each
 * (ev27_bms.c, a copy of battery/bms/c in the EV27-traction-control repo:
 * change it there, where it is tested against MATLAB, then copy it here).
 *
 * RAM only. Every restart starts from the cell voltages, as if the pack had
 * been resting, and nothing here reads or writes flash. A flash log can later
 * hand saved values to ev27_soc_init().
 *
 * Cell tables: ev27_bms_tables.c/.h are made from licensed Batemo data and this
 * repo is public, so they live in App/math/soc/private/, which git ignores.
 * To make them, in MATLAB in the EV27-traction-control repo:
 *   addpath('tools'); setup
 *   export_bms_tables('<bms repo>/bms/App/math/soc/private')
 * then run cmake --preset again. Without them the firmware still builds and
 * counts Ah, but bms_soc_get().valid stays false.
 */
#include <stdbool.h>
#include <stdint.h>

#include "coulomb.h"

typedef struct {
  bool valid;        /* at least one cell has an estimate */
  bool temp_assumed; /* some cell had no temperature: 25 degC used */
  uint8_t cells;     /* cells in the estimate */
  uint8_t min_index; /* cell 1..144 with the lowest and highest SOC, 0 = none */
  uint8_t max_index;
  float pack;        /* 0..1, for the driver: 0 = lowest cell empty, 1 = highest full */
  float min, max, avg; /* 0..1, a little outside is possible at the ends */
  float sigma;       /* 1-sigma of the least certain cell */
  float voltage_error_V; /* measured - modelled, of the cell where they differ most */
} bms_soc_t;

/*
 * One step, once per measurement pass, from the task that reads the cells.
 *   V, T   NUM_CELL_USING values in chain order, NAN = no good reading
 *   bleed  what each group's balance resistor takes out of it, A, >= 0. Not in
 *          the pack current
 *   cur    pack current, taken just before the cells were read
 */
void bms_soc_step(const float *V, const float *T, const float *bleed, const coulomb_step_t *cur);

/* The latest estimate. Any task. */
bms_soc_t bms_soc_get(void);

#endif
