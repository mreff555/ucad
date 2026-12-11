#include "ucad.h"
#include "native.h"

#include <stdio.h>
#include <string.h>
#include <unistd.h>

static int cursor_inside(const UcadLayout *layout, double x, double y)
{
    return x >= layout->viewport.x && y >= layout->viewport.y &&
           x < layout->viewport.x + layout->viewport.w &&
           y < layout->viewport.y + layout->viewport.h;
}

int main(int argc, char **argv)
{
    if (argc > 1 && strcmp(argv[1], "--self-test") == 0) {
        return ucad_self_test();
    }

    UcadTuning tune;
    ucad_tuning_default(&tune);
    char tune_path[512];
    if (ucad_tuning_load_search(&tune, tune_path, sizeof tune_path) && tune_path[0]) {
        fprintf(stderr, "ucad: input tuning %s\n", tune_path);
    }

    UcadPlatform *platform = NULL;
    if (!ucad_platform_open(&platform, 1280, 800)) {
        fprintf(stderr, "ucad: cannot open a window\n");
        return 1;
    }
    UcadGpu *gpu = NULL;
    if (!ucad_gpu_create(ucad_platform_native(platform), &gpu)) {
        fprintf(stderr, "ucad: cannot create the gpu backend\n");
        ucad_platform_close(platform);
        return 1;
    }
    UcadGpuInfo info;
    ucad_gpu_info(gpu, &info);
    fprintf(stderr, "ucad: %s on %s\n", info.backend, info.device);

    UcadNative *native = ucad_platform_native(platform);
    float scale = native->scale > 0.0f ? native->scale : 1.0f;
    uint32_t width = native->width_px;
    uint32_t height = native->height_px;
    UcadView view;
    ucad_view_init(&view, UCAD_REFERENCE_LOGICAL_PX * (double)scale);
    UcadShell shell;
    ucad_shell_init(&shell);
    UcadLayout layout;
    ucad_layout_build(&layout, (float)width, (float)height, scale, 0);
    UcadFrame frame;
    memset(&frame, 0, sizeof frame);
    UcadJobs *jobs = ucad_jobs_create(0);

    int left = 0;
    int middle = 0;
    int space = 0;
    int panning = 0;
    int have_cursor = 0;
    double cursor_x = 0.0;
    double cursor_y = 0.0;
    double last_time = ucad_time_sec();
    double fps = 60.0;

    for (;;) {
        ucad_layout_build(&layout, (float)width, (float)height, scale, shell.command_open);
        UcadEvent events[128];
        int count = ucad_platform_poll(platform, events, 128);
        if (count < 0) {
            break;
        }
        for (int i = 0; i < count; i++) {
            UcadEvent *event = &events[i];
            if (event->kind == UCAD_EVENT_CLOSE) {
                count = -1;
                break;
            }
            if (event->kind == UCAD_EVENT_RESIZE) {
                if (scale > 0.0f && event->scale > 0.0f && event->scale != scale) {
                    ucad_view_scale_by(&view, (double)event->scale / (double)scale);
                }
                width = event->width_px;
                height = event->height_px;
                scale = event->scale > 0.0f ? event->scale : 1.0f;
                ucad_gpu_resize(gpu, width, height, scale);
                ucad_layout_build(&layout, (float)width, (float)height, scale, shell.command_open);
            } else if (event->kind == UCAD_EVENT_MOUSE_MOVE) {
                double x = event->x * (double)scale;
                double y = event->y * (double)scale;
                if (panning && have_cursor) {
                    ucad_view_pan_pixels(&view, x - cursor_x, -(y - cursor_y), &tune);
                }
                cursor_x = x;
                cursor_y = y;
                have_cursor = 1;
            } else if (event->kind == UCAD_EVENT_MOUSE_BUTTON) {
                if (event->button == 0) {
                    left = event->pressed;
                } else if (event->button == 2) {
                    middle = event->pressed;
                }
                panning = middle || (space && left);
                cursor_x = event->x * (double)scale;
                cursor_y = event->y * (double)scale;
                have_cursor = 1;
                if (event->pressed && event->button == 0 && !space) {
                    int activity = ucad_shell_activity_at(&layout, (float)cursor_x, (float)cursor_y);
                    if (activity >= 0) {
                        shell.activity = activity;
                        const char *names[] = {"Drawings", "Layers", "Settings"};
                        snprintf(shell.status, sizeof shell.status, "%s", names[activity]);
                    }
                }
            } else if (event->kind == UCAD_EVENT_SCROLL) {
                double dx = 0.0;
                double dy = 0.0;
                ucad_scroll_to_pixels(&tune, event->dx, event->dy, event->precise, &dx, &dy);
                if (event->precise) {
                    dx *= (double)scale;
                    dy *= (double)scale;
                }
                int zoom = 1;
                if (event->mods & (UCAD_MOD_CTRL | UCAD_MOD_ALT | UCAD_MOD_SUPER)) {
                    zoom = 1;
                } else if (event->mods & UCAD_MOD_SHIFT) {
                    zoom = 0;
                } else if (event->precise && tune.precise_scroll_pans) {
                    zoom = 0;
                }
                double x = event->x * (double)scale;
                double y = event->y * (double)scale;
                if (zoom) {
                    ucad_view_zoom_at(&view, layout.viewport, x, y, dy, &tune);
                } else {
                    ucad_view_pan_pixels(&view, dx, dy, &tune);
                }
            } else if (event->kind == UCAD_EVENT_TEXT) {
                ucad_shell_text(&shell, event->text);
            } else if (event->kind == UCAD_EVENT_KEY) {
                if (event->key == UCAD_KEY_SPACE) {
                    space = event->pressed;
                    panning = middle || (space && left);
                }
                if (event->pressed && ucad_shell_key(&shell, event->key, 1) == UCAD_SHELL_SUBMIT) {
                    ucad_shell_submit(&shell, &view, &tune, scale);
                }
            }
        }
        if (count < 0) {
            break;
        }

        double now = ucad_time_sec();
        double dt = now - last_time;
        last_time = now;
        if (dt > 0.1) {
            dt = 0.1;
        }
        ucad_view_smooth(&view, dt, &tune);
        if (dt > 0.0) {
            fps = fps * 0.9 + (1.0 / dt) * 0.1;
        }

        ucad_layout_build(&layout, (float)width, (float)height, scale, shell.command_open);
        int inside = have_cursor && cursor_inside(&layout, cursor_x, cursor_y);
        double world_x = 0.0;
        double world_y = 0.0;
        if (inside) {
            ucad_view_screen_to_world(&view, layout.viewport, cursor_x, cursor_y, &world_x, &world_y);
        }
        ucad_frame_reset(&frame);
        ucad_scene_build(&frame, jobs, &view, &layout, &shell, &tune, world_x, world_y, inside, fps,
                         info.backend);

        UcadColor clear;
        clear.r = ucad_srgb_to_linear(0x1e / 255.0f);
        clear.g = clear.r;
        clear.b = clear.r;
        clear.a = 1.0f;
        if (!ucad_gpu_begin(gpu, clear)) {
            usleep(1000);
            continue;
        }
        if (layout.viewport.w >= 1.0f && layout.viewport.h >= 1.0f) {
            ucad_gpu_scissor(gpu, (int)layout.viewport.x, (int)layout.viewport.y,
                             (int)layout.viewport.w, (int)layout.viewport.h);
        } else {
            ucad_gpu_scissor(gpu, 0, 0, 0, 0);
        }
        ucad_gpu_lines(gpu, frame.lines, frame.line_count);
        ucad_gpu_scissor(gpu, 0, 0, -1, -1);
        ucad_gpu_rects(gpu, frame.rects, frame.rect_count);
        ucad_gpu_glyphs(gpu, frame.glyphs, frame.glyph_count);
        ucad_gpu_end(gpu);
    }

    ucad_frame_free(&frame);
    ucad_jobs_destroy(jobs);
    ucad_gpu_destroy(gpu);
    ucad_platform_close(platform);
    return 0;
}
