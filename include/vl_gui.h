#ifndef VL_GUI_H
#define VL_GUI_H

#include "vl_engine.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * Runs the native Win32 hardware front-panel GUI for the active model
 * (VL70-m or VL1) until the user closes the window.
 * If screenshot_path is non-NULL, captures a PNG of the client area after
 * screenshot_sec seconds (<= 0 defaults to 2.0s) and exits cleanly.
 */
int vl_gui_run(VlEngine *eng, const char *screenshot_path, double screenshot_sec);

int vl_gui_run_vl70(VlEngine *eng, const char *screenshot_path, double screenshot_sec);
int vl_gui_run_vl1(VlEngine *eng, const char *screenshot_path, double screenshot_sec);

#ifdef __cplusplus
}
#endif

#endif
