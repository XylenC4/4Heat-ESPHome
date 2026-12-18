#include <string.h>
#include "cfg.h"
#include "nvm.h"
#include "flash_map.h"

#define CFG_FLASH ((const cfg_t *)CONFIG_BASE)

void cfg_defaults(cfg_t *c)
{
	memset(c, 0, sizeof(*c));
	c->magic = CFG_MAGIC;
	c->ver   = CFG_VER;
	c->flags = 0;
	c->sec   = 1;                /* M2M_WIFI_SEC_OPEN placeholder */
}

static uint32_t cfg_crc(const cfg_t *c)
{
	return crc32((const uint8_t *)c, sizeof(cfg_t) - sizeof(uint32_t));
}

int cfg_load(cfg_t *out)
{
	const cfg_t *f = CFG_FLASH;
	if (f->magic != CFG_MAGIC || f->ver != CFG_VER) {
		cfg_defaults(out);
		return 0;
	}
	memcpy(out, f, sizeof(cfg_t));
	if (out->crc != cfg_crc(out)) {
		cfg_defaults(out);
		return 0;
	}
	return 1;
}

int cfg_save(cfg_t *in)
{
	in->magic = CFG_MAGIC;
	in->ver   = CFG_VER;
	in->crc   = cfg_crc(in);
	nvm_program(CONFIG_BASE, (const uint8_t *)in, sizeof(cfg_t));
	return memcmp((const void *)CONFIG_BASE, in, sizeof(cfg_t)) == 0;
}
