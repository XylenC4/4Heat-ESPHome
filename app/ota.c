/* OTA over Wi-Fi: stream the raw POST /ota body into the staging flash region
   incrementally, record length+crc in config, set OTA_PENDING, reboot.
   The bootloader then copies staging -> app and clears the flag. */
#include <stdint.h>
#include "nvm.h"
#include "cfg.h"
#include "flash_map.h"
#include "samd21_regs.h"
#include "dbg.h"
#include "ota_check.h"
#include "scanlog.h"

static uint32_t g_off;                    /* bytes flushed to staging */
static uint32_t g_total;
static uint32_t g_row32[FLASH_ROW_SZ/4];  /* 256-byte row, word aligned */
static uint16_t g_fill;
static uint8_t  g_active;

static uint8_t *g_row = (uint8_t *)g_row32;

static void flush_row(void)
{
	int p;
	if (g_fill == 0) return;
	while (g_fill < FLASH_ROW_SZ) g_row[g_fill++] = 0xFF;   /* pad */
	if (g_off + FLASH_ROW_SZ <= STAGE_MAX) {
		nvm_erase_row(STAGE_BASE + g_off);
		for (p = 0; p < (int)FLASH_ROW_SZ; p += FLASH_PAGE_SZ)
			nvm_write_page(STAGE_BASE + g_off + p, (const uint32_t *)(g_row + p));
	}
	g_off += FLASH_ROW_SZ;
	g_fill = 0;
}

void ota_begin(uint32_t total)
{
	g_off = 0; g_fill = 0; g_total = total;
	g_active = total != 0 && total <= STAGE_MAX;   /* else: ignore the body */
	scanlog_upload(g_active ? (total + FLASH_ROW_SZ - 1u) & ~(FLASH_ROW_SZ - 1u) : 0);   /* shares the staging flash */
	MB.d1 = total;
	mb_log(g_active ? "ota: begin" : "ota: bad size");
}

void ota_feed(const uint8_t *data, uint32_t n)
{
	uint32_t i;
	if (!g_active) return;
	for (i = 0; i < n; i++) {
		g_row[g_fill++] = data[i];
		if (g_fill == FLASH_ROW_SZ) flush_row();
	}
	MB.d2 = g_off + g_fill;
}

/* 1 = staged, reboot to apply it; 0 = rejected, nothing changed. */
int ota_finalize(void)
{
	cfg_t c;
	uint32_t crc;
	const uint32_t *vt = (const uint32_t *)STAGE_BASE;
	if (!g_active) return 0;
	flush_row();
	if (!ota_image_ok(vt[0], vt[1], g_total)) {
		g_active = 0;
		mb_log("ota: not an app image, rejected");
		return 0;
	}
	crc = crc32((const uint8_t *)STAGE_BASE, g_total);
	cfg_load(&c);
	c.flags     |= CFG_FLAG_OTA_PENDING;
	c.staged_len = g_total;
	c.staged_crc = crc;
	cfg_save(&c);
	g_active = 0;
	mb_log("ota: staged, rebooting");
	return 1;
}

const char *ota_http_page(void)
{
	return
	"<h2>Firmware update</h2>"
	"<p style='font-size:13px;color:#666'>Upload an app image (.bin). The module "
	"checks that it is an app image, then reboots and applies it. If the upload is incomplete it is ignored.</p>"
	"<input type=password id=p placeholder='Upload password'>"
	"<input type=file id=f accept='.bin'>"
	"<button onclick='u()'>Upload &amp; apply</button><p id=s></p>"
	"<input type=password id=w placeholder='New password (8-32 characters, no spaces)'>"
	"<button onclick='c()'>Set password</button>"
	"<p><a href='/'>&larr; Back</a></p>"
	"<script>var $=i=>document.getElementById(i),m=t=>$('s').innerText=t;"
	"function r(u,h,b){h['X-OTA-Password']=$('p').value;"
	"fetch(u,{method:'POST',headers:h,body:b}).then(x=>x.text()).then(m).catch(e=>m('Failed: '+e.message))}"
	"function u(){var f=$('f').files[0];if(f){m('Uploading '+f.size+' bytes...');r('/ota',{},f)}}"
	"function c(){r('/ota-password',{'X-OTA-New':$('w').value})}</script>";
}
