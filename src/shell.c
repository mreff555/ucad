#include "ucad.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void ucad_shell_init(UcadShell *shell)
{
    memset(shell, 0, sizeof(*shell));
    snprintf(shell->status, sizeof shell->status, "Ready");
}

static float snap(float logical, float scale)
{
    return roundf(logical * scale);
}

void ucad_layout_build(UcadLayout *layout, float width_px, float height_px, float scale,
                       int command_open)
{
    if (scale <= 0.0f) {
        scale = 1.0f;
    }
    float activity = snap(48.0f, scale);
    float tabs = snap(35.0f, scale);
    float status = snap(22.0f, scale);
    float command = command_open ? snap(28.0f, scale) : 0.0f;
    if (activity > width_px) {
        activity = width_px;
    }
    if (tabs + status + command > height_px) {
        tabs = 0.0f;
        command = 0.0f;
    }
    layout->scale = scale;
    layout->activity.x = 0.0f;
    layout->activity.y = 0.0f;
    layout->activity.w = activity;
    layout->activity.h = height_px - status;
    layout->tabs.x = activity;
    layout->tabs.y = 0.0f;
    layout->tabs.w = width_px - activity;
    layout->tabs.h = tabs;
    layout->status.x = 0.0f;
    layout->status.y = height_px - status;
    layout->status.w = width_px;
    layout->status.h = status;
    layout->command.x = activity;
    layout->command.y = height_px - status - command;
    layout->command.w = width_px - activity;
    layout->command.h = command;
    layout->viewport.x = activity;
    layout->viewport.y = tabs;
    layout->viewport.w = width_px - activity;
    layout->viewport.h = height_px - status - command - tabs;
    if (layout->viewport.w < 0.0f) {
        layout->viewport.w = 0.0f;
    }
    if (layout->viewport.h < 0.0f) {
        layout->viewport.h = 0.0f;
    }
    if (layout->activity.h < 0.0f) {
        layout->activity.h = 0.0f;
    }
}

int ucad_shell_activity_at(const UcadLayout *layout, float x, float y)
{
    const UcadViewport *bar = &layout->activity;
    if (x < bar->x || x >= bar->x + bar->w || y < bar->y || y >= bar->y + bar->h) {
        return -1;
    }
    float stride = bar->w;
    if (stride < 1.0f) {
        return -1;
    }
    float y0 = bar->y + stride * 0.2f;
    int index = (int)floorf((y - y0) / stride);
    if (index < 0 || index > 2) {
        return -1;
    }
    return index;
}

static void insert_char(UcadShell *shell, char ch)
{
    if (shell->command_len >= (int)sizeof shell->command - 1) {
        return;
    }
    int caret = shell->caret;
    if (caret < 0 || caret > shell->command_len) {
        caret = shell->command_len;
    }
    memmove(shell->command + caret + 1, shell->command + caret,
            (size_t)(shell->command_len - caret + 1));
    shell->command[caret] = ch;
    shell->command_len++;
    shell->caret = caret + 1;
}

int ucad_shell_text(UcadShell *shell, unsigned codepoint)
{
    if (codepoint < 32 || codepoint > 126) {
        return UCAD_SHELL_IGNORED;
    }
    if (codepoint == ' ' && !shell->command_open) {
        return UCAD_SHELL_IGNORED;
    }
    if (!shell->command_open) {
        shell->command_open = 1;
        shell->command_len = 0;
        shell->caret = 0;
        shell->command[0] = 0;
    }
    insert_char(shell, (char)codepoint);
    return UCAD_SHELL_HANDLED;
}

int ucad_shell_key(UcadShell *shell, int key, int pressed)
{
    if (!pressed) {
        return UCAD_SHELL_IGNORED;
    }
    if (key == UCAD_KEY_SPACE) {
        if (!shell->command_open) {
            return UCAD_SHELL_IGNORED;
        }
        insert_char(shell, ' ');
        return UCAD_SHELL_HANDLED;
    }
    if (!shell->command_open) {
        return UCAD_SHELL_IGNORED;
    }
    if (key == UCAD_KEY_ESCAPE) {
        shell->command_open = 0;
        shell->command_len = 0;
        shell->caret = 0;
        shell->command[0] = 0;
        snprintf(shell->status, sizeof shell->status, "Ready");
        return UCAD_SHELL_HANDLED;
    }
    if (key == UCAD_KEY_RETURN) {
        return UCAD_SHELL_SUBMIT;
    }
    if (key == UCAD_KEY_BACKSPACE) {
        if (shell->caret > 0) {
            int caret = shell->caret;
            memmove(shell->command + caret - 1, shell->command + caret,
                    (size_t)(shell->command_len - caret + 1));
            shell->caret = caret - 1;
            shell->command_len--;
        }
        return UCAD_SHELL_HANDLED;
    }
    if (key == UCAD_KEY_LEFT && shell->caret > 0) {
        shell->caret--;
        return UCAD_SHELL_HANDLED;
    }
    if (key == UCAD_KEY_RIGHT && shell->caret < shell->command_len) {
        shell->caret++;
        return UCAD_SHELL_HANDLED;
    }
    return UCAD_SHELL_IGNORED;
}

