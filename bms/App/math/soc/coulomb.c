#include "coulomb.h"

bool coulomb_service(coulomb_t *c, uint32_t now_ms) {
  /* signed: a frame can carry an older time than the last call */
  if ((int32_t)(now_ms - c->good_ms) <= (int32_t)COULOMB_STALE_MS) {
    return c->step.started;
  }
  const int32_t add_ms = (int32_t)(now_ms - c->lost_until_ms);
  if (add_ms > 0) {
    c->lost_ms += (uint32_t)add_ms;
    c->step_lost_ms += (uint32_t)add_ms;
    c->lost_until_ms = now_ms;
  }
  return false;
}

void coulomb_frame(coulomb_t *c, int32_t current_mA, uint32_t t_us, uint32_t t_ms) {
  const float amps = (float)current_mA * 0.001F;

  (void)coulomb_service(c, t_ms);

  if (c->step.started && c->lost_until_ms != c->good_ms) {
    /* First frame after a gap: leave the gap out of the step. */
    c->step.t_taken_us += t_us - c->step.t_last_us;
    c->step.t_last_us = t_us;
    c->step.I_last = amps;
  } else {
    if (c->step.started) {
      const uint32_t dt_us = t_us - c->step.t_last_us;
      if (current_mA >= 0) {
        c->charged_nC += (uint64_t)current_mA * dt_us; /* mA x us = nC */
      } else {
        c->discharged_nC += (uint64_t)(-(int64_t)current_mA) * dt_us;
      }
    }
    ev27_current_push(&c->step, amps, t_us);
  }
  c->good_ms = t_ms;
  c->lost_until_ms = t_ms;
}

coulomb_step_t coulomb_take(coulomb_t *c, uint32_t now_ms) {
  coulomb_step_t s;

  s.valid = coulomb_service(c, now_ms);
  s.sample = ev27_current_take(&c->step);
  s.lost_s = (float)c->step_lost_ms * 0.001F;
  c->step_lost_ms = 0U;
  return s;
}

float coulomb_ah(uint64_t nC) { return (float)nC / 3.6e12F; }
