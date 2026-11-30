/* PCem-M4: 启动代码（GCC，Cortex-M4F）
 *
 * 向量表 + Reset_Handler + 默认异常处理。外设中断默认落到 Default_Handler，
 * 后续模块用同名强符号覆盖 weak 定义。
 */
#include <stdint.h>
#include "board.h"
#include "uart.h"

extern uint32_t _sidata, _sdata, _edata, _sbss, _ebss;

#define PCEM4_STACK_TOP 0x20030000u
extern int main(void);

void Reset_Handler(void);
void Default_Handler(void);
void SystemInit(void);

void NMI_Handler(void)        __attribute__((weak, alias("Default_Handler")));
void HardFault_Handler(void)  __attribute__((weak, alias("Default_Handler")));
void MemManage_Handler(void)  __attribute__((weak, alias("Default_Handler")));
void BusFault_Handler(void)   __attribute__((weak, alias("Default_Handler")));
void UsageFault_Handler(void) __attribute__((weak, alias("Default_Handler")));
void SVC_Handler(void)        __attribute__((weak, alias("Default_Handler")));
void DebugMon_Handler(void)   __attribute__((weak, alias("Default_Handler")));
void PendSV_Handler(void)     __attribute__((weak, alias("Default_Handler")));
void SysTick_Handler(void)    __attribute__((weak, alias("Default_Handler")));

#define WEAK_IRQ(n) void n##_IRQHandler(void) __attribute__((weak, alias("Default_Handler")));

WEAK_IRQ(WWDG)      WEAK_IRQ(PVD)       WEAK_IRQ(TAMP_STAMP)  WEAK_IRQ(RTC_WKUP)
WEAK_IRQ(FLASH)     WEAK_IRQ(RCC)       WEAK_IRQ(EXTI0)       WEAK_IRQ(EXTI1)
WEAK_IRQ(EXTI2)     WEAK_IRQ(EXTI3)     WEAK_IRQ(EXTI4)       WEAK_IRQ(DMA1_Stream0)
WEAK_IRQ(DMA1_Stream1) WEAK_IRQ(DMA1_Stream2) WEAK_IRQ(DMA1_Stream3) WEAK_IRQ(DMA1_Stream4)
WEAK_IRQ(DMA1_Stream5) WEAK_IRQ(DMA1_Stream6) WEAK_IRQ(ADC)     WEAK_IRQ(CAN1_TX)
WEAK_IRQ(CAN1_RX0)  WEAK_IRQ(CAN1_RX1)  WEAK_IRQ(CAN1_SCE)    WEAK_IRQ(EXTI9_5)
WEAK_IRQ(TIM1_BRK_TIM9) WEAK_IRQ(TIM1_UP_TIM10) WEAK_IRQ(TIM1_TRG_COM_TIM11)
WEAK_IRQ(TIM1_CC)   WEAK_IRQ(TIM2)      WEAK_IRQ(TIM3)        WEAK_IRQ(TIM4)
WEAK_IRQ(I2C1_EV)   WEAK_IRQ(I2C1_ER)   WEAK_IRQ(I2C2_EV)     WEAK_IRQ(I2C2_ER)
WEAK_IRQ(SPI1)      WEAK_IRQ(SPI2)      WEAK_IRQ(USART1)      WEAK_IRQ(USART2)
WEAK_IRQ(USART3)    WEAK_IRQ(EXTI15_10) WEAK_IRQ(RTC_Alarm)   WEAK_IRQ(OTG_FS_WKUP)
WEAK_IRQ(TIM8_BRK_TIM12) WEAK_IRQ(TIM8_UP_TIM13) WEAK_IRQ(TIM8_TRG_COM_TIM14)
WEAK_IRQ(TIM8_CC)   WEAK_IRQ(DMA1_Stream7) WEAK_IRQ(FMC)      WEAK_IRQ(SDIO)
WEAK_IRQ(TIM5)      WEAK_IRQ(SPI3)      WEAK_IRQ(UART4)       WEAK_IRQ(UART5)
WEAK_IRQ(TIM6_DAC)  WEAK_IRQ(TIM7)      WEAK_IRQ(DMA2_Stream0) WEAK_IRQ(DMA2_Stream1)
WEAK_IRQ(DMA2_Stream2) WEAK_IRQ(DMA2_Stream3) WEAK_IRQ(DMA2_Stream4) WEAK_IRQ(ETH)
WEAK_IRQ(ETH_WKUP)  WEAK_IRQ(CAN2_TX)   WEAK_IRQ(CAN2_RX0)    WEAK_IRQ(CAN2_RX1)
WEAK_IRQ(CAN2_SCE)  WEAK_IRQ(OTG_FS)    WEAK_IRQ(DMA2_Stream5) WEAK_IRQ(DMA2_Stream6)
WEAK_IRQ(DMA2_Stream7) WEAK_IRQ(USART6) WEAK_IRQ(I2C3_EV)     WEAK_IRQ(I2C3_ER)
WEAK_IRQ(OTG_HS_EP1_OUT) WEAK_IRQ(OTG_HS_EP1_IN) WEAK_IRQ(OTG_HS_WKUP) WEAK_IRQ(OTG_HS)
WEAK_IRQ(DCMI)      WEAK_IRQ(CRYP)      WEAK_IRQ(HASH_RNG)    WEAK_IRQ(FPU)
WEAK_IRQ(UART7)     WEAK_IRQ(UART8)     WEAK_IRQ(SPI4)        WEAK_IRQ(SPI5)
WEAK_IRQ(SPI6)      WEAK_IRQ(SAI1)      WEAK_IRQ(LCD_TFT)     WEAK_IRQ(LCD_TFT_ERR)
WEAK_IRQ(DMA2D)

