#ifndef CAB_COMMS_H
#define CAB_COMMS_H

/* LEM CAB 500 current sensor on the tb bus: CAB500_IP, every 10 ms. The layout
 * comes from ev27-can (can/vendor/tb/CAB500_C_SP7.dbc). */
#include <stdbool.h>
#include <stdint.h>

typedef struct {
  bool ok;            /* false: the sensor reports a failure, no current */
  int32_t current_mA; /* in the direction of the sensor's own arrow */
  uint8_t fail_code;  /* CSM_FAIL, see the DBC. 0 if ok */
} cab500_reading_t;

/* Returns false if the frame is not from the CAB 500 or is too short. */
bool cab500_parse(uint32_t id, bool extended, const uint8_t *data, uint8_t len,
                  cab500_reading_t *out);

#endif
