#include "vl_smf.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    uint32_t tick;
    uint32_t seq;
    uint32_t us_per_quarter;
} TempoEvent;

static uint16_t be16(const uint8_t *p) {
    return (uint16_t)(((uint16_t)p[0] << 8) | p[1]);
}

static uint32_t be32(const uint8_t *p) {
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}

static int read_vlq(const uint8_t *buf, size_t end, size_t *pos, uint32_t *out) {
    uint32_t v = 0;
    for (int i = 0; i < 4; i++) {
        if (*pos >= end) return -1;
        uint8_t b = buf[(*pos)++];
        v = (v << 7) | (uint32_t)(b & 0x7Fu);
        if ((b & 0x80u) == 0) {
            *out = v;
            return 0;
        }
    }
    return -1;
}

static int push_event(VlSmfPlayer *p, uint32_t tick, uint32_t seq,
                      const uint8_t *msg, size_t msg_len) {
    if (msg_len > UINT32_MAX - p->blob_len) return -1;
    if (p->blob_len + msg_len > p->blob_cap) {
        size_t ncap = p->blob_cap ? p->blob_cap : 4096;
        while (ncap < p->blob_len + msg_len) {
            if (ncap > SIZE_MAX / 2) return -1;
            ncap *= 2;
        }
        uint8_t *nb = (uint8_t *)realloc(p->msg_blob, ncap);
        if (!nb) return -1;
        p->msg_blob = nb;
        p->blob_cap = ncap;
    }
    if (p->event_count >= p->event_cap) {
        if (p->event_cap > SIZE_MAX / sizeof(VlSmfEvent) / 2) return -1;
        size_t ncap = p->event_cap ? p->event_cap * 2 : 256;
        VlSmfEvent *ne = (VlSmfEvent *)realloc(p->events, ncap * sizeof(VlSmfEvent));
        if (!ne) return -1;
        p->events = ne;
        p->event_cap = ncap;
    }
    VlSmfEvent *ev = &p->events[p->event_count++];
    ev->time_sec = 0.0;
    ev->data_offset = (uint32_t)p->blob_len;
    ev->data_len = (uint32_t)msg_len;
    ev->tick = tick;
    ev->seq = seq;
    memcpy(p->msg_blob + p->blob_len, msg, msg_len);
    p->blob_len += msg_len;
    return 0;
}

static int cmp_tempo(const void *a, const void *b) {
    const TempoEvent *ta = (const TempoEvent *)a;
    const TempoEvent *tb = (const TempoEvent *)b;
    if (ta->tick < tb->tick) return -1;
    if (ta->tick > tb->tick) return 1;
    return ta->seq < tb->seq ? -1 : (ta->seq > tb->seq);
}

static int cmp_event(const void *a, const void *b) {
    const VlSmfEvent *ea = (const VlSmfEvent *)a;
    const VlSmfEvent *eb = (const VlSmfEvent *)b;
    if (ea->tick < eb->tick) return -1;
    if (ea->tick > eb->tick) return 1;
    if (ea->seq < eb->seq) return -1;
    if (ea->seq > eb->seq) return 1;
    return 0;
}

static double ticks_to_sec(uint32_t tick, uint16_t division,
                           const TempoEvent *tempos, size_t tempo_count) {
    if ((division & 0x8000u) != 0) {
        /* SMPTE timecode: negative fps in upper byte, ticks per frame in lower byte */
        int8_t fps_raw = (int8_t)(division >> 8);
        double fps = (fps_raw == -29) ? 29.97 : (double)(-fps_raw);
        double tpf = (double)(division & 0xFFu);
        if (fps <= 0.0 || tpf <= 0.0) return 0.0;
        return (double)tick / (fps * tpf);
    }

    double tpq = (double)division;
    double sec = 0.0;
    uint32_t prev_tick = 0;
    uint32_t cur_tempo = 500000u; /* 120 BPM default */

    for (size_t i = 0; i < tempo_count; i++) {
        if (tempos[i].tick > tick) break;
        if (tempos[i].tick > prev_tick) {
            sec += (double)(tempos[i].tick - prev_tick) * ((double)cur_tempo / 1000000.0) / tpq;
            prev_tick = tempos[i].tick;
        }
        cur_tempo = tempos[i].us_per_quarter;
    }
    if (tick > prev_tick) {
        sec += (double)(tick - prev_tick) * ((double)cur_tempo / 1000000.0) / tpq;
    }
    return sec;
}

