/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "recovery/platform.h"
#include "nand.h"

#define BLOCK_SIZE (128u << 10)
#define BLOCKS 1024u
#define CPU_CLOCK 0x02001d00ul

struct request {
    u32 command, next, skipped;
    int result;
    u32 sid[4];
};

static volatile struct request *const req = (void *)0x20000;

static int erase_block(unsigned base)
{
    int good = nand_good(base);
    if (good < 0)
        return good;
    if (!good) {
        /* Preserve manufacturer bad-block markers in the spare area. */
        ++req->skipped;
        return 0;
    }
    int rc = nand_erase(base);
    if (rc)
        return rc;
    u32 page[512];
    for (unsigned off = 0; off < BLOCK_SIZE; off += sizeof(page)) {
        rc = falcon_nand_read(base, BLOCK_SIZE, off, page, sizeof(page));
        if (rc)
            return rc;
        for (unsigned i = 0; i < 512; ++i)
            if (page[i] != UINT32_MAX)
                return -7;
    }
    return 0;
}

void erase_batch(void)
{
    u32 command = req->command;
    req->command = 0;
    req->result = -8;
    if (command != 2 || req->next >= BLOCKS || req->next % 8 || req->skipped > req->next)
        return;
    for (unsigned i = 0; i < 4; ++i) {
        if (req->sid[i] != readl(0x03006200ul + 4 * i))
            return;
    }
    if (!epass_enable_periph_pll())
        return;
    u32 clock = readl(CPU_CLOCK);
    if (!(clock & (7u << 24)))
        clrsetbits_le32(CPU_CLOCK, (7u << 24) | 31u, (4u << 24) | 1u);
    int rc = falcon_nand_init();
    if (!rc) {
        rc = nand_unlock();
        /* Bound each FEL EXEC so the ROM can service the next USB request. */
        for (unsigned i = 0; !rc && i < 8 && req->next < BLOCKS; ++i) {
            rc = erase_block(req->next * BLOCK_SIZE);
            if (!rc)
                ++req->next;
        }
    }
    writel(clock, CPU_CLOCK);
    req->result = rc;
    req->command = 0x454e4f44;
}
