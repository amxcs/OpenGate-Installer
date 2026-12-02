#pragma once
#include <stdint.h>
#include <string.h>
#define GB_MAX_PH 32u
#define GB_MAX_FILE (14u * 1024u * 1024u)
#define GB_RAM_END 0x02000000u
#define GB_STAGE_MIN 0x01000000u
#define GB_STAGE_END 0x01ee0000u
#define GB_SCRATCH_SIZE 4096u
typedef struct { uint32_t offset, dest, filesz, memsz; } gb_segment;
typedef struct {
    uint32_t entry, count, stage, scratch;
    gb_segment seg[GB_MAX_PH];
} gb_plan;
static inline uint32_t gb_u32(const unsigned char *p) {
    return (uint32_t)p[0] | (uint32_t)p[1]<<8 | (uint32_t)p[2]<<16 | (uint32_t)p[3]<<24;
}
static inline unsigned gb_u16(const unsigned char *p) { return p[0] | (unsigned)p[1]<<8; }
static inline int gb_header(const unsigned char *h, uint32_t size) {
    if (size < 52 || size > GB_MAX_FILE || memcmp(h,"\177ELF\1\1\1",7) ||
        gb_u16(h+16)!=2 || gb_u16(h+18)!=8 || gb_u32(h+20)!=1 ||
        gb_u16(h+40)!=52 || gb_u16(h+42)!=32 || !gb_u16(h+44) ||
        gb_u16(h+44)>GB_MAX_PH || (gb_u32(h+24)&3)) return -1;
    uint32_t off=gb_u32(h+28), bytes=gb_u16(h+44)*32;
    if (off<52 || off>size || bytes>size-off) return -2;
    return 0;
}
static inline int gb_overlap(uint32_t a,uint32_t n,uint32_t b,uint32_t m) {
    return n && m && a < b+m && b < a+n;
}
static inline int gb_free(const gb_plan *p,uint32_t a,uint32_t n) {
    for (unsigned i=0;i<p->count;i++)
        if (gb_overlap(a,n,p->seg[i].dest,p->seg[i].memsz)) return 0;
    return 1;
}
/* Metadata is read separately: no file-controlled pointer is dereferenced. */
static inline int gb_make_plan(const unsigned char *h,const unsigned char *ph,
                              uint32_t size,gb_plan *p) {
    int r=gb_header(h,size), executable=0;
    if (r) return r;
    memset(p,0,sizeof(*p)); p->entry=gb_u32(h+24);
    for (unsigned i=0;i<gb_u16(h+44);i++,ph+=32) {
        uint32_t type=gb_u32(ph);
        if (type==2 || type==3) return -3; /* No dynamic linker/interpreter. */
        if (type!=1) continue;
        gb_segment s={gb_u32(ph+4),gb_u32(ph+8),gb_u32(ph+16),gb_u32(ph+20)};
        uint32_t align=gb_u32(ph+28);
        if (s.filesz>s.memsz || s.offset>size || s.filesz>size-s.offset)
            return -4;
        if (!s.memsz) continue;
        if (s.dest<0x00100000u || s.dest>=GB_RAM_END || s.memsz>GB_RAM_END-s.dest) return -4;
        if (align>1 && ((align&(align-1)) || ((s.dest-s.offset)&(align-1)))) return -5;
        for (unsigned j=0;j<p->count;j++)
            if (gb_overlap(s.dest,s.memsz,p->seg[j].dest,p->seg[j].memsz)) return -6;
        p->seg[p->count++]=s;
        if ((gb_u32(ph+24)&1) && p->entry>=s.dest && p->entry-s.dest<s.filesz)
            executable=1;
    }
    if (!p->count || !executable) return -7;
    /* Prefer the proven high-memory handoff area. Avoid the active C stack.
     * Search below it if a packed target itself occupies 0x01f00000. */
    for (uint32_t a=0x01f00000u;a>=GB_STAGE_MIN;a-=4096) {
        if (gb_overlap(a,GB_SCRATCH_SIZE,GB_STAGE_END,0x20000)) continue;
        if (gb_free(p,a,GB_SCRATCH_SIZE)) { p->scratch=a; break; }
    }
    if (!p->scratch) return -8;
    uint32_t a=GB_STAGE_MIN;
    while (a<=GB_STAGE_END && size<=GB_STAGE_END-a) {
        uint32_t next=a;
        for (unsigned j=0;j<p->count;j++)
            if (gb_overlap(a,size,p->seg[j].dest,p->seg[j].memsz)) {
                uint32_t end=p->seg[j].dest+p->seg[j].memsz;
                if (end>next) next=end;
            }
        if (gb_overlap(a,size,p->scratch,GB_SCRATCH_SIZE) && p->scratch+GB_SCRATCH_SIZE>next)
            next=p->scratch+GB_SCRATCH_SIZE;
        if (next==a) { p->stage=a; return 0; }
        a=(next+63u)&~63u;
    }
    return -9;
}
