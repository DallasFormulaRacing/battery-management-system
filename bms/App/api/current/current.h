#ifndef CURRENT_H
#define CURRENT_H

/*
 * Pack current and the charge counted from it, from the CAB 500 on the tb bus.
 * RAM only, see coulomb.h. Current > 0 charges the pack.
 */
#include <stdbool.h>
#include <stdint.h>

#include "coulomb.h"

/* 1: the CAB 500 reads positive while the pack discharges, 0: while it charges.
 * Depends on which way round the sensor sits on the HV cable (the arrow on it).
 * TODO: check on the bench with a known current. */
#define CAB500_POSITIVE_IS_DISCHARGE 1

typedef struct {
  bool valid;         /* a good frame came in the last COULOMB_STALE_MS */
  float now_A;        /* latest good frame */
  float discharged_Ah; /* since the BMS started, both positive */
  float charged_Ah;
  float lost_s;       /* time without a good frame since the BMS started */
  uint8_t fail_code;  /* CSM_FAIL of the last failure the sensor reported, 0 = none */
} pack_current_t;

/* Every tb-bus frame; the others are ignored. t_us, t_ms: when it arrived. */
void pack_current_rx(uint32_t id, bool extended, const uint8_t *data, uint8_t len,
                     uint32_t t_us, uint32_t t_ms);

/* For the SOC estimator only, once per measurement pass: hands over the charge
 * counted since the last call. Call it just before reading the cells. */
coulomb_step_t pack_current_take(void);

/* Any task. */
pack_current_t pack_current_get(void);

#endif
