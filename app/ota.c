/* Firmware upload: stream the raw POST /ota body into the slot that is not
   running, check it there and make it the one to start (slot.h). With a
   bootloader from before 1.11.0 (no mark) it goes to the old staging area and
   the bootloader copies it. */
#include <stdint.h>
#include <string.h>
#include "nvm.h"
#include "cfg.h"
#include "slot.h"
#include "sha256.h"
#include "samd21_regs.h"
#include "dbg.h"
#include "ota_check.h"
#include "scanlog.h"
#include "wifilog.h"
#include "wdt.h"

#define SLOT_SHIFT (STAGE_BASE - APP_BASE)

static uint32_t g_off;                    /* bytes flushed to flash */
static uint32_t g_total;
static uint32_t g_base;                   /* where the upload goes */
static uint32_t g_row32[FLASH_ROW_SZ/4];  /* 256-byte row, word aligned */
static uint16_t g_fill;
static uint8_t  g_active;

extern const volatile uint32_t g_boot_mark;   /* flash.ld.in: 0x1C, in the bootloader */
extern void (* const g_vectors[])(void);

static uint8_t *g_row = (uint8_t *)g_row32;

static int two_slots(void) { return g_boot_mark == BOOT_MARK || g_boot_mark == BOOT_MARK3; }
static uint32_t slot_max(void) { return g_boot_mark == BOOT_MARK3 ? APP_MAX : APP_MAX_OLD; }   /* what the bootloader checks */
static int own_slot(void)  { return (uint32_t)g_vectors >= STAGE_BASE; }

static void flush_row(void)
{
	int p;
	if (g_fill == 0) return;
	while (g_fill < FLASH_ROW_SZ) g_row[g_fill++] = 0xFF;   /* pad */
	if (g_off + FLASH_ROW_SZ <= slot_max()) {
		nvm_erase_row(g_base + g_off);
		for (p = 0; p < (int)FLASH_ROW_SZ; p += FLASH_PAGE_SZ)
			nvm_write_page(g_base + g_off + p, (const uint32_t *)(g_row + p));
	}
	g_off += FLASH_ROW_SZ;
	g_fill = 0;
}

