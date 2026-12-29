#ifndef VL_SMF_H
#define VL_SMF_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    double time_sec;
    uint32_t data_offset;
    uint32_t data_len;
    uint32_t tick;
    uint32_t seq;
} VlSmfEvent;

typedef struct {
    VlSmfEvent *events;
    size_t event_count;
    size_t event_cap;

    uint8_t *msg_blob;
    size_t blob_len;
    size_t blob_cap;

    size_t play_index;
    double position_sec;
    double duration_sec;
    uint16_t format;
    uint16_t num_tracks;
    uint16_t division;
} VlSmfPlayer;

typedef void (*VlSmfMsgCallback)(void *ctx, const uint8_t *msg, int len);

int vl_smf_load(VlSmfPlayer *p, const char *path);
int vl_smf_load_memory(VlSmfPlayer *p, const uint8_t *data, size_t len);
void vl_smf_free(VlSmfPlayer *p);
void vl_smf_reset(VlSmfPlayer *p);
void vl_smf_advance(VlSmfPlayer *p, double dt_sec, VlSmfMsgCallback on_msg, void *ctx);
bool vl_smf_is_finished(const VlSmfPlayer *p);
double vl_smf_get_duration_sec(const VlSmfPlayer *p);
double vl_smf_get_position_sec(const VlSmfPlayer *p);

#ifdef __cplusplus
}
#endif

#endif
