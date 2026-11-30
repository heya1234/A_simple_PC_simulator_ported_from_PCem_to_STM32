/* PCem-M4: 时钟与 FPU 初始化
 *
 * HSE 25 MHz -> PLL(M=15, N=216, P=2, Q=4) -> SYSCLK 180 MHz
 * AHB = 180 MHz, APB1 = 45 MHz, APB2 = 90 MHz
 */
#include "board.h"

uint32_t SystemCoreClock = 16000000u;

void SystemInit(void)
{
    SCB->CPACR |= (0xFu << 20);
    __DSB();
    __ISB();

    RCC->CR |= RCC_CR_HSEON;
    while (!(RCC->CR & RCC_CR_HSERDY)) {
    }

    RCC->CR &= ~RCC_CR_PLLON;
    while (RCC->CR & RCC_CR_PLLRDY) {
    }

    RCC->PLLCFGR =
        (15u  << RCC_PLLCFGR_PLLM_Pos) |
        (216u << RCC_PLLCFGR_PLLN_Pos) |
        (0u   << RCC_PLLCFGR_PLLP_Pos) |   /* P = 2 */
        (4u   << RCC_PLLCFGR_PLLQ_Pos) |
        RCC_PLLCFGR_PLLSRC_HSE;

    RCC->APB1ENR |= RCC_APB1ENR_PWREN;
    (void)RCC->APB1ENR;

    PWR->CR &= ~PWR_CR_VOS;
    PWR->CR |= PWR_CR_VOS;                 /* VOS = 11b, Scale 1 */

    RCC->CR |= RCC_CR_PLLON;
    while (!(RCC->CR & RCC_CR_PLLRDY)) {
    }

    /* 180 MHz 需要 Over-drive */
    PWR->CR |= PWR_CR_ODEN;
    while (!(PWR->CSR & PWR_CSR_ODRDY)) {
    }
    PWR->CR |= PWR_CR_ODSWEN;
    while (!(PWR->CSR & PWR_CSR_ODSWRDY)) {
    }

    FLASH->ACR = FLASH_ACR_LATENCY_5WS | FLASH_ACR_PRFTEN |
                 FLASH_ACR_ICEN | FLASH_ACR_DCEN;

    RCC->CFGR = RCC_CFGR_HPRE_DIV1 | RCC_CFGR_PPRE1_DIV4 |
                RCC_CFGR_PPRE2_DIV2 | RCC_CFGR_SW_PLL;
    while ((RCC->CFGR & RCC_CFGR_SWS) != RCC_CFGR_SWS_PLL) {
    }

    SystemCoreClock = BOARD_SYSCLK_HZ;
}

uint32_t sysclk_hz(void)
{
    return SystemCoreClock;
}