void ota_begin(uint32_t total)
{
	slotrec_t r;
	int t = !own_slot();
	g_off = 0; g_fill = 0; g_total = total;
	g_base = two_slots() ? SLOT_ADDR(t) : STAGE_OLD;
	g_active = total != 0 && total <= slot_max();   /* else: ignore the body */
	if (g_active && two_slots()) {
		slot_load(&r);
		if (r.valid & (1u << t)) { r.valid &= (uint8_t)~(1u << t); slot_save(&r); }   /* the version kept there is gone now */
	}
	scanlog_upload(g_active ? g_base + ((total + FLASH_ROW_SZ - 1u) & ~(FLASH_ROW_SZ - 1u)) : 0);   /* old staging area: may reach the list */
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

/* The words of the image that hold an address of its own, from the table. */
typedef struct { const uint8_t *t, *end; uint32_t at; } iter_t;

static uint32_t next(iter_t *i)           /* byte offset, or 0xFFFFFFFF at the end */
{
	while (i->t < i->end && *i->t) {
		uint8_t g = *i->t++;
		if (g != 255) return i->at += 4u * g;
		i->at += 4u * 254u;
	}
	return 0xFFFFFFFFu;
}

/* Go through the upload row by row. write: change the addresses for BOOT1.
   Otherwise calculate the SHA-256 of the file as it was, that is with the
   changes (shift) taken back: right only if all of it was received, stored and
   changed correctly. */
static int walk(uint32_t img, uint32_t tab, int write, uint32_t shift)
{
	iter_t it = { (const uint8_t *)(g_base + img), (const uint8_t *)(g_base + img + tab), 0 };
	uint32_t off, p = next(&it), end = g_total - 32u;
	sha256_t s;
	uint8_t h[32];
	sha256_init(&s);
	for (off = 0; off < end; off += FLASH_ROW_SZ) {
		int hit = 0;
		wdt_kick();
		memcpy(g_row32, (const void *)(g_base + off), FLASH_ROW_SZ);
		for (; p < off + FLASH_ROW_SZ; p = next(&it)) {
			uint32_t *w = &g_row32[(p - off) / 4u];
			if (p >= img) return 0;
			if (!write) { *w -= shift; continue; }
			if (*w < APP_BASE || *w > APP_BASE + img + 1u) return 0;
			*w += SLOT_SHIFT; hit = 1;
		}
		if (hit) nvm_program(g_base + off, g_row, FLASH_ROW_SZ);
		if (!write) sha256_add(&s, g_row, end - off < FLASH_ROW_SZ ? end - off : FLASH_ROW_SZ);
	}
	if (write) return 1;
	sha256_end(&s, h);
	return !memcmp(h, (const void *)(g_base + end), sizeof(h));
}

static int check(int foot)
{
	const uint32_t *vt = (const uint32_t *)g_base, *f = (const uint32_t *)(g_base + g_total - FOOT_LEN);
	int b = g_base == STAGE_BASE;
	if (!ota_image_ok(vt[0], vt[1], g_total)) return 0;
	if (!foot) return 1;
	if ((g_total & 3u) || f[0] != FOOT_MAGIC || (f[1] & 3u) || f[1] > g_total || f[2] > g_total ||
	    f[1] + f[2] + FOOT_LEN != g_total) return 0;
	if (b && !walk(f[1], f[2], 1, 0)) return 0;
	return walk(f[1], f[2], 0, b ? SLOT_SHIFT : 0);
}

int ota_own_slot(void) { return own_slot(); }

/* WLR_UPDATE0/1 = reboot to start it (in that slot); 0 = rejected, the running firmware stays. */
int ota_finalize(void)
{
	cfg_t c;
	slotrec_t r;
	int own = own_slot(), foot;
	if (!g_active) return 0;
	g_active = 0;
	flush_row();
	foot = ((const uint32_t *)g_base)[7] == FILE_MARK;
	if (!check(foot)) {
		mb_log("ota: rejected");
		return 0;
	}
	wdt_kick();
	if (two_slots() && (foot || own)) {
		slot_load(&r);
		r.crc[own] = crc32((const uint8_t *)SLOT_ADDR(own), slot_max());   /* again: an older firmware may have counted 95 KiB */
		wdt_kick();
		r.crc[!own] = crc32((const uint8_t *)SLOT_ADDR(!own), slot_max());
		r.valid  = 3;
		r.active = (uint8_t)!own;
		r.trial  = (uint8_t)foot;         /* an older firmware could not confirm */
		slot_save(&r);
	} else {                              /* the bootloader copies it to BOOT0 */
		cfg_load(&c);
		c.flags     |= CFG_FLAG_OTA_PENDING;
		c.staged_len = g_total;
		c.staged_crc = crc32((const uint8_t *)g_base, g_total);
		cfg_save(&c);
	}
	BC.presses = 0; BC.crashes = 0;       /* those of this version do not count for the new one */
	mb_log("ota: accepted, rebooting");
	return two_slots() && (foot || own) && !own ? WLR_UPDATE1 : WLR_UPDATE0;
}

/* This firmware runs: forget the counted resets after 10 s, keep it after a minute. */
void ota_tick(uint32_t ms)
{
	static uint8_t done;
	slotrec_t r;
	if (done == 0 && ms > 10000u) { BC.presses = 0; done = 1; }
	if (done == 1 && ms > 60000u) {
		done = 2;
		BC.crashes = 0;
		if (!two_slots()) return;
		slot_load(&r);
		if (r.trial) { r.trial = 0; slot_save(&r); }
	}
}

/* " boot=0 other=1 trial=0": BOOT0 or BOOT1 runs, is there a version to go back to,
   new firmware not kept yet. */
const char *ota_slots(void)
{
	static char s[] = " boot=0 other=0 trial=0";
	slotrec_t r;
	int own = own_slot();
	slot_load(&r);
	s[6]  = (char)('0' + own);
	s[14] = (char)('0' + (r.valid >> !own & 1));
	s[22] = (char)('0' + (r.trial != 0));
	return s;
}

const char *ota_http_page(void)
{
	return
	"<h2>Firmware update</h2>"
	"<p style='font-size:13px;color:#666'>Upload an app image (.bin). The module "
	"checks it and starts it. The previous version is kept: press reset 5 times, each within "
	"10 s, to go back.</p>"
	"<input type=password id=p placeholder='Current password (only to change it)'>"
	"<input type=file id=f accept='.bin'>"
	"<button onclick='u()'>Upload &amp; apply</button><p id=s></p>"
	"<input type=password id=w placeholder='New password (8-32 characters, no spaces)'>"
	"<input type=password id=w2 placeholder='Repeat the new password'>"
	"<button onclick='c()'>Set password</button>"
	"<p><a href='/'>&larr; Back</a></p>"
	"<script>var $=i=>document.getElementById(i),m=t=>$('s').innerText=t;"
	"function r(u,h,b){"
	"fetch(u,{method:'POST',headers:h,body:b}).then(x=>x.text()).then(m).catch(e=>m('Failed: '+e.message))}"
	"function u(){var f=$('f').files[0];if(f){m('Uploading '+f.size+' bytes...');r('/ota',{},f)}}"
	"function c(){if($('w').value!=$('w2').value)return m('The two new passwords differ');var h={'X-OTA-New':$('w').value,'X-OTA-Password':$('p').value};fetch('/ota-password',{method:'POST',headers:h}).then(x=>x.text()).then(t=>{m(t);if(/saved/.test(t))setTimeout(()=>location='/login',1500)}).catch(e=>m('Failed: '+e.message))}</script>";
}
