/* Minimal protobuf wire codec for the ESPHome native API.
   Encoder writes into a bounded buffer (overflow is counted, never written
   past cap). proto3 defaults (0 / false / "") are omitted by the pb_opt_*
   helpers. Single-threaded use only (called from the WINC socket callback). */
#ifndef PB_H
#define PB_H
#include <stdint.h>
#include <string.h>

/* wire types */
#define PB_WT_VARINT 0
#define PB_WT_64BIT  1
#define PB_WT_LEN    2
#define PB_WT_32BIT  5

typedef struct { uint8_t *p; uint16_t len; uint16_t cap; } pbuf;

static inline void pb_init(pbuf *b, uint8_t *mem, uint16_t cap){ b->p=mem; b->len=0; b->cap=cap; }
static inline void pb_u8(pbuf *b, uint8_t v){ if (b->len < b->cap) b->p[b->len]=v; b->len++; }

static inline void pb_varint(pbuf *b, uint32_t v){
	do { uint8_t x = v & 0x7f; v >>= 7; if (v) x |= 0x80; pb_u8(b, x); } while (v);
}
static inline void pb_tag(pbuf *b, uint32_t field, uint32_t wt){ pb_varint(b, (field<<3)|wt); }

/* always-emit encoders */
static inline void pb_fixed32(pbuf *b, uint32_t field, uint32_t v){
	pb_tag(b, field, PB_WT_32BIT);
	pb_u8(b, v&0xff); pb_u8(b, (v>>8)&0xff); pb_u8(b, (v>>16)&0xff); pb_u8(b, (v>>24)&0xff);
}
/* float fields travel as IEEE-754 bits: esphome_api.c builds them with its
   own bit-exact converters, so no soft-float library code is linked at all */
static inline void pb_float(pbuf *b, uint32_t field, uint32_t bits){
	pb_fixed32(b, field, bits);
}
static inline void pb_varint_field(pbuf *b, uint32_t field, uint32_t v){
	pb_tag(b, field, PB_WT_VARINT); pb_varint(b, v);
}
static inline void pb_string(pbuf *b, uint32_t field, const char *s){
	uint32_t n = s ? (uint32_t)strlen(s) : 0, i;
	pb_tag(b, field, PB_WT_LEN); pb_varint(b, n);
	for (i=0;i<n;i++) pb_u8(b, (uint8_t)s[i]);
}

/* proto3-default-omitting encoders */
static inline void pb_opt_varint(pbuf *b, uint32_t field, uint32_t v){ if (v) pb_varint_field(b, field, v); }
static inline void pb_opt_bool(pbuf *b, uint32_t field, int v){ if (v) pb_varint_field(b, field, 1); }
static inline void pb_opt_string(pbuf *b, uint32_t field, const char *s){ if (s && s[0]) pb_string(b, field, s); }
static inline void pb_opt_float(pbuf *b, uint32_t field, uint32_t bits){ if (bits) pb_float(b, field, bits); }

/* ---- decoder ---- */
typedef struct { const uint8_t *p; const uint8_t *end; } pbrd;
static inline void pbrd_init(pbrd *r, const uint8_t *buf, uint32_t len){ r->p=buf; r->end=buf+len; }
static inline uint32_t pbrd_varint(pbrd *r){
	uint32_t v=0; int sh=0;
	while (r->p < r->end && sh < 35){ uint8_t c=*r->p++; v |= (uint32_t)(c&0x7f)<<sh; if(!(c&0x80)) break; sh+=7; }
	return v;
}
static inline uint32_t pbrd_fixed32(pbrd *r){
	uint32_t v=0; int i;
	for (i=0;i<4 && r->p<r->end;i++) v |= (uint32_t)(*r->p++)<<(8*i);
	return v;
}
/* returns 1 and sets field and wt if a tag was read; 0 at end */
static inline int pbrd_tag(pbrd *r, uint32_t *field, uint32_t *wt){
	if (r->p >= r->end) return 0;
	uint32_t t = pbrd_varint(r); *field = t>>3; *wt = t&7; return 1;
}
/* skip the value of a field whose wiretype is wt; returns len-delimited ptr via out if wt==2 */
static inline void pbrd_skip(pbrd *r, uint32_t wt){
	switch (wt){
	case PB_WT_VARINT: pbrd_varint(r); break;
	case PB_WT_64BIT:  r->p += 8; break;
	case PB_WT_32BIT:  r->p += 4; break;
	case PB_WT_LEN: { uint32_t n=pbrd_varint(r); r->p += n; } break;
	default: r->p = r->end; break;
	}
	if (r->p > r->end) r->p = r->end;
}
/* for a length-delimited field: read length, hand back ptr+len, advance */
static inline const uint8_t *pbrd_bytes(pbrd *r, uint32_t *len){
	uint32_t n = pbrd_varint(r); const uint8_t *s = r->p;
	if (s + n > r->end) n = (uint32_t)(r->end - s);
	r->p += n; *len = n; return s;
}

#endif
