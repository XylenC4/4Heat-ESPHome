/* Minimal SAMD21G18A register access for the WINC flash dumper (no CMSIS/ASF). */
#ifndef SAMD21_REGS_H
#define SAMD21_REGS_H
#include <stdint.h>

#define REG32(a)  (*(volatile uint32_t *)(a))
#define REG16(a)  (*(volatile uint16_t *)(a))
#define REG8(a)   (*(volatile uint8_t  *)(a))

/* ---- SYSCTRL (OSC8M) ---- */
#define SYSCTRL_BASE   0x40000800UL
#define SYSCTRL_OSC8M  REG32(SYSCTRL_BASE + 0x20)   /* PRESC[9:8], ENABLE b1, ONDEMAND b7 */

/* ---- Power Manager ---- */
#define PM_BASE        0x40000400UL
#define PM_APBCMASK    REG32(PM_BASE + 0x20)
#define PM_APBCMASK_SERCOM2  (1u << 4)

/* ---- GCLK ---- */
#define GCLK_BASE      0x40000C00UL
#define GCLK_STATUS    REG8 (GCLK_BASE + 0x01)       /* SYNCBUSY b7 */
#define GCLK_CLKCTRL   REG16(GCLK_BASE + 0x02)       /* ID[5:0], GEN[11:8], CLKEN b14 */
#define GCLK_SYNCBUSY_BIT  0x80
#define GCLK_ID_SERCOM2_CORE  0x16

/* ---- PORT (PA = group0 @ +0x00, PB = group1 @ +0x80) ---- */
#define PORT_BASE      0x41004400UL
#define PA_DIRSET      REG32(PORT_BASE + 0x00 + 0x08)
#define PA_DIRCLR      REG32(PORT_BASE + 0x00 + 0x04)
#define PA_OUTSET      REG32(PORT_BASE + 0x00 + 0x18)
#define PA_OUTCLR      REG32(PORT_BASE + 0x00 + 0x14)
#define PA_IN          REG32(PORT_BASE + 0x00 + 0x20)
#define PA_PMUX(n)     REG8 (PORT_BASE + 0x00 + 0x30 + (n))
#define PA_PINCFG(n)   REG8 (PORT_BASE + 0x00 + 0x40 + (n))
#define PB_DIRSET      REG32(PORT_BASE + 0x80 + 0x08)
#define PB_OUTSET      REG32(PORT_BASE + 0x80 + 0x18)
#define PB_OUTCLR      REG32(PORT_BASE + 0x80 + 0x14)

#define PINCFG_PMUXEN  (1u << 0)
#define PINCFG_INEN    (1u << 1)
#define PMUX_FUNC_C    0x2

/* ---- SERCOM2 SPI (WINC host link) ---- */
#define SERCOM2_BASE   0x42001000UL
#define S2_CTRLA       REG32(SERCOM2_BASE + 0x00)
#define S2_CTRLB       REG32(SERCOM2_BASE + 0x04)
#define S2_BAUD        REG8 (SERCOM2_BASE + 0x0C)
#define S2_INTFLAG     REG8 (SERCOM2_BASE + 0x18)
#define S2_STATUS      REG16(SERCOM2_BASE + 0x1A)
#define S2_SYNCBUSY    REG32(SERCOM2_BASE + 0x1C)
#define S2_DATA        REG32(SERCOM2_BASE + 0x28)

#define SPI_CTRLA_SWRST    (1u << 0)
#define SPI_CTRLA_ENABLE   (1u << 1)
#define SPI_CTRLA_MODE_MASTER (0x3u << 2)
#define SPI_CTRLA_DOPO(x)  (((x) & 0x3u) << 16)   /* note: field at [17:16] */
#define SPI_CTRLA_DIPO(x)  (((x) & 0x3u) << 20)   /* field at [21:20] */
#define SPI_CTRLA_DORD_MSB (0u << 30)
#define SPI_CTRLB_RXEN     (1u << 17)
#define SPI_CTRLB_CHSIZE8  (0u << 0)
#define SPI_SYNCBUSY_ENABLE (1u << 1)
#define SPI_SYNCBUSY_SWRST  (1u << 0)
#define SPI_SYNCBUSY_CTRLB  (1u << 2)
#define SPI_INTFLAG_DRE    (1u << 0)
#define SPI_INTFLAG_TXC    (1u << 1)
#define SPI_INTFLAG_RXC    (1u << 2)

