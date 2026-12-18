/* On-chip SAMD21 flash programming via NVMCTRL.
   The CPU stalls on flash fetch during a page write/erase, so these run fine
   from flash as long as they never touch the rows holding this running code. */
#include "nvm.h"
#include "samd21_regs.h"

static inline void nvm_cmd(uint16_t c)
{
	NVM_CTRLA = (uint16_t)(NVM_CMDEX | c);
	while (!(NVM_INTFLAG & NVM_INT_READY))
		;
}

void nvm_init(void)
{
	NVM_CTRLB |= NVM_CTRLB_MANW;      /* manual page write */
	NVM_INTFLAG = 0xFF;               /* clear flags       */
}

void nvm_erase_row(uint32_t addr)
{
	NVM_ADDR = addr >> 1;             /* half-word address */
	nvm_cmd(NVM_CMD_ER);
}

void nvm_write_page(uint32_t addr, const uint32_t *w16)
{
	volatile uint32_t *p = (volatile uint32_t *)addr;
	int i;
	nvm_cmd(NVM_CMD_PBC);
	for (i = 0; i < 16; i++)
		p[i] = w16[i];                /* fill page buffer   */
	NVM_ADDR = addr >> 1;
	nvm_cmd(NVM_CMD_WP);
}

void nvm_program(uint32_t dest, const uint8_t *data, uint32_t len)
{
	uint32_t off, j;
	uint32_t page[16];
	uint32_t total = (len + FLASH_ROW_SZ - 1) & ~(FLASH_ROW_SZ - 1);

	for (off = 0; off < total; off += FLASH_ROW_SZ)
		nvm_erase_row(dest + off);

	for (off = 0; off < len; off += FLASH_PAGE_SZ) {
		for (j = 0; j < 16; j++) {
			uint32_t b = off + j * 4;
			uint32_t w = 0xFFFFFFFFu;
			if (b < len) {
				w = data[b];
				if (b + 1 < len) w |= (uint32_t)data[b + 1] << 8;
				if (b + 2 < len) w |= (uint32_t)data[b + 2] << 16;
				if (b + 3 < len) w |= (uint32_t)data[b + 3] << 24;
			}
			page[j] = w;
		}
		nvm_write_page(dest + off, page);
	}
}

uint32_t crc32(const uint8_t *data, uint32_t len)
{
	uint32_t crc = 0xFFFFFFFFu;
	uint32_t i;
	int k;
	for (i = 0; i < len; i++) {
		crc ^= data[i];
		for (k = 0; k < 8; k++)
			crc = (crc >> 1) ^ (0xEDB88320u & (-(int32_t)(crc & 1)));
	}
	return ~crc;
}
