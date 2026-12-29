#ifndef VL_H83002_H
#define VL_H83002_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdatomic.h>

#ifdef __cplusplus
extern "C" {
#endif

#define VL_H8_MASK       0x00FFFFFFu
#define VL_H8_MEM_SIZE   (1u << 24)
#define VL_H8_SCI_BUFFER 1024u
#define VL_H8_SYSCR      0xFFFFF2u
#define VL_H8_IER        0xFFFFF5u
#define VL_H8_ISR        0xFFFFF6u
#define VL_H8_HISTORY    24u

typedef enum {
    VL_H8_IRQ_NMI    = 7,
    VL_H8_IRQ_TRAPA0 = 8,
    VL_H8_IRQ_TRAPA1 = 9,
    VL_H8_IRQ_TRAPA2 = 10,
    VL_H8_IRQ_TRAPA3 = 11,
    VL_H8_IRQ_IRQ0   = 12,
    VL_H8_IRQ_IRQ1   = 13,
    VL_H8_IRQ_IRQ2   = 14,
    VL_H8_IRQ_IRQ3   = 15,
    VL_H8_IRQ_IRQ4   = 16,
    VL_H8_IRQ_IRQ5   = 17,
    VL_H8_IRQ_WOVI   = 20,
    VL_H8_IRQ_CMI    = 21,
    VL_H8_IRQ_IMIA0  = 24,
    VL_H8_IRQ_IMIB0  = 25,
    VL_H8_IRQ_OVI0   = 26,
    VL_H8_IRQ_IMIA1  = 28,
    VL_H8_IRQ_IMIB1  = 29,
    VL_H8_IRQ_OVI1   = 30,
    VL_H8_IRQ_IMIA2  = 32,
    VL_H8_IRQ_IMIB2  = 33,
    VL_H8_IRQ_OVI2   = 34,
    VL_H8_IRQ_IMIA3  = 36,
    VL_H8_IRQ_IMIB3  = 37,
    VL_H8_IRQ_OVI3   = 38,
    VL_H8_IRQ_IMIA4  = 40,
    VL_H8_IRQ_IMIB4  = 41,
    VL_H8_IRQ_OVI4   = 42,
    VL_H8_IRQ_DEND0A = 44,
    VL_H8_IRQ_DEND0B = 45,
    VL_H8_IRQ_DEND1A = 46,
    VL_H8_IRQ_DEND1B = 47,
    VL_H8_IRQ_ERI0   = 52,
    VL_H8_IRQ_RXI0   = 53,
    VL_H8_IRQ_TXI0   = 54,
    VL_H8_IRQ_TEI0   = 55,
    VL_H8_IRQ_ERI1   = 56,
    VL_H8_IRQ_RXI1   = 57,
    VL_H8_IRQ_TXI1   = 58,
    VL_H8_IRQ_TEI1   = 59,
    VL_H8_IRQ_ADI    = 60
} VlH8Irq;

typedef struct {
    uint8_t              buf[VL_H8_SCI_BUFFER];
    _Atomic uint32_t     head;
    _Atomic uint32_t     tail;
} VlH8SciRing;

typedef struct VlH83002 VlH83002;

typedef struct {
    void *ctx;
    /* Optional external bus hooks, called with the value from (or going to) flat memory. */
    uint32_t (*read_external)(void *ctx, uint32_t address, int width, uint32_t value);
    void     (*write_external)(void *ctx, uint32_t address, int width, uint32_t value);
    /* Optional read override.
     * Return true and fill *out_value to bypass the default read; return false to run default. */
    bool     (*read_override)(void *ctx, uint32_t address, int width, uint32_t *out_value);
    /* Optional hook called before each write. */
    void     (*write_pre)(void *ctx, uint32_t address, int width, uint32_t value);
    /* Optional bus access trace callback. */
    void     (*trace)(void *ctx, uint32_t pc, uint32_t address, int width, uint32_t value, bool store);
} VlH8Bus;

struct VlH83002 {
    uint8_t  *mem;           /* 16 MB flat address space (owned if owns_mem is true) */
    bool      owns_mem;
    uint32_t  rom_size;

    uint32_t  er[8];
    uint32_t  history[VL_H8_HISTORY];
    uint32_t  pc;
    uint32_t  cc;
    uint32_t  ip;            /* PC of currently executing instruction */
    bool      ccr_written;   /* Last instruction was LDC, ANDC, ORC or XORC */
    uint32_t  isr_seen;
    uint64_t  steps;

    uint64_t  irq_line[2];
    uint64_t  interrupts;
    uint64_t  irq_count[128];

    uint32_t  seen[5];
    int32_t   divider[5];

    uint32_t    sci_rx[2];
    uint32_t    sci_tx[2];
    VlH8SciRing sci_rx_buf[2];
    VlH8SciRing sci_tx_buf[2];
    uint32_t    sci_ssr_seen[2];
    bool        sci_tx_busy[2];
    uint64_t    sci_rx_timer[2];
    uint64_t    sci_tx_timer[2];

    VlH8Bus   bus;
    bool      fault;
    uint32_t  fault_pc;
};

bool vl_h8_init(VlH83002 *cpu, const uint8_t *rom, uint32_t rom_size, VlH8Bus bus);
void vl_h8_free(VlH83002 *cpu);
void vl_h8_reset(VlH83002 *cpu);

void vl_h8_step(VlH83002 *cpu);
static inline uint64_t vl_h8_get_steps(const VlH83002 *cpu) { return cpu->steps; }

/* Bus / memory access (read_base/write_base bypass read_override/write_pre) */
uint32_t vl_h8_read_base(VlH83002 *cpu, uint32_t addr, int width);
void     vl_h8_write_base(VlH83002 *cpu, uint32_t addr, int width, uint32_t val);
uint32_t vl_h8_read(VlH83002 *cpu, uint32_t addr, int width);
void     vl_h8_write(VlH83002 *cpu, uint32_t addr, int width, uint32_t val);

void vl_h8_queue_irq(VlH83002 *cpu, int irq_index);

void vl_h8_sci_receive(VlH83002 *cpu, int port, uint8_t value);
bool vl_h8_sci_write_byte(VlH83002 *cpu, int port, uint8_t b);
void vl_h8_sci_write(VlH83002 *cpu, int port, const uint8_t *data, size_t len);
int  vl_h8_sci_read(VlH83002 *cpu, int port, uint8_t *data, size_t len);

void vl_h8_dump(VlH83002 *cpu);

#ifdef __cplusplus
}
#endif

#endif
