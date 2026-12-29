#ifndef VL_TMP68301_H
#define VL_TMP68301_H

#include <stdbool.h>
#include <stdint.h>

#define VL_TMP68301_IO_BASE 0x00FFFC00u
#define VL_TMP68301_IO_MASK 0xFFFFFC00u
#define VL_TMP68301_RX_FIFO_SIZE 4096

typedef uint16_t (*VlTmpPioInFn)(void *ctx);
typedef void (*VlTmpPioOutFn)(void *ctx, uint16_t val);
typedef void (*VlTmpUartTxFn)(void *ctx, uint8_t b);

typedef struct VlTmp68301 {
    char name[16];

    uint8_t addr_regs[16];

    uint8_t icr[10];
    uint16_t imr;
    uint16_t ipr;
    uint16_t isr;
    uint8_t ivr;

    bool ext_irq_level[3];
    bool ext_irq_pending[3];

    uint16_t p_dir;
    uint8_t p_cr;
    uint8_t p_sr;
    uint8_t p_cmr;
    uint8_t p_mr;
    uint16_t p_data_out;
    uint8_t p_pr1;
    uint8_t p_pr2;
    void *pio_ctx;
    VlTmpPioInFn pio_in_fn;
    VlTmpPioOutFn pio_out_fn;

    uint8_t sio_mode[3];
    uint8_t sio_cmd[3];
    uint8_t sio_baud[3];
    uint8_t sio_last_rx[3];
    uint8_t sio_rx_fifo[3][VL_TMP68301_RX_FIFO_SIZE];
    int sio_rx_head[3];
    int sio_rx_tail[3];
    int sio_rx_count[3];
    bool sio_tx_irq_pending[3];
    bool sio_err_irq_pending[3];
    void *uart_tx_ctx[3];
    VlTmpUartTxFn uart_tx_fn[3];
    int sio_tx_cycles_left[3];
    int sio_tx_shift[3];
    int sio_tx_hold[3];
    uint8_t sio_clock_d;
    uint8_t sio_clock_f;

    uint16_t tcr[3];
    uint16_t tmax1[3];
    uint16_t tmax2[3];
    uint16_t tcnt[3];
    int t_prescale_acc[3];
    bool timer_pending[3];
} VlTmp68301;

void vl_tmp68301_init(VlTmp68301 *mcu, const char *name);
void vl_tmp68301_reset(VlTmp68301 *mcu);
bool vl_tmp68301_handles(uint32_t addr);
uint8_t vl_tmp68301_read8(VlTmp68301 *mcu, uint32_t addr);
uint16_t vl_tmp68301_read16(VlTmp68301 *mcu, uint32_t addr);
void vl_tmp68301_write8(VlTmp68301 *mcu, uint32_t addr, uint8_t val);
void vl_tmp68301_write16(VlTmp68301 *mcu, uint32_t addr, uint16_t val);
void vl_tmp68301_step_cycles(VlTmp68301 *mcu, int cycles);
int vl_tmp68301_get_irq_level(const VlTmp68301 *mcu);
int vl_tmp68301_ack_irq(VlTmp68301 *mcu, int level);
void vl_tmp68301_set_ext_irq(VlTmp68301 *mcu, int ch, bool active);
void vl_tmp68301_pulse_ext_irq(VlTmp68301 *mcu, int ch);
void vl_tmp68301_set_pio_callbacks(VlTmp68301 *mcu, void *ctx, VlTmpPioInFn in_fn, VlTmpPioOutFn out_fn);
uint16_t vl_tmp68301_get_pio_out(const VlTmp68301 *mcu);
void vl_tmp68301_set_uart_tx_cb(VlTmp68301 *mcu, int ch, void *ctx, VlTmpUartTxFn tx_fn);
void vl_tmp68301_receive_uart_byte(VlTmp68301 *mcu, int ch, uint8_t b);

#endif
