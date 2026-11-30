#ifndef PCEM4_BOARD_H
#define PCEM4_BOARD_H

#include <stdint.h>
#include <stddef.h>

#include "stm32f429xx.h"
#include "core_cm4.h"

#define BOARD_HSE_HZ        25000000u
#define BOARD_SYSCLK_HZ     180000000u

/* 核心板 D4 蓝色 LED：低电平点亮（3V3 -> R87 1K -> D4 -> R24(0R) -> PD12） */
#define D4_GPIO             GPIOD
#define D4_GPIOEN           RCC_AHB1ENR_GPIODEN
#define D4_PIN              12u

/* 控制台串口：USART1 = PA9(TX) / PA10(RX) -> 核心板 CH340 -> PC 侧 COM6 */
#define CONSOLE_UART        USART1
#define CONSOLE_UARTEN      RCC_APB2ENR_USART1EN
#define CONSOLE_GPIO        GPIOA
#define CONSOLE_GPIOEN      RCC_AHB1ENR_GPIOAEN
#define CONSOLE_TX_PIN      9u
#define CONSOLE_RX_PIN      10u

#define CONSOLE_BAUD        115200u

#endif /* PCEM4_BOARD_H */
