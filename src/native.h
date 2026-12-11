#ifndef UCAD_NATIVE_H
#define UCAD_NATIVE_H

#include <stdint.h>

/* Platform window handed to a GPU backend. Unused fields stay null. */
struct UcadNative {
    uint32_t width_px;
    uint32_t height_px;
    float scale;
    void *view;
    void *display;
    uintptr_t window;
};

#endif