/* WINC control pins (SAMW25 internal wiring) */
#define PIN_RESET_BIT    (1u << 27)   /* PA27 */
#define PIN_CHIP_EN_BIT  (1u << 28)   /* PA28 */
#define PIN_WAKE_BIT     (1u << 8)    /* PB08 */
#define PIN_CS_BIT       (1u << 14)   /* PA14 */
#define PIN_IRQ_BIT      (1u << 9)    /* PB09  WINC IRQ (active low) */

/* ---- PORT group1 (PB) input ---- */
#define PB_IN            REG32(PORT_BASE + 0x80 + 0x20)
#define PB_DIRCLR        REG32(PORT_BASE + 0x80 + 0x04)
#define PB_PINCFG(n)     REG8 (PORT_BASE + 0x80 + 0x40 + (n))

/* ---- NVMCTRL (on-chip flash programming) ---- */
#define NVMCTRL_BASE   0x41004000UL
#define NVM_CTRLA      REG16(NVMCTRL_BASE + 0x00)
#define NVM_CTRLB      REG32(NVMCTRL_BASE + 0x04)
#define NVM_INTFLAG    REG8 (NVMCTRL_BASE + 0x14)
#define NVM_STATUS     REG16(NVMCTRL_BASE + 0x18)
#define NVM_ADDR       REG32(NVMCTRL_BASE + 0x1C)
#define NVM_CTRLB_MANW (1u << 7)
#define NVM_INT_READY  (1u << 0)
#define NVM_CMDEX      0xA500u
#define NVM_CMD_ER     0x02u    /* erase row (256 B)       */
#define NVM_CMD_WP     0x04u    /* write page (64 B)       */
#define NVM_CMD_PBC    0x44u    /* page buffer clear       */
#define FLASH_PAGE_SZ  64u
#define FLASH_ROW_SZ   256u

/* ---- GCLK generator control (used to clock the WDT) ---- */
#define GCLK_GENCTRL       REG32(GCLK_BASE + 0x04)
#define GCLK_GENDIV        REG32(GCLK_BASE + 0x08)
#define GCLK_SRC_OSCULP32K 0x03u
#define GCLK_ID_WDT        0x03u

/* ---- PM APBA clock gate + reset cause ---- */
#define PM_APBAMASK     REG32(PM_BASE + 0x14)
#define PM_APBAMASK_WDT (1u << 4)
#define PM_RCAUSE       REG8 (PM_BASE + 0x38)
#define PM_RCAUSE_POR   (1u << 0)   /* power-on                       */
#define PM_RCAUSE_BOD12 (1u << 1)
#define PM_RCAUSE_BOD33 (1u << 2)
#define PM_RCAUSE_EXT   (1u << 4)   /* external (reset pin / button)  */
#define PM_RCAUSE_WDT   (1u << 5)   /* watchdog                       */
#define PM_RCAUSE_SYST  (1u << 6)   /* system reset request (reboot)  */

/* ---- Watchdog ---- */
#define WDT_BASE        0x40001000UL
#define WDT_CTRL        REG8 (WDT_BASE + 0x00)
#define WDT_CONFIG      REG8 (WDT_BASE + 0x01)
#define WDT_STATUS      REG8 (WDT_BASE + 0x07)
#define WDT_CLEAR       REG8 (WDT_BASE + 0x08)
#define WDT_CTRL_ENABLE (1u << 1)
#define WDT_SYNCBUSY    (1u << 7)
#define WDT_CLEAR_KEY   0xA5u
#define WDT_PER_8192    0x0Au       /* 8192 cycles @ ~1024 Hz ~ 8 s   */

