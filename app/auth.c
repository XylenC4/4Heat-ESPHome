#include <string.h>
#include "auth.h"
#include "otapw.h"
#include "sha256.h"
#include "dbg.h"
#ifndef STOVE_SIM
#include "samd21_regs.h"
#define JITTER() SYST_CVR
#else
#define JITTER() 0u
#endif

typedef struct { uint32_t ip, until; uint8_t fails; } ipent_t;
typedef struct { uint8_t tok[16], level; uint32_t last; } sess_t;

static ipent_t  s_ip[8];
static sess_t   s_s[AUTH_SESSIONS];
static uint32_t s_now, s_glob_n, s_glob_from, s_glob_until;
static uint8_t  s_pool[32];
static uint32_t s_ctr;

void auth_mix(uint32_t x)
{
	sha256_t h;
	uint32_t v[4];
	v[0] = x; v[1] = s_now; v[2] = JITTER(); v[3] = ++s_ctr;
	sha256_init(&h);
	sha256_add(&h, s_pool, sizeof(s_pool));
	sha256_add(&h, (const uint8_t *)v, sizeof(v));
	sha256_end(&h, s_pool);
}

void auth_random(uint8_t out[16])
{
	auth_mix(0xA11Du);
	memcpy(out, s_pool, 16);
	auth_mix(0xA11Eu);
}

void auth_tick(uint32_t ms)
{
	s_now = ms;
}

static ipent_t *ip_find(uint32_t ip, int make)
{
	int i, old = 0;
	for (i = 0; i < 8; i++) if (s_ip[i].fails && s_ip[i].ip == ip) return &s_ip[i];
	if (!make) return 0;
	for (i = 0; i < 8; i++) {
		if (!s_ip[i].fails) { old = i; break; }
		if ((int32_t)(s_ip[i].until - s_ip[old].until) < 0) old = i;   /* the one free soonest */
	}
	memset(&s_ip[old], 0, sizeof(s_ip[old]));
	s_ip[old].ip = ip;
	return &s_ip[old];
}

uint32_t auth_locked(uint32_t ip)
{
	ipent_t *e = ip_find(ip, 0);
	uint32_t t = 0;
	if (s_glob_until && (int32_t)(s_glob_until - s_now) > 0) t = s_glob_until - s_now;
	if (e && e->fails >= AUTH_FREE && (int32_t)(e->until - s_now) > 0 && e->until - s_now > t) t = e->until - s_now;
	return t ? (t + 999u) / 1000u : 0u;
}

int auth_password(uint32_t ip, const char *pw, int n)
{
	uint32_t w = auth_locked(ip);
	ipent_t *e;
	if (w) return -(int)w;
	auth_mix(ip ^ (uint32_t)n);
	if (otapw_check(pw, n)) {
		e = ip_find(ip, 0);
		if (e) e->fails = 0;
		return otapw_is_set() ? AUTH_OK : AUTH_CHANGE;
	}
	e = ip_find(ip, 1);
	if (e->fails < 255) e->fails++;
	if (e->fails >= AUTH_FREE) {
		uint32_t k = e->fails - AUTH_FREE, t = k >= 7 ? 3600000u : 30000u << k;   /* 30 s .. 1 h */
		if (t > 3600000u) t = 3600000u;
		e->until = s_now + t;
	}
	if (!s_glob_n || s_now - s_glob_from > 600000u) { s_glob_n = 0; s_glob_from = s_now; }
	if (++s_glob_n > AUTH_GLOBAL) { s_glob_until = s_now + 600000u; s_glob_n = 0; mb_log("auth: too many wrong passwords"); }
	return AUTH_NONE;
}

static int hexv(char c)
{
	return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
}

/* the 16-byte token of "s=<32 hex>" in a Cookie header; 0 = none */
static int cookie_tok(const char *c, int n, uint8_t t[16])
{
	int i, k;
	for (i = 0; i + 34 <= n; i++) {
		if (c[i] != 's' || c[i + 1] != '=' || (i && c[i - 1] != ' ' && c[i - 1] != ';')) continue;
		for (k = 0; k < 32; k++) {
			int v = hexv(c[i + 2 + k]);
			if (v < 0) break;
			if (k & 1) t[k / 2] |= (uint8_t)v; else t[k / 2] = (uint8_t)(v << 4);
		}
		if (k == 32) return 1;
	}
	return 0;
}

static sess_t *sess_find(const char *c, int n)
{
	uint8_t t[16];
	int i, k;
	if (!cookie_tok(c, n, t)) return 0;
	for (i = 0; i < AUTH_SESSIONS; i++) {
		uint8_t d = 0;
		if (!s_s[i].level) continue;
		for (k = 0; k < 16; k++) d |= (uint8_t)(s_s[i].tok[k] ^ t[k]);
		if (!d) {
			if (s_now - s_s[i].last > AUTH_IDLE_MS) { s_s[i].level = 0; return 0; }
			return &s_s[i];
		}
	}
	return 0;
}

void auth_session_new(int level, char tok[32])
{
	static const char hx[] = "0123456789abcdef";
	int i, old = 0;
	for (i = 0; i < AUTH_SESSIONS; i++) {
		if (!s_s[i].level) { old = i; break; }
		if ((int32_t)(s_s[i].last - s_s[old].last) < 0) old = i;   /* least recently used */
	}
	auth_mix(0x5E55u);
	memcpy(s_s[old].tok, s_pool, 16);
	auth_mix(0x5E56u);                         /* the pool moves on: the token is not in it */
	s_s[old].level = (uint8_t)level;
	s_s[old].last = s_now;
	for (i = 0; i < 16; i++) { tok[2 * i] = hx[s_s[old].tok[i] >> 4]; tok[2 * i + 1] = hx[s_s[old].tok[i] & 15]; }
}

int auth_session(const char *cookie, int n)
{
	sess_t *s = sess_find(cookie, n);
	if (!s) return AUTH_NONE;
	if (s->level == AUTH_OK && !otapw_is_set()) return AUTH_CHANGE;   /* password reset meanwhile */
	s->last = s_now;
	return s->level;
}

void auth_session_end(const char *cookie, int n)
{
	sess_t *s = sess_find(cookie, n);
	if (s) memset(s, 0, sizeof(*s));
}

void auth_session_end_all(void)
{
	memset(s_s, 0, sizeof(s_s));
}