__attribute__((section(".isr_vector"), used))
const void *const g_vectors[] = {
    (const void *)PCEM4_STACK_TOP,
    (const void *)Reset_Handler,
    (const void *)NMI_Handler,
    (const void *)HardFault_Handler,
    (const void *)MemManage_Handler,
    (const void *)BusFault_Handler,
    (const void *)UsageFault_Handler,
    0, 0, 0, 0,
    (const void *)SVC_Handler,
    (const void *)DebugMon_Handler,
    0,
    (const void *)PendSV_Handler,
    (const void *)SysTick_Handler,
    (const void *)WWDG_IRQHandler,
    (const void *)PVD_IRQHandler,
    (const void *)TAMP_STAMP_IRQHandler,
    (const void *)RTC_WKUP_IRQHandler,
    (const void *)FLASH_IRQHandler,
    (const void *)RCC_IRQHandler,
    (const void *)EXTI0_IRQHandler,
    (const void *)EXTI1_IRQHandler,
    (const void *)EXTI2_IRQHandler,
    (const void *)EXTI3_IRQHandler,
    (const void *)EXTI4_IRQHandler,
    (const void *)DMA1_Stream0_IRQHandler,
    (const void *)DMA1_Stream1_IRQHandler,
    (const void *)DMA1_Stream2_IRQHandler,
    (const void *)DMA1_Stream3_IRQHandler,
    (const void *)DMA1_Stream4_IRQHandler,
    (const void *)DMA1_Stream5_IRQHandler,
    (const void *)DMA1_Stream6_IRQHandler,
    (const void *)ADC_IRQHandler,
    (const void *)CAN1_TX_IRQHandler,
    (const void *)CAN1_RX0_IRQHandler,
    (const void *)CAN1_RX1_IRQHandler,
    (const void *)CAN1_SCE_IRQHandler,
    (const void *)EXTI9_5_IRQHandler,
    (const void *)TIM1_BRK_TIM9_IRQHandler,
    (const void *)TIM1_UP_TIM10_IRQHandler,
    (const void *)TIM1_TRG_COM_TIM11_IRQHandler,
    (const void *)TIM1_CC_IRQHandler,
    (const void *)TIM2_IRQHandler,
    (const void *)TIM3_IRQHandler,
    (const void *)TIM4_IRQHandler,
    (const void *)I2C1_EV_IRQHandler,
    (const void *)I2C1_ER_IRQHandler,
    (const void *)I2C2_EV_IRQHandler,
    (const void *)I2C2_ER_IRQHandler,
    (const void *)SPI1_IRQHandler,
    (const void *)SPI2_IRQHandler,
    (const void *)USART1_IRQHandler,
    (const void *)USART2_IRQHandler,
    (const void *)USART3_IRQHandler,
    (const void *)EXTI15_10_IRQHandler,
    (const void *)RTC_Alarm_IRQHandler,
    (const void *)OTG_FS_WKUP_IRQHandler,
    (const void *)TIM8_BRK_TIM12_IRQHandler,
    (const void *)TIM8_UP_TIM13_IRQHandler,
    (const void *)TIM8_TRG_COM_TIM14_IRQHandler,
    (const void *)TIM8_CC_IRQHandler,
    (const void *)DMA1_Stream7_IRQHandler,
    (const void *)FMC_IRQHandler,
    (const void *)SDIO_IRQHandler,
    (const void *)TIM5_IRQHandler,
    (const void *)SPI3_IRQHandler,
    (const void *)UART4_IRQHandler,
    (const void *)UART5_IRQHandler,
    (const void *)TIM6_DAC_IRQHandler,
    (const void *)TIM7_IRQHandler,
    (const void *)DMA2_Stream0_IRQHandler,
    (const void *)DMA2_Stream1_IRQHandler,
    (const void *)DMA2_Stream2_IRQHandler,
    (const void *)DMA2_Stream3_IRQHandler,
    (const void *)DMA2_Stream4_IRQHandler,
    (const void *)ETH_IRQHandler,
    (const void *)ETH_WKUP_IRQHandler,
    (const void *)CAN2_TX_IRQHandler,
    (const void *)CAN2_RX0_IRQHandler,
    (const void *)CAN2_RX1_IRQHandler,
    (const void *)CAN2_SCE_IRQHandler,
    (const void *)OTG_FS_IRQHandler,
    (const void *)DMA2_Stream5_IRQHandler,
    (const void *)DMA2_Stream6_IRQHandler,
    (const void *)DMA2_Stream7_IRQHandler,
    (const void *)USART6_IRQHandler,
    (const void *)I2C3_EV_IRQHandler,
    (const void *)I2C3_ER_IRQHandler,
    (const void *)OTG_HS_EP1_OUT_IRQHandler,
    (const void *)OTG_HS_EP1_IN_IRQHandler,
    (const void *)OTG_HS_WKUP_IRQHandler,
    (const void *)OTG_HS_IRQHandler,
    (const void *)DCMI_IRQHandler,
    (const void *)CRYP_IRQHandler,
    (const void *)HASH_RNG_IRQHandler,
    (const void *)FPU_IRQHandler,
};

