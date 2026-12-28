#ifndef TEXTLOG_H
#define TEXTLOG_H
#include <stdint.h>
#include "scanlog.h"

/* Answers to the identity letters (C, E, G, R, T -> D, F, H, S, U) found by a
   discovery: 12-character texts, not numbers, so they do not fit the packed
   discovery list. Kept in their own two flash rows (TEXTLOG_BASE), up to
   TL_MAX (a text repeated by the same letter is kept once); shown at the end of the datapoint list, never offered to Home
   Assistant (stove_parse_key takes only B and J). */
#define TL_MAX 31

void      textlog_init(void);              /* boot: is there a stored list? */
void      textlog_begin(void);
void      textlog_add(uint32_t key, const char *val12);
void      textlog_end(void);              /* write it: only while the stove is silent */
uint32_t  textlog_count(void);
scanent_t textlog_get(uint32_t i);
int       textlog_letter(char q);         /* is this a query letter whose answer is text? */

#endif
