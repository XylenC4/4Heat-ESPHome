#ifndef PAGEBUF_H
#define PAGEBUF_H
#include <stdint.h>

/* The buffer to the web page: what a discovery, a probe or listen mode
   finds goes to the browser, which keeps it (localStorage), not to flash.
   Here only this buffer in RAM, used by one of them at a time (kind).
   Records of 1 to 255 bytes, each with a number (seq, from 0 per run); the
   page asks for the ones from seq on, which also frees all before it. When
   it is full the one filling it waits (or, listening, loses bytes).
   gen tells one run from the next. */
#define PB_BYTES 3072u
enum { PB_NONE, PB_SCAN, PB_PROBE, PB_SNIFF };

void     pagebuf_begin(uint8_t kind, uint32_t ms);   /* empty, new gen; ms counts as a page request */
uint8_t  pagebuf_kind(void);
int      pagebuf_room(uint32_t len);       /* 1 = a record of len bytes fits */
int      pagebuf_add(const void *p, uint32_t len);   /* 0 = no room */
void     pagebuf_end(void);                /* the last one is in */
int      pagebuf_done(void);
void     pagebuf_ack(uint8_t kind, uint32_t from, uint32_t ms);   /* the page of kind has all before from */
uint32_t pagebuf_gen(void);
uint32_t pagebuf_first(void);              /* oldest seq still here */
uint32_t pagebuf_next(void);               /* seq of the next record = records so far */
uint32_t pagebuf_asked_at(void);           /* ms of the page's last request */
uint32_t pagebuf_get(uint32_t seq, void *out, uint32_t max);   /* its length; 0 = not (any more) here */
#endif
