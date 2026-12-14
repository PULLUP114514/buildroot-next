#include <stdint.h>
#include <stddef.h>

#define CCU  0x02001000u
#define PE   0x020000c0u
#define PG   0x02000120u
#define UART 0x02500c00u
#define SID  0x03006200u
#define EN   (1u << 12)
#define BOOT (1u << 13)
#define REQUEST 0x51554152u
#define REPLY   0x51554153u
#define MAX_TX  14336u
#define MAX_RX  4096u
#define INLINE_RX 192u
#define TIMED_TRANSFER 5u
#define SET_BAUD 6u
#define CLOCK_MARKER 0xa6u

struct request {
    uint32_t magic, nonce, op, tx_size, wait_ms, sid[4], rx_size, error;
};

struct saved_registers {
    uint32_t valid, apb, uart_clock, pg_mux, pg_pull, divisor;
};

struct clock_marks {
    uint32_t nonce, count;
    uint64_t before[2], after[2];
};

static volatile struct request *const req = (void *)0x31000;
static volatile uint8_t *const inline_rx = (void *)0x31040;
static volatile struct saved_registers *const saved = (void *)0x35000;
static volatile struct clock_marks *const marks = (void *)0x35040;
static const volatile uint8_t *const tx = (void *)0x31100;
static volatile uint8_t *const rx = (void *)0x35100;

static inline uint32_t read32(uintptr_t a)
{
    __asm__ volatile("fence iorw, iorw" ::: "memory");
    return *(volatile uint32_t *)a;
}

static inline void write32(uintptr_t a, uint32_t v)
{
    *(volatile uint32_t *)a = v;
    __asm__ volatile("fence iorw, iorw" ::: "memory");
}

static void modify(uintptr_t a, uint32_t clear, uint32_t set)
{
    write32(a, (read32(a) & ~clear) | set);
}

static uint64_t ticks(void)
{
    uint64_t n;
    __asm__ volatile("rdtime %0" : "=r"(n));
    return n;
}

static void delay_ms(uint32_t ms)
{
    uint64_t start = ticks();
    while (ticks() - start < ms * 24000u) {}
}

static void uart_set_divisor(uint32_t divisor)
{
    uint64_t start = ticks();
    while (!(read32(UART + 0x14) & 0x40u) && ticks() - start < 20u * 24000u) {}
    /* Reset UART3 so DW-APB-UART USR.BUSY from incoming C3 boot bytes cannot block LCR/DLAB writes. */
    modify(CCU + 0x90c, 1u << 19, 1u << 3);
    delay_ms(1);
    modify(CCU + 0x90c, 0, 1u << 19);
    write32(UART + 0xc, 0x83);
    write32(UART, divisor & 0xffu);
    write32(UART + 4, (divisor >> 8) & 0xffu);
    write32(UART + 0xc, 3);
    write32(UART + 4, 0);
    write32(UART + 0x10, 0);
    write32(UART + 8, 7);
    (void)read32(UART + 0x14);
    saved->divisor = divisor;
}

static void uart_open(unsigned reset_c3)
{
    saved->apb = read32(CCU + 0x524);
    saved->uart_clock = read32(CCU + 0x90c);
    saved->pg_mux = read32(PG + 4);
    saved->pg_pull = read32(PG + 0x24);
    saved->valid = REQUEST;

    /* R0.5 inverts both signals. Hold EN low while UART3 is reconfigured. */
    if (reset_c3) {
        modify(PE + 0x10, 0, EN | BOOT);
        modify(PE + 4, 0xffu << 16, 0x11u << 16);
    }
    write32(CCU + 0x524, 0);
    modify(CCU + 0x90c, 1u << 19, 1u << 3);
    delay_ms(1);
    modify(CCU + 0x90c, 0, 1u << 19);
    modify(PG + 4, 0xff, 0x55);
    modify(PG + 0x24, 3u << 18, 1u << 18);
    uart_set_divisor(13);
    if (reset_c3) {
        delay_ms(200);
        modify(PE + 0x10, EN, 0);
        delay_ms(100);
        modify(PE + 0x10, BOOT, 0);
    }
    write32(UART + 8, 7);
    (void)read32(UART + 0x14);
}