int vl_smf_load_memory(VlSmfPlayer *p, const uint8_t *data, size_t len) {
    if (!p || !data || len < 14) return -1;
    memset(p, 0, sizeof(*p));

    if (memcmp(data, "MThd", 4) != 0) return -2;
    uint32_t hdr_len = be32(data + 4);
    if (hdr_len < 6 || hdr_len > len - 8) return -3;

    p->format = be16(data + 8);
    p->num_tracks = be16(data + 10);
    p->division = be16(data + 12);
    if (p->num_tracks == 0 || p->division == 0 ||
        ((p->division & 0x8000u) && !(p->division & 0xffu))) return -3;

    TempoEvent *tempos = NULL;
    size_t tempo_count = 0, tempo_cap = 0;

    size_t pos = 8 + (size_t)hdr_len;
    uint32_t seq = 0;
    uint32_t max_tick = 0;

    int error = -6;
    for (uint16_t t = 0; t < p->num_tracks;) {
        if (len - pos < 8) goto fail;
        bool is_track = memcmp(data + pos, "MTrk", 4) == 0;
        uint32_t chunk_len = be32(data + pos + 4);
        pos += 8;
        if (chunk_len > len - pos) goto fail;
        size_t tp = pos;
        pos += chunk_len;
        if (!is_track) continue;
        t++;
        size_t trk_end = pos;
        uint32_t tick = 0;
        uint8_t running_status = 0;

        while (tp < trk_end) {
            uint32_t delta = 0;
            if (read_vlq(data, trk_end, &tp, &delta) != 0) goto fail;
            if (delta > UINT32_MAX - tick) goto fail;
            tick += delta;
            if (tick > max_tick) max_tick = tick;
            if (tp >= trk_end) goto fail;

            uint8_t b = data[tp];
            uint8_t status = 0;
            if (b & 0x80u) {
                status = b;
                tp++;
                if (status < 0xF0u) running_status = status;
                else if (status < 0xF8u) running_status = 0;
            } else {
                if (running_status == 0) goto fail;
                status = running_status;
            }

            if (status == 0xFFu) {
                if (tp >= trk_end) goto fail;
                uint8_t meta_type = data[tp++];
                uint32_t meta_len = 0;
                if (read_vlq(data, trk_end, &tp, &meta_len) != 0) goto fail;
                if (meta_len > trk_end - tp) goto fail;
                if (meta_type == 0x51u && meta_len == 3) {
                    uint32_t uspq = ((uint32_t)data[tp] << 16) |
                                    ((uint32_t)data[tp + 1] << 8) |
                                    (uint32_t)data[tp + 2];
                    if (uspq > 0) {
                        if (tempo_count >= tempo_cap) {
                            if (tempo_cap > SIZE_MAX / sizeof(TempoEvent) / 2) goto fail;
                            size_t ncap = tempo_cap ? tempo_cap * 2 : 16;
                            TempoEvent *nt = (TempoEvent *)realloc(tempos, ncap * sizeof(TempoEvent));
                            if (!nt) {
                                error = -4;
                                goto fail;
                            }
                            tempos = nt;
                            tempo_cap = ncap;
                        }
                        tempos[tempo_count].tick = tick;
                        tempos[tempo_count].seq = (uint32_t)tempo_count;
                        tempos[tempo_count].us_per_quarter = uspq;
                        tempo_count++;
                    }
                }
                tp += meta_len;
                if (meta_type == 0x2Fu) break; /* End of track */
            } else if (status == 0xF0u || status == 0xF7u) {
                uint32_t sx_len = 0;
                if (read_vlq(data, trk_end, &tp, &sx_len) != 0) goto fail;
                if (sx_len > trk_end - tp) goto fail;
                /* F0 is transmitted. F7 marks continuation or escaped data. */
                if (status == 0xF0u) {
                    uint8_t *sx = (uint8_t *)malloc((size_t)sx_len + 1);
                    if (!sx) goto event_error;
                    sx[0] = 0xF0u;
                    memcpy(sx + 1, data + tp, sx_len);
                    int result = push_event(p, tick, seq++, sx, (size_t)sx_len + 1);
                    free(sx);
                    if (result != 0) goto event_error;
                } else if (sx_len && push_event(p, tick, seq++, data + tp, sx_len) != 0) {
                    goto event_error;
                }
                tp += sx_len;
            } else if (status >= 0x80u && status < 0xF0u) {
                int hi = status & 0xF0u;
                int dlen = (hi == 0xC0 || hi == 0xD0) ? 1 : 2;
                if ((size_t)dlen > trk_end - tp) goto fail;
                uint8_t msg[3];
                msg[0] = status;
                msg[1] = data[tp++];
                if (dlen == 2) msg[2] = data[tp++];
                if (push_event(p, tick, seq++, msg, (size_t)(1 + dlen)) != 0) {
                    goto event_error;
                }
            } else {
                goto fail;
            }
        }
    }

    if (tempo_count > 1) {
        qsort(tempos, tempo_count, sizeof(TempoEvent), cmp_tempo);
    }
    if (p->event_count > 1) {
        qsort(p->events, p->event_count, sizeof(VlSmfEvent), cmp_event);
    }

    for (size_t i = 0; i < p->event_count; i++) {
        p->events[i].time_sec = ticks_to_sec(p->events[i].tick, p->division, tempos, tempo_count);
    }
    p->duration_sec = ticks_to_sec(max_tick, p->division, tempos, tempo_count);
    if (p->event_count > 0 && p->events[p->event_count - 1].time_sec > p->duration_sec) {
        p->duration_sec = p->events[p->event_count - 1].time_sec;
    }

    free(tempos);
    p->play_index = 0;
    p->position_sec = 0.0;
    return 0;

event_error:
    error = -5;
fail:
    free(tempos);
    vl_smf_free(p);
    return error;
}

