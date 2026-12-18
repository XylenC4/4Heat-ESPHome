#ifndef NVM_H
#define NVM_H
#include <stdint.h>

void     nvm_init(void);                                  /* set MANW=1          */
void     nvm_erase_row(uint32_t addr);                    /* 256-byte row        */
void     nvm_write_page(uint32_t addr, const uint32_t *w16);/* 64 bytes, aligned */
/* Erase the rows spanning [dest,dest+len) then program data (len may be any). */
void     nvm_program(uint32_t dest, const uint8_t *data, uint32_t len);
uint32_t crc32(const uint8_t *data, uint32_t len);        /* for config/OTA      */

#endif