void Reset_Handler(void)
{
    /* 使能 FPU（CP10/CP11），必须早于任何浮点指令 */
    SCB->CPACR |= (0xFu << 20);
    __DSB();
    __ISB();

    {
        uint32_t *src = &_sidata;
        uint32_t *dst = &_sdata;

        while (dst < &_edata) {
            *dst++ = *src++;
        }
        for (dst = &_sbss; dst < &_ebss; ) {
            *dst++ = 0;
        }
    }

    SystemInit();
    (void)main();
    for (;;) {
    }
}

void Default_Handler(void) __attribute__((naked));
void Default_Handler(void)
{
    __asm volatile ("mov r0, sp\n\t"
                    "b pcem4_fault_handler\n\t");
}

void pcem4_fault_handler(uint32_t *frame);
void pcem4_fault_handler(uint32_t *frame)
{
    /* frame: [0]=R0 [1]=R1 [2]=R2 [3]=R3 [4]=R12 [5]=LR [6]=PC [7]=xPSR */
    uart_printf("\n[FAULT] CFSR=%08x HFSR=%08x MMFAR=%08x BFAR=%08x\n",
                (unsigned)SCB->CFSR, (unsigned)SCB->HFSR,
                (unsigned)SCB->MMFAR, (unsigned)SCB->BFAR);
    uart_printf("[FAULT] R0=%08x R1=%08x R2=%08x R3=%08x R12=%08x LR=%08x PC=%08x xPSR=%08x\n",
                (unsigned)frame[0], (unsigned)frame[1], (unsigned)frame[2], (unsigned)frame[3],
                (unsigned)frame[4], (unsigned)frame[5], (unsigned)frame[6], (unsigned)frame[7]);
    for (;;) {
        __asm volatile ("nop");
    }
}
