#ifndef CFG_H
#define CFG_H
#include <stdint.h>

#define CFG_MAGIC   0x34484346u      /* 'FCH4' */
#define CFG_VER     1

#define CFG_FLAG_HAVE_CREDS   (1u << 0)
#define CFG_FLAG_OTA_PENDING  (1u << 1)

typedef struct {
	uint32_t magic;
	uint16_t ver;
	uint16_t flags;
	char     ssid[33];
	char     psk[65];
	uint8_t  sec;                /* M2M_WIFI_SEC_* */
	uint8_t  pad[1];
	uint32_t staged_len;         /* OTA image length in staging */
	uint32_t staged_crc;         /* crc32 of staged image       */
	uint32_t rsvd[4];
	uint32_t crc;                /* crc32 over all preceding bytes */
} cfg_t;

/* Load config from flash into *out; returns 1 if valid, 0 if blank/corrupt. */
int  cfg_load(cfg_t *out);
/* Persist *in (recomputes crc). Returns 1 on success. */
int  cfg_save(cfg_t *in);
/* Initialise *c to defaults (no creds). */
void cfg_defaults(cfg_t *c);

#endif
