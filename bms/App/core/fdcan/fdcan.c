#include "fdcan.h"
#include "cmsis_os2.h"
#include "stm32g4xx_hal_fdcan.h"
#include <string.h>

#define FDCAN2_TX_RETRIES 3U

HAL_StatusTypeDef fdcan2_tx(FDCAN_TxHeaderTypeDef *header, const uint8_t *data) {
  for (uint32_t attempt = 0U;; attempt++) {
    HAL_StatusTypeDef st = HAL_BUSY;

    /* scheduler lock, not a mutex: this is a few us of register writes */
    const int32_t lock = osKernelLock();
    if (HAL_FDCAN_GetTxFifoFreeLevel(&hfdcan2) > 0U) {
      /* HAL expects a non-const pointer; it only reads the data */
      st = HAL_FDCAN_AddMessageToTxFifoQ(&hfdcan2, header, (uint8_t *)data);
    }
    (void)osKernelRestoreLock(lock);

    if (st != HAL_BUSY || attempt >= FDCAN2_TX_RETRIES) {
      return st;
    }
    (void)osDelay(1U); /* TX FIFO full: one frame takes well under 1 ms at 1 Mbit/s */
  }
}

/* ---------------------------------------------------------
   Filter configuration (hardcoded for now)
   --------------------------------------------------------- */
void fdcan_configure_filter(void) {
  FDCAN_FilterTypeDef filter_config = {0};

  filter_config.IdType = FDCAN_EXTENDED_ID;
  filter_config.FilterIndex = 0;
  filter_config.FilterType = FDCAN_FILTER_MASK;
  filter_config.FilterConfig = FDCAN_FILTER_TO_RXFIFO0;

  /* ezfd commands (Ping, Reboot) from the dashboard, addressed to the BMS's
   * node address: match the "target" field (bits 25..21) only.
   * ExtFiltersNbr is 1 in main.c / bms.ioc. */
  filter_config.FilterID1 = (FDCAN_EZFD_NODE_ADDR << 21);
  filter_config.FilterID2 = (0x1FU << 21);

  HAL_FDCAN_ConfigFilter(&hfdcan2, &filter_config);
}

// Called once from ev27_can_start() (services/ev27), which has already added
// the main-bus 11-bit filters. Adds the ezfd filter, rejects everything else,
// enables the RX FIFO0 notification and starts FDCAN2.
void fdcan_hardware_init(void) {
  fdcan_configure_filter();

  /* Without this, frames that match no filter are accepted too (reset value)
   * and every foreign frame on the bus would reach the RX queues. */
  (void)HAL_FDCAN_ConfigGlobalFilter(&hfdcan2, FDCAN_REJECT, FDCAN_REJECT,
                                     FDCAN_REJECT_REMOTE, FDCAN_REJECT_REMOTE);

  if (HAL_FDCAN_Start(&hfdcan2) != HAL_OK) {
    /* handle error */
  }

  if (HAL_FDCAN_ActivateNotification(&hfdcan2, FDCAN_IT_RX_FIFO0_NEW_MESSAGE,
                                     0) != HAL_OK) {
    /* handle error */
  }
}
