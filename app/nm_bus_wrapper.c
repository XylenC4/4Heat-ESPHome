/* Bare-metal nm_bus_wrapper: raw SERCOM2 SPI master on PA12/13/15, software CS on PA14. */
#include "common/include/nm_common.h"
#include "bsp/include/nm_bsp.h"
#include "bus_wrapper/include/nm_bus_wrapper.h"
#include "samd21_regs.h"

#define NM_BUS_MAX_TRX_SZ 256

tstrNmBusCapabilities egstrNmBusCapabilities = { NM_BUS_MAX_TRX_SZ };

static void clocks_and_sercom_init(void)
{
	/* OSC8M -> 8 MHz (PRESC = 0) */
	SYSCTRL_OSC8M &= ~(0x3u << 8);

	/* APBC clock + GCLK0 to SERCOM2 core */
	PM_APBCMASK |= PM_APBCMASK_SERCOM2;
	GCLK_CLKCTRL = (uint16_t)(GCLK_ID_SERCOM2_CORE | (0u << 8) | (1u << 14));
	while (GCLK_STATUS & GCLK_SYNCBUSY_BIT)
		;

	/* SPI pin mux: PA12 MOSI, PA13 SCK, PA15 MISO -> peripheral function C */
	PA_PINCFG(12) = PINCFG_PMUXEN;
	PA_PINCFG(13) = PINCFG_PMUXEN;
	PA_PINCFG(15) = PINCFG_PMUXEN | PINCFG_INEN;
	PA_PMUX(6) = (PMUX_FUNC_C) | (PMUX_FUNC_C << 4);          /* PA12 (even), PA13 (odd) */
	PA_PMUX(7) = (uint8_t)((PA_PMUX(7) & 0x0F) | (PMUX_FUNC_C << 4)); /* PA15 (odd); PA14 (even) stays GPIO */

	/* CS = PA14, software driven, idle high */
	PA_PINCFG(14) = 0;
	PA_DIRSET = PIN_CS_BIT;
	PA_OUTSET = PIN_CS_BIT;

	/* SERCOM2 SPI master, mode 0, MSB first, mux D (DOPO=0, DIPO=3) */
	S2_CTRLA = SPI_CTRLA_SWRST;
	while (S2_SYNCBUSY & SPI_SYNCBUSY_SWRST)
		;
	S2_CTRLA = SPI_CTRLA_MODE_MASTER | SPI_CTRLA_DOPO(0) | SPI_CTRLA_DIPO(3) | SPI_CTRLA_DORD_MSB;
	S2_CTRLB = SPI_CTRLB_RXEN | SPI_CTRLB_CHSIZE8;
	while (S2_SYNCBUSY & SPI_SYNCBUSY_CTRLB)
		;
	S2_BAUD = 3;   /* 8 MHz / (2*(3+1)) = 1 MHz SCK */
	S2_CTRLA |= SPI_CTRLA_ENABLE;
	while (S2_SYNCBUSY & SPI_SYNCBUSY_ENABLE)
		;
}

sint8 spi_rw(uint8 *pu8Mosi, uint8 *pu8Miso, uint16 u16Sz)
{
	uint8 u8Dummy = 0;
	uint8 skipMosi = 0, skipMiso = 0;

	if (((pu8Mosi == NULL) && (pu8Miso == NULL)) || (u16Sz == 0))
		return M2M_ERR_INVALID_ARG;

	if (!pu8Mosi) { pu8Mosi = &u8Dummy; skipMosi = 1; }
	if (!pu8Miso) { pu8Miso = &u8Dummy; skipMiso = 1; }

	PA_OUTCLR = PIN_CS_BIT;
	while (u16Sz--) {
		while (!(S2_INTFLAG & SPI_INTFLAG_DRE))
			;
		S2_DATA = *pu8Mosi;
		while (!(S2_INTFLAG & SPI_INTFLAG_RXC))
			;
		*pu8Miso = (uint8)S2_DATA;
		if (!skipMosi) pu8Mosi++;
		if (!skipMiso) pu8Miso++;
	}
	PA_OUTSET = PIN_CS_BIT;
	return M2M_SUCCESS;
}

sint8 nm_bus_init(void *pvinit)
{
	(void)pvinit;
	clocks_and_sercom_init();
	nm_bsp_reset();
	nm_bsp_sleep(1);
	return M2M_SUCCESS;
}

sint8 nm_bus_ioctl(uint8 u8Cmd, void *pvParameter)
{
	if (u8Cmd == NM_BUS_IOCTL_RW) {
		tstrNmSpiRw *p = (tstrNmSpiRw *)pvParameter;
		return spi_rw(p->pu8InBuf, p->pu8OutBuf, p->u16Sz);
	}
	return -1;
}

sint8 nm_bus_deinit(void)        { return M2M_SUCCESS; }
sint8 nm_bus_reinit(void *cfg)   { (void)cfg; return M2M_SUCCESS; }
