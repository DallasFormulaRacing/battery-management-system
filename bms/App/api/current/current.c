#include "current.h"

#include "cab_comms.h"
#include "cmsis_os2.h"

/* Written by the tb-bus task, read by the measurement and main-bus tasks. */
static coulomb_t s_count;
static uint8_t s_fail_code;

void pack_current_rx(uint32_t id, bool extended, const uint8_t *data, uint8_t len,
                     uint32_t t_us, uint32_t t_ms) {
  cab500_reading_t r;

  if (!cab500_parse(id, extended, data, len, &r)) {
    return;
  }
  const int32_t lock = osKernelLock();
  if (r.ok) {
    coulomb_frame(&s_count, CAB500_POSITIVE_IS_DISCHARGE ? -r.current_mA : r.current_mA,
                  t_us, t_ms);
  } else {
    s_fail_code = r.fail_code; /* no current in it: counts as a missing frame */
  }
  (void)osKernelRestoreLock(lock);
}

coulomb_step_t pack_current_take(void) {
  const int32_t lock = osKernelLock();
  const coulomb_step_t s = coulomb_take(&s_count, osKernelGetTickCount());
  (void)osKernelRestoreLock(lock);
  return s;
}

pack_current_t pack_current_get(void) {
  pack_current_t out;

  const int32_t lock = osKernelLock();
  out.valid = coulomb_service(&s_count, osKernelGetTickCount());
  const uint64_t discharged_nC = s_count.discharged_nC;
  const uint64_t charged_nC = s_count.charged_nC;
  const uint32_t lost_ms = s_count.lost_ms;
  out.now_A = s_count.step.I_last;
  out.fail_code = s_fail_code;
  (void)osKernelRestoreLock(lock);

  out.discharged_Ah = coulomb_ah(discharged_nC);
  out.charged_Ah = coulomb_ah(charged_nC);
  out.lost_s = (float)lost_ms * 0.001F;
  return out;
}
