/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
#include "recovery/platform.h"

static u32 sim_clock;
#define mmio_read32(a) ((a) == CPU_CLOCK ? sim_clock : 0u)
#define mmio_write32(v, a) (sim_clock = (v))
#define mmio_modify32(a, c, s) (sim_clock = (sim_clock & ~(c)) | (s))
#include "erase-nand.c"

static unsigned blocks, unlocks, erases, reads, first;
static int init_result;
static bool corrupt;

bool epass_enable_periph_pll(void) { return true; }
int falcon_nand_init(void) { return init_result; }
unsigned nand_capacity(void) { return blocks * BLOCK_SIZE; }
int nand_unlock(void) { ++unlocks; return 0; }

int nand_good(unsigned addr)
{
    assert(addr / BLOCK_SIZE >= first && addr < nand_capacity());
    return addr != nand_capacity() - 2 * BLOCK_SIZE;
}

int nand_erase(unsigned addr)
{
    assert(nand_good(addr) && addr == req->next * BLOCK_SIZE);
    ++erases;
    return 0;
}

int falcon_nand_read(unsigned base, unsigned span, unsigned offset, void *dst, unsigned size)
{
    assert(nand_good(base) && span == BLOCK_SIZE && size == 2048);
    assert(offset == (reads % 64) * size);
    ++reads;
    memset(dst, 0xff, size);
    if (corrupt)
        ((u8 *)dst)[size - 1] = 0;
    return 0;
}

static void run(unsigned command, unsigned start, unsigned expected, unsigned sid)
{
    *req = (struct request){ .command = command, .next = start, .blocks = expected,
                             .sid = {sid} };
    first = start;
    unlocks = erases = reads = 0;
    erase_batch();
    assert(!sim_clock);
    if (req->result)
        assert(!unlocks || corrupt);
}

int main(void)
{
    assert(mmap((void *)req, 4096, PROT_READ | PROT_WRITE,
                MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0) == req);
    for (blocks = 1024; blocks <= 4096; blocks *= 2) {
        run(PROBE, 0, 0, 0);
        assert(req->command == 0x454e4f44 && !req->result && req->blocks == blocks);
        assert(!unlocks && !erases && !reads && !req->next);
        run(ERASE, blocks - BATCH, blocks, 0);
        assert(!req->result && req->next == blocks && req->skipped == 1);
        assert(unlocks == 1 && erases == 7 && reads == 7 * 64);
        run(ERASE, blocks, blocks, 0);
        assert(req->result);
        run(ERASE, 0, blocks / 2, 0);
        assert(req->result && req->blocks == blocks);
        run(ERASE, 1, blocks, 0);
        assert(req->result);
        run(ERASE, 0, blocks, 1);
        assert(req->result);
    }
    blocks = 2048;
    init_result = -2;
    run(PROBE, 0, 0, 0);
    assert(req->result == -2);
    init_result = 0;
    corrupt = true;
    run(ERASE, 0, blocks, 0);
    assert(req->result == -7 && !req->next && erases == 1 && reads == 1);
    puts("FEL probe, capacity, boundaries, bad blocks and blank checks passed");
}
