#include "ucad.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void ucad_tuning_default(UcadTuning *tune)
{
    tune->zoom_per_pixel = 0.0025;
    tune->zoomfactor = UCAD_ZOOMFACTOR_DEFAULT;
    tune->pan_gain = 1.0;
    tune->smooth_tau_sec = 0.045;
    tune->min_pixels_per_unit = 1.0e-6;
    tune->max_pixels_per_unit = 1.0e6;
    tune->grid_minor_px = 12.0;
    tune->precise_scroll_pans = 1;
}

static void apply_line(UcadTuning *tune, char *line)
{
    char *hash = strchr(line, '#');
    if (hash) {
        *hash = 0;
    }
    while (*line && isspace((unsigned char)*line)) {
        line++;
    }
    if (*line == 0) {
        return;
    }
    char key[64];
    char value[64];
    if (sscanf(line, "%63s %63s", key, value) != 2) {
        return;
    }
    double number = atof(value);
    if (strcmp(key, "zoom_per_pixel") == 0) {
        tune->zoom_per_pixel = number;
    } else if (strcmp(key, "zoomfactor") == 0 &&
               number >= UCAD_ZOOMFACTOR_MIN && number <= UCAD_ZOOMFACTOR_MAX) {
        tune->zoomfactor = number;
    } else if (strcmp(key, "pan_gain") == 0) {
        tune->pan_gain = number;
    } else if (strcmp(key, "smooth_tau_sec") == 0 && number >= 0.0) {
        tune->smooth_tau_sec = number;
    } else if (strcmp(key, "min_pixels_per_unit") == 0 && number > 0.0) {
        tune->min_pixels_per_unit = number;
    } else if (strcmp(key, "max_pixels_per_unit") == 0 && number > 0.0) {
        tune->max_pixels_per_unit = number;
    } else if (strcmp(key, "grid_minor_px") == 0 && number > 1.0) {
        tune->grid_minor_px = number;
    } else if (strcmp(key, "precise_scroll") == 0) {
        if (strcmp(value, "zoom") == 0) {
            tune->precise_scroll_pans = 0;
        } else if (strcmp(value, "pan") == 0) {
            tune->precise_scroll_pans = 1;
        }
    }
}

int ucad_tuning_load_file(UcadTuning *tune, const char *path)
{
    FILE *file = fopen(path, "r");
    if (!file) {
        return 0;
    }
    char line[256];
    while (fgets(line, sizeof line, file)) {
        apply_line(tune, line);
    }
    fclose(file);
    return 1;
}

int ucad_tuning_load_search(UcadTuning *tune, char *used, size_t used_n)
{
    if (used && used_n > 0) {
        used[0] = 0;
    }
    int found = 0;
    const char *home = getenv("HOME");
    char path[512];
    if (home && home[0]) {
        snprintf(path, sizeof path, "%s/.config/ucad/input.conf", home);
        if (ucad_tuning_load_file(tune, path)) {
            found = 1;
            if (used && used_n > 0) {
                snprintf(used, used_n, "%s", path);
            }
        }
    }
    if (ucad_tuning_load_file(tune, "ucad-input.conf")) {
        found = 1;
        if (used && used_n > 0) {
            snprintf(used, used_n, "%s", "ucad-input.conf");
        }
    }
    if (tune->max_pixels_per_unit < tune->min_pixels_per_unit) {
        tune->max_pixels_per_unit = tune->min_pixels_per_unit;
    }
    return found;
}
