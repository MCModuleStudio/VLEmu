#ifndef VL_ASSETS_H
#define VL_ASSETS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define VL_ASSET_DIR_COUNT 3
#define VL_ASSET_PATH_MAX  1024

/* Each model has its own folder, "vl70" or "vl1", inside a ROM directory. The ROM directories
 * are, in order: %VLEMU_ROM_PATH%, "roms" in the working directory, "roms" next to the
 * executable. Returns false if the one at this index does not apply. */
bool vl_asset_dir(int index, const char *model, char *out, size_t cap);

/* Writes the path of the first match for filename to out. */
bool vl_asset_find(const char *model, const char *filename, char *out, size_t cap);

/* Reads a whole file into a malloc()ed buffer that the caller frees; NULL on failure. */
uint8_t *vl_read_file(const char *path, size_t *out_len);

/* Absolute form of a path, so a later change of the current directory does not move the file. */
void vl_full_path(const char *path, char *out, size_t cap);

#ifdef __cplusplus
}
#endif

#endif /* VL_ASSETS_H */
