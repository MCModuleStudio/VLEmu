#ifndef VL_RINGBUF_H
#define VL_RINGBUF_H

#include <stdbool.h>
#include <stdint.h>

typedef struct {
    uint8_t *buf;
    uint32_t mask;
    volatile uint32_t head;
    volatile uint32_t tail;
} VlRingBuf;

static inline void vl_ringbuf_init(VlRingBuf *rb, uint8_t *backing, uint32_t pow2_size) {
    rb->buf = backing;
    rb->mask = pow2_size - 1u;
    rb->head = 0u;
    rb->tail = 0u;
}

static inline void vl_ringbuf_clear(VlRingBuf *rb) {
    rb->head = 0u;
    rb->tail = 0u;
}

static inline bool vl_ringbuf_offer(VlRingBuf *rb, uint8_t b) {
    uint32_t h = rb->head;
    uint32_t next = (h + 1u) & rb->mask;
    if (next == rb->tail) {
        return false;
    }
    rb->buf[h] = b;
    __atomic_thread_fence(__ATOMIC_RELEASE);
    rb->head = next;
    return true;
}

static inline int vl_ringbuf_poll(VlRingBuf *rb) {
    uint32_t t = rb->tail;
    if (t == rb->head) {
        return -1;
    }
    __atomic_thread_fence(__ATOMIC_ACQUIRE);
    uint8_t b = rb->buf[t];
    rb->tail = (t + 1u) & rb->mask;
    return (int)b;
}

static inline uint32_t vl_ringbuf_size(const VlRingBuf *rb) {
    return (rb->head - rb->tail) & rb->mask;
}

#endif
