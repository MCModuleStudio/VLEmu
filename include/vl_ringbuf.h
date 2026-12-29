#ifndef VL_RINGBUF_H
#define VL_RINGBUF_H

#include <stdbool.h>
#include <stdint.h>

#if defined(_MSC_VER)
    #include <intrin.h>
    static inline uint32_t vl_rb_load_acq(const volatile uint32_t *p) {
        uint32_t v = *p;
        _ReadWriteBarrier();
        return v;
    }
    static inline void vl_rb_store_rel(volatile uint32_t *p, uint32_t v) {
        _ReadWriteBarrier();
        *p = v;
    }
    static inline void vl_rb_fence_rel(void) {
        _ReadWriteBarrier();
    }
    static inline void vl_rb_fence_acq(void) {
        _ReadWriteBarrier();
    }
#elif defined(__ATOMIC_ACQUIRE) && defined(__ATOMIC_RELEASE)
    static inline uint32_t vl_rb_load_acq(const volatile uint32_t *p) {
        return __atomic_load_n(p, __ATOMIC_ACQUIRE);
    }
    static inline void vl_rb_store_rel(volatile uint32_t *p, uint32_t v) {
        __atomic_store_n(p, v, __ATOMIC_RELEASE);
    }
    static inline void vl_rb_fence_rel(void) {
        __atomic_thread_fence(__ATOMIC_RELEASE);
    }
    static inline void vl_rb_fence_acq(void) {
        __atomic_thread_fence(__ATOMIC_ACQUIRE);
    }
#else
    #include <stdatomic.h>
    static inline uint32_t vl_rb_load_acq(const volatile uint32_t *p) {
        return atomic_load_explicit((volatile _Atomic uint32_t *)p, memory_order_acquire);
    }
    static inline void vl_rb_store_rel(volatile uint32_t *p, uint32_t v) {
        atomic_store_explicit((volatile _Atomic uint32_t *)p, v, memory_order_release);
    }
    static inline void vl_rb_fence_rel(void) {
        atomic_thread_fence(memory_order_release);
    }
    static inline void vl_rb_fence_acq(void) {
        atomic_thread_fence(memory_order_acquire);
    }
#endif

typedef struct {
    uint8_t *buf;
    uint32_t mask;
    volatile uint32_t head;
    volatile uint32_t tail;
} VlRingBuf;

static inline void vl_ringbuf_init(VlRingBuf *rb, uint8_t *backing, uint32_t pow2_size) {
    rb->buf = backing;
    rb->mask = pow2_size - 1u;
    vl_rb_store_rel(&rb->head, 0u);
    vl_rb_store_rel(&rb->tail, 0u);
}

static inline void vl_ringbuf_clear(VlRingBuf *rb) {
    vl_rb_store_rel(&rb->head, 0u);
    vl_rb_store_rel(&rb->tail, 0u);
}

static inline bool vl_ringbuf_offer(VlRingBuf *rb, uint8_t b) {
    uint32_t h = vl_rb_load_acq(&rb->head);
    uint32_t next = (h + 1u) & rb->mask;
    uint32_t t = vl_rb_load_acq(&rb->tail);
    if (next == t) {
        return false;
    }
    rb->buf[h] = b;
    vl_rb_fence_rel();
    vl_rb_store_rel(&rb->head, next);
    return true;
}

static inline int vl_ringbuf_poll(VlRingBuf *rb) {
    uint32_t t = vl_rb_load_acq(&rb->tail);
    uint32_t h = vl_rb_load_acq(&rb->head);
    if (t == h) {
        return -1;
    }
    vl_rb_fence_acq();
    uint8_t b = rb->buf[t];
    vl_rb_store_rel(&rb->tail, (t + 1u) & rb->mask);
    return (int)b;
}

static inline uint32_t vl_ringbuf_size(const VlRingBuf *rb) {
    uint32_t h = vl_rb_load_acq(&rb->head);
    uint32_t t = vl_rb_load_acq(&rb->tail);
    return (h - t) & rb->mask;
}

#endif