int vl_smf_load(VlSmfPlayer *p, const char *path) {
    if (!p || !path) return -1;
    FILE *fp = fopen(path, "rb");
    if (!fp) return -2;
    if (fseek(fp, 0, SEEK_END) != 0) {
        fclose(fp);
        return -3;
    }
    long sz = ftell(fp);
    if (sz < 14) {
        fclose(fp);
        return -4;
    }
    rewind(fp);
    uint8_t *buf = (uint8_t *)malloc((size_t)sz);
    if (!buf) {
        fclose(fp);
        return -5;
    }
    size_t got = fread(buf, 1, (size_t)sz, fp);
    fclose(fp);
    if (got != (size_t)sz) {
        free(buf);
        return -6;
    }
    int r = vl_smf_load_memory(p, buf, (size_t)sz);
    free(buf);
    return r;
}

void vl_smf_free(VlSmfPlayer *p) {
    if (!p) return;
    free(p->events);
    free(p->msg_blob);
    memset(p, 0, sizeof(*p));
}

void vl_smf_reset(VlSmfPlayer *p) {
    if (!p) return;
    p->play_index = 0;
    p->position_sec = 0.0;
}

void vl_smf_advance(VlSmfPlayer *p, double dt_sec, VlSmfMsgCallback on_msg, void *ctx) {
    if (!p || dt_sec < 0.0) return;
    p->position_sec += dt_sec;
    while (p->play_index < p->event_count &&
           p->events[p->play_index].time_sec <= p->position_sec) {
        const VlSmfEvent *ev = &p->events[p->play_index++];
        if (on_msg && ev->data_len > 0) {
            on_msg(ctx, p->msg_blob + ev->data_offset, (int)ev->data_len);
        }
    }
}

bool vl_smf_is_finished(const VlSmfPlayer *p) {
    if (!p) return true;
    return p->play_index >= p->event_count && p->position_sec >= p->duration_sec;
}

double vl_smf_get_duration_sec(const VlSmfPlayer *p) {
    return p ? p->duration_sec : 0.0;
}

double vl_smf_get_position_sec(const VlSmfPlayer *p) {
    return p ? p->position_sec : 0.0;
}
