#include "ucad.h"
#include "native.h"

#include <math.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

static int cursor_inside(const UcadLayout *layout, double x, double y)
{
    return x >= layout->viewport.x && y >= layout->viewport.y &&
           x < layout->viewport.x + layout->viewport.w &&
           y < layout->viewport.y + layout->viewport.h;
}

/* A draw command, or a move, copy, mirror, rotate, break, or dimension point, can acquire parallel. */
static int snap_point_pending(const UcadShell *shell, double *from_x, double *from_y, int *have_from)
{
    if (!shell || !from_x || !from_y || !have_from) {
        return 0;
    }
    if (shell->draw_mode != UCAD_DRAW_NONE) {
        *from_x = shell->draw_x;
        *from_y = shell->draw_y;
        *have_from = shell->draw_points > 0;
        return 1;
    }
    int phase = shell->pick_phase;
    int point = phase == UCAD_PICK_BREAK_FIRST || phase == UCAD_PICK_BREAK_SECOND ||
                phase == UCAD_PICK_MOVE_BASE || phase == UCAD_PICK_MOVE_SECOND ||
                phase == UCAD_PICK_MOVE_DISP || phase == UCAD_PICK_COPY_BASE ||
                phase == UCAD_PICK_COPY_SECOND || phase == UCAD_PICK_COPY_DISP ||
                phase == UCAD_PICK_MIRROR_FIRST || phase == UCAD_PICK_MIRROR_SECOND ||
                phase == UCAD_PICK_ROTATE_BASE || phase == UCAD_PICK_ROTATE_ANGLE ||
                phase == UCAD_PICK_ROTATE_REF || phase == UCAD_PICK_ROTATE_REF2 ||
                phase == UCAD_PICK_ROTATE_NEW || phase == UCAD_PICK_ROTATE_NEW1 ||
                phase == UCAD_PICK_ROTATE_NEW2 || phase == UCAD_PICK_DIM_FIRST ||
                phase == UCAD_PICK_DIM_SECOND || phase == UCAD_PICK_DIM_PLACE ||
                phase == UCAD_PICK_DIM_ANGLE || phase == UCAD_PICK_DIM_ANGLE2 ||
                phase == UCAD_PICK_DIM_RADIUS_PLACE || phase == UCAD_PICK_DIM_DIAMETER_PLACE ||
                phase == UCAD_PICK_DIM_ANGULAR_VERTEX || phase == UCAD_PICK_DIM_ANGULAR_FIRST ||
                phase == UCAD_PICK_DIM_ANGULAR_SECOND || phase == UCAD_PICK_DIM_ANGULAR_PLACE;
    if (!point) {
        return 0;
    }
    if (phase == UCAD_PICK_ROTATE_REF2 || phase == UCAD_PICK_ROTATE_NEW2) {
        *from_x = shell->circle_x;
        *from_y = shell->circle_y;
    } else if (phase == UCAD_PICK_DIM_PLACE) {
        *from_x = shell->circle_x;
        *from_y = shell->circle_y;
    } else if (phase == UCAD_PICK_DIM_ANGLE2) {
        *from_x = shell->dim_ax;
        *from_y = shell->dim_ay;
    } else if (phase == UCAD_PICK_DIM_ANGULAR_SECOND) {
        *from_x = shell->circle_x;
        *from_y = shell->circle_y;
    } else {
        *from_x = shell->pick_x;
        *from_y = shell->pick_y;
    }
    *have_from = phase == UCAD_PICK_BREAK_SECOND || phase == UCAD_PICK_MOVE_SECOND ||
                 phase == UCAD_PICK_COPY_SECOND || phase == UCAD_PICK_MIRROR_SECOND ||
                 phase == UCAD_PICK_ROTATE_ANGLE || phase == UCAD_PICK_ROTATE_REF2 ||
                 phase == UCAD_PICK_ROTATE_NEW || phase == UCAD_PICK_ROTATE_NEW2 ||
                 phase == UCAD_PICK_DIM_SECOND || phase == UCAD_PICK_DIM_PLACE ||
                 phase == UCAD_PICK_DIM_ANGLE2 || phase == UCAD_PICK_DIM_RADIUS_PLACE ||
                 phase == UCAD_PICK_DIM_DIAMETER_PLACE || phase == UCAD_PICK_DIM_ANGULAR_FIRST ||
                 phase == UCAD_PICK_DIM_ANGULAR_SECOND || phase == UCAD_PICK_DIM_ANGULAR_PLACE;
    return 1;
}

static float panel_px(const UcadShell *shell, const UcadDrawing *drawing, float width, float height,
                      float scale)
{
    return ucad_panel_width(shell, drawing, width, height, scale);
}

