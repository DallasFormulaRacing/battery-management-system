#include "cab_comms.h"

#include "ev27_tb.h"

#define RAW_ZERO_CURRENT 0x80000000U
#define RAW_FAILURE      0xFFFFFFFFU
#define MAX_CURRENT_MA   600000 /* the sensor reports a failure above ~580 A */

bool cab500_parse(uint32_t id, bool extended, const uint8_t *data, uint8_t len,
                  cab500_reading_t *out) {
  struct ev27_tb_cab500_ip_t m;

  if (extended || id != EV27_TB_CAB500_IP_FRAME_ID ||
      ev27_tb_cab500_ip_unpack(&m, data, len) != 0) {
    return false;
  }
  const int32_t mA = (int32_t)(m.csm_bat_current ^ RAW_ZERO_CURRENT);
  out->ok = (m.error_indication == 0U) && (m.csm_bat_current != RAW_FAILURE) &&
            mA >= -MAX_CURRENT_MA && mA <= MAX_CURRENT_MA;
  out->current_mA = out->ok ? mA : 0;
  out->fail_code = out->ok ? 0U : m.csm_fail;
  return true;
}
