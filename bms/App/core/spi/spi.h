#ifndef SPI_H
#define SPI_H

#include "bms_board.h"
#include "main.h"
#include "stm32g4xx_hal.h"
#include "stm32g4xx_hal_spi.h"
#include "stm32g4xx_hal_tim.h"
#include "stm32g4xx_it.h"
#include <stdbool.h>
#include <stdint.h>

#define WAKEUP_DELAY 1 /* BMS ic wakeup delay  */
/* ADBMS6830 timeouts, with margin (see asic_wakeup()) */
#define ASIC_PORT_IDLE_MS 3U     /* isoSPI ports turn off after 4.3 ms min */
#define ASIC_CORE_SLEEP_MS 1500U /* core sleeps after 1.8 s min */
#define ASIC_PORT_READY_US 20U   /* tREADY is 10 us max */
#define TIM_EN 1

#define SPI_TIME_OUT HAL_MAX_DELAY
#define UART_TIME_OUT HAL_MAX_DELAY
#define I2C_TIME_OUT HAL_MAX_DELAY

#define SPI_THREAD_READY_FLAG 0x0911
#define SPI_DMA_FLAG_WAIT 5

extern ADC_HandleTypeDef hadc1;
extern I2C_HandleTypeDef hi2c1;
extern I2C_HandleTypeDef hi2c3;
extern SPI_HandleTypeDef hspi1;
extern SPI_HandleTypeDef hspi5;
// extern UART_HandleTypeDef hlpuart1;
extern TIM_HandleTypeDef htim3;

/* 6822 chip select comes from the board preset (App/config/bms_board.h) */
#define CS_PIN BMS_ASIC_CS_PIN
#define GPIO_PORT BMS_ASIC_CS_PORT

void delay(uint32_t ms);

void asic_cs_low(void);

void asic_cs_hi(void);

void spi_write(uint16_t size, uint8_t *tx_data);

void spi_write_read(uint8_t *tx_data, uint8_t *rx_data, uint16_t size);

void spi_read(uint16_t size, uint8_t *rx_data);

void start_timer(void);

void stop_timer(void);

uint32_t get_tim_count_with_reset(void);

void asic_wakeup(uint8_t total_ic);

void asic_wakeup_from_sleep(uint8_t total_ic);

void print_over_uart(const char *str);

#endif
/** @}*/
/** @}*/