/* ---- SysTick (core, polled) ---- */
#define SYST_CSR   REG32(0xE000E010)
#define SYST_RVR   REG32(0xE000E014)
#define SYST_CVR   REG32(0xE000E018)
#define SYST_CSR_ENABLE    (1u << 0)
#define SYST_CSR_CLKSOURCE (1u << 2)
#define SYST_CSR_COUNTFLAG (1u << 16)

/* ---- NVIC ---- */
#define NVIC_ISER  REG32(0xE000E100)
#define NVIC_ICER  REG32(0xE000E180)

/* ---- SERCOM4 as USART (stove link, PB10 = TX/PAD2, PB11 = RX/PAD3, mux D) ---- */
#define PM_APBCMASK_SERCOM4   (1u << 6)
#define GCLK_ID_SERCOM4_CORE  0x18
#define SERCOM4_IRQn          13
#define PB_PMUX(n)     REG8 (PORT_BASE + 0x80 + 0x30 + (n))
#define PMUX_FUNC_D    0x3
#define SERCOM4_BASE   0x42001800UL
#define U4_CTRLA       REG32(SERCOM4_BASE + 0x00)
#define U4_CTRLB       REG32(SERCOM4_BASE + 0x04)
#define U4_BAUD        REG16(SERCOM4_BASE + 0x0C)
#define U4_INTENCLR    REG8 (SERCOM4_BASE + 0x14)
#define U4_INTENSET    REG8 (SERCOM4_BASE + 0x16)
#define U4_INTFLAG     REG8 (SERCOM4_BASE + 0x18)
#define U4_STATUS      REG16(SERCOM4_BASE + 0x1A)
#define U4_SYNCBUSY    REG32(SERCOM4_BASE + 0x1C)
#define U4_DATA        REG16(SERCOM4_BASE + 0x28)
#define U_CTRLA_SWRST     (1u << 0)
#define U_CTRLA_ENABLE    (1u << 1)
#define U_CTRLA_MODE_INT  (1u << 2)      /* USART, internal clock */
#define U_CTRLA_TXPO(x)   ((uint32_t)(x) << 16)
#define U_CTRLA_RXPO(x)   ((uint32_t)(x) << 20)
#define U_CTRLA_DORD      (1u << 30)     /* LSB first */
#define U_CTRLB_TXEN      (1u << 16)
#define U_CTRLB_RXEN      (1u << 17)
#define U_INT_DRE         (1u << 0)
#define U_INT_TXC         (1u << 1)
#define U_INT_RXC         (1u << 2)
#define U_STATUS_ERRS     0x0007u        /* PERR | FERR | BUFOVF (write 1 to clear) */

/* ---- TCC0 / TCC1 (LED PWM: PA05 = TCC0 WO1, PA06 = TCC1 WO0, PA07 = TCC1 WO1, mux E) ---- */
#define PM_APBCMASK_TCC0      (1u << 8)
#define PM_APBCMASK_TCC1      (1u << 9)
#define GCLK_ID_TCC0_TCC1     0x1A
#define PA_PMUX_FUNC_E        0x4
#define TCC0_BASE             0x42002000UL
#define TCC1_BASE             0x42002400UL
#define TCC_CTRLA(b)          REG32((b) + 0x00)
#define TCC_SYNCBUSY(b)       REG32((b) + 0x08)
#define TCC_DRVCTRL(b)        REG32((b) + 0x18)
#define TCC_WAVE(b)           REG32((b) + 0x3C)
#define TCC_PER(b)            REG32((b) + 0x40)
#define TCC_CC(b, n)          REG32((b) + 0x44 + 4u * (n))
#define TCC_CTRLA_SWRST       (1u << 0)
#define TCC_CTRLA_ENABLE      (1u << 1)
#define TCC_WAVE_NPWM         0x2u
#define TCC_DRVCTRL_INVEN(n)  (1u << (16 + (n)))

#endif
