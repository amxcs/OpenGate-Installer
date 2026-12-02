#pragma once
#include <stdint.h>
static inline void gb_li32(uint32_t *p, unsigned reg, uint32_t value) {
    p[0]=0x3c000000u|(reg<<16)|(value>>16);
    p[1]=0x34000000u|(reg<<21)|(reg<<16)|(value&65535);
}
static inline void gb_entry_stub(uint32_t *w, uint32_t gp, uint32_t argv, uint32_t entry) {
    gb_li32(w,28,gp); w[2]=0x24040001; gb_li32(w+3,5,argv);
    gb_li32(w+5,25,entry); w[7]=0x03200008; w[8]=0;
}
