#ifndef OG_ASSETS_H
#define OG_ASSETS_H

#include <stdint.h>

#define OG_LOADER_RAW_LEN 148992u
#define OG_LOADER_CRC32   0xc54d558eu
#define OG_DESC_CRC32     0x26a74005u
#define OG_IOP_CRC32      0x9da46bd6u
#define OG_WLE_RAW_LEN    1418119u
#define OG_WLE_CRC32      0xd122de6au
#define OG_LOGO_W         36u
#define OG_LOGO_H         36u

extern const unsigned char og_loader_z[];
extern const unsigned int og_loader_z_len;

extern const unsigned char og_desc_512[];
extern const unsigned int og_desc_512_len;

extern const unsigned char og_iop_1024[];
extern const unsigned int og_iop_1024_len;

extern const unsigned char og_wle_z[];
extern const unsigned int og_wle_z_len;

extern const unsigned char og_logo_rgba[];
extern const unsigned int og_logo_rgba_len;

extern const unsigned char og_font_display[];
extern const unsigned int og_font_display_len;

extern const unsigned char og_font_sans_med[];
extern const unsigned int og_font_sans_med_len;

extern const unsigned char og_font_sans_semi[];
extern const unsigned int og_font_sans_semi_len;

extern const unsigned char og_font_mono[];
extern const unsigned int og_font_mono_len;

#endif