static int tokenize(char *text, char **argv, int max_args)
{
    int count = 0;
    while (*text && count < max_args) {
        while (*text == ' ') {
            text++;
        }
        if (*text == 0) {
            break;
        }
        argv[count++] = text;
        while (*text && *text != ' ') {
            text++;
        }
        if (*text) {
            *text++ = 0;
        }
    }
    return count;
}

void ucad_shell_submit(UcadShell *shell, UcadView *view, UcadTuning *tune, float scale)
{
    char buffer[sizeof shell->command];
    memcpy(buffer, shell->command, sizeof buffer);
    shell->command_open = 0;
    shell->command_len = 0;
    shell->caret = 0;
    shell->command[0] = 0;

    char *argv[8];
    int argc = tokenize(buffer, argv, 8);
    if (argc == 0) {
        snprintf(shell->status, sizeof shell->status, "Ready");
        return;
    }
    if (strcmp(argv[0], "help") == 0) {
        snprintf(shell->status, sizeof shell->status,
                 "zoom <%%>  ppu <n>  pan <x> <y>  smooth <sec>  sens <n>  wheel <px>  gain <n>  trackpad pan|zoom");
        return;
    }
    if (strcmp(argv[0], "zoom") == 0 && argc == 2) {
        double percent = strtod(argv[1], NULL);
        if (percent <= 0.0) {
            snprintf(shell->status, sizeof shell->status, "Zoom percent must be positive");
            return;
        }
        double ppu = (percent / 100.0) * UCAD_REFERENCE_LOGICAL_PX * (double)scale;
        ucad_view_set_ppu(view, ppu, tune);
        snprintf(shell->status, sizeof shell->status, "Zoom %.4g%%", percent);
        return;
    }
    if (strcmp(argv[0], "ppu") == 0 && argc == 2) {
        double ppu = strtod(argv[1], NULL);
        ucad_view_set_ppu(view, ppu, tune);
        snprintf(shell->status, sizeof shell->status, "Pixels per unit %.6g", ppu);
        return;
    }
    if (strcmp(argv[0], "pan") == 0 && argc == 3) {
        double x = strtod(argv[1], NULL);
        double y = strtod(argv[2], NULL);
        ucad_view_set_center(view, x, y);
        snprintf(shell->status, sizeof shell->status, "Center %.6g, %.6g", x, y);
        return;
    }
    if (strcmp(argv[0], "smooth") == 0 && argc == 2) {
        double seconds = strtod(argv[1], NULL);
        if (seconds < 0.0) {
            seconds = 0.0;
        }
        tune->smooth_tau_sec = seconds;
        snprintf(shell->status, sizeof shell->status, "Smooth %.4g s", seconds);
        return;
    }
    if (strcmp(argv[0], "sens") == 0 && argc == 2) {
        tune->zoom_per_pixel = strtod(argv[1], NULL);
        snprintf(shell->status, sizeof shell->status, "Zoom per pixel %.6g", tune->zoom_per_pixel);
        return;
    }
    if (strcmp(argv[0], "wheel") == 0 && argc == 2) {
        double pixels = strtod(argv[1], NULL);
        if (pixels > 0.0) {
            tune->wheel_pixels_per_line = pixels;
        }
        snprintf(shell->status, sizeof shell->status, "Wheel pixels per line %.4g", tune->wheel_pixels_per_line);
        return;
    }
    if (strcmp(argv[0], "gain") == 0 && argc == 2) {
        tune->pan_gain = strtod(argv[1], NULL);
        snprintf(shell->status, sizeof shell->status, "Pan gain %.4g", tune->pan_gain);
        return;
    }
    if (strcmp(argv[0], "trackpad") == 0 && argc == 2) {
        if (strcmp(argv[1], "pan") == 0) {
            tune->precise_scroll_pans = 1;
        } else if (strcmp(argv[1], "zoom") == 0) {
            tune->precise_scroll_pans = 0;
        }
        snprintf(shell->status, sizeof shell->status, "Trackpad scroll %s",
                 tune->precise_scroll_pans ? "pans" : "zooms");
        return;
    }
    snprintf(shell->status, sizeof shell->status, "Unknown command: %s", argv[0]);
}