static void transfer(void)
{
    uint32_t sent = 0, received = 0;
    uint64_t start = ticks(), last_rx = start, drained = 0;
    const int timed = req->op == TIMED_TRANSFER;
    uint64_t last_empty = start;
    if (timed) {
        marks->nonce = req->nonce;
        marks->count = 0;
    }
    /* 115200 8N1 takes about 2084 counter ticks/byte; bound a stuck UART. */
    uint64_t tx_limit = (uint64_t)req->tx_size * 2500 + 2400000;
    /* At >=500 kbps (divisor <= 3), a 2 ms quiet gap is >100 byte times. */
    uint64_t idle_ticks = (saved->divisor <= 3u ? 2u : 20u) * 24000u;
    for (;;) {
        uint64_t poll_begin = timed ? ticks() : 0;
        uint32_t lsr = read32(UART + 0x14);
        req->error |= lsr & 0x1e;
        if (lsr & 1) {
            uint8_t byte = read32(UART);
            uint64_t detected = ticks();
            if (timed && byte == CLOCK_MARKER) {
                unsigned i = marks->count++;
                if (i < 2) {
                    /* Arrival lies after the last empty FIFO poll, before this read. */
                    marks->before[i] = last_empty;
                    marks->after[i] = detected;
                }
            }
            if (received < MAX_RX)
                rx[received++] = byte;
            else
                req->error |= 0x100;
            last_rx = detected;
        } else if (timed) {
            last_empty = poll_begin;
        }
        if (sent < req->tx_size && (read32(UART + 0x7c) & 2)) {
            write32(UART, tx[sent++]);
            lsr &= ~0x40u;
        }
        uint64_t now = ticks();
        if (!drained && sent == req->tx_size && (lsr & 0x40))
            drained = now;
        if (!drained && now - start > tx_limit) {
            req->error |= 0x200;
            break;
        }
        if (drained && (now - drained >= req->wait_ms * 24000u ||
            (received && (!timed || marks->count >= 2) && now - last_rx >= idle_ticks)))
            break;
    }
    req->rx_size = received;
    if (received <= INLINE_RX) {
        for (uint32_t i = 0; i < received; ++i)
            inline_rx[i] = rx[i];
    }
}

void uart_call(void)
{
    if (req->magic != REQUEST) return;
    req->rx_size = 0;
    req->error = 0;
    for (unsigned i = 0; i < 4; ++i)
        if (read32(SID + 4*i) != req->sid[i]) req->error = 0x400;
    if (!req->error) {
        if (req->op == 1 || req->op == 4) {
            uart_open(req->op == 1);
        } else if (saved->valid != REQUEST) {
            req->error = 0x800;
        } else if ((req->op == 2 || req->op == TIMED_TRANSFER) && req->tx_size <= MAX_TX &&
                   req->wait_ms >= 1 && req->wait_ms <= 2500) {
            transfer();
        } else if (req->op == SET_BAUD && req->tx_size == 0 &&
                   req->wait_ms >= 9600u && req->wait_ms <= 1500000u) {
            uint32_t div = (24000000u + 8u * req->wait_ms) / (16u * req->wait_ms);
            if (div >= 1u && div <= 0xffffu)
                uart_set_divisor(div);
            else
                req->error = 0x1000;
        } else if (req->op == 3) {
            /* Keep the C3 running on exit. Restore only pins and clocks used by UART3. */
            modify(PG + 4, 0xff, saved->pg_mux & 0xff);
            modify(PG + 0x24, 3u << 18, saved->pg_pull & (3u << 18));
            modify(CCU + 0x90c, 0x80008, saved->uart_clock & 0x80008);
            write32(CCU + 0x524, saved->apb);
            saved->valid = 0;
        } else {
            req->error = 0x1000;
        }
    }
    req->magic = REPLY;
}
