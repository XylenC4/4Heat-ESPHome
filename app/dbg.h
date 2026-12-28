/* Fixed-address debug mailbox the ESP32 SWD host polls while the core runs. */
#ifndef DBG_H
#define DBG_H
#include <stdint.h>

#define DBG_MAGIC 0x53414D57u   /* 'WMAS' LE -> reads as 57 4D 41 53 */

typedef struct {
	volatile uint32_t magic;       /* 0x00 DBG_MAGIC once initialised      */
	volatile uint32_t state;       /* 0x04 app state machine               */
	volatile uint32_t tick;        /* 0x08 free-running loop/ms counter     */
	volatile uint32_t wifi_evt;    /* 0x0C last wifi callback msg id        */
	volatile uint32_t sock_evt;    /* 0x10 (socket<<16)|msgid               */
	volatile uint32_t conn_state;  /* 0x14 1=connected 0=disconnected       */
	volatile uint32_t ip;          /* 0x18 assigned/own IP (LE bytes)       */
	volatile uint32_t last_ret;    /* 0x1C last driver return code          */
	volatile uint32_t seq;         /* 0x20 bumps on each mb_log()           */
	volatile uint32_t d0,d1,d2,d3; /* 0x24.. scratch diagnostics            */
	volatile char     msg[96];     /* 0x34 last log string                  */
	volatile uint32_t link;        /* 0x94 link check: reboots<<16 | armed<<15 | misses */
	volatile uint32_t why;         /* 0x98 MB_WHY | WLR_* of the restart under way */
	volatile uint32_t last_why;    /* 0x9C MB_WHY | WLR_* of the restart before this start, else 0 */
	volatile uint32_t slot;        /* 0xA0 MB_SLOT | 0 or 1: BOOT0 or BOOT1 runs */
} dbg_mb_t;
#define MB_WHY  0x57480000u
#define MB_SLOT 0x534C0000u

#define MB (*(dbg_mb_t *)0x20007C00u)

static inline void mb_init(void){ MB.magic=DBG_MAGIC; MB.state=0; MB.seq=0; MB.msg[0]=0; }
static inline void mb_log(const char *s){
	int i=0; while(s[i] && i<95){ MB.msg[i]=s[i]; i++; } MB.msg[i]=0; MB.seq++;
}
#endif
