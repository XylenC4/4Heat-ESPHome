#ifndef SCANLOG_H
#define SCANLOG_H
#include <stdint.h>

/* The answers of a discovery go to the browser (datapoints page, kept there in
   localStorage), not to flash: here they wait in the page buffer (pagebuf.h,
   shared with probe and listen mode). Every answer has a number (seq, from 0
   per discovery); the page asks for the ones from seq on, which also frees all
   before it. With the buffer full the discovery waits (stove_link.c). gen tells
   one discovery from the next; 0 while the buffer holds a probe or listening. */
typedef struct { uint32_t key; char val[12]; } scanent_t;

void     scanlog_begin(void);              /* a discovery starts: buffer empty, new gen */
int      scanlog_room(void);               /* 1 = the next answer fits */
void     scanlog_add(uint32_t key, const char *val12);
void     scanlog_end(void);                /* the last one is in */
void     scanlog_ack(uint32_t from, uint32_t ms);   /* the page has all before from */
uint32_t scanlog_gen(void);                /* 0 = no discovery since the start */
uint32_t scanlog_first(void);              /* oldest seq still here */
uint32_t scanlog_next(void);               /* seq of the next answer = answers so far */
int      scanlog_done(void);
uint32_t scanlog_asked_at(void);           /* ms of the page's last request */
int      scanlog_get(uint32_t seq, scanent_t *e);   /* 0 = not (any more) here */
#endif