static void bind_doc(UcadDocs *docs, UcadDrawing **drawing, UcadView **view)
{
    if (docs->count <= 0) {
        ucad_docs_add(docs);
    }
    if (docs->active < 0 || docs->active >= docs->count) {
        docs->active = 0;
    }
    *drawing = &docs->items[docs->active].drawing;
    *view = &docs->items[docs->active].view;
}

static void select_tab(UcadShell *shell, UcadDocs *docs, int index)
{
    if (!docs || index < 0 || index >= docs->count || index == docs->active) {
        return;
    }
    if (shell->close_phase || shell->layer_delete_phase || shell->label_phase || shell->units_phase ||
        shell->units_edit || shell->hatch_edit || shell->text_phase || shell->text_edit || shell->line_edit ||
        shell->dims_edit || shell->file_phase || shell->pick_phase) {
        shell->close_phase = 0;
        shell->quitting = 0;
        shell->layer_delete_phase = 0;
        shell->label_phase = 0;
        shell->label_line = -1;
        shell->units_phase = 0;
        shell->units_edit = 0;
        shell->units_menu = 0;
        shell->units_scroll = 0;
        shell->hatch_edit = 0;
        shell->hatch_menu = 0;
        shell->hatch_scroll = 0;
        shell->text_phase = 0;
        shell->text_fit = 0;
        shell->text_count = 0;
        shell->text_body_len = 0;
        shell->text_body[0] = 0;
        shell->text_edit = 0;
        shell->text_menu = 0;
        shell->text_scroll = 0;
        shell->line_edit = 0;
        shell->line_menu = 0;
        shell->line_scroll = 0;
        shell->dims_edit = 0;
        shell->dims_menu = 0;
        shell->dims_scroll = 0;
        shell->file_phase = 0;
        shell->file_menu = 0;
        shell->file_edit = 0;
        shell->file_scroll = 0;
        shell->file_press = 0;
        ucad_shell_drop_fillet(shell);
        shell->fillet_multiple = 0;
        shell->fillet_back = 0;
        shell->fillet_done = 0;
        shell->pick_phase = UCAD_PICK_NONE;
        shell->pick_line = -1;
        shell->rotate_copy = 0;
        shell->rotate_ref = 0.0;
        shell->sel_down = 0;
        shell->sel_dragging = 0;
        ucad_osnap_drop_point(shell);
        shell->command_open = 0;
        shell->command_len = 0;
        shell->caret = 0;
        shell->command[0] = 0;
        shell->history_browse = -1;
        snprintf(shell->status, sizeof shell->status, "*Cancel*");
    } else if (shell->draw_mode != UCAD_DRAW_NONE) {
        shell->draw_mode = UCAD_DRAW_NONE;
        shell->draw_points = 0;
        ucad_osnap_drop_point(shell);
        shell->command_open = 0;
        shell->command_len = 0;
        shell->caret = 0;
        shell->command[0] = 0;
        shell->history_browse = -1;
        snprintf(shell->status, sizeof shell->status, "*Cancel*");
    }
    shell->label_drag = 0;
    shell->label_entity = -1;
    shell->hatch_menu = 0;
    shell->hatch_edit = 0;
    shell->hatch_scroll = 0;
    shell->text_menu = 0;
    shell->text_edit = 0;
    shell->text_scroll = 0;
    shell->line_menu = 0;
    shell->line_edit = 0;
    shell->line_scroll = 0;
    shell->dims_menu = 0;
    shell->dims_edit = 0;
    shell->dims_scroll = 0;
    shell->file_menu = 0;
    shell->file_edit = 0;
    shell->file_scroll = 0;
    shell->file_press = 0;
    shell->file_phase = 0;
    docs->active = index;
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
    UcadShell shell;
    ucad_shell_init(&shell);
    UcadDocs docs;
    ucad_docs_init(&docs, UCAD_REFERENCE_LOGICAL_PX * (double)scale);
    shell.docs = &docs;
    UcadDrawing *drawing = &docs.items[docs.active].drawing;
    UcadView *view = &docs.items[docs.active].view;
    UcadLayout layout;
    ucad_layout_build(&layout, (float)width, (float)height, scale, 0, 0);
    UcadFrame frame;
    memset(&frame, 0, sizeof frame);
    UcadJobs *jobs = ucad_jobs_create(0);
    int need_extents = 0;
    int loaded_dxf = 0;
    if (argc > 1) {
        char error[512];
        if (!ucad_dxf_load(drawing, argv[1], error, sizeof error)) {
            fprintf(stderr, "ucad: %s\n", error);
            snprintf(shell.status, sizeof shell.status, "%s", error);
        } else {
            ucad_drawing_status(drawing, shell.status, sizeof shell.status);
            ucad_shell_show_style(&shell);
            need_extents = 1;
            loaded_dxf = 1;
        }
    }
    /* A saved DXF keeps its own units, hatch, line, and dimensions. Grid, dropdown
       transparency, and the View status readouts always come from the home file.
       A missing file stays at the defaults. */
    if (ucad_config_load(&shell, drawing, NULL, !loaded_dxf) < 0) {
        fprintf(stderr, "ucad: cannot read global settings\n");
    }

    ucad_platform_sync_cards(platform, shell.cards, shell.card_count);
    ucad_platform_sync_status(platform, shell.status_show, UCAD_STATUS_COUNT);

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
        ucad_layout_build(&layout, (float)width, (float)height, scale, shell.command_open,
                          panel_px(&shell, drawing, (float)width, (float)height, scale));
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
            if (event->kind == UCAD_EVENT_MENU) {
                if (event->key == UCAD_MENU_QUIT) {
                    ucad_shell_quit(&shell, drawing);
                    bind_doc(&docs, &drawing, &view);
                    if (shell.request_quit) {
                        count = -1;
                        break;
                    }
                } else if (event->key >= UCAD_MENU_STATUS &&
                           event->key < UCAD_MENU_STATUS + UCAD_STATUS_COUNT) {
                    ucad_shell_toggle_status(&shell, event->key);
                } else {
                    ucad_shell_toggle_card(&shell, drawing, event->key);
                }
                continue;
            }
            if (event->kind == UCAD_EVENT_RESIZE) {
                if (scale > 0.0f && event->scale > 0.0f && event->scale != scale) {
                    double factor = (double)event->scale / (double)scale;
                    for (int d = 0; d < docs.count; d++) {
                        ucad_view_scale_by(&docs.items[d].view, factor);
                    }
                }
                width = event->width_px;
                height = event->height_px;
                scale = event->scale > 0.0f ? event->scale : 1.0f;
                ucad_gpu_resize(gpu, width, height, scale);
                ucad_layout_build(&layout, (float)width, (float)height, scale, shell.command_open,
                          panel_px(&shell, drawing, (float)width, (float)height, scale));
            } else if (event->kind == UCAD_EVENT_MOUSE_MOVE) {
                double x = event->x * (double)scale;
                double y = event->y * (double)scale;
                if (shell.panel_drag) {
                    ucad_panel_drag_to(&shell, (float)width, (float)height, scale, (float)x);
                } else if (shell.settings_drag) {
                    ucad_settings_drag(&shell, &layout, drawing, (float)x);
                } else if (panning && have_cursor) {
                    shell.sel_down = 0;
                    shell.sel_dragging = 0;
                    ucad_view_pan_pixels(view, x - cursor_x, -(y - cursor_y), &tune);
                } else if (shell.label_drag) {
                    ucad_shell_label_drag(&shell, drawing, view, layout.viewport, x, y);
                } else if (shell.sel_down) {
                    ucad_shell_select_move(&shell, x, y);
                }
                cursor_x = x;
                cursor_y = y;
                have_cursor = 1;
                if (cursor_inside(&layout, cursor_x, cursor_y)) {
                    double from_x = 0.0;
                    double from_y = 0.0;
                    int have_from = 0;
                    if (snap_point_pending(&shell, &from_x, &from_y, &have_from)) {
                        double world_x = 0.0;
                        double world_y = 0.0;
                        ucad_view_screen_to_world(view, layout.viewport, cursor_x, cursor_y, &world_x, &world_y);
                        UcadSnap snap;
                        ucad_snap_resolve(drawing, &shell, view->pixels_per_unit, from_x, from_y, have_from, world_x,
                                          world_y, &snap);
                        ucad_shell_set_aim(&shell, world_x, world_y);
                    }
                }
            } else if (event->kind == UCAD_EVENT_MOUSE_BUTTON) {
                if (event->button == 0) {
                    left = event->pressed;
                } else if (event->button == 2) {
                    middle = event->pressed;
                }
                if (!left) {
                    shell.panel_drag = 0;
                    shell.settings_drag = 0;
                    shell.file_press = 0;
                    ucad_shell_label_release(&shell);
                }
                panning = middle || (space && left);
                cursor_x = event->x * (double)scale;
                cursor_y = event->y * (double)scale;
                have_cursor = 1;
                if (!left && shell.sel_down) {
                    ucad_shell_select_release(&shell, drawing, view, layout.viewport, cursor_x, cursor_y,
                                              event->mods & UCAD_MOD_SHIFT);
                }
                if (event->pressed && event->button == 0 && !space) {
                    float px = (float)cursor_x;
                    float py = (float)cursor_y;
                    int close_tab = ucad_tab_close_at(&shell, &layout, px, py);
                    int tab = ucad_tab_at(&shell, &layout, px, py);
                    UcadPanelHit panel_hit;
                    if (close_tab >= 0) {
                        ucad_shell_close_tab(&shell, drawing, close_tab);
                        bind_doc(&docs, &drawing, &view);
                    } else if (tab >= 0) {
                        select_tab(&shell, &docs, tab);
                        bind_doc(&docs, &drawing, &view);
                    } else if (ucad_panel_hit(&shell, &layout, drawing, px, py, &panel_hit)) {
                        if (panel_hit.action != UCAD_PANEL_UNITS && panel_hit.action != UCAD_PANEL_SETTINGS &&
                            panel_hit.action != UCAD_PANEL_OSNAP &&
                            (shell.units_menu || shell.units_edit)) {
                            UcadPanelHit dismiss;
                            memset(&dismiss, 0, sizeof dismiss);
                            dismiss.action = UCAD_PANEL_UNITS;
                            dismiss.card = -1;
                            dismiss.row = -1;
                            ucad_units_click(&shell, drawing, &dismiss);
                        }
                        if (panel_hit.action != UCAD_PANEL_HATCH && panel_hit.action != UCAD_PANEL_SETTINGS &&
                            panel_hit.action != UCAD_PANEL_OSNAP &&
                            (shell.hatch_menu || shell.hatch_edit)) {
                            UcadPanelHit dismiss;
                            memset(&dismiss, 0, sizeof dismiss);
                            dismiss.action = UCAD_PANEL_HATCH;
                            dismiss.part = UCAD_HATCH_DISMISS;
                            dismiss.card = -1;
                            dismiss.row = -1;
                            ucad_hatch_click(&shell, drawing, &dismiss);
                        }
                        if (panel_hit.action != UCAD_PANEL_TEXT && panel_hit.action != UCAD_PANEL_SETTINGS &&
                            panel_hit.action != UCAD_PANEL_OSNAP &&
                            (shell.text_menu || shell.text_edit)) {
                            UcadPanelHit dismiss;
                            memset(&dismiss, 0, sizeof dismiss);
                            dismiss.action = UCAD_PANEL_TEXT;
                            dismiss.part = UCAD_TEXT_DISMISS;
                            dismiss.card = -1;
                            dismiss.row = -1;
                            ucad_text_click(&shell, drawing, &dismiss);
                        }
                        if (panel_hit.action != UCAD_PANEL_LINE && panel_hit.action != UCAD_PANEL_SETTINGS &&
                            panel_hit.action != UCAD_PANEL_OSNAP &&
                            (shell.line_menu || shell.line_edit)) {
                            UcadPanelHit dismiss;
                            memset(&dismiss, 0, sizeof dismiss);
                            dismiss.action = UCAD_PANEL_LINE;
                            dismiss.part = UCAD_LINE_DISMISS;
                            dismiss.card = -1;
                            dismiss.row = -1;
                            ucad_line_click(&shell, drawing, &dismiss);
                        }
                        if (panel_hit.action != UCAD_PANEL_FILE && panel_hit.action != UCAD_PANEL_SETTINGS &&
                            panel_hit.action != UCAD_PANEL_OSNAP &&
                            (shell.file_menu || shell.file_edit)) {
                            UcadPanelHit dismiss;
                            memset(&dismiss, 0, sizeof dismiss);
                            dismiss.action = UCAD_PANEL_FILE;
                            dismiss.part = UCAD_FILE_DISMISS;
                            dismiss.card = -1;
                            dismiss.row = -1;
                            ucad_file_click(&shell, drawing, &dismiss);
                        }
                        if (panel_hit.action != UCAD_PANEL_DIM && panel_hit.action != UCAD_PANEL_SETTINGS &&
                            panel_hit.action != UCAD_PANEL_OSNAP &&
                            (shell.dims_menu || shell.dims_edit)) {
                            UcadPanelHit dismiss;
                            memset(&dismiss, 0, sizeof dismiss);
                            dismiss.action = UCAD_PANEL_DIM;
                            dismiss.part = UCAD_DIM_DISMISS;
                            dismiss.card = -1;
                            dismiss.row = -1;
                            ucad_dim_click(&shell, drawing, &dismiss);
                        }
                        if (panel_hit.action == UCAD_PANEL_COLLAPSE) {
                            ucad_panel_collapse(&shell);
                        } else if (panel_hit.action == UCAD_PANEL_CLOSE) {
                            ucad_panel_close_card(&shell, panel_hit.card);
                        } else if (panel_hit.action == UCAD_PANEL_LINEWEIGHT) {
                            drawing->lwdisplay = !drawing->lwdisplay;
                            drawing->modified = 1;
                        } else if (panel_hit.action == UCAD_PANEL_DRAG) {
                            shell.panel_drag = 1;
                            ucad_panel_drag_to(&shell, (float)width, (float)height, scale, px);
                        } else if (panel_hit.action == UCAD_PANEL_LAYER) {
                            ucad_layer_click(&shell, drawing, &layout, &panel_hit, ucad_time_sec());
                        } else if (panel_hit.action == UCAD_PANEL_UNITS) {
                            ucad_units_click(&shell, drawing, &panel_hit);
                        } else if (panel_hit.action == UCAD_PANEL_HATCH) {
                            ucad_hatch_click(&shell, drawing, &panel_hit);
                        } else if (panel_hit.action == UCAD_PANEL_SETTINGS) {
                            ucad_settings_click(&shell, &panel_hit);
                        } else if (panel_hit.action == UCAD_PANEL_OSNAP) {
                            ucad_osnap_click(&shell, &panel_hit);
                        } else if (panel_hit.action == UCAD_PANEL_TEXT) {
                            ucad_text_click(&shell, drawing, &panel_hit);
                        } else if (panel_hit.action == UCAD_PANEL_LINE) {
                            ucad_line_click(&shell, drawing, &panel_hit);
                        } else if (panel_hit.action == UCAD_PANEL_DIM) {
                            ucad_dim_click(&shell, drawing, &panel_hit);
                        } else if (panel_hit.action == UCAD_PANEL_FILE) {
                            ucad_file_click(&shell, drawing, &panel_hit);
                        }
                    } else if (shell.palette_on || shell.layer_edit || shell.units_menu || shell.units_edit ||
                               shell.hatch_menu || shell.hatch_edit || shell.text_menu || shell.text_edit ||
                               shell.line_menu || shell.line_edit || shell.dims_menu || shell.dims_edit ||
                               shell.file_menu || shell.file_edit) {
                        if (shell.palette_on || shell.layer_edit) {
                            UcadPanelHit dismiss;
                            memset(&dismiss, 0, sizeof dismiss);
                            dismiss.action = UCAD_PANEL_LAYER;
                            dismiss.part = UCAD_LAYER_DISMISS;
                            dismiss.card = -1;
                            dismiss.row = -1;
                            ucad_layer_click(&shell, drawing, &layout, &dismiss, ucad_time_sec());
                        }
                        if (shell.units_menu || shell.units_edit) {
                            UcadPanelHit dismiss;
                            memset(&dismiss, 0, sizeof dismiss);
                            dismiss.action = UCAD_PANEL_UNITS;
                            dismiss.part = UCAD_UNITS_DISMISS;
                            dismiss.card = -1;
                            dismiss.row = -1;
                            ucad_units_click(&shell, drawing, &dismiss);
                        }
                        if (shell.hatch_menu || shell.hatch_edit) {
                            UcadPanelHit dismiss;
                            memset(&dismiss, 0, sizeof dismiss);
                            dismiss.action = UCAD_PANEL_HATCH;
                            dismiss.part = UCAD_HATCH_DISMISS;
                            dismiss.card = -1;
                            dismiss.row = -1;
                            ucad_hatch_click(&shell, drawing, &dismiss);
                        }
                        if (shell.text_menu || shell.text_edit) {
                            UcadPanelHit dismiss;
                            memset(&dismiss, 0, sizeof dismiss);
                            dismiss.action = UCAD_PANEL_TEXT;
                            dismiss.part = UCAD_TEXT_DISMISS;
                            dismiss.card = -1;
                            dismiss.row = -1;
                            ucad_text_click(&shell, drawing, &dismiss);
                        }
                        if (shell.line_menu || shell.line_edit) {
                            UcadPanelHit dismiss;
                            memset(&dismiss, 0, sizeof dismiss);
                            dismiss.action = UCAD_PANEL_LINE;
                            dismiss.part = UCAD_LINE_DISMISS;
                            dismiss.card = -1;
                            dismiss.row = -1;
                            ucad_line_click(&shell, drawing, &dismiss);
                        }
                        if (shell.dims_menu || shell.dims_edit) {
                            UcadPanelHit dismiss;
                            memset(&dismiss, 0, sizeof dismiss);
                            dismiss.action = UCAD_PANEL_DIM;
                            dismiss.part = UCAD_DIM_DISMISS;
                            dismiss.card = -1;
                            dismiss.row = -1;
                            ucad_dim_click(&shell, drawing, &dismiss);
                        }
                        if (shell.file_menu || shell.file_edit) {
                            UcadPanelHit dismiss;
                            memset(&dismiss, 0, sizeof dismiss);
                            dismiss.action = UCAD_PANEL_FILE;
                            dismiss.part = UCAD_FILE_DISMISS;
                            dismiss.card = -1;
                            dismiss.row = -1;
                            ucad_file_click(&shell, drawing, &dismiss);
                        }
                    } else if (shell.draw_mode != UCAD_DRAW_NONE &&
                               px >= layout.viewport.x && py >= layout.viewport.y &&
                               px < layout.viewport.x + layout.viewport.w &&
                               py < layout.viewport.y + layout.viewport.h) {
                        double world_x = 0.0;
                        double world_y = 0.0;
                        ucad_view_screen_to_world(view, layout.viewport, cursor_x, cursor_y, &world_x,
                                                  &world_y);
                        UcadSnap snap;
                        ucad_osnap_track(&shell, drawing, view->pixels_per_unit, shell.draw_x, shell.draw_y,
                                         shell.draw_points > 0, world_x, world_y);
                        ucad_snap_resolve(drawing, &shell, view->pixels_per_unit, shell.draw_x,
                                          shell.draw_y, shell.draw_points > 0, world_x, world_y, &snap);
                        if (snap.use) {
                            double pad = 0.0;
                            if (view->pixels_per_unit > 0.0) {
                                pad = 10.0 / view->pixels_per_unit;
                            }
                            ucad_shell_pick(&shell, drawing, snap.x, snap.y, pad);
                        } else {
                            ucad_shell_snap_miss(&shell);
                        }
                    } else if (shell.label_phase == 1 && px >= layout.viewport.x && py >= layout.viewport.y &&
                               px < layout.viewport.x + layout.viewport.w &&
                               py < layout.viewport.y + layout.viewport.h) {
                        ucad_shell_label_press(&shell, drawing, view, layout.viewport, cursor_x, cursor_y);
                    } else if (shell.label_phase == 0 && shell.draw_mode == UCAD_DRAW_NONE &&
                               px >= layout.viewport.x && py >= layout.viewport.y &&
                               px < layout.viewport.x + layout.viewport.w &&
                               py < layout.viewport.y + layout.viewport.h) {
                        int break_point = shell.pick_phase == UCAD_PICK_BREAK_FIRST ||
                                          shell.pick_phase == UCAD_PICK_BREAK_SECOND;
                        int text_point = shell.text_phase == UCAD_TEXT_PHASE_START ||
                                         shell.text_phase == UCAD_TEXT_PHASE_SECOND ||
                                         shell.text_phase == UCAD_TEXT_PHASE_INSERT;
                        if (shell.text_phase == 0 && !break_point) {
                            ucad_shell_label_press(&shell, drawing, view, layout.viewport, cursor_x, cursor_y);
                        }
                        if (text_point || (shell.text_phase == 0 && (break_point || !shell.label_drag))) {
                            ucad_shell_select_press(&shell, drawing, cursor_x, cursor_y);
                        }
                    } else {
                        int click_inside = cursor_inside(&layout, cursor_x, cursor_y);
                        if (!ucad_status_osnap_click(&shell, &layout, view, drawing, scale, click_inside, 0.0, 0.0,
                                                     info.backend, fps, px, py)) {
                            int activity = ucad_shell_activity_at(&layout, px, py);
                            if (activity >= 0) {
                                shell.activity = activity;
                                if (shell.draw_mode == UCAD_DRAW_NONE) {
                                    const char *names[] = {"Drawings", "Layers", "Global settings"};
                                    if (activity == 1) {
                                        ucad_shell_show_layers(&shell, drawing);
                                    } else if (activity == 2) {
                                        ucad_shell_show_settings(&shell);
                                    }
                                    snprintf(shell.status, sizeof shell.status, "%s", names[activity]);
                                }
                            }
                        }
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
                UcadPanelHit panel_hit;
                if (ucad_panel_hit(&shell, &layout, drawing, (float)x, (float)y, &panel_hit)) {
                    if (panel_hit.action == UCAD_PANEL_FILE && panel_hit.card < 0 && shell.file_menu) {
                        ucad_file_scroll(&shell, dy);
                    } else if (panel_hit.action == UCAD_PANEL_DIM && panel_hit.card < 0 && shell.dims_menu) {
                        ucad_dim_scroll(&shell, drawing, dy);
                    } else if (panel_hit.action == UCAD_PANEL_LINE && panel_hit.card < 0 && shell.line_menu) {
                        ucad_line_scroll(&shell, drawing, dy);
                    } else if (panel_hit.action == UCAD_PANEL_TEXT && panel_hit.card < 0 && shell.text_menu) {
                        ucad_text_scroll(&shell, drawing, dy);
                    } else if (panel_hit.action == UCAD_PANEL_HATCH && panel_hit.card < 0 && shell.hatch_menu) {
                        ucad_hatch_scroll(&shell, dy);
                    } else if (panel_hit.action == UCAD_PANEL_UNITS && panel_hit.card < 0 && shell.units_menu) {
                        ucad_units_scroll(&shell, dy);
                    } else {
                        ucad_panel_scroll(&shell, &layout, drawing, dy);
                    }
                } else if (zoom) {
                    if (event->precise) {
                        ucad_view_zoom_at(view, layout.viewport, x, y,
                                          dy * ucad_zoomfactor_precise_gain(&tune), &tune);
                    } else {
                        ucad_view_zoom_by(view, layout.viewport, x, y,
                                          ucad_zoomfactor_scale(&tune, event->dy), &tune);
                    }
                } else {
                    ucad_view_pan_pixels(view, dx, dy, &tune);
                }
            } else if (event->kind == UCAD_EVENT_TEXT) {
                if (!ucad_file_input(&shell, drawing, view, &tune, layout.viewport.w, layout.viewport.h, 0,
                                     event->text, 1) &&
                    !ucad_dim_input(&shell, drawing, 0, event->text, 1) &&
                    !ucad_line_input(&shell, drawing, 0, event->text, 1) &&
                    !ucad_text_input(&shell, drawing, 0, event->text, 1) &&
                    !ucad_hatch_input(&shell, drawing, 0, event->text, 1) &&
                    !ucad_units_input(&shell, drawing, 0, event->text, 1) &&
                    !ucad_layer_input(&shell, drawing, 0, event->text, 1)) {
                    ucad_shell_text(&shell, event->text);
                }
            } else if (event->kind == UCAD_EVENT_KEY) {
                int file_took = event->pressed &&
                                ucad_file_input(&shell, drawing, view, &tune, layout.viewport.w, layout.viewport.h,
                                                event->key, 0, 0);
                if (file_took) {
                    bind_doc(&docs, &drawing, &view);
                }
                int dim_took = !file_took && event->pressed && ucad_dim_input(&shell, drawing, event->key, 0, 0);
                int line_took = !file_took && !dim_took && event->pressed &&
                                ucad_line_input(&shell, drawing, event->key, 0, 0);
                int text_took = !file_took && !dim_took && !line_took && event->pressed &&
                                ucad_text_input(&shell, drawing, event->key, 0, 0);
                int hatch_took = !file_took && !dim_took && !line_took && !text_took && event->pressed &&
                                 ucad_hatch_input(&shell, drawing, event->key, 0, 0);
                int units_took = !file_took && !dim_took && !line_took && !text_took && !hatch_took &&
                                 event->pressed && ucad_units_input(&shell, drawing, event->key, 0, 0);
                int layer_took = !file_took && !dim_took && !line_took && !text_took && !hatch_took && !units_took &&
                                 event->pressed && ucad_layer_input(&shell, drawing, event->key, 0, 0);
                int field_took =
                    file_took || dim_took || line_took || text_took || hatch_took || units_took || layer_took;
                if (!field_took && event->key == UCAD_KEY_SPACE) {
                    space = event->pressed;
                    panning = middle || (space && left);
                }
                int delete_key = event->key == UCAD_KEY_DELETE ||
                                 (event->key == UCAD_KEY_BACKSPACE && !shell.command_open);
                if (!field_took && event->pressed && event->key == UCAD_KEY_ESCAPE) {
                    ucad_shell_escape(&shell, drawing);
                } else if (!field_took && event->pressed && delete_key && ucad_shell_delete(&shell, drawing)) {
                    /* Delete erases. Forward-delete also removes the character at the caret. */
                } else if (!field_took && event->pressed && ucad_shell_key(&shell, event->key, 1) == UCAD_SHELL_SUBMIT) {
                    ucad_shell_submit(&shell, view, &tune, scale, drawing, layout.viewport.w,
                                      layout.viewport.h);
                    bind_doc(&docs, &drawing, &view);
                    if (shell.request_quit) {
                        count = -1;
                        break;
                    }
                }
            }
        }
        if (count >= 0) {
            ucad_platform_sync_cards(platform, shell.cards, shell.card_count);
            ucad_platform_sync_status(platform, shell.status_show, UCAD_STATUS_COUNT);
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
        ucad_view_smooth(view, dt, &tune);
        if (dt > 0.0) {
            fps = fps * 0.9 + (1.0 / dt) * 0.1;
        }

        ucad_layout_build(&layout, (float)width, (float)height, scale, shell.command_open,
                          panel_px(&shell, drawing, (float)width, (float)height, scale));
        int resize_x = shell.panel_drag ||
                       (have_cursor && ucad_split_hit(&layout, (float)cursor_x, (float)cursor_y));
        ucad_platform_set_cursor(platform, resize_x ? UCAD_CURSOR_RESIZE_X : UCAD_CURSOR_ARROW);
        ucad_panel_reveal(&shell, &layout, drawing);
        if (need_extents && layout.viewport.w > 1.0f && layout.viewport.h > 1.0f) {
            ucad_drawing_fit_view(view, &tune, drawing, layout.viewport.w, layout.viewport.h);
            view->center_x = view->target_center_x;
            view->center_y = view->target_center_y;
            view->pixels_per_unit = exp(view->target_log_ppu);
            need_extents = 0;
        }
        int inside = have_cursor && cursor_inside(&layout, cursor_x, cursor_y);
        double world_x = 0.0;
        double world_y = 0.0;
        if (inside) {
            ucad_view_screen_to_world(view, layout.viewport, cursor_x, cursor_y, &world_x, &world_y);
            double from_x = 0.0;
            double from_y = 0.0;
            int have_from = 0;
            if (snap_point_pending(&shell, &from_x, &from_y, &have_from)) {
                ucad_osnap_track(&shell, drawing, view->pixels_per_unit, from_x, from_y, have_from, world_x,
                                 world_y);
            }
        }
        ucad_frame_reset(&frame);
        ucad_scene_build(&frame, jobs, view, &layout, &shell, &tune, world_x, world_y, inside, fps,
                         info.backend, drawing);

        UcadColor clear;
        clear.r = ucad_srgb_to_linear(0x1e / 255.0f);
        clear.g = clear.r;
        clear.b = clear.r;
        clear.a = 1.0f;
        if (!ucad_gpu_begin(gpu, clear)) {
            usleep(1000);
            continue;
        }
        int content_tris = frame.chrome_tri;
        int content_lines = frame.chrome_line;
        if (content_tris < 0) {
            content_tris = 0;
        }
        if (content_tris > frame.tri_count) {
            content_tris = frame.tri_count;
        }
        if (content_lines < 0) {
            content_lines = 0;
        }
        if (content_lines > frame.line_count) {
            content_lines = frame.line_count;
        }
        if (layout.viewport.w >= 1.0f && layout.viewport.h >= 1.0f) {
            ucad_gpu_scissor(gpu, (int)layout.viewport.x, (int)layout.viewport.y,
                             (int)layout.viewport.w, (int)layout.viewport.h);
        } else {
            ucad_gpu_scissor(gpu, 0, 0, 0, 0);
        }
        ucad_gpu_tris(gpu, frame.tris, content_tris);
        int line_cursor = 0;
        for (int mask_i = 0; mask_i < frame.mask_span_count; mask_i++) {
            UcadMask span = frame.mask_spans[mask_i];
            int end = span.after_line;
            if (end < line_cursor) {
                end = line_cursor;
            }
            if (end > content_lines) {
                end = content_lines;
            }
            if (end > line_cursor) {
                ucad_gpu_lines(gpu, frame.lines + line_cursor, end - line_cursor);
            }
            if (span.ntri > 0 && span.tri0 >= 0 && span.tri0 + span.ntri <= frame.mask_count) {
                ucad_gpu_tris(gpu, frame.masks + span.tri0, span.ntri);
            }
            line_cursor = end;
        }
        if (line_cursor < content_lines) {
            ucad_gpu_lines(gpu, frame.lines + line_cursor, content_lines - line_cursor);
        }
        ucad_gpu_scissor(gpu, 0, 0, -1, -1);
        int overlay_rect = frame.overlay_rect;
        int overlay_line = frame.overlay_line;
        int overlay_tri = frame.overlay_tri;
        int overlay_glyph = frame.overlay_glyph;
        if (overlay_rect < 0 || overlay_rect > frame.rect_count) {
            overlay_rect = frame.rect_count;
        }
        if (overlay_line < content_lines || overlay_line > frame.line_count) {
            overlay_line = frame.line_count;
        }
        if (overlay_tri < content_tris || overlay_tri > frame.tri_count) {
            overlay_tri = frame.tri_count;
        }
        if (overlay_glyph < 0 || overlay_glyph > frame.glyph_count) {
            overlay_glyph = frame.glyph_count;
        }
        ucad_gpu_rects(gpu, frame.rects, overlay_rect);
        if (content_tris < overlay_tri) {
            ucad_gpu_tris(gpu, frame.tris + content_tris, overlay_tri - content_tris);
        }
        if (content_lines < overlay_line) {
            ucad_gpu_lines(gpu, frame.lines + content_lines, overlay_line - content_lines);
        }
        ucad_gpu_glyphs(gpu, frame.glyphs, overlay_glyph);
        if (overlay_rect < frame.rect_count) {
            ucad_gpu_rects(gpu, frame.rects + overlay_rect, frame.rect_count - overlay_rect);
        }
        if (overlay_tri < frame.tri_count) {
            ucad_gpu_tris(gpu, frame.tris + overlay_tri, frame.tri_count - overlay_tri);
        }
        if (overlay_line < frame.line_count) {
            ucad_gpu_lines(gpu, frame.lines + overlay_line, frame.line_count - overlay_line);
        }
        if (overlay_glyph < frame.glyph_count) {
            ucad_gpu_glyphs(gpu, frame.glyphs + overlay_glyph, frame.glyph_count - overlay_glyph);
        }
        ucad_gpu_end(gpu);
    }

    ucad_docs_free(&docs);
    ucad_frame_free(&frame);
    ucad_jobs_destroy(jobs);
    ucad_gpu_destroy(gpu);
    ucad_platform_close(platform);
    return 0;
}
