#include "vl_assets.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>

static bool exe_dir(char *out, size_t cap) {
    DWORD n = GetModuleFileNameA(NULL, out, (DWORD)cap);
    if (n == 0 || n >= cap) return false;
    char *sep = strrchr(out, '\\');
    if (!sep) return false;
    *sep = '\0';
    return true;
}

static bool join(char *out, size_t cap, const char *dir, const char *name) {
    int n = snprintf(out, cap, "%s\\%s", dir, name);
    return n > 0 && (size_t)n < cap;
}

bool vl_asset_dir(int index, const char *model, char *out, size_t cap) {
    char root[VL_ASSET_PATH_MAX], exe[VL_ASSET_PATH_MAX];
    switch (index) {
    case 0: {
        const char *env = getenv("VLEMU_ROM_PATH");
        return env && *env && join(out, cap, env, model);
    }
    case 1: return join(out, cap, "roms", model);
    case 2: return exe_dir(exe, sizeof(exe)) && join(root, sizeof(root), exe, "roms") && join(out, cap, root, model);
    default: return false;
    }
}

bool vl_asset_find(const char *model, const char *filename, char *out, size_t cap) {
    char dir[VL_ASSET_PATH_MAX];
    for (int i = 0; i < VL_ASSET_DIR_COUNT; i++) {
        if (!vl_asset_dir(i, model, dir, sizeof(dir)) || !join(out, cap, dir, filename)) continue;
        DWORD attr = GetFileAttributesA(out);
        if (attr != INVALID_FILE_ATTRIBUTES && !(attr & FILE_ATTRIBUTE_DIRECTORY)) return true;
    }
    if (cap > 0) out[0] = '\0';
    return false;
}

uint8_t *vl_read_file(const char *path, size_t *out_len) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    long sz = -1;
    if (fseek(f, 0, SEEK_END) == 0) sz = ftell(f);
    if (sz < 0 || fseek(f, 0, SEEK_SET) != 0) {
        fclose(f);
        return NULL;
    }
    uint8_t *buf = (uint8_t *)malloc((size_t)sz + 1u);
    size_t got = buf ? fread(buf, 1, (size_t)sz, f) : 0u;
    fclose(f);
    if (!buf || got != (size_t)sz) {
        free(buf);
        return NULL;
    }
    if (out_len) *out_len = got;
    return buf;
}

void vl_full_path(const char *path, char *out, size_t cap) {
    DWORD n = GetFullPathNameA(path, (DWORD)cap, out, NULL);
    if (n == 0 || n >= cap) snprintf(out, cap, "%s", path);
}
