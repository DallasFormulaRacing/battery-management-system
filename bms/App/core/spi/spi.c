#include "spi.h"
#include "cmsis_os2.h"
#include "stm32g4xx_hal_def.h"
#include "stm32g4xx_hal_spi.h"
#include <string.h>

extern osThreadId_t spi_thread_pid;
extern osMutexId_t spi_mutex_id;

const osMutexAttr_t spi_mutex_attr = {
    "spi1-mutex", osMutexRecursive | osMutexPrioInherit, NULL, 0U};

/* When the chain last saw traffic; asic_wakeup() decides from this. */
static uint32_t s_last_spi_ms;
static bool s_chain_awake; /* false until the first full wake-up */

inline void delay(uint32_t ms) { osDelay(ms); }

inline void asic_cs_low() {
  __DSB();
  HAL_GPIO_WritePin(GPIO_PORT, CS_PIN, GPIO_PIN_RESET);
}

inline void asic_cs_hi() {
  __DSB();
  HAL_GPIO_WritePin(GPIO_PORT, CS_PIN, GPIO_PIN_SET);
}

void notify_SPI_task_on_DMA(SPI_HandleTypeDef *hspi) {
  if (SPI1 == hspi->Instance && spi_thread_pid != NULL)
    osThreadFlagsSet(spi_thread_pid, SPI_THREAD_READY_FLAG);
}

// we got data
void HAL_SPI_RxCpltCallback(SPI_HandleTypeDef *hspi) {
  asic_cs_hi();
  notify_SPI_task_on_DMA(hspi);
}

// we sent and got data
void HAL_SPI_TxRxCpltCallback(SPI_HandleTypeDef *hspi) {
  asic_cs_hi();
  notify_SPI_task_on_DMA(hspi);
}

// we sent data
void HAL_SPI_TxCpltCallback(SPI_HandleTypeDef *hspi) {
  asic_cs_hi();
  notify_SPI_task_on_DMA(hspi);
}

void spi_write(uint16_t size, uint8_t *tx_data) {
  spi_thread_pid = osThreadGetId();
  asic_cs_low();
  if (HAL_OK == HAL_SPI_Transmit_DMA(&hspi1, tx_data, size)) {

    uint32_t flags = osThreadFlagsWait(SPI_THREAD_READY_FLAG, osFlagsWaitAny,
                                       SPI_DMA_FLAG_WAIT);

    if (flags == (uint32_t)osErrorTimeout) {
      HAL_SPI_Abort(&hspi1);
    } else {
      s_last_spi_ms = HAL_GetTick();
    }
  }
  // asic_cs_hi();
}

void spi_write_read(uint8_t *tx_data, uint8_t *rx_data, uint16_t size) {
  spi_thread_pid = osThreadGetId();
  asic_cs_low();
  if (HAL_OK == HAL_SPI_TransmitReceive_DMA(&hspi1, tx_data, rx_data, size)) {
    uint32_t flags = osThreadFlagsWait(SPI_THREAD_READY_FLAG, osFlagsWaitAny,
                                       SPI_DMA_FLAG_WAIT);

    if (flags == (uint32_t)osErrorTimeout)
      HAL_SPI_Abort(&hspi1);
    else
      s_last_spi_ms = HAL_GetTick();
  }
  // asic_cs_hi();
}

void spi_read(uint16_t size, uint8_t *rx_data) {
  spi_thread_pid = osThreadGetId();
  asic_cs_low();
  if (HAL_OK == HAL_SPI_Receive_DMA(&hspi1, rx_data, size)) {
    uint32_t flags = osThreadFlagsWait(SPI_THREAD_READY_FLAG, osFlagsWaitAny,
                                       SPI_DMA_FLAG_WAIT);

    if (flags == (uint32_t)osErrorTimeout)
      HAL_SPI_Abort(&hspi1);
    else
      s_last_spi_ms = HAL_GetTick();
  }
  // asic_cs_hi();
}

void print_over_uart(const char *str) {
  //HAL_UART_Transmit(&hlpuart1, (uint8_t *)str, strlen(str), UART_TIME_OUT);
}

#if TIM_EN

void start_timer() { HAL_TIM_Base_Start_IT(&htim3); }

void stop_timer() { HAL_TIM_Base_Stop_IT(&htim3); }

uint32_t get_tim_count_with_reset() {
  uint32_t count = 0;
  count = __HAL_TIM_GetCounter(&htim3);
  __HAL_TIM_SetCounter(&htim3, 0);
  return (count);
}

#endif

/* Busy wait: the RTOS tick (1 ms) is far too coarse for tREADY. */
static void delay_us(uint32_t us) {
  CoreDebug->DEMCR |= CoreDebug_DEMCR_TRCENA_Msk;
  DWT->CTRL |= DWT_CTRL_CYCCNTENA_Msk;
  const uint32_t start = DWT->CYCCNT;
  const uint32_t cycles = (SystemCoreClock / 1000000U) * us;
  while ((DWT->CYCCNT - start) < cycles) {
  }
}

/**
 * @brief Wake the whole chain from any state, including core sleep
 *
 * One CS pulse per IC with tWAKE (500 us max) between them, about 2 ms per IC.
 * Needed at power-up, and when the chain may have been reset or gone to sleep.
 * @param total_ic
 */
void asic_wakeup_from_sleep(uint8_t total_ic) {
  for (uint8_t ic = 0; ic < total_ic; ic++) {
    asic_cs_low();
    osDelay(WAKEUP_DELAY);
    asic_cs_hi();
    osDelay(WAKEUP_DELAY);
  }
  s_last_spi_ms = HAL_GetTick();
  s_chain_awake = true;
}

/**
 * @brief Make sure the chain is listening. Call it before any 6830 transfer.
 *
 * The 6830 has two timeouts, and this does only what the time since the last
 * transfer calls for:
 *  - under 3 ms: the isoSPI ports are still on, nothing to do
 *  - the ports turn off after tIDLE (4.3 ms min) without traffic. The ADCs keep
 *    running; one short pulse per IC (tREADY, 10 us max) turns the ports on
 *  - the core sleeps after tSLEEP (1.8 s min) without a valid command: full wake
 * The measurement loop (bms_safety_task) keeps the core awake by itself.
 * @param total_ic
 */
void asic_wakeup(uint8_t total_ic) {
  const uint32_t quiet_ms = HAL_GetTick() - s_last_spi_ms;

  if (!s_chain_awake || quiet_ms >= ASIC_CORE_SLEEP_MS) {
    asic_wakeup_from_sleep(total_ic);
    return;
  }
  if (quiet_ms < ASIC_PORT_IDLE_MS) {
    return;
  }
  for (uint8_t ic = 0; ic < total_ic; ic++) {
    asic_cs_low();
    delay_us(ASIC_PORT_READY_US);
    asic_cs_hi();
    delay_us(ASIC_PORT_READY_US);
  }
  s_last_spi_ms = HAL_GetTick();
}
