#ifndef OPENGATE_ECC_H
#define OPENGATE_ECC_H

#include <stdint.h>

void og_ecc_128(const uint8_t *data128, uint8_t *ecc3);
void og_ecc_page(const uint8_t *page512, uint8_t *spare16);
int  og_page_is_erased(const uint8_t *page528);

#endif
