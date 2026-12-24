#include "ucad.h"

#include <ctype.h>
#include <errno.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#ifdef _WIN32
#include <direct.h>
#else
#include <dirent.h>
#include <unistd.h>
#endif

static int g_failed;

static void expect(int condition, const char *message)
{
    if (!condition) {
        fprintf(stderr, "fail: %s\n", message);
        g_failed = 1;
    }
}

static void expect_snap(const UcadDrawing *drawing, const UcadShell *shell, double x, double y, int have_from,
                        double from_x, double from_y, int use, int marker, int grid, double sx, double sy,
                        const char *message);

static int same_rgb(UcadColor color, unsigned rgb);

static int near(double value, double expected)
{
    double scale = fabs(expected);
    if (scale < 1.0) {
        scale = 1.0;
    }
    return fabs(value - expected) <= 1.0e-6 * scale;
}

static int point_in_tri(float px, float py, const UcadTri *tri)
{
    float x0 = tri->x0;
    float y0 = tri->y0;
    float x1 = tri->x1;
    float y1 = tri->y1;
    float x2 = tri->x2;
    float y2 = tri->y2;
    float den = (y1 - y2) * (x0 - x2) + (x2 - x1) * (y0 - y2);
    if (fabsf(den) < 1.0e-4f) {
        return 0;
    }
    float a = ((y1 - y2) * (px - x2) + (x2 - x1) * (py - y2)) / den;
    float b = ((y2 - y0) * (px - x2) + (x0 - x2) * (py - y2)) / den;
    float c = 1.0f - a - b;
    return a >= -1.0e-3f && b >= -1.0e-3f && c >= -1.0e-3f;
}

static void test_view(void)
{
    UcadTuning tune;
    ucad_tuning_default(&tune);
    tune.smooth_tau_sec = 0.0;
    UcadView view;
    ucad_view_init(&view, 10.0);
    UcadViewport viewport = {0.0f, 0.0f, 200.0f, 100.0f};
    double scroll = log(2.0) / tune.zoom_per_pixel;
    ucad_view_zoom_at(&view, viewport, 150.0, 50.0, scroll, &tune);
    ucad_view_smooth(&view, 1.0, &tune);
    expect(near(view.pixels_per_unit, 20.0), "zoom doubles pixels per unit");
    expect(near(view.center_x, 2.5), "zoom keeps the cursor's world x");
    expect(near(view.center_y, 0.0), "zoom keeps the cursor's world y");
    double sx = 0.0;
    double sy = 0.0;
    ucad_view_world_to_screen(&view, viewport, 5.0, 0.0, &sx, &sy);
    expect(near(sx, 150.0) && near(sy, 50.0), "world point stays under the cursor");

    ucad_view_init(&view, 10.0);
    ucad_view_pan_pixels(&view, 10.0, 0.0, &tune);
    ucad_view_smooth(&view, 1.0, &tune);
    expect(near(view.center_x, -1.0), "dragging right moves the camera left");
    ucad_view_world_to_screen(&view, viewport, 0.0, 0.0, &sx, &sy);
    expect(near(sx, 110.0), "content follows a rightward drag");

    ucad_view_init(&view, 10.0);
    ucad_view_pan_pixels(&view, 0.0, -15.0, &tune);
    ucad_view_smooth(&view, 1.0, &tune);
    expect(near(view.center_y, 1.5), "dragging down increases world center y");

    tune.smooth_tau_sec = 1.0;
    ucad_view_init(&view, 10.0);
    ucad_view_set_center(&view, 10.0, 0.0);
    ucad_view_smooth(&view, 1.0, &tune);
    double alpha = 1.0 - exp(-1.0);
    expect(near(view.center_x, 10.0 * alpha), "smoothing covers 1-exp(-dt/tau)");
    ucad_view_smooth(&view, 0.0, &tune);
    expect(near(view.center_x, 10.0 * alpha), "a zero timestep does not jump");
    tune.smooth_tau_sec = 0.0;
    ucad_view_smooth(&view, 0.0, &tune);
    expect(near(view.center_x, 10.0), "tau 0 snaps to the target");
}

static void test_scroll_resolution(void)
{
    UcadTuning tune;
    ucad_tuning_default(&tune);
    double dx = 0.0;
    double dy = 0.0;
    ucad_scroll_to_pixels(&tune, 0.0, 1.0, 0, &dx, &dy);
    expect(near(dy, UCAD_NOTCH_PAN_PX), "one notch pans by a fixed pixel step");
    ucad_scroll_to_pixels(&tune, 0.0, 12.0, 1, &dx, &dy);
    expect(near(dy, 12.0), "precise pan deltas pass through");
    tune.zoomfactor = 100.0;
    ucad_scroll_to_pixels(&tune, -2.0, 0.0, 0, &dx, &dy);
    expect(near(dx, -2.0 * UCAD_NOTCH_PAN_PX), "zoomfactor does not change notch pan");
    ucad_scroll_to_pixels(&tune, 0.0, 12.0, 1, &dx, &dy);
    expect(near(dy, 12.0), "zoomfactor does not change precise pan");
    expect(near(ucad_zoomfactor_scale(&tune, 1.0), 2.0), "zoomfactor 100 doubles one notch");
    tune.zoomfactor = UCAD_ZOOMFACTOR_DEFAULT;
    expect(near(ucad_zoomfactor_scale(&tune, 1.0), 1.6), "zoomfactor 60 is 1.6 per notch");
    expect(near(ucad_zoomfactor_precise_gain(&tune), 1.0), "zoomfactor 60 leaves trackpad zoom unchanged");
    tune.zoomfactor = 100.0;
    expect(near(ucad_zoomfactor_precise_gain(&tune), log(2.0) / log(1.6)),
           "zoomfactor 100 scales trackpad zoom by log steps");

    UcadView view;
    ucad_view_init(&view, 10.0);
    tune.smooth_tau_sec = 0.0;
    UcadViewport viewport = {0.0f, 0.0f, 200.0f, 100.0f};
    ucad_view_zoom_by(&view, viewport, 150.0, 50.0, 2.0, &tune);
    ucad_view_smooth(&view, 1.0, &tune);
    expect(near(view.pixels_per_unit, 20.0), "zoom_by doubles pixels per unit");
    expect(near(view.center_x, 2.5), "zoom_by keeps the cursor's world x");
    expect(near(view.center_y, 0.0), "zoom_by keeps the cursor's world y");
}

static void test_clip(void)
{
    float x0 = -10.0f, y0 = 50.0f, x1 = 10.0f, y1 = 50.0f;
    expect(ucad_clip_line(&x0, &y0, &x1, &y1, 0.0f, 0.0f, 100.0f, 100.0f), "crossing line is kept");
    expect(near(x0, 0.0) && near(x1, 10.0) && near(y0, 50.0), "line is clipped to the rect");
    x0 = -10.0f;
    y0 = -10.0f;
    x1 = -1.0f;
    y1 = -2.0f;
    expect(!ucad_clip_line(&x0, &y0, &x1, &y1, 0.0f, 0.0f, 100.0f, 100.0f), "outside line is dropped");
}

static void test_font(void)
{
    uint8_t *atlas = NULL;
    int width = 0;
    int height = 0;
    expect(ucad_font_atlas(&atlas, &width, &height), "atlas allocates");
    expect(width >= 256 && height >= 256, "atlas is high resolution");
    int solid = 0;
    int edge = 0;
    size_t count = (size_t)width * (size_t)height;
    for (size_t i = 0; i < count; i++) {
        if (atlas[i] > 200) {
            solid++;
        }
        if (atlas[i] >= 8 && atlas[i] <= 247) {
            edge++;
        }
    }
    expect(solid > 100 && edge > 100, "glyphs are antialiased");
    ucad_font_atlas_free(atlas);
    UcadGlyph glyphs[4];
    UcadColor color = {1, 1, 1, 1};
    expect(ucad_text_glyphs(glyphs, 4, 0, 0, 1.0f, color, "Ab") == 2, "two glyphs");
    expect(ucad_text_glyphs(glyphs, 4, 0, 0, 1.0f, color, " ") == 0, "space has no quad");
    expect(ucad_text_glyphs(glyphs, 4, 0, 0, 1.0f, color, ".") == 1, "period has a quad");
    expect(ucad_text_width(" ", 1.0f) > 0.0f, "space still advances");
    expect(ucad_text_width("i", 1.0f) < ucad_text_width("M", 1.0f), "advances are proportional");
    expect(ucad_text_width("Ab", 1.0f) > ucad_text_width("A", 1.0f), "width accumulates advances");
    expect(near(ucad_text_width("\x80", 1.0f), ucad_text_width("?", 1.0f)), "unknown bytes use question mark");
    expect(ucad_text_glyphs(glyphs, 4, 10.0f, 20.0f, 2.0f, color, "A") == 1, "A is one quad");
    expect(glyphs[0].w > 1.0f && glyphs[0].h > 1.0f, "A has area");
    expect(glyphs[0].y > 18.0f && glyphs[0].y + glyphs[0].h < 38.0f, "A sits in the line box");
    expect(glyphs[0].u0 >= 0.0f && glyphs[0].u1 <= 1.0f && glyphs[0].u0 < glyphs[0].u1, "A uvs stay inside the atlas");
}

struct Visit {
    int *hits;
};

static void visit_range(void *ctx, size_t begin, size_t end)
{
    struct Visit *visit = ctx;
    for (size_t i = begin; i < end; i++) {
        visit->hits[i] += 1;
    }
}

static void test_jobs(void)
{
    enum { N = 10000 };
    int *hits = calloc(N, sizeof(int));
    expect(hits != NULL, "visit buffer");
    if (!hits) {
        return;
    }
    UcadJobs *jobs = ucad_jobs_create(0);
    expect(jobs != NULL, "job pool");
    struct Visit visit = {hits};
    ucad_jobs_parallel_for(jobs, N, 128, visit_range, &visit);
    int ok = 1;
    for (int i = 0; i < N; i++) {
        if (hits[i] != 1) {
            ok = 0;
            break;
        }
    }
    expect(ok, "parallel_for visits every index once");
    ucad_jobs_destroy(jobs);
    free(hits);
}

static void test_shell(void)
{
    UcadShell shell;
    ucad_shell_init(&shell);
    expect(shell.history_limit == UCAD_HISTORY_MAX && shell.history_count == 0 && shell.history_browse < 0,
           "command history keeps 100 lines");
    expect(ucad_shell_key(&shell, UCAD_KEY_UP, 1) == UCAD_SHELL_IGNORED &&
               ucad_shell_key(&shell, UCAD_KEY_DOWN, 1) == UCAD_SHELL_IGNORED && !shell.command_open,
           "up and down do nothing before a command");
    expect(ucad_shell_text(&shell, ' ') == UCAD_SHELL_IGNORED && !shell.command_open,
           "space does not open the command line");
    expect(ucad_shell_text(&shell, 'p') == UCAD_SHELL_HANDLED && shell.command_open, "typing opens it");
    ucad_shell_text(&shell, 'p');
    ucad_shell_text(&shell, 'u');
    ucad_shell_key(&shell, UCAD_KEY_SPACE, 1);
    ucad_shell_text(&shell, '2');
    ucad_shell_text(&shell, '0');
    expect(strcmp(shell.command, "ppu 20") == 0, "command buffer");
    UcadTuning tune;
    ucad_tuning_default(&tune);
    tune.smooth_tau_sec = 0.0;
    UcadView view;
    ucad_view_init(&view, 16.0);
    expect(ucad_shell_key(&shell, UCAD_KEY_RETURN, 1) == UCAD_SHELL_SUBMIT, "enter submits");
    ucad_shell_submit(&shell, &view, &tune, 2.0f, NULL, 0.0f, 0.0f);
    ucad_view_smooth(&view, 1.0, &tune);
    expect(!shell.command_open, "command line closes");
    expect(near(view.pixels_per_unit, 20.0), "ppu command sets the zoom");
    snprintf(shell.command, sizeof shell.command, "zoomfactor");
    ucad_shell_submit(&shell, &view, &tune, 2.0f, NULL, 0.0f, 0.0f);
    expect(strcmp(shell.status, "Zoomfactor 60") == 0, "bare zoomfactor reports the current value");
    snprintf(shell.command, sizeof shell.command, "zoomfactor 10");
    ucad_shell_submit(&shell, &view, &tune, 2.0f, NULL, 0.0f, 0.0f);
    expect(strcmp(shell.status, "Zoomfactor 10") == 0, "zoomfactor sets the value");
    snprintf(shell.command, sizeof shell.command, "zoomfactor 2");
    ucad_shell_submit(&shell, &view, &tune, 2.0f, NULL, 0.0f, 0.0f);
    expect(strcmp(shell.status, "Zoomfactor must be from 3 to 100") == 0, "zoomfactor rejects 2");
    expect(near(tune.zoomfactor, 10.0), "a rejected zoomfactor leaves the value");
    snprintf(shell.command, sizeof shell.command, "ZOOMFACTOR");
    ucad_shell_submit(&shell, &view, &tune, 2.0f, NULL, 0.0f, 0.0f);
    expect(strcmp(shell.status, "Zoomfactor 10") == 0, "command names are case-insensitive");
    snprintf(shell.command, sizeof shell.command, "nope");
    ucad_shell_submit(&shell, &view, &tune, 2.0f, NULL, 0.0f, 0.0f);
    expect(strcmp(shell.status, "Unknown command: nope") == 0, "an unknown name is still unknown");

    ucad_shell_init(&shell);
    ucad_tuning_default(&tune);
    ucad_view_init(&view, 16.0);
    const char *zoomf = "zoomf";
    for (int i = 0; zoomf[i]; i++) {
        ucad_shell_text(&shell, (unsigned)zoomf[i]);
    }
    char ghost[80];
    ucad_shell_completion(&shell, &view, &tune, 2.0f, NULL, ghost, sizeof ghost);
    expect(strcmp(ghost, "actor <60>: ") == 0, "zoomf ghosts the rest of zoomfactor");
    expect(ucad_shell_key(&shell, UCAD_KEY_RIGHT, 1) == UCAD_SHELL_IGNORED, "right arrow does not complete");
    expect(strcmp(shell.command, "zoomf") == 0, "right arrow leaves the prefix");
    expect(ucad_shell_key(&shell, UCAD_KEY_TAB, 1) == UCAD_SHELL_HANDLED, "tab is handled");
    expect(strcmp(shell.command, "zoomfactor ") == 0, "tab completes zoomfactor and a space");
    expect(shell.caret == shell.command_len, "caret sits after the completed name");
    expect(ucad_shell_key(&shell, UCAD_KEY_TAB, 1) == UCAD_SHELL_HANDLED, "tab does not submit");
    ucad_shell_completion(&shell, &view, &tune, 2.0f, NULL, ghost, sizeof ghost);
    expect(strcmp(ghost, "<60>: ") == 0, "a finished name ghosts the current value");
    expect(ucad_shell_key(&shell, UCAD_KEY_TAB, 1) == UCAD_SHELL_HANDLED, "tab on a finished name is handled");
    expect(strcmp(shell.command, "zoomfactor ") == 0, "tab does not duplicate a finished name");

    ucad_shell_key(&shell, UCAD_KEY_ESCAPE, 1);
    ucad_shell_text(&shell, 'z');
    ucad_shell_completion(&shell, &view, &tune, 2.0f, NULL, ghost, sizeof ghost);
    expect(strcmp(ghost, "oom <50>: ") == 0, "z completes to zoom, not zoomfactor");
    ucad_shell_key(&shell, UCAD_KEY_ESCAPE, 1);
    ucad_shell_text(&shell, 'h');
    ucad_shell_completion(&shell, &view, &tune, 2.0f, NULL, ghost, sizeof ghost);
    expect(strcmp(ghost, "elp") == 0, "help ghosts the name without a value");
    ucad_shell_key(&shell, UCAD_KEY_ESCAPE, 1);
    ucad_shell_text(&shell, 'p');
    ucad_shell_completion(&shell, &view, &tune, 2.0f, NULL, ghost, sizeof ghost);
    expect(strcmp(ghost, "an <0, 0>: ") == 0, "p completes to pan");
    ucad_shell_key(&shell, UCAD_KEY_LEFT, 1);
    ucad_shell_completion(&shell, &view, &tune, 2.0f, NULL, ghost, sizeof ghost);
    expect(ghost[0] == 0, "a caret in the middle hides the ghost");
    expect(ucad_shell_key(&shell, UCAD_KEY_TAB, 1) == UCAD_SHELL_HANDLED, "tab in the middle is swallowed");
    expect(strcmp(shell.command, "p") == 0 && shell.caret == 0, "tab in the middle does not rewrite the line");

    ucad_shell_key(&shell, UCAD_KEY_ESCAPE, 1);
    ucad_shell_text(&shell, 'o');
    ucad_shell_completion(&shell, &view, &tune, 2.0f, NULL, ghost, sizeof ghost);
    expect(strcmp(ghost, "pen <->: ") == 0, "o completes to open");
    ucad_shell_key(&shell, UCAD_KEY_ESCAPE, 1);
    ucad_shell_text(&shell, 'l');
    ucad_shell_completion(&shell, &view, &tune, 2.0f, NULL, ghost, sizeof ghost);
    expect(strcmp(ghost, "ine <x,y>: ") == 0, "l completes to line");
    ucad_shell_key(&shell, UCAD_KEY_ESCAPE, 1);
    ucad_shell_text(&shell, 'l');
    ucad_shell_text(&shell, 's');
    ucad_shell_completion(&shell, &view, &tune, 2.0f, NULL, ghost, sizeof ghost);
    expect(strcmp(ghost, "tyle") == 0, "ls completes to lstyle");
    ucad_shell_key(&shell, UCAD_KEY_ESCAPE, 1);
    ucad_shell_text(&shell, 'l');
    ucad_shell_text(&shell, 't');
    ucad_shell_completion(&shell, &view, &tune, 2.0f, NULL, ghost, sizeof ghost);
    expect(strcmp(ghost, "ype <Continuous>: ") == 0, "lt completes to ltype");
    ucad_shell_key(&shell, UCAD_KEY_ESCAPE, 1);
    ucad_shell_text(&shell, 'r');
    ucad_shell_completion(&shell, &view, &tune, 2.0f, NULL, ghost, sizeof ghost);
    expect(strcmp(ghost, "ect <x,y>: ") == 0, "r completes to rect");
    ucad_shell_key(&shell, UCAD_KEY_ESCAPE, 1);
    const char *recta = "recta";
    for (int i = 0; recta[i]; i++) {
        ucad_shell_text(&shell, (unsigned)recta[i]);
    }
    ucad_shell_completion(&shell, &view, &tune, 2.0f, NULL, ghost, sizeof ghost);
    expect(strcmp(ghost, "ngle <x,y>: ") == 0, "recta completes to rectangle");
    ucad_shell_key(&shell, UCAD_KEY_ESCAPE, 1);
    ucad_shell_text(&shell, 's');
    ucad_shell_completion(&shell, &view, &tune, 2.0f, NULL, ghost, sizeof ghost);
    expect(strcmp(ghost, "ave <->: ") == 0, "s completes to save");
    ucad_shell_key(&shell, UCAD_KEY_ESCAPE, 1);
    ucad_shell_text(&shell, 's');
    ucad_shell_text(&shell, 'n');
    ucad_shell_completion(&shell, &view, &tune, 2.0f, NULL, ghost, sizeof ghost);
    expect(strcmp(ghost, "ap <off>: ") == 0, "sn completes to snap");
    ucad_shell_key(&shell, UCAD_KEY_ESCAPE, 1);
    ucad_shell_text(&shell, 's');
    ucad_shell_text(&shell, 'e');
    ucad_shell_completion(&shell, &view, &tune, 2.0f, NULL, ghost, sizeof ghost);
    expect(strcmp(ghost, "ns <0.0025>: ") == 0, "se completes to sens");
    ucad_shell_key(&shell, UCAD_KEY_ESCAPE, 1);
    ucad_shell_text(&shell, 'o');
    ucad_shell_text(&shell, 's');
    ucad_shell_completion(&shell, &view, &tune, 2.0f, NULL, ghost, sizeof ghost);
    expect(strcmp(ghost, "nap <end,mid,cen>: ") == 0, "os completes to osnap");
    ucad_shell_key(&shell, UCAD_KEY_ESCAPE, 1);
    ucad_shell_text(&shell, 'c');
    ucad_shell_completion(&shell, &view, &tune, 2.0f, NULL, ghost, sizeof ghost);
    expect(strcmp(ghost, "ircle <x,y>: ") == 0, "c completes to circle");
    ucad_shell_key(&shell, UCAD_KEY_ESCAPE, 1);
    ucad_shell_text(&shell, 'c');
    ucad_shell_text(&shell, 'l');
    ucad_shell_completion(&shell, &view, &tune, 2.0f, NULL, ghost, sizeof ghost);
    expect(strcmp(ghost, "ose") == 0, "cl completes to close");
    ucad_shell_key(&shell, UCAD_KEY_ESCAPE, 1);
    ucad_shell_text(&shell, 'd');
    ucad_shell_completion(&shell, &view, &tune, 2.0f, NULL, ghost, sizeof ghost);
    expect(strcmp(ghost, "imlinear") == 0, "d completes to dimlinear");
    ucad_shell_key(&shell, UCAD_KEY_ESCAPE, 1);
    ucad_shell_text(&shell, 'b');
    ucad_shell_text(&shell, 'd');
    ucad_shell_completion(&shell, &view, &tune, 2.0f, NULL, ghost, sizeof ghost);
    expect(ghost[0] == 0, "bd is buffer delete");
    ucad_shell_key(&shell, UCAD_KEY_ESCAPE, 1);
    ucad_shell_text(&shell, 'n');
    ucad_shell_completion(&shell, &view, &tune, 2.0f, NULL, ghost, sizeof ghost);
    expect(strcmp(ghost, "ew") == 0, "n completes to new");

    UcadShell repeat;
    ucad_shell_init(&repeat);
    expect(ucad_shell_key(&repeat, UCAD_KEY_RETURN, 1) == UCAD_SHELL_IGNORED, "enter before a command does nothing");
    expect(strcmp(repeat.status, "Ready") == 0, "first enter leaves Ready");
    const char *again = "zoom 200";
    for (int i = 0; again[i]; i++) {
        ucad_shell_text(&repeat, (unsigned)again[i]);
    }
    expect(ucad_shell_key(&repeat, UCAD_KEY_RETURN, 1) == UCAD_SHELL_SUBMIT, "enter submits zoom");
    ucad_shell_submit(&repeat, &view, &tune, 2.0f, NULL, 100.0f, 100.0f);
    ucad_view_smooth(&view, 1.0, &tune);
    expect(!repeat.command_open, "zoom closes the command line");
    expect(ucad_shell_key(&repeat, UCAD_KEY_SPACE, 1) == UCAD_SHELL_IGNORED, "space does not repeat a command");
    expect(ucad_shell_key(&repeat, UCAD_KEY_RETURN, 1) == UCAD_SHELL_SUBMIT, "enter repeats the last command");
    expect(!repeat.command_open && strcmp(repeat.command, "zoom 200") == 0, "repeat keeps the arguments and the box closed");
    ucad_shell_submit(&repeat, &view, &tune, 2.0f, NULL, 100.0f, 100.0f);
    expect(!repeat.command_open, "a repeated command stays closed");
    expect(repeat.history_count == 1 && strcmp(repeat.history[0], "zoom 200") == 0,
           "a repeated command stays one history entry");
    snprintf(repeat.command, sizeof repeat.command, "pan 1 2");
    ucad_shell_submit(&repeat, &view, &tune, 2.0f, NULL, 100.0f, 100.0f);
    expect(repeat.history_count == 2, "pan is the next command");
    expect(ucad_shell_key(&repeat, UCAD_KEY_UP, 1) == UCAD_SHELL_HANDLED && repeat.command_open &&
               strcmp(repeat.command, "pan 1 2") == 0,
           "up recalls the newest command");
    expect(ucad_shell_key(&repeat, UCAD_KEY_UP, 1) == UCAD_SHELL_HANDLED && strcmp(repeat.command, "zoom 200") == 0,
           "up recalls the older command");
    expect(ucad_shell_key(&repeat, UCAD_KEY_UP, 1) == UCAD_SHELL_HANDLED && strcmp(repeat.command, "zoom 200") == 0,
           "up stays on the oldest command");
    expect(ucad_shell_key(&repeat, UCAD_KEY_DOWN, 1) == UCAD_SHELL_HANDLED && strcmp(repeat.command, "pan 1 2") == 0,
           "down walks toward the newest command");
    expect(ucad_shell_key(&repeat, UCAD_KEY_DOWN, 1) == UCAD_SHELL_HANDLED && !repeat.command_open &&
               repeat.command[0] == 0 && repeat.history_browse < 0,
           "down restores the empty line");
    ucad_shell_text(&repeat, 'l');
    ucad_shell_text(&repeat, 'i');
    expect(ucad_shell_key(&repeat, UCAD_KEY_UP, 1) == UCAD_SHELL_HANDLED && strcmp(repeat.command, "pan 1 2") == 0,
           "up keeps the typed line for later");
    expect(ucad_shell_key(&repeat, UCAD_KEY_DOWN, 1) == UCAD_SHELL_HANDLED && repeat.command_open &&
               strcmp(repeat.command, "li") == 0,
           "down restores the typed line");
    expect(ucad_shell_key(&repeat, UCAD_KEY_ESCAPE, 1) == UCAD_SHELL_HANDLED && !repeat.command_open &&
               repeat.history_browse < 0,
           "escape clears the recalled line");
    expect(ucad_shell_key(&repeat, UCAD_KEY_UP, 1) == UCAD_SHELL_HANDLED && strcmp(repeat.command, "pan 1 2") == 0,
           "up after escape starts at the newest command");
    ucad_shell_key(&repeat, UCAD_KEY_ESCAPE, 1);

    UcadDrawing history_drawing;
    ucad_drawing_init(&history_drawing);
    snprintf(repeat.command, sizeof repeat.command, "line");
    ucad_shell_submit(&repeat, &view, &tune, 2.0f, &history_drawing, 100.0f, 100.0f);
    expect(repeat.draw_mode == UCAD_DRAW_LINE && ucad_shell_key(&repeat, UCAD_KEY_UP, 1) == UCAD_SHELL_IGNORED &&
               repeat.draw_mode == UCAD_DRAW_LINE && repeat.command[0] == 0,
           "up during line leaves the point prompt");
    ucad_shell_key(&repeat, UCAD_KEY_ESCAPE, 1);
    ucad_drawing_free(&history_drawing);

    UcadShell hist;
    ucad_shell_init(&hist);
    for (int i = 0; i <= UCAD_HISTORY_MAX; i++) {
        snprintf(hist.command, sizeof hist.command, "ppu %d", i);
        ucad_shell_submit(&hist, &view, &tune, 2.0f, NULL, 100.0f, 100.0f);
    }
    expect(hist.history_count == UCAD_HISTORY_MAX && strcmp(hist.history[0], "ppu 1") == 0 &&
               strcmp(hist.history[UCAD_HISTORY_MAX - 1], "ppu 100") == 0,
           "the history keeps the newest 100 commands");
    expect(ucad_shell_key(&hist, UCAD_KEY_UP, 1) == UCAD_SHELL_HANDLED && strcmp(hist.command, "ppu 100") == 0,
           "up starts at the newest of the 100");
    for (int i = 0; i < UCAD_HISTORY_MAX - 1; i++) {
        ucad_shell_key(&hist, UCAD_KEY_UP, 1);
    }
    expect(strcmp(hist.command, "ppu 1") == 0, "up reaches the oldest kept command");
    expect(ucad_shell_key(&hist, UCAD_KEY_UP, 1) == UCAD_SHELL_HANDLED && strcmp(hist.command, "ppu 1") == 0,
           "up stays on the oldest kept command");
}

static void test_tune_file(void)
{
    const char *path = "/tmp/ucad-input-test.conf";
    FILE *file = fopen(path, "w");
    expect(file != NULL, "write tuning fixture");
    if (!file) {
        return;
    }
    fputs("zoom_per_pixel 0.01\nzoomfactor 40\nzoomfactor 2\nwheel_pixels_per_line 80\nprecise_scroll zoom\n# comment\n", file);
    fclose(file);
    UcadTuning tune;
    ucad_tuning_default(&tune);
    expect(ucad_tuning_load_file(&tune, path), "load tuning file");
    expect(near(tune.zoom_per_pixel, 0.01), "zoom_per_pixel hook");
    expect(near(tune.zoomfactor, 40.0), "zoomfactor hook");
    expect(tune.precise_scroll_pans == 0, "precise scroll mode");
    remove(path);
}

static void test_spirv(void)
{
    UcadSpirv module;
    memset(&module, 0, sizeof module);
    const char *names[4] = {"quad vs", "line vs", "solid fs", "glyph fs"};
    int (*build[4])(UcadSpirv *) = {
        ucad_spirv_quad_vs, ucad_spirv_line_vs, ucad_spirv_solid_fs, ucad_spirv_glyph_fs
    };
    for (int i = 0; i < 4; i++) {
        memset(&module, 0, sizeof module);
        expect(build[i](&module), names[i]);
        expect(ucad_spirv_valid(&module), names[i]);
        ucad_spirv_free(&module);
    }
}

static void test_ghost_draw(void)
{
    UcadShell shell;
    ucad_shell_init(&shell);
    UcadTuning tune;
    ucad_tuning_default(&tune);
    UcadView view;
    ucad_view_init(&view, 16.0);
    const char *prefix = "zoomf";
    for (int i = 0; prefix[i]; i++) {
        ucad_shell_text(&shell, (unsigned)prefix[i]);
    }
    UcadLayout layout;
    ucad_layout_build(&layout, 1280.0f, 800.0f, 2.0f, shell.command_open, 0.0f);
    UcadFrame frame;
    memset(&frame, 0, sizeof frame);
    UcadJobs *jobs = ucad_jobs_create(0);
    expect(jobs != NULL, "ghost draw job pool");
    if (!jobs) {
        return;
    }
    ucad_scene_build(&frame, jobs, &view, &layout, &shell, &tune, 0.0, 0.0, 0, 60.0, "test", NULL);
    int ghost = 0;
    int typed = 0;
    float ghost_x = 1.0e9f;
    float typed_x = 1.0e9f;
    for (int i = 0; i < frame.glyph_count; i++) {
        UcadGlyph glyph = frame.glyphs[i];
        if (glyph.color.a > 0.99f && glyph.color.r > 0.99f && glyph.color.g > 0.99f && glyph.color.b > 0.99f) {
            typed++;
            if (glyph.x < typed_x) {
                typed_x = glyph.x;
            }
        }
        if (fabsf(glyph.color.a - 0.62f) < 0.01f && glyph.color.b > glyph.color.g && glyph.color.g > glyph.color.r) {
            ghost++;
            if (glyph.x < ghost_x) {
                ghost_x = glyph.x;
            }
        }
    }
    int bar_activity = 0;
    int bar_command = 0;
    int bar_status = 0;
    int bar_selected = 0;
    for (int i = 0; i < frame.rect_count; i++) {
        UcadRect rect = frame.rects[i];
        if (same_rgb(rect.color, 0x252526) && fabsf(rect.x - layout.activity.x) < 0.1f &&
            fabsf(rect.y - layout.activity.y) < 0.1f && fabsf(rect.w - layout.activity.w) < 0.1f &&
            fabsf(rect.h - layout.activity.h) < 0.1f) {
            bar_activity = 1;
        }
        if (same_rgb(rect.color, 0x252526) && fabsf(rect.x - layout.command.x) < 0.1f &&
            fabsf(rect.y - layout.command.y) < 0.1f && fabsf(rect.w - layout.command.w) < 0.1f &&
            fabsf(rect.h - layout.command.h) < 0.1f) {
            bar_command = 1;
        }
        if (same_rgb(rect.color, 0x252526) && fabsf(rect.x - layout.status.x) < 0.1f &&
            fabsf(rect.y - layout.status.y) < 0.1f && fabsf(rect.w - layout.status.w) < 0.1f &&
            fabsf(rect.h - layout.status.h) < 0.1f) {
            bar_status = 1;
        }
        if (same_rgb(rect.color, 0x3C3C3C) && fabsf(rect.x - layout.activity.x) < 0.1f &&
            fabsf(rect.w - layout.activity.w) < 0.1f && fabsf(rect.h - layout.activity.w) < 0.1f) {
            bar_selected = 1;
        }
    }
    expect(bar_activity && bar_command && bar_status, "activity, command, and status match the tab bar");
    expect(bar_selected, "the selected activity stays lighter than the bar");
    expect(typed >= 4, "typed command text is white");
    expect(ghost > 8, "completion is drawn in dim light blue");
    expect(ghost_x > typed_x, "the ghost starts after the typed prefix");
    ucad_frame_free(&frame);
    ucad_jobs_destroy(jobs);
}

static int write_text(const char *path, const char *text)
{
    FILE *file = fopen(path, "wb");
    if (!file) {
        return 0;
    }
    fputs(text, file);
    fclose(file);
    return 1;
}

static int ascii_dxf(const char *path)
{
    FILE *fp = fopen(path, "rb");
    if (!fp) {
        return 0;
    }
    char buf[64];
    memset(buf, 0, sizeof buf);
    size_t n = fread(buf, 1, 18, fp);
    int binary = n >= 18 && memcmp(buf, "AutoCAD Binary DXF", 18) == 0;
    int ok = n >= 2 && buf[0] == '0' && buf[1] == '\n' && !binary;
    int cr = 0;
    for (size_t i = 0; i < n; i++) {
        if (buf[i] == '\r') {
            cr = 1;
        }
    }
    while (!cr) {
        char block[512];
        size_t got = fread(block, 1, sizeof block, fp);
        if (got == 0) {
            break;
        }
        for (size_t i = 0; i < got; i++) {
            if (block[i] == '\r') {
                cr = 1;
            }
        }
    }
    fclose(fp);
    return ok && !cr;
}

static const UcadEntity *nth_kind(const UcadDrawing *drawing, int kind, int which)
{
    int seen = 0;
    if (!drawing || !drawing->entities) {
        return NULL;
    }
    for (int i = 0; i < drawing->ent_count; i++) {
        if (drawing->entities[i].kind != kind || drawing->entities[i].block_owned) {
            continue;
        }
        if (seen == which) {
            return &drawing->entities[i];
        }
        seen++;
    }
    return NULL;
}

static int round_trip(const char *src, const char *dst, UcadDrawing *out, char *error, size_t error_n)
{
    UcadDrawing loaded;
    ucad_drawing_init(&loaded);
    int unwritten = 0;
    int ok = ucad_dxf_load(&loaded, src, error, error_n) &&
             ucad_dxf_save(&loaded, dst, &unwritten, error, error_n) && unwritten == 0;
    ucad_drawing_free(&loaded);
    if (!ok) {
        return 0;
    }
    ucad_drawing_init(out);
    return ucad_dxf_load(out, dst, error, error_n);
}

static int rgb_is(int aci, int red, int green, int blue)
{
    int r = -1;
    int g = -1;
    int b = -1;
    ucad_aci_rgb(aci, &r, &g, &b);
    return r == red && g == green && b == blue;
}

static void test_dxf(void)
{
    expect(rgb_is(1, 255, 0, 0), "ACI 1 is red");
    expect(rgb_is(7, 255, 255, 255), "ACI 7 is white");
    expect(rgb_is(8, 128, 128, 128), "ACI 8 is gray");
    expect(rgb_is(9, 192, 192, 192), "ACI 9 is light gray");
    expect(rgb_is(10, 255, 0, 0), "ACI 10 is red");
    expect(rgb_is(11, 255, 127, 127), "ACI 11 is the pastel of 10");
    expect(rgb_is(12, 165, 0, 0), "ACI 12 is the next shade of red");
    expect(rgb_is(13, 165, 82, 82), "ACI 13 pastel");
    expect(rgb_is(20, 255, 63, 0), "ACI 20");
    expect(rgb_is(23, 165, 103, 82), "ACI 23 pastel");
    expect(rgb_is(60, 191, 255, 0), "ACI 60");
    expect(rgb_is(62, 124, 165, 0), "ACI 62");
    expect(rgb_is(250, 0x33, 0x33, 0x33), "ACI 250");
    expect(rgb_is(255, 255, 255, 255), "ACI 255");
    expect(rgb_is(0, 255, 255, 255), "ACI 0 resolves as white");
    expect(rgb_is(256, 255, 255, 255), "ACI 256 resolves as white");

    expect(ucad_drawing_model_count(NULL) == 0, "null drawing has no entities");
    double minx = 0.0;
    double miny = 0.0;
    double maxx = 0.0;
    double maxy = 0.0;
    expect(!ucad_drawing_bounds(NULL, &minx, &miny, &maxx, &maxy), "null bounds");
    char status[320];
    ucad_drawing_status(NULL, status, sizeof status);
    expect(strcmp(status, "No drawing") == 0, "null status");
    ucad_drawing_free(NULL);
    UcadViewport viewport = {0.0f, 0.0f, 800.0f, 600.0f};
    ucad_drawing_draw(NULL, NULL, viewport, NULL);

    UcadTuning tune;
    ucad_tuning_default(&tune);
    tune.smooth_tau_sec = 0.0;
    UcadView view;
    ucad_view_init(&view, 16.0);
    ucad_view_fit(&view, 0.0, 0.0, 100.0, 100.0, 0.0f, 100.0f, &tune);
    ucad_view_smooth(&view, 1.0, &tune);
    expect(near(view.pixels_per_unit, 16.0), "fit ignores a zero viewport");

    UcadDrawing empty;
    ucad_drawing_init(&empty);
    UcadShell shell;
    ucad_shell_init(&shell);
    snprintf(shell.command, sizeof shell.command, "open");
    ucad_shell_submit(&shell, &view, &tune, 2.0f, &empty, 800.0f, 600.0f);
    expect(strcmp(shell.status, "Open/Save") == 0 && shell.card_count == 1 && shell.cards[0] == UCAD_CARD_FILE &&
               shell.file_edit == UCAD_FILE_OPEN && !shell.file_open_text[0] &&
               (shell.file_open & UCAD_FILE_OPEN_FILE) && ucad_file_row_count(shell.file_open) == 9,
           "bare open with no file");
    ucad_panel_collapse(&shell);
    snprintf(shell.command, sizeof shell.command, "zoom e");
    ucad_shell_submit(&shell, &view, &tune, 2.0f, &empty, 800.0f, 600.0f);
    ucad_view_smooth(&view, 1.0, &tune);
    expect(near(view.center_x, 5.0) && near(view.center_y, 3.0), "zoom e with no geometry frames 0,0 to 10,6");
    double empty_world = 800.0 / view.pixels_per_unit;
    expect(empty_world > 10.0 * 1.04 && empty_world < 10.0 * 1.2, "empty zoom e margin");
    ucad_drawing_free(&empty);

    const char *sample_path = "/tmp/ucad-sample.dxf";
    expect(write_text(sample_path,
                      "0\nSECTION\n2\nHEADER\n9\n$ACADVER\n1\nAC1009\n0\nENDSEC\n"
                      "0\nSECTION\n2\nTABLES\n0\nTABLE\n2\nLAYER\n70\n4\n"
                      "0\nLAYER\n2\n0\n70\n0\n62\n7\n"
                      "0\nLAYER\n2\nWALLS\n70\n0\n62\n1\n"
                      "0\nLAYER\n2\nOFFLAYER\n70\n0\n62\n-3\n"
                      "0\nLAYER\n2\nFROZEN\n70\n1\n62\n5\n"
                      "0\nENDTAB\n0\nENDSEC\n"
                      "0\nSECTION\n2\nBLOCKS\n"
                      "0\nBLOCK\n2\n*MODEL_SPACE\n10\n0\n20\n0\n"
                      "0\nLINE\n8\n0\n10\n0\n20\n5000\n11\n10\n21\n5000\n"
                      "0\nENDBLK\n"
                      "0\nBLOCK\n2\n*PAPER_SPACE\n10\n0\n20\n0\n"
                      "0\nLINE\n8\n0\n10\n9000\n20\n9000\n11\n9001\n21\n9000\n"
                      "0\nENDBLK\n"
                      "0\nBLOCK\n2\n*Paper_Space0\n10\n0\n20\n0\n"
                      "0\nLINE\n8\n0\n10\n8000\n20\n8000\n11\n8001\n21\n8000\n"
                      "0\nENDBLK\n"
                      "0\nBLOCK\n2\nBOX\n10\n0\n20\n0\n3\nBOX\n"
                      "0\nLINE\n8\n0\n10\n0\n20\n0\n11\n2\n21\n0\n"
                      "0\nENDBLK\n0\nENDSEC\n"
                      "0\nSECTION\n2\nENTITIES\n"
                      "0\nLINE\n8\nWALLS\n62\n256\n10\n0\n20\n0\n11\n10\n21\n0\n"
                      "0\nCIRCLE\n8\n0\n10\n5\n20\n5\n40\n2\n"
                      "0\nARC\n8\n0\n10\n0\n20\n0\n40\n3\n50\n0\n51\n90\n"
                      "0\nLWPOLYLINE\n8\n0\n90\n4\n70\n1\n10\n0\n20\n0\n10\n4\n20\n0\n10\n4\n20\n3\n10\n0\n20\n3\n"
                      "0\nTEXT\n8\n0\n10\n1\n20\n1\n40\n2\n1\nHi\n50\n15\n"
                      "0\nPOINT\n8\n0\n10\n3\n20\n3\n420\n255\n"
                      "0\nELLIPSE\n8\n0\n10\n8\n20\n2\n11\n3\n21\n0\n40\n0.5\n41\n0\n42\n0\n"
                      "0\nINSERT\n8\n0\n2\nBOX\n10\n100\n20\n50\n41\n3\n50\n0\n"
                      "0\nLINE\n8\n0\n67\n1\n10\n1000\n20\n1000\n11\n1100\n21\n1100\n"
                      "0\nPOLYLINE\n8\n0\n66\n1\n70\n0\n67\n1\n"
                      "0\nVERTEX\n8\n0\n10\n5000\n20\n5000\n"
                      "0\nVERTEX\n8\n0\n10\n5100\n20\n5000\n"
                      "0\nSEQEND\n"
                      "0\nLINE\n8\nOFFLAYER\n10\n0\n20\n10000\n11\n1\n21\n10000\n"
                      "0\nLINE\n8\nFROZEN\n10\n-10000\n20\n0\n11\n-9999\n21\n0\n"
                      "0\nSPLINE\n8\n0\n10\n0\n20\n0\n"
                      "0\nENDSEC\n0\nEOF\n"),
           "write sample dxf");

    char error[512];
    UcadDrawing drawing;
    ucad_drawing_init(&drawing);
    expect(ucad_dxf_load(&drawing, sample_path, error, sizeof error), "load sample");
    expect(strcmp(drawing.name, "ucad-sample.dxf") == 0, "drawing name is the basename");
    expect(ucad_drawing_model_count(&drawing) == 10, "sample model count");
    expect(drawing.skipped == 1, "spline is skipped");
    expect(drawing.block_count == 2, "paper space is not a block and model space falls back only");
    int saw_box = 0;
    int saw_layout = 0;
    int saw_live_paper = 0;
    for (int i = 0; i < drawing.block_count; i++) {
        if (strcmp(drawing.blocks[i].name, "BOX") == 0) {
            saw_box = 1;
        }
        if (strcmp(drawing.blocks[i].name, "*Paper_Space0") == 0) {
            saw_layout = 1;
        }
        if (strcmp(drawing.blocks[i].name, "*PAPER_SPACE") == 0 ||
            strcmp(drawing.blocks[i].name, "*MODEL_SPACE") == 0) {
            saw_live_paper = 1;
        }
    }
    expect(saw_box && saw_layout && !saw_live_paper, "inactive paper layout is kept, active paper is not");

    int walls = -1;
    int off_layer = -1;
    int frozen = -1;
    for (int i = 0; i < drawing.layer_count; i++) {
        if (strcmp(drawing.layers[i].name, "WALLS") == 0) {
            walls = i;
        } else if (strcmp(drawing.layers[i].name, "OFFLAYER") == 0) {
            off_layer = i;
        } else if (strcmp(drawing.layers[i].name, "FROZEN") == 0) {
            frozen = i;
        }
    }
    expect(walls >= 0 && drawing.layers[walls].color == 1 && !drawing.layers[walls].off, "WALLS is ACI 1");
    expect(off_layer >= 0 && drawing.layers[off_layer].off && drawing.layers[off_layer].color == 3, "negative 62 turns a layer off");
    expect(frozen >= 0 && drawing.layers[frozen].frozen, "layer flag 1 freezes the layer");
    int bylayer = 0;
    int arc_ok = 0;
    int point_color = 0;
    for (int i = 0; i < drawing.ent_count; i++) {
        UcadEntity entity = drawing.entities[i];
        if (entity.block_owned || entity.kind == UCAD_ENT_NONE) {
            continue;
        }
        if (entity.kind == UCAD_ENT_LINE && entity.layer == walls && entity.color == 256) {
            bylayer = 1;
        }
        if (entity.kind == UCAD_ENT_ARC && near(entity.u0, 3.0) && near(entity.u1, 0.0) && near(entity.u2, 90.0)) {
            arc_ok = 1;
        }
        if (entity.kind == UCAD_ENT_POINT && entity.truecolor == 255) {
            point_color = 1;
        }
    }
    expect(bylayer, "BYLAYER stays 256 until draw time");
    expect(arc_ok, "arc angles are degrees");
    expect(point_color, "group 420 true color is stored");
    expect(ucad_drawing_bounds(&drawing, &minx, &miny, &maxx, &maxy), "sample bounds");
    expect(minx > -0.05 && minx < 0.05, "hidden geometry stays out of min x");
    expect(miny > -0.05 && miny < 0.05, "hidden geometry stays out of min y");
    expect(maxx > 105.9 && maxx < 106.1, "insert scale 3 lands at x 106");
    expect(maxy > 49.9 && maxy < 50.1, "insert and dropped model space stay out of max y");
    ucad_drawing_status(&drawing, status, sizeof status);
    expect(strcmp(status, "Opened ucad-sample.dxf (10 entities, 1 skipped)") == 0, "open status");

    expect(!ucad_dxf_load(&drawing, "/tmp/ucad-missing-nope.dxf", error, sizeof error), "missing file fails");
    expect(strncmp(error, "Cannot open ", 12) == 0, "missing file message");
    expect(ucad_drawing_model_count(&drawing) == 10, "failed open keeps the entities");
    expect(strcmp(drawing.name, "ucad-sample.dxf") == 0, "failed open keeps the name");
    expect(write_text("/tmp/ucad-not-dxf.txt", "hello\n"), "write non-dxf");
    expect(!ucad_dxf_load(&drawing, "/tmp/ucad-not-dxf.txt", error, sizeof error), "non-dxf fails");
    expect(strcmp(error, "Not a DXF file") == 0, "non-dxf message");
    expect(ucad_drawing_model_count(&drawing) == 10, "non-dxf keeps the drawing");
    FILE *binary = fopen("/tmp/ucad-binary.dxf", "wb");
    expect(binary != NULL, "binary fixture");
    if (binary) {
        fwrite("AutoCAD Binary DXF\r\n\x1a\x00", 1, 22, binary);
        fclose(binary);
    }
    expect(!ucad_dxf_load(&drawing, "/tmp/ucad-binary.dxf", error, sizeof error), "binary dxf fails");
    expect(strcmp(error, "Not a DXF file") == 0, "binary message");
    expect(strcmp(drawing.name, "ucad-sample.dxf") == 0, "binary open keeps the drawing");
    expect(!ucad_dxf_load(NULL, sample_path, error, sizeof error), "null destination does not crash");

    expect(write_text("/tmp/ucad-modelspace.dxf",
                      "0\nSECTION\n2\nBLOCKS\n0\nBLOCK\n2\n*MODEL_SPACE\n10\n0\n20\n0\n"
                      "0\nLINE\n8\n0\n10\n0\n20\n0\n11\n1\n21\n1\n0\nENDBLK\n0\nENDSEC\n"
                      "0\nSECTION\n2\nENTITIES\n0\nENDSEC\n0\nEOF\n"),
           "write model-space fallback");
    UcadDrawing fallback;
    ucad_drawing_init(&fallback);
    expect(ucad_dxf_load(&fallback, "/tmp/ucad-modelspace.dxf", error, sizeof error), "load model-space fallback");
    expect(ucad_drawing_model_count(&fallback) == 1, "model-space block is used when ENTITIES is empty");
    expect(fallback.block_count == 0, "model space is not an insertable block");
    expect(ucad_drawing_bounds(&fallback, &minx, &miny, &maxx, &maxy), "fallback bounds");
    expect(near(maxx, 1.0) && near(maxy, 1.0), "fallback line");
    ucad_drawing_free(&fallback);

    expect(write_text("/tmp/ucad-paper.dxf",
                      "0\nSECTION\n2\nBLOCKS\n0\nBLOCK\n2\n*PAPER_SPACE\n10\n0\n20\n0\n"
                      "0\nLINE\n8\n0\n10\n0\n20\n0\n11\n9\n21\n9\n0\nENDBLK\n0\nENDSEC\n"
                      "0\nSECTION\n2\nENTITIES\n0\nENDSEC\n0\nEOF\n"),
           "write paper-only dxf");
    UcadDrawing paper;
    ucad_drawing_init(&paper);
    expect(ucad_dxf_load(&paper, "/tmp/ucad-paper.dxf", error, sizeof error), "load paper-only dxf");
    expect(ucad_drawing_model_count(&paper) == 0, "paper space alone is not model geometry");
    expect(!ucad_drawing_bounds(&paper, &minx, &miny, &maxx, &maxy), "paper space has no extents");
    ucad_drawing_free(&paper);

    expect(write_text("/tmp/ucad-bulge.dxf",
                      "0\r\nSECTION\r\n2\r\nENTITIES\r\n0\r\nLWPOLYLINE\r\n90\r\n2\r\n70\r\n0\r\n"
                      "10\r\n0\r\n20\r\n0\r\n42\r\n1\r\n10\r\n10\r\n20\r\n0\r\n0\r\nENDSEC\r\n0\r\nEOF\r\n"),
           "write bulge dxf");
    UcadDrawing bulge;
    ucad_drawing_init(&bulge);
    expect(ucad_dxf_load(&bulge, "/tmp/ucad-bulge.dxf", error, sizeof error), "load bulge dxf");
    expect(ucad_drawing_bounds(&bulge, &minx, &miny, &maxx, &maxy), "bulge bounds");
    expect(maxy > 4.9 && maxy < 5.05 && miny > -0.05 && miny < 0.05, "positive bulge passes through y +5");
    expect(minx > -0.05 && maxx > 9.9 && maxx < 10.05, "bulge keeps the chord ends");
    ucad_drawing_free(&bulge);

    expect(write_text("/tmp/ucad-arc.dxf",
                      "0\nSECTION\n2\nENTITIES\n0\nARC\n10\n0\n20\n0\n40\n10\n50\n0\n51\n10\n"
                      "0\nENDSEC\n0\nEOF\n"),
           "write arc dxf");
    UcadDrawing arc;
    ucad_drawing_init(&arc);
    expect(ucad_dxf_load(&arc, "/tmp/ucad-arc.dxf", error, sizeof error), "load arc dxf");
    expect(ucad_drawing_bounds(&arc, &minx, &miny, &maxx, &maxy), "arc bounds");
    expect(maxx > 9.5 && maxx < 10.2 && maxy > 1.0 && maxy < 2.5, "arc is counterclockwise from +X");
    expect(minx > -0.1 && miny > -0.1, "short arc stays in the first quadrant");
    ucad_drawing_free(&arc);

    expect(write_text("/tmp/ucad-ellipse.dxf",
                      "0\nSECTION\n2\nENTITIES\n0\nELLIPSE\n10\n0\n20\n0\n11\n4\n21\n0\n40\n0.5\n41\n0\n42\n0\n"
                      "0\nENDSEC\n0\nEOF\n"),
           "write ellipse dxf");
    UcadDrawing ellipse;
    ucad_drawing_init(&ellipse);
    expect(ucad_dxf_load(&ellipse, "/tmp/ucad-ellipse.dxf", error, sizeof error), "load ellipse dxf");
    expect(ucad_drawing_bounds(&ellipse, &minx, &miny, &maxx, &maxy), "ellipse bounds");
    expect(maxx > 3.95 && maxx < 4.05 && minx < -3.95 && minx > -4.05, "zero parameters draw a full ellipse");
    expect(maxy > 1.95 && maxy < 2.05 && miny < -1.95 && miny > -2.05, "ellipse ratio scales the minor axis");
    ucad_drawing_free(&ellipse);

    expect(write_text("/tmp/ucad-rot.dxf",
                      "0\nSECTION\n2\nBLOCKS\n0\nBLOCK\n2\nBOX\n10\n0\n20\n0\n"
                      "0\nLINE\n8\n0\n10\n0\n20\n0\n11\n2\n21\n0\n0\nENDBLK\n0\nENDSEC\n"
                      "0\nSECTION\n2\nENTITIES\n0\nINSERT\n2\nBOX\n10\n0\n20\n0\n41\n1\n42\n1\n50\n90\n"
                      "0\nENDSEC\n0\nEOF\n"),
           "write rotated insert");
    UcadDrawing rotated;
    ucad_drawing_init(&rotated);
    expect(ucad_dxf_load(&rotated, "/tmp/ucad-rot.dxf", error, sizeof error), "load rotated insert");
    expect(ucad_drawing_bounds(&rotated, &minx, &miny, &maxx, &maxy), "rotated insert bounds");
    expect(maxy > 1.9 && maxy < 2.1 && miny > -0.1 && maxx < 0.1 && minx > -0.1, "90 degree insert turns +X toward +Y");
    ucad_drawing_free(&rotated);

    expect(write_text("/tmp/ucad-mtext.dxf",
                      "0\nSECTION\n2\nENTITIES\n0\nMTEXT\n10\n0\n20\n0\n40\n1\n3\nHello\n1\n\\Pthere\n"
                      "0\nENDSEC\n0\nEOF\n"),
           "write mtext");
    UcadDrawing mtext;
    ucad_drawing_init(&mtext);
    expect(ucad_dxf_load(&mtext, "/tmp/ucad-mtext.dxf", error, sizeof error), "load mtext");
    expect(ucad_drawing_model_count(&mtext) == 1, "mtext counts as one entity");
    int plain = 0;
    for (int i = 0; i < mtext.ent_count; i++) {
        if (mtext.entities[i].kind == UCAD_ENT_TEXT &&
            strcmp(mtext.strings + mtext.entities[i].text0, "Hello\nthere") == 0) {
            plain = 1;
        }
    }
    expect(plain, "mtext joins group 3 and group 1 and stores \\\\P as a paragraph break");
    ucad_drawing_free(&mtext);

    FILE *bom = fopen("/tmp/ucad-bom.dxf", "wb");
    expect(bom != NULL, "bom fixture");
    if (bom) {
        fputc(0xEF, bom);
        fputc(0xBB, bom);
        fputc(0xBF, bom);
        fputs("0\nSECTION\n2\nENTITIES\n0\nLINE\n10\n0\n20\n0\n11\n2\n21\n0\n0\nENDSEC\n0\nEOF\n", bom);
        fclose(bom);
    }
    UcadDrawing bom_drawing;
    ucad_drawing_init(&bom_drawing);
    expect(ucad_dxf_load(&bom_drawing, "/tmp/ucad-bom.dxf", error, sizeof error), "utf-8 bom dxf loads");
    expect(ucad_drawing_model_count(&bom_drawing) == 1, "bom file keeps the line");
    ucad_drawing_free(&bom_drawing);

    ucad_shell_init(&shell);
    ucad_view_init(&view, 16.0);
    snprintf(shell.command, sizeof shell.command, "open %s", sample_path);
    ucad_shell_submit(&shell, &view, &tune, 2.0f, &drawing, 800.0f, 600.0f);
    expect(strcmp(shell.status, "Opened ucad-sample.dxf (10 entities, 1 skipped)") == 0, "open command status");
    expect(ucad_drawing_bounds(&drawing, &minx, &miny, &maxx, &maxy), "bounds after open command");
    ucad_view_set_center(&view, 1000.0, 1000.0);
    ucad_view_smooth(&view, 1.0, &tune);
    snprintf(shell.command, sizeof shell.command, "zoom extents");
    ucad_shell_submit(&shell, &view, &tune, 2.0f, &drawing, 800.0f, 600.0f);
    expect(strstr(shell.status, "Zoom") != NULL && strstr(shell.status, "must be positive") == NULL, "zoom extents is not a percent");
    ucad_view_smooth(&view, 1.0, &tune);
    expect(near(view.center_x, (minx + maxx) * 0.5), "zoom extents centers x");
    expect(near(view.center_y, (miny + maxy) * 0.5), "zoom extents centers y");
    double world_w = 800.0 / view.pixels_per_unit;
    expect(world_w > (maxx - minx) * 1.04 && world_w < (maxx - minx) * 1.5, "zoom extents covers the geometry");
    snprintf(shell.command, sizeof shell.command, "ZOOM E");
    ucad_shell_submit(&shell, &view, &tune, 2.0f, &drawing, 800.0f, 600.0f);
    expect(strstr(shell.status, "must be positive") == NULL, "zoom e is case-insensitive");

    expect(write_text("/tmp/ucad sample.dxf",
                      "0\r\nSECTION\r\n2\r\nENTITIES\r\n0\r\nLWPOLYLINE\r\n70\r\n0\r\n"
                      "10\r\n0\r\n20\r\n0\r\n42\r\n1\r\n10\r\n10\r\n20\r\n0\r\n0\r\nENDSEC\r\n0\r\nEOF\r\n"),
           "write spaced path");
    snprintf(shell.command, sizeof shell.command, "open \"/tmp/ucad sample.dxf\"");
    ucad_shell_submit(&shell, &view, &tune, 2.0f, &drawing, 800.0f, 600.0f);
    expect(strcmp(drawing.name, "ucad sample.dxf") == 0, "quoted open keeps spaces in the path");
    expect(ucad_drawing_model_count(&drawing) == 1, "spaced path loaded");
    snprintf(shell.command, sizeof shell.command, "open");
    ucad_shell_submit(&shell, &view, &tune, 2.0f, &drawing, 800.0f, 600.0f);
    expect(strcmp(shell.status, "Open/Save") == 0 && shell.file_edit == UCAD_FILE_OPEN && !shell.file_open_text[0] &&
               shell.card_count == 2 && shell.cards[0] == UCAD_CARD_STYLE && shell.cards[1] == UCAD_CARD_FILE,
           "bare open opens the card");
    ucad_panel_collapse(&shell);
    snprintf(shell.command, sizeof shell.command, "open /tmp/ucad-missing-nope.dxf");
    ucad_shell_submit(&shell, &view, &tune, 2.0f, &drawing, 800.0f, 600.0f);
    expect(strncmp(shell.status, "Cannot open ", 12) == 0, "open command reports a missing file");
    expect(strcmp(drawing.name, "ucad sample.dxf") == 0, "failed open command keeps the drawing");

    ucad_shell_init(&shell);
    const char *open_prefix = "open";
    for (int i = 0; open_prefix[i]; i++) {
        ucad_shell_text(&shell, (unsigned)open_prefix[i]);
    }
    char ghost[160];
    ucad_shell_completion(&shell, &view, &tune, 2.0f, &drawing, ghost, sizeof ghost);
    expect(strcmp(ghost, " <ucad sample.dxf>: ") == 0, "open ghosts the current file");

    ucad_shell_init(&shell);
    snprintf(shell.command, sizeof shell.command, "open /tmp/ucad-missing-nope.dxf");
    ucad_shell_submit(&shell, &view, &tune, 2.0f, NULL, 0.0f, 0.0f);
    expect(strcmp(shell.status, "No drawing") == 0, "open with a null drawing does not crash");

    expect(write_text("/tmp/ucad-ocs.dxf",
                      "0\nSECTION\n2\nHEADER\n9\n$EXTMIN\n10\n-1000\n20\n-1000\n9\n$EXTMAX\n10\n1000\n20\n1000\n"
                      "0\nENDSEC\n0\nSECTION\n2\nENTITIES\n"
                      "0\nLWPOLYLINE\n8\n0\n70\n0\n210\n0\n220\n0\n230\n-1\n"
                      "10\n0\n20\n0\n42\n1\n10\n10\n20\n0\n"
                      "0\nARC\n8\n0\n10\n5\n20\n0\n40\n5\n50\n0\n51\n180\n210\n0\n220\n0\n230\n-1\n"
                      "0\nENDSEC\n0\nEOF\n"),
           "write mirrored extrusion");
    UcadDrawing ocs;
    ucad_drawing_init(&ocs);
    expect(ucad_dxf_load(&ocs, "/tmp/ucad-ocs.dxf", error, sizeof error), "load mirrored extrusion");
    expect(ucad_drawing_bounds(&ocs, &minx, &miny, &maxx, &maxy), "mirrored extrusion bounds");
    expect(maxy > 4.9 && maxy < 5.05 && miny > -0.05, "extrusion 0,0,-1 keeps the arc on +Y");
    expect(minx < -9.9 && minx > -10.1 && maxx < 0.05 && maxx > -0.05, "extrusion 0,0,-1 flips X, not Y");
    expect(fabs(maxx) < 50.0 && fabs(maxy) < 50.0, "header extents are not the zoom box");
    ucad_drawing_free(&ocs);

    expect(write_text("/tmp/ucad-rot90.dxf",
                      "0\nSECTION\n2\nENTITIES\n0\nTEXT\n8\n0\n10\n0\n20\n0\n40\n2\n1\nHi\n50\n90\n"
                      "0\nENDSEC\n0\nEOF\n"),
           "write rotated text");
    UcadDrawing rot90;
    ucad_drawing_init(&rot90);
    expect(ucad_dxf_load(&rot90, "/tmp/ucad-rot90.dxf", error, sizeof error), "load rotated text");
    expect(ucad_drawing_bounds(&rot90, &minx, &miny, &maxx, &maxy), "rotated text bounds");
    double text_w = (double)ucad_text_width("Hi", 1.0f) * 2.0 / 8.0;
    expect(text_w > 0.5, "Hi has a width");
    expect(near(minx, -2.0) && near(maxx, 0.0), "90 degree text turns height onto -X");
    expect(near(miny, 0.0) && near(maxy, text_w), "90 degree text turns width onto +Y");
    ucad_drawing_free(&rot90);

    expect(write_text("/tmp/ucad-align.dxf",
                      "0\nSECTION\n2\nENTITIES\n"
                      "0\nTEXT\n8\n0\n10\n0\n20\n0\n11\n10\n21\n10\n40\n2\n1\nHi\n72\n1\n"
                      "0\nTEXT\n8\n0\n10\n0\n20\n0\n11\n5\n21\n5\n40\n2\n1\nHi\n72\n4\n"
                      "0\nENDSEC\n0\nEOF\n"),
           "write aligned text");
    UcadDrawing aligned;
    ucad_drawing_init(&aligned);
    expect(ucad_dxf_load(&aligned, "/tmp/ucad-align.dxf", error, sizeof error), "load aligned text");
    expect(aligned.ent_count >= 2, "two text entities");
    int center_i = -1;
    int middle_i = -1;
    for (int i = 0; i < aligned.ent_count; i++) {
        if (aligned.entities[i].kind != UCAD_ENT_TEXT) {
            continue;
        }
        if (aligned.entities[i].align_h == 1) {
            center_i = i;
        }
        if (aligned.entities[i].align_h == 4) {
            middle_i = i;
        }
    }
    expect(center_i >= 0 && middle_i >= 0, "center and middle alignments are stored");
    expect(near(aligned.entities[center_i].x, 0.0) && near(aligned.entities[center_i].x2, 10.0),
           "center keeps both the insertion and the alignment point");
    aligned.entities[middle_i].kind = UCAD_ENT_NONE;
    expect(ucad_drawing_bounds(&aligned, &minx, &miny, &maxx, &maxy), "center text bounds");
    expect(near((minx + maxx) * 0.5, 10.0), "center text sits on the alignment point");
    expect(near(miny, 10.0) && near(maxy, 12.0), "center text keeps the requested height");
    aligned.entities[middle_i].kind = UCAD_ENT_TEXT;
    aligned.entities[center_i].kind = UCAD_ENT_NONE;
    expect(ucad_drawing_bounds(&aligned, &minx, &miny, &maxx, &maxy), "middle text bounds");
    expect(near((minx + maxx) * 0.5, 5.0) && near((miny + maxy) * 0.5, 5.0),
           "middle text is centered on the alignment point");
    ucad_drawing_free(&aligned);

    expect(write_text("/tmp/ucad-ucode.dxf",
                      "0\nSECTION\n2\nENTITIES\n"
                      "0\nTEXT\n8\n0\n10\n0\n20\n0\n40\n1\n1\n\\U+0048\\U+0069\n"
                      "0\nMTEXT\n8\n0\n10\n0\n20\n2\n40\n1\n1\n\\U+0041\n"
                      "0\nMTEXT\n8\n0\n10\n0\n20\n4\n40\n1\n1\n\\U+00A9\n"
                      "0\nENDSEC\n0\nEOF\n"),
           "write unicode text");
    UcadDrawing ucode;
    ucad_drawing_init(&ucode);
    expect(ucad_dxf_load(&ucode, "/tmp/ucad-ucode.dxf", error, sizeof error), "load unicode text");
    int saw_hi = 0;
    int saw_a = 0;
    int saw_q = 0;
    for (int i = 0; i < ucode.ent_count; i++) {
        if (ucode.entities[i].kind != UCAD_ENT_TEXT || ucode.entities[i].text0 < 0) {
            continue;
        }
        const char *value = ucode.strings + ucode.entities[i].text0;
        if (strcmp(value, "Hi") == 0) {
            saw_hi = 1;
        }
        if (strcmp(value, "A") == 0) {
            saw_a = 1;
        }
        if (strcmp(value, "?") == 0) {
            saw_q = 1;
        }
    }
    expect(saw_hi && saw_a && saw_q, "\\\\U+XXXX decodes to ASCII or a question mark");
    ucad_drawing_free(&ucode);

    expect(write_text("/tmp/ucad-spline.dxf",
                      "0\nSECTION\n2\nENTITIES\n"
                      "0\nPOLYLINE\n8\n0\n66\n1\n70\n4\n"
                      "0\nVERTEX\n8\n0\n10\n100\n20\n80\n70\n16\n"
                      "0\nVERTEX\n8\n0\n10\n0\n20\n0\n70\n8\n"
                      "0\nVERTEX\n8\n0\n10\n3\n20\n1\n70\n8\n"
                      "0\nSEQEND\n"
                      "0\nPOLYLINE\n8\n0\n66\n1\n70\n0\n"
                      "0\nVERTEX\n8\n0\n10\n9\n20\n9\n70\n16\n"
                      "0\nVERTEX\n8\n0\n10\n9\n20\n8\n70\n0\n"
                      "0\nSEQEND\n"
                      "0\nENDSEC\n0\nEOF\n"),
           "write spline-fit polyline");
    UcadDrawing spline;
    ucad_drawing_init(&spline);
    expect(ucad_dxf_load(&spline, "/tmp/ucad-spline.dxf", error, sizeof error), "load spline-fit polyline");
    expect(ucad_drawing_bounds(&spline, &minx, &miny, &maxx, &maxy), "spline-fit bounds");
    expect(maxx > 8.9 && maxx < 9.1 && maxy > 8.9 && maxy < 9.1, "a normal polyline keeps every vertex");
    expect(minx > -0.05 && minx < 0.05 && miny > -0.05 && miny < 0.05, "the spline frame is not part of the extents");
    ucad_drawing_free(&spline);

    expect(write_text("/tmp/ucad-pdmode.dxf",
                      "0\nSECTION\n2\nHEADER\n9\n$PDMODE\n70\n1\n9\n$PDSIZE\n40\n10\n0\nENDSEC\n"
                      "0\nSECTION\n2\nENTITIES\n0\nPOINT\n8\n0\n10\n2\n20\n3\n0\nENDSEC\n0\nEOF\n"),
           "write pdmode none");
    UcadDrawing points;
    ucad_drawing_init(&points);
    expect(ucad_dxf_load(&points, "/tmp/ucad-pdmode.dxf", error, sizeof error), "load pdmode none");
    expect(points.pdmode == 1 && near(points.pdsize, 10.0), "header stores PDMODE and PDSIZE");
    expect(ucad_drawing_bounds(&points, &minx, &miny, &maxx, &maxy), "pdmode 1 still has a point");
    expect(near(minx, 2.0) && near(maxx, 2.0) && near(miny, 3.0) && near(maxy, 3.0),
           "pdmode 1 does not grow the extents");
    UcadFrame point_frame;
    memset(&point_frame, 0, sizeof point_frame);
    UcadViewport point_vp = {0.0f, 0.0f, 400.0f, 300.0f};
    ucad_drawing_draw(&point_frame, &view, point_vp, &points);
    expect(point_frame.line_count == 0 && point_frame.rect_count == 0, "pdmode 1 draws nothing");
    ucad_frame_free(&point_frame);
    ucad_drawing_free(&points);

    expect(write_text("/tmp/ucad-pdsize.dxf",
                      "0\nSECTION\n2\nHEADER\n9\n$PDMODE\n70\n2\n9\n$PDSIZE\n40\n4\n0\nENDSEC\n"
                      "0\nSECTION\n2\nENTITIES\n0\nPOINT\n8\n0\n10\n0\n20\n0\n0\nENDSEC\n0\nEOF\n"),
           "write absolute point size");
    ucad_drawing_init(&points);
    expect(ucad_dxf_load(&points, "/tmp/ucad-pdsize.dxf", error, sizeof error), "load absolute point size");
    expect(ucad_drawing_bounds(&points, &minx, &miny, &maxx, &maxy), "absolute point bounds");
    expect(near(minx, -2.0) && near(maxx, 2.0) && near(miny, -2.0) && near(maxy, 2.0),
           "positive PDSIZE expands the point by half its size");
    ucad_drawing_free(&points);

    expect(write_text("/tmp/ucad-pdneg.dxf",
                      "0\nSECTION\n2\nHEADER\n9\n$PDMODE\n70\n3\n9\n$PDSIZE\n40\n-5\n0\nENDSEC\n"
                      "0\nSECTION\n2\nENTITIES\n0\nPOINT\n8\n0\n10\n1\n20\n1\n0\nENDSEC\n0\nEOF\n"),
           "write percent point size");
    ucad_drawing_init(&points);
    expect(ucad_dxf_load(&points, "/tmp/ucad-pdneg.dxf", error, sizeof error), "load percent point size");
    expect(ucad_drawing_bounds(&points, &minx, &miny, &maxx, &maxy), "percent point bounds");
    expect(near(minx, 1.0) && near(maxx, 1.0) && near(miny, 1.0) && near(maxy, 1.0),
           "a negative PDSIZE does not explode extents without a view");
    ucad_drawing_free(&points);

    ucad_shell_init(&shell);
    UcadView draw_view;
    ucad_view_init(&draw_view, 10.0);
    UcadViewport draw_vp = {0.0f, 0.0f, 400.0f, 300.0f};

    expect(write_text("/tmp/ucad-spline3.dxf",
                      "0\nSECTION\n2\nENTITIES\n0\nSPLINE\n8\n0\n70\n0\n71\n3\n"
                      "10\n0\n20\n0\n10\n1\n20\n2\n10\n2\n20\n-1\n10\n3\n20\n0\n"
                      "40\n0\n40\n0\n40\n0\n40\n0\n40\n1\n40\n1\n40\n1\n40\n1\n"
                      "0\nENDSEC\n0\nEOF\n"),
           "write cubic spline");
    UcadDrawing curve;
    ucad_drawing_init(&curve);
    expect(ucad_dxf_load(&curve, "/tmp/ucad-spline3.dxf", error, sizeof error), "load cubic spline");
    expect(ucad_drawing_model_count(&curve) == 1 && curve.skipped == 0, "cubic spline is kept");
    expect(ucad_drawing_bounds(&curve, &minx, &miny, &maxx, &maxy), "cubic spline bounds");
    expect(minx > -0.05 && maxx < 3.05 && miny > -1.05 && maxy < 2.05, "spline bounds stay inside the hull");
    expect(miny > -0.5 && maxy < 1.2, "spline bounds follow the curve, not the control polygon");
    shell.osnap_modes = UCAD_OSNAP_END;
    expect_snap(&curve, &shell, 0.2, 0.1, 0, 0.0, 0.0, 1, UCAD_OSNAP_END, 0, 0.0, 0.0, "spline start");
    expect_snap(&curve, &shell, 2.8, 0.1, 0, 0.0, 0.0, 1, UCAD_OSNAP_END, 0, 3.0, 0.0, "spline end");
    shell.osnap_modes = UCAD_OSNAP_NEA;
    UcadSnap curve_snap;
    ucad_snap_resolve(&curve, &shell, 10.0, 0.0, 0.0, 0, 1.5, 0.375, &curve_snap);
    expect(curve_snap.use == 1 && curve_snap.marker == UCAD_OSNAP_NEA && fabs(curve_snap.x - 1.5) < 0.02 &&
               fabs(curve_snap.y - 0.375) < 0.02,
           "spline nearest is the cubic midpoint");
    ucad_drawing_free(&curve);

    expect(write_text("/tmp/ucad-hatch.dxf",
                      "0\nSECTION\n2\nENTITIES\n0\nHATCH\n8\n0\n2\nSOLID\n10\n100\n20\n100\n30\n0\n70\n1\n91\n1\n"
                      "92\n2\n72\n0\n73\n1\n93\n4\n"
                      "10\n0\n20\n0\n10\n10\n20\n0\n10\n10\n20\n10\n10\n0\n20\n10\n"
                      "0\nENDSEC\n0\nEOF\n"),
           "write solid hatch");
    UcadDrawing hatch;
    ucad_drawing_init(&hatch);
    expect(ucad_dxf_load(&hatch, "/tmp/ucad-hatch.dxf", error, sizeof error), "load solid hatch");
    expect(ucad_drawing_bounds(&hatch, &minx, &miny, &maxx, &maxy), "solid hatch bounds");
    expect(near(minx, 0.0) && near(miny, 0.0) && near(maxx, 10.0) && near(maxy, 10.0),
           "hatch elevation is not a boundary vertex");
    shell.osnap_modes = UCAD_OSNAP_END;
    expect_snap(&hatch, &shell, 0.2, 0.1, 0, 0.0, 0.0, 1, UCAD_OSNAP_END, 0, 0.0, 0.0, "hatch corner");
    UcadFrame hatch_frame;
    memset(&hatch_frame, 0, sizeof hatch_frame);
    ucad_drawing_draw(&hatch_frame, &draw_view, draw_vp, &hatch);
    expect(hatch_frame.tri_count > 0, "solid hatch draws triangles");
    ucad_frame_free(&hatch_frame);
    ucad_drawing_free(&hatch);

    expect(write_text("/tmp/ucad-hole.dxf",
                      "0\nSECTION\n2\nENTITIES\n0\nHATCH\n8\n0\n2\nSOLID\n70\n1\n91\n2\n"
                      "92\n2\n72\n0\n73\n1\n93\n4\n"
                      "10\n0\n20\n0\n10\n10\n20\n0\n10\n10\n20\n10\n10\n0\n20\n10\n"
                      "92\n2\n72\n0\n73\n1\n93\n4\n"
                      "10\n4\n20\n4\n10\n6\n20\n4\n10\n6\n20\n6\n10\n4\n20\n6\n"
                      "0\nENDSEC\n0\nEOF\n"),
           "write holed hatch");
    ucad_drawing_init(&hatch);
    expect(ucad_dxf_load(&hatch, "/tmp/ucad-hole.dxf", error, sizeof error), "load holed hatch");
    memset(&hatch_frame, 0, sizeof hatch_frame);
    ucad_drawing_draw(&hatch_frame, &draw_view, draw_vp, &hatch);
    int hole_hit = 0;
    for (int i = 0; i < hatch_frame.tri_count; i++) {
        double cx = (hatch_frame.tris[i].x0 + hatch_frame.tris[i].x1 + hatch_frame.tris[i].x2) / 3.0;
        double cy = (hatch_frame.tris[i].y0 + hatch_frame.tris[i].y1 + hatch_frame.tris[i].y2) / 3.0;
        double wx = 0.0;
        double wy = 0.0;
        ucad_view_screen_to_world(&draw_view, draw_vp, cx, cy, &wx, &wy);
        if (wx > 4.05 && wx < 5.95 && wy > 4.05 && wy < 5.95) {
            hole_hit = 1;
        }
    }
    expect(hatch_frame.tri_count > 0 && !hole_hit, "solid hatch leaves the hole empty");
    ucad_frame_free(&hatch_frame);
    ucad_drawing_free(&hatch);

    expect(write_text("/tmp/ucad-pat.dxf",
                      "0\nSECTION\n2\nENTITIES\n0\nHATCH\n8\n0\n2\nANSI31\n70\n0\n91\n1\n"
                      "92\n2\n72\n0\n73\n1\n93\n4\n"
                      "10\n0\n20\n0\n10\n10\n20\n0\n10\n10\n20\n10\n10\n0\n20\n10\n"
                      "78\n1\n53\n0\n43\n0\n44\n0\n45\n0\n46\n2\n79\n2\n49\n1\n49\n-1\n"
                      "0\nENDSEC\n0\nEOF\n"),
           "write pattern hatch");
    ucad_drawing_init(&hatch);
    expect(ucad_dxf_load(&hatch, "/tmp/ucad-pat.dxf", error, sizeof error), "load pattern hatch");
    expect(hatch.pattern_count >= 1, "pattern line is stored");
    memset(&hatch_frame, 0, sizeof hatch_frame);
    ucad_drawing_draw(&hatch_frame, &draw_view, draw_vp, &hatch);
    expect(hatch_frame.line_count >= 4 && hatch_frame.tri_count == 0, "pattern hatch strokes dashes and does not fill");
    ucad_frame_free(&hatch_frame);
    ucad_drawing_free(&hatch);

    expect(write_text("/tmp/ucad-dim.dxf",
                      "0\nSECTION\n2\nBLOCKS\n0\nBLOCK\n2\n*D1\n10\n0\n20\n0\n"
                      "0\nLINE\n8\n0\n10\n0\n20\n0\n11\n8\n21\n1\n0\nENDBLK\n0\nENDSEC\n"
                      "0\nSECTION\n2\nENTITIES\n"
                      "0\nDIMENSION\n8\n0\n2\n*D1\n10\n100\n20\n100\n"
                      "0\nDIMENSION\n8\n0\n10\n0\n20\n0\n"
                      "0\nENDSEC\n0\nEOF\n"),
           "write dimension");
    UcadDrawing dim;
    ucad_drawing_init(&dim);
    expect(ucad_dxf_load(&dim, "/tmp/ucad-dim.dxf", error, sizeof error), "load dimension");
    expect(ucad_drawing_model_count(&dim) == 1 && dim.skipped == 1, "a dimension with no block is skipped");
    expect(ucad_drawing_bounds(&dim, &minx, &miny, &maxx, &maxy), "dimension bounds");
    expect(near(minx, 0.0) && near(miny, 0.0) && near(maxx, 8.0) && near(maxy, 1.0),
           "dimension geometry stays on the block, not the definition point");
    shell.osnap_modes = UCAD_OSNAP_END;
    shell.osnap_override = 0;
    expect_snap(&dim, &shell, 7.8, 0.9, 0, 0.0, 0.0, 1, UCAD_OSNAP_END, 0, 8.0, 1.0, "dimension endpoint");
    ucad_drawing_free(&dim);

    expect(write_text("/tmp/ucad-attrib.dxf",
                      "0\nSECTION\n2\nBLOCKS\n0\nBLOCK\n2\nTAGBLK\n10\n0\n20\n0\n"
                      "0\nLINE\n8\n0\n10\n0\n20\n0\n11\n4\n21\n0\n"
                      "0\nATTDEF\n8\n0\n10\n1\n20\n1\n40\n1\n1\nTEMPLATE\n2\nTAG\n0\nENDBLK\n0\nENDSEC\n"
                      "0\nSECTION\n2\nENTITIES\n0\nINSERT\n8\n0\n2\nTAGBLK\n10\n10\n20\n20\n"
                      "0\nATTRIB\n8\n0\n10\n12\n20\n21\n40\n1\n1\nHello\n2\nTAG\n0\nSEQEND\n"
                      "0\nENDSEC\n0\nEOF\n"),
           "write insert attribute");
    UcadDrawing attrib;
    ucad_drawing_init(&attrib);
    expect(ucad_dxf_load(&attrib, "/tmp/ucad-attrib.dxf", error, sizeof error), "load insert attribute");
    expect(ucad_drawing_model_count(&attrib) == 2 && attrib.skipped == 0, "attribute is drawn and the template is not");
    expect(ucad_drawing_bounds(&attrib, &minx, &miny, &maxx, &maxy), "attribute bounds");
    expect(minx < 10.05 && maxx > 13.9 && miny < 20.05 && maxy > 21.5, "attribute and block both add to the extents");
    int saw_hello = 0;
    for (int i = 0; i < attrib.ent_count; i++) {
        if (attrib.entities[i].kind == UCAD_ENT_TEXT && (attrib.entities[i].flags & 2) &&
            attrib.entities[i].text0 >= 0 && strcmp(attrib.strings + attrib.entities[i].text0, "Hello") == 0) {
            saw_hello = 1;
        }
    }
    expect(saw_hello, "attribute text is the value, not the tag");
    shell.osnap_modes = UCAD_OSNAP_NOD;
    expect_snap(&attrib, &shell, 12.2, 21.1, 0, 0.0, 0.0, 1, UCAD_OSNAP_NOD, 0, 12.0, 21.0, "attribute node");
    shell.osnap_modes = UCAD_OSNAP_END;
    expect_snap(&attrib, &shell, 10.2, 20.1, 0, 0.0, 0.0, 1, UCAD_OSNAP_END, 0, 10.0, 20.0, "inserted block endpoint");
    expect_snap(&attrib, &shell, 13.8, 20.1, 0, 0.0, 0.0, 1, UCAD_OSNAP_END, 0, 14.0, 20.0, "inserted block far endpoint");
    ucad_drawing_free(&attrib);

    expect(write_text("/tmp/ucad-leader.dxf",
                      "0\nSECTION\n2\nENTITIES\n0\nLEADER\n8\n0\n10\n0\n20\n0\n10\n5\n20\n5\n10\n8\n20\n2\n"
                      "0\nENDSEC\n0\nEOF\n"),
           "write leader");
    UcadDrawing leader;
    ucad_drawing_init(&leader);
    expect(ucad_dxf_load(&leader, "/tmp/ucad-leader.dxf", error, sizeof error), "load leader");
    expect(ucad_drawing_bounds(&leader, &minx, &miny, &maxx, &maxy), "leader bounds");
    expect(near(minx, 0.0) && near(miny, 0.0) && near(maxx, 8.0) && near(maxy, 5.0), "leader vertices are drawn");
    shell.osnap_modes = UCAD_OSNAP_END;
    expect_snap(&leader, &shell, 5.1, 4.8, 0, 0.0, 0.0, 1, UCAD_OSNAP_END, 0, 5.0, 5.0, "leader vertex");
    ucad_drawing_free(&leader);

    expect(write_text("/tmp/ucad-wide.dxf",
                      "0\nSECTION\n2\nENTITIES\n0\nLWPOLYLINE\n8\n0\n70\n0\n43\n2\n10\n0\n20\n0\n10\n10\n20\n0\n"
                      "0\nENDSEC\n0\nEOF\n"),
           "write wide polyline");
    UcadDrawing wide;
    ucad_drawing_init(&wide);
    expect(ucad_dxf_load(&wide, "/tmp/ucad-wide.dxf", error, sizeof error), "load wide polyline");
    expect(ucad_drawing_bounds(&wide, &minx, &miny, &maxx, &maxy), "wide polyline bounds");
    expect(near(minx, 0.0) && near(maxx, 10.0) && near(miny, -1.0) && near(maxy, 1.0),
           "width 2 outlines half a unit each side");
    shell.osnap_modes = UCAD_OSNAP_MID;
    expect_snap(&wide, &shell, 5.0, 0.3, 0, 0.0, 0.0, 1, UCAD_OSNAP_MID, 0, 5.0, 0.0, "wide polyline snaps the centerline");
    ucad_drawing_free(&wide);

    expect(write_text("/tmp/ucad-xline.dxf",
                      "0\nSECTION\n2\nENTITIES\n0\nXLINE\n8\n0\n10\n0\n20\n0\n11\n1\n21\n0\n0\nENDSEC\n0\nEOF\n"),
           "write xline");
    UcadDrawing xline;
    ucad_drawing_init(&xline);
    expect(ucad_dxf_load(&xline, "/tmp/ucad-xline.dxf", error, sizeof error), "load xline");
    expect(ucad_drawing_bounds(&xline, &minx, &miny, &maxx, &maxy), "xline bounds");
    expect(near(minx, 0.0) && near(maxx, 0.0) && near(miny, 0.0) && near(maxy, 0.0), "xline bounds are the finite point");
    memset(&hatch_frame, 0, sizeof hatch_frame);
    ucad_drawing_draw(&hatch_frame, &draw_view, draw_vp, &xline);
    expect(hatch_frame.line_count >= 1, "xline clips to a viewport segment");
    ucad_frame_free(&hatch_frame);
    shell.osnap_override = UCAD_OSNAP_END;
    expect_snap(&xline, &shell, 0.2, 0.1, 0, 0.0, 0.0, 0, 0, 0, 0.2, 0.1, "xline has no endpoint");
    shell.osnap_override = 0;
    shell.osnap_modes = UCAD_OSNAP_NEA;
    expect_snap(&xline, &shell, 3.0, 0.2, 0, 0.0, 0.0, 1, UCAD_OSNAP_NEA, 0, 3.0, 0.0, "xline nearest");
    shell.osnap_modes = UCAD_OSNAP_PER;
    expect_snap(&xline, &shell, 3.0, 0.2, 1, 3.0, 2.0, 1, UCAD_OSNAP_PER, 0, 3.0, 0.0, "xline perpendicular");
    ucad_drawing_free(&xline);

    expect(write_text("/tmp/ucad-ray.dxf",
                      "0\nSECTION\n2\nENTITIES\n0\nRAY\n8\n0\n10\n2\n20\n3\n11\n0\n21\n1\n0\nENDSEC\n0\nEOF\n"),
           "write ray");
    UcadDrawing ray;
    ucad_drawing_init(&ray);
    expect(ucad_dxf_load(&ray, "/tmp/ucad-ray.dxf", error, sizeof error), "load ray");
    expect(ucad_drawing_bounds(&ray, &minx, &miny, &maxx, &maxy), "ray bounds");
    expect(near(minx, 2.0) && near(maxx, 2.0) && near(miny, 3.0) && near(maxy, 3.0), "ray bounds are the start point");
    memset(&hatch_frame, 0, sizeof hatch_frame);
    ucad_drawing_draw(&hatch_frame, &draw_view, draw_vp, &ray);
    expect(hatch_frame.line_count >= 1, "ray clips to a viewport segment");
    ucad_frame_free(&hatch_frame);
    shell.osnap_modes = UCAD_OSNAP_END;
    expect_snap(&ray, &shell, 2.2, 3.1, 0, 0.0, 0.0, 1, UCAD_OSNAP_END, 0, 2.0, 3.0, "ray start");
    ucad_drawing_free(&ray);

    expect(write_text("/tmp/ucad-solid.dxf",
                      "0\nSECTION\n2\nENTITIES\n0\nSOLID\n8\n0\n10\n0\n20\n0\n11\n4\n21\n0\n12\n0\n22\n3\n13\n4\n23\n3\n"
                      "0\nENDSEC\n0\nEOF\n"),
           "write solid");
    UcadDrawing face;
    ucad_drawing_init(&face);
    expect(ucad_dxf_load(&face, "/tmp/ucad-solid.dxf", error, sizeof error), "load solid");
    expect(ucad_drawing_bounds(&face, &minx, &miny, &maxx, &maxy), "solid bounds");
    expect(near(minx, 0.0) && near(miny, 0.0) && near(maxx, 4.0) && near(maxy, 3.0), "solid corners set the extents");
    memset(&hatch_frame, 0, sizeof hatch_frame);
    ucad_drawing_draw(&hatch_frame, &draw_view, draw_vp, &face);
    expect(hatch_frame.tri_count == 2, "solid draws two triangles");
    ucad_frame_free(&hatch_frame);
    shell.osnap_modes = UCAD_OSNAP_END;
    expect_snap(&face, &shell, 3.8, 0.2, 0, 0.0, 0.0, 1, UCAD_OSNAP_END, 0, 4.0, 0.0, "solid edge endpoint");
    ucad_drawing_free(&face);

    expect(write_text("/tmp/ucad-trace.dxf",
                      "0\nSECTION\n2\nENTITIES\n0\nTRACE\n8\n0\n10\n0\n20\n0\n11\n2\n21\n0\n12\n2\n22\n2\n13\n0\n23\n2\n"
                      "0\nENDSEC\n0\nEOF\n"),
           "write trace");
    ucad_drawing_init(&face);
    expect(ucad_dxf_load(&face, "/tmp/ucad-trace.dxf", error, sizeof error), "load trace");
    memset(&hatch_frame, 0, sizeof hatch_frame);
    ucad_drawing_draw(&hatch_frame, &draw_view, draw_vp, &face);
    expect(hatch_frame.tri_count == 2, "trace draws two triangles");
    ucad_frame_free(&hatch_frame);
    ucad_drawing_free(&face);

    expect(write_text("/tmp/ucad-tri.dxf",
                      "0\nSECTION\n2\nENTITIES\n0\nSOLID\n8\n0\n10\n0\n20\n0\n11\n2\n21\n0\n12\n1\n22\n2\n13\n1\n23\n2\n"
                      "0\nENDSEC\n0\nEOF\n"),
           "write triangular solid");
    ucad_drawing_init(&face);
    expect(ucad_dxf_load(&face, "/tmp/ucad-tri.dxf", error, sizeof error), "load triangular solid");
    expect(face.ent_count >= 1 && face.entities[0].nvert == 3, "coincident solid corners collapse to a triangle");
    memset(&hatch_frame, 0, sizeof hatch_frame);
    ucad_drawing_draw(&hatch_frame, &draw_view, draw_vp, &face);
    expect(hatch_frame.tri_count == 1, "a triangular solid draws one triangle");
    ucad_frame_free(&hatch_frame);
    ucad_drawing_free(&face);

    expect(write_text("/tmp/ucad-hidden.dxf",
                      "0\nSECTION\n2\nHEADER\n9\n$LTSCALE\n40\n1\n0\nENDSEC\n0\nSECTION\n2\nTABLES\n0\nTABLE\n2\n"
                      "LTYPE\n70\n2\n0\nLTYPE\n2\nCONTINUOUS\n70\n0\n73\n0\n40\n0\n0\nLTYPE\n2\nHIDDEN\n70\n0\n73\n"
                      "2\n40\n0.375\n49\n0.25\n49\n-0.125\n0\nENDTAB\n0\nTABLE\n2\nLAYER\n70\n2\n0\nLAYER\n2\n0\n"
                      "70\n0\n62\n7\n6\nCONTINUOUS\n0\nLAYER\n2\nDASH\n70\n0\n62\n7\n6\nHIDDEN\n0\nENDTAB\n0\n"
                      "ENDSEC\n0\nSECTION\n2\nENTITIES\n0\nLINE\n8\n0\n6\nHIDDEN\n10\n0\n20\n0\n11\n10\n21\n0\n0\n"
                      "LINE\n8\n0\n6\nCONTINUOUS\n10\n0\n20\n5\n11\n10\n21\n5\n0\nLINE\n8\nDASH\n10\n0\n20\n-5\n"
                      "11\n10\n21\n-5\n0\nENDSEC\n0\nEOF\n"),
           "write hidden linetype");
    UcadDrawing styled;
    ucad_drawing_init(&styled);
    expect(ucad_dxf_load(&styled, "/tmp/ucad-hidden.dxf", error, sizeof error), "load hidden linetype");
    expect(styled.ltype_count >= 2, "linetype table is stored");
    expect(near(styled.ltscale, 1.0), "lt scale defaults from the header");
    memset(&hatch_frame, 0, sizeof hatch_frame);
    ucad_drawing_draw(&hatch_frame, &draw_view, draw_vp, &styled);
    int hidden_n = 0;
    int continuous_n = 0;
    int bylayer_n = 0;
    double hidden_len = 0.0;
    double continuous_len = 0.0;
    for (int i = 0; i < hatch_frame.line_count; i++) {
        const UcadLine *line = &hatch_frame.lines[i];
        double len = hypot((double)line->x1 - line->x0, (double)line->y1 - line->y0);
        float mid_y = (line->y0 + line->y1) * 0.5f;
        if (fabsf(mid_y - 150.0f) < 8.0f) {
            hidden_n++;
            hidden_len += len;
        } else if (fabsf(mid_y - 100.0f) < 8.0f) {
            continuous_n++;
            continuous_len += len;
        } else if (fabsf(mid_y - 200.0f) < 8.0f) {
            bylayer_n++;
        }
    }
    expect(hidden_n >= 2 && hidden_len > 40.0 && hidden_len < 90.0, "a HIDDEN line is dashed");
    expect(continuous_n == 1 && continuous_len > 90.0, "CONTINUOUS stays one segment");
    expect(bylayer_n >= 2, "a layer linetype applies when the entity does not name one");
    expect(hatch_frame.tri_count == 0, "dashes stay hairlines while lineweights are off");
    ucad_frame_free(&hatch_frame);
    ucad_drawing_free(&styled);

    expect(write_text("/tmp/ucad-lw0.dxf",
                      "0\nSECTION\n2\nHEADER\n9\n$LWDISPLAY\n290\n0\n0\nENDSEC\n0\nSECTION\n2\nENTITIES\n0\n"
                      "LINE\n8\n0\n370\n50\n10\n0\n20\n0\n11\n10\n21\n0\n0\nENDSEC\n0\nEOF\n"),
           "write hidden lineweight");
    ucad_drawing_init(&styled);
    expect(ucad_dxf_load(&styled, "/tmp/ucad-lw0.dxf", error, sizeof error), "load hidden lineweight");
    expect(styled.lwdisplay == 0, "lineweight display starts off");
    memset(&hatch_frame, 0, sizeof hatch_frame);
    ucad_drawing_draw(&hatch_frame, &draw_view, draw_vp, &styled);
    expect(hatch_frame.line_count == 1 && hatch_frame.tri_count == 0, "a lineweight stays a hairline while off");
    ucad_frame_free(&hatch_frame);
    ucad_drawing_free(&styled);

    expect(write_text("/tmp/ucad-lw1.dxf",
                      "0\nSECTION\n2\nHEADER\n9\n$LWDISPLAY\n290\n1\n0\nENDSEC\n0\nSECTION\n2\nENTITIES\n0\n"
                      "LINE\n8\n0\n370\n50\n10\n0\n20\n0\n11\n10\n21\n0\n0\nLINE\n8\n0\n10\n0\n20\n2\n11\n10\n"
                      "21\n2\n0\nENDSEC\n0\nEOF\n"),
           "write shown lineweight");
    ucad_drawing_init(&styled);
    expect(ucad_dxf_load(&styled, "/tmp/ucad-lw1.dxf", error, sizeof error), "load shown lineweight");
    expect(styled.lwdisplay == 1, "lineweight display follows the header");
    memset(&hatch_frame, 0, sizeof hatch_frame);
    ucad_drawing_draw(&hatch_frame, &draw_view, draw_vp, &styled);
    expect(hatch_frame.line_count == 1 && hatch_frame.tri_count == 26,
           "0.5 mm is a quad plus two round caps, and the hairline stays a line");
    float thick = 0.0f;
    for (int i = 0; i < hatch_frame.tri_count; i++) {
        const UcadTri *tri = &hatch_frame.tris[i];
        float ys[3] = {tri->y0, tri->y1, tri->y2};
        float lo = ys[0];
        float hi = ys[0];
        for (int k = 1; k < 3; k++) {
            if (ys[k] < lo) {
                lo = ys[k];
            }
            if (ys[k] > hi) {
                hi = ys[k];
            }
        }
        if (hi - lo > thick) {
            thick = hi - lo;
        }
    }
    expect(thick > 1.5f && thick < 2.5f, "0.5 mm is thicker than the hairline at this zoom");
    ucad_frame_free(&hatch_frame);
    ucad_drawing_free(&styled);

    expect(write_text("/tmp/ucad-style.dxf",
                      "0\nSECTION\n2\nTABLES\n0\nTABLE\n2\nSTYLE\n70\n4\n0\nSTYLE\n2\nSTANDARD\n70\n0\n40\n0\n"
                      "41\n1\n50\n0\n0\nSTYLE\n2\nWIDE\n70\n0\n40\n0\n41\n2\n50\n0\n0\nSTYLE\n2\nLEAN\n70\n0\n"
                      "40\n0\n41\n1\n50\n45\n0\nSTYLE\n2\nTALL\n70\n0\n40\n2\n41\n1\n50\n0\n0\nENDTAB\n0\n"
                      "ENDSEC\n0\nSECTION\n2\nENTITIES\n0\nTEXT\n8\n0\n7\nSTANDARD\n1\nHi\n10\n0\n20\n0\n40\n"
                      "1\n0\nTEXT\n8\n0\n7\nWIDE\n1\nHi\n10\n0\n20\n10\n40\n1\n0\nTEXT\n8\n0\n7\nLEAN\n1\nHi\n"
                      "10\n0\n20\n20\n40\n1\n0\nTEXT\n8\n0\n7\nTALL\n1\nHi\n10\n0\n20\n30\n40\n0.5\n0\n"
                      "ENDSEC\n0\nEOF\n"),
           "write text styles");
    ucad_drawing_init(&styled);
    expect(ucad_dxf_load(&styled, "/tmp/ucad-style.dxf", error, sizeof error), "load text styles");
    expect(styled.style_count == 4, "four text styles");
    expect(ucad_drawing_bounds(&styled, &minx, &miny, &maxx, &maxy), "style bounds");
    double plain_w = 0.0;
    double wide_w = 0.0;
    double lean_w = 0.0;
    double tall_h = 0.0;
    for (int i = 0; i < styled.ent_count; i++) {
        UcadDrawing one;
        memset(&one, 0, sizeof one);
        one.styles = styled.styles;
        one.style_count = styled.style_count;
        one.ltscale = 1.0;
        UcadEntity *copy = calloc(1, sizeof(UcadEntity));
        expect(copy != NULL, "style entity");
        if (!copy) {
            one.styles = NULL;
            ucad_drawing_free(&one);
            break;
        }
        *copy = styled.entities[i];
        one.entities = copy;
        one.ent_count = 1;
        one.ent_cap = 1;
        one.strings = styled.strings;
        one.string_len = styled.string_len;
        one.layers = styled.layers;
        one.layer_count = styled.layer_count;
        double a = 0.0;
        double b = 0.0;
        double c = 0.0;
        double d = 0.0;
        expect(ucad_drawing_bounds(&one, &a, &b, &c, &d), "one style bounds");
        if (copy->style == 0) {
            plain_w = c - a;
        } else if (copy->style == 1) {
            wide_w = c - a;
        } else if (copy->style == 2) {
            lean_w = c - a;
        } else if (copy->style == 3) {
            tall_h = d - b;
        }
        one.styles = NULL;
        one.strings = NULL;
        one.layers = NULL;
        ucad_drawing_free(&one);
    }
    expect(wide_w > plain_w * 1.7, "width factor 2 widens the text");
    expect(lean_w > plain_w + 0.7, "oblique 45 leans the text by about its height");
    expect(tall_h > 1.5 && tall_h < 2.5, "a fixed style height overrides the text height");
    ucad_drawing_free(&styled);

    UcadShell cards;
    ucad_shell_init(&cards);
    UcadDrawing card_drawing;
    ucad_drawing_init(&card_drawing);
    card_drawing.ltscale = 2.0;
    ucad_shell_show_style(&cards);
    ucad_shell_show_style(&cards);
    expect(cards.card_count == 1 && cards.panel_open, "an open style card is not added twice");
    float chrome_gap = ucad_chrome_gap(1.0f);
    float column = ucad_panel_width(&cards, &card_drawing, 1000.0f, 800.0f, 1.0f);
    expect(column >= 200.0f && column <= 1000.0f - 48.0f - 4.0f * chrome_gap,
           "the column is at least a fifth and leaves the activity bar");
    UcadLayout column_layout;
    ucad_layout_build(&column_layout, 1000.0f, 800.0f, 1.0f, 1, column);
    expect(near(column_layout.status.x, chrome_gap) && near(column_layout.status.w, 1000.0f - 2.0f * chrome_gap),
           "the status bar spans the window inside the margin");
    expect(near(column_layout.command.x + column_layout.command.w + chrome_gap, column_layout.panel.x),
           "a margin separates the command line from the column");
    expect(near(column_layout.viewport.x + column_layout.viewport.w + chrome_gap, column_layout.panel.x),
           "a margin separates the drawing from the column");
    expect(near(column_layout.tabs.x + column_layout.tabs.w + chrome_gap, column_layout.panel.x),
           "a margin separates the tabs from the column");
    expect(near(column_layout.panel.y, chrome_gap) &&
               near(column_layout.panel.y + column_layout.panel.h + chrome_gap, column_layout.status.y),
           "a margin separates the column from the status bar");
    expect(near(column_layout.activity.x + column_layout.activity.w + chrome_gap, column_layout.viewport.x),
           "a margin separates the activity bar from the drawing");
    UcadLayout closed_layout;
    ucad_layout_build(&closed_layout, 200.0f, 100.0f, 1.0f, 0, 0.0f);
    expect(closed_layout.activity.w == 48.0f && closed_layout.tabs.h == 35.0f && closed_layout.status.h == 22.0f,
           "a closed column keeps the old chrome");
    expect(closed_layout.activity.x == chrome_gap && closed_layout.activity.y == chrome_gap &&
               closed_layout.status.x == chrome_gap && near(closed_layout.status.w, 200.0f - 2.0f * chrome_gap),
           "chrome keeps a margin inside the window");
    expect(near(closed_layout.viewport.x, chrome_gap + 48.0f + chrome_gap) &&
               near(closed_layout.viewport.y, chrome_gap + 35.0f + chrome_gap) &&
               near(closed_layout.viewport.x + closed_layout.viewport.w, 200.0f - chrome_gap) &&
               near(closed_layout.viewport.y + closed_layout.viewport.h + chrome_gap, closed_layout.status.y) &&
               closed_layout.viewport.h > 0.0f && closed_layout.panel.w == 0.0f &&
               !ucad_split_metrics(&closed_layout, NULL, NULL, NULL, NULL),
           "a closed column leaves a margin around the drawing and no resize dots");
    UcadPanelGeom geom;
    ucad_panel_geometry(&cards, &column_layout, &card_drawing, &geom);
    expect(geom.open && geom.ncard == 1, "the style card is measured");
    expect(near(geom.cards[0].y, geom.y + geom.header + chrome_gap),
           "the top card keeps the window margin under the bar");
    UcadPanelHit hit;
    expect(ucad_panel_hit(&cards, &column_layout, &card_drawing, geom.close_x + 2.0f, geom.close_y + 2.0f, &hit) &&
               hit.action == UCAD_PANEL_COLLAPSE,
           "the top X closes the column");
    expect(ucad_panel_hit(&cards, &column_layout, &card_drawing, geom.cards[0].close_x + 2.0f,
                          geom.cards[0].close_y + 2.0f, &hit) &&
               hit.action == UCAD_PANEL_CLOSE,
           "the card X removes that card");
    expect(ucad_panel_hit(&cards, &column_layout, &card_drawing, geom.cards[0].row_x + 8.0f,
                          geom.cards[0].row_y + 2.0f, &hit) &&
               hit.action == UCAD_PANEL_LINEWEIGHT,
           "the lineweight row is a click target");
    UcadView style_view;
    ucad_view_init(&style_view, 16.0);
    UcadTuning style_tune;
    ucad_tuning_default(&style_tune);
    UcadFrame style_frame;
    memset(&style_frame, 0, sizeof style_frame);
    UcadJobs *style_jobs = ucad_jobs_create(0);
    expect(style_jobs != NULL, "style card jobs");
    if (style_jobs) {
        ucad_scene_build(&style_frame, style_jobs, &style_view, &column_layout, &cards, &style_tune, 0.0, 0.0, 0,
                         60.0, "test", &card_drawing);
        float title_x = geom.cards[0].x + 8.0f;
        float title_y = geom.cards[0].y + 8.0f;
        float row_h = 20.0f;
        int title_glyphs = 0;
        for (int i = 0; i < style_frame.glyph_count; i++) {
            UcadGlyph glyph = style_frame.glyphs[i];
            if (glyph.y >= title_y - 2.0f && glyph.y < title_y + 16.0f && glyph.x >= title_x - 1.0f &&
                glyph.x < title_x + 70.0f) {
                title_glyphs++;
            }
        }
        expect(title_glyphs >= 10, "the card title is drawn bold");
        int title_blue = 1;
        for (int i = 0; i < style_frame.glyph_count; i++) {
            UcadGlyph glyph = style_frame.glyphs[i];
            if (glyph.y < title_y - 2.0f || glyph.y >= title_y + 16.0f || glyph.x < title_x - 1.0f ||
                glyph.x >= title_x + 70.0f) {
                continue;
            }
            if (!(glyph.color.b > glyph.color.r && glyph.color.b > glyph.color.g)) {
                title_blue = 0;
            }
        }
        expect(title_blue, "the card title is light blue");
        float rule = geom.cards[0].w * 0.95f;
        float rule_x = geom.cards[0].x + (geom.cards[0].w - rule) * 0.5f;
        int top_rule = 0;
        int bottom_rule = 0;
        for (int i = 0; i < style_frame.rect_count; i++) {
            UcadRect rect = style_frame.rects[i];
            if (fabsf(rect.w - rule) > 1.0f || fabsf(rect.x - rule_x) > 1.0f || fabsf(rect.h - 1.0f) > 0.1f) {
                continue;
            }
            if (fabsf(rect.y - geom.cards[0].y) < 0.5f) {
                top_rule = 1;
            }
            if (fabsf(rect.y - (geom.cards[0].y + geom.cards[0].h - 1.0f)) < 0.5f) {
                bottom_rule = 1;
            }
        }
        expect(top_rule && bottom_rule, "card rules span 95 percent of the card and stay centered");
        int arrow_tris = 0;
        float item_y = title_y + row_h;
        for (int i = 0; i < style_frame.tri_count; i++) {
            UcadTri tri = style_frame.tris[i];
            float min_x = tri.x0 < tri.x1 ? tri.x0 : tri.x1;
            if (tri.x2 < min_x) {
                min_x = tri.x2;
            }
            float max_x = tri.x0 > tri.x1 ? tri.x0 : tri.x1;
            if (tri.x2 > max_x) {
                max_x = tri.x2;
            }
            float min_y = tri.y0 < tri.y1 ? tri.y0 : tri.y1;
            if (tri.y2 < min_y) {
                min_y = tri.y2;
            }
            float max_y = tri.y0 > tri.y1 ? tri.y0 : tri.y1;
            if (tri.y2 > max_y) {
                max_y = tri.y2;
            }
            if (min_x >= title_x - 1.0f && max_x <= title_x + 17.0f && min_y >= item_y - 1.0f &&
                max_y <= item_y + 17.0f) {
                arrow_tris++;
            }
        }
        expect(arrow_tris == 4, "an item draws an explorer chevron");
        int item_glyphs = 0;
        int item_past_arrow = 1;
        for (int i = 0; i < style_frame.glyph_count; i++) {
            UcadGlyph glyph = style_frame.glyphs[i];
            if (glyph.y < item_y - 2.0f || glyph.y >= item_y + 16.0f || glyph.x < title_x - 1.0f ||
                glyph.x > geom.cards[0].x + geom.cards[0].w) {
                continue;
            }
            item_glyphs++;
            if (glyph.x < title_x + 12.0f) {
                item_past_arrow = 0;
            }
        }
        expect(item_glyphs > 0 && item_past_arrow, "item text starts after the chevron");
        float name_h = 0.0f;
        float value_h = 0.0f;
        int saw_value = 0;
        for (int i = 0; i < style_frame.glyph_count; i++) {
            UcadGlyph glyph = style_frame.glyphs[i];
            if (glyph.y < item_y - 4.0f || glyph.y >= item_y + 18.0f || glyph.x < title_x + 12.0f) {
                continue;
            }
            if (glyph.color.r > 0.45f) {
                if (glyph.h > name_h) {
                    name_h = glyph.h;
                }
            } else if (glyph.h > value_h) {
                value_h = glyph.h;
                saw_value = 1;
            }
        }
        expect(saw_value && name_h > value_h + 0.4f, "a value is one point smaller and darker than its name");
        float outline_c = ucad_srgb_to_linear(0x4a / 255.0f);
        UcadViewport windows[6];
        windows[0] = column_layout.activity;
        windows[1] = column_layout.tabs;
        windows[2] = column_layout.viewport;
        windows[3] = column_layout.command;
        windows[4] = column_layout.status;
        windows[5] = column_layout.panel;
        int window_outlines = 0;
        for (int w = 0; w < 6; w++) {
            UcadViewport box = windows[w];
            int top = 0;
            int corner = 0;
            for (int i = style_frame.chrome_line; i < style_frame.line_count; i++) {
                UcadLine line = style_frame.lines[i];
                if (fabsf(line.color.r - outline_c) > 0.001f || fabsf(line.color.g - outline_c) > 0.001f ||
                    fabsf(line.color.b - outline_c) > 0.001f) {
                    continue;
                }
                if (line.y0 == line.y1 && fabsf(line.y0 - (box.y + 0.5f)) < 0.2f && line.x0 >= box.x - 0.1f &&
                    line.x1 <= box.x + box.w + 0.1f && (line.x1 - line.x0) > box.w * 0.4f) {
                    top = 1;
                }
                float dx = line.x1 - line.x0;
                float dy = line.y1 - line.y0;
                if (fabsf(dx) > 0.05f && fabsf(dy) > 0.05f) {
                    float reach = 3.0f;
                    int near0 = line.x0 >= box.x - 0.2f && line.x0 <= box.x + reach && line.y0 >= box.y - 0.2f &&
                                line.y0 <= box.y + reach;
                    int near1 = line.x1 >= box.x - 0.2f && line.x1 <= box.x + reach && line.y1 >= box.y - 0.2f &&
                                line.y1 <= box.y + reach;
                    if (near0 && near1) {
                        corner = 1;
                    }
                }
            }
            if (top && corner) {
                window_outlines++;
            }
        }
        expect(window_outlines == 6, "each window has a light rounded outline");
        int column_header = 0;
        for (int i = 0; i < style_frame.rect_count; i++) {
            UcadRect rect = style_frame.rects[i];
            if (same_rgb(rect.color, 0x252526) && fabsf(rect.x - geom.x) < 0.1f && fabsf(rect.y - geom.y) < 0.1f &&
                fabsf(rect.w - geom.w) < 0.1f && fabsf(rect.h - geom.header) < 0.1f) {
                column_header = 1;
            }
        }
        expect(column_header, "the right column header matches the tab bar");
        float chip_x = 0.0f;
        float chip_y = 0.0f;
        float chip_w = 0.0f;
        float chip_h = 0.0f;
        int chip_corner = 0;
        if (ucad_tab_rect(&cards, &column_layout, 0, &chip_x, &chip_y, &chip_w, &chip_h)) {
            for (int i = style_frame.chrome_line; i < style_frame.line_count; i++) {
                UcadLine line = style_frame.lines[i];
                if (fabsf(line.color.r - outline_c) > 0.001f) {
                    continue;
                }
                float dx = line.x1 - line.x0;
                float dy = line.y1 - line.y0;
                if (fabsf(dx) <= 0.05f || fabsf(dy) <= 0.05f) {
                    continue;
                }
                float reach = 3.0f;
                int near0 = line.x0 >= chip_x - 0.2f && line.x0 <= chip_x + reach && line.y0 >= chip_y - 0.2f &&
                            line.y0 <= chip_y + reach;
                int near1 = line.x1 >= chip_x - 0.2f && line.x1 <= chip_x + reach && line.y1 >= chip_y - 0.2f &&
                            line.y1 <= chip_y + reach;
                if (near0 && near1) {
                    chip_corner = 1;
                }
            }
        }
        expect(chip_corner, "each tab has a rounded outline");
        float dot_c = ucad_srgb_to_linear(0x6a / 255.0f);
        float split_cx = 0.0f;
        float split_cy = 0.0f;
        float split_r = 0.0f;
        float split_space = 0.0f;
        int dot_at[3] = {0, 0, 0};
        expect(ucad_split_metrics(&column_layout, &split_cx, &split_cy, &split_r, &split_space),
               "resize dots are measured while the column is open");
        float dot_centers[3] = {split_cy - split_space, split_cy, split_cy + split_space};
        for (int i = style_frame.chrome_tri; i < style_frame.tri_count; i++) {
            UcadTri tri = style_frame.tris[i];
            if (fabsf(tri.color.r - dot_c) > 0.001f || fabsf(tri.color.g - dot_c) > 0.001f ||
                fabsf(tri.color.b - dot_c) > 0.001f) {
                continue;
            }
            float mx = (tri.x0 + tri.x1 + tri.x2) / 3.0f;
            float my = (tri.y0 + tri.y1 + tri.y2) / 3.0f;
            if (fabsf(mx - split_cx) > split_r) {
                continue;
            }
            for (int j = 0; j < 3; j++) {
                if (fabsf(my - dot_centers[j]) <= split_r) {
                    dot_at[j]++;
                }
            }
        }
        expect(dot_at[0] >= 4 && dot_at[1] >= 4 && dot_at[2] >= 4, "three resize dots stack in the margin");
        ucad_frame_free(&style_frame);
        ucad_jobs_destroy(style_jobs);
    }
    float split_cx = 0.0f;
    float split_cy = 0.0f;
    float split_r = 0.0f;
    float split_space = 0.0f;
    expect(ucad_split_metrics(&column_layout, &split_cx, &split_cy, &split_r, &split_space),
           "the resize handle is the dots");
    expect(fabsf(split_cx - 0.5f * (column_layout.viewport.x + column_layout.viewport.w + column_layout.panel.x)) <
                   0.51f,
           "the dots are centered in the margin");
    expect(fabsf(split_cy - (column_layout.panel.y + column_layout.panel.h * 0.5f)) < 0.51f,
           "the dots are centered on the windows");
    expect(split_space > split_r, "the dots are separated");
    expect(ucad_panel_hit(&cards, &column_layout, &card_drawing, split_cx, split_cy, &hit) &&
               hit.action == UCAD_PANEL_DRAG,
           "the dots drag the column");
    expect(ucad_panel_hit(&cards, &column_layout, &card_drawing, column_layout.panel.x + 24.0f, split_cy, &hit) &&
               hit.action != UCAD_PANEL_DRAG,
           "the column body is not the resize handle");
    expect(!ucad_panel_hit(&cards, &column_layout, &card_drawing, split_cx, column_layout.panel.y + 3.0f, &hit),
           "the margin away from the dots does not drag");
    ucad_panel_drag_to(&cards, 1000.0f, 800.0f, 1.0f, split_cx);
    expect(cards.panel_user && cards.panel_width >= 22.0f, "a drag sticks");
    float follow = 640.0f;
    ucad_panel_drag_to(&cards, 1000.0f, 800.0f, 1.0f, follow);
    float followed = ucad_panel_width(&cards, &card_drawing, 1000.0f, 800.0f, 1.0f);
    UcadLayout follow_layout;
    ucad_layout_build(&follow_layout, 1000.0f, 800.0f, 1.0f, 1, followed);
    float follow_cx = 0.0f;
    expect(ucad_split_metrics(&follow_layout, &follow_cx, NULL, NULL, NULL) && fabsf(follow_cx - follow) < 0.6f,
           "dragging keeps the dots under the pointer");
    ucad_panel_drag_to(&cards, 1000.0f, 800.0f, 1.0f, 0.0f);
    float clamped = ucad_panel_width(&cards, &card_drawing, 1000.0f, 800.0f, 1.0f);
    expect(clamped + 48.0f + 4.0f * chrome_gap <= 1000.0f + 0.5f, "a drag cannot cover the activity bar");
    ucad_panel_close_card(&cards, 0);
    expect(!cards.panel_open && cards.card_count == 0 && !cards.panel_user, "the last card closes the column");
    ucad_shell_show_style(&cards);
    float reopened = ucad_panel_width(&cards, &card_drawing, 1000.0f, 800.0f, 1.0f);
    expect(!cards.panel_user && reopened >= 200.0f, "the next open starts from a fifth of the window");
    ucad_drawing_free(&card_drawing);

    expect(write_text("/tmp/ucad-wipeout.dxf",
                      "0\nSECTION\n2\nENTITIES\n0\nLINE\n8\n0\n10\n0\n20\n0\n11\n10\n21\n0\n0\nWIPEOUT\n8\n0\n"
                      "10\n0\n20\n0\n11\n1\n21\n0\n12\n0\n22\n1\n13\n10\n23\n2\n280\n1\n71\n1\n14\n-1\n24\n-1\n"
                      "14\n11\n24\n1\n0\nLINE\n8\n0\n10\n0\n20\n5\n11\n10\n21\n5\n0\nENDSEC\n0\nEOF\n"),
           "write wipeout");
    UcadDrawing wipe;
    ucad_drawing_init(&wipe);
    expect(ucad_dxf_load(&wipe, "/tmp/ucad-wipeout.dxf", error, sizeof error), "load wipeout");
    expect(ucad_drawing_model_count(&wipe) == 3 && wipe.skipped == 0, "wipeout and both lines are kept");
    expect(ucad_drawing_bounds(&wipe, &minx, &miny, &maxx, &maxy), "wipeout bounds");
    expect(near(minx, -1.0) && near(miny, -1.0) && near(maxx, 11.0) && near(maxy, 5.0),
           "wipeout corners join the line extents");
    memset(&hatch_frame, 0, sizeof hatch_frame);
    ucad_drawing_draw(&hatch_frame, &draw_view, draw_vp, &wipe);
    expect(hatch_frame.line_count == 2 && hatch_frame.mask_span_count >= 1, "a wipeout is a mask between the lines");
    expect(hatch_frame.mask_spans && hatch_frame.mask_spans[0].after_line == 1, "the mask covers only the first line");
    float paper_rgb = ucad_srgb_to_linear(0x1e / 255.0f);
    int covered = 0;
    int exposed = 0;
    int paper_ok = hatch_frame.mask_count > 0;
    for (int i = 0; i < hatch_frame.mask_count; i++) {
        const UcadTri *tri = &hatch_frame.masks[i];
        if (fabsf(tri->color.r - paper_rgb) > 1.0e-5f || fabsf(tri->color.g - paper_rgb) > 1.0e-5f ||
            fabsf(tri->color.b - paper_rgb) > 1.0e-5f) {
            paper_ok = 0;
        }
        if (point_in_tri(250.0f, 150.0f, tri)) {
            covered = 1;
        }
        if (point_in_tri(250.0f, 100.0f, tri)) {
            exposed = 1;
        }
    }
    expect(paper_ok, "a wipeout is the paper color");
    expect(covered && !exposed, "a wipeout covers the geometry under it and leaves the later line");
    ucad_frame_free(&hatch_frame);
    ucad_drawing_free(&wipe);

    expect(write_text("/tmp/ucad-mline.dxf",
                      "0\nSECTION\n2\nENTITIES\n0\nMLINE\n8\n0\n2\nSTANDARD\n40\n20\n70\n1\n71\n1\n"
                      "10\n0\n20\n0\n11\n1\n21\n0\n10\n10\n20\n0\n11\n1\n21\n0\n0\nENDSEC\n"
                      "0\nSECTION\n2\nOBJECTS\n0\nMLINESTYLE\n2\nSTANDARD\n70\n0\n"
                      "49\n0.5\n62\n7\n6\nCONTINUOUS\n49\n-0.5\n62\n7\n6\nCONTINUOUS\n"
                      "0\nENDSEC\n0\nEOF\n"),
           "write mline");
    UcadDrawing mline;
    ucad_drawing_init(&mline);
    expect(ucad_dxf_load(&mline, "/tmp/ucad-mline.dxf", error, sizeof error), "load mline");
    expect(mline.mstyle_count == 1 && mline.mstyles[0].nelem == 2, "mline style keeps both elements");
    expect(ucad_drawing_model_count(&mline) == 1 && mline.skipped == 0, "mline is kept");
    memset(&hatch_frame, 0, sizeof hatch_frame);
    ucad_drawing_draw(&hatch_frame, &draw_view, draw_vp, &mline);
    int hi_n = 0;
    int lo_n = 0;
    for (int i = 0; i < hatch_frame.line_count; i++) {
        const UcadLine *line = &hatch_frame.lines[i];
        float mid_y = (line->y0 + line->y1) * 0.5f;
        float len = hypotf(line->x1 - line->x0, line->y1 - line->y0);
        if (len < 80.0f) {
            continue;
        }
        if (fabsf(mid_y - 50.0f) < 2.0f) {
            hi_n++;
        } else if (fabsf(mid_y - 250.0f) < 2.0f) {
            lo_n++;
        }
    }
    expect(hi_n >= 1 && lo_n >= 1 && hatch_frame.tri_count == 0, "an mline draws both offsets");
    ucad_frame_free(&hatch_frame);
    shell.osnap_modes = UCAD_OSNAP_END;
    expect_snap(&mline, &shell, 0.2, 10.1, 0, 0.0, 0.0, 1, UCAD_OSNAP_END, 0, 0.0, 10.0, "mline positive offset");
    expect_snap(&mline, &shell, 0.2, -9.9, 0, 0.0, 0.0, 1, UCAD_OSNAP_END, 0, 0.0, -10.0, "mline negative offset");
    ucad_drawing_free(&mline);

    expect(write_text("/tmp/ucad-ansi.dxf",
                      "0\nSECTION\n2\nENTITIES\n0\nHATCH\n8\n0\n2\nANSI31\n70\n0\n91\n1\n"
                      "92\n2\n72\n0\n73\n1\n93\n4\n"
                      "10\n0\n20\n0\n10\n10\n20\n0\n10\n10\n20\n10\n10\n0\n20\n10\n"
                      "0\nENDSEC\n0\nEOF\n"),
           "write named hatch");
    UcadDrawing ansi;
    ucad_drawing_init(&ansi);
    expect(ucad_dxf_load(&ansi, "/tmp/ucad-ansi.dxf", error, sizeof error), "load named hatch");
    expect(ucad_drawing_model_count(&ansi) == 1 && ansi.pattern_count >= 1, "ANSI31 is expanded when no lines are stored");
    memset(&hatch_frame, 0, sizeof hatch_frame);
    ucad_drawing_draw(&hatch_frame, &draw_view, draw_vp, &ansi);
    int diagonal = 0;
    for (int i = 0; i < hatch_frame.line_count; i++) {
        float dx = fabsf(hatch_frame.lines[i].x1 - hatch_frame.lines[i].x0);
        float dy = fabsf(hatch_frame.lines[i].y1 - hatch_frame.lines[i].y0);
        float gap = dx > dy ? dx - dy : dy - dx;
        if (dx > 5.0f && dy > 5.0f && gap < 1.0f) {
            diagonal = 1;
        }
    }
    expect(hatch_frame.line_count >= 4 && hatch_frame.tri_count == 0 && diagonal, "ANSI31 draws 45 degree lines");
    ucad_frame_free(&hatch_frame);
    ucad_drawing_free(&ansi);

    expect(write_text("/tmp/ucad-nope.dxf",
                      "0\nSECTION\n2\nENTITIES\n0\nHATCH\n8\n0\n2\nNOPE\n70\n0\n91\n1\n"
                      "92\n2\n72\n0\n73\n1\n93\n4\n"
                      "10\n0\n20\n0\n10\n10\n20\n0\n10\n10\n20\n10\n10\n0\n20\n10\n"
                      "0\nENDSEC\n0\nEOF\n"),
           "write unknown hatch");
    ucad_drawing_init(&ansi);
    expect(ucad_dxf_load(&ansi, "/tmp/ucad-nope.dxf", error, sizeof error), "load unknown hatch");
    expect(ucad_drawing_model_count(&ansi) == 0 && ansi.skipped == 1, "an unknown hatch pattern is skipped");
    ucad_drawing_free(&ansi);

    expect(write_text("/tmp/ucad-mleader.dxf",
                      "0\nSECTION\n2\nENTITIES\n0\nMULTILEADER\n8\n0\n300\nCONTEXT_DATA{\n40\n1\n41\n1\n140\n0\n"
                      "290\n1\n304\nNOTE\n12\n6\n22\n1\n13\n1\n23\n0\n302\nLEADER{\n40\n0\n304\nLEADER_LINE{\n"
                      "10\n0\n20\n0\n10\n5\n20\n1\n305\n}\n303\n}\n301\n}\n0\nENDSEC\n0\nEOF\n"),
           "write multileader");
    UcadDrawing mlead;
    ucad_drawing_init(&mlead);
    expect(ucad_dxf_load(&mlead, "/tmp/ucad-mleader.dxf", error, sizeof error), "load multileader");
    expect(ucad_drawing_model_count(&mlead) == 1 && mlead.skipped == 0, "multileader is kept");
    expect(ucad_drawing_bounds(&mlead, &minx, &miny, &maxx, &maxy), "multileader bounds");
    expect(minx <= 0.05 && miny <= 0.05 && maxx >= 5.9 && maxy >= 0.95, "multileader includes the leader and the text");
    memset(&hatch_frame, 0, sizeof hatch_frame);
    ucad_drawing_draw(&hatch_frame, &draw_view, draw_vp, &mlead);
    expect(hatch_frame.line_count >= 1 && hatch_frame.glyph_count > 0, "multileader draws the leader and the note");
    ucad_frame_free(&hatch_frame);
    ucad_drawing_free(&mlead);

    expect(write_text("/tmp/ucad-tol.dxf",
                      "0\nSECTION\n2\nHEADER\n9\n$DIMTXT\n40\n1\n9\n$DIMSCALE\n40\n1\n0\nENDSEC\n"
                      "0\nSECTION\n2\nENTITIES\n0\nTOLERANCE\n8\n0\n10\n1\n20\n2\n11\n1\n21\n0\n"
                      "1\n{\\Fgdt;j}%%v0.1%%vA\n0\nENDSEC\n0\nEOF\n"),
           "write tolerance");
    UcadDrawing tol;
    ucad_drawing_init(&tol);
    expect(ucad_dxf_load(&tol, "/tmp/ucad-tol.dxf", error, sizeof error), "load tolerance");
    expect(tol.ent_count >= 1 && tol.entities[0].text0 >= 0 && tol.strings, "tolerance keeps its string");
    if (tol.ent_count >= 1 && tol.entities[0].text0 >= 0 && tol.strings) {
        const char *plain = tol.strings + tol.entities[0].text0;
        expect(strstr(plain, "POS") != NULL && strstr(plain, "0.1") != NULL, "tolerance text is plain");
    }
    expect(ucad_drawing_bounds(&tol, &minx, &miny, &maxx, &maxy), "tolerance bounds");
    expect(minx <= 1.05 && maxx >= 1.0 && miny <= 2.05 && maxy >= 2.0, "tolerance bounds include the insertion");
    memset(&hatch_frame, 0, sizeof hatch_frame);
    ucad_drawing_draw(&hatch_frame, &draw_view, draw_vp, &tol);
    expect(hatch_frame.glyph_count > 0, "tolerance draws glyphs");
    ucad_frame_free(&hatch_frame);
    shell.osnap_modes = UCAD_OSNAP_NOD;
    expect_snap(&tol, &shell, 1.2, 2.1, 0, 0.0, 0.0, 1, UCAD_OSNAP_NOD, 0, 1.0, 2.0, "tolerance insertion");
    ucad_drawing_free(&tol);

    UcadShell save_shell;
    ucad_shell_init(&save_shell);
    UcadView save_view;
    ucad_view_init(&save_view, 16.0);
    UcadTuning save_tune;
    ucad_tuning_default(&save_tune);
    double keep_x = save_view.center_x;
    double keep_y = save_view.center_y;
    snprintf(save_shell.command, sizeof save_shell.command, "save");
    ucad_shell_submit(&save_shell, &save_view, &save_tune, 2.0f, NULL, 800.0f, 600.0f);
    expect(strcmp(save_shell.status, "No drawing") == 0, "save without a drawing");

    UcadDrawing named;
    ucad_drawing_init(&named);
    snprintf(save_shell.command, sizeof save_shell.command, "save");
    ucad_shell_submit(&save_shell, &save_view, &save_tune, 2.0f, &named, 800.0f, 600.0f);
    expect(strcmp(save_shell.status, "Open/Save") == 0 && save_shell.card_count == 1 &&
               save_shell.cards[0] == UCAD_CARD_FILE && save_shell.file_edit == UCAD_FILE_SAVE &&
               !save_shell.file_save_text[0] && !save_shell.file_binary,
           "save without a file name");
    expect(!named.name[0] && named.ent_count == 0, "a nameless save changes nothing");
    ucad_panel_collapse(&save_shell);
    snprintf(save_shell.command, sizeof save_shell.command, "line 0,0 10,4");
    ucad_shell_submit(&save_shell, &save_view, &save_tune, 2.0f, &named, 800.0f, 600.0f);
    expect(save_shell.draw_mode != UCAD_DRAW_NONE, "line stays open after two typed points");
    save_shell.command[0] = 0;
    ucad_shell_submit(&save_shell, &save_view, &save_tune, 2.0f, &named, 800.0f, 600.0f);
    expect(strcmp(save_shell.status, "Line") == 0, "a blank entry ends the line");
    snprintf(save_shell.command, sizeof save_shell.command, "rect 1,1 5,3");
    ucad_shell_submit(&save_shell, &save_view, &save_tune, 2.0f, &named, 800.0f, 600.0f);
    expect(strcmp(save_shell.status, "Rectangle") == 0, "rect completes");
    expect(ucad_drawing_model_count(&named) == 2, "line and rect are both stored");
    snprintf(save_shell.command, sizeof save_shell.command, "save /tmp/ucad-round.dxf");
    ucad_shell_submit(&save_shell, &save_view, &save_tune, 2.0f, &named, 800.0f, 600.0f);
    expect(strcmp(save_shell.status, "Saved ucad-round.dxf") == 0, "save status");
    expect(strcmp(named.name, "ucad-round.dxf") == 0, "save names the tab");
    expect(strcmp(named.path, "/tmp/ucad-round.dxf") == 0, "save remembers the path");
    expect(!save_shell.panel_open && save_shell.card_count == 0, "save does not open a card");
    expect(near(save_view.center_x, keep_x) && near(save_view.center_y, keep_y), "save does not move the view");
    expect(ascii_dxf("/tmp/ucad-round.dxf"), "a saved file is ASCII DXF");
    ucad_shell_text(&save_shell, 's');
    char save_ghost[80];
    ucad_shell_completion(&save_shell, &save_view, &save_tune, 2.0f, &named, save_ghost, sizeof save_ghost);
    expect(strcmp(save_ghost, "ave <ucad-round.dxf>: ") == 0, "save ghosts the current file");
    ucad_shell_key(&save_shell, UCAD_KEY_ESCAPE, 1);

    UcadDrawing back;
    ucad_drawing_init(&back);
    expect(ucad_dxf_load(&back, "/tmp/ucad-round.dxf", error, sizeof error), "reload the saved line and rect");
    expect(ucad_drawing_model_count(&back) == 2, "line and rect survive a reload");
    const UcadEntity *saved_line = nth_kind(&back, UCAD_ENT_LINE, 0);
    const UcadEntity *saved_poly = nth_kind(&back, UCAD_ENT_POLY, 0);
    expect(saved_line && near(saved_line->x, 0.0) && near(saved_line->y, 0.0) && near(saved_line->x2, 10.0) &&
               near(saved_line->y2, 4.0),
           "the line coordinates survive");
    expect(saved_poly && saved_poly->nvert == 4 && (saved_poly->flags & UCAD_POLY_CLOSED) && back.verts,
           "the rectangle is a closed polyline");
    if (saved_poly && back.verts && saved_poly->nvert == 4 && saved_poly->vert0 >= 0 &&
        saved_poly->vert0 + 4 <= back.vert_count) {
        const UcadVertex *corner = back.verts + saved_poly->vert0;
        expect(near(corner[0].x, 1.0) && near(corner[0].y, 1.0) && near(corner[1].x, 5.0) &&
                   near(corner[1].y, 1.0) && near(corner[2].x, 5.0) && near(corner[2].y, 3.0) &&
                   near(corner[3].x, 1.0) && near(corner[3].y, 3.0),
               "rectangle corners stay in file order");
    }
    expect(back.insunits == 0 && near(back.ltscale, 1.0) && !back.lwdisplay,
           "the drawn file keeps the default header");
    ucad_drawing_free(&back);

    named.modified = 1;
    snprintf(save_shell.command, sizeof save_shell.command, "save");
    ucad_shell_submit(&save_shell, &save_view, &save_tune, 2.0f, &named, 800.0f, 600.0f);
    expect(strcmp(save_shell.status, "Saved ucad-round.dxf") == 0 && save_shell.file_edit == UCAD_FILE_SAVE &&
               strcmp(save_shell.file_save_text, "/tmp/ucad-round.dxf") == 0 && !save_shell.file_binary &&
               !named.modified,
           "bare save writes the current file and opens the card");
    ucad_panel_collapse(&save_shell);
    int kept_count = named.ent_count;
    snprintf(save_shell.command, sizeof save_shell.command, "save /tmp/ucad-missing-dir/nope.dxf");
    ucad_shell_submit(&save_shell, &save_view, &save_tune, 2.0f, &named, 800.0f, 600.0f);
    expect(strstr(save_shell.status, "Cannot") != NULL, "a missing directory does not save");
    expect(strcmp(named.name, "ucad-round.dxf") == 0 && named.ent_count == kept_count, "a failed save keeps the drawing");

    int poly_at = -1;
    for (int i = 0; i < named.ent_count; i++) {
        if (named.entities[i].kind == UCAD_ENT_POLY) {
            poly_at = i;
        }
    }
    expect(poly_at >= 0, "the rectangle is still in memory");
    if (poly_at >= 0) {
        named.entities[poly_at].kind = 99;
    }
    snprintf(save_shell.command, sizeof save_shell.command, "save /tmp/ucad-round.dxf");
    ucad_shell_submit(&save_shell, &save_view, &save_tune, 2.0f, &named, 800.0f, 600.0f);
    expect(strstr(save_shell.status, "not implemented") != NULL, "an unwritten entity is reported");
    expect(poly_at >= 0 && named.entities[poly_at].kind == 99 && named.ent_count == kept_count,
           "an unwritten entity stays in the session");
    ucad_drawing_init(&back);
    expect(ucad_dxf_load(&back, "/tmp/ucad-round.dxf", error, sizeof error), "reload omits the unwritten entity");
    expect(ucad_drawing_model_count(&back) == 1 && nth_kind(&back, UCAD_ENT_LINE, 0) && !nth_kind(&back, UCAD_ENT_POLY, 0),
           "the file keeps the line and drops the unwritten rectangle");
    ucad_drawing_free(&back);

    UcadDrawing spaced;
    ucad_drawing_init(&spaced);
    expect(ucad_drawing_add_line(&spaced, 0.0, 0.0, 1.0, 1.0), "a line for the quoted save");
    snprintf(save_shell.command, sizeof save_shell.command, "save \"/tmp/ucad round out.dxf\"");
    ucad_shell_submit(&save_shell, &save_view, &save_tune, 2.0f, &spaced, 800.0f, 600.0f);
    expect(strcmp(spaced.name, "ucad round out.dxf") == 0, "a quoted save keeps spaces in the path");
    ucad_drawing_free(&spaced);
    ucad_drawing_free(&named);

    UcadDrawing ext;
    ucad_drawing_init(&ext);
    expect(ucad_drawing_add_line(&ext, 0.0, 0.0, 3.0, 1.0), "a line for the extension save");
    snprintf(save_shell.command, sizeof save_shell.command, "save /tmp/ucad-noext");
    ucad_shell_submit(&save_shell, &save_view, &save_tune, 2.0f, &ext, 800.0f, 600.0f);
    expect(strcmp(save_shell.status, "Saved ucad-noext.dxf") == 0, "save adds the dxf extension");
    expect(strcmp(ext.path, "/tmp/ucad-noext.dxf") == 0 && strcmp(ext.name, "ucad-noext.dxf") == 0,
           "the saved name keeps one dxf extension");
    UcadDrawing ext_back;
    ucad_drawing_init(&ext_back);
    snprintf(save_shell.command, sizeof save_shell.command, "open /tmp/ucad-noext");
    ucad_shell_submit(&save_shell, &save_view, &save_tune, 2.0f, &ext_back, 800.0f, 600.0f);
    const UcadEntity *ext_line = nth_kind(&ext_back, UCAD_ENT_LINE, 0);
    expect(ucad_drawing_model_count(&ext_back) == 1 && ext_line && near(ext_line->x2, 3.0) && near(ext_line->y2, 1.0),
           "open finds a dxf when the extension was omitted");
    expect(strcmp(ext_back.name, "ucad-noext.dxf") == 0, "open remembers the dxf name");
    ucad_drawing_free(&ext_back);
    ucad_drawing_free(&ext);

    const char *home = getenv("HOME");
    char home_file[512];
    home_file[0] = 0;
    if (home && home[0] &&
        snprintf(home_file, sizeof home_file, "%s/ucad-selftest-tilde.dxf", home) < (int)sizeof home_file) {
        UcadDrawing tilde;
        ucad_drawing_init(&tilde);
        expect(ucad_drawing_add_line(&tilde, 2.0, 0.0, 4.0, 0.0), "a line for the home save");
        snprintf(save_shell.command, sizeof save_shell.command, "save ~/ucad-selftest-tilde");
        ucad_shell_submit(&save_shell, &save_view, &save_tune, 2.0f, &tilde, 800.0f, 600.0f);
        expect(strcmp(tilde.path, home_file) == 0 && strcmp(save_shell.status, "Saved ucad-selftest-tilde.dxf") == 0,
               "save expands ~ and adds dxf");
        ucad_drawing_free(&tilde);
        UcadDrawing tilde_back;
        ucad_drawing_init(&tilde_back);
        snprintf(save_shell.command, sizeof save_shell.command, "open ~/ucad-selftest-tilde");
        ucad_shell_submit(&save_shell, &save_view, &save_tune, 2.0f, &tilde_back, 800.0f, 600.0f);
        const UcadEntity *home_line = nth_kind(&tilde_back, UCAD_ENT_LINE, 0);
        expect(ucad_drawing_model_count(&tilde_back) == 1 && home_line && near(home_line->x, 2.0) &&
                   near(home_line->x2, 4.0),
               "open expands ~ and finds the dxf");
        ucad_drawing_free(&tilde_back);
        remove(home_file);
    }

    expect(write_text("/tmp/ucad-rich.dxf",
                      "0\nSECTION\n2\nHEADER\n9\n$INSUNITS\n70\n4\n9\n$LTSCALE\n40\n2.5\n9\n$LWDISPLAY\n290\n1\n"
                      "9\n$PDMODE\n70\n35\n9\n$PDSIZE\n40\n0.5\n9\n$DIMTXT\n40\n1\n9\n$DIMSCALE\n40\n1\n0\nENDSEC\n"
                      "0\nSECTION\n2\nTABLES\n0\nTABLE\n2\nLAYER\n70\n2\n"
                      "0\nLAYER\n2\n0\n70\n0\n62\n7\n"
                      "0\nLAYER\n2\nWALLS\n70\n0\n62\n1\n6\nDASH\n0\nENDTAB\n"
                      "0\nTABLE\n2\nLTYPE\n70\n1\n0\nLTYPE\n2\nDASH\n70\n0\n73\n2\n40\n0.75\n49\n0.5\n49\n-0.25\n"
                      "0\nENDTAB\n0\nTABLE\n2\nSTYLE\n70\n1\n0\nSTYLE\n2\nWIDE\n70\n0\n40\n0\n41\n2\n50\n0\n"
                      "0\nENDTAB\n0\nENDSEC\n"
                      "0\nSECTION\n2\nBLOCKS\n0\nBLOCK\n2\nBOX\n70\n0\n10\n0\n20\n0\n3\nBOX\n"
                      "0\nLINE\n8\n0\n10\n0\n20\n0\n11\n2\n21\n0\n0\nENDBLK\n0\nENDSEC\n"
                      "0\nSECTION\n2\nENTITIES\n"
                      "0\nCIRCLE\n8\n0\n10\n5\n20\n5\n40\n2\n"
                      "0\nTEXT\n8\n0\n7\nWIDE\n10\n1\n20\n1\n40\n2\n1\nHi\n"
                      "0\nARC\n8\n0\n10\n0\n20\n0\n40\n3\n50\n0\n51\n90\n210\n0\n220\n0\n230\n-1\n"
                      "0\nINSERT\n8\n0\n2\nBOX\n10\n100\n20\n50\n"
                      "0\nATTRIB\n8\n0\n10\n12\n20\n21\n40\n1\n1\nHello\n2\nTAG\n"
                      "0\nMLINE\n8\n0\n2\nCUSTOM\n40\n2\n70\n1\n71\n1\n10\n0\n20\n0\n10\n10\n20\n0\n"
                      "0\nLWPOLYLINE\n8\n0\n90\n2\n70\n0\n10\n0\n20\n0\n42\n1\n10\n10\n20\n0\n"
                      "0\nSPLINE\n8\n0\n11\n0\n21\n0\n11\n10\n21\n4\n"
                      "0\nHATCH\n8\n0\n2\nUSER\n70\n0\n91\n1\n92\n2\n72\n0\n73\n1\n93\n4\n"
                      "10\n0\n20\n0\n10\n10\n20\n0\n10\n10\n20\n10\n10\n0\n20\n10\n"
                      "78\n1\n53\n0\n43\n0\n44\n0\n45\n0\n46\n2\n49\n1\n49\n-1\n"
                      "0\nHATCH\n8\n0\n2\nSOLID\n70\n1\n91\n1\n92\n2\n72\n0\n73\n1\n93\n4\n"
                      "10\n0\n20\n0\n10\n1\n20\n0\n10\n1\n20\n1\n10\n0\n20\n1\n"
                      "0\nENDSEC\n0\nSECTION\n2\nOBJECTS\n0\nMLINESTYLE\n2\nCUSTOM\n70\n0\n62\n256\n"
                      "49\n1.25\n62\n7\n6\nCONTINUOUS\n49\n-0.25\n62\n7\n6\nCONTINUOUS\n"
                      "0\nENDSEC\n0\nEOF\n"),
           "write rich dxf");
    UcadDrawing rich;
    ucad_drawing_init(&rich);
    int rich_ok = ucad_dxf_load(&rich, "/tmp/ucad-rich.dxf", error, sizeof error);
    if (!rich_ok) {
        fprintf(stderr, "fail: load rich (%s)\n", error);
        g_failed = 1;
    }
    expect(rich_ok && ucad_drawing_model_count(&rich) == 10 && rich.skipped == 0, "rich file loads");
    int rich_unwritten = -1;
    int rich_saved = ucad_dxf_save(&rich, "/tmp/ucad-rich-out.dxf", &rich_unwritten, error, sizeof error);
    expect(rich_saved && rich_unwritten == 0, "rich file writes every entity");
    expect(ascii_dxf("/tmp/ucad-rich-out.dxf"), "the rich file is ASCII DXF");
    UcadDrawing rich2;
    ucad_drawing_init(&rich2);
    expect(ucad_dxf_load(&rich2, "/tmp/ucad-rich-out.dxf", error, sizeof error), "reload the rich file");
    expect(rich2.insunits == 4 && near(rich2.ltscale, 2.5) && rich2.lwdisplay == 1 && rich2.pdmode == 35 &&
               near(rich2.pdsize, 0.5) && near(rich2.dimtxt, 1.0) && near(rich2.dimscale, 1.0),
           "header variables survive");
    int rich_walls = -1;
    for (int i = 0; i < rich2.layer_count; i++) {
        if (strcmp(rich2.layers[i].name, "WALLS") == 0) {
            rich_walls = i;
        }
    }
    expect(rich_walls >= 0 && rich2.layers[rich_walls].color == 1 &&
               strcmp(rich2.layers[rich_walls].ltype_name, "DASH") == 0,
           "the layer survives");
    int dash = -1;
    for (int i = 0; i < rich2.ltype_count; i++) {
        if (strcmp(rich2.ltypes[i].name, "DASH") == 0) {
            dash = i;
        }
    }
    expect(dash >= 0 && rich2.ltypes[dash].ndash == 2 && rich2.scalars &&
               near(rich2.scalars[rich2.ltypes[dash].dash0], 0.5) &&
               near(rich2.scalars[rich2.ltypes[dash].dash0 + 1], -0.25),
           "linetype dashes survive");
    expect(rich2.style_count == 1 && near(rich2.styles[0].width, 2.0) && strcmp(rich2.styles[0].name, "WIDE") == 0,
           "the text style survives");
    const UcadEntity *circle = nth_kind(&rich2, UCAD_ENT_CIRCLE, 0);
    const UcadEntity *note = nth_kind(&rich2, UCAD_ENT_TEXT, 0);
    const UcadEntity *saved_arc = nth_kind(&rich2, UCAD_ENT_ARC, 0);
    const UcadEntity *insert = nth_kind(&rich2, UCAD_ENT_INSERT, 0);
    const UcadEntity *saved_attrib = nth_kind(&rich2, UCAD_ENT_TEXT, 1);
    const UcadEntity *mline_ent = nth_kind(&rich2, UCAD_ENT_MLINE, 0);
    const UcadEntity *saved_bulge = nth_kind(&rich2, UCAD_ENT_POLY, 0);
    const UcadEntity *fit = nth_kind(&rich2, UCAD_ENT_SPLINE, 0);
    expect(circle && near(circle->x, 5.0) && near(circle->y, 5.0) && near(circle->u0, 2.0), "the circle survives");
    expect(note && note->text0 >= 0 && strcmp(rich2.strings + note->text0, "Hi") == 0 && note->style >= 0,
           "the text survives");
    expect(saved_arc && near(saved_arc->u0, 3.0) && near(saved_arc->u1, 0.0) && near(saved_arc->u2, 90.0) &&
               near(saved_arc->nx, 0.0) && near(saved_arc->ny, 0.0) && near(saved_arc->nz, -1.0) &&
               near(saved_arc->x, 0.0) && near(saved_arc->y, 0.0),
           "the extruded arc keeps its object coordinates");
    expect(insert && near(insert->x, 100.0) && near(insert->y, 50.0) && insert->block >= 0, "the insert survives");
    int box = -1;
    if (rich2.blocks) {
        for (int i = 0; i < rich2.block_count; i++) {
            if (strcmp(rich2.blocks[i].name, "BOX") == 0) {
                box = i;
            }
        }
    }
    expect(box >= 0 && rich2.blocks[box].nent == 1, "the block survives");
    if (box >= 0 && rich2.entities && rich2.blocks[box].nent == 1) {
        const UcadEntity *member = &rich2.entities[rich2.blocks[box].ent0];
        expect(member->kind == UCAD_ENT_LINE && near(member->x2, 2.0) && near(member->y, 0.0),
               "the block line survives");
    }
    expect(saved_attrib && (saved_attrib->flags & UCAD_TEXT_ATTRIB) && saved_attrib->text0 >= 0 &&
               strcmp(rich2.strings + saved_attrib->text0, "Hello") == 0 && near(saved_attrib->x, 12.0) &&
               near(saved_attrib->y, 21.0),
           "the attribute survives");
    expect(mline_ent && near(mline_ent->u0, 2.0) && mline_ent->extra1 == 1 && rich2.mstyle_count == 1 &&
               rich2.mstyles[0].nelem == 2 && near(rich2.melems[rich2.mstyles[0].elem0].offset, 1.25) &&
               near(rich2.melems[rich2.mstyles[0].elem0 + 1].offset, -0.25),
           "mline offsets survive");
    expect(saved_bulge && saved_bulge->nvert == 2 && rich2.verts &&
               near(rich2.verts[saved_bulge->vert0].bulge, 1.0) &&
               near(rich2.verts[saved_bulge->vert0 + 1].x, 10.0),
           "a polyline bulge survives");
    expect(fit && fit->nvert == 2 && fit->extra1 == 0 && rich2.verts && near(rich2.verts[fit->vert0].x, 0.0) &&
               near(rich2.verts[fit->vert0 + 1].x, 10.0) && near(rich2.verts[fit->vert0 + 1].y, 4.0),
           "spline fit points survive");
    int patterned = 0;
    int solid = 0;
    for (int i = 0; i < rich2.ent_count; i++) {
        const UcadEntity *entity = &rich2.entities[i];
        if (entity->kind != UCAD_ENT_HATCH || entity->block_owned) {
            continue;
        }
        if (entity->flags & UCAD_HATCH_SOLID) {
            solid = 1;
        } else if (entity->extra1 >= 1 && rich2.patterns && near(rich2.patterns[entity->extra0].oy, 2.0) &&
                   near(rich2.patterns[entity->extra0].angle, 0.0)) {
            patterned = entity->extra1 == 1;
        }
    }
    expect(patterned && solid && rich2.pattern_count == 1, "stored hatch lines are not expanded again");
    expect(ucad_drawing_bounds(&rich2, &minx, &miny, &maxx, &maxy) && minx < -2.5,
           "the extruded arc mirrors on reload");
    memset(&hatch_frame, 0, sizeof hatch_frame);
    ucad_drawing_draw(&hatch_frame, &draw_view, draw_vp, &rich2);
    expect(hatch_frame.tri_count > 0, "the solid hatch is filled after a reload");
    ucad_frame_free(&hatch_frame);
    UcadShell snap_shell;
    ucad_shell_init(&snap_shell);
    snap_shell.osnap_on = 1;
    snap_shell.osnap_modes = UCAD_OSNAP_NOD;
    expect_snap(&rich2, &snap_shell, 12.2, 21.1, 0, 0.0, 0.0, 1, UCAD_OSNAP_NOD, 0, 12.0, 21.0,
                "an attribute node survives a reload");
    snap_shell.osnap_modes = UCAD_OSNAP_END;
    expect_snap(&rich2, &snap_shell, 100.2, 50.1, 0, 0.0, 0.0, 1, UCAD_OSNAP_END, 0, 100.0, 50.0,
                "an inserted block endpoint survives");
    expect_snap(&rich2, &snap_shell, 101.8, 50.1, 0, 0.0, 0.0, 1, UCAD_OSNAP_END, 0, 102.0, 50.0,
                "the far end of an inserted block survives");
    ucad_drawing_free(&rich);
    ucad_drawing_free(&rich2);

    UcadDrawing wiped;
    memset(&wiped, 0, sizeof wiped);
    expect(round_trip("/tmp/ucad-wipeout.dxf", "/tmp/ucad-wipe-out.dxf", &wiped, error, sizeof error),
           "wipeout round trip");
    expect(ucad_drawing_model_count(&wiped) == 3 && ucad_drawing_bounds(&wiped, &minx, &miny, &maxx, &maxy) &&
               near(minx, -1.0) && near(miny, -1.0) && near(maxx, 11.0) && near(maxy, 5.0),
           "a wipeout polygon survives");
    ucad_drawing_free(&wiped);

    UcadDrawing ansi_back;
    memset(&ansi_back, 0, sizeof ansi_back);
    expect(round_trip("/tmp/ucad-ansi.dxf", "/tmp/ucad-ansi-out.dxf", &ansi_back, error, sizeof error),
           "ANSI31 round trip");
    memset(&hatch_frame, 0, sizeof hatch_frame);
    ucad_drawing_draw(&hatch_frame, &draw_view, draw_vp, &ansi_back);
    int diag_back = 0;
    for (int i = 0; i < hatch_frame.line_count; i++) {
        float dx = fabsf(hatch_frame.lines[i].x1 - hatch_frame.lines[i].x0);
        float dy = fabsf(hatch_frame.lines[i].y1 - hatch_frame.lines[i].y0);
        float gap = dx > dy ? dx - dy : dy - dx;
        if (dx > 5.0f && dy > 5.0f && gap < 1.0f) {
            diag_back = 1;
        }
    }
    expect(ucad_drawing_model_count(&ansi_back) == 1 && hatch_frame.line_count >= 4 && hatch_frame.tri_count == 0 &&
               diag_back,
           "ANSI31 still draws after a reload");
    ucad_frame_free(&hatch_frame);
    ucad_drawing_free(&ansi_back);

    UcadDrawing spline_back;
    memset(&spline_back, 0, sizeof spline_back);
    expect(round_trip("/tmp/ucad-spline.dxf", "/tmp/ucad-spline-out.dxf", &spline_back, error, sizeof error),
           "spline-fit polyline round trip");
    expect(ucad_drawing_bounds(&spline_back, &minx, &miny, &maxx, &maxy) && maxx > 8.9 && maxx < 9.1 && maxy > 8.9 &&
               maxy < 9.1 && minx > -0.05 && miny > -0.05,
           "a spline frame stays out of the extents after a reload");
    ucad_drawing_free(&spline_back);

    UcadDrawing mline_back;
    memset(&mline_back, 0, sizeof mline_back);
    expect(round_trip("/tmp/ucad-mline.dxf", "/tmp/ucad-mline-out.dxf", &mline_back, error, sizeof error),
           "mline round trip");
    expect(mline_back.mstyle_count == 1 && mline_back.mstyles && mline_back.mstyles[0].nelem == 2 && mline_back.melems &&
               near(mline_back.melems[mline_back.mstyles[0].elem0].offset, 0.5) &&
               near(mline_back.melems[mline_back.mstyles[0].elem0 + 1].offset, -0.5),
           "mline style offsets survive");
    memset(&hatch_frame, 0, sizeof hatch_frame);
    ucad_drawing_draw(&hatch_frame, &draw_view, draw_vp, &mline_back);
    int hi_back = 0;
    int lo_back = 0;
    for (int i = 0; i < hatch_frame.line_count; i++) {
        const UcadLine *seg = &hatch_frame.lines[i];
        float mid_y = (seg->y0 + seg->y1) * 0.5f;
        float len = hypotf(seg->x1 - seg->x0, seg->y1 - seg->y0);
        if (len < 80.0f) {
            continue;
        }
        if (fabsf(mid_y - 50.0f) < 2.0f) {
            hi_back++;
        } else if (fabsf(mid_y - 250.0f) < 2.0f) {
            lo_back++;
        }
    }
    expect(hi_back >= 1 && lo_back >= 1 && hatch_frame.tri_count == 0, "an mline still draws both offsets");
    ucad_frame_free(&hatch_frame);
    ucad_drawing_free(&mline_back);

    UcadDrawing lead_back;
    memset(&lead_back, 0, sizeof lead_back);
    expect(round_trip("/tmp/ucad-mleader.dxf", "/tmp/ucad-mlead-out.dxf", &lead_back, error, sizeof error),
           "multileader round trip");
    expect(ucad_drawing_bounds(&lead_back, &minx, &miny, &maxx, &maxy) && minx <= 0.05 && miny <= 0.05 && maxx >= 5.9 &&
               maxy >= 0.95,
           "a multileader keeps its leader and text");
    memset(&hatch_frame, 0, sizeof hatch_frame);
    ucad_drawing_draw(&hatch_frame, &draw_view, draw_vp, &lead_back);
    expect(hatch_frame.line_count >= 1 && hatch_frame.glyph_count > 0, "a multileader still draws");
    ucad_frame_free(&hatch_frame);
    ucad_drawing_free(&lead_back);

    UcadDrawing tol_back;
    memset(&tol_back, 0, sizeof tol_back);
    expect(round_trip("/tmp/ucad-tol.dxf", "/tmp/ucad-tol-out.dxf", &tol_back, error, sizeof error),
           "tolerance round trip");
    expect(tol_back.ent_count >= 1 && tol_back.entities && tol_back.entities[0].text0 >= 0 && tol_back.strings &&
               strstr(tol_back.strings + tol_back.entities[0].text0, "POS") != NULL &&
               strstr(tol_back.strings + tol_back.entities[0].text0, "0.1") != NULL,
           "tolerance text stays plain");
    expect(ucad_drawing_bounds(&tol_back, &minx, &miny, &maxx, &maxy) && minx <= 1.05 && maxx >= 1.0 && miny <= 2.05 &&
               maxy >= 2.0,
           "tolerance insertion survives");
    ucad_drawing_free(&tol_back);

    ucad_drawing_free(&drawing);
    remove(sample_path);
    remove("/tmp/ucad-modelspace.dxf");
    remove("/tmp/ucad-paper.dxf");
    remove("/tmp/ucad-bulge.dxf");
    remove("/tmp/ucad-arc.dxf");
    remove("/tmp/ucad-ellipse.dxf");
    remove("/tmp/ucad-rot.dxf");
    remove("/tmp/ucad-mtext.dxf");
    remove("/tmp/ucad-bom.dxf");
    remove("/tmp/ucad-not-dxf.txt");
    remove("/tmp/ucad-binary.dxf");
    remove("/tmp/ucad sample.dxf");
    remove("/tmp/ucad-ocs.dxf");
    remove("/tmp/ucad-rot90.dxf");
    remove("/tmp/ucad-align.dxf");
    remove("/tmp/ucad-ucode.dxf");
    remove("/tmp/ucad-spline.dxf");
    remove("/tmp/ucad-pdmode.dxf");
    remove("/tmp/ucad-pdsize.dxf");
    remove("/tmp/ucad-pdneg.dxf");
    remove("/tmp/ucad-spline3.dxf");
    remove("/tmp/ucad-hatch.dxf");
    remove("/tmp/ucad-hole.dxf");
    remove("/tmp/ucad-pat.dxf");
    remove("/tmp/ucad-dim.dxf");
    remove("/tmp/ucad-attrib.dxf");
    remove("/tmp/ucad-leader.dxf");
    remove("/tmp/ucad-wide.dxf");
    remove("/tmp/ucad-xline.dxf");
    remove("/tmp/ucad-ray.dxf");
    remove("/tmp/ucad-solid.dxf");
    remove("/tmp/ucad-trace.dxf");
    remove("/tmp/ucad-tri.dxf");
    remove("/tmp/ucad-hidden.dxf");
    remove("/tmp/ucad-lw0.dxf");
    remove("/tmp/ucad-lw1.dxf");
    remove("/tmp/ucad-style.dxf");
    remove("/tmp/ucad-wipeout.dxf");
    remove("/tmp/ucad-mline.dxf");
    remove("/tmp/ucad-ansi.dxf");
    remove("/tmp/ucad-nope.dxf");
    remove("/tmp/ucad-mleader.dxf");
    remove("/tmp/ucad-tol.dxf");
    remove("/tmp/ucad-round.dxf");
    remove("/tmp/ucad round out.dxf");
    remove("/tmp/ucad-noext");
    remove("/tmp/ucad-noext.dxf");
    remove("/tmp/ucad-rich.dxf");
    remove("/tmp/ucad-rich-out.dxf");
    remove("/tmp/ucad-wipe-out.dxf");
    remove("/tmp/ucad-ansi-out.dxf");
    remove("/tmp/ucad-spline-out.dxf");
    remove("/tmp/ucad-mline-out.dxf");
    remove("/tmp/ucad-mlead-out.dxf");
    remove("/tmp/ucad-tol-out.dxf");
}

static void submit_text(UcadShell *shell, UcadView *view, UcadTuning *tune, UcadDrawing *drawing,
                        const char *text)
{
    snprintf(shell->command, sizeof shell->command, "%s", text);
    ucad_shell_submit(shell, view, tune, 2.0f, drawing, 800.0f, 600.0f);
}

static void test_draw(void)
{
    UcadTuning tune;
    ucad_tuning_default(&tune);
    tune.smooth_tau_sec = 0.0;
    UcadView view;
    ucad_view_init(&view, 16.0);
    UcadShell shell;
    ucad_shell_init(&shell);
    UcadDrawing drawing;
    ucad_drawing_init(&drawing);

    submit_text(&shell, &view, &tune, NULL, "line 0,0 10,0");
    expect(strcmp(shell.status, "No drawing") == 0, "line with a null drawing");
    expect(shell.draw_mode == UCAD_DRAW_NONE, "a null drawing does not start line");

    submit_text(&shell, &view, &tune, &drawing, "line");
    expect(shell.command_open, "line keeps the command line open");
    expect(strcmp(shell.status, "Specify first point:") == 0, "line asks for the first point");
    submit_text(&shell, &view, &tune, &drawing, "");
    expect(shell.draw_mode == UCAD_DRAW_NONE, "enter with no previous point ends line");
    expect(strcmp(shell.status, "Ready") == 0, "an empty first line ends quietly");

    submit_text(&shell, &view, &tune, &drawing, "line 0,0 @10,0 @0,5");
    expect(shell.draw_mode == UCAD_DRAW_LINE, "a point list stays in the line command");
    expect(ucad_drawing_model_count(&drawing) == 2, "two segments from a relative chain");
    expect(drawing.entities[0].kind == UCAD_ENT_LINE, "first entity is a line");
    expect(drawing.entities[0].color == 256 && drawing.entities[0].layer == 0, "line is bylayer on layer 0");
    expect(near(drawing.entities[0].x, 0.0) && near(drawing.entities[0].y, 0.0), "segment starts at 0,0");
    expect(near(drawing.entities[0].x2, 10.0) && near(drawing.entities[0].y2, 0.0), "relative x step");
    expect(near(drawing.entities[1].x, 10.0) && near(drawing.entities[1].y, 0.0), "second segment starts at the last point");
    expect(near(drawing.entities[1].x2, 10.0) && near(drawing.entities[1].y2, 5.0), "relative y step");
    expect(strcmp(shell.status, "Specify next point or [Close/Undo]:") == 0, "close is offered after two segments");

    submit_text(&shell, &view, &tune, &drawing, "u 0,5");
    expect(ucad_drawing_model_count(&drawing) == 2, "undo replaces the last segment");
    expect(near(drawing.entities[1].x2, 0.0) && near(drawing.entities[1].y2, 5.0), "the replacement ends at 0,5");
    submit_text(&shell, &view, &tune, &drawing, "c");
    expect(shell.draw_mode == UCAD_DRAW_NONE, "close ends the line command");
    expect(strcmp(shell.status, "Line") == 0, "close reports Line");
    expect(ucad_drawing_model_count(&drawing) == 3, "close adds the segment back to the start");
    expect(near(drawing.entities[2].x, 0.0) && near(drawing.entities[2].y, 5.0), "close starts at the last point");
    expect(near(drawing.entities[2].x2, 0.0) && near(drawing.entities[2].y2, 0.0), "close ends at the first point");

    submit_text(&shell, &view, &tune, &drawing, "line");
    submit_text(&shell, &view, &tune, &drawing, "");
    expect(shell.draw_points == 1 && near(shell.draw_x, 0.0) && near(shell.draw_y, 0.0),
           "a blank first prompt resumes the last point");
    submit_text(&shell, &view, &tune, &drawing, "10<90");
    expect(shell.draw_points == 2, "absolute polar is a second point");
    expect(near(drawing.entities[3].x2, 0.0) && near(drawing.entities[3].y2, 10.0), "10<90 is straight up from the origin");
    ucad_shell_text(&shell, '5');
    ucad_shell_text(&shell, ',');
    ucad_shell_text(&shell, '5');
    expect(ucad_shell_key(&shell, UCAD_KEY_SPACE, 1) == UCAD_SHELL_SUBMIT, "space submits a draw point");
    ucad_shell_submit(&shell, &view, &tune, 2.0f, &drawing, 800.0f, 600.0f);
    expect(near(drawing.entities[4].x, 0.0) && near(drawing.entities[4].y, 10.0), "space accepts the typed point");
    expect(near(drawing.entities[4].x2, 5.0) && near(drawing.entities[4].y2, 5.0), "the typed point is 5,5");
    expect(ucad_shell_key(&shell, UCAD_KEY_ESCAPE, 1) == UCAD_SHELL_HANDLED, "escape cancels the draw command");
    expect(strcmp(shell.status, "*Cancel*") == 0, "escape reports *Cancel*");
    expect(shell.draw_mode == UCAD_DRAW_NONE && !shell.command_open, "escape closes the command");
    expect(ucad_drawing_model_count(&drawing) == 5, "escape keeps segments already placed");

    submit_text(&shell, &view, &tune, &drawing, "line 0,0 10,0 c");
    expect(strcmp(shell.status, "Point or option keyword required.") == 0, "close needs two segments");
    expect(ucad_drawing_model_count(&drawing) == 6, "the early close keeps the one segment");
    submit_text(&shell, &view, &tune, &drawing, "nope");
    expect(strcmp(shell.status, "Point or option keyword required.") == 0, "a bad point stays in the command");
    submit_text(&shell, &view, &tune, &drawing, "u");
    submit_text(&shell, &view, &tune, &drawing, "u");
    expect(shell.draw_points == 0, "undo can remove the first point");
    expect(shell.have_last && near(shell.last_x, 5.0) && near(shell.last_y, 5.0),
           "undo of the first point restores the previous last point");
    submit_text(&shell, &view, &tune, &drawing, "u");
    expect(strcmp(shell.status, "Nothing to undo.") == 0, "undo with no point reports that");
    submit_text(&shell, &view, &tune, &drawing, "");
    expect(shell.draw_points == 1 && near(shell.draw_x, 5.0), "a blank first prompt resumes the restored point");
    submit_text(&shell, &view, &tune, &drawing, "");
    expect(strcmp(shell.status, "Ready") == 0, "a lone resumed point ends with no segment");

    ucad_shell_init(&shell);
    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    submit_text(&shell, &view, &tune, &drawing, "line @1,0");
    expect(strcmp(shell.status, "No previous point.") == 0, "relative point needs a previous point");
    expect(ucad_drawing_model_count(&drawing) == 0, "a rejected point adds nothing");
    submit_text(&shell, &view, &tune, &drawing, "");

    submit_text(&shell, &view, &tune, &drawing, "rect");
    expect(strcmp(shell.status, "Specify first corner point:") == 0, "rect asks for the first corner");
    ucad_shell_pick(&shell, &drawing, 0.0, 0.0, 0.0);
    expect(shell.draw_points == 1, "a click enters the first corner");
    expect(strcmp(shell.status, "Specify other corner point:") == 0, "rect asks for the other corner");
    ucad_shell_pick(&shell, &drawing, 10.0, 4.0, 0.0);
    expect(shell.draw_mode == UCAD_DRAW_NONE, "the second corner ends rect");
    expect(strcmp(shell.status, "Rectangle") == 0, "rect reports Rectangle");
    expect(drawing.entities[0].kind == UCAD_ENT_POLY && (drawing.entities[0].flags & UCAD_POLY_CLOSED) &&
               drawing.entities[0].nvert == 4,
           "rect is a closed four-vertex polyline");
    UcadVertex *verts = drawing.verts + drawing.entities[0].vert0;
    expect(near(verts[0].x, 0.0) && near(verts[0].y, 0.0), "rect first corner");
    expect(near(verts[1].x, 10.0) && near(verts[1].y, 0.0), "rect corner along x");
    expect(near(verts[2].x, 10.0) && near(verts[2].y, 4.0), "rect opposite corner");
    expect(near(verts[3].x, 0.0) && near(verts[3].y, 4.0), "rect corner along y");
    double minx = 0.0;
    double miny = 0.0;
    double maxx = 0.0;
    double maxy = 0.0;
    expect(ucad_drawing_bounds(&drawing, &minx, &miny, &maxx, &maxy), "rect has bounds");
    expect(near(minx, 0.0) && near(miny, 0.0) && near(maxx, 10.0) && near(maxy, 4.0), "rect bounds");

    submit_text(&shell, &view, &tune, &drawing, "rectangle 1,2,0 @3,4");
    expect(strcmp(shell.status, "Rectangle") == 0, "rectangle is an alias and ignores z");
    expect(ucad_drawing_model_count(&drawing) == 2, "rectangle adds one polyline");
    expect(near(drawing.verts[drawing.entities[1].vert0 + 2].x, 4.0) &&
               near(drawing.verts[drawing.entities[1].vert0 + 2].y, 6.0),
           "rectangle opposite corner follows the relative point");

    ucad_shell_init(&shell);
    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    submit_text(&shell, &view, &tune, &drawing, "line 100,0 110,10");
    submit_text(&shell, &view, &tune, &drawing, "");
    expect(strcmp(shell.status, "Line") == 0, "blank entry after segments reports Line");
    submit_text(&shell, &view, &tune, &drawing, "zoom extents");
    ucad_view_smooth(&view, 1.0, &tune);
    expect(near(view.center_x, 105.0) && near(view.center_y, 5.0), "zoom extents frames the new line");

    UcadLayout layout;
    ucad_layout_build(&layout, 800.0f, 600.0f, 1.0f, 0, 0.0f);
    UcadFrame frame;
    memset(&frame, 0, sizeof frame);
    UcadJobs *jobs = ucad_jobs_create(0);
    expect(jobs != NULL, "draw preview job pool");
    if (jobs) {
        ucad_view_init(&view, 8.0);
        view.center_x = 2.0;
        view.center_y = 1.5;
        view.target_center_x = 2.0;
        view.target_center_y = 1.5;
        ucad_shell_init(&shell);
        ucad_scene_build(&frame, jobs, &view, &layout, &shell, &tune, 5.0, 0.0, 1, 60.0, "test", &drawing);
        int base_lines = frame.line_count;
        shell.draw_mode = UCAD_DRAW_LINE;
        shell.draw_points = 1;
        shell.draw_x = 0.0;
        shell.draw_y = 0.0;
        ucad_frame_reset(&frame);
        ucad_scene_build(&frame, jobs, &view, &layout, &shell, &tune, 5.0, 0.0, 1, 60.0, "test", &drawing);
        expect(frame.line_count == base_lines + 1, "line rubber-band adds one segment");
        shell.draw_mode = UCAD_DRAW_RECT;
        shell.draw_x0 = 0.0;
        shell.draw_y0 = 0.0;
        ucad_frame_reset(&frame);
        ucad_scene_build(&frame, jobs, &view, &layout, &shell, &tune, 4.0, 3.0, 1, 60.0, "test", &drawing);
        expect(frame.line_count == base_lines + 4, "rect rubber-band adds four sides");
        ucad_frame_free(&frame);
        ucad_jobs_destroy(jobs);
    }
    ucad_drawing_free(&drawing);
}

static void expect_snap(const UcadDrawing *drawing, const UcadShell *shell, double x, double y,
                        int have_from, double from_x, double from_y, int use, int marker, int grid,
                        double sx, double sy, const char *message)
{
    UcadSnap snap;
    ucad_snap_resolve(drawing, shell, 10.0, from_x, from_y, have_from, x, y, &snap);
    expect(snap.use == use && snap.marker == marker && snap.grid == grid && near(snap.x, sx) &&
               near(snap.y, sy),
           message);
}

static UcadEntity *add_kind(UcadDrawing *drawing, int kind)
{
    if (!ucad_drawing_add_line(drawing, 0.0, 0.0, 0.0, 0.0)) {
        return NULL;
    }
    UcadEntity *entity = &drawing->entities[drawing->ent_count - 1];
    entity->kind = kind;
    return entity;
}

static void screen_point(const UcadView *view, UcadViewport viewport, double x, double y, float *sx,
                         float *sy)
{
    double px = 0.0;
    double py = 0.0;
    ucad_view_world_to_screen(view, viewport, x, y, &px, &py);
    *sx = floorf((float)px) + 0.5f;
    *sy = floorf((float)py) + 0.5f;
}

static int has_segment(const UcadFrame *frame, float x0, float y0, float x1, float y1)
{
    for (int i = 0; i < frame->line_count; i++) {
        const UcadLine *line = &frame->lines[i];
        int forward = line->x0 == x0 && line->y0 == y0 && line->x1 == x1 && line->y1 == y1;
        int backward = line->x0 == x1 && line->y0 == y1 && line->x1 == x0 && line->y1 == y0;
        if (forward || backward) {
            return 1;
        }
    }
    return 0;
}

static int count_marker(const UcadFrame *frame)
{
    UcadColor color;
    color.r = ucad_srgb_to_linear(240.0f / 255.0f);
    color.g = ucad_srgb_to_linear(224.0f / 255.0f);
    color.b = ucad_srgb_to_linear(64.0f / 255.0f);
    color.a = 1.0f;
    int count = 0;
    for (int i = 0; i < frame->line_count; i++) {
        UcadColor sample = frame->lines[i].color;
        if (sample.r == color.r && sample.g == color.g && sample.b == color.b && sample.a == color.a) {
            count++;
        }
    }
    return count;
}

static void test_snap(void)
{
    UcadTuning tune;
    ucad_tuning_default(&tune);
    tune.smooth_tau_sec = 0.0;
    UcadView view;
    ucad_view_init(&view, 16.0);
    UcadShell shell;
    ucad_shell_init(&shell);
    UcadDrawing drawing;
    ucad_drawing_init(&drawing);

    submit_text(&shell, &view, &tune, &drawing, "snap");
    expect(strcmp(shell.status, "Snap off") == 0, "snap starts off");
    submit_text(&shell, &view, &tune, &drawing, "snap 0.5");
    expect(strcmp(shell.status, "Snap 0.5") == 0 && shell.grid_on && near(shell.grid_spacing, 0.5),
           "snap spacing turns the grid on");
    submit_text(&shell, &view, &tune, &drawing, "snap off");
    expect(strcmp(shell.status, "Snap off") == 0 && !shell.grid_on && near(shell.grid_spacing, 0.5),
           "snap off keeps the spacing");
    submit_text(&shell, &view, &tune, &drawing, "snap on");
    expect(strcmp(shell.status, "Snap 0.5") == 0 && shell.grid_on, "snap on restores the spacing");
    submit_text(&shell, &view, &tune, &drawing, "snap 0");
    expect(strcmp(shell.status, "Snap spacing must be positive") == 0 && near(shell.grid_spacing, 0.5),
           "a bad spacing leaves the grid");
    submit_text(&shell, &view, &tune, &drawing, "snap 1 extra");
    expect(strcmp(shell.status, "Unknown command: snap") == 0, "extra snap arguments stay unknown");

    submit_text(&shell, &view, &tune, &drawing, "osnap");
    expect(strcmp(shell.status, "Osnap end,mid,cen") == 0, "osnap reports the default modes");
    submit_text(&shell, &view, &tune, &drawing, "osnap off");
    expect(strcmp(shell.status, "Osnap off") == 0 && !shell.osnap_on, "osnap off");
    expect((shell.osnap_modes & (UCAD_OSNAP_END | UCAD_OSNAP_MID | UCAD_OSNAP_CEN)) ==
               (UCAD_OSNAP_END | UCAD_OSNAP_MID | UCAD_OSNAP_CEN),
           "osnap off remembers the modes");
    submit_text(&shell, &view, &tune, &drawing, "osnap foo");
    expect(strcmp(shell.status, "Unknown osnap mode: foo") == 0 && !shell.osnap_on, "an unknown mode is rejected");
    submit_text(&shell, &view, &tune, &drawing, "osnap on");
    expect(strcmp(shell.status, "Osnap end,mid,cen") == 0 && shell.osnap_on, "osnap on restores the modes");
    submit_text(&shell, &view, &tune, &drawing, "osnap end,mid");
    expect(strcmp(shell.status, "Osnap end,mid") == 0 && shell.osnap_modes == (UCAD_OSNAP_END | UCAD_OSNAP_MID),
           "osnap replaces the mode set");
    submit_text(&shell, &view, &tune, &drawing, "osnap end,off");
    expect(strcmp(shell.status, "Osnap off") == 0 && !shell.osnap_on && shell.osnap_modes == UCAD_OSNAP_END,
           "osnap off keeps the new mask");
    submit_text(&shell, &view, &tune, &drawing, "osnap on");
    expect(strcmp(shell.status, "Osnap end") == 0, "osnap on uses the remembered mask");
    submit_text(&shell, &view, &tune, &drawing, "osnap end mid cen");
    expect(strcmp(shell.status, "Osnap end,mid,cen") == 0, "osnap accepts separated mode names");

    shell.grid_on = 1;
    shell.grid_spacing = 1.0;
    submit_text(&shell, &view, &tune, &drawing, "line");
    submit_text(&shell, &view, &tune, &drawing, "end");
    expect(strcmp(shell.status, "Endpoint of") == 0 && shell.osnap_override == UCAD_OSNAP_END,
           "end is a one-shot override");
    submit_text(&shell, &view, &tune, &drawing, "1.2,3.4");
    expect(shell.osnap_override == 0 && shell.draw_points == 1 && near(shell.draw_x, 1.2) &&
               near(shell.draw_y, 3.4),
           "a typed point stays exact and clears the override");
    submit_text(&shell, &view, &tune, &drawing, "2,2");
    expect(ucad_drawing_model_count(&drawing) == 1, "the typed segment is stored");
    expect(near(drawing.entities[0].x, 1.2) && near(drawing.entities[0].y, 3.4) &&
               near(drawing.entities[0].x2, 2.0) && near(drawing.entities[0].y2, 2.0),
           "grid snap does not move a typed point");
    submit_text(&shell, &view, &tune, &drawing, "");

    ucad_shell_init(&shell);
    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    submit_text(&shell, &view, &tune, &drawing, "line 0,0");
    submit_text(&shell, &view, &tune, &drawing, "c");
    expect(strcmp(shell.status, "Point or option keyword required.") == 0 && shell.osnap_override == 0,
           "c still closes a line");
    submit_text(&shell, &view, &tune, &drawing, "cen");
    expect(strcmp(shell.status, "Center of") == 0 && shell.osnap_override == UCAD_OSNAP_CEN,
           "cen is the center override");
    submit_text(&shell, &view, &tune, &drawing, "");

    ucad_shell_init(&shell);
    expect(ucad_drawing_add_line(&drawing, 0.0, 0.0, 10.0, 0.0), "snap line");
    expect_snap(&drawing, &shell, 0.4, 0.2, 0, 0.0, 0.0, 1, UCAD_OSNAP_END, 0, 0.0, 0.0,
                "endpoint inside the aperture");
    expect_snap(&drawing, &shell, 5.0, 0.4, 0, 0.0, 0.0, 1, UCAD_OSNAP_MID, 0, 5.0, 0.0, "midpoint");
    expect_snap(&drawing, &shell, 0.0, 1.5, 0, 0.0, 0.0, 1, 0, 0, 0.0, 1.5, "outside the aperture stays raw");
    shell.grid_on = 1;
    shell.grid_spacing = 1.0;
    expect_snap(&drawing, &shell, 0.4, 0.6, 0, 0.0, 0.0, 1, UCAD_OSNAP_END, 0, 0.0, 0.0,
                "object snap beats the grid");
    shell.osnap_on = 0;
    expect_snap(&drawing, &shell, 0.4, 0.2, 0, 0.0, 0.0, 1, 0, 1, 0.0, 0.0, "osnap off does not snap an endpoint");
    expect_snap(&drawing, &shell, 1.2, -0.2, 0, 0.0, 0.0, 1, 0, 1, 1.0, 0.0, "grid snap rounds to the spacing");
    expect_snap(&drawing, &shell, 1.5, 0.0, 0, 0.0, 0.0, 1, 0, 1, 2.0, 0.0, "grid snap rounds halves away from zero");
    expect_snap(&drawing, &shell, -1.5, 0.0, 0, 0.0, 0.0, 1, 0, 1, -2.0, 0.0, "grid snap rounds negative halves away from zero");
    shell.osnap_on = 1;
    shell.osnap_modes = UCAD_OSNAP_END | UCAD_OSNAP_MID | UCAD_OSNAP_CEN;
    shell.grid_on = 0;
    shell.osnap_modes = UCAD_OSNAP_END;
    expect_snap(&drawing, &shell, 5.0, 0.4, 0, 0.0, 0.0, 1, 0, 0, 5.0, 0.4, "endpoint mode misses a midpoint");
    shell.osnap_override = UCAD_OSNAP_MID;
    expect_snap(&drawing, &shell, 5.0, 0.4, 0, 0.0, 0.0, 1, UCAD_OSNAP_MID, 0, 5.0, 0.0, "a midpoint override hits");
    shell.osnap_override = UCAD_OSNAP_END;
    expect_snap(&drawing, &shell, 50.0, 50.0, 0, 0.0, 0.0, 0, 0, 0, 50.0, 50.0, "a missed override rejects the point");
    shell.osnap_override = UCAD_OSNAP_NONE;
    shell.grid_on = 1;
    expect_snap(&drawing, &shell, 0.2, 0.1, 0, 0.0, 0.0, 1, 0, 0, 0.2, 0.1, "none ignores object snap and the grid");
    shell.grid_on = 0;
    shell.osnap_override = 0;
    shell.osnap_modes = UCAD_OSNAP_PER;
    expect_snap(&drawing, &shell, 5.2, 0.3, 0, 5.0, 5.0, 1, 0, 0, 5.2, 0.3, "perpendicular needs a previous point");
    expect_snap(&drawing, &shell, 5.2, 0.3, 1, 5.0, 5.0, 1, UCAD_OSNAP_PER, 0, 5.0, 0.0, "perpendicular foot");
    shell.osnap_modes = UCAD_OSNAP_NEA;
    expect_snap(&drawing, &shell, 4.0, 0.5, 0, 0.0, 0.0, 1, UCAD_OSNAP_NEA, 0, 4.0, 0.0, "nearest on a line");

    shell.draw_mode = UCAD_DRAW_LINE;
    shell.draw_points = 1;
    shell.draw_x = 1.0;
    shell.draw_y = 1.0;
    shell.osnap_override = UCAD_OSNAP_END;
    shell.osnap_modes = UCAD_OSNAP_END;
    UcadSnap missed;
    ucad_snap_resolve(&drawing, &shell, 10.0, shell.draw_x, shell.draw_y, 1, 50.0, 50.0, &missed);
    expect(missed.use == 0 && shell.draw_points == 1, "a miss does not accept the point");
    ucad_shell_snap_miss(&shell);
    expect(strcmp(shell.status, "No endpoint found.") == 0 && shell.osnap_override == UCAD_OSNAP_END &&
               shell.draw_mode == UCAD_DRAW_LINE,
           "a miss keeps the override");
    shell.osnap_override = UCAD_OSNAP_END;
    UcadSnap hit;
    ucad_snap_resolve(&drawing, &shell, 10.0, 1.0, 1.0, 1, 0.2, 0.1, &hit);
    expect(hit.use == 1 && hit.marker == UCAD_OSNAP_END, "the endpoint is acquired");
    ucad_shell_pick(&shell, &drawing, hit.x, hit.y, 0.0);
    expect(shell.osnap_override == 0 && shell.draw_points == 2, "a snapped pick clears the override");
    expect(near(drawing.entities[drawing.ent_count - 1].x, 1.0) &&
               near(drawing.entities[drawing.ent_count - 1].y, 1.0) &&
               near(drawing.entities[drawing.ent_count - 1].x2, 0.0) &&
               near(drawing.entities[drawing.ent_count - 1].y2, 0.0),
           "the pick stores the snapped point");

    ucad_shell_init(&shell);
    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    UcadEntity *circle = add_kind(&drawing, UCAD_ENT_CIRCLE);
    expect(circle != NULL, "circle storage");
    if (circle) {
        circle->u0 = 5.0;
        shell.osnap_modes = UCAD_OSNAP_CEN;
        expect_snap(&drawing, &shell, 0.2, 0.1, 0, 0.0, 0.0, 1, UCAD_OSNAP_CEN, 0, 0.0, 0.0, "circle center");
        shell.osnap_modes = UCAD_OSNAP_QUA;
        expect_snap(&drawing, &shell, 5.2, 0.2, 0, 0.0, 0.0, 1, UCAD_OSNAP_QUA, 0, 5.0, 0.0, "circle quadrant");
        shell.osnap_modes = UCAD_OSNAP_PER;
        expect_snap(&drawing, &shell, 5.2, 0.2, 1, 10.0, 0.0, 1, UCAD_OSNAP_PER, 0, 5.0, 0.0, "circle perpendicular");
    }
    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    UcadEntity *arc = add_kind(&drawing, UCAD_ENT_ARC);
    expect(arc != NULL, "arc storage");
    if (arc) {
        arc->u0 = 10.0;
        arc->u1 = 0.0;
        arc->u2 = 90.0;
        shell.osnap_modes = UCAD_OSNAP_END;
        expect_snap(&drawing, &shell, 9.7, 0.2, 0, 0.0, 0.0, 1, UCAD_OSNAP_END, 0, 10.0, 0.0, "arc start");
        expect_snap(&drawing, &shell, 0.2, 9.7, 0, 0.0, 0.0, 1, UCAD_OSNAP_END, 0, 0.0, 10.0, "arc end");
    }

    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    expect(ucad_drawing_add_point(&drawing, 3.0, 4.0), "node point");
    shell.osnap_modes = UCAD_OSNAP_NOD;
    expect_snap(&drawing, &shell, 3.2, 4.1, 0, 0.0, 0.0, 1, UCAD_OSNAP_NOD, 0, 3.0, 4.0, "node");

    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    UcadEntity *ellipse = add_kind(&drawing, UCAD_ENT_ELLIPSE);
    expect(ellipse != NULL, "ellipse storage");
    if (ellipse) {
        ellipse->x2 = 4.0;
        ellipse->u0 = 0.5;
        shell.osnap_modes = UCAD_OSNAP_NEA;
        expect_snap(&drawing, &shell, 0.0, 2.2, 0, 0.0, 0.0, 1, UCAD_OSNAP_NEA, 0, 0.0, 2.0, "nearest on an ellipse");
    }

    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    expect(ucad_drawing_add_line(&drawing, 0.0, 0.0, 10.0, 0.0), "intersection base");
    expect(ucad_drawing_add_line(&drawing, 2.0, -1.0, 6.0, 3.0), "intersection cross");
    shell.osnap_modes = UCAD_OSNAP_INT;
    expect_snap(&drawing, &shell, 3.2, 0.2, 0, 0.0, 0.0, 1, UCAD_OSNAP_INT, 0, 3.0, 0.0, "intersection");

    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    expect(ucad_drawing_add_line(&drawing, 0.0, 0.0, 10.0, 0.0), "hidden line");
    expect(drawing.layer_cap >= 2, "layer storage");
    if (drawing.layer_cap >= 2) {
        memset(&drawing.layers[1], 0, sizeof drawing.layers[1]);
        drawing.layers[1].color = 7;
        drawing.layers[1].frozen = 1;
        drawing.layer_count = 2;
        drawing.entities[0].layer = 1;
        shell.osnap_modes = UCAD_OSNAP_END;
        expect_snap(&drawing, &shell, 0.2, 0.1, 0, 0.0, 0.0, 1, 0, 0, 0.2, 0.1, "a frozen layer is not a target");
        drawing.layers[1].frozen = 0;
        drawing.layers[1].off = 1;
        expect_snap(&drawing, &shell, 0.2, 0.1, 0, 0.0, 0.0, 1, 0, 0, 0.2, 0.1, "an off layer is not a target");
        drawing.layers[1].off = 0;
        expect_snap(&drawing, &shell, 0.2, 0.1, 0, 0.0, 0.0, 1, UCAD_OSNAP_END, 0, 0.0, 0.0,
                    "a visible layer is a target");
    }

    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    expect(ucad_drawing_add_line(&drawing, 0.0, 0.0, 2.0, 0.0), "block line");
    expect(ucad_drawing_add_line(&drawing, 100.0, 50.0, 100.0, 50.0), "insert placeholder");
    drawing.entities[0].block_owned = 1;
    UcadBlock *blocks = calloc(1, sizeof(UcadBlock));
    expect(blocks != NULL, "block storage");
    if (blocks) {
        blocks[0].ent0 = 0;
        blocks[0].nent = 1;
        drawing.blocks = blocks;
        drawing.block_count = 1;
        drawing.block_cap = 1;
        drawing.entities[1].kind = UCAD_ENT_INSERT;
        drawing.entities[1].block = 0;
        drawing.entities[1].u0 = 0.0;
        drawing.entities[1].u1 = 0.0;
        shell.osnap_modes = UCAD_OSNAP_END;
        expect_snap(&drawing, &shell, 100.2, 50.1, 0, 0.0, 0.0, 1, UCAD_OSNAP_END, 0, 100.0, 50.0,
                    "insert endpoint");
    }

    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    expect(ucad_drawing_add_line(&drawing, 0.0, 0.0, 0.0, 0.0), "bulge polyline");
    UcadVertex *verts = calloc(2, sizeof(UcadVertex));
    expect(verts != NULL, "bulge vertices");
    if (verts) {
        verts[0].bulge = 1.0;
        verts[1].x = 10.0;
        drawing.verts = verts;
        drawing.vert_count = 2;
        drawing.vert_cap = 2;
        drawing.entities[0].kind = UCAD_ENT_POLY;
        drawing.entities[0].vert0 = 0;
        drawing.entities[0].nvert = 2;
        shell.osnap_modes = UCAD_OSNAP_MID | UCAD_OSNAP_CEN;
        expect_snap(&drawing, &shell, 5.0, 4.7, 0, 0.0, 0.0, 1, UCAD_OSNAP_MID, 0, 5.0, 5.0, "bulge midpoint");
        expect_snap(&drawing, &shell, 5.0, 0.2, 0, 0.0, 0.0, 1, UCAD_OSNAP_CEN, 0, 5.0, 0.0, "bulge center");
    }

    UcadLayout layout;
    ucad_layout_build(&layout, 800.0f, 600.0f, 1.0f, 0, 0.0f);
    UcadFrame frame;
    memset(&frame, 0, sizeof frame);
    UcadJobs *jobs = ucad_jobs_create(0);
    expect(jobs != NULL, "snap preview job pool");
    if (jobs) {
        ucad_view_init(&view, 8.0);
        view.center_x = 2.0;
        view.center_y = 1.5;
        view.target_center_x = 2.0;
        view.target_center_y = 1.5;
        ucad_shell_init(&shell);
        ucad_drawing_free(&drawing);
        ucad_drawing_init(&drawing);
        ucad_scene_build(&frame, jobs, &view, &layout, &shell, &tune, 1.2, -0.2, 1, 60.0, "test", &drawing);
        int base_lines = frame.line_count;
        shell.osnap_on = 0;
        shell.grid_on = 1;
        shell.grid_spacing = 1.0;
        shell.draw_mode = UCAD_DRAW_LINE;
        shell.draw_points = 0;
        ucad_frame_reset(&frame);
        ucad_scene_build(&frame, jobs, &view, &layout, &shell, &tune, 1.2, -0.2, 1, 60.0, "test", &drawing);
        /* The status triangle is three yellow lines in both builds. Osnap off
           adds two gray strokes, and the grid plus is two more yellow lines. */
        expect(frame.line_count == base_lines + 4 && count_marker(&frame) == 5,
               "grid snap marks the first point");

        expect(ucad_drawing_add_line(&drawing, 0.0, 0.0, 10.0, 0.0), "marker line");
        shell.osnap_on = 1;
        shell.osnap_modes = UCAD_OSNAP_END | UCAD_OSNAP_MID | UCAD_OSNAP_CEN;
        shell.grid_on = 0;
        shell.draw_points = 1;
        shell.draw_x = 2.0;
        shell.draw_y = 2.0;
        ucad_frame_reset(&frame);
        ucad_scene_build(&frame, jobs, &view, &layout, &shell, &tune, 0.4, 0.3, 1, 60.0, "test", &drawing);
        float ax = 0.0f;
        float ay = 0.0f;
        float bx = 0.0f;
        float by = 0.0f;
        float rx = 0.0f;
        float ry = 0.0f;
        screen_point(&view, layout.viewport, 2.0, 2.0, &ax, &ay);
        screen_point(&view, layout.viewport, 0.0, 0.0, &bx, &by);
        screen_point(&view, layout.viewport, 0.4, 0.3, &rx, &ry);
        expect(has_segment(&frame, ax, ay, bx, by), "the rubber-band aims at the snapped point");
        expect(!has_segment(&frame, ax, ay, rx, ry), "the rubber-band leaves the raw cursor");
        expect(count_marker(&frame) == 7, "endpoint marker is a square");
        ucad_frame_free(&frame);
        ucad_jobs_destroy(jobs);
    }

    ucad_shell_init(&shell);
    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    expect(!drawing.modified, "a fresh drawing is unchanged before osnap");
    submit_text(&shell, &view, &tune, &drawing, "os");
    expect(strcmp(shell.status, "Osnap end,mid,cen") == 0 && shell.card_count == 1 &&
               shell.cards[0] == UCAD_CARD_OSNAP && !drawing.modified,
           "os runs osnap and opens the card");
    submit_text(&shell, &view, &tune, &drawing, "osnap +qua");
    expect(strcmp(shell.status, "Osnap end,mid,cen,qua") == 0 &&
               shell.osnap_modes == (UCAD_OSNAP_END | UCAD_OSNAP_MID | UCAD_OSNAP_CEN | UCAD_OSNAP_QUA) &&
               ucad_osnap_switch_on(&shell, UCAD_OSNAP_ROW_QUA) &&
               ucad_osnap_switch_on(&shell, UCAD_OSNAP_ROW_MID),
           "osnap +qua adds quadrant");
    submit_text(&shell, &view, &tune, &drawing, "osnap -mid");
    expect(strcmp(shell.status, "Osnap end,cen,qua") == 0 &&
               !ucad_osnap_switch_on(&shell, UCAD_OSNAP_ROW_MID) &&
               ucad_osnap_switch_on(&shell, UCAD_OSNAP_ROW_END) && shell.card_count == 1,
           "osnap -mid updates the open card");
    int kept_modes = shell.osnap_modes;
    submit_text(&shell, &view, &tune, &drawing, "osnap end,+qua");
    expect(strcmp(shell.status, "Unknown osnap mode: +qua") == 0 && shell.osnap_modes == kept_modes &&
               shell.osnap_on,
           "a signed name mixed with a mode is rejected");
    submit_text(&shell, &view, &tune, &drawing, "osnap +foo");
    expect(strcmp(shell.status, "Unknown osnap mode: +foo") == 0 && shell.osnap_modes == kept_modes,
           "an unknown signed mode keeps the raw token");
    shell.osnap_modes = UCAD_OSNAP_END;
    shell.osnap_on = 1;
    submit_text(&shell, &view, &tune, &drawing, "osnap -end");
    expect(strcmp(shell.status, "Osnap off") == 0 && !shell.osnap_on && shell.osnap_modes == UCAD_OSNAP_END &&
               !ucad_osnap_switch_on(&shell, UCAD_OSNAP_ROW_END),
           "the last mode turns object snap off and stays remembered");
    submit_text(&shell, &view, &tune, &drawing, "osnap on");
    expect(strcmp(shell.status, "Osnap end") == 0 && shell.osnap_on &&
               ucad_osnap_switch_on(&shell, UCAD_OSNAP_ROW_END),
           "osnap on restores the remembered mode");
    submit_text(&shell, &view, &tune, &drawing, "osnap off");
    submit_text(&shell, &view, &tune, &drawing, "osnap -end");
    expect(!shell.osnap_on && shell.osnap_modes == 0, "removing a mode while off clears the memory");

    ucad_shell_init(&shell);
    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    expect(ucad_drawing_add_rect(&drawing, 0.0, 0.0, 10.0, 4.0), "geometric center rectangle");
    shell.osnap_on = 1;
    shell.osnap_modes = UCAD_OSNAP_GCE;
    shell.grid_on = 0;
    expect_snap(&drawing, &shell, 5.2, 2.1, 0, 0.0, 0.0, 1, UCAD_OSNAP_GCE, 0, 5.0, 2.0,
                "geometric center of a closed rectangle");
    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    expect(ucad_drawing_add_line(&drawing, 0.0, 0.0, 10.0, 0.0), "geometric center line");
    expect_snap(&drawing, &shell, 0.2, 0.1, 0, 0.0, 0.0, 1, 0, 0, 0.2, 0.1, "a line has no geometric center");
    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    expect(ucad_drawing_add_circle(&drawing, 0.0, 0.0, 5.0), "geometric center circle");
    expect_snap(&drawing, &shell, 0.2, 0.1, 0, 0.0, 0.0, 1, 0, 0, 0.2, 0.1, "a circle has no geometric center");

    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    expect(ucad_drawing_add_circle(&drawing, 0.0, 0.0, 5.0), "tangent circle");
    shell.osnap_modes = UCAD_OSNAP_TAN;
    double radius = 5.0;
    double vx = 20.0;
    double vy = 0.0;
    double d2 = vx * vx + vy * vy;
    double r2 = radius * radius;
    double root = sqrt(d2 - r2);
    double tx = (r2 * vx + radius * root * (-vy)) / d2;
    double ty = (r2 * vy + radius * root * vx) / d2;
    expect_snap(&drawing, &shell, 1.25, 4.84, 1, 20.0, 0.0, 1, UCAD_OSNAP_TAN, 0, tx, ty,
                "tangent from an external point");
    expect_snap(&drawing, &shell, 30.0, 0.2, 1, 1.0, 0.0, 1, 0, 0, 30.0, 0.2,
                "a point inside a circle has no tangent");
    expect_snap(&drawing, &shell, tx, ty + 0.1, 0, 0.0, 0.0, 1, 0, 0, tx, ty + 0.1,
                "tangent needs a previous point");

    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    expect(ucad_drawing_add_line(&drawing, 0.0, 10.0, 10.0, 10.0), "parallel line");
    shell.osnap_modes = UCAD_OSNAP_PAR;
    shell.osnap_on = 1;
    shell.osnap_par = 0;
    ucad_osnap_track(&shell, &drawing, 10.0, 0.0, 0.0, 1, 5.0, 10.0);
    expect(shell.osnap_par && near(fabs(shell.osnap_par_x), 1.0) && near(shell.osnap_par_y, 0.0),
           "parallel acquires the line direction");
    expect_snap(&drawing, &shell, 5.0, 0.2, 1, 0.0, 0.0, 1, UCAD_OSNAP_PAR, 0, 5.0, 0.0,
                "parallel snaps onto the acquired direction");
    shell.osnap_on = 0;
    shell.grid_on = 1;
    UcadLayout icon_layout;
    ucad_layout_build(&icon_layout, 800.0f, 600.0f, 1.0f, 0, 0.0f);
    UcadOsnapIcon crossed;
    expect(ucad_osnap_icon(&icon_layout, &view, &shell, &drawing, 1.0f, 0, 0.0, 0.0, "test", 60.0, &crossed) &&
               crossed.crossed,
           "grid snap leaves the status mark crossed while object snap is off");

    ucad_shell_init(&shell);
    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    ucad_view_init(&view, 16.0);
    ucad_layout_build(&layout, 800.0f, 600.0f, 1.0f, 0, 0.0f);
    UcadFrame icon_frame;
    memset(&icon_frame, 0, sizeof icon_frame);
    UcadJobs *icon_jobs = ucad_jobs_create(0);
    expect(icon_jobs != NULL, "osnap icon job pool");
    if (icon_jobs) {
        ucad_scene_build(&icon_frame, icon_jobs, &view, &layout, &shell, &tune, 0.0, 0.0, 0, 60.0, "test",
                         &drawing);
        UcadOsnapIcon icon;
        expect(ucad_osnap_icon(&layout, &view, &shell, &drawing, layout.scale, 0, 0.0, 0.0, "test", 60.0, &icon) &&
                   !icon.crossed && icon.text_x < icon.ax && icon.ax < icon.suffix_x,
               "the status triangle sits between the zoom percent and the backend");
        expect(has_segment(&icon_frame, icon.ax, icon.ay, icon.bx, icon.by) &&
                   has_segment(&icon_frame, icon.bx, icon.by, icon.cx, icon.cy) &&
                   has_segment(&icon_frame, icon.cx, icon.cy, icon.ax, icon.ay),
               "the status triangle is yellow");
        int gray = 0;
        for (int i = 0; i < icon_frame.line_count; i++) {
            if (same_rgb(icon_frame.lines[i].color, 0xCCCCCC)) {
                gray++;
            }
        }
        expect(gray == 0, "one running mode clears the status X");
        float hx = icon.x + icon.w * 0.5f;
        float hy = icon.y + icon.h * 0.5f;
        expect(ucad_status_osnap_click(&shell, &layout, &view, &drawing, layout.scale, 0, 0.0, 0.0, "test", 60.0, hx, hy) &&
                   shell.card_count == 1 && shell.cards[0] == UCAD_CARD_OSNAP,
               "the status triangle opens Object Snaps");
        expect(!ucad_status_osnap_click(&shell, &layout, &view, &drawing, layout.scale, 0, 0.0, 0.0, "test", 60.0,
                                        layout.status.x + 1.0f, layout.status.y + 1.0f) &&
                   shell.card_count == 1,
               "a click away from the triangle leaves the card");
        ucad_layout_build(&layout, 1000.0f, 800.0f, 1.0f, 0,
                          ucad_panel_width(&shell, &drawing, 1000.0f, 800.0f, 1.0f));
        ucad_panel_reveal(&shell, &layout, &drawing);
        ucad_frame_reset(&icon_frame);
        ucad_scene_build(&icon_frame, icon_jobs, &view, &layout, &shell, &tune, 0.0, 0.0, 0, 60.0, "test",
                         &drawing);
        int on_tracks = 0;
        for (int i = 0; i < icon_frame.rect_count; i++) {
            if (same_rgb(icon_frame.rects[i].color, 0x3A3A3A) && icon_frame.rects[i].w > 4.0f) {
                on_tracks++;
            }
        }
        expect(on_tracks == 3, "endpoint, midpoint, and center switches start on");
        submit_text(&shell, &view, &tune, &drawing, "osnap -mid");
        expect(!ucad_osnap_switch_on(&shell, UCAD_OSNAP_ROW_MID) &&
                   ucad_osnap_switch_on(&shell, UCAD_OSNAP_ROW_END) && shell.card_count == 1,
               "the open card follows osnap -mid");
        ucad_frame_reset(&icon_frame);
        ucad_scene_build(&icon_frame, icon_jobs, &view, &layout, &shell, &tune, 0.0, 0.0, 0, 60.0, "test",
                         &drawing);
        on_tracks = 0;
        for (int i = 0; i < icon_frame.rect_count; i++) {
            if (same_rgb(icon_frame.rects[i].color, 0x3A3A3A) && icon_frame.rects[i].w > 4.0f) {
                on_tracks++;
            }
        }
        expect(on_tracks == 2, "the midpoint switch draws off after osnap -mid");
        shell.osnap_on = 0;
        ucad_layout_build(&layout, 800.0f, 600.0f, 1.0f, 0, 0.0f);
        ucad_frame_reset(&icon_frame);
        ucad_scene_build(&icon_frame, icon_jobs, &view, &layout, &shell, &tune, 0.0, 0.0, 0, 60.0, "test",
                         &drawing);
        expect(ucad_osnap_icon(&layout, &view, &shell, &drawing, layout.scale, 0, 0.0, 0.0, "test", 60.0, &icon) &&
                   icon.crossed && has_segment(&icon_frame, icon.bx, icon.ay, icon.cx, icon.by) &&
                   has_segment(&icon_frame, icon.cx, icon.ay, icon.bx, icon.by),
               "osnap off draws an X over the triangle");
        ucad_frame_free(&icon_frame);
        ucad_jobs_destroy(icon_jobs);
    }

    ucad_shell_init(&shell);
    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    UcadLayout hit_layout;
    ucad_shell_show_osnap(&shell);
    ucad_layout_build(&hit_layout, 1000.0f, 800.0f, 1.0f, 0,
                      ucad_panel_width(&shell, &drawing, 1000.0f, 800.0f, 1.0f));
    UcadPanelGeom geom;
    ucad_panel_geometry(&shell, &hit_layout, &drawing, &geom);
    UcadUnitsBoxes boxes;
    ucad_osnap_boxes(1.0f, geom.ncard > 0 ? geom.cards[0].x : 0.0f, &boxes);
    expect(geom.ncard == 1 && geom.cards[0].kind == UCAD_CARD_OSNAP, "the Object Snaps card is in the column");
    expect(ucad_osnap_row_count() == 13 && ucad_osnap_row_kind(1) == UCAD_OSNAP_ROW_GRID,
           "grid snap is the first switch");
    expect(!ucad_osnap_switch_on(&shell, UCAD_OSNAP_ROW_GRID) && near(shell.grid_spacing, 1.0),
           "grid snap starts off");
    float grid_y = geom.cards[0].y + boxes.pad + boxes.row_h + boxes.row_h * 0.5f;
    UcadPanelHit grid_hit;
    expect(ucad_panel_hit(&shell, &hit_layout, &drawing, geom.cards[0].x + boxes.pad + 4.0f, grid_y, &grid_hit) &&
               grid_hit.action == UCAD_PANEL_OSNAP && grid_hit.part == UCAD_OSNAP_ROW_GRID,
           "the grid snap label is part of the switch row");
    ucad_osnap_click(&shell, &grid_hit);
    expect(shell.grid_on && ucad_osnap_switch_on(&shell, UCAD_OSNAP_ROW_GRID) && near(shell.grid_spacing, 1.0) &&
               !drawing.modified,
           "clicking grid snap turns the grid on");
    submit_text(&shell, &view, &tune, &drawing, "snap 0.5");
    expect(strcmp(shell.status, "Snap 0.5") == 0 && ucad_osnap_switch_on(&shell, UCAD_OSNAP_ROW_GRID) &&
               near(shell.grid_spacing, 0.5),
           "snap spacing updates the open card");
    submit_text(&shell, &view, &tune, &drawing, "snap off");
    expect(strcmp(shell.status, "Snap off") == 0 && !ucad_osnap_switch_on(&shell, UCAD_OSNAP_ROW_GRID) &&
               near(shell.grid_spacing, 0.5) && shell.card_count == 1,
           "snap off updates the open card and keeps the spacing");
    float mid_y = geom.cards[0].y + boxes.pad + 3.0f * boxes.row_h + boxes.row_h * 0.5f;
    UcadPanelHit row_hit;
    expect(ucad_panel_hit(&shell, &hit_layout, &drawing, geom.cards[0].x + boxes.pad + 4.0f, mid_y, &row_hit) &&
               row_hit.action == UCAD_PANEL_OSNAP && row_hit.part == UCAD_OSNAP_ROW_MID,
           "the midpoint label is part of the switch row");
    ucad_osnap_click(&shell, &row_hit);
    expect(!ucad_osnap_switch_on(&shell, UCAD_OSNAP_ROW_MID) &&
               ucad_osnap_switch_on(&shell, UCAD_OSNAP_ROW_END) &&
               (shell.osnap_modes & UCAD_OSNAP_MID) == 0,
           "clicking the row removes midpoint");

    ucad_shell_init(&shell);
    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    submit_text(&shell, &view, &tune, &drawing, "line");
    submit_text(&shell, &view, &tune, &drawing, "tan");
    expect(strcmp(shell.status, "Tangent to") == 0 && shell.osnap_override == UCAD_OSNAP_TAN &&
               shell.draw_mode == UCAD_DRAW_LINE && shell.card_count == 0,
           "tan is a one-shot during line");
    int line_modes = shell.osnap_modes;
    submit_text(&shell, &view, &tune, &drawing, "osnap +foo");
    expect(strcmp(shell.status, "Unknown osnap mode: +foo") == 0 && shell.draw_mode == UCAD_DRAW_LINE &&
               shell.osnap_override == UCAD_OSNAP_TAN && shell.osnap_modes == line_modes && shell.card_count == 0,
           "an unknown osnap during line keeps the command");
    submit_text(&shell, &view, &tune, &drawing, "osnap +qua");
    expect(shell.draw_mode == UCAD_DRAW_LINE && shell.osnap_override == UCAD_OSNAP_TAN &&
               strcmp(shell.status, "Tangent to") == 0 && (shell.osnap_modes & UCAD_OSNAP_QUA) &&
               shell.card_count == 1 && shell.cards[0] == UCAD_CARD_OSNAP,
           "osnap during line returns to the point prompt");
    submit_text(&shell, &view, &tune, &drawing, "os");
    expect(shell.draw_mode == UCAD_DRAW_LINE && shell.osnap_override == UCAD_OSNAP_TAN &&
               strcmp(shell.status, "Tangent to") == 0 && shell.card_count == 1,
           "os during line stays on the point prompt");

    ucad_shell_init(&shell);
    ucad_shell_show_style(&shell);
    ucad_shell_show_layers(&shell, &drawing);
    ucad_shell_show_units(&shell);
    ucad_shell_show_hatch(&shell);
    ucad_shell_show_osnap(&shell);
    expect(shell.card_count == 5, "osnap opens with the other cards");
    int saw_osnap = 0;
    for (int i = 0; i < shell.card_count; i++) {
        if (shell.cards[i] == UCAD_CARD_OSNAP) {
            saw_osnap = 1;
        }
    }
    expect(saw_osnap, "osnap does not replace a card that is already open");

    ucad_shell_init(&shell);
    submit_text(&shell, &view, &tune, &drawing, "help");
    expect(strstr(shell.status, "gce") == NULL && strlen(shell.status) + 1 < sizeof shell.status,
           "help does not list the new snap names");
    ucad_drawing_free(&drawing);
}

static void test_tabs(void)
{
    UcadShell shell;
    UcadView view;
    UcadTuning tune;
    ucad_shell_init(&shell);
    ucad_view_init(&view, 16.0);
    ucad_tuning_default(&tune);

    snprintf(shell.command, sizeof shell.command, "help");
    ucad_shell_submit(&shell, &view, &tune, 2.0f, NULL, 800.0f, 600.0f);
    expect(strlen(shell.status) + 1 < sizeof shell.status, "help fits in the status line");
    expect(strstr(shell.status, " close ") != NULL && strstr(shell.status, " bd <n>") != NULL &&
               strstr(shell.status, " new <file>") != NULL && strstr(shell.status, "db") == NULL &&
               strstr(shell.status, "quit") == NULL,
           "help lists close, bd, and new");

    UcadDrawing drawing;
    ucad_drawing_init(&drawing);
    expect(!drawing.modified, "a new drawing is unchanged");
    snprintf(shell.command, sizeof shell.command, "line 0,0 4,1");
    ucad_shell_submit(&shell, &view, &tune, 2.0f, &drawing, 800.0f, 600.0f);
    snprintf(shell.command, sizeof shell.command, "");
    ucad_shell_submit(&shell, &view, &tune, 2.0f, &drawing, 800.0f, 600.0f);
    expect(drawing.modified && ucad_drawing_model_count(&drawing) == 1, "a line marks the drawing changed");
    snprintf(shell.command, sizeof shell.command, "close");
    ucad_shell_submit(&shell, &view, &tune, 2.0f, &drawing, 800.0f, 600.0f);
    expect(strstr(shell.status, "Save changes to Drawing 1?") != NULL &&
               strstr(shell.status, "[Yes/No/Cancel] <Y>") != NULL,
           "close asks before discarding changes");
    expect(shell.close_phase == 1 && ucad_drawing_model_count(&drawing) == 1, "the prompt keeps the drawing");
    snprintf(shell.command, sizeof shell.command, "c");
    ucad_shell_submit(&shell, &view, &tune, 2.0f, &drawing, 800.0f, 600.0f);
    expect(strcmp(shell.status, "*Cancel*") == 0 && drawing.modified && ucad_drawing_model_count(&drawing) == 1,
           "cancel keeps the changes");
    snprintf(shell.command, sizeof shell.command, "close");
    ucad_shell_submit(&shell, &view, &tune, 2.0f, &drawing, 800.0f, 600.0f);
    expect(ucad_shell_key(&shell, UCAD_KEY_ESCAPE, 1) == UCAD_SHELL_HANDLED, "escape cancels close");
    expect(strcmp(shell.status, "*Cancel*") == 0 && shell.close_phase == 0 && ucad_drawing_model_count(&drawing) == 1,
           "escape leaves the drawing open");
    snprintf(shell.command, sizeof shell.command, "bd 1");
    ucad_shell_submit(&shell, &view, &tune, 2.0f, &drawing, 800.0f, 600.0f);
    expect(strcmp(shell.status, "No tab 1") == 0 && ucad_drawing_model_count(&drawing) == 1, "bd rejects a missing tab");
    snprintf(shell.command, sizeof shell.command, "close");
    ucad_shell_submit(&shell, &view, &tune, 2.0f, &drawing, 800.0f, 600.0f);
    snprintf(shell.command, sizeof shell.command, "y");
    ucad_shell_submit(&shell, &view, &tune, 2.0f, &drawing, 800.0f, 600.0f);
    expect(strcmp(shell.status, "Save drawing as:") == 0 && shell.close_phase == 2, "yes on an unnamed drawing asks for a path");
    snprintf(shell.command, sizeof shell.command, "/tmp/ucad-close-as");
    ucad_shell_submit(&shell, &view, &tune, 2.0f, &drawing, 800.0f, 600.0f);
    expect(strcmp(shell.status, "Ready") == 0 && ucad_drawing_model_count(&drawing) == 0 && !drawing.modified,
           "saving from close replaces the tab with a blank drawing");
    UcadDrawing saved;
    ucad_drawing_init(&saved);
    char error[512];
    expect(ucad_dxf_load(&saved, "/tmp/ucad-close-as.dxf", error, sizeof error) &&
               ucad_drawing_model_count(&saved) == 1 && !saved.modified,
           "the path given to close writes the dxf");
    ucad_drawing_free(&saved);

    snprintf(shell.command, sizeof shell.command, "line 0,0 1,0");
    ucad_shell_submit(&shell, &view, &tune, 2.0f, &drawing, 800.0f, 600.0f);
    snprintf(shell.command, sizeof shell.command, "");
    ucad_shell_submit(&shell, &view, &tune, 2.0f, &drawing, 800.0f, 600.0f);
    snprintf(shell.command, sizeof shell.command, "save /tmp/ucad-close-yes");
    ucad_shell_submit(&shell, &view, &tune, 2.0f, &drawing, 800.0f, 600.0f);
    expect(!drawing.modified && strcmp(drawing.name, "ucad-close-yes.dxf") == 0, "save clears the changed flag");
    snprintf(shell.command, sizeof shell.command, "line 1,0 2,0");
    ucad_shell_submit(&shell, &view, &tune, 2.0f, &drawing, 800.0f, 600.0f);
    snprintf(shell.command, sizeof shell.command, "");
    ucad_shell_submit(&shell, &view, &tune, 2.0f, &drawing, 800.0f, 600.0f);
    expect(drawing.modified && ucad_drawing_model_count(&drawing) == 2, "a later line is a new change");
    snprintf(shell.command, sizeof shell.command, "close");
    ucad_shell_submit(&shell, &view, &tune, 2.0f, &drawing, 800.0f, 600.0f);
    expect(strstr(shell.status, "ucad-close-yes.dxf") != NULL, "the prompt names the file");
    shell.command[0] = 0;
    ucad_shell_submit(&shell, &view, &tune, 2.0f, &drawing, 800.0f, 600.0f);
    expect(ucad_drawing_model_count(&drawing) == 0, "enter accepts the default yes");
    ucad_drawing_init(&saved);
    expect(ucad_dxf_load(&saved, "/tmp/ucad-close-yes.dxf", error, sizeof error) &&
               ucad_drawing_model_count(&saved) == 2,
           "yes writes the changes before closing");
    ucad_drawing_free(&saved);
    ucad_drawing_free(&drawing);

    expect(write_text("/tmp/ucad-tab-a.dxf",
                      "0\nSECTION\n2\nENTITIES\n0\nLINE\n8\n0\n10\n0\n20\n0\n11\n2\n21\n0\n0\nENDSEC\n0\nEOF\n"),
           "write tab a");
    expect(write_text("/tmp/ucad-tab-b.dxf",
                      "0\nSECTION\n2\nENTITIES\n0\nLINE\n8\n0\n10\n0\n20\n1\n11\n3\n21\n1\n0\nENDSEC\n0\nEOF\n"),
           "write tab b");
    UcadDocs docs;
    ucad_docs_init(&docs, 16.0);
    ucad_shell_init(&shell);
    shell.docs = &docs;
    snprintf(shell.command, sizeof shell.command, "open /tmp/ucad-tab-a.dxf");
    ucad_shell_submit(&shell, &docs.items[0].view, &tune, 2.0f, &docs.items[0].drawing, 800.0f, 600.0f);
    expect(docs.count == 1 && docs.active == 0 && strcmp(docs.items[0].drawing.name, "ucad-tab-a.dxf") == 0 &&
               !docs.items[0].drawing.modified,
           "open replaces a blank tab");
    snprintf(shell.command, sizeof shell.command, "open /tmp/ucad-tab-b.dxf");
    ucad_shell_submit(&shell, &docs.items[docs.active].view, &tune, 2.0f, &docs.items[docs.active].drawing, 800.0f,
                      600.0f);
    expect(docs.count == 2 && docs.active == 1 && strcmp(docs.items[1].drawing.name, "ucad-tab-b.dxf") == 0 &&
               strcmp(docs.items[0].drawing.name, "ucad-tab-a.dxf") == 0,
           "open adds a tab when the current drawing is kept");
    snprintf(shell.command, sizeof shell.command, "open /tmp/ucad-tab-a.dxf");
    ucad_shell_submit(&shell, &docs.items[docs.active].view, &tune, 2.0f, &docs.items[docs.active].drawing, 800.0f,
                      600.0f);
    expect(docs.count == 3 && docs.active == 2, "a third open appends a tab");
    UcadLayout layout;
    ucad_layout_build(&layout, 800.0f, 600.0f, 1.0f, 0, 0.0f);
    float tab_x0 = 0.0f;
    float tab_y0 = 0.0f;
    float tab_w0 = 0.0f;
    float tab_h0 = 0.0f;
    float tab_x1 = 0.0f;
    float tab_y1 = 0.0f;
    float tab_w1 = 0.0f;
    float tab_h1 = 0.0f;
    float tab_x2 = 0.0f;
    float tab_y2 = 0.0f;
    float tab_w2 = 0.0f;
    float tab_h2 = 0.0f;
    expect(ucad_tab_rect(&shell, &layout, 0, &tab_x0, &tab_y0, &tab_w0, &tab_h0) &&
               ucad_tab_rect(&shell, &layout, 1, &tab_x1, &tab_y1, &tab_w1, &tab_h1) &&
               ucad_tab_rect(&shell, &layout, 2, &tab_x2, &tab_y2, &tab_w2, &tab_h2),
           "three tabs have rectangles");
    expect(tab_x0 + tab_w0 + 1.0f <= tab_x1 && tab_x1 + tab_w1 + 1.0f <= tab_x2, "a margin separates the tabs");
    expect(tab_y0 > layout.tabs.y && tab_y0 + tab_h0 < layout.tabs.y + layout.tabs.h,
           "each tab is inset in the tab strip");
    expect(ucad_tab_at(&shell, &layout, tab_x0 + tab_w0 * 0.5f, tab_y0 + tab_h0 * 0.5f) == 0,
           "the first tab is leftmost");
    expect(ucad_tab_at(&shell, &layout, tab_x1 + tab_w1 * 0.5f, tab_y1 + tab_h1 * 0.5f) == 1,
           "the second tab sits beside the first");
    expect(ucad_tab_at(&shell, &layout, tab_x2 + tab_w2 * 0.5f, tab_y2 + tab_h2 * 0.5f) == 2,
           "the third tab sits beside the second");
    expect(ucad_tab_at(&shell, &layout, tab_x0 + tab_w0 + 0.5f * (tab_x1 - tab_x0 - tab_w0),
                       tab_y0 + tab_h0 * 0.5f) < 0,
           "the gap between tabs is not a tab");
    float close_x = 0.0f;
    float close_y = 0.0f;
    float close_w = 0.0f;
    float close_h = 0.0f;
    expect(ucad_tab_close_rect(&shell, &layout, 0, &close_x, &close_y, &close_w, &close_h) &&
               close_x >= tab_x0 && close_y >= tab_y0 && close_x + close_w <= tab_x0 + tab_w0 + 0.01f &&
               close_y + close_h <= tab_y0 + tab_h0 + 0.01f && close_x + close_w * 0.5f > tab_x0 + tab_w0 * 0.5f,
           "the tab close mark sits inside the tab, on the right");
    expect(ucad_tab_close_at(&shell, &layout, tab_x0 + 12.0f, tab_y0 + tab_h0 * 0.5f) < 0,
           "the tab title is not the close mark");
    expect(ucad_tab_close_at(&shell, &layout, close_x + close_w * 0.5f, close_y + close_h * 0.5f) == 0,
           "the close mark hits the first tab");
    UcadFrame mark_frame;
    memset(&mark_frame, 0, sizeof mark_frame);
    UcadJobs *mark_jobs = ucad_jobs_create(0);
    expect(mark_jobs != NULL, "tab close mark job pool");
    if (mark_jobs) {
        ucad_scene_build(&mark_frame, mark_jobs, &docs.items[docs.active].view, &layout, &shell, &tune, 0.0, 0.0, 0,
                         60.0, "test", &docs.items[docs.active].drawing);
        int mark = 0;
        for (int i = 0; i < mark_frame.glyph_count; i++) {
            UcadGlyph glyph = mark_frame.glyphs[i];
            if (glyph.x >= close_x && glyph.x < close_x + close_w && glyph.y >= close_y &&
                glyph.y < close_y + close_h) {
                mark = 1;
            }
        }
        expect(mark, "the tab close mark is drawn");
        ucad_frame_free(&mark_frame);
        ucad_jobs_destroy(mark_jobs);
    }
    docs.items[1].drawing.modified = 1;
    snprintf(shell.command, sizeof shell.command, "bd 0");
    ucad_shell_submit(&shell, &docs.items[docs.active].view, &tune, 2.0f, &docs.items[docs.active].drawing, 800.0f,
                      600.0f);
    expect(docs.count == 2 && docs.active == 1 && strcmp(docs.items[0].drawing.name, "ucad-tab-b.dxf") == 0 &&
               strcmp(docs.items[1].drawing.name, "ucad-tab-a.dxf") == 0 && docs.items[0].drawing.modified,
           "bd 0 closes the left tab and the others slide left");
    expect(ucad_tab_rect(&shell, &layout, 0, &tab_x0, &tab_y0, &tab_w0, &tab_h0) &&
               ucad_tab_at(&shell, &layout, tab_x0 + tab_w0 * 0.5f, tab_y0 + tab_h0 * 0.5f) == 0,
           "the old second tab now occupies the left slot");
    docs.active = 1;
    snprintf(shell.command, sizeof shell.command, "bd 0");
    ucad_shell_submit(&shell, &docs.items[docs.active].view, &tune, 2.0f, &docs.items[docs.active].drawing, 800.0f,
                      600.0f);
    expect(shell.close_phase == 1 && docs.active == 0 && docs.count == 2, "bd on a changed tab asks and shows it");
    snprintf(shell.command, sizeof shell.command, "n");
    ucad_shell_submit(&shell, &docs.items[docs.active].view, &tune, 2.0f, &docs.items[docs.active].drawing, 800.0f,
                      600.0f);
    expect(docs.count == 1 && docs.active == 0 && strcmp(docs.items[0].drawing.name, "ucad-tab-a.dxf") == 0 &&
               strcmp(shell.status, "Ready") == 0,
           "no closes that tab and the tab on its right slides left");
    snprintf(shell.command, sizeof shell.command, "bd");
    ucad_shell_submit(&shell, &docs.items[docs.active].view, &tune, 2.0f, &docs.items[docs.active].drawing, 800.0f,
                      600.0f);
    expect(docs.count == 1 && docs.items[0].drawing.untitled == 4 && !docs.items[0].drawing.name[0],
           "bd with no index closes the current tab and leaves a new blank one");
    int blank_number = docs.items[0].drawing.untitled;
    ucad_shell_close_tab(&shell, &docs.items[0].drawing, 0);
    expect(docs.count == 1 && shell.close_phase == 0 && !docs.items[0].drawing.name[0] &&
               docs.items[0].drawing.untitled == blank_number + 1,
           "the tab close mark removes a clean tab");
    docs.items[0].drawing.modified = 1;
    ucad_shell_close_tab(&shell, &docs.items[0].drawing, 0);
    expect(shell.close_phase == 1 && docs.count == 1 && docs.items[0].drawing.modified,
           "the tab close mark asks before discarding changes");
    snprintf(shell.command, sizeof shell.command, "n");
    ucad_shell_submit(&shell, &docs.items[docs.active].view, &tune, 2.0f, &docs.items[docs.active].drawing, 800.0f,
                      600.0f);
    expect(docs.count == 1 && shell.close_phase == 0 && strcmp(shell.status, "Ready") == 0,
           "no from the tab close mark discards the changes");
    ucad_docs_free(&docs);
    remove("/tmp/ucad-close-as.dxf");
    remove("/tmp/ucad-close-yes.dxf");
    remove("/tmp/ucad-tab-a.dxf");
    remove("/tmp/ucad-tab-b.dxf");

    UcadDrawing solo;
    ucad_drawing_init(&solo);
    ucad_shell_init(&shell);
    snprintf(shell.command, sizeof shell.command, "new");
    ucad_shell_submit(&shell, &view, &tune, 2.0f, &solo, 800.0f, 600.0f);
    expect(strcmp(solo.name, "untitled") == 0 && !solo.path[0] && !solo.modified, "new with no path labels the tab untitled");
    snprintf(shell.command, sizeof shell.command, "save");
    ucad_shell_submit(&shell, &view, &tune, 2.0f, &solo, 800.0f, 600.0f);
    expect(strcmp(shell.status, "Open/Save") == 0 && shell.file_edit == UCAD_FILE_SAVE && !shell.file_save_text[0] &&
               !shell.file_binary && strcmp(solo.name, "untitled") == 0,
           "save with no arguments opens the card on untitled");
    ucad_panel_collapse(&shell);
    ucad_shell_text(&shell, 's');
    char solo_ghost[80];
    ucad_shell_completion(&shell, &view, &tune, 2.0f, &solo, solo_ghost, sizeof solo_ghost);
    expect(strcmp(solo_ghost, "ave <->: ") == 0, "save on untitled has no file name");
    ucad_shell_key(&shell, UCAD_KEY_ESCAPE, 1);
    ucad_drawing_free(&solo);

    UcadDocs made;
    ucad_docs_init(&made, 16.0);
    ucad_shell_init(&shell);
    shell.docs = &made;
    snprintf(shell.command, sizeof shell.command, "new");
    ucad_shell_submit(&shell, &made.items[0].view, &tune, 2.0f, &made.items[0].drawing, 800.0f, 600.0f);
    expect(made.count == 1 && made.active == 0 && strcmp(made.items[0].drawing.name, "untitled") == 0 &&
               !made.items[0].drawing.path[0],
           "new replaces a blank tab with untitled");
    snprintf(shell.command, sizeof shell.command, "new /tmp/ucad-new-noext");
    ucad_shell_submit(&shell, &made.items[made.active].view, &tune, 2.0f, &made.items[made.active].drawing, 800.0f,
                      600.0f);
    expect(made.count == 2 && made.active == 1 && strcmp(made.items[1].drawing.name, "ucad-new-noext.dxf") == 0 &&
               strcmp(made.items[1].drawing.path, "/tmp/ucad-new-noext.dxf") == 0 &&
               strcmp(shell.status, "Created ucad-new-noext.dxf") == 0 && ascii_dxf("/tmp/ucad-new-noext.dxf"),
           "new adds dxf and creates the file");
    expect(strcmp(made.items[0].drawing.name, "untitled") == 0, "the untitled tab stays open");
    ucad_shell_text(&shell, 's');
    ucad_shell_completion(&shell, &made.items[made.active].view, &tune, 2.0f, &made.items[made.active].drawing,
                          solo_ghost, sizeof solo_ghost);
    expect(strcmp(solo_ghost, "ave <ucad-new-noext.dxf>: ") == 0, "save ghosts the tab file name");
    ucad_shell_key(&shell, UCAD_KEY_ESCAPE, 1);
    snprintf(shell.command, sizeof shell.command, "save");
    ucad_shell_submit(&shell, &made.items[made.active].view, &tune, 2.0f, &made.items[made.active].drawing, 800.0f,
                      600.0f);
    expect(strcmp(shell.status, "Saved ucad-new-noext.dxf") == 0 && shell.file_edit == UCAD_FILE_SAVE &&
               strcmp(shell.file_save_text, "/tmp/ucad-new-noext.dxf") == 0 && !made.items[1].drawing.modified &&
               ascii_dxf("/tmp/ucad-new-noext.dxf"),
           "save with no arguments writes the named file and opens the card");
    ucad_panel_collapse(&shell);
    int made_count = made.count;
    snprintf(shell.command, sizeof shell.command, "new /tmp/ucad-new-noext");
    ucad_shell_submit(&shell, &made.items[made.active].view, &tune, 2.0f, &made.items[made.active].drawing, 800.0f,
                      600.0f);
    expect(made.count == made_count && made.active == 1 && strstr(shell.status, "Cannot create") != NULL,
           "new does not open a tab when the file exists");
    snprintf(shell.command, sizeof shell.command, "new /tmp/ucad-no-such-dir/missing");
    ucad_shell_submit(&shell, &made.items[made.active].view, &tune, 2.0f, &made.items[made.active].drawing, 800.0f,
                      600.0f);
    expect(made.count == made_count && strstr(shell.status, "Cannot create") != NULL,
           "new does not open a tab when the path cannot be created");
    ucad_docs_free(&made);
    remove("/tmp/ucad-new-noext.dxf");

    UcadDrawing quitting;
    ucad_drawing_init(&quitting);
    ucad_shell_init(&shell);
    snprintf(shell.command, sizeof shell.command, "quit");
    ucad_shell_submit(&shell, &view, &tune, 2.0f, &quitting, 800.0f, 600.0f);
    expect(shell.request_quit == 1 && shell.quitting == 0 && shell.close_phase == 0 &&
               ucad_drawing_model_count(&quitting) == 0,
           "quit leaves at once when nothing has changed");

    ucad_shell_init(&shell);
    snprintf(shell.command, sizeof shell.command, "line 0,0 4,0");
    ucad_shell_submit(&shell, &view, &tune, 2.0f, &quitting, 800.0f, 600.0f);
    snprintf(shell.command, sizeof shell.command, "");
    ucad_shell_submit(&shell, &view, &tune, 2.0f, &quitting, 800.0f, 600.0f);
    expect(quitting.modified && ucad_drawing_model_count(&quitting) == 1, "a line is a change to save");
    snprintf(shell.command, sizeof shell.command, "quit later");
    ucad_shell_submit(&shell, &view, &tune, 2.0f, &quitting, 800.0f, 600.0f);
    expect(shell.close_phase == 1 && shell.request_quit == 0 && shell.quitting == 1 &&
               strstr(shell.status, "Save changes to Drawing 1?") != NULL,
           "quit with any other word still asks");
    snprintf(shell.command, sizeof shell.command, "c");
    ucad_shell_submit(&shell, &view, &tune, 2.0f, &quitting, 800.0f, 600.0f);
    expect(strcmp(shell.status, "*Cancel*") == 0 && shell.request_quit == 0 && shell.quitting == 0 &&
               quitting.modified && ucad_drawing_model_count(&quitting) == 1,
           "cancel leaves the drawing open");
    snprintf(shell.command, sizeof shell.command, "quit");
    ucad_shell_submit(&shell, &view, &tune, 2.0f, &quitting, 800.0f, 600.0f);
    expect(ucad_shell_key(&shell, UCAD_KEY_ESCAPE, 1) == UCAD_SHELL_HANDLED, "escape cancels quit");
    expect(strcmp(shell.status, "*Cancel*") == 0 && shell.request_quit == 0 && shell.quitting == 0 &&
               ucad_drawing_model_count(&quitting) == 1,
           "escape leaves ucad open");
    quitting.modified = 0;
    snprintf(shell.command, sizeof shell.command, "close");
    ucad_shell_submit(&shell, &view, &tune, 2.0f, &quitting, 800.0f, 600.0f);
    expect(shell.request_quit == 0 && ucad_drawing_model_count(&quitting) == 0,
           "escape ends the quit, so a later close stays in ucad");

    ucad_drawing_free(&quitting);
    ucad_drawing_init(&quitting);
    ucad_shell_init(&shell);
    snprintf(shell.command, sizeof shell.command, "line 0,0 4,0");
    ucad_shell_submit(&shell, &view, &tune, 2.0f, &quitting, 800.0f, 600.0f);
    snprintf(shell.command, sizeof shell.command, "");
    ucad_shell_submit(&shell, &view, &tune, 2.0f, &quitting, 800.0f, 600.0f);
    snprintf(shell.command, sizeof shell.command, "save /tmp/ucad-quit-yes");
    ucad_shell_submit(&shell, &view, &tune, 2.0f, &quitting, 800.0f, 600.0f);
    snprintf(shell.command, sizeof shell.command, "line 4,0 8,0");
    ucad_shell_submit(&shell, &view, &tune, 2.0f, &quitting, 800.0f, 600.0f);
    snprintf(shell.command, sizeof shell.command, "");
    ucad_shell_submit(&shell, &view, &tune, 2.0f, &quitting, 800.0f, 600.0f);
    expect(quitting.modified && ucad_drawing_model_count(&quitting) == 2, "the named drawing has a new line");
    snprintf(shell.command, sizeof shell.command, "quit");
    ucad_shell_submit(&shell, &view, &tune, 2.0f, &quitting, 800.0f, 600.0f);
    expect(strstr(shell.status, "ucad-quit-yes.dxf") != NULL && shell.close_phase == 1 && shell.request_quit == 0,
           "quit names the file it is about to save");
    shell.command[0] = 0;
    ucad_shell_submit(&shell, &view, &tune, 2.0f, &quitting, 800.0f, 600.0f);
    expect(shell.request_quit == 1 && ucad_drawing_model_count(&quitting) == 0, "yes saves and then quits");
    UcadDrawing quit_saved;
    ucad_drawing_init(&quit_saved);
    expect(ucad_dxf_load(&quit_saved, "/tmp/ucad-quit-yes.dxf", error, sizeof error) &&
               ucad_drawing_model_count(&quit_saved) == 2,
           "yes writes the drawing before quitting");
    ucad_drawing_free(&quit_saved);
    ucad_drawing_free(&quitting);

    ucad_drawing_init(&quitting);
    ucad_shell_init(&shell);
    snprintf(shell.command, sizeof shell.command, "line 0,0 1,0");
    ucad_shell_submit(&shell, &view, &tune, 2.0f, &quitting, 800.0f, 600.0f);
    snprintf(shell.command, sizeof shell.command, "");
    ucad_shell_submit(&shell, &view, &tune, 2.0f, &quitting, 800.0f, 600.0f);
    snprintf(shell.command, sizeof shell.command, "save /tmp/ucad-quit-bang");
    ucad_shell_submit(&shell, &view, &tune, 2.0f, &quitting, 800.0f, 600.0f);
    snprintf(shell.command, sizeof shell.command, "line 1,0 2,0");
    ucad_shell_submit(&shell, &view, &tune, 2.0f, &quitting, 800.0f, 600.0f);
    snprintf(shell.command, sizeof shell.command, "");
    ucad_shell_submit(&shell, &view, &tune, 2.0f, &quitting, 800.0f, 600.0f);
    snprintf(shell.command, sizeof shell.command, "quit!");
    ucad_shell_submit(&shell, &view, &tune, 2.0f, &quitting, 800.0f, 600.0f);
    expect(shell.request_quit == 1 && shell.close_phase == 0 && shell.quitting == 0 && quitting.modified &&
               ucad_drawing_model_count(&quitting) == 2,
           "quit! leaves without asking");
    ucad_drawing_init(&quit_saved);
    expect(ucad_dxf_load(&quit_saved, "/tmp/ucad-quit-bang.dxf", error, sizeof error) &&
               ucad_drawing_model_count(&quit_saved) == 1,
           "quit! does not write the new line");
    ucad_drawing_free(&quit_saved);
    ucad_drawing_free(&quitting);

    ucad_drawing_init(&quitting);
    ucad_shell_init(&shell);
    snprintf(shell.command, sizeof shell.command, "line 0,0 1,0");
    ucad_shell_submit(&shell, &view, &tune, 2.0f, &quitting, 800.0f, 600.0f);
    snprintf(shell.command, sizeof shell.command, "");
    ucad_shell_submit(&shell, &view, &tune, 2.0f, &quitting, 800.0f, 600.0f);
    snprintf(shell.command, sizeof shell.command, "save /tmp/ucad-quit-now");
    ucad_shell_submit(&shell, &view, &tune, 2.0f, &quitting, 800.0f, 600.0f);
    snprintf(shell.command, sizeof shell.command, "line 1,0 3,0");
    ucad_shell_submit(&shell, &view, &tune, 2.0f, &quitting, 800.0f, 600.0f);
    snprintf(shell.command, sizeof shell.command, "");
    ucad_shell_submit(&shell, &view, &tune, 2.0f, &quitting, 800.0f, 600.0f);
    snprintf(shell.command, sizeof shell.command, "QUIT NOW");
    ucad_shell_submit(&shell, &view, &tune, 2.0f, &quitting, 800.0f, 600.0f);
    expect(shell.request_quit == 1 && shell.close_phase == 0 && quitting.modified &&
               ucad_drawing_model_count(&quitting) == 2,
           "quit now leaves without asking");
    ucad_drawing_init(&quit_saved);
    expect(ucad_dxf_load(&quit_saved, "/tmp/ucad-quit-now.dxf", error, sizeof error) &&
               ucad_drawing_model_count(&quit_saved) == 1,
           "quit now does not write the new line");
    ucad_drawing_free(&quit_saved);
    snprintf(shell.command, sizeof shell.command, "line");
    ucad_shell_submit(&shell, &view, &tune, 2.0f, &quitting, 800.0f, 600.0f);
    shell.request_quit = 0;
    snprintf(shell.command, sizeof shell.command, "quit");
    ucad_shell_submit(&shell, &view, &tune, 2.0f, &quitting, 800.0f, 600.0f);
    expect(shell.request_quit == 0 && shell.draw_mode == UCAD_DRAW_LINE &&
               strcmp(shell.status, "Point or option keyword required.") == 0,
           "quit during line is a point keyword");
    ucad_shell_key(&shell, UCAD_KEY_ESCAPE, 1);
    snprintf(shell.command, sizeof shell.command, "line");
    ucad_shell_submit(&shell, &view, &tune, 2.0f, &quitting, 800.0f, 600.0f);
    snprintf(shell.command, sizeof shell.command, "qua");
    ucad_shell_submit(&shell, &view, &tune, 2.0f, &quitting, 800.0f, 600.0f);
    expect(shell.request_quit == 0 && shell.osnap_override == UCAD_OSNAP_QUA &&
               strcmp(shell.status, "Quadrant of") == 0,
           "qua during line is still quadrant");
    ucad_shell_key(&shell, UCAD_KEY_ESCAPE, 1);
    ucad_shell_init(&shell);
    ucad_shell_text(&shell, 'q');
    {
        char ghost[32];
        ucad_shell_completion(&shell, &view, &tune, 2.0f, NULL, ghost, sizeof ghost);
        expect(strcmp(ghost, "uit") == 0, "q completes to quit");
    }
    expect(ucad_shell_key(&shell, UCAD_KEY_TAB, 1) == UCAD_SHELL_HANDLED && strcmp(shell.command, "quit ") == 0,
           "tab completes quit");
    ucad_drawing_free(&quitting);

    expect(write_text("/tmp/ucad-quit-keep.dxf",
                      "0\nSECTION\n2\nENTITIES\n0\nLINE\n8\n0\n10\n0\n20\n0\n11\n2\n21\n0\n0\nENDSEC\n0\nEOF\n"),
           "write quit keep");
    UcadDocs quit_docs;
    ucad_docs_init(&quit_docs, 16.0);
    ucad_shell_init(&shell);
    shell.docs = &quit_docs;
    snprintf(shell.command, sizeof shell.command, "line 0,0 5,0");
    ucad_shell_submit(&shell, &quit_docs.items[0].view, &tune, 2.0f, &quit_docs.items[0].drawing, 800.0f, 600.0f);
    snprintf(shell.command, sizeof shell.command, "");
    ucad_shell_submit(&shell, &quit_docs.items[0].view, &tune, 2.0f, &quit_docs.items[0].drawing, 800.0f, 600.0f);
    snprintf(shell.command, sizeof shell.command, "open /tmp/ucad-quit-keep.dxf");
    ucad_shell_submit(&shell, &quit_docs.items[quit_docs.active].view, &tune, 2.0f, &quit_docs.items[quit_docs.active].drawing,
                      800.0f, 600.0f);
    snprintf(shell.command, sizeof shell.command, "new");
    ucad_shell_submit(&shell, &quit_docs.items[quit_docs.active].view, &tune, 2.0f, &quit_docs.items[quit_docs.active].drawing,
                      800.0f, 600.0f);
    snprintf(shell.command, sizeof shell.command, "line 0,1 4,1");
    ucad_shell_submit(&shell, &quit_docs.items[quit_docs.active].view, &tune, 2.0f, &quit_docs.items[quit_docs.active].drawing,
                      800.0f, 600.0f);
    snprintf(shell.command, sizeof shell.command, "");
    ucad_shell_submit(&shell, &quit_docs.items[quit_docs.active].view, &tune, 2.0f, &quit_docs.items[quit_docs.active].drawing,
                      800.0f, 600.0f);
    expect(quit_docs.count == 3 && quit_docs.items[0].drawing.modified && !quit_docs.items[1].drawing.modified &&
               quit_docs.items[2].drawing.modified && strcmp(quit_docs.items[1].drawing.name, "ucad-quit-keep.dxf") == 0 &&
               strcmp(quit_docs.items[2].drawing.name, "untitled") == 0,
           "quit starts with two changed drawings and one saved drawing");
    snprintf(shell.command, sizeof shell.command, "quit");
    ucad_shell_submit(&shell, &quit_docs.items[quit_docs.active].view, &tune, 2.0f,
                      &quit_docs.items[quit_docs.active].drawing, 800.0f, 600.0f);
    expect(shell.close_phase == 1 && shell.request_quit == 0 && quit_docs.active == 0 && quit_docs.count == 3 &&
               strstr(shell.status, "Save changes to Drawing 1?") != NULL,
           "quit asks about the first changed drawing");
    snprintf(shell.command, sizeof shell.command, "n");
    ucad_shell_submit(&shell, &quit_docs.items[quit_docs.active].view, &tune, 2.0f,
                      &quit_docs.items[quit_docs.active].drawing, 800.0f, 600.0f);
    expect(shell.close_phase == 1 && shell.request_quit == 0 && quit_docs.count == 2 && quit_docs.active == 1 &&
               !quit_docs.items[0].drawing.modified && quit_docs.items[1].drawing.modified &&
               strcmp(quit_docs.items[0].drawing.name, "ucad-quit-keep.dxf") == 0 &&
               strstr(shell.status, "Save changes to untitled?") != NULL,
           "no discards that drawing and asks about the next changed one");
    snprintf(shell.command, sizeof shell.command, "cancel");
    ucad_shell_submit(&shell, &quit_docs.items[quit_docs.active].view, &tune, 2.0f,
                      &quit_docs.items[quit_docs.active].drawing, 800.0f, 600.0f);
    expect(strcmp(shell.status, "*Cancel*") == 0 && shell.request_quit == 0 && shell.quitting == 0 &&
               quit_docs.count == 2 && quit_docs.items[1].drawing.modified &&
               ucad_drawing_model_count(&quit_docs.items[0].drawing) == 1,
           "cancel stops the quit and keeps the remaining drawings");
    snprintf(shell.command, sizeof shell.command, "quit now");
    ucad_shell_submit(&shell, &quit_docs.items[quit_docs.active].view, &tune, 2.0f,
                      &quit_docs.items[quit_docs.active].drawing, 800.0f, 600.0f);
    expect(shell.request_quit == 1 && shell.close_phase == 0 && quit_docs.count == 2 &&
               quit_docs.items[1].drawing.modified && ucad_drawing_model_count(&quit_docs.items[0].drawing) == 1,
           "quit now skips the remaining prompt");
    ucad_docs_free(&quit_docs);
    remove("/tmp/ucad-quit-yes.dxf");
    remove("/tmp/ucad-quit-bang.dxf");
    remove("/tmp/ucad-quit-now.dxf");
    remove("/tmp/ucad-quit-keep.dxf");
}

static int same_rgb(UcadColor color, unsigned rgb)
{
    float r = ucad_srgb_to_linear(((rgb >> 16) & 255) / 255.0f);
    float g = ucad_srgb_to_linear(((rgb >> 8) & 255) / 255.0f);
    float b = ucad_srgb_to_linear((rgb & 255) / 255.0f);
    return fabsf(color.r - r) < 0.002f && fabsf(color.g - g) < 0.002f && fabsf(color.b - b) < 0.002f;
}

static void test_layers(void)
{
    char label[64];
    ucad_layer_label("Layer 0", label, sizeof label);
    expect(strcmp(label, "Layer 0") == 0, "a short layer name is kept");
    ucad_layer_label("ABCDEFGHIJKLM", label, sizeof label);
    expect(strcmp(label, "ABCDEFGHIJKLM") == 0, "thirteen characters are not truncated");
    ucad_layer_label("ABCDEFGHIJKLMN", label, sizeof label);
    expect(strcmp(label, "ABCDEFGHIJKLM...") == 0, "a longer name keeps thirteen characters and an ellipsis");

    UcadDrawing drawing;
    ucad_drawing_init(&drawing);
    expect(drawing.layer_count == 1 && strcmp(drawing.layers[0].name, "0") == 0 && drawing.current_layer == 0 &&
               drawing.layers[0].color == 7 && !drawing.layers[0].off && !drawing.modified,
           "a new drawing starts on layer 0");
    int first = ucad_layer_add(&drawing);
    int second = ucad_layer_add(&drawing);
    int third = ucad_layer_add(&drawing);
    expect(first == 1 && second == 2 && third == 3, "new layers append");
    expect(strcmp(drawing.layers[1].name, "Layer 1") == 0 && strcmp(drawing.layers[2].name, "Layer 2") == 0 &&
               strcmp(drawing.layers[3].name, "Layer 3") == 0,
           "new layers are named Layer 1, Layer 2, Layer 3");
    expect(ucad_layer_remove(&drawing, 2) == 1, "an empty layer can be deleted");
    expect(drawing.layer_count == 3 && strcmp(drawing.layers[0].name, "0") == 0 &&
               strcmp(drawing.layers[1].name, "Layer 1") == 0 && strcmp(drawing.layers[2].name, "Layer 3") == 0,
           "deleting a layer shifts the list and keeps the other names");
    int next = ucad_layer_add(&drawing);
    expect(next == 3 && strcmp(drawing.layers[3].name, "Layer 4") == 0,
           "the next layer continues past the highest Layer N");
    int layer2 = -1;
    for (int i = 0; i < drawing.layer_count; i++) {
        if (strcmp(drawing.layers[i].name, "Layer 3") == 0) {
            layer2 = i;
        }
    }
    ucad_layer_set_current(&drawing, layer2);
    expect(ucad_drawing_add_line(&drawing, 0.0, 0.0, 5.0, 0.0) && drawing.entities[0].layer == layer2,
           "a new line is created on the active layer");
    int before = drawing.entities[0].layer;
    expect(ucad_layer_remove(&drawing, 1) == 1, "an empty layer below the active one can be deleted");
    expect(drawing.entities[0].layer == before - 1 &&
               strcmp(drawing.layers[drawing.entities[0].layer].name, "Layer 3") == 0,
           "entities follow the layer and the name stays Layer 3");
    int used = drawing.entities[0].layer;
    int count_before = drawing.layer_count;
    expect(ucad_layer_remove(&drawing, used) == -1 && drawing.layer_count == count_before &&
               strcmp(drawing.layers[used].name, "Layer 3") == 0,
           "a layer with objects stays");
    expect(ucad_layer_remove(&drawing, drawing.layer_count - 1) == 1, "an empty layer at the end can be deleted");
    expect(ucad_layer_remove(&drawing, 0) == 1 && drawing.layer_count == 1 &&
               strcmp(drawing.layers[0].name, "Layer 3") == 0 && drawing.entities[0].layer == 0,
           "deleting layer 0 shifts the named layer up");
    expect(ucad_layer_remove(&drawing, 0) == 0 && drawing.layer_count == 1, "the only layer cannot be deleted");

    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    expect(ucad_layer_add(&drawing) == 1, "a layer for renaming");
    expect(ucad_layer_rename(&drawing, 1, "Walls") == 1 && strcmp(drawing.layers[1].name, "Walls") == 0 &&
               strcmp(drawing.layers[0].name, "0") == 0,
           "renaming one layer leaves the others");
    expect(ucad_layer_add(&drawing) == 2, "a second new layer");
    expect(ucad_layer_rename(&drawing, 2, "walls") == -1 && strcmp(drawing.layers[1].name, "Walls") == 0 &&
               strcmp(drawing.layers[2].name, "Layer 1") == 0,
           "layer names are case-insensitive");
    expect(ucad_layer_rename(&drawing, 1, "  ") == 0 && ucad_layer_rename(&drawing, 1, "Bad/Name") == 0,
           "an empty or illegal layer name is rejected");
    ucad_layer_set_off(&drawing, 1, 1);
    ucad_layer_set_color(&drawing, 1, 1);
    ucad_layer_set_current(&drawing, 1);
    expect(ucad_layer_set_ltype(&drawing, 1, "dashed") == 1 && drawing.layers[1].ltype >= 0 &&
               strcmp(drawing.layers[1].ltype_name, "DASHED") == 0,
           "dashed is a layer default");
    expect(ucad_layer_set_lineweight(&drawing, 1, 50) == 1 && drawing.layers[1].lineweight == 50,
           "0.50 mm is a layer default");
    drawing.modified = 0;
    expect(ucad_layer_set_ltype(&drawing, 1, "dash") == 1 && !drawing.modified,
           "the same linetype does not dirty the drawing");
    expect(ucad_layer_set_ltype(&drawing, 1, "no-such") == 0 && !drawing.modified, "an unknown linetype is rejected");
    expect(ucad_layer_set_lineweight(&drawing, 1, 27) == 0 && drawing.layers[1].lineweight == 50,
           "a nonstandard lineweight is rejected");
    char error[256];
    int unwritten = 0;
    expect(ucad_dxf_save(&drawing, "/tmp/ucad-layers.dxf", &unwritten, error, sizeof error), "the layer table saves");
    UcadDrawing loaded;
    ucad_drawing_init(&loaded);
    expect(ucad_dxf_load(&loaded, "/tmp/ucad-layers.dxf", error, sizeof error), "the layer table loads");
    int walls = -1;
    for (int i = 0; i < loaded.layer_count; i++) {
        if (strcmp(loaded.layers[i].name, "Walls") == 0) {
            walls = i;
        }
    }
    expect(walls > 0 && loaded.layers[walls].off && loaded.layers[walls].color == 1 && loaded.current_layer == walls &&
               strcmp(loaded.layers[0].name, "0") == 0 && strcmp(loaded.layers[walls].ltype_name, "DASHED") == 0 &&
               loaded.layers[walls].ltype >= 0 && loaded.layers[walls].lineweight == 50,
           "off, color, linetype, lineweight, and the active layer survive");
    expect(ucad_drawing_add_line(&loaded, 0.0, 0.0, 10.0, 0.0) && loaded.entities[0].ltype == -1 &&
               loaded.entities[0].weight == -1,
           "a new line keeps the layer linetype and lineweight");
    loaded.entities[0].layer = walls;
    ucad_layer_set_off(&loaded, walls, 0);
    UcadView stroke_view;
    ucad_view_init(&stroke_view, 10.0);
    UcadViewport stroke_vp = {0.0f, 0.0f, 400.0f, 300.0f};
    UcadFrame stroke;
    memset(&stroke, 0, sizeof stroke);
    ucad_drawing_draw(&stroke, &stroke_view, stroke_vp, &loaded);
    expect(stroke.line_count >= 2 && stroke.tri_count == 0, "a dashed layer default breaks the stroke");
    ucad_frame_free(&stroke);
    expect(ucad_layer_set_ltype(&loaded, walls, "continuous") == 1, "continuous clears the pattern");
    memset(&stroke, 0, sizeof stroke);
    ucad_drawing_draw(&stroke, &stroke_view, stroke_vp, &loaded);
    expect(stroke.line_count == 1 && stroke.tri_count == 0, "continuous is one hairline");
    ucad_frame_free(&stroke);
    loaded.lwdisplay = 1;
    expect(ucad_layer_set_lineweight(&loaded, walls, 50) == 1, "the loaded layer can take a lineweight");
    memset(&stroke, 0, sizeof stroke);
    ucad_drawing_draw(&stroke, &stroke_view, stroke_vp, &loaded);
    expect(stroke.line_count == 0 && stroke.tri_count == 26, "the layer lineweight is drawn when display is on");
    ucad_frame_free(&stroke);
    ucad_drawing_free(&loaded);
    ucad_drawing_free(&drawing);
    remove("/tmp/ucad-layers.dxf");

    UcadShell shell;
    UcadView view;
    UcadTuning tune;
    ucad_shell_init(&shell);
    ucad_view_init(&view, 16.0);
    ucad_tuning_default(&tune);
    ucad_shell_text(&shell, 'l');
    char ghost[80];
    ucad_shell_completion(&shell, &view, &tune, 1.0f, NULL, ghost, sizeof ghost);
    expect(strcmp(ghost, "ine <x,y>: ") == 0, "l still completes to line");
    expect(ucad_shell_key(&shell, UCAD_KEY_TAB, 1) == UCAD_SHELL_HANDLED, "tab on l is handled");
    expect(strcmp(shell.command, "line ") == 0, "tab on l writes line");
    ucad_shell_key(&shell, UCAD_KEY_ESCAPE, 1);
    ucad_shell_text(&shell, 'l');
    ucad_shell_text(&shell, 'a');
    ucad_shell_completion(&shell, &view, &tune, 1.0f, NULL, ghost, sizeof ghost);
    expect(strcmp(ghost, "yer") == 0, "la completes to layer");
    ucad_shell_key(&shell, UCAD_KEY_ESCAPE, 1);
    ucad_shell_text(&shell, 'l');
    ucad_shell_text(&shell, 'a');
    ucad_shell_text(&shell, 'y');
    ucad_shell_completion(&shell, &view, &tune, 1.0f, NULL, ghost, sizeof ghost);
    expect(strcmp(ghost, "er") == 0, "lay still completes to layer");
    ucad_shell_text(&shell, 'd');
    ucad_shell_completion(&shell, &view, &tune, 1.0f, NULL, ghost, sizeof ghost);
    expect(strcmp(ghost, "el <name>: ") == 0, "layd completes to laydel");
    expect(ucad_shell_key(&shell, UCAD_KEY_TAB, 1) == UCAD_SHELL_HANDLED, "tab on layd is handled");
    expect(strcmp(shell.command, "laydel ") == 0, "tab on layd writes laydel");
    ucad_shell_key(&shell, UCAD_KEY_ESCAPE, 1);
    ucad_drawing_init(&drawing);
    snprintf(shell.command, sizeof shell.command, "la");
    shell.command_len = 2;
    ucad_shell_submit(&shell, &view, &tune, 1.0f, &drawing, 800.0f, 600.0f);
    expect(shell.card_count == 1 && shell.cards[0] == UCAD_CARD_LAYERS && strcmp(shell.status, "Layers") == 0,
           "la opens the layer manager");
    snprintf(shell.command, sizeof shell.command, "LAYER");
    shell.command_len = 5;
    ucad_shell_submit(&shell, &view, &tune, 1.0f, &drawing, 800.0f, 600.0f);
    expect(shell.card_count == 1 && shell.cards[0] == UCAD_CARD_LAYERS, "layer does not add a second card");
    ucad_shell_text(&shell, 'l');
    ucad_shell_text(&shell, 't');
    ucad_shell_completion(&shell, &view, &tune, 1.0f, &drawing, ghost, sizeof ghost);
    expect(strcmp(ghost, "ype <Continuous>: ") == 0, "lt completes to ltype");
    expect(ucad_shell_key(&shell, UCAD_KEY_TAB, 1) == UCAD_SHELL_HANDLED && strcmp(shell.command, "ltype ") == 0,
           "tab on lt writes ltype");
    ucad_shell_key(&shell, UCAD_KEY_ESCAPE, 1);
    ucad_shell_text(&shell, 'l');
    ucad_shell_text(&shell, 'w');
    ucad_shell_completion(&shell, &view, &tune, 1.0f, &drawing, ghost, sizeof ghost);
    expect(strcmp(ghost, "eight <Default>: ") == 0, "lw completes to lweight");
    ucad_shell_key(&shell, UCAD_KEY_ESCAPE, 1);
    snprintf(shell.command, sizeof shell.command, "help");
    shell.command_len = 4;
    ucad_shell_submit(&shell, &view, &tune, 1.0f, &drawing, 800.0f, 600.0f);
    expect(strstr(shell.status, " layer ") != NULL && strstr(shell.status, "laydel <name>") != NULL &&
               strlen(shell.status) + 1 < sizeof shell.status,
           "help lists layer and laydel and still fits");

    expect(ucad_layer_add(&drawing) == 1 && ucad_layer_add(&drawing) == 2, "two rows for the manager");
    ucad_shell_show_layers(&shell, &drawing);
    float width_before = ucad_panel_width(&shell, &drawing, 1000.0f, 800.0f, 1.0f);
    expect(ucad_layer_rename(&drawing, 2, "ABCDEFGHIJKLMNOPQRSTUVWXYZ") == 1, "a long layer name is stored whole");
    float width_after = ucad_panel_width(&shell, &drawing, 1000.0f, 800.0f, 1.0f);
    expect(near(width_before, width_after), "a long name does not widen the column");
    ucad_layer_set_current(&drawing, 2);
    ucad_layer_set_color(&drawing, 2, 1);
    ucad_layer_set_off(&drawing, 0, 1);
    shell.layer_row = 0;
    UcadLayout layout;
    ucad_layout_build(&layout, 1000.0f, 800.0f, 1.0f, 0, width_after);
    UcadPanelGeom geom;
    ucad_panel_geometry(&shell, &layout, &drawing, &geom);
    int card_index = -1;
    for (int i = 0; i < geom.ncard; i++) {
        if (geom.cards[i].kind == UCAD_CARD_LAYERS) {
            card_index = i;
        }
    }
    expect(card_index == 0 && near(geom.cards[0].y, geom.y + geom.header + ucad_chrome_gap(1.0f)),
           "the layer card keeps the gap under the bar");
    UcadLayerBoxes boxes;
    ucad_layer_boxes(1.0f, geom.cards[0].x, &boxes);
    float row0 = geom.cards[0].y + boxes.pad + boxes.row_h;
    float row2 = row0 + 2.0f * boxes.row_h;
    UcadPanelHit hit;
    expect(ucad_panel_hit(&shell, &layout, &drawing, boxes.active_x + 2.0f, row2 + 2.0f, &hit) &&
               hit.action == UCAD_PANEL_LAYER && hit.part == UCAD_LAYER_ACTIVE && hit.row == 2,
           "the active column is a click target left of the name");
    expect(boxes.name_x > boxes.active_x, "the name sits to the right of the active column");
    expect(ucad_panel_hit(&shell, &layout, &drawing, boxes.bulb_x + 2.0f, row0 + 2.0f, &hit) &&
               hit.part == UCAD_LAYER_BULB && hit.row == 0,
           "the bulb is a click target");
    ucad_layer_click(&shell, &drawing, &layout, &hit, 5.0);
    expect(!drawing.layers[0].off && shell.layer_row == 0, "the bulb toggles visibility and selects the row");
    ucad_layer_set_off(&drawing, 0, 1);
    float title_y = geom.cards[0].y + boxes.pad;
    expect(ucad_panel_hit(&shell, &layout, &drawing, boxes.add_x + 2.0f, title_y + 2.0f, &hit) &&
               hit.part == UCAD_LAYER_ADD && hit.row < 0,
           "plus on the title adds a layer");
    int before_add = drawing.layer_count;
    ucad_layer_click(&shell, &drawing, &layout, &hit, 6.0);
    expect(drawing.layer_count == before_add + 1 && strcmp(drawing.layers[drawing.layer_count - 1].name, "Layer 2") == 0,
           "plus appends the next Layer name");
    expect(strcmp(drawing.layers[2].name, "ABCDEFGHIJKLMNOPQRSTUVWXYZ") == 0, "adding a layer does not rename the others");
    int added = drawing.layer_count - 1;
    expect(shell.layer_row == added, "plus selects the new layer");
    ucad_panel_geometry(&shell, &layout, &drawing, &geom);
    title_y = geom.cards[0].y + boxes.pad;
    expect(ucad_panel_hit(&shell, &layout, &drawing, boxes.remove_x + 2.0f, title_y + 2.0f, &hit) &&
               hit.part == UCAD_LAYER_REMOVE && hit.row == added,
           "minus on the title targets the highlighted layer");
    ucad_layer_click(&shell, &drawing, &layout, &hit, 7.0);
    expect(drawing.layer_count == before_add && strcmp(drawing.layers[2].name, "ABCDEFGHIJKLMNOPQRSTUVWXYZ") == 0,
           "minus shifts the list without renaming");

    ucad_panel_geometry(&shell, &layout, &drawing, &geom);
    row0 = geom.cards[0].y + boxes.pad + boxes.row_h;
    expect(ucad_panel_hit(&shell, &layout, &drawing, boxes.name_x + 4.0f, row0 + 4.0f, &hit) &&
               hit.part == UCAD_LAYER_NAME && hit.row == 0,
           "the name is a click target");
    ucad_layer_click(&shell, &drawing, &layout, &hit, 10.0);
    expect(!shell.layer_edit, "one click selects the layer");
    ucad_layer_click(&shell, &drawing, &layout, &hit, 10.2);
    expect(shell.layer_edit && strcmp(shell.layer_text, "0") == 0, "a double click renames the layer");
    snprintf(shell.last_command, sizeof shell.last_command, "zoom");
    shell.last_len = 4;
    expect(ucad_layer_input(&shell, &drawing, UCAD_KEY_BACKSPACE, 0, 0) == 1, "backspace edits the name");
    expect(ucad_layer_input(&shell, &drawing, 0, 'A', 1) == 1, "typing edits the name");
    expect(strcmp(shell.layer_text, "A") == 0, "the name buffer is A");
    expect(ucad_layer_input(&shell, &drawing, UCAD_KEY_RETURN, 0, 0) == 1, "enter commits the name");
    expect(!shell.layer_edit && strcmp(drawing.layers[0].name, "A") == 0 && strcmp(shell.last_command, "zoom") == 0,
           "enter renames the layer and does not repeat the last command");
    ucad_layer_click(&shell, &drawing, &layout, &hit, 12.0);
    ucad_layer_click(&shell, &drawing, &layout, &hit, 12.2);
    expect(shell.layer_edit, "the name can be edited again");
    expect(ucad_layer_input(&shell, &drawing, UCAD_KEY_ESCAPE, 0, 0) == 1 && !shell.layer_edit &&
               strcmp(drawing.layers[0].name, "A") == 0,
           "escape cancels the rename");

    row2 = row0 + 2.0f * boxes.row_h;
    expect(ucad_panel_hit(&shell, &layout, &drawing, boxes.swatch_x + 2.0f, row2 + 4.0f, &hit) &&
               hit.part == UCAD_LAYER_COLOR && hit.row == 2,
           "the swatch opens the palette");
    ucad_layer_click(&shell, &drawing, &layout, &hit, 13.0);
    expect(shell.palette_on && shell.palette_layer == 2, "the color palette is open");
    ucad_panel_geometry(&shell, &layout, &drawing, &geom);
    float cell_x = 0.0f;
    float cell_y = 0.0f;
    float cell_s = 0.0f;
    expect(geom.palette && ucad_palette_cell(&geom, 5, &cell_x, &cell_y, &cell_s), "the palette has a blue cell");
    expect(ucad_panel_hit(&shell, &layout, &drawing, cell_x + cell_s * 0.5f, cell_y + cell_s * 0.5f, &hit) &&
               hit.part == UCAD_LAYER_SWATCH && hit.value == 5,
           "a palette cell is a click target");
    ucad_layer_click(&shell, &drawing, &layout, &hit, 13.2);
    expect(!shell.palette_on && drawing.layers[2].color == 5, "the palette sets the layer color");
    int red = 0;
    int green = 0;
    int blue = 0;
    ucad_aci_rgb(5, &red, &green, &blue);
    expect(red == 0 && green == 0 && blue == 255, "ACI 5 is blue");

    expect(ucad_panel_hit(&shell, &layout, &drawing, boxes.ltype_x + 4.0f, row2 + 4.0f, &hit) &&
               hit.part == UCAD_LAYER_LTYPE && hit.row == 2,
           "the linetype column is a click target");
    ucad_layer_click(&shell, &drawing, &layout, &hit, 14.0);
    expect(shell.palette_on == 2 && shell.palette_layer == 2, "the linetype list is open");
    ucad_panel_geometry(&shell, &layout, &drawing, &geom);
    expect(geom.pal_kind == 2 && geom.pal_rows >= 3, "the linetype list has the built-in patterns");
    expect(ucad_panel_hit(&shell, &layout, &drawing, geom.pal_grid_x + 8.0f, geom.pal_grid_y + geom.pal_cell + 2.0f,
                          &hit) &&
               hit.part == UCAD_LAYER_CHOICE && hit.value == 1,
           "the dashed row is a choice");
    ucad_layer_click(&shell, &drawing, &layout, &hit, 14.2);
    expect(!shell.palette_on && strcmp(drawing.layers[2].ltype_name, "DASHED") == 0,
           "the list sets the layer linetype");
    expect(ucad_panel_hit(&shell, &layout, &drawing, boxes.weight_x + 4.0f, row2 + 4.0f, &hit) &&
               hit.part == UCAD_LAYER_LWEIGHT && hit.row == 2,
           "the lineweight column is a click target");
    ucad_layer_click(&shell, &drawing, &layout, &hit, 14.4);
    expect(shell.palette_on == 3, "the lineweight list is open");
    ucad_panel_geometry(&shell, &layout, &drawing, &geom);
    int weight_row = ucad_lineweight_choice_selected(&drawing, 2);
    expect(weight_row == 0 && geom.pal_rows >= 25, "default is the first lineweight");
    int half_mm = -1;
    for (int i = 0; i < geom.pal_rows; i++) {
        char label[64];
        ucad_lineweight_choice_text(&drawing, 2, i, label, sizeof label);
        if (strcmp(label, "0.50 mm") == 0) {
            half_mm = i;
        }
    }
    expect(half_mm > 0, "0.50 mm is one of the standard weights");
    expect(ucad_panel_hit(&shell, &layout, &drawing, geom.pal_grid_x + 8.0f,
                          geom.pal_grid_y + (float)half_mm * geom.pal_cell + 2.0f, &hit) &&
               hit.part == UCAD_LAYER_CHOICE && hit.value == half_mm,
           "a lineweight row is a choice");
    ucad_layer_click(&shell, &drawing, &layout, &hit, 14.6);
    expect(!shell.palette_on && drawing.layers[2].lineweight == 50, "the list sets the layer lineweight");
    ucad_layer_set_current(&drawing, 2);
    snprintf(shell.command, sizeof shell.command, "ltype dotted");
    shell.command_len = (int)strlen(shell.command);
    ucad_shell_submit(&shell, &view, &tune, 1.0f, &drawing, 800.0f, 600.0f);
    expect(strcmp(shell.status, "Linetype Dotted") == 0 && strcmp(drawing.layers[2].ltype_name, "DOT") == 0,
           "ltype sets the current layer");
    snprintf(shell.command, sizeof shell.command, "lweight default");
    shell.command_len = (int)strlen(shell.command);
    ucad_shell_submit(&shell, &view, &tune, 1.0f, &drawing, 800.0f, 600.0f);
    expect(strcmp(shell.status, "Lineweight Default") == 0 && drawing.layers[2].lineweight == -3,
           "lweight default restores the layer default");
    snprintf(shell.command, sizeof shell.command, "linetype continuous");
    shell.command_len = (int)strlen(shell.command);
    ucad_shell_submit(&shell, &view, &tune, 1.0f, &drawing, 800.0f, 600.0f);
    expect(strcmp(shell.status, "Linetype Continuous") == 0 && drawing.layers[2].ltype < 0,
           "linetype is the long name");

    ucad_shell_show_style(&shell);
    ucad_panel_geometry(&shell, &layout, &drawing, &geom);
    expect(geom.ncard == 2, "style and layers can both be open");
    expect(ucad_panel_hit(&shell, &layout, &drawing, geom.cards[1].row_x + 8.0f, geom.cards[1].row_y + 2.0f, &hit) &&
               hit.action == UCAD_PANEL_LINEWEIGHT,
           "the style row still toggles lineweights");

    UcadFrame frame;
    memset(&frame, 0, sizeof frame);
    UcadJobs *jobs = ucad_jobs_create(0);
    expect(jobs != NULL, "layer card jobs");
    if (jobs) {
        shell.layer_row = 0;
        shell.palette_on = 0;
        ucad_layer_set_color(&drawing, 2, 1);
        ucad_layer_set_off(&drawing, 0, 1);
        ucad_layer_set_off(&drawing, 2, 0);
        ucad_layer_set_current(&drawing, 2);
        ucad_scene_build(&frame, jobs, &view, &layout, &shell, &tune, 0.0, 0.0, 0, 60.0, "test", &drawing);
        ucad_panel_geometry(&shell, &layout, &drawing, &geom);
        ucad_layer_boxes(1.0f, geom.cards[0].x, &boxes);
        row0 = geom.cards[0].y + boxes.pad + boxes.row_h;
        title_y = geom.cards[0].y + boxes.pad;
        row2 = row0 + 2.0f * boxes.row_h;
        int highlight = 0;
        int swatch = 0;
        int plus = 0;
        for (int i = 0; i < frame.rect_count; i++) {
            UcadRect rect = frame.rects[i];
            if (same_rgb(rect.color, 0x3C3C3C) && rect.x >= geom.cards[0].x && rect.y >= row0 - 1.0f &&
                rect.y < row0 + boxes.row_h && rect.w > geom.cards[0].w * 0.5f) {
                highlight++;
            }
            if (same_rgb(rect.color, 0xFF0000) && rect.x >= boxes.swatch_x - 1.0f &&
                rect.x < boxes.swatch_x + boxes.swatch_s && rect.y >= row2 && rect.y < row2 + boxes.row_h) {
                swatch++;
            }
            if (same_rgb(rect.color, 0x6A6A6A) && rect.x >= boxes.add_x && rect.x < boxes.add_x + boxes.add_w &&
                rect.y >= title_y && rect.y < title_y + boxes.row_h) {
                plus++;
            }
        }
        expect(highlight == 1, "the selected layer row uses the theme highlight");
        expect(swatch == 1, "the color column shows a filled swatch");
        expect(plus >= 1, "plus is a dark gray icon");
        int blue_x = 0;
        int bulb_lines = 0;
        for (int i = frame.chrome_line; i < frame.line_count; i++) {
            UcadLine line = frame.lines[i];
            float min_x = line.x0 < line.x1 ? line.x0 : line.x1;
            float max_x = line.x0 > line.x1 ? line.x0 : line.x1;
            float min_y = line.y0 < line.y1 ? line.y0 : line.y1;
            float max_y = line.y0 > line.y1 ? line.y0 : line.y1;
            if (same_rgb(line.color, 0x007ACC) && min_x >= boxes.active_x - 1.0f &&
                max_x <= boxes.active_x + boxes.active_w + 1.0f && min_y >= row2 && max_y <= row2 + boxes.row_h) {
                blue_x++;
            }
            if (same_rgb(line.color, 0x9A9A9A) && min_x >= boxes.bulb_x - 1.0f &&
                max_x <= boxes.bulb_x + boxes.bulb_w + 1.0f && min_y >= row0 && max_y <= row0 + boxes.row_h) {
                bulb_lines++;
            }
        }
        expect(blue_x == 2, "the active layer shows a blue X");
        expect(bulb_lines >= 8, "an off layer shows an outline bulb");
        int bulb_on = 0;
        int bulb_off = 0;
        for (int i = frame.chrome_tri; i < frame.tri_count; i++) {
            UcadTri tri = frame.tris[i];
            if (!same_rgb(tri.color, 0x9A9A9A)) {
                continue;
            }
            float mx = (tri.x0 + tri.x1 + tri.x2) / 3.0f;
            float my = (tri.y0 + tri.y1 + tri.y2) / 3.0f;
            if (mx >= boxes.bulb_x && mx < boxes.bulb_x + boxes.bulb_w && my >= row2 && my < row2 + boxes.row_h) {
                bulb_on++;
            }
            if (mx >= boxes.bulb_x && mx < boxes.bulb_x + boxes.bulb_w && my >= row0 && my < row0 + boxes.row_h) {
                bulb_off++;
            }
        }
        expect(bulb_on >= 6 && bulb_off == 0, "an on layer shows a filled bulb and an off layer does not");
        int name_glyphs = 0;
        int hex_glyphs = 0;
        for (int i = 0; i < frame.glyph_count; i++) {
            UcadGlyph glyph = frame.glyphs[i];
            if (glyph.x >= boxes.name_x - 1.0f && glyph.x < boxes.name_x + boxes.name_w && glyph.y >= row2 - 1.0f &&
                glyph.y < row2 + boxes.text_h) {
                name_glyphs++;
            }
            if (glyph.x >= boxes.hex_x - 1.0f && glyph.x < boxes.hex_x + boxes.hex_w + 2.0f &&
                glyph.y >= row2 - 1.0f && glyph.y < row2 + boxes.row_h && same_rgb(glyph.color, 0x8A8A8A)) {
                hex_glyphs++;
            }
        }
        expect(name_glyphs == 16, "the manager draws thirteen characters and an ellipsis");
        expect(hex_glyphs >= 7, "the swatch is followed by a smaller hex code");
        int type_glyphs = 0;
        int weight_glyphs = 0;
        for (int i = 0; i < frame.glyph_count; i++) {
            UcadGlyph glyph = frame.glyphs[i];
            if (!same_rgb(glyph.color, 0x8A8A8A) || glyph.y < row2 - 1.0f || glyph.y >= row2 + boxes.row_h) {
                continue;
            }
            if (glyph.x >= boxes.ltype_x - 1.0f && glyph.x < boxes.ltype_x + boxes.ltype_w) {
                type_glyphs++;
            }
            if (glyph.x >= boxes.weight_x - 1.0f && glyph.x < boxes.weight_x + boxes.weight_w) {
                weight_glyphs++;
            }
        }
        expect(type_glyphs >= 8 && weight_glyphs >= 5, "the row shows the linetype and lineweight defaults");
        ucad_frame_free(&frame);
        ucad_jobs_destroy(jobs);
    }

    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    expect(ucad_layer_add(&drawing) == 1 && ucad_layer_add(&drawing) == 2 &&
               strcmp(drawing.layers[1].name, "Layer 1") == 0 && strcmp(drawing.layers[2].name, "Layer 2") == 0,
           "laydel sees Layer 1 and Layer 2");
    ucad_layer_set_current(&drawing, 1);
    expect(ucad_drawing_add_line(&drawing, 0.0, 0.0, 2.0, 0.0) && drawing.entities[0].layer == 1,
           "laydel's line is on Layer 1");
    drawing.entities[0].block_owned = 1;
    expect(ucad_layer_has_objects(&drawing, 1) == 1, "a block-owned object counts as layer content");
    snprintf(shell.command, sizeof shell.command, "laydel Layer 1");
    ucad_shell_submit(&shell, &view, &tune, 1.0f, &drawing, 800.0f, 600.0f);
    expect(shell.layer_delete_phase == 2 && drawing.layer_count == 3 && drawing.entities[0].kind != UCAD_ENT_NONE &&
               strstr(shell.status, "Delete layer \"Layer 1\"") != NULL,
           "laydel asks before deleting a layer with objects");
    snprintf(shell.last_command, sizeof shell.last_command, "zoom");
    shell.last_len = 4;
    snprintf(shell.command, sizeof shell.command, "n");
    ucad_shell_submit(&shell, &view, &tune, 1.0f, &drawing, 800.0f, 600.0f);
    expect(shell.layer_delete_phase == 0 && drawing.layer_count == 3 && strcmp(shell.status, "*Cancel*") == 0 &&
               strcmp(shell.last_command, "zoom") == 0,
           "no keeps the layer and does not replace the last command");
    shell.layer_row = 2;
    ucad_shell_show_layers(&shell, &drawing);
    ucad_layout_build(&layout, 1000.0f, 800.0f, 1.0f, 0, ucad_panel_width(&shell, &drawing, 1000.0f, 800.0f, 1.0f));
    ucad_panel_geometry(&shell, &layout, &drawing, &geom);
    ucad_layer_boxes(1.0f, geom.cards[0].x, &boxes);
    title_y = geom.cards[0].y + boxes.pad;
    expect(ucad_panel_hit(&shell, &layout, &drawing, boxes.remove_x + 2.0f, title_y + 2.0f, &hit) &&
               hit.part == UCAD_LAYER_REMOVE && hit.row == 2,
           "minus uses the highlighted layer");
    ucad_layer_click(&shell, &drawing, &layout, &hit, 20.0);
    expect(shell.layer_delete_phase == 0 && drawing.layer_count == 2 &&
               strcmp(drawing.layers[1].name, "Layer 1") == 0 && strcmp(shell.status, "Deleted layer Layer 2") == 0,
           "minus deletes an empty highlighted layer without asking");
    snprintf(shell.command, sizeof shell.command, "laydel");
    ucad_shell_submit(&shell, &view, &tune, 1.0f, &drawing, 800.0f, 600.0f);
    expect(shell.layer_delete_phase == 1 && strstr(shell.status, "Enter layer name") != NULL &&
               strstr(shell.status, "<Layer 1>") != NULL,
           "laydel with no name asks, and the default is the active layer");
    snprintf(shell.command, sizeof shell.command, "?");
    ucad_shell_submit(&shell, &view, &tune, 1.0f, &drawing, 800.0f, 600.0f);
    expect(shell.layer_delete_phase == 1 && strstr(shell.status, "0") != NULL && strstr(shell.status, "Layer 1") != NULL,
           "laydel ? lists the layer names");
    snprintf(shell.command, sizeof shell.command, "Missing");
    ucad_shell_submit(&shell, &view, &tune, 1.0f, &drawing, 800.0f, 600.0f);
    expect(shell.layer_delete_phase == 1 && strcmp(shell.status, "Cannot find layer Missing") == 0,
           "an unknown laydel name is rejected");
    ucad_shell_key(&shell, UCAD_KEY_ESCAPE, 1);
    expect(shell.layer_delete_phase == 0 && strcmp(shell.status, "*Cancel*") == 0, "escape cancels laydel");
    snprintf(shell.command, sizeof shell.command, "laydel Layer 1");
    ucad_shell_submit(&shell, &view, &tune, 1.0f, &drawing, 800.0f, 600.0f);
    expect(shell.layer_delete_phase == 2, "laydel asks again");
    snprintf(shell.command, sizeof shell.command, "y");
    ucad_shell_submit(&shell, &view, &tune, 1.0f, &drawing, 800.0f, 600.0f);
    expect(shell.layer_delete_phase == 0 && drawing.layer_count == 1 && strcmp(drawing.layers[0].name, "0") == 0 &&
               drawing.entities[0].kind == UCAD_ENT_NONE && strcmp(shell.status, "Deleted layer Layer 1") == 0,
           "yes deletes the layer and its objects");
    snprintf(shell.command, sizeof shell.command, "laydel 0");
    ucad_shell_submit(&shell, &view, &tune, 1.0f, &drawing, 800.0f, 600.0f);
    expect(shell.layer_delete_phase == 0 && drawing.layer_count == 1 &&
               strcmp(shell.status, "Cannot delete the only layer") == 0,
           "laydel cannot delete the only layer");
    ucad_drawing_free(&drawing);
}

static const char *stored_text(const UcadDrawing *drawing, int index)
{
    if (!drawing || index < 0 || index >= drawing->ent_count) {
        return "";
    }
    int at = drawing->entities[index].text0;
    if (!drawing->strings || at < 0 || at >= drawing->string_len) {
        return "";
    }
    return drawing->strings + at;
}

static void test_line_labels(void)
{
    const double pi = 3.141592653589793;
    UcadDrawing drawing;
    UcadView view;
    UcadTuning tune;
    UcadShell shell;
    ucad_drawing_init(&drawing);
    ucad_view_init(&view, 32.0);
    view.center_x = 2.0;
    view.center_y = 0.0;
    view.target_center_x = 2.0;
    view.target_center_y = 0.0;
    ucad_tuning_default(&tune);
    ucad_shell_init(&shell);
    expect(shell.label_entity == -1 && shell.label_line == -1 && shell.label_phase == 0,
           "no label is selected at startup");

    char ghost[80];
    ucad_shell_text(&shell, 'l');
    ucad_shell_completion(&shell, &view, &tune, 1.0f, NULL, ghost, sizeof ghost);
    expect(strcmp(ghost, "ine <x,y>: ") == 0, "l still completes to line");
    ucad_shell_key(&shell, UCAD_KEY_ESCAPE, 1);
    ucad_shell_text(&shell, 'l');
    ucad_shell_text(&shell, 'a');
    ucad_shell_completion(&shell, &view, &tune, 1.0f, NULL, ghost, sizeof ghost);
    expect(strcmp(ghost, "yer") == 0, "la still completes to layer");
    ucad_shell_key(&shell, UCAD_KEY_ESCAPE, 1);
    ucad_shell_text(&shell, 'l');
    ucad_shell_text(&shell, 'a');
    ucad_shell_text(&shell, 'b');
    ucad_shell_completion(&shell, &view, &tune, 1.0f, NULL, ghost, sizeof ghost);
    expect(strcmp(ghost, "el") == 0, "lab completes to label");
    expect(ucad_shell_key(&shell, UCAD_KEY_TAB, 1) == UCAD_SHELL_HANDLED, "tab on lab is handled");
    expect(strcmp(shell.command, "label ") == 0, "tab on lab writes label");
    ucad_shell_key(&shell, UCAD_KEY_ESCAPE, 1);

    expect(ucad_drawing_add_line(&drawing, 0.0, 0.0, 4.0, 0.0), "a line for the label");
    expect(!ucad_line_label_set(&drawing, 0, "", 0.5, 0.0, 1.0), "empty text is not a label");
    expect(!ucad_line_label_set(&drawing, 0, "\n", 0.5, 0.0, 1.0), "a newline is not a label");
    expect(ucad_line_label_at(&drawing, 2.0, 0.0, 0.2) < 0, "a line with no text is not a label hit");
    expect(ucad_line_label_set(&drawing, 0, "A\n1", 0.5, 0.0, 0.0), "a label is stored");
    expect(strcmp(stored_text(&drawing, 0), "A1") == 0, "newlines are removed from the label");
    expect(near(drawing.entities[0].u3, 0.5) && near(drawing.entities[0].u4, 0.0) &&
               near(drawing.entities[0].u2, 1.0),
           "the label starts at the center, on the line, one unit high");
    drawing.modified = 0;
    expect(ucad_line_label_set(&drawing, 0, "A1", 0.5, 0.0, 1.0) && !drawing.modified,
           "an unchanged label does not dirty the drawing");
    expect(!ucad_line_label_set(&drawing, 0, "A1", NAN, 0.0, 1.0) && !drawing.modified &&
               strcmp(stored_text(&drawing, 0), "A1") == 0,
           "a non-finite position is rejected");
    expect(ucad_line_label_set(&drawing, 0, "A1", 2.0, -1.5, 1.0) && near(drawing.entities[0].u3, 1.0) &&
               near(drawing.entities[0].u4, -1.5),
           "along is clamped and a negative side is kept");
    expect(ucad_line_label_set(&drawing, 0, "A1", 0.5, 0.0, 1.0), "the label returns to the center");

    double x = 0.0;
    double y = 0.0;
    double angle = 0.0;
    double width = 0.0;
    double height = 0.0;
    expect(ucad_line_label_geom(&drawing, 0, &x, &y, &angle, &width, &height), "the label has a box");
    expect(near(x, 2.0) && near(y, 0.0) && height > 0.0 && width > 0.0, "the box is centered on the line");
    expect(near(angle, 0.0), "text on a left-to-right line runs right");
    expect(fabs(cos(angle) * 1.0 + sin(angle) * 0.0 - 1.0) < 1.0e-6, "the label is parallel to the line");
    expect(near(ucad_line_label_default_side(&drawing, 0, 1.0), 0.75),
           "the default gap sits above a left-to-right line");

    double pad = 6.0 / 32.0;
    expect(ucad_line_label_at(&drawing, 2.0, 0.0, pad) == 0, "the center of the text is a hit");
    expect(ucad_line_label_at(&drawing, 0.2, 0.0, pad) < 0 && ucad_line_at(&drawing, 0.2, 0.0, pad) == 0,
           "the line can be picked beyond the text");
    expect(ucad_line_label_at(&drawing, 2.0, 3.0, pad) < 0, "a point off the text misses");

    expect(ucad_line_label_move(&drawing, 0, 3.2, 1.2, 32.0, 6.0), "the label moves along and aside");
    expect(near(drawing.entities[0].u3, 0.8) && near(drawing.entities[0].u4, 1.2),
           "left of travel is the positive side");
    expect(ucad_line_label_move(&drawing, 0, 1.0, -1.2, 32.0, 6.0), "the label crosses the line");
    expect(near(drawing.entities[0].u3, 0.25) && near(drawing.entities[0].u4, -1.2),
           "the other side is negative");
    expect(ucad_line_label_move(&drawing, 0, 10.0, 0.0, 32.0, 6.0) && near(drawing.entities[0].u3, 1.0) &&
               near(drawing.entities[0].u4, 0.0),
           "a point past the end clamps along and snaps onto the line");
    drawing.modified = 0;
    expect(!ucad_line_label_move(&drawing, 0, 10.0, 0.0, 32.0, 6.0) && !drawing.modified,
           "dragging to the same place does not dirty the drawing");
    expect(ucad_line_label_move(&drawing, 0, 2.02, 0.05, 32.0, 6.0) && near(drawing.entities[0].u3, 0.5) &&
               near(drawing.entities[0].u4, 0.0),
           "a near miss snaps back to the center and onto the line");
    expect(ucad_line_label_move(&drawing, 0, 2.0, 0.80, 32.0, 6.0) && near(drawing.entities[0].u3, 0.5) &&
               near(drawing.entities[0].u4, 0.75),
           "a point near the margin snaps to the gap");
    expect(ucad_line_label_move(&drawing, 0, 2.0, -0.70, 32.0, 6.0) && near(drawing.entities[0].u4, -0.75),
           "the opposite margin snaps too");

    snprintf(shell.last_command, sizeof shell.last_command, "zoom");
    shell.last_len = 4;
    shell.label_phase = 1;
    shell.command_open = 0;
    expect(ucad_shell_key(&shell, UCAD_KEY_RETURN, 1) == UCAD_SHELL_HANDLED && shell.label_phase == 0 &&
               strcmp(shell.status, "*Cancel*") == 0 && strcmp(shell.last_command, "zoom") == 0,
           "enter while choosing a line cancels and does not repeat");
    snprintf(shell.command, sizeof shell.command, "label");
    shell.command_len = 5;
    ucad_shell_submit(&shell, &view, &tune, 1.0f, &drawing, 800.0f, 600.0f);
    expect(shell.label_phase == 1 && strcmp(shell.status, "Select a line:") == 0, "label asks for a line");
    UcadViewport pick = {0.0f, 0.0f, 800.0f, 600.0f};
    ucad_shell_label_press(&shell, &drawing, &view, pick, 400.0, 100.0);
    expect(shell.label_phase == 1 && strcmp(shell.status, "No line") == 0, "a missed pick stays on the line prompt");
    ucad_shell_label_press(&shell, &drawing, &view, pick, 400.0, 300.0);
    expect(shell.label_phase == 2 && shell.label_line == 0 && shell.command_open &&
               strcmp(shell.status, "Enter label text:") == 0,
           "a line pick asks for the text");
    shell.command_len = 2;
    shell.caret = 2;
    snprintf(shell.command, sizeof shell.command, "He");
    expect(ucad_shell_key(&shell, UCAD_KEY_TAB, 1) == UCAD_SHELL_HANDLED && strcmp(shell.command, "He") == 0,
           "tab does not complete label text");
    snprintf(shell.command, sizeof shell.command, "Ab C");
    shell.command_len = 4;
    ucad_shell_submit(&shell, &view, &tune, 1.0f, &drawing, 800.0f, 600.0f);
    expect(shell.label_phase == 0 && strcmp(shell.status, "Label") == 0 && shell.label_entity == 0 &&
               strcmp(stored_text(&drawing, 0), "Ab C") == 0 && near(drawing.entities[0].u3, 0.5) &&
               near(drawing.entities[0].u4, 0.75) && strcmp(shell.last_command, "label") == 0,
           "enter places the text at the center, just off the line");
    snprintf(shell.command, sizeof shell.command, "label");
    shell.command_len = 5;
    ucad_shell_submit(&shell, &view, &tune, 1.0f, &drawing, 800.0f, 600.0f);
    ucad_shell_label_press(&shell, &drawing, &view, pick, 400.0, 300.0);
    shell.command[0] = 0;
    shell.command_len = 0;
    ucad_shell_submit(&shell, &view, &tune, 1.0f, &drawing, 800.0f, 600.0f);
    expect(strcmp(shell.status, "*Cancel*") == 0 && strcmp(stored_text(&drawing, 0), "Ab C") == 0 &&
               strcmp(shell.last_command, "label") == 0,
           "a blank label cancels and keeps the previous text");

    shell.label_phase = 2;
    shell.label_entity = 0;
    ucad_shell_label_press(&shell, &drawing, &view, pick, 400.0, 300.0);
    expect(shell.label_phase == 2 && shell.label_entity == 0, "text entry ignores a viewport click");
    shell.label_phase = 0;
    expect(ucad_line_label_set(&drawing, 0, "Ab C", 0.5, 0.0, 1.0), "the drag starts on the stroke");
    ucad_shell_label_press(&shell, &drawing, &view, pick, 400.0, 300.0);
    expect(shell.label_entity == 0 && shell.label_drag, "a click selects the label and starts a drag");
    ucad_shell_label_drag(&shell, &drawing, &view, pick, 400.0, 268.0);
    expect(drawing.entities[0].u4 > 0.5 && near(drawing.entities[0].u3, 0.5),
           "the drag stays on the axis and moves to one side");
    ucad_shell_label_drag(&shell, &drawing, &view, pick, 400.0, 332.0);
    expect(drawing.entities[0].u4 < -0.5, "the drag reaches the other side");
    ucad_shell_label_release(&shell);
    expect(!shell.label_drag && shell.label_entity == 0, "releasing keeps the selection");
    ucad_shell_label_press(&shell, &drawing, &view, pick, 400.0, 100.0);
    expect(shell.label_entity == -1 && !shell.label_drag, "a miss clears the selection");
    shell.label_entity = 0;
    expect(ucad_shell_key(&shell, UCAD_KEY_ESCAPE, 1) == UCAD_SHELL_HANDLED && shell.label_entity == -1 &&
               strcmp(shell.status, "*Cancel*") == 0,
           "escape clears the selection");

    snprintf(shell.command, sizeof shell.command, "label");
    shell.command_len = 5;
    ucad_shell_submit(&shell, &view, &tune, 1.0f, &drawing, 800.0f, 600.0f);
    snprintf(shell.command, sizeof shell.command, "ppu");
    shell.command_len = 3;
    ucad_shell_submit(&shell, &view, &tune, 1.0f, &drawing, 800.0f, 600.0f);
    expect(shell.label_phase == 0 && strstr(shell.status, "Pixels per unit") != NULL,
           "a typed command leaves the line prompt and runs");

    expect(ucad_line_label_set(&drawing, 0, "Wall A", 0.25, -0.4, 1.25), "a placed label keeps its offset");
    drawing.entities[0].color = 1;
    drawing.layers[0].color = 1;
    double min_x = 0.0;
    double min_y = 0.0;
    double max_x = 0.0;
    double max_y = 0.0;
    expect(ucad_line_label_set(&drawing, 0, "Wall A", 0.5, 3.0, 1.25) &&
               ucad_drawing_bounds(&drawing, &min_x, &min_y, &max_x, &max_y) && max_y > 2.0,
           "extents include the label");
    expect(ucad_line_label_set(&drawing, 0, "Wall A", 0.25, -0.4, 1.25), "the saved label is off center");
    expect(ucad_line_label_geom(&drawing, 0, &x, &y, &angle, &width, &height), "the saved label has an anchor");
    view.center_x = x;
    view.center_y = y;
    view.target_center_x = x;
    view.target_center_y = y;
    shell.label_entity = 0;
    UcadLayout layout;
    ucad_layout_build(&layout, 1000.0f, 800.0f, 1.0f, 0, 0.0f);
    UcadFrame frame;
    memset(&frame, 0, sizeof frame);
    UcadJobs *jobs = ucad_jobs_create(0);
    expect(jobs != NULL, "label scene jobs");
    if (jobs) {
        ucad_scene_build(&frame, jobs, &view, &layout, &shell, &tune, x, y, 1, 60.0, "test", &drawing);
        int red = 0;
        for (int i = 0; i < frame.glyph_count; i++) {
            UcadGlyph glyph = frame.glyphs[i];
            if (same_rgb(glyph.color, 0xFF0000) && fabsf(glyph.angle) < 0.05f) {
                red++;
            }
        }
        expect(red >= 5, "the label is drawn in the line color, parallel to the line");
        int box = 0;
        for (int i = 0; i < frame.line_count; i++) {
            if (same_rgb(frame.lines[i].color, 0x007ACC)) {
                box++;
            }
        }
        expect(box == 4, "the selected label has a box");
        ucad_frame_free(&frame);
        ucad_jobs_destroy(jobs);
    }

    char error[256];
    int unwritten = 0;
    expect(ucad_dxf_save(&drawing, "/tmp/ucad-label.dxf", &unwritten, error, sizeof error) && unwritten == 0,
           "the labeled line saves");
    FILE *fp = fopen("/tmp/ucad-label.dxf", "rb");
    expect(fp != NULL, "the label file opens");
    if (fp) {
        if (fseek(fp, 0, SEEK_END) == 0) {
            long bytes = ftell(fp);
            if (bytes > 0 && bytes < 1000000 && fseek(fp, 0, SEEK_SET) == 0) {
                char *dump = malloc((size_t)bytes + 1);
                expect(dump != NULL, "the label file fits in memory");
                if (dump && fread(dump, 1, (size_t)bytes, fp) == (size_t)bytes) {
                    dump[bytes] = 0;
                    expect(strstr(dump, "APPID") != NULL && strstr(dump, "UCAD") != NULL &&
                               strstr(dump, "\n1001\n") != NULL,
                           "the label is UCAD extended data with an application id");
                }
                free(dump);
            }
        }
        fclose(fp);
    }
    UcadDrawing loaded;
    ucad_drawing_init(&loaded);
    expect(ucad_dxf_load(&loaded, "/tmp/ucad-label.dxf", error, sizeof error), "the labeled line loads");
    expect(loaded.ent_count >= 1 && loaded.entities[0].kind == UCAD_ENT_LINE && loaded.entities[0].color == 1 &&
               strcmp(stored_text(&loaded, 0), "Wall A") == 0 && near(loaded.entities[0].u3, 0.25) &&
               near(loaded.entities[0].u4, -0.4) && near(loaded.entities[0].u2, 1.25),
           "text, position, height, and color survive the round trip");
    ucad_drawing_free(&loaded);
    remove("/tmp/ucad-label.dxf");

    UcadDrawing turned_lines;
    ucad_drawing_init(&turned_lines);
    expect(ucad_drawing_add_line(&turned_lines, 4.0, 0.0, 0.0, 0.0) &&
               near(ucad_line_label_default_side(&turned_lines, 0, 1.0), -0.75) &&
               ucad_line_label_set(&turned_lines, 0, "A1", 0.5, 0.0, 1.0) &&
               ucad_line_label_geom(&turned_lines, 0, &x, &y, &angle, &width, &height) && near(angle, 0.0),
           "right-to-left text stays upright");
    expect(ucad_line_label_set(&turned_lines, 0, "A1", 0.5, ucad_line_label_default_side(&turned_lines, 0, 1.0), 1.0) &&
               ucad_line_label_geom(&turned_lines, 0, &x, &y, &angle, &width, &height) && near(y, 0.75),
           "the right-to-left gap sits above the stroke");
    expect(ucad_drawing_add_line(&turned_lines, 0.0, 0.0, 0.0, 4.0) &&
               ucad_line_label_set(&turned_lines, 1, "A1", 0.5, 0.0, 1.0) &&
               ucad_line_label_geom(&turned_lines, 1, &x, &y, &angle, &width, &height) && near(angle, pi / 2.0),
           "text on an upward line runs up");
    expect(ucad_drawing_add_line(&turned_lines, 0.0, 4.0, 0.0, 0.0) &&
               ucad_line_label_set(&turned_lines, 2, "A1", 0.5, 0.0, 1.0) &&
               ucad_line_label_geom(&turned_lines, 2, &x, &y, &angle, &width, &height) && near(angle, pi / 2.0),
           "text on a downward line stays upright");
    expect(ucad_drawing_add_line(&turned_lines, 0.0, 0.0, 3.0, 4.0) &&
               ucad_line_label_set(&turned_lines, 3, "A1", 0.5, 0.0, 1.0) &&
               ucad_line_label_geom(&turned_lines, 3, &x, &y, &angle, &width, &height),
           "a diagonal line has a label");
    expect(fabs(cos(angle) * 0.6 + sin(angle) * 0.8 - 1.0) < 1.0e-6 && cos(angle) >= -1.0e-9,
           "diagonal text stays parallel and readable");
    ucad_drawing_free(&turned_lines);

    UcadDrawing edges;
    ucad_drawing_init(&edges);
    expect(ucad_drawing_add_line(&edges, 0.0, 0.0, 0.0, 0.0) && !ucad_line_label_set(&edges, 0, "A1", 0.5, 0.0, 1.0),
           "a zero-length line has no label");
    expect(ucad_drawing_add_line(&edges, 0.0, 0.0, 4.0, 0.0), "a line that can be hidden");
    edges.entities[1].block_owned = 1;
    expect(!ucad_line_label_set(&edges, 1, "A1", 0.5, 0.0, 1.0) && ucad_line_at(&edges, 2.0, 0.0, 0.2) < 0,
           "a block-owned line is not labeled or picked");
    edges.entities[1].block_owned = 0;
    expect(ucad_line_label_set(&edges, 1, "A1", 0.5, 0.0, 1.0), "the line can be labeled once it is model space");
    int hidden = ucad_layer_add(&edges);
    edges.entities[1].layer = hidden;
    ucad_layer_set_off(&edges, hidden, 1);
    expect(ucad_line_label_at(&edges, 2.0, 0.0, 0.2) < 0 && ucad_line_at(&edges, 2.0, 0.0, 0.2) < 0,
           "an off layer is not selectable");
    ucad_layer_set_off(&edges, hidden, 0);
    edges.layers[hidden].frozen = 1;
    expect(ucad_line_label_at(&edges, 2.0, 0.0, 0.2) < 0, "a frozen layer is not selectable");
    edges.layers[hidden].frozen = 0;
    expect(ucad_drawing_add_line(&edges, 0.0, 0.0, 4.0, 0.0) && ucad_line_label_set(&edges, 2, "B2", 0.5, 0.0, 1.0) &&
               ucad_line_label_at(&edges, 2.0, 0.0, 0.2) == 2,
           "the later label wins the pick");
    char long_text[301];
    memset(long_text, 'B', 300);
    long_text[300] = 0;
    expect(ucad_line_label_set(&edges, 2, long_text, 0.5, 0.0, 1.0) && strlen(stored_text(&edges, 2)) == 255,
           "a label stops at the extended-data limit");
    ucad_drawing_free(&edges);

    UcadDrawing styled;
    ucad_drawing_init(&styled);
    styled.styles = calloc(1, sizeof(UcadStyle));
    expect(styled.styles != NULL, "a style table");
    if (styled.styles) {
        styled.style_count = 1;
        styled.style_cap = 1;
        snprintf(styled.styles[0].name, sizeof styled.styles[0].name, "STANDARD");
        styled.styles[0].height = 2.5;
        styled.styles[0].width = 1.0;
        expect(ucad_drawing_add_line(&styled, 0.0, 0.0, 2.0, 0.0) &&
                   ucad_line_label_set(&styled, 0, "H", 0.5, 0.0, 0.0) && near(styled.entities[0].u2, 2.5),
               "a positive style height is the default label height");
        styled.styles[0].height = 0.0;
        expect(ucad_drawing_add_line(&styled, 0.0, 1.0, 2.0, 1.0) &&
                   ucad_line_label_set(&styled, 1, "H", 0.5, 0.0, 0.0) && near(styled.entities[1].u2, 1.0),
               "a zero style height falls back to one unit");
    }
    ucad_drawing_free(&styled);

    snprintf(shell.command, sizeof shell.command, "help");
    shell.command_len = 4;
    ucad_shell_submit(&shell, &view, &tune, 1.0f, &drawing, 800.0f, 600.0f);
    expect(strstr(shell.status, " label ") != NULL && strlen(shell.status) + 1 < sizeof shell.status,
           "help lists label and still fits");
    ucad_drawing_free(&drawing);
}

static void test_units(void)
{
    UcadDrawing drawing;
    ucad_drawing_init(&drawing);
    expect(drawing.lunits == 2 && drawing.luprec == 4 && drawing.aunits == 0 && drawing.auprec == 0 &&
               near(drawing.angbase, 0.0) && !drawing.angdir && !drawing.lightingunits && !drawing.insunits &&
               !drawing.modified,
           "a new drawing uses AutoCAD unit defaults");
    expect(ucad_units_set_lunits(&drawing, 2) && !drawing.modified, "the same linear format does not change the drawing");
    expect(!ucad_units_set_lunits(&drawing, 0) && !ucad_units_set_lunits(&drawing, 6) && drawing.lunits == 2,
           "linear format stays in 1 to 5");
    expect(!ucad_units_set_angle_deg(&drawing, 360.0) && !ucad_units_set_angle_deg(&drawing, -1.0),
           "the custom angle stays inside 0.0 to 359.9");
    expect(ucad_drawing_add_line(&drawing, 0.0, 0.0, 10.0, 4.0), "a line for the units test");
    drawing.modified = 0;
    expect(ucad_units_set_insunits(&drawing, 4) && drawing.modified && drawing.insunits == 4,
           "insertion scale accepts millimeters");
    expect(drawing.entities && near(drawing.entities[0].x2, 10.0) && near(drawing.entities[0].y2, 4.0),
           "changing units does not rescale geometry");
    expect(ucad_units_set_lunits(&drawing, 4) && ucad_units_set_luprec(&drawing, 4) &&
               ucad_units_set_aunits(&drawing, 4) && ucad_units_set_auprec(&drawing, 2) &&
               ucad_units_set_angle_deg(&drawing, 90.0) && ucad_units_set_angdir(&drawing, 1) &&
               ucad_units_set_lighting(&drawing, 2) && ucad_units_set_insunits(&drawing, 21),
           "the unit fields accept AutoCAD values");
    char text[64];
    ucad_units_value_text(&drawing, UCAD_UNITS_LTYPE, text, sizeof text);
    expect(strcmp(text, "Architectural") == 0, "architectural is the linear label");
    ucad_units_value_text(&drawing, UCAD_UNITS_LPREC, text, sizeof text);
    expect(strcmp(text, "0'-0 1/16\"") == 0, "architectural precision lists the fraction");
    ucad_units_value_text(&drawing, UCAD_UNITS_ATYPE, text, sizeof text);
    expect(strcmp(text, "Surveyor's Units") == 0, "surveyor's units is the angle label");
    ucad_units_value_text(&drawing, UCAD_UNITS_BASE, text, sizeof text);
    expect(strcmp(text, "North") == 0, "90 degrees is north");
    ucad_units_angle_text(drawing.angbase, text, sizeof text);
    expect(strcmp(text, "90.0") == 0, "the custom angle shows one decimal");
    ucad_units_value_text(&drawing, UCAD_UNITS_INSUNITS, text, sizeof text);
    expect(strcmp(text, "US Survey Feet") == 0, "insertion scale 21 is US survey feet");
    ucad_units_value_text(&drawing, UCAD_UNITS_LIGHTING, text, sizeof text);
    expect(strcmp(text, "Lux") == 0, "lighting 2 is lux");
    ucad_units_choice_text(UCAD_UNITS_MENU_APREC, 0, 4, text, sizeof text);
    expect(strcmp(text, "0.0000") == 0, "decimal degrees list four places");
    ucad_units_choice_text(UCAD_UNITS_MENU_INS, 0, 0, text, sizeof text);
    expect(strcmp(text, "Unitless") == 0, "unitless is the first insertion scale");
    ucad_units_choice_text(UCAD_UNITS_MENU_LIGHT, 0, 0, text, sizeof text);
    expect(strcmp(text, "Generic") == 0, "generic is a lighting choice");

    char error[128];
    int unwritten = 0;
    expect(ucad_dxf_save(&drawing, "/tmp/ucad-units.dxf", &unwritten, error, sizeof error) && unwritten == 0,
           "the unit header saves");
    UcadDrawing loaded;
    ucad_drawing_init(&loaded);
    expect(ucad_dxf_load(&loaded, "/tmp/ucad-units.dxf", error, sizeof error), "the unit header loads");
    expect(loaded.lunits == 4 && loaded.luprec == 4 && loaded.aunits == 4 && loaded.auprec == 2 && loaded.angdir == 1 &&
               loaded.lightingunits == 2 && loaded.insunits == 21 && near(loaded.angbase * (180.0 / 3.141592653589793), 90.0),
           "unit header values round trip");
    expect(loaded.entities && near(loaded.entities[0].x2, 10.0), "the line length survives the unit header");
    ucad_drawing_free(&loaded);
    remove("/tmp/ucad-units.dxf");

    drawing.modified = 0;
    expect(ucad_units_set_lunits(&drawing, 2) && drawing.modified, "decimal is a real change from architectural");
    drawing.modified = 0;
    UcadShell shell;
    UcadView view;
    UcadTuning tune;
    ucad_shell_init(&shell);
    ucad_view_init(&view, 16.0);
    ucad_tuning_default(&tune);
    snprintf(shell.command, sizeof shell.command, "units");
    shell.command_len = 5;
    ucad_shell_submit(&shell, &view, &tune, 1.0f, &drawing, 1000.0f, 800.0f);
    expect(shell.card_count == 1 && shell.cards[0] == UCAD_CARD_UNITS && strcmp(shell.status, "Drawing Units") == 0,
           "units opens the drawing units card");
    expect(ucad_units_row_count(0) == 6, "five sections start folded under the title");
    UcadLayout layout;
    ucad_layout_build(&layout, 1000.0f, 800.0f, 1.0f, 0, ucad_panel_width(&shell, &drawing, 1000.0f, 800.0f, 1.0f));
    UcadPanelGeom geom;
    ucad_panel_geometry(&shell, &layout, &drawing, &geom);
    expect(geom.ncard == 1 && geom.cards[0].kind == UCAD_CARD_UNITS, "the units card is in the column");
    UcadUnitsBoxes boxes;
    ucad_units_boxes(1.0f, geom.cards[0].x, &boxes);
    float length_y = geom.cards[0].y + boxes.pad + boxes.row_h;
    UcadPanelHit hit;
    expect(ucad_panel_hit(&shell, &layout, &drawing, geom.cards[0].x + boxes.pad + 4.0f, length_y + 2.0f, &hit) &&
               hit.part == UCAD_UNITS_LENGTH,
           "the length header is a hit");
    ucad_units_click(&shell, &drawing, &hit);
    expect((shell.units_open & UCAD_UNITS_OPEN_LENGTH) && ucad_units_row_count(shell.units_open) == 8,
           "length unfolds type and precision");
    float type_y = length_y + boxes.row_h;
    expect(ucad_panel_hit(&shell, &layout, &drawing, boxes.box_x + 6.0f, type_y + 2.0f, &hit) &&
               hit.part == UCAD_UNITS_LTYPE,
           "the type box is a hit");
    ucad_units_click(&shell, &drawing, &hit);
    expect(shell.units_menu == UCAD_UNITS_MENU_LTYPE, "the type arrow opens the list");
    ucad_panel_geometry(&shell, &layout, &drawing, &geom);
    expect(geom.units_menu && geom.menu_rows >= 5, "the linear list shows every format");

    UcadFrame frame;
    memset(&frame, 0, sizeof frame);
    UcadJobs *jobs = ucad_jobs_create(0);
    expect(jobs != NULL, "units card jobs");
    if (jobs) {
        ucad_scene_build(&frame, jobs, &view, &layout, &shell, &tune, 0.0, 0.0, 0, 60.0, "test", &drawing);
        int veil = 0;
        for (int i = 0; i < frame.rect_count; i++) {
            UcadRect rect = frame.rects[i];
            if (same_rgb(rect.color, 0x1E1E1E) && rect.color.a > 0.90f && rect.color.a < 1.0f &&
                rect.x >= geom.menu_x - 1.0f && rect.y >= geom.menu_y - 1.0f) {
                veil++;
            }
        }
        for (int i = 0; i < frame.tri_count; i++) {
            UcadTri tri = frame.tris[i];
            if (same_rgb(tri.color, 0x1E1E1E) && tri.color.a > 0.90f && tri.color.a < 1.0f) {
                veil++;
            }
        }
        expect(veil > 0, "the dropdown is 95 percent opaque");
        float arrow = boxes.arrow;
        float arrow_x = boxes.box_x + boxes.box_w - 3.0f - arrow;
        float box_y = type_y + boxes.text_h - boxes.value_h - 2.0f;
        if (box_y < type_y) {
            box_y = type_y;
        }
        float ay = box_y + (boxes.box_h - arrow) * 0.5f;
        int chevron = 0;
        float tip_y = -1.0e9f;
        for (int i = 0; i < frame.tri_count; i++) {
            UcadTri tri = frame.tris[i];
            if (!same_rgb(tri.color, 0xC5C5C5)) {
                continue;
            }
            float xs[3] = {tri.x0, tri.x1, tri.x2};
            float ys[3] = {tri.y0, tri.y1, tri.y2};
            int inside = 1;
            for (int v = 0; v < 3; v++) {
                if (xs[v] < arrow_x - 0.5f || xs[v] > arrow_x + arrow + 0.5f || ys[v] < ay - 0.5f ||
                    ys[v] > ay + arrow + 0.5f) {
                    inside = 0;
                }
            }
            if (!inside) {
                continue;
            }
            chevron++;
            for (int v = 0; v < 3; v++) {
                if (ys[v] > tip_y) {
                    tip_y = ys[v];
                }
            }
        }
        float tip_min_x = 1.0e9f;
        float tip_max_x = -1.0e9f;
        for (int i = 0; i < frame.tri_count; i++) {
            UcadTri tri = frame.tris[i];
            if (!same_rgb(tri.color, 0xC5C5C5)) {
                continue;
            }
            float xs[3] = {tri.x0, tri.x1, tri.x2};
            float ys[3] = {tri.y0, tri.y1, tri.y2};
            for (int v = 0; v < 3; v++) {
                if (fabsf(ys[v] - tip_y) > 0.05f) {
                    continue;
                }
                if (xs[v] < arrow_x - 0.5f || xs[v] > arrow_x + arrow + 0.5f) {
                    continue;
                }
                if (xs[v] < tip_min_x) {
                    tip_min_x = xs[v];
                }
                if (xs[v] > tip_max_x) {
                    tip_max_x = xs[v];
                }
            }
        }
        expect(chevron >= 4 && tip_max_x - tip_min_x < arrow / 16.0f, "the downward chevron joins at the tip");
        int angle_row = -1;
        int open_rows = ucad_units_row_count(shell.units_open);
        for (int i = 0; i < open_rows; i++) {
            if (ucad_units_row_kind(shell.units_open, i) == UCAD_UNITS_ANGLE) {
                angle_row = i;
            }
        }
        float angle_y = geom.cards[0].y + boxes.pad + (float)angle_row * boxes.row_h;
        float twist_x = geom.cards[0].x + boxes.pad;
        float twist = boxes.text_h;
        int right_chevron = 0;
        float tip_x = -1.0e9f;
        for (int i = 0; i < frame.tri_count; i++) {
            UcadTri tri = frame.tris[i];
            if (!same_rgb(tri.color, 0xC5C5C5)) {
                continue;
            }
            float xs[3] = {tri.x0, tri.x1, tri.x2};
            float ys[3] = {tri.y0, tri.y1, tri.y2};
            int inside = 1;
            for (int v = 0; v < 3; v++) {
                if (xs[v] < twist_x - 0.5f || xs[v] > twist_x + twist + 0.5f || ys[v] < angle_y - 0.5f ||
                    ys[v] > angle_y + twist + 0.5f) {
                    inside = 0;
                }
            }
            if (!inside) {
                continue;
            }
            right_chevron++;
            for (int v = 0; v < 3; v++) {
                if (xs[v] > tip_x) {
                    tip_x = xs[v];
                }
            }
        }
        float tip_min_y = 1.0e9f;
        float tip_max_y = -1.0e9f;
        for (int i = 0; i < frame.tri_count; i++) {
            UcadTri tri = frame.tris[i];
            if (!same_rgb(tri.color, 0xC5C5C5)) {
                continue;
            }
            float xs[3] = {tri.x0, tri.x1, tri.x2};
            float ys[3] = {tri.y0, tri.y1, tri.y2};
            for (int v = 0; v < 3; v++) {
                if (fabsf(xs[v] - tip_x) > 0.05f) {
                    continue;
                }
                if (ys[v] < angle_y - 0.5f || ys[v] > angle_y + twist + 0.5f) {
                    continue;
                }
                if (ys[v] < tip_min_y) {
                    tip_min_y = ys[v];
                }
                if (ys[v] > tip_max_y) {
                    tip_max_y = ys[v];
                }
            }
        }
        expect(angle_row > 0 && right_chevron >= 4 && tip_max_y - tip_min_y < twist / 16.0f,
               "the right-pointing chevron joins at the tip");
        int value_glyphs = 0;
        int menu_glyphs = 0;
        for (int i = 0; i < frame.glyph_count; i++) {
            UcadGlyph glyph = frame.glyphs[i];
            if (same_rgb(glyph.color, 0x8A8A8A) && glyph.x >= boxes.box_x && glyph.x < boxes.box_x + boxes.box_w &&
                glyph.y >= type_y - 1.0f && glyph.y < type_y + boxes.row_h) {
                value_glyphs++;
            }
            if (same_rgb(glyph.color, 0xCCCCCC) && glyph.x >= geom.menu_x && glyph.y >= geom.menu_y &&
                glyph.y < geom.menu_y + geom.menu_h) {
                menu_glyphs++;
            }
        }
        expect(value_glyphs >= 7, "the current value is the smaller gray text");
        expect(menu_glyphs >= 8, "the dropdown lists the choices");
        ucad_frame_free(&frame);
        ucad_jobs_destroy(jobs);
    }
    expect(ucad_panel_hit(&shell, &layout, &drawing, geom.menu_x + 8.0f, geom.menu_list_y + 2.0f, &hit) &&
               hit.part == UCAD_UNITS_CHOICE && hit.value == 0,
           "the first linear choice is architectural");
    ucad_units_click(&shell, &drawing, &hit);
    expect(!shell.units_menu && drawing.lunits == 4 && drawing.modified, "the list sets the linear format");

    ucad_panel_geometry(&shell, &layout, &drawing, &geom);
    int dir_row = -1;
    int folded = ucad_units_row_count(shell.units_open);
    for (int i = 0; i < folded; i++) {
        if (ucad_units_row_kind(shell.units_open, i) == UCAD_UNITS_DIR) {
            dir_row = i;
        }
    }
    expect(dir_row > 0, "direction stays a folded header");
    float dir_y = geom.cards[0].y + boxes.pad + (float)dir_row * boxes.row_h;
    expect(ucad_panel_hit(&shell, &layout, &drawing, geom.cards[0].x + boxes.pad + 4.0f, dir_y + 2.0f, &hit) &&
               hit.part == UCAD_UNITS_DIR,
           "the direction header is a hit");
    ucad_units_click(&shell, &drawing, &hit);
    expect(shell.units_open & UCAD_UNITS_OPEN_DIR, "direction unfolds");
    ucad_panel_geometry(&shell, &layout, &drawing, &geom);
    int custom_row = -1;
    int rows = ucad_units_row_count(shell.units_open);
    for (int i = 0; i < rows; i++) {
        if (ucad_units_row_kind(shell.units_open, i) == UCAD_UNITS_CUSTOM) {
            custom_row = i;
        }
    }
    expect(custom_row > 0, "custom angle is a direction row");
    float custom_y = geom.cards[0].y + boxes.pad + (float)custom_row * boxes.row_h;
    expect(ucad_panel_hit(&shell, &layout, &drawing, boxes.box_x + 6.0f, custom_y + 2.0f, &hit) &&
               hit.part == UCAD_UNITS_CUSTOM,
           "the custom angle box is a hit");
    ucad_units_click(&shell, &drawing, &hit);
    expect(shell.units_edit && strcmp(shell.units_text, "90.0") == 0, "custom angle edits the current degrees");
    ucad_units_input(&shell, &drawing, UCAD_KEY_BACKSPACE, 0, 0);
    ucad_units_input(&shell, &drawing, UCAD_KEY_BACKSPACE, 0, 0);
    ucad_units_input(&shell, &drawing, UCAD_KEY_BACKSPACE, 0, 0);
    ucad_units_input(&shell, &drawing, UCAD_KEY_BACKSPACE, 0, 0);
    ucad_units_input(&shell, &drawing, 0, '4', 1);
    ucad_units_input(&shell, &drawing, 0, '5', 1);
    ucad_units_input(&shell, &drawing, UCAD_KEY_RETURN, 0, 0);
    expect(!shell.units_edit && near(drawing.angbase * (180.0 / 3.141592653589793), 45.0), "45 degrees is stored");
    ucad_units_value_text(&drawing, UCAD_UNITS_BASE, text, sizeof text);
    expect(strcmp(text, "Custom") == 0, "a non-cardinal base angle is custom");

    snprintf(shell.command, sizeof shell.command, "-units");
    shell.command_len = (int)strlen(shell.command);
    ucad_shell_submit(&shell, &view, &tune, 1.0f, &drawing, 1000.0f, 800.0f);
    expect(shell.units_phase == 1 && strstr(shell.status, "Scientific") != NULL && strstr(shell.status, "<4>:") != NULL,
           "-units asks for the linear format");
    snprintf(shell.command, sizeof shell.command, "9");
    shell.command_len = 1;
    ucad_shell_submit(&shell, &view, &tune, 1.0f, &drawing, 1000.0f, 800.0f);
    expect(shell.units_phase == 1 && drawing.lunits == 4, "a linear choice outside 1 to 5 asks again");
    snprintf(shell.command, sizeof shell.command, "2");
    shell.command_len = 1;
    ucad_shell_submit(&shell, &view, &tune, 1.0f, &drawing, 1000.0f, 800.0f);
    expect(shell.units_phase == 2 && drawing.lunits == 2, "choice 2 is decimal");
    snprintf(shell.command, sizeof shell.command, "");
    shell.command_len = 0;
    ucad_shell_submit(&shell, &view, &tune, 1.0f, &drawing, 1000.0f, 800.0f);
    expect(shell.units_phase == 3 && drawing.luprec == 4, "enter keeps the linear precision");
    snprintf(shell.command, sizeof shell.command, "2");
    shell.command_len = 1;
    ucad_shell_submit(&shell, &view, &tune, 1.0f, &drawing, 1000.0f, 800.0f);
    expect(shell.units_phase == 4 && drawing.aunits == 1, "angular choice 2 is degrees minutes seconds");
    snprintf(shell.command, sizeof shell.command, "0");
    shell.command_len = 1;
    ucad_shell_submit(&shell, &view, &tune, 1.0f, &drawing, 1000.0f, 800.0f);
    expect(shell.units_phase == 5 && drawing.auprec == 0, "angular precision accepts 0");
    snprintf(shell.command, sizeof shell.command, "180");
    shell.command_len = 3;
    ucad_shell_submit(&shell, &view, &tune, 1.0f, &drawing, 1000.0f, 800.0f);
    expect(shell.units_phase == 6 && strstr(shell.status, "clockwise") != NULL, "-units asks about clockwise");
    ucad_units_value_text(&drawing, UCAD_UNITS_BASE, text, sizeof text);
    expect(strcmp(text, "West") == 0, "180 degrees is west");
    snprintf(shell.command, sizeof shell.command, "y");
    shell.command_len = 1;
    ucad_shell_submit(&shell, &view, &tune, 1.0f, &drawing, 1000.0f, 800.0f);
    expect(shell.units_phase == 0 && drawing.angdir == 1 && strcmp(shell.status, "Units updated") == 0,
           "-units stores clockwise");

    ucad_shell_text(&shell, '-');
    char ghost[80];
    ucad_shell_completion(&shell, &view, &tune, 1.0f, &drawing, ghost, sizeof ghost);
    expect(strcmp(ghost, "units") == 0, "- completes to -units");
    ucad_shell_key(&shell, UCAD_KEY_ESCAPE, 1);
    ucad_shell_text(&shell, 'u');
    ucad_shell_completion(&shell, &view, &tune, 1.0f, &drawing, ghost, sizeof ghost);
    expect(strcmp(ghost, "nits") == 0, "u completes to units");
    ucad_shell_key(&shell, UCAD_KEY_ESCAPE, 1);
    snprintf(shell.command, sizeof shell.command, "line");
    shell.command_len = 4;
    ucad_shell_submit(&shell, &view, &tune, 1.0f, &drawing, 1000.0f, 800.0f);
    snprintf(shell.command, sizeof shell.command, "u");
    shell.command_len = 1;
    ucad_shell_submit(&shell, &view, &tune, 1.0f, &drawing, 1000.0f, 800.0f);
    expect(shell.draw_mode == UCAD_DRAW_LINE && strcmp(shell.status, "Nothing to undo.") == 0,
           "u during line is still undo");
    ucad_shell_key(&shell, UCAD_KEY_ESCAPE, 1);

    snprintf(shell.command, sizeof shell.command, "help");
    shell.command_len = 4;
    ucad_shell_submit(&shell, &view, &tune, 1.0f, &drawing, 1000.0f, 800.0f);
    expect(strstr(shell.status, " units") != NULL && strstr(shell.status, "-units") != NULL &&
               strlen(shell.status) + 1 < sizeof shell.status,
           "help lists units and still fits");

    UcadDocs tabs;
    ucad_docs_init(&tabs, 16.0);
    expect(ucad_docs_add(&tabs) == 1, "a second drawing tab");
    expect(ucad_drawing_add_line(&tabs.items[0].drawing, 0.0, 0.0, 4.0, 1.0) &&
               ucad_drawing_add_line(&tabs.items[0].drawing, 2.0, 3.0, 8.0, 5.0),
           "two lines share one tab");
    expect(ucad_units_set_lunits(&tabs.items[0].drawing, 1) && ucad_units_set_aunits(&tabs.items[0].drawing, 3) &&
               ucad_units_set_insunits(&tabs.items[0].drawing, 6),
           "the first tab accepts its own units");
    expect(tabs.items[1].drawing.lunits == 2 && !tabs.items[1].drawing.aunits && !tabs.items[1].drawing.insunits,
           "the other tab keeps its own units");
    expect(tabs.items[0].drawing.lunits == 1 && tabs.items[0].drawing.aunits == 3 &&
               tabs.items[0].drawing.insunits == 6 && near(tabs.items[0].drawing.entities[0].x2, 4.0) &&
               near(tabs.items[0].drawing.entities[1].x2, 8.0),
           "every object in the tab uses that tab's units and keeps its coordinates");
    ucad_docs_free(&tabs);
    ucad_drawing_free(&drawing);
}

static const UcadEntity *last_circle(const UcadDrawing *drawing)
{
    if (!drawing) {
        return NULL;
    }
    for (int i = drawing->ent_count - 1; i >= 0; i--) {
        if (drawing->entities[i].kind == UCAD_ENT_CIRCLE && !drawing->entities[i].block_owned) {
            return &drawing->entities[i];
        }
    }
    return NULL;
}

static int white_lines(const UcadFrame *frame)
{
    int count = 0;
    for (int i = 0; i < frame->line_count; i++) {
        if (same_rgb(frame->lines[i].color, 0xFFFFFF)) {
            count++;
        }
    }
    return count;
}

static int near_white_line(const UcadFrame *frame, float x, float y)
{
    for (int i = 0; i < frame->line_count; i++) {
        const UcadLine *line = &frame->lines[i];
        float dx = line->x1 - line->x0;
        float dy = line->y1 - line->y0;
        float len2 = dx * dx + dy * dy;
        float t = 0.0f;
        float px = 0.0f;
        float py = 0.0f;
        if (!same_rgb(line->color, 0xFFFFFF)) {
            continue;
        }
        if (len2 > 1.0e-6f) {
            t = ((x - line->x0) * dx + (y - line->y0) * dy) / len2;
            if (t < 0.0f) {
                t = 0.0f;
            }
            if (t > 1.0f) {
                t = 1.0f;
            }
        }
        px = line->x0 + t * dx;
        py = line->y0 + t * dy;
        if ((px - x) * (px - x) + (py - y) * (py - y) < 4.0f) {
            return 1;
        }
    }
    return 0;
}

static void test_circles(void)
{
    UcadTuning tune;
    UcadView view;
    UcadShell shell;
    UcadDrawing drawing;
    const UcadEntity *circle = NULL;
    double cx = 0.0;
    double cy = 0.0;
    double radius = 0.0;
    char error[160];
    int unwritten = 0;
    int layer = 0;
    ucad_tuning_default(&tune);
    tune.smooth_tau_sec = 0.0;
    ucad_view_init(&view, 16.0);
    ucad_shell_init(&shell);
    ucad_drawing_init(&drawing);

    expect(ucad_circle_through(0.0, 0.0, 4.0, 0.0, 0.0, 2.0, &cx, &cy, &radius) && near(cx, 2.0) && near(cy, 1.0) &&
               near(radius, sqrt(5.0)),
           "three points fix the circle through (0,0), (4,0), and (0,2)");
    expect(!ucad_circle_through(0.0, 0.0, 1.0, 0.0, 2.0, 0.0, &cx, &cy, &radius), "collinear points do not define a circle");

    expect(ucad_drawing_add_line(&drawing, 0.0, 0.0, 10.0, 0.0) && ucad_drawing_add_line(&drawing, 0.0, 0.0, 0.0, 10.0),
           "perpendicular tangent lines");
    expect(ucad_circle_tangent(&drawing, 5.0, 0.0, 0.0, 5.0, 1.0, 0.0, &cx, &cy) == 1 && near(cx, 1.0) && near(cy, 1.0),
           "tangent to two perpendicular lines");
    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    expect(ucad_drawing_add_line(&drawing, 0.0, 0.0, 10.0, 0.0) && ucad_drawing_add_circle(&drawing, 5.0, 5.0, 1.0),
           "a line and a circle to tangent");
    expect(ucad_circle_tangent(&drawing, 5.0, 0.0, 5.0, 4.0, 2.0, 0.0, &cx, &cy) == 1 && near(cx, 5.0) && near(cy, 2.0),
           "tangent to a line and a circle");
    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    expect(ucad_drawing_add_circle(&drawing, 0.0, 0.0, 1.0) && ucad_drawing_add_circle(&drawing, 6.0, 0.0, 1.0),
           "two circles to tangent");
    expect(ucad_circle_tangent(&drawing, 1.0, 0.0, 5.0, 0.0, 2.0, 0.0, &cx, &cy) == 1 && near(cx, 3.0) && near(cy, 0.0),
           "tangent to two circles");
    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    expect(ucad_drawing_add_line(&drawing, 0.0, 0.0, 10.0, 0.0) && ucad_drawing_add_line(&drawing, 0.0, 4.0, 10.0, 4.0),
           "parallel tangent lines");
    expect(ucad_circle_tangent(&drawing, 1.0, 0.0, 3.0, 4.0, 2.0, 0.0, &cx, &cy) == 1 && near(cx, 2.0) && near(cy, 2.0),
           "tangent to two parallel lines");
    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    {
        double ang = 20.0 * 3.141592653589793 / 180.0;
        UcadEntity *arc = NULL;
        expect(ucad_drawing_add_circle(&drawing, 0.0, 0.0, 5.0) && ucad_drawing_add_line(&drawing, 5.0, -10.0, 5.0, 10.0),
               "an internal tangent pair");
        expect(ucad_circle_tangent(&drawing, 5.0 * cos(ang), 5.0 * sin(ang), 5.0, 1.0, 2.0, 0.0, &cx, &cy) == 1 &&
                   near(cx, 3.0) && near(cy, 0.0),
               "the nearer center wins when the tangent points match");
        ucad_drawing_free(&drawing);
        ucad_drawing_init(&drawing);
        arc = add_kind(&drawing, UCAD_ENT_ARC);
        expect(arc != NULL, "arc storage");
        if (arc) {
            arc->x = 0.0;
            arc->y = 0.0;
            arc->u0 = 2.0;
            arc->u1 = 0.0;
            arc->u2 = 180.0;
        }
        expect(ucad_drawing_add_line(&drawing, -10.0, 3.0, 10.0, 3.0), "a line above the arc");
        expect(ucad_circle_tangent(&drawing, 0.0, 2.0, 0.0, 3.0, 0.5, 0.0, &cx, &cy) == 1 && near(cx, 0.0) &&
                   near(cy, 2.5),
               "tangent to an arc and a line");
    }
    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    expect(ucad_drawing_add_rect(&drawing, 0.0, 0.0, 10.0, 10.0) && ucad_drawing_add_line(&drawing, 0.0, 12.0, 10.0, 12.0),
           "a polyline edge and a line");
    expect(ucad_circle_tangent(&drawing, 5.0, 10.0, 5.0, 12.0, 1.0, 0.0, &cx, &cy) == 1 && near(cx, 5.0) && near(cy, 11.0),
           "tangent to a polyline edge");
    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    expect(ucad_drawing_add_line(&drawing, 0.0, 0.0, 10.0, 0.0), "one tangent line");
    expect(ucad_circle_tangent(&drawing, 5.0, 0.05, 5.0, 0.0, 1.0, 0.0, &cx, &cy) == -1, "pad 0 misses a point off the line");
    expect(ucad_circle_tangent(&drawing, 5.0, 0.05, 5.0, 0.0, 1.0, 0.1, &cx, &cy) == 0,
           "a wider pad finds the line twice");
    expect(ucad_circle_tangent(&drawing, 100.0, 100.0, 200.0, 200.0, 1.0, 0.0, &cx, &cy) == -1, "a miss finds no object");

    ucad_shell_init(&shell);
    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    submit_text(&shell, &view, &tune, NULL, "circle 0,0 1");
    expect(strcmp(shell.status, "No drawing") == 0 && shell.draw_mode == UCAD_DRAW_NONE, "circle with a null drawing");
    expect(!drawing.modified, "a new drawing is unchanged");
    submit_text(&shell, &view, &tune, &drawing, "circle 3");
    expect(strcmp(shell.status, "Point or option keyword required.") == 0 && ucad_drawing_model_count(&drawing) == 0,
           "a bare number is not a center");
    submit_text(&shell, &view, &tune, &drawing, "");
    expect(strcmp(shell.status, "Ready") == 0, "enter at the first circle prompt ends it");
    submit_text(&shell, &view, &tune, &drawing, "circle");
    expect(strcmp(shell.status, "Specify center point for circle or [3P/2P/Ttr (tan tan radius)]:") == 0,
           "circle asks for a center");
    submit_text(&shell, &view, &tune, &drawing, "0,0 -2");
    expect(strcmp(shell.status, "Value must be positive and nonzero.") == 0 && shell.draw_mode == UCAD_DRAW_CIRCLE &&
               !drawing.modified,
           "a negative radius is rejected");
    expect(ucad_shell_key(&shell, UCAD_KEY_ESCAPE, 1) == UCAD_SHELL_HANDLED && strcmp(shell.status, "*Cancel*") == 0 &&
               shell.draw_mode == UCAD_DRAW_NONE,
           "escape cancels a circle and adds nothing");

    submit_text(&shell, &view, &tune, &drawing, "circle 1,2 3");
    circle = last_circle(&drawing);
    expect(circle && strcmp(shell.status, "Circle") == 0 && near(circle->x, 1.0) && near(circle->y, 2.0) &&
               near(circle->u0, 3.0) && circle->color == 256 && circle->ltype == -1 && circle->weight == -1 &&
               circle->layer == 0 && drawing.modified,
           "circle 1,2 3 stores a bylayer circle");
    expect(shell.have_last && near(shell.last_x, 1.0) && near(shell.last_y, 2.0), "the center becomes the last point");
    submit_text(&shell, &view, &tune, &drawing, "circle @2,0 1");
    circle = last_circle(&drawing);
    expect(circle && near(circle->x, 3.0) && near(circle->y, 2.0) && near(circle->u0, 1.0),
           "the next circle is relative to the center");
    submit_text(&shell, &view, &tune, &drawing, "circle 0,0 4,0");
    circle = last_circle(&drawing);
    expect(circle && near(circle->x, 0.0) && near(circle->y, 0.0) && near(circle->u0, 4.0),
           "a second point sets the radius");
    submit_text(&shell, &view, &tune, &drawing, "circle 0,0 d 10");
    circle = last_circle(&drawing);
    expect(circle && near(circle->u0, 5.0), "d takes the diameter");
    submit_text(&shell, &view, &tune, &drawing, "circle 0,0 d 6,0");
    circle = last_circle(&drawing);
    expect(circle && near(circle->u0, 3.0), "a point sets the diameter");
    submit_text(&shell, &view, &tune, &drawing, "circle");
    expect(strcmp(shell.status, "Specify center point for circle or [3P/2P/Ttr (tan tan radius)]:") == 0,
           "circle starts again");
    submit_text(&shell, &view, &tune, &drawing, "8,8");
    expect(strcmp(shell.status, "Specify radius of circle or [Diameter] <3>:") == 0, "the radius prompt offers the last radius");
    submit_text(&shell, &view, &tune, &drawing, "");
    circle = last_circle(&drawing);
    expect(circle && near(circle->x, 8.0) && near(circle->y, 8.0) && near(circle->u0, 3.0) &&
               strcmp(shell.status, "Circle") == 0,
           "enter repeats the last radius");
    submit_text(&shell, &view, &tune, &drawing, "circle");
    submit_text(&shell, &view, &tune, &drawing, "1,1");
    submit_text(&shell, &view, &tune, &drawing, "d");
    expect(strcmp(shell.status, "Specify diameter of circle <6>:") == 0, "diameter offers twice the last radius");
    submit_text(&shell, &view, &tune, &drawing, "");
    circle = last_circle(&drawing);
    expect(circle && near(circle->x, 1.0) && near(circle->y, 1.0) && near(circle->u0, 3.0), "enter accepts that diameter");

    submit_text(&shell, &view, &tune, &drawing, "circle 2p");
    expect(strcmp(shell.status, "Specify first end point of circle's diameter:") == 0, "2p asks for the first end");
    submit_text(&shell, &view, &tune, &drawing, "");
    expect(strcmp(shell.status, "Ready") == 0, "enter before the diameter is complete adds nothing");
    submit_text(&shell, &view, &tune, &drawing, "circle 2p 0,0 6,0");
    circle = last_circle(&drawing);
    expect(circle && near(circle->x, 3.0) && near(circle->y, 0.0) && near(circle->u0, 3.0), "2p uses the diameter");
    submit_text(&shell, &view, &tune, &drawing, "circle 2p 1,1 1,1");
    expect(strcmp(shell.status, "Circle does not exist.") == 0 && shell.draw_mode == UCAD_DRAW_CIRCLE,
           "coincident 2p points do not make a circle");
    ucad_shell_key(&shell, UCAD_KEY_ESCAPE, 1);

    submit_text(&shell, &view, &tune, &drawing, "circle 3p 0,0 4,0 0,2");
    circle = last_circle(&drawing);
    expect(circle && near(circle->x, 2.0) && near(circle->y, 1.0) && near(circle->u0, sqrt(5.0)),
           "3p stores the circle through the three points");
    submit_text(&shell, &view, &tune, &drawing, "circle 3p 0,0 1,0 2,0");
    expect(strcmp(shell.status, "Circle does not exist.") == 0 && shell.draw_mode == UCAD_DRAW_CIRCLE,
           "collinear 3p points do not make a circle");
    ucad_shell_key(&shell, UCAD_KEY_ESCAPE, 1);
    expect(shell.circle_radius > 0.0, "cancel keeps the last radius");

    submit_text(&shell, &view, &tune, &drawing, "circle d");
    expect(strcmp(shell.status, "Point or option keyword required.") == 0, "diameter is not a center option");
    ucad_shell_key(&shell, UCAD_KEY_ESCAPE, 1);
    submit_text(&shell, &view, &tune, &drawing, "circle 0,0 3p");
    expect(strcmp(shell.status, "Point or option keyword required.") == 0 && shell.draw_mode == UCAD_DRAW_CIRCLE,
           "3p is only offered at the first prompt");
    ucad_shell_key(&shell, UCAD_KEY_ESCAPE, 1);

    {
        int before = ucad_drawing_model_count(&drawing);
        submit_text(&shell, &view, &tune, &drawing, "circle 9,9 2");
        expect(ucad_shell_key(&shell, UCAD_KEY_RETURN, 1) == UCAD_SHELL_SUBMIT, "enter repeats circle");
        ucad_shell_submit(&shell, &view, &tune, 2.0f, &drawing, 800.0f, 600.0f);
        circle = last_circle(&drawing);
        expect(circle && ucad_drawing_model_count(&drawing) == before + 2 && near(circle->x, 9.0) && near(circle->u0, 2.0),
               "repeating circle uses the same arguments");
    }

    layer = ucad_layer_add(&drawing);
    ucad_layer_set_current(&drawing, layer);
    submit_text(&shell, &view, &tune, &drawing, "circle 4,4 1");
    circle = last_circle(&drawing);
    expect(layer > 0 && circle && circle->layer == layer && circle->color == 256, "circle uses the current layer");

    ucad_shell_init(&shell);
    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    expect(ucad_drawing_add_line(&drawing, 0.0, 0.0, 10.0, 0.0) && ucad_drawing_add_line(&drawing, 0.0, 0.0, 0.0, 10.0),
           "lines for the tangent command");
    submit_text(&shell, &view, &tune, &drawing, "circle t 5,0 0,5 1");
    circle = last_circle(&drawing);
    expect(circle && near(circle->x, 1.0) && near(circle->y, 1.0) && near(circle->u0, 1.0) &&
               strcmp(shell.status, "Circle") == 0,
           "circle t draws the tangent circle");
    submit_text(&shell, &view, &tune, &drawing, "circle");
    submit_text(&shell, &view, &tune, &drawing, "t");
    expect(strcmp(shell.status, "Specify point on object for first tangent of circle:") == 0, "t asks for the first object");
    ucad_shell_pick(&shell, &drawing, 5.0, 0.0, 0.0);
    ucad_shell_pick(&shell, &drawing, 0.0, 5.0, 0.0);
    ucad_shell_pick(&shell, &drawing, 0.0, 4.0, 0.0);
    circle = last_circle(&drawing);
    expect(circle && near(circle->x, 1.0) && near(circle->y, 1.0) && near(circle->u0, 1.0),
           "picks place a tangent circle");
    submit_text(&shell, &view, &tune, &drawing, "circle t 8,0 9,0 1");
    expect(strcmp(shell.status, "Circle does not exist.") == 0, "two picks on one line do not make a circle");
    ucad_shell_key(&shell, UCAD_KEY_ESCAPE, 1);
    submit_text(&shell, &view, &tune, &drawing, "circle t 100,100 200,200 1");
    expect(strcmp(shell.status, "No tangent object found.") == 0 && shell.draw_mode == UCAD_DRAW_CIRCLE,
           "a missed tangent object stays in the command");
    ucad_shell_key(&shell, UCAD_KEY_ESCAPE, 1);

    expect(ucad_dxf_save(&drawing, "/tmp/ucad-circle-cmd.dxf", &unwritten, error, sizeof error) && unwritten == 0,
           "the circle drawing saves");
    {
        UcadDrawing loaded;
        ucad_drawing_init(&loaded);
        expect(ucad_dxf_load(&loaded, "/tmp/ucad-circle-cmd.dxf", error, sizeof error), "the circle drawing loads");
        circle = last_circle(&loaded);
        expect(circle && near(circle->x, 1.0) && near(circle->y, 1.0) && near(circle->u0, 1.0),
               "a saved circle keeps its center and radius");
        ucad_drawing_free(&loaded);
    }
    remove("/tmp/ucad-circle-cmd.dxf");

    {
        UcadLayout layout;
        UcadFrame frame;
        UcadJobs *jobs = ucad_jobs_create(0);
        float sx = 0.0f;
        float sy = 0.0f;
        int base = 0;
        ucad_drawing_free(&drawing);
        ucad_drawing_init(&drawing);
        ucad_layout_build(&layout, 800.0f, 600.0f, 1.0f, 0, 0.0f);
        memset(&frame, 0, sizeof frame);
        expect(jobs != NULL, "circle preview job pool");
        if (jobs) {
            ucad_shell_init(&shell);
            shell.osnap_on = 0;
            ucad_scene_build(&frame, jobs, &view, &layout, &shell, &tune, 2.0, 0.0, 1, 60.0, "test", &drawing);
            base = white_lines(&frame);
            shell.draw_mode = UCAD_DRAW_CIRCLE;
            shell.circle_kind = UCAD_CIRCLE_CENTER;
            shell.draw_points = 1;
            shell.draw_x = 0.0;
            shell.draw_y = 0.0;
            ucad_frame_reset(&frame);
            ucad_scene_build(&frame, jobs, &view, &layout, &shell, &tune, 2.0, 0.0, 1, 60.0, "test", &drawing);
            screen_point(&view, layout.viewport, 2.0, 0.0, &sx, &sy);
            expect(white_lines(&frame) == base + 48 && near_white_line(&frame, sx, sy),
                   "the radius rubber-band is a white circle");
            shell.circle_kind = UCAD_CIRCLE_DIAMETER;
            ucad_frame_reset(&frame);
            ucad_scene_build(&frame, jobs, &view, &layout, &shell, &tune, 4.0, 0.0, 1, 60.0, "test", &drawing);
            screen_point(&view, layout.viewport, 2.0, 0.0, &sx, &sy);
            expect(near_white_line(&frame, sx, sy), "diameter preview uses half the distance");
            screen_point(&view, layout.viewport, 4.0, 0.0, &sx, &sy);
            expect(!near_white_line(&frame, sx, sy), "diameter preview stops at the radius");
            shell.circle_kind = UCAD_CIRCLE_3P;
            shell.draw_x0 = 0.0;
            shell.draw_y0 = 0.0;
            ucad_frame_reset(&frame);
            ucad_scene_build(&frame, jobs, &view, &layout, &shell, &tune, 4.0, 0.0, 1, 60.0, "test", &drawing);
            expect(white_lines(&frame) == base + 1, "the first 3p point previews a chord");
            ucad_frame_free(&frame);
            ucad_jobs_destroy(jobs);
        }
    }

    ucad_shell_init(&shell);
    submit_text(&shell, &view, &tune, &drawing, "circle");
    ucad_shell_text(&shell, 'c');
    {
        char ghost[80];
        ucad_shell_completion(&shell, &view, &tune, 2.0f, &drawing, ghost, sizeof ghost);
        expect(ghost[0] == 0, "completion stays quiet during circle");
        expect(ucad_shell_key(&shell, UCAD_KEY_TAB, 1) == UCAD_SHELL_HANDLED && strcmp(shell.command, "c") == 0,
               "tab does not complete during circle");
    }
    ucad_shell_key(&shell, UCAD_KEY_ESCAPE, 1);
    submit_text(&shell, &view, &tune, &drawing, "help");
    expect(strstr(shell.status, " circle ") != NULL && strlen(shell.status) + 1 < sizeof shell.status,
           "help lists circle and still fits");
    ucad_drawing_free(&drawing);
}

static int count_kind(const UcadDrawing *drawing, int kind)
{
    int count = 0;
    for (int i = 0; i < drawing->ent_count; i++) {
        if (drawing->entities[i].kind == kind) {
            count++;
        }
    }
    return count;
}

static int has_line(const UcadDrawing *drawing, double x0, double y0, double x1, double y1)
{
    for (int i = 0; i < drawing->ent_count; i++) {
        const UcadEntity *entity = &drawing->entities[i];
        if (entity->kind != UCAD_ENT_LINE) {
            continue;
        }
        int forward = near(entity->x, x0) && near(entity->y, y0) && near(entity->x2, x1) && near(entity->y2, y1);
        int back = near(entity->x, x1) && near(entity->y, y1) && near(entity->x2, x0) && near(entity->y2, y0);
        if (forward || back) {
            return 1;
        }
    }
    return 0;
}

static int poly_chain(const UcadDrawing *drawing, const double *xs, const double *ys, int n, int closed)
{
    const UcadEntity *entity = NULL;
    for (int i = 0; i < drawing->ent_count; i++) {
        if (drawing->entities[i].kind != UCAD_ENT_POLY) {
            continue;
        }
        if (entity) {
            return 0;
        }
        entity = &drawing->entities[i];
    }
    if (!entity || entity->nvert != n || entity->vert0 < 0 || entity->vert0 + n > drawing->vert_count) {
        return 0;
    }
    int is_closed = (entity->flags & UCAD_POLY_CLOSED) != 0;
    if ((closed != 0) != (is_closed != 0)) {
        return 0;
    }
    const UcadVertex *vert = &drawing->verts[entity->vert0];
    int turns = closed ? n : 1;
    for (int rot = 0; rot < turns; rot++) {
        int forward = 1;
        int back = 1;
        for (int i = 0; i < n; i++) {
            int f = closed ? (i + rot) % n : i;
            int b = closed ? (rot - i + n) % n : n - 1 - i;
            if (!near(vert[i].x, xs[f]) || !near(vert[i].y, ys[f]) || vert[i].bulge != 0.0) {
                forward = 0;
            }
            if (!near(vert[i].x, xs[b]) || !near(vert[i].y, ys[b])) {
                back = 0;
            }
        }
        if (forward || back) {
            return 1;
        }
    }
    return 0;
}

static UcadEntity *only_line(UcadDrawing *drawing)
{
    UcadEntity *found = NULL;
    for (int i = 0; i < drawing->ent_count; i++) {
        if (drawing->entities[i].kind != UCAD_ENT_LINE) {
            continue;
        }
        if (found) {
            return NULL;
        }
        found = &drawing->entities[i];
    }
    return found;
}

static void click_world(UcadShell *shell, UcadDrawing *drawing, const UcadView *view, UcadViewport viewport, double x,
                        double y, int shift)
{
    double sx = 0.0;
    double sy = 0.0;
    ucad_view_world_to_screen(view, viewport, x, y, &sx, &sy);
    ucad_shell_select_press(shell, drawing, sx, sy);
    ucad_shell_select_release(shell, drawing, view, viewport, sx, sy, shift);
}

static void drag_world(UcadShell *shell, UcadDrawing *drawing, const UcadView *view, UcadViewport viewport, double x0,
                       double y0, double x1, double y1, int shift)
{
    double sx0 = 0.0;
    double sy0 = 0.0;
    double sx1 = 0.0;
    double sy1 = 0.0;
    ucad_view_world_to_screen(view, viewport, x0, y0, &sx0, &sy0);
    ucad_view_world_to_screen(view, viewport, x1, y1, &sx1, &sy1);
    ucad_shell_select_press(shell, drawing, sx0, sy0);
    ucad_shell_select_move(shell, sx1, sy1);
    ucad_shell_select_release(shell, drawing, view, viewport, sx1, sy1, shift);
}

static int accent_through(const UcadFrame *frame, float x, float y)
{
    for (int i = 0; i < frame->line_count; i++) {
        const UcadLine *line = &frame->lines[i];
        if (!same_rgb(line->color, 0x007ACC)) {
            continue;
        }
        float mid_x = (line->x0 + line->x1) * 0.5f;
        float mid_y = (line->y0 + line->y1) * 0.5f;
        if (fabsf(mid_x - x) < 2.0f && fabsf(mid_y - y) < 2.0f) {
            return 1;
        }
    }
    return 0;
}

static int accent_grip_at(const UcadFrame *frame, float x, float y)
{
    for (int i = 0; i < frame->rect_count; i++) {
        const UcadRect *rect = &frame->rects[i];
        if (!same_rgb(rect->color, 0x007ACC) || rect->w < 4.5f || rect->w > 5.5f || rect->h < 4.5f || rect->h > 5.5f) {
            continue;
        }
        float cx = rect->x + rect->w * 0.5f;
        float cy = rect->y + rect->h * 0.5f;
        if (fabsf(cx - x) < 2.0f && fabsf(cy - y) < 2.0f) {
            return 1;
        }
    }
    return 0;
}

static void test_select(void)
{
    UcadTuning tune;
    ucad_tuning_default(&tune);
    tune.smooth_tau_sec = 0.0;
    UcadView view;
    ucad_view_init(&view, 10.0);
    UcadViewport viewport = {0.0f, 0.0f, 200.0f, 100.0f};
    UcadShell shell;
    ucad_shell_init(&shell);
    shell.osnap_on = 0;
    UcadDrawing drawing;
    ucad_drawing_init(&drawing);

    expect(ucad_drawing_add_line(&drawing, 0.0, 0.0, 10.0, 0.0), "select fixture line");
    expect(ucad_drawing_add_line(&drawing, 12.0, 0.0, 18.0, 0.0), "second line on the same layer");
    expect(drawing.entities[0].layer == 0 && drawing.entities[1].layer == 0 && drawing.entities[0].color == 256 &&
               drawing.entities[1].color == 256,
           "new lines stay bylayer on layer 0");
    click_world(&shell, &drawing, &view, viewport, 4.0, 0.0, 0);
    click_world(&shell, &drawing, &view, viewport, 14.0, 0.0, 0);
    expect(ucad_selection_count(&drawing) == 2 && drawing.entities[0].selected && drawing.entities[1].selected,
           "two lines on one layer can both be selected");
    click_world(&shell, &drawing, &view, viewport, 4.0, 0.0, 1);
    expect(ucad_selection_count(&drawing) == 1 && !drawing.entities[0].selected && drawing.entities[1].selected,
           "shift-click removes one line");
    click_world(&shell, &drawing, &view, viewport, 4.0, 0.0, 1);
    expect(ucad_selection_count(&drawing) == 2, "shift-click adds a line back");
    click_world(&shell, &drawing, &view, viewport, 0.0, 20.0, 1);
    expect(ucad_selection_count(&drawing) == 2, "shift-click on empty paper keeps the selection");
    click_world(&shell, &drawing, &view, viewport, 0.0, 20.0, 0);
    expect(ucad_selection_count(&drawing) == 0, "a click on empty paper clears the selection");

    drag_world(&shell, &drawing, &view, viewport, 2.0, -1.0, 4.0, 1.0, 0);
    expect(ucad_selection_count(&drawing) == 0, "a window misses a line that sticks out of the box");
    drag_world(&shell, &drawing, &view, viewport, 4.0, 1.0, 2.0, -1.0, 0);
    expect(ucad_selection_count(&drawing) == 1 && drawing.entities[0].selected && !drawing.entities[1].selected,
           "a right-to-left drag selects a line that crosses the box");
    drag_world(&shell, &drawing, &view, viewport, -1.0, -1.0, 11.0, 1.0, 0);
    expect(drawing.entities[0].selected && !drawing.entities[1].selected,
           "a left-to-right window keeps only the line inside it");
    drag_world(&shell, &drawing, &view, viewport, 11.0, -1.0, 20.0, 1.0, 0);
    expect(ucad_selection_count(&drawing) == 2, "a window adds the second line");
    drag_world(&shell, &drawing, &view, viewport, -1.0, -1.0, 11.0, 1.0, 1);
    expect(ucad_selection_count(&drawing) == 1 && !drawing.entities[0].selected && drawing.entities[1].selected,
           "shift and a window remove the lines inside it");
    drawing.entities[0].block_owned = 1;
    ucad_selection_clear(&drawing);
    drag_world(&shell, &drawing, &view, viewport, -1.0, -1.0, 20.0, 1.0, 0);
    expect(!drawing.entities[0].selected && drawing.entities[1].selected, "a block-owned line is not selected");
    drawing.entities[0].block_owned = 0;
    ucad_layer_set_off(&drawing, 0, 1);
    ucad_selection_clear(&drawing);
    click_world(&shell, &drawing, &view, viewport, 4.0, 0.0, 0);
    expect(ucad_selection_count(&drawing) == 0, "a line on a hidden layer is not selected");
    ucad_layer_set_off(&drawing, 0, 0);

    drawing.entities[0].color = 1;
    ucad_selection_clear(&drawing);
    click_world(&shell, &drawing, &view, viewport, 1.0, 0.0, 0);
    click_world(&shell, &drawing, &view, viewport, 14.0, 0.0, 0);
    drawing.modified = 0;
    submit_text(&shell, &view, &tune, &drawing, "join");
    expect(strcmp(shell.status, "Joined") == 0 && count_kind(&drawing, UCAD_ENT_LINE) == 1 &&
               has_line(&drawing, 0.0, 0.0, 18.0, 0.0),
           "join closes the gap between two collinear lines");
    {
        UcadEntity *joined = only_line(&drawing);
        expect(joined && joined->color == 1 && joined->layer == 0 && joined->selected && drawing.modified == 1,
               "the joined line keeps the first line's color and stays selected");
    }

    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    int layer = ucad_layer_add(&drawing);
    ucad_layer_set_current(&drawing, layer);
    expect(ucad_drawing_add_line(&drawing, 0.0, 0.0, 4.0, 0.0), "line on the new layer");
    ucad_layer_set_current(&drawing, 0);
    expect(ucad_drawing_add_line(&drawing, 6.0, 0.0, 10.0, 0.0), "line on layer 0");
    click_world(&shell, &drawing, &view, viewport, 1.0, 0.0, 0);
    click_world(&shell, &drawing, &view, viewport, 8.0, 0.0, 0);
    submit_text(&shell, &view, &tune, &drawing, "join");
    {
        UcadEntity *joined = only_line(&drawing);
        expect(joined && joined->layer == layer && has_line(&drawing, 0.0, 0.0, 10.0, 0.0),
               "join keeps the first line's layer");
    }

    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    expect(ucad_drawing_add_line(&drawing, 0.0, 0.0, 4.0, 0.0), "partial join base");
    expect(ucad_drawing_add_line(&drawing, 0.0, 0.0, 0.0, 6.0), "partial join corner");
    expect(ucad_drawing_add_line(&drawing, 6.0, 0.0, 10.0, 0.0), "partial join tail");
    click_world(&shell, &drawing, &view, viewport, 3.0, 0.0, 0);
    click_world(&shell, &drawing, &view, viewport, 0.0, 4.0, 0);
    click_world(&shell, &drawing, &view, viewport, 8.0, 0.0, 0);
    submit_text(&shell, &view, &tune, &drawing, "join");
    {
        static const double xs[3] = {10.0, 0.0, 0.0};
        static const double ys[3] = {0.0, 0.0, 6.0};
        expect(strcmp(shell.status, "Joined") == 0 && count_kind(&drawing, UCAD_ENT_LINE) == 0 &&
                   count_kind(&drawing, UCAD_ENT_POLY) == 1 && poly_chain(&drawing, xs, ys, 3, 0),
               "a corner that meets the collinear span becomes one polyline");
    }

    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    expect(ucad_drawing_add_line(&drawing, 0.0, 0.0, 4.0, 0.0), "separate corner base");
    expect(ucad_drawing_add_line(&drawing, 0.0, 1.0, 0.0, 6.0), "separate corner that misses");
    ucad_line_select_click(&drawing, 2.0, 0.0, 0.0, 0, 1);
    ucad_line_select_click(&drawing, 0.0, 4.0, 0.0, 0, 0);
    drawing.modified = 0;
    submit_text(&shell, &view, &tune, &drawing, "join");
    expect(strcmp(shell.status, "Lines must meet end to end.") == 0 && drawing.modified == 0 &&
               count_kind(&drawing, UCAD_ENT_LINE) == 2,
           "lines that do not meet stay separate");

    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    expect(ucad_drawing_add_line(&drawing, 10.0, 0.0, 6.0, 0.0), "reversed line");
    expect(ucad_drawing_add_line(&drawing, 0.0, 0.0, 3.0, 0.0), "forward line");
    ucad_line_select_click(&drawing, 8.0, 0.0, 0.0, 0, 1);
    ucad_line_select_click(&drawing, 1.0, 0.0, 0.0, 0, 0);
    expect(ucad_lines_join(&drawing) == 1 && has_line(&drawing, 0.0, 0.0, 10.0, 0.0),
           "join spans opposite directions");

    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    expect(ucad_drawing_add_line(&drawing, 0.0, 0.0, 8.0, 1.0), "skewed rectangle base");
    drawing.entities[0].color = 4;
    expect(ucad_drawing_add_line(&drawing, 8.0, 1.0, 9.0, 5.0), "skewed rectangle right");
    expect(ucad_drawing_add_line(&drawing, 9.0, 5.0, 1.0, 4.0), "skewed rectangle top");
    expect(ucad_drawing_add_line(&drawing, 1.0, 4.0, 0.0, 0.0), "skewed rectangle left");
    /* A diagonal is not an exact floating-point hit at pad 0. */
    ucad_line_select_click(&drawing, 4.0, 0.5, 1.0e-4, 0, 1);
    ucad_line_select_click(&drawing, 8.5, 3.0, 1.0e-4, 0, 0);
    ucad_line_select_click(&drawing, 5.0, 4.5, 1.0e-4, 0, 0);
    ucad_line_select_click(&drawing, 0.5, 2.0, 1.0e-4, 0, 0);
    expect(ucad_selection_count(&drawing) == 4, "the four rectangle lines are selected");
    expect(ucad_lines_join(&drawing) == 1 && count_kind(&drawing, UCAD_ENT_LINE) == 0 &&
               count_kind(&drawing, UCAD_ENT_POLY) == 1,
           "a snapped rectangle joins into one polyline");
    {
        static const double xs[4] = {0.0, 8.0, 9.0, 1.0};
        static const double ys[4] = {0.0, 1.0, 5.0, 4.0};
        const UcadEntity *shape = NULL;
        for (int i = 0; i < drawing.ent_count; i++) {
            if (drawing.entities[i].kind == UCAD_ENT_POLY) {
                shape = &drawing.entities[i];
            }
        }
        expect(shape && shape->color == 4 && shape->selected && (shape->flags & UCAD_POLY_CLOSED) &&
                   poly_chain(&drawing, xs, ys, 4, 1),
               "the joined rectangle is a closed polyline in the first line's color");
    }

    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    expect(ucad_drawing_add_line(&drawing, 0.0, 0.0, 10.0, 0.0), "tee arm");
    expect(ucad_drawing_add_line(&drawing, 10.0, 0.0, 20.0, 0.0), "tee arm continued");
    expect(ucad_drawing_add_line(&drawing, 10.0, 0.0, 10.0, 4.0), "tee stem");
    ucad_line_select_click(&drawing, 5.0, 0.0, 0.0, 0, 1);
    ucad_line_select_click(&drawing, 15.0, 0.0, 0.0, 0, 0);
    ucad_line_select_click(&drawing, 10.0, 2.0, 0.0, 0, 0);
    expect(ucad_lines_join(&drawing) == 1 && has_line(&drawing, 0.0, 0.0, 20.0, 0.0) &&
               has_line(&drawing, 10.0, 0.0, 10.0, 4.0),
           "a stem that meets the middle of a span stays a line");

    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    expect(ucad_drawing_add_line(&drawing, 0.0, 0.0, 10.0, 0.0), "break line");
    expect(ucad_line_label_set(&drawing, 0, "A", 0.2, 0.0, 1.0), "label before the break");
    click_world(&shell, &drawing, &view, viewport, 5.0, 0.0, 0);
    submit_text(&shell, &view, &tune, &drawing, "break 4,0 6,0");
    expect(strcmp(shell.status, "Break") == 0 && has_line(&drawing, 0.0, 0.0, 4.0, 0.0) &&
               has_line(&drawing, 6.0, 0.0, 10.0, 0.0) && ucad_selection_count(&drawing) == 0,
           "break removes the span between two points");
    {
        int kept = 0;
        for (int i = 0; i < drawing.ent_count; i++) {
            double x = 0.0;
            double y = 0.0;
            double angle = 0.0;
            double width = 0.0;
            double height = 0.0;
            if (ucad_line_label_geom(&drawing, i, &x, &y, &angle, &width, &height)) {
                kept++;
                expect(near(x, 2.0) && near(y, 0.0), "a label before the gap stays on the first piece");
            }
        }
        expect(kept == 1, "the gap does not keep a second label");
    }

    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    expect(ucad_drawing_add_line(&drawing, 0.0, 0.0, 10.0, 0.0), "point-break line");
    ucad_line_select_click(&drawing, 5.0, 0.0, 0.0, 0, 1);
    submit_text(&shell, &view, &tune, &drawing, "break 5,0 @");
    expect(strcmp(shell.status, "Break") == 0 && has_line(&drawing, 0.0, 0.0, 5.0, 0.0) &&
               has_line(&drawing, 5.0, 0.0, 10.0, 0.0),
           "break @ splits a line without a gap");

    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    expect(ucad_drawing_add_line(&drawing, 0.0, 0.0, 10.0, 0.0), "trim line");
    ucad_line_select_click(&drawing, 5.0, 0.0, 0.0, 0, 1);
    submit_text(&shell, &view, &tune, &drawing, "br 2,0 -5,0");
    expect(strcmp(shell.status, "Break") == 0 && count_kind(&drawing, UCAD_ENT_LINE) == 1 &&
               has_line(&drawing, 2.0, 0.0, 10.0, 0.0),
           "a break past the end shortens the line");

    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    expect(ucad_drawing_add_line(&drawing, 0.0, 0.0, 10.0, 0.0), "delete-break line");
    ucad_line_select_click(&drawing, 5.0, 0.0, 0.0, 0, 1);
    submit_text(&shell, &view, &tune, &drawing, "break 0,0 10,0");
    expect(strcmp(shell.status, "Break") == 0 && count_kind(&drawing, UCAD_ENT_LINE) == 0,
           "a break across the whole line removes it");

    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    expect(ucad_drawing_add_line(&drawing, 0.0, 0.0, 10.0, 0.0), "endpoint line");
    ucad_line_select_click(&drawing, 5.0, 0.0, 0.0, 0, 1);
    drawing.modified = 0;
    submit_text(&shell, &view, &tune, &drawing, "break 0,0 @");
    expect(strcmp(shell.status, "Object does not break.") == 0 && has_line(&drawing, 0.0, 0.0, 10.0, 0.0) &&
               drawing.modified == 0 && ucad_selection_count(&drawing) == 1,
           "a break at an endpoint leaves the line");

    ucad_selection_clear(&drawing);
    submit_text(&shell, &view, &tune, &drawing, "break");
    expect(strcmp(shell.status, "Select object:") == 0 && shell.pick_phase == UCAD_PICK_BREAK_OBJECT,
           "break with no selection asks for one line");
    click_world(&shell, &drawing, &view, viewport, 0.0, 8.0, 0);
    expect(strcmp(shell.status, "No line") == 0 && shell.pick_phase == UCAD_PICK_BREAK_OBJECT, "a missed break pick stays");
    click_world(&shell, &drawing, &view, viewport, 2.0, 0.0, 0);
    expect(shell.pick_phase == UCAD_PICK_BREAK_SECOND && strcmp(shell.status, "Specify second break point or [First point]:") == 0,
           "the break pick is the first point");
    submit_text(&shell, &view, &tune, &drawing, "f");
    expect(shell.pick_phase == UCAD_PICK_BREAK_FIRST && strcmp(shell.status, "Specify first break point:") == 0,
           "f picks the first break point again");
    submit_text(&shell, &view, &tune, &drawing, "3,0 8,0");
    expect(strcmp(shell.status, "Break") == 0 && has_line(&drawing, 0.0, 0.0, 3.0, 0.0) &&
               has_line(&drawing, 8.0, 0.0, 10.0, 0.0),
           "typed break points follow f");

    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    expect(ucad_drawing_add_line(&drawing, 0.0, 0.0, 4.0, 0.0), "prompt join first");
    submit_text(&shell, &view, &tune, &drawing, "join");
    expect(strcmp(shell.status, "Select objects:") == 0 && shell.pick_phase == UCAD_PICK_JOIN, "join asks for lines");
    submit_text(&shell, &view, &tune, &drawing, "1,0");
    expect(ucad_selection_count(&drawing) == 1 && shell.pick_phase == UCAD_PICK_JOIN, "a typed point selects a line");
    click_world(&shell, &drawing, &view, viewport, 0.0, 8.0, 0);
    expect(ucad_selection_count(&drawing) == 1, "a miss during join keeps the lines already selected");
    submit_text(&shell, &view, &tune, &drawing, "");
    expect(strcmp(shell.status, "Select at least two lines.") == 0 && shell.pick_phase == UCAD_PICK_NONE,
           "enter with one line ends join");
    expect(ucad_drawing_add_line(&drawing, 6.0, 0.0, 10.0, 0.0), "prompt join second");
    ucad_line_select_click(&drawing, 8.0, 0.0, 0.0, 0, 0);
    submit_text(&shell, &view, &tune, &drawing, "join");
    expect(strcmp(shell.status, "Joined") == 0 && has_line(&drawing, 0.0, 0.0, 10.0, 0.0),
           "join uses the lines already selected");

    ucad_shell_init(&shell);
    shell.osnap_on = 0;
    ucad_shell_text(&shell, 'j');
    {
        char ghost[80];
        ucad_shell_completion(&shell, &view, &tune, 2.0f, &drawing, ghost, sizeof ghost);
        expect(strcmp(ghost, "oin") == 0, "j completes to join");
    }
    ucad_shell_key(&shell, UCAD_KEY_ESCAPE, 1);
    ucad_shell_text(&shell, 'b');
    {
        char ghost[80];
        ucad_shell_completion(&shell, &view, &tune, 2.0f, &drawing, ghost, sizeof ghost);
        expect(strcmp(ghost, "reak") == 0, "b completes to break");
    }
    ucad_shell_key(&shell, UCAD_KEY_ESCAPE, 1);
    ucad_shell_text(&shell, 'p');
    ucad_shell_text(&shell, 'a');
    {
        char ghost[80];
        ucad_shell_completion(&shell, &view, &tune, 2.0f, &drawing, ghost, sizeof ghost);
        expect(strcmp(ghost, "n <0, 0>: ") == 0, "pa still completes to pan");
    }
    ucad_shell_key(&shell, UCAD_KEY_ESCAPE, 1);
    ucad_shell_text(&shell, 'p');
    ucad_shell_text(&shell, 'a');
    ucad_shell_text(&shell, 'r');
    {
        char ghost[80];
        ucad_shell_completion(&shell, &view, &tune, 2.0f, &drawing, ghost, sizeof ghost);
        expect(ghost[0] == 0, "par does not complete");
    }
    ucad_shell_key(&shell, UCAD_KEY_ESCAPE, 1);
    ucad_shell_text(&shell, 'e');
    {
        char ghost[80];
        ucad_shell_completion(&shell, &view, &tune, 2.0f, &drawing, ghost, sizeof ghost);
        expect(strcmp(ghost, "rase") == 0, "e completes to erase");
    }
    ucad_shell_key(&shell, UCAD_KEY_ESCAPE, 1);
    ucad_shell_text(&shell, 'e');
    ucad_shell_text(&shell, 'x');
    {
        char ghost[80];
        ucad_shell_completion(&shell, &view, &tune, 2.0f, &drawing, ghost, sizeof ghost);
        expect(strcmp(ghost, "plode") == 0, "ex completes to explode");
    }
    ucad_shell_key(&shell, UCAD_KEY_ESCAPE, 1);

    ucad_selection_clear(&drawing);
    click_world(&shell, &drawing, &view, viewport, 2.0, 0.0, 0);
    expect(ucad_selection_count(&drawing) == 1, "the joined line can be selected");
    ucad_shell_escape(&shell, &drawing);
    expect(ucad_selection_count(&drawing) == 0 && strcmp(shell.status, "*Cancel*") == 0, "escape clears the selection");

    shell.label_drag = 1;
    ucad_shell_select_press(&shell, &drawing, 10.0, 10.0);
    expect(!shell.sel_down, "a label drag does not start a selection box");
    shell.label_drag = 0;
    shell.draw_mode = UCAD_DRAW_LINE;
    ucad_shell_select_press(&shell, &drawing, 10.0, 10.0);
    expect(!shell.sel_down, "a draw command does not start a selection box");
    shell.draw_mode = UCAD_DRAW_NONE;

    {
        UcadLayout layout;
        UcadFrame frame;
        UcadJobs *jobs = ucad_jobs_create(0);
        float sx = 0.0f;
        float sy = 0.0f;
        ucad_layout_build(&layout, 800.0f, 600.0f, 1.0f, 0, 0.0f);
        memset(&frame, 0, sizeof frame);
        expect(jobs != NULL, "selection highlight job pool");
        if (jobs) {
            ucad_view_init(&view, 16.0);
            ucad_shell_init(&shell);
            shell.osnap_on = 0;
            ucad_selection_clear(&drawing);
            click_world(&shell, &drawing, &view, layout.viewport, 5.0, 0.0, 0);
            ucad_scene_build(&frame, jobs, &view, &layout, &shell, &tune, 0.0, 0.0, 0, 60.0, "test", &drawing);
            screen_point(&view, layout.viewport, 5.0, 0.0, &sx, &sy);
            expect(accent_through(&frame, sx, sy), "a selected line is drawn in accent blue");
            ucad_frame_reset(&frame);
            ucad_selection_clear(&drawing);
            ucad_scene_build(&frame, jobs, &view, &layout, &shell, &tune, 0.0, 0.0, 0, 60.0, "test", &drawing);
            expect(!accent_through(&frame, sx, sy), "clearing the selection drops the accent line");
            shell.sel_dragging = 1;
            shell.sel_x0 = layout.viewport.x + layout.viewport.w * 0.6f;
            shell.sel_y0 = layout.viewport.y + 30.0f;
            shell.sel_x1 = layout.viewport.x + 30.0f;
            shell.sel_y1 = layout.viewport.y + 90.0f;
            ucad_frame_reset(&frame);
            ucad_scene_build(&frame, jobs, &view, &layout, &shell, &tune, 0.0, 0.0, 0, 60.0, "test", &drawing);
            int green = 0;
            for (int i = 0; i < frame.line_count; i++) {
                if (same_rgb(frame.lines[i].color, 0x6FCF97)) {
                    green = 1;
                }
            }
            expect(green, "a right-to-left drag draws a green box");
            ucad_frame_free(&frame);
            ucad_jobs_destroy(jobs);
        }
    }

    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    ucad_view_init(&view, 10.0);
    ucad_shell_init(&shell);
    shell.osnap_on = 0;
    submit_text(&shell, &view, &tune, &drawing, "part");
    expect(strcmp(shell.status, "Unknown command: part") == 0, "part is not a command");

    expect(ucad_drawing_add_rect(&drawing, 0.0, 0.0, 10.0, 4.0), "rectangle to explode");
    drawing.entities[0].color = 5;
    drawing.entities[0].truecolor = -1;
    click_world(&shell, &drawing, &view, viewport, 5.0, 0.0, 0);
    expect(ucad_selection_model_count(&drawing) == 1 && drawing.entities[0].selected &&
               ucad_selection_count(&drawing) == 0,
           "a click selects a rectangle");
    click_world(&shell, &drawing, &view, viewport, 5.0, 0.0, 1);
    expect(!drawing.entities[0].selected, "shift-click removes a rectangle");
    drag_world(&shell, &drawing, &view, viewport, 2.0, 1.0, 4.0, 2.0, 0);
    expect(!drawing.entities[0].selected, "a window misses a rectangle that sticks out");
    drag_world(&shell, &drawing, &view, viewport, 8.0, -1.0, 2.0, 1.0, 0);
    expect(drawing.entities[0].selected, "a right-to-left drag selects a rectangle that crosses the box");
    ucad_selection_clear(&drawing);
    drag_world(&shell, &drawing, &view, viewport, -1.0, -1.0, 11.0, 5.0, 0);
    expect(drawing.entities[0].selected, "a window selects a rectangle wholly inside it");
    drawing.modified = 0;
    submit_text(&shell, &view, &tune, &drawing, "explode");
    expect(strcmp(shell.status, "Exploded") == 0 && count_kind(&drawing, UCAD_ENT_POLY) == 0 &&
               count_kind(&drawing, UCAD_ENT_LINE) == 4 && has_line(&drawing, 0.0, 0.0, 10.0, 0.0) &&
               has_line(&drawing, 10.0, 0.0, 10.0, 4.0) && has_line(&drawing, 10.0, 4.0, 0.0, 4.0) &&
               has_line(&drawing, 0.0, 4.0, 0.0, 0.0) && drawing.modified == 1,
           "explode turns a rectangle into four lines");
    {
        int kept = 1;
        for (int i = 0; i < drawing.ent_count; i++) {
            if (drawing.entities[i].kind != UCAD_ENT_LINE) {
                continue;
            }
            if (drawing.entities[i].color != 5 || drawing.entities[i].selected || drawing.entities[i].layer != 0) {
                kept = 0;
            }
        }
        expect(kept, "exploded lines keep the polyline color and are not selected");
    }

    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    expect(ucad_drawing_add_line(&drawing, 0.0, 0.0, 8.0, 0.0), "line beside a rectangle");
    expect(ucad_drawing_add_rect(&drawing, 0.0, 2.0, 6.0, 6.0), "second rectangle");
    drawing.entities[1].color = 3;
    click_world(&shell, &drawing, &view, viewport, 4.0, 0.0, 0);
    click_world(&shell, &drawing, &view, viewport, 3.0, 2.0, 0);
    submit_text(&shell, &view, &tune, &drawing, "x");
    expect(strcmp(shell.status, "Exploded") == 0 && count_kind(&drawing, UCAD_ENT_POLY) == 0 &&
               count_kind(&drawing, UCAD_ENT_LINE) == 5 && has_line(&drawing, 0.0, 0.0, 8.0, 0.0) &&
               drawing.entities[0].selected && ucad_selection_count(&drawing) == 1,
           "x explodes the rectangle and leaves the line selected");

    ucad_selection_clear(&drawing);
    drawing.modified = 0;
    click_world(&shell, &drawing, &view, viewport, 4.0, 0.0, 0);
    submit_text(&shell, &view, &tune, &drawing, "explode");
    expect(strcmp(shell.status, "Cannot explode.") == 0 && drawing.modified == 0 &&
               count_kind(&drawing, UCAD_ENT_LINE) == 5 && ucad_selection_count(&drawing) == 1,
           "a line cannot explode");

    ucad_selection_clear(&drawing);
    submit_text(&shell, &view, &tune, &drawing, "explode");
    expect(strcmp(shell.status, "Select objects:") == 0 && shell.pick_phase == UCAD_PICK_EXPLODE,
           "explode with nothing selected asks for objects");
    click_world(&shell, &drawing, &view, viewport, 0.0, 20.0, 0);
    expect(ucad_selection_model_count(&drawing) == 0 && shell.pick_phase == UCAD_PICK_EXPLODE,
           "a miss during explode keeps the prompt");
    submit_text(&shell, &view, &tune, &drawing, "1,2");
    expect(ucad_selection_model_count(&drawing) == 1 && shell.pick_phase == UCAD_PICK_EXPLODE,
           "a typed point selects a line during explode");
    submit_text(&shell, &view, &tune, &drawing, "");
    expect(strcmp(shell.status, "Cannot explode.") == 0 && shell.pick_phase == UCAD_PICK_NONE,
           "enter on a selected line reports that it cannot explode");

    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    expect(ucad_drawing_add_line(&drawing, 0.0, 0.0, 0.0, 0.0), "bulge polyline for explode");
    {
        UcadVertex *verts = calloc(2, sizeof(UcadVertex));
        expect(verts != NULL, "explode bulge vertices");
        if (verts) {
            verts[0].bulge = 1.0;
            verts[0].sw = 0.5;
            verts[1].x = 10.0;
            drawing.verts = verts;
            drawing.vert_count = 2;
            drawing.vert_cap = 2;
            drawing.entities[0].kind = UCAD_ENT_POLY;
            drawing.entities[0].vert0 = 0;
            drawing.entities[0].nvert = 2;
            drawing.entities[0].color = 1;
            ucad_entity_select_click(&drawing, 5.0, 5.0, 0.0, 0, 1);
            expect(drawing.entities[0].selected, "a click on the bulge selects the polyline");
            submit_text(&shell, &view, &tune, &drawing, "explode");
            expect(strcmp(shell.status, "Exploded") == 0 && count_kind(&drawing, UCAD_ENT_POLY) == 0 &&
                       count_kind(&drawing, UCAD_ENT_ARC) == 1,
                   "a bulge explodes to one arc");
            {
                const UcadEntity *arc = NULL;
                for (int i = 0; i < drawing.ent_count; i++) {
                    if (drawing.entities[i].kind == UCAD_ENT_ARC) {
                        arc = &drawing.entities[i];
                    }
                }
                expect(arc && near(arc->x, 5.0) && near(arc->y, 0.0) && near(arc->u0, 5.0) && arc->color == 1 &&
                           near(arc->u1, 0.0) && near(arc->u2, 180.0),
                       "the exploded arc is the upper semicircle");
            }
            {
                double minx = 0.0;
                double miny = 0.0;
                double maxx = 0.0;
                double maxy = 0.0;
                expect(ucad_drawing_bounds(&drawing, &minx, &miny, &maxx, &maxy), "exploded arc bounds");
                expect(maxy > 4.9 && maxy < 5.05 && miny > -0.05 && miny < 0.05, "the exploded arc passes through y +5");
            }
        }
    }

    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    expect(ucad_drawing_add_line(&drawing, 0.0, 0.0, 0.0, 0.0), "mirrored bulge polyline");
    {
        UcadVertex *verts = calloc(2, sizeof(UcadVertex));
        expect(verts != NULL, "mirrored bulge vertices");
        if (verts) {
            verts[0].bulge = 1.0;
            verts[1].x = 10.0;
            drawing.verts = verts;
            drawing.vert_count = 2;
            drawing.vert_cap = 2;
            drawing.entities[0].kind = UCAD_ENT_POLY;
            drawing.entities[0].vert0 = 0;
            drawing.entities[0].nvert = 2;
            drawing.entities[0].nz = -1.0;
            drawing.entities[0].selected = 1;
            expect(ucad_entities_explode(&drawing) == 1 && count_kind(&drawing, UCAD_ENT_ARC) == 1, "a mirrored bulge explodes");
            double minx = 0.0;
            double miny = 0.0;
            double maxx = 0.0;
            double maxy = 0.0;
            expect(ucad_drawing_bounds(&drawing, &minx, &miny, &maxx, &maxy), "mirrored arc bounds");
            expect(minx < -9.9 && maxx < 0.05 && maxy > 4.9 && miny > -0.05, "a mirrored bulge passes through (-5, +5)");
        }
    }

    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    expect(ucad_drawing_add_line(&drawing, 0.0, 0.0, 0.0, 0.0), "spline-frame polyline");
    {
        UcadVertex *verts = calloc(3, sizeof(UcadVertex));
        expect(verts != NULL, "spline-frame vertices");
        if (verts) {
            verts[0].flags = UCAD_VERT_SPLINE_FRAME;
            verts[0].x = 50.0;
            verts[1].x = 0.0;
            verts[2].x = 10.0;
            drawing.verts = verts;
            drawing.vert_count = 3;
            drawing.vert_cap = 3;
            drawing.entities[0].kind = UCAD_ENT_POLY;
            drawing.entities[0].flags = UCAD_POLY_SPLINE;
            drawing.entities[0].vert0 = 0;
            drawing.entities[0].nvert = 3;
            drawing.entities[0].selected = 1;
            expect(ucad_entities_explode(&drawing) == 1 && count_kind(&drawing, UCAD_ENT_LINE) == 1 &&
                       has_line(&drawing, 0.0, 0.0, 10.0, 0.0),
                   "explode skips a spline-frame vertex");
        }
    }

    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    expect(ucad_drawing_add_rect(&drawing, 0.0, 0.0, 10.0, 4.0), "rectangle highlight");
    ucad_entity_select_click(&drawing, 5.0, 0.0, 0.0, 0, 1);
    {
        UcadLayout layout;
        UcadFrame frame;
        UcadJobs *jobs = ucad_jobs_create(0);
        float sx = 0.0f;
        float sy = 0.0f;
        ucad_layout_build(&layout, 800.0f, 600.0f, 1.0f, 0, 0.0f);
        memset(&frame, 0, sizeof frame);
        expect(jobs != NULL, "polyline highlight job pool");
        if (jobs) {
            ucad_view_init(&view, 16.0);
            ucad_scene_build(&frame, jobs, &view, &layout, &shell, &tune, 0.0, 0.0, 0, 60.0, "test", &drawing);
            screen_point(&view, layout.viewport, 5.0, 0.0, &sx, &sy);
            expect(accent_through(&frame, sx, sy), "a selected rectangle is drawn in accent blue");
            ucad_frame_free(&frame);
            ucad_jobs_destroy(jobs);
        }
    }

    ucad_drawing_free(&drawing);
}

static const UcadEntity *find_kind(const UcadDrawing *drawing, int kind)
{
    const UcadEntity *found = NULL;
    for (int i = 0; i < drawing->ent_count; i++) {
        if (drawing->entities[i].kind == kind) {
            found = &drawing->entities[i];
        }
    }
    return found;
}

static void test_fillet(void)
{
    UcadTuning tune;
    ucad_tuning_default(&tune);
    tune.smooth_tau_sec = 0.0;
    UcadView view;
    ucad_view_init(&view, 10.0);
    UcadViewport viewport = {0.0f, 0.0f, 200.0f, 100.0f};
    UcadShell shell;
    ucad_shell_init(&shell);
    shell.osnap_on = 0;
    expect(shell.fillet_trim == 1 && shell.fillet_radius == 0.0, "fillet starts trimmed with radius 0");

    ucad_shell_text(&shell, 'f');
    char ghost[80];
    ucad_shell_completion(&shell, &view, &tune, 2.0f, NULL, ghost, sizeof ghost);
    expect(strcmp(ghost, "illet") == 0, "f completes to fillet");
    ucad_shell_key(&shell, UCAD_KEY_ESCAPE, 1);
    ucad_shell_text(&shell, 'f');
    ucad_shell_text(&shell, 'i');
    ucad_shell_completion(&shell, &view, &tune, 2.0f, NULL, ghost, sizeof ghost);
    expect(strcmp(ghost, "llet") == 0, "fi completes to fillet");
    ucad_shell_key(&shell, UCAD_KEY_ESCAPE, 1);
    ucad_shell_text(&shell, 'p');
    ucad_shell_completion(&shell, &view, &tune, 2.0f, NULL, ghost, sizeof ghost);
    expect(strcmp(ghost, "an <0, 0>: ") == 0, "p still completes to pan");
    ucad_shell_key(&shell, UCAD_KEY_ESCAPE, 1);
    ucad_shell_text(&shell, 'b');
    ucad_shell_completion(&shell, &view, &tune, 2.0f, NULL, ghost, sizeof ghost);
    expect(strcmp(ghost, "reak") == 0, "b still completes to break");
    ucad_shell_key(&shell, UCAD_KEY_ESCAPE, 1);

    snprintf(shell.command, sizeof shell.command, "help");
    shell.command_len = (int)strlen(shell.command);
    shell.caret = shell.command_len;
    shell.command_open = 1;
    ucad_shell_submit(&shell, &view, &tune, 2.0f, NULL, 800.0f, 600.0f);
    expect(strlen(shell.status) + 1 < sizeof shell.status, "help still fits");
    expect(strstr(shell.status, "fillet") == NULL, "help does not list fillet");

    UcadDrawing drawing;
    ucad_drawing_init(&drawing);
    expect(ucad_drawing_add_line(&drawing, 0.0, 0.0, 10.0, 0.0), "fillet horizontal");
    expect(ucad_drawing_add_line(&drawing, 0.0, 0.0, 0.0, 10.0), "fillet vertical");
    drawing.entities[0].color = 4;
    drawing.entities[0].truecolor = 0x112233;
    drawing.entities[0].weight = 50;
    drawing.modified = 0;
    expect(ucad_lines_fillet(&drawing, 0, 1, 10.0, 0.0, 0.0, 10.0, 2.0, 1) == 1, "two perpendicular lines fillet");
    expect(drawing.modified == 1, "a fillet marks the drawing");
    expect(near(drawing.entities[0].x, 10.0) && near(drawing.entities[0].y, 0.0) && near(drawing.entities[0].x2, 2.0) &&
               near(drawing.entities[0].y2, 0.0),
           "the first line ends at the tangent point");
    expect(near(drawing.entities[1].x, 0.0) && near(drawing.entities[1].y, 10.0) && near(drawing.entities[1].x2, 0.0) &&
               near(drawing.entities[1].y2, 2.0),
           "the second line ends at the tangent point");
    {
        const UcadEntity *arc = find_kind(&drawing, UCAD_ENT_ARC);
        expect(arc && near(arc->x, 2.0) && near(arc->y, 2.0) && near(arc->u0, 2.0), "the fillet arc is centered at (2, 2)");
        expect(arc && near(arc->u1, 180.0) && near(arc->u2, 270.0), "the fillet arc runs toward the corner");
        expect(arc && arc->color == 4 && arc->truecolor == 0x112233 && arc->weight == 50 && arc->selected == 0 &&
                   arc->nz == 1.0 && arc->nx == 0.0 && arc->ny == 0.0 && arc->flags == 0,
               "the fillet arc keeps the first line and is not selected");
    }

    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    expect(ucad_drawing_add_line(&drawing, 0.0, 0.0, 5.0, 0.0), "gap horizontal");
    expect(ucad_drawing_add_line(&drawing, 8.0, 0.0, 8.0, 4.0), "gap vertical");
    drawing.modified = 0;
    expect(ucad_lines_fillet(&drawing, 0, 1, 2.0, 0.0, 8.0, 3.0, 0.0, 1) == 1, "radius 0 meets at the intersection");
    expect(count_kind(&drawing, UCAD_ENT_ARC) == 0, "a sharp corner adds no arc");
    expect(near(drawing.entities[0].x, 0.0) && near(drawing.entities[0].y, 0.0) && near(drawing.entities[0].x2, 8.0) &&
               near(drawing.entities[0].y2, 0.0),
           "radius 0 extends the first line");
    expect(has_line(&drawing, 8.0, 0.0, 8.0, 4.0), "radius 0 keeps the second line, which already met the corner");

    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    expect(ucad_drawing_add_line(&drawing, 0.0, 0.0, 10.0, 0.0), "parallel a");
    expect(ucad_drawing_add_line(&drawing, 0.0, 2.0, 10.0, 2.0), "parallel b");
    drawing.modified = 0;
    expect(ucad_lines_fillet(&drawing, 0, 1, 5.0, 0.0, 5.0, 2.0, 2.0, 1) == -2, "parallel lines do not fillet");
    expect(drawing.modified == 0 && has_line(&drawing, 0.0, 0.0, 10.0, 0.0) && has_line(&drawing, 0.0, 2.0, 10.0, 2.0),
           "parallel lines stay put");
    expect(ucad_lines_fillet(&drawing, 0, 0, 1.0, 0.0, 2.0, 0.0, 1.0, 1) == 0, "a line cannot fillet itself");

    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    expect(ucad_drawing_add_line(&drawing, 0.0, 5.0, 10.0, 5.0), "crossing horizontal");
    expect(ucad_drawing_add_line(&drawing, 5.0, 0.0, 5.0, 10.0), "crossing vertical");
    expect(ucad_lines_fillet(&drawing, 0, 1, 1.0, 5.0, 5.0, 1.0, 2.0, 1) == 1, "crossing lines fillet the picked corner");
    expect(near(drawing.entities[0].x, 0.0) && near(drawing.entities[0].y, 5.0) && near(drawing.entities[0].x2, 3.0) &&
               near(drawing.entities[0].y2, 5.0),
           "the crossing fillet keeps the west side");
    expect(near(drawing.entities[1].x, 5.0) && near(drawing.entities[1].y, 0.0) && near(drawing.entities[1].x2, 5.0) &&
               near(drawing.entities[1].y2, 3.0),
           "the crossing fillet keeps the south side");
    {
        const UcadEntity *arc = find_kind(&drawing, UCAD_ENT_ARC);
        expect(arc && near(arc->x, 3.0) && near(arc->y, 3.0) && near(arc->u0, 2.0) && near(arc->u1, 0.0) &&
                   near(arc->u2, 90.0),
               "the crossing arc is centered at (3, 3)");
    }

    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    expect(ucad_drawing_add_line(&drawing, 0.0, 5.0, 10.0, 5.0), "no-trim horizontal");
    expect(ucad_drawing_add_line(&drawing, 5.0, 0.0, 5.0, 10.0), "no-trim vertical");
    drawing.modified = 0;
    expect(ucad_lines_fillet(&drawing, 0, 1, 1.0, 5.0, 5.0, 1.0, 2.0, 0) == 1, "no trim still adds the arc");
    expect(has_line(&drawing, 0.0, 5.0, 10.0, 5.0) && has_line(&drawing, 5.0, 0.0, 5.0, 10.0) &&
               count_kind(&drawing, UCAD_ENT_ARC) == 1 && drawing.modified == 1,
           "no trim leaves both lines");
    drawing.modified = 0;
    expect(ucad_lines_fillet(&drawing, 0, 1, 1.0, 5.0, 5.0, 1.0, 0.0, 0) == 2, "no trim and radius 0 change nothing");
    expect(drawing.modified == 0, "a no-op fillet does not mark the drawing");

    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    expect(ucad_drawing_add_line(&drawing, 0.0, 0.0, 10.0, 0.0), "labeled fillet line");
    expect(ucad_drawing_add_line(&drawing, 0.0, 0.0, 0.0, 10.0), "labeled fillet mate");
    expect(ucad_line_label_set(&drawing, 0, "A", 0.9, 1.0, 1.0) == 1, "a label on the line being filleted");
    expect(ucad_lines_fillet(&drawing, 0, 1, 10.0, 0.0, 0.0, 10.0, 2.0, 1) == 1, "fillet keeps a label that still fits");
    expect(drawing.entities[0].text0 >= 0 && near(drawing.entities[0].u3, 0.125) && near(drawing.entities[0].u4, -1.0) &&
               near(drawing.entities[0].u2, 1.0),
           "the label follows the trimmed line and flips when it reverses");

    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    expect(ucad_drawing_add_rect(&drawing, 0.0, 0.0, 10.0, 4.0), "rectangle to fillet");
    drawing.entities[0].color = 5;
    drawing.verts[0].sw = 0.5;
    drawing.verts[0].ew = 0.5;
    expect(ucad_poly_fillet(&drawing, 0, 1.0) == 1, "a rectangle fillets in place");
    expect(count_kind(&drawing, UCAD_ENT_POLY) == 1 && drawing.entities[0].kind == UCAD_ENT_POLY &&
               drawing.entities[0].nvert == 8 && (drawing.entities[0].flags & UCAD_POLY_CLOSED) &&
               (drawing.entities[0].flags & UCAD_POLY_SPLINE) == 0 && drawing.entities[0].color == 5 &&
               drawing.entities[0].nz == 1.0,
           "the filleted rectangle stays one closed polyline");
    {
        static const double vx[8] = {9.0, 10.0, 10.0, 9.0, 1.0, 0.0, 0.0, 1.0};
        static const double vy[8] = {0.0, 1.0, 3.0, 4.0, 4.0, 3.0, 1.0, 0.0};
        double bulge = tan(3.141592653589793 / 8.0);
        int base = drawing.entities[0].vert0;
        int verts_ok = base >= 0 && drawing.entities[0].nvert == 8;
        for (int i = 0; verts_ok && i < 8; i++) {
            const UcadVertex *vert = &drawing.verts[base + i];
            if (!near(vert->x, vx[i]) || !near(vert->y, vy[i]) || vert->sw != 0.0 || vert->ew != 0.0) {
                verts_ok = 0;
            }
            if ((i % 2 == 0 && !near(vert->bulge, bulge)) || (i % 2 == 1 && vert->bulge != 0.0)) {
                verts_ok = 0;
            }
        }
        expect(verts_ok, "each rectangle corner becomes a tangent and an arc");
        int arc = 0;
        double x0 = 0.0;
        double y0 = 0.0;
        double x1 = 0.0;
        double y1 = 0.0;
        double cx = 0.0;
        double cy = 0.0;
        double radius = 0.0;
        double a0 = 0.0;
        double a1 = 0.0;
        expect(ucad_poly_segment(&drawing, 0, 0, &arc, &x0, &y0, &x1, &y1, &cx, &cy, &radius, &a0, &a1) == 2 &&
                   near(cx, 9.0) && near(cy, 1.0) && near(radius, 1.0) && near(x0, 9.0) && near(y0, 0.0) &&
                   near(x1, 10.0) && near(y1, 1.0),
               "the first rectangle fillet is the arc at (9, 1)");
    }
    expect(ucad_poly_fillet(&drawing, 0, 1.0) == 0, "a polyline that already has an arc is left alone");

    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    expect(ucad_drawing_add_rect(&drawing, 0.0, 0.0, 1.0, 1.0), "small rectangle");
    drawing.modified = 0;
    int verts_before = drawing.vert_count;
    expect(ucad_poly_fillet(&drawing, 0, 5.0) == -3, "a radius larger than the rectangle does not fit");
    expect(drawing.entities[0].nvert == 4 && drawing.vert_count == verts_before && drawing.modified == 0,
           "an oversized radius leaves the rectangle");
    drawing.modified = 0;
    expect(ucad_poly_fillet(&drawing, 0, 0.0) == 2, "radius 0 on a straight polyline changes nothing");
    expect(drawing.modified == 0 && drawing.entities[0].nvert == 4, "radius 0 leaves the rectangle");

    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    expect(ucad_drawing_add_line(&drawing, 0.0, 0.0, 0.0, 0.0), "open polyline slot");
    {
        UcadVertex *verts = calloc(3, sizeof(UcadVertex));
        expect(verts != NULL, "open polyline vertices");
        if (verts) {
            verts[1].x = 10.0;
            verts[2].x = 10.0;
            verts[2].y = 10.0;
            drawing.verts = verts;
            drawing.vert_count = 3;
            drawing.vert_cap = 3;
            drawing.entities[0].kind = UCAD_ENT_POLY;
            drawing.entities[0].flags = 0;
            drawing.entities[0].vert0 = 0;
            drawing.entities[0].nvert = 3;
            drawing.entities[0].nz = 1.0;
            expect(ucad_poly_fillet(&drawing, 0, 1.0) == 1, "an open polyline fillets its interior corner");
            int base = drawing.entities[0].vert0;
            expect(drawing.entities[0].nvert == 4 && near(drawing.verts[base].x, 0.0) &&
                       near(drawing.verts[base].y, 0.0) && near(drawing.verts[base + 1].x, 9.0) &&
                       near(drawing.verts[base + 1].y, 0.0) && near(drawing.verts[base + 2].x, 10.0) &&
                       near(drawing.verts[base + 2].y, 1.0) && near(drawing.verts[base + 3].x, 10.0) &&
                       near(drawing.verts[base + 3].y, 10.0),
                   "the open polyline keeps both ends");
        }
    }

    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    ucad_shell_init(&shell);
    shell.osnap_on = 0;
    expect(ucad_drawing_add_line(&drawing, 0.0, 0.0, 10.0, 0.0), "prompt horizontal");
    expect(ucad_drawing_add_line(&drawing, 0.0, 0.0, 0.0, 10.0), "prompt vertical");
    submit_text(&shell, &view, &tune, &drawing, "fillet");
    expect(strcmp(shell.status, "Select first object or [Undo/Polyline/Radius/Trim/Multiple]:") == 0 &&
               shell.pick_phase == UCAD_PICK_FILLET_FIRST,
           "fillet asks for the first object");
    ucad_shell_completion(&shell, &view, &tune, 2.0f, &drawing, ghost, sizeof ghost);
    expect(ghost[0] == 0, "completion stays quiet during fillet");
    submit_text(&shell, &view, &tune, &drawing, "r");
    expect(strcmp(shell.status, "Specify fillet radius <0>:") == 0 && shell.pick_phase == UCAD_PICK_FILLET_RADIUS,
           "r asks for the fillet radius");
    submit_text(&shell, &view, &tune, &drawing, "-1");
    expect(strcmp(shell.status, "Value must be positive.") == 0 && shell.pick_phase == UCAD_PICK_FILLET_RADIUS &&
               shell.fillet_radius == 0.0,
           "a negative radius is refused");
    submit_text(&shell, &view, &tune, &drawing, "2");
    expect(shell.fillet_radius == 2.0 && shell.pick_phase == UCAD_PICK_FILLET_FIRST, "2 becomes the fillet radius");
    submit_text(&shell, &view, &tune, &drawing, "t");
    expect(strcmp(shell.status, "Enter Trim mode option [Trim/No trim] <Trim>:") == 0, "t asks for the trim mode");
    submit_text(&shell, &view, &tune, &drawing, "n");
    expect(shell.fillet_trim == 0 && shell.pick_phase == UCAD_PICK_FILLET_FIRST, "n turns trim off");
    submit_text(&shell, &view, &tune, &drawing, "t");
    submit_text(&shell, &view, &tune, &drawing, "trim");
    expect(shell.fillet_trim == 1 && shell.pick_phase == UCAD_PICK_FILLET_FIRST, "trim turns trim on");
    submit_text(&shell, &view, &tune, &drawing, "50,50");
    expect(strcmp(shell.status, "No object.") == 0 && shell.pick_phase == UCAD_PICK_FILLET_FIRST, "a miss stays in fillet");
    submit_text(&shell, &view, &tune, &drawing, "10,0");
    expect(strcmp(shell.status, "Select second object or shift-select to apply corner or [Radius]:") == 0 &&
               shell.pick_phase == UCAD_PICK_FILLET_SECOND,
           "the first line asks for the second");
    submit_text(&shell, &view, &tune, &drawing, "");
    expect(strcmp(shell.status, "Ready") == 0 && shell.pick_phase == UCAD_PICK_NONE && count_kind(&drawing, UCAD_ENT_ARC) == 0,
           "enter at the second prompt ends fillet");
    expect(shell.fillet_radius == 2.0, "ending fillet keeps the radius");

    submit_text(&shell, &view, &tune, &drawing, "fillet");
    submit_text(&shell, &view, &tune, &drawing, "10,0");
    submit_text(&shell, &view, &tune, &drawing, "0,10");
    expect(strcmp(shell.status, "Fillet") == 0 && count_kind(&drawing, UCAD_ENT_ARC) == 1, "two picks fillet the lines");
    {
        const UcadEntity *arc = find_kind(&drawing, UCAD_ENT_ARC);
        expect(arc && near(arc->x, 2.0) && near(arc->y, 2.0) && arc->color == 256 && arc->selected == 0,
               "the prompted fillet uses the stored radius");
    }

    ucad_shell_key(&shell, UCAD_KEY_ESCAPE, 1);
    expect(shell.fillet_radius == 2.0, "escape keeps the fillet radius");

    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    ucad_shell_init(&shell);
    shell.osnap_on = 0;
    shell.fillet_radius = 2.0;
    expect(ucad_drawing_add_line(&drawing, 0.0, 0.0, 5.0, 0.0), "shift horizontal");
    expect(ucad_drawing_add_line(&drawing, 8.0, 0.0, 8.0, 4.0), "shift vertical");
    submit_text(&shell, &view, &tune, &drawing, "fillet");
    click_world(&shell, &drawing, &view, viewport, 2.0, 0.0, 0);
    expect(shell.pick_phase == UCAD_PICK_FILLET_SECOND, "a click selects the first line");
    click_world(&shell, &drawing, &view, viewport, 8.0, 2.0, 1);
    expect(strcmp(shell.status, "Fillet") == 0 && shell.fillet_radius == 2.0 && count_kind(&drawing, UCAD_ENT_ARC) == 0,
           "shift-select applies a corner and keeps the radius");
    expect(near(drawing.entities[0].x, 0.0) && near(drawing.entities[0].y, 0.0) && near(drawing.entities[0].x2, 8.0) &&
               near(drawing.entities[0].y2, 0.0) && has_line(&drawing, 8.0, 0.0, 8.0, 4.0),
           "the shift corner meets at the intersection");

    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    ucad_shell_init(&shell);
    shell.osnap_on = 0;
    shell.fillet_radius = 2.0;
    expect(ucad_drawing_add_line(&drawing, 0.0, 0.0, 10.0, 0.0), "undo horizontal");
    expect(ucad_drawing_add_line(&drawing, 0.0, 0.0, 0.0, 10.0), "undo vertical");
    drawing.entities[0].selected = 1;
    drawing.entities[1].selected = 2;
    drawing.modified = 0;
    submit_text(&shell, &view, &tune, &drawing, "f");
    expect(strcmp(shell.status, "Fillet") == 0 && count_kind(&drawing, UCAD_ENT_ARC) == 1 &&
               ucad_selection_count(&drawing) == 0,
           "f fillets two selected lines immediately");

    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    expect(ucad_drawing_add_line(&drawing, 0.0, 0.0, 10.0, 0.0), "multiple horizontal");
    expect(ucad_drawing_add_line(&drawing, 0.0, 0.0, 0.0, 10.0), "multiple vertical");
    drawing.modified = 0;
    submit_text(&shell, &view, &tune, &drawing, "fillet");
    submit_text(&shell, &view, &tune, &drawing, "m");
    expect(shell.pick_phase == UCAD_PICK_FILLET_FIRST && shell.fillet_multiple == 1, "m stays in fillet");
    submit_text(&shell, &view, &tune, &drawing, "10,0");
    submit_text(&shell, &view, &tune, &drawing, "0,10");
    expect(shell.pick_phase == UCAD_PICK_FILLET_FIRST && count_kind(&drawing, UCAD_ENT_ARC) == 1 && drawing.modified == 1,
           "multiple returns to the first prompt");
    submit_text(&shell, &view, &tune, &drawing, "u");
    expect(has_line(&drawing, 0.0, 0.0, 10.0, 0.0) && has_line(&drawing, 0.0, 0.0, 0.0, 10.0) &&
               count_kind(&drawing, UCAD_ENT_ARC) == 0 && drawing.modified == 0 &&
               shell.pick_phase == UCAD_PICK_FILLET_FIRST,
           "undo restores both lines, drops the arc, and restores modified");
    submit_text(&shell, &view, &tune, &drawing, "u");
    expect(strcmp(shell.status, "Nothing to undo.") == 0 && shell.pick_phase == UCAD_PICK_FILLET_FIRST,
           "a second undo reports that there is nothing to undo");
    submit_text(&shell, &view, &tune, &drawing, "");
    expect(strcmp(shell.status, "Ready") == 0 && shell.pick_phase == UCAD_PICK_NONE, "enter after undo ends fillet");

    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    expect(ucad_drawing_add_rect(&drawing, 0.0, 0.0, 10.0, 4.0), "selected rectangle");
    drawing.entities[0].selected = 1;
    drawing.entities[0].color = 5;
    shell.fillet_radius = 1.0;
    submit_text(&shell, &view, &tune, &drawing, "fillet");
    expect(strcmp(shell.status, "Fillet") == 0 && drawing.entities[0].kind == UCAD_ENT_POLY &&
               drawing.entities[0].nvert == 8 && drawing.entities[0].color == 5,
           "one selected polyline fillets immediately");

    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    expect(ucad_drawing_add_line(&drawing, 0.0, 0.0, 10.0, 0.0), "parallel command a");
    expect(ucad_drawing_add_line(&drawing, 0.0, 2.0, 10.0, 2.0), "parallel command b");
    drawing.entities[0].selected = 1;
    drawing.entities[1].selected = 2;
    drawing.modified = 0;
    shell.fillet_radius = 2.0;
    submit_text(&shell, &view, &tune, &drawing, "fillet");
    expect(strcmp(shell.status, "Lines are parallel.") == 0 && drawing.modified == 0 && shell.pick_phase == UCAD_PICK_NONE,
           "selected parallel lines report that they are parallel");

    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    expect(ucad_drawing_add_line(&drawing, 0.0, 0.0, 3.0, 0.0), "three lines");
    expect(ucad_drawing_add_line(&drawing, 0.0, 1.0, 3.0, 1.0), "three lines b");
    expect(ucad_drawing_add_line(&drawing, 0.0, 2.0, 3.0, 2.0), "three lines c");
    drawing.entities[0].selected = 1;
    drawing.entities[1].selected = 2;
    drawing.entities[2].selected = 3;
    submit_text(&shell, &view, &tune, &drawing, "fillet");
    expect(shell.pick_phase == UCAD_PICK_FILLET_FIRST && count_kind(&drawing, UCAD_ENT_LINE) == 3,
           "more than two lines asks instead of guessing");
    ucad_shell_key(&shell, UCAD_KEY_ESCAPE, 1);
    expect(strcmp(shell.status, "*Cancel*") == 0 && shell.fillet_radius == 2.0 && shell.pick_phase == UCAD_PICK_NONE,
           "escape cancels fillet and keeps the radius");

    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    ucad_shell_init(&shell);
    shell.osnap_on = 0;
    shell.fillet_radius = 2.0;
    expect(ucad_drawing_add_line(&drawing, 0.0, 0.0, 10.0, 0.0), "highlight horizontal");
    expect(ucad_drawing_add_line(&drawing, 0.0, 0.0, 0.0, 10.0), "highlight vertical");
    expect(ucad_drawing_add_line(&drawing, 0.0, 3.0, 6.0, 3.0), "highlight neighbor");
    drawing.entities[0].color = 4;
    drawing.entities[0].truecolor = 0x112233;
    drawing.entities[2].selected = 1;
    submit_text(&shell, &view, &tune, &drawing, "fillet");
    submit_text(&shell, &view, &tune, &drawing, "5,0");
    expect(shell.pick_phase == UCAD_PICK_FILLET_SECOND && shell.pick_line == 0 && drawing.entities[0].selected == 0 &&
               drawing.entities[0].color == 4 && drawing.entities[0].truecolor == 0x112233 &&
               drawing.entities[2].selected == 1,
           "the first fillet line keeps its color and stays out of the selection");
    {
        UcadLayout layout;
        UcadFrame frame;
        UcadJobs *jobs = ucad_jobs_create(0);
        float sx = 0.0f;
        float sy = 0.0f;
        float gx = 0.0f;
        float gy = 0.0f;
        ucad_layout_build(&layout, 800.0f, 600.0f, 1.0f, 0, 0.0f);
        memset(&frame, 0, sizeof frame);
        expect(jobs != NULL, "fillet highlight job pool");
        if (jobs) {
            ucad_view_init(&view, 16.0);
            ucad_scene_build(&frame, jobs, &view, &layout, &shell, &tune, 0.0, 0.0, 0, 60.0, "test", &drawing);
            screen_point(&view, layout.viewport, 5.0, 0.0, &sx, &sy);
            screen_point(&view, layout.viewport, 10.0, 0.0, &gx, &gy);
            expect(accent_through(&frame, sx, sy) && accent_grip_at(&frame, gx, gy),
                   "the first fillet line is drawn in accent blue with grips");
            screen_point(&view, layout.viewport, 0.0, 5.0, &sx, &sy);
            expect(!accent_through(&frame, sx, sy), "the second line stays its own color");
            screen_point(&view, layout.viewport, 3.0, 3.0, &sx, &sy);
            expect(accent_through(&frame, sx, sy), "a line selected before fillet stays blue");
            ucad_frame_reset(&frame);
            submit_text(&shell, &view, &tune, &drawing, "r");
            expect(shell.pick_phase == UCAD_PICK_FILLET_RADIUS && shell.fillet_back == UCAD_PICK_FILLET_SECOND &&
                       shell.pick_line == 0,
                   "radius after the first pick keeps that line");
            ucad_scene_build(&frame, jobs, &view, &layout, &shell, &tune, 0.0, 0.0, 0, 60.0, "test", &drawing);
            screen_point(&view, layout.viewport, 5.0, 0.0, &sx, &sy);
            expect(accent_through(&frame, sx, sy) && drawing.entities[0].selected == 0,
                   "the first fillet line stays blue during the radius prompt");
            submit_text(&shell, &view, &tune, &drawing, "2");
            expect(shell.pick_phase == UCAD_PICK_FILLET_SECOND && shell.fillet_radius == 2.0, "the radius returns to the second object");
            submit_text(&shell, &view, &tune, &drawing, "50,50");
            expect(strcmp(shell.status, "No object.") == 0 && shell.pick_phase == UCAD_PICK_FILLET_SECOND &&
                       shell.pick_line == 0 && drawing.entities[0].color == 4,
                   "a miss keeps the first fillet line");
            ucad_frame_reset(&frame);
            ucad_scene_build(&frame, jobs, &view, &layout, &shell, &tune, 0.0, 0.0, 0, 60.0, "test", &drawing);
            screen_point(&view, layout.viewport, 5.0, 0.0, &sx, &sy);
            expect(accent_through(&frame, sx, sy), "the first fillet line stays blue after a miss");
            ucad_shell_key(&shell, UCAD_KEY_ESCAPE, 1);
            expect(strcmp(shell.status, "*Cancel*") == 0 && shell.pick_phase == UCAD_PICK_NONE &&
                       drawing.entities[0].selected == 0 && drawing.entities[2].selected == 1 &&
                       drawing.entities[0].color == 4 && drawing.entities[0].truecolor == 0x112233,
                   "escape drops the fillet highlight and keeps the earlier selection");
            ucad_frame_reset(&frame);
            ucad_scene_build(&frame, jobs, &view, &layout, &shell, &tune, 0.0, 0.0, 0, 60.0, "test", &drawing);
            expect(!accent_through(&frame, sx, sy), "escape removes the first fillet highlight");
            submit_text(&shell, &view, &tune, &drawing, "fillet");
            submit_text(&shell, &view, &tune, &drawing, "5,0");
            submit_text(&shell, &view, &tune, &drawing, "0,5");
            expect(strcmp(shell.status, "Fillet") == 0 && shell.pick_phase == UCAD_PICK_NONE &&
                       drawing.entities[0].selected == 0 && drawing.entities[0].color == 4 &&
                       ucad_selection_count(&drawing) == 0,
                   "a finished fillet clears the highlight and the selection");
            ucad_frame_reset(&frame);
            ucad_scene_build(&frame, jobs, &view, &layout, &shell, &tune, 0.0, 0.0, 0, 60.0, "test", &drawing);
            screen_point(&view, layout.viewport, 5.0, 0.0, &sx, &sy);
            expect(!accent_through(&frame, sx, sy), "the filleted line is no longer blue");
            ucad_frame_free(&frame);
            ucad_jobs_destroy(jobs);
        }
    }

    ucad_drawing_free(&drawing);
    ucad_shell_drop_fillet(&shell);
}

static void test_move(void)
{
    UcadTuning tune;
    ucad_tuning_default(&tune);
    tune.smooth_tau_sec = 0.0;
    UcadView view;
    ucad_view_init(&view, 10.0);
    UcadViewport viewport = {0.0f, 0.0f, 200.0f, 100.0f};
    UcadShell shell;
    ucad_shell_init(&shell);
    shell.osnap_on = 0;
    UcadDrawing drawing;
    ucad_drawing_init(&drawing);

    expect(ucad_drawing_add_line(&drawing, 0.0, 0.0, 10.0, 0.0), "move line");
    expect(ucad_drawing_add_line(&drawing, 0.0, 2.0, 4.0, 2.0), "move neighbor");
    drawing.entities[0].color = 3;
    expect(ucad_line_label_set(&drawing, 0, "A", 0.5, 0.0, 1.0), "label before the move");
    double label_x = 0.0;
    double label_y = 0.0;
    double label_angle = 0.0;
    double label_w = 0.0;
    double label_h = 0.0;
    expect(ucad_line_label_geom(&drawing, 0, &label_x, &label_y, &label_angle, &label_w, &label_h),
           "the label has a place before the move");
    ucad_line_select_click(&drawing, 5.0, 0.0, 0.0, 0, 1);
    drawing.modified = 0;
    submit_text(&shell, &view, &tune, &drawing, "move 0,0 3,1");
    expect(strcmp(shell.status, "Move") == 0 && shell.pick_phase == UCAD_PICK_NONE && drawing.modified == 1 &&
               has_line(&drawing, 3.0, 1.0, 13.0, 1.0) && has_line(&drawing, 0.0, 2.0, 4.0, 2.0) &&
               drawing.entities[0].color == 3 && drawing.entities[0].selected,
           "move shifts the selected line and leaves the other");
    {
        double x = 0.0;
        double y = 0.0;
        double angle = 0.0;
        double width = 0.0;
        double height = 0.0;
        expect(ucad_line_label_geom(&drawing, 0, &x, &y, &angle, &width, &height) && near(x, label_x + 3.0) &&
                   near(y, label_y + 1.0),
               "a label stays on the moved line");
    }

    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    expect(ucad_drawing_add_rect(&drawing, 0.0, 0.0, 10.0, 4.0), "move rectangle");
    drawing.entities[0].color = 4;
    drawing.entities[0].selected = 1;
    drawing.modified = 0;
    expect(ucad_entities_move(&drawing, 2.0, 3.0) == 1 && drawing.modified == 1 &&
               (drawing.entities[0].flags & UCAD_POLY_CLOSED) && drawing.entities[0].color == 4 &&
               drawing.entities[0].selected && drawing.entities[0].nvert == 4,
           "move keeps a closed polyline selected");
    {
        static const double xs[4] = {2.0, 12.0, 12.0, 2.0};
        static const double ys[4] = {3.0, 3.0, 7.0, 7.0};
        int match = 1;
        for (int i = 0; i < 4; i++) {
            const UcadVertex *vert = &drawing.verts[drawing.entities[0].vert0 + i];
            if (!near(vert->x, xs[i]) || !near(vert->y, ys[i]) || vert->bulge != 0.0) {
                match = 0;
            }
        }
        expect(match, "move shifts every corner of the rectangle");
    }

    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    expect(ucad_drawing_add_circle(&drawing, 1.0, 2.0, 3.0), "move circle");
    drawing.entities[0].selected = 1;
    drawing.entities[0].color = 5;
    expect(ucad_entities_move(&drawing, 2.0, 2.0) == 1 && near(drawing.entities[0].x, 3.0) &&
               near(drawing.entities[0].y, 4.0) && near(drawing.entities[0].u0, 3.0) &&
               drawing.entities[0].color == 5 && drawing.entities[0].selected,
           "move shifts a circle center and keeps the radius");

    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    expect(ucad_drawing_add_line(&drawing, 1.0, 0.0, 4.0, 0.0), "mirrored move line");
    drawing.entities[0].nz = -1.0;
    drawing.entities[0].selected = 1;
    expect(ucad_entities_move(&drawing, 2.0, 1.0) == 1, "a mirrored line moves");
    {
        double x0 = 0.0;
        double y0 = 0.0;
        double x1 = 0.0;
        double y1 = 0.0;
        expect(ucad_line_world(&drawing.entities[0], &x0, &y0, &x1, &y1) && near(x0, 1.0) && near(y0, 1.0) &&
                   near(x1, -2.0) && near(y1, 1.0),
               "a mirrored line moves in world space");
    }

    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    {
        UcadEntity *ellipse = add_kind(&drawing, UCAD_ENT_ELLIPSE);
        expect(ellipse != NULL, "move ellipse");
        if (ellipse) {
            ellipse->x = 1.0;
            ellipse->y = 2.0;
            ellipse->x2 = 4.0;
            ellipse->y2 = 0.0;
            ellipse->selected = 1;
            expect(ucad_entities_move(&drawing, 3.0, -1.0) == 1 && near(ellipse->x, 4.0) && near(ellipse->y, 1.0) &&
                       near(ellipse->x2, 4.0) && near(ellipse->y2, 0.0),
                   "move shifts an ellipse center and keeps its axis");
        }
    }

    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    {
        UcadEntity *xline = add_kind(&drawing, UCAD_ENT_XLINE);
        expect(xline != NULL, "move xline");
        if (xline) {
            xline->x = 1.0;
            xline->y = 2.0;
            xline->x2 = 0.0;
            xline->y2 = 1.0;
            xline->selected = 1;
            expect(ucad_entities_move(&drawing, 5.0, 0.0) == 1 && near(xline->x, 6.0) && near(xline->y, 2.0) &&
                       near(xline->x2, 0.0) && near(xline->y2, 1.0),
                   "move shifts an xline base and keeps its direction");
        }
    }

    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    expect(ucad_drawing_add_line(&drawing, 0.0, 0.0, 4.0, 0.0), "block-owned move line");
    drawing.entities[0].block_owned = 1;
    drawing.entities[0].selected = 1;
    drawing.modified = 0;
    expect(ucad_entities_move(&drawing, 2.0, 0.0) == 0 && drawing.modified == 0 &&
               has_line(&drawing, 0.0, 0.0, 4.0, 0.0),
           "a block-owned line stays where it is");

    ucad_shell_init(&shell);
    shell.osnap_on = 0;
    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    expect(ucad_drawing_add_line(&drawing, 0.0, 0.0, 8.0, 0.0), "prompt move line");
    submit_text(&shell, &view, &tune, &drawing, "move");
    expect(strcmp(shell.status, "Select objects:") == 0 && shell.pick_phase == UCAD_PICK_MOVE, "move asks for objects");
    submit_text(&shell, &view, &tune, &drawing, "");
    expect(strcmp(shell.status, "Nothing selected.") == 0 && shell.pick_phase == UCAD_PICK_NONE,
           "enter with nothing selected ends move");
    ucad_line_select_click(&drawing, 4.0, 0.0, 0.0, 0, 1);
    drawing.modified = 0;
    submit_text(&shell, &view, &tune, &drawing, "move 0,0 0,0");
    expect(strcmp(shell.status, "Move") == 0 && drawing.modified == 0 && has_line(&drawing, 0.0, 0.0, 8.0, 0.0),
           "a zero move reports Move and leaves the drawing unchanged");

    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    expect(ucad_drawing_add_line(&drawing, 0.0, 0.0, 6.0, 0.0), "displacement line");
    ucad_line_select_click(&drawing, 3.0, 0.0, 0.0, 0, 1);
    submit_text(&shell, &view, &tune, &drawing, "m");
    expect(strcmp(shell.status, "Specify base point or [Displacement] <Displacement>:") == 0, "m asks for a base point");
    submit_text(&shell, &view, &tune, &drawing, "d");
    expect(strcmp(shell.status, "Specify displacement <0,0>:") == 0, "d asks for a displacement");
    submit_text(&shell, &view, &tune, &drawing, "4,0");
    expect(strcmp(shell.status, "Move") == 0 && has_line(&drawing, 4.0, 0.0, 10.0, 0.0),
           "a displacement moves by that vector");

    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    expect(ucad_drawing_add_line(&drawing, 0.0, 0.0, 5.0, 0.0), "first-point displacement line");
    ucad_line_select_click(&drawing, 2.0, 0.0, 0.0, 0, 1);
    submit_text(&shell, &view, &tune, &drawing, "move");
    submit_text(&shell, &view, &tune, &drawing, "2,3");
    expect(strcmp(shell.status, "Specify second point or <use first point as displacement>:") == 0,
           "a base point asks for the second point");
    submit_text(&shell, &view, &tune, &drawing, "");
    expect(strcmp(shell.status, "Move") == 0 && has_line(&drawing, 2.0, 3.0, 7.0, 3.0),
           "enter uses the base point as the displacement");

    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    expect(ucad_drawing_add_line(&drawing, 0.0, 0.0, 4.0, 0.0), "relative move line");
    ucad_line_select_click(&drawing, 2.0, 0.0, 0.0, 0, 1);
    submit_text(&shell, &view, &tune, &drawing, "move 1,1 @3,0");
    expect(strcmp(shell.status, "Move") == 0 && has_line(&drawing, 3.0, 0.0, 7.0, 0.0),
           "the second point can be relative to the base");

    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    expect(ucad_drawing_add_line(&drawing, 0.0, 0.0, 10.0, 0.0), "click move line");
    ucad_line_select_click(&drawing, 5.0, 0.0, 0.0, 0, 1);
    submit_text(&shell, &view, &tune, &drawing, "move");
    click_world(&shell, &drawing, &view, viewport, 0.0, 0.0, 0);
    expect(shell.pick_phase == UCAD_PICK_MOVE_SECOND, "a click sets the base point");
    click_world(&shell, &drawing, &view, viewport, 3.0, 1.0, 0);
    expect(strcmp(shell.status, "Move") == 0 && has_line(&drawing, 3.0, 1.0, 13.0, 1.0),
           "a second click moves by the vector");

    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    expect(ucad_drawing_add_line(&drawing, 0.0, 0.0, 10.0, 0.0), "cancel move line");
    ucad_line_select_click(&drawing, 5.0, 0.0, 0.0, 0, 1);
    drawing.modified = 0;
    submit_text(&shell, &view, &tune, &drawing, "move");
    ucad_shell_key(&shell, UCAD_KEY_ESCAPE, 1);
    expect(strcmp(shell.status, "*Cancel*") == 0 && shell.pick_phase == UCAD_PICK_NONE && drawing.modified == 0 &&
               has_line(&drawing, 0.0, 0.0, 10.0, 0.0),
           "escape cancels move and leaves the line");

    submit_text(&shell, &view, &tune, &drawing, "line");
    submit_text(&shell, &view, &tune, &drawing, "m");
    expect(shell.draw_mode == UCAD_DRAW_LINE && strcmp(shell.status, "Point or option keyword required.") == 0,
           "m during line is not move");
    ucad_shell_key(&shell, UCAD_KEY_ESCAPE, 1);

    ucad_shell_init(&shell);
    shell.osnap_on = 0;
    ucad_shell_text(&shell, 'm');
    {
        char ghost[80];
        ucad_shell_completion(&shell, &view, &tune, 2.0f, &drawing, ghost, sizeof ghost);
        expect(strcmp(ghost, "ove") == 0, "m completes to move");
    }
    ucad_shell_key(&shell, UCAD_KEY_ESCAPE, 1);
    ucad_shell_text(&shell, 'm');
    ucad_shell_text(&shell, 'o');
    {
        char ghost[80];
        ucad_shell_completion(&shell, &view, &tune, 2.0f, &drawing, ghost, sizeof ghost);
        expect(strcmp(ghost, "ve") == 0, "mo completes to move");
    }
    ucad_shell_key(&shell, UCAD_KEY_ESCAPE, 1);
    ucad_shell_text(&shell, 'n');
    {
        char ghost[80];
        ucad_shell_completion(&shell, &view, &tune, 2.0f, &drawing, ghost, sizeof ghost);
        expect(strcmp(ghost, "ew") == 0, "n still completes to new");
    }
    ucad_shell_key(&shell, UCAD_KEY_ESCAPE, 1);

    snprintf(shell.command, sizeof shell.command, "help");
    shell.command_len = (int)strlen(shell.command);
    shell.caret = shell.command_len;
    shell.command_open = 1;
    ucad_shell_submit(&shell, &view, &tune, 2.0f, NULL, 800.0f, 600.0f);
    expect(strstr(shell.status, "move") == NULL && strlen(shell.status) + 1 < sizeof shell.status,
           "help does not list move");

    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    expect(ucad_drawing_add_line(&drawing, 0.0, 0.0, 10.0, 0.0), "rubber-band move line");
    drawing.entities[0].selected = 1;
    ucad_shell_init(&shell);
    shell.osnap_on = 0;
    shell.pick_phase = UCAD_PICK_MOVE_SECOND;
    shell.pick_x = 0.0;
    shell.pick_y = 0.0;
    {
        UcadLayout layout;
        UcadFrame frame;
        UcadJobs *jobs = ucad_jobs_create(0);
        float x0 = 0.0f;
        float y0 = 0.0f;
        float x1 = 0.0f;
        float y1 = 0.0f;
        ucad_layout_build(&layout, 800.0f, 600.0f, 1.0f, 0, 0.0f);
        memset(&frame, 0, sizeof frame);
        expect(jobs != NULL, "move preview job pool");
        if (jobs) {
            ucad_view_init(&view, 16.0);
            view.center_x = 2.0;
            view.center_y = 0.0;
            view.target_center_x = 2.0;
            view.target_center_y = 0.0;
            ucad_scene_build(&frame, jobs, &view, &layout, &shell, &tune, 4.0, 0.0, 1, 60.0, "test", &drawing);
            screen_point(&view, layout.viewport, 0.0, 0.0, &x0, &y0);
            screen_point(&view, layout.viewport, 4.0, 0.0, &x1, &y1);
            expect(has_segment(&frame, x0, y0, x1, y1), "the move rubber-band runs from the base point to the cursor");
            ucad_frame_free(&frame);
            ucad_jobs_destroy(jobs);
        }
    }

    ucad_drawing_free(&drawing);
}

static int line_marked(const UcadDrawing *drawing, double x0, double y0, double x1, double y1, int selected)
{
    for (int i = 0; i < drawing->ent_count; i++) {
        const UcadEntity *entity = &drawing->entities[i];
        if (entity->kind != UCAD_ENT_LINE || (selected >= 0 && entity->selected != selected)) {
            continue;
        }
        int forward = near(entity->x, x0) && near(entity->y, y0) && near(entity->x2, x1) && near(entity->y2, y1);
        int back = near(entity->x, x1) && near(entity->y, y1) && near(entity->x2, x0) && near(entity->y2, y0);
        if (forward || back) {
            return 1;
        }
    }
    return 0;
}

static void test_copy(void)
{
    UcadTuning tune;
    ucad_tuning_default(&tune);
    tune.smooth_tau_sec = 0.0;
    UcadView view;
    ucad_view_init(&view, 10.0);
    UcadViewport viewport = {0.0f, 0.0f, 200.0f, 100.0f};
    UcadShell shell;
    ucad_shell_init(&shell);
    shell.osnap_on = 0;
    UcadDrawing drawing;
    ucad_drawing_init(&drawing);

    expect(ucad_drawing_add_line(&drawing, 0.0, 0.0, 4.0, 0.0), "copy line");
    expect(ucad_line_label_set(&drawing, 0, "A", 0.5, 1.0, 1.0), "a label on the line to copy");
    drawing.entities[0].color = 3;
    ucad_line_select_click(&drawing, 2.0, 0.0, 0.0, 0, 1);
    drawing.modified = 0;
    submit_text(&shell, &view, &tune, &drawing, "copy 0,0 3,1");
    expect(strcmp(shell.status, "Specify second point or [Exit/Undo] <Exit>:") == 0 &&
               shell.pick_phase == UCAD_PICK_COPY_SECOND && drawing.modified == 1 &&
               line_marked(&drawing, 0.0, 0.0, 4.0, 0.0, 1) && line_marked(&drawing, 3.0, 1.0, 7.0, 1.0, 0) &&
               drawing.entities[0].color == 3 && drawing.entities[1].color == 3,
           "copy leaves the original and adds the shifted line");
    {
        double x = 0.0;
        double y = 0.0;
        double angle = 0.0;
        double width = 0.0;
        double height = 0.0;
        expect(ucad_line_label_geom(&drawing, 0, &x, &y, &angle, &width, &height) && near(x, 2.0) && near(y, 1.0),
               "the original label stays put");
        expect(ucad_line_label_geom(&drawing, 1, &x, &y, &angle, &width, &height) && near(x, 5.0) && near(y, 2.0),
               "the copy carries its label");
    }
    submit_text(&shell, &view, &tune, &drawing, "1,0");
    expect(shell.pick_phase == UCAD_PICK_COPY_SECOND && line_marked(&drawing, 1.0, 0.0, 5.0, 0.0, 0) &&
               line_marked(&drawing, 3.0, 1.0, 7.0, 1.0, 0) && line_marked(&drawing, 0.0, 0.0, 4.0, 0.0, 1),
           "another point copies the original again");
    submit_text(&shell, &view, &tune, &drawing, "u");
    expect(shell.pick_phase == UCAD_PICK_COPY_SECOND && drawing.modified == 1 &&
               !line_marked(&drawing, 1.0, 0.0, 5.0, 0.0, -1) && line_marked(&drawing, 3.0, 1.0, 7.0, 1.0, 0),
           "undo drops the last copy");
    submit_text(&shell, &view, &tune, &drawing, "u");
    expect(shell.pick_phase == UCAD_PICK_COPY_SECOND && drawing.modified == 0 &&
               count_kind(&drawing, UCAD_ENT_LINE) == 1 && has_line(&drawing, 0.0, 0.0, 4.0, 0.0),
           "undo drops the remaining copy and restores the drawing");
    submit_text(&shell, &view, &tune, &drawing, "u");
    expect(strcmp(shell.status, "Command has been completely undone.") == 0 &&
               shell.pick_phase == UCAD_PICK_COPY_SECOND,
           "undo with nothing left says the command is undone");
    submit_text(&shell, &view, &tune, &drawing, "");
    expect(strcmp(shell.status, "Copy") == 0 && shell.pick_phase == UCAD_PICK_NONE &&
               count_kind(&drawing, UCAD_ENT_LINE) == 2,
           "enter before any copy uses the base point as the displacement");

    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    ucad_shell_init(&shell);
    shell.osnap_on = 0;
    expect(ucad_drawing_add_line(&drawing, 0.0, 0.0, 4.0, 0.0), "displacement copy line");
    drawing.entities[0].selected = 1;
    submit_text(&shell, &view, &tune, &drawing, "copy");
    expect(strcmp(shell.status, "Specify base point or [Displacement] <Displacement>:") == 0, "copy asks for a base point");
    submit_text(&shell, &view, &tune, &drawing, "");
    expect(strcmp(shell.status, "Specify displacement <0,0>:") == 0, "enter at the base asks for a displacement");
    submit_text(&shell, &view, &tune, &drawing, "");
    expect(strcmp(shell.status, "Copy") == 0 && count_kind(&drawing, UCAD_ENT_LINE) == 2 &&
               line_marked(&drawing, 0.0, 0.0, 4.0, 0.0, 1) && line_marked(&drawing, 0.0, 0.0, 4.0, 0.0, 0),
           "enter at the displacement copies by 0,0");

    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    expect(ucad_drawing_add_line(&drawing, 0.0, 0.0, 4.0, 0.0), "vector displacement line");
    drawing.entities[0].selected = 1;
    submit_text(&shell, &view, &tune, &drawing, "co");
    submit_text(&shell, &view, &tune, &drawing, "d");
    submit_text(&shell, &view, &tune, &drawing, "3,1");
    expect(strcmp(shell.status, "Copy") == 0 && shell.pick_phase == UCAD_PICK_NONE &&
               line_marked(&drawing, 3.0, 1.0, 7.0, 1.0, 0) && line_marked(&drawing, 0.0, 0.0, 4.0, 0.0, 1),
           "co and a displacement make one copy");

    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    expect(ucad_drawing_add_circle(&drawing, 1.0, 2.0, 3.0), "copy circle");
    drawing.entities[0].selected = 1;
    drawing.entities[0].color = 5;
    submit_text(&shell, &view, &tune, &drawing, "cp 0,0 2,1");
    expect(shell.pick_phase == UCAD_PICK_COPY_SECOND && count_kind(&drawing, UCAD_ENT_CIRCLE) == 2 &&
               near(drawing.entities[0].x, 1.0) && near(drawing.entities[0].y, 2.0) &&
               near(drawing.entities[0].u0, 3.0) && drawing.entities[0].color == 5 && drawing.entities[0].selected &&
               near(drawing.entities[1].x, 3.0) && near(drawing.entities[1].y, 3.0) &&
               near(drawing.entities[1].u0, 3.0) && drawing.entities[1].color == 5 && !drawing.entities[1].selected,
           "cp copies a circle and keeps the radius and color");
    submit_text(&shell, &view, &tune, &drawing, "e");
    expect(strcmp(shell.status, "Copy") == 0 && shell.pick_phase == UCAD_PICK_NONE, "exit ends copy");

    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    expect(ucad_drawing_add_line(&drawing, 0.0, 0.0, 4.0, 0.0), "block-owned copy line");
    drawing.entities[0].block_owned = 1;
    drawing.entities[0].selected = 1;
    drawing.modified = 0;
    expect(ucad_entities_copy(&drawing, 2.0, 0.0, NULL, NULL) == 0 && drawing.modified == 0 &&
               drawing.ent_count == 1,
           "a block-owned line is not copied");

    ucad_shell_init(&shell);
    shell.osnap_on = 0;
    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    expect(ucad_drawing_add_line(&drawing, 0.0, 0.0, 4.0, 0.0), "select copy line");
    submit_text(&shell, &view, &tune, &drawing, "copy");
    expect(strcmp(shell.status, "Select objects:") == 0 && shell.pick_phase == UCAD_PICK_COPY, "copy asks for objects");
    drag_world(&shell, &drawing, &view, viewport, -1.0, -1.0, 5.0, 1.0, 0);
    expect(drawing.entities[0].selected, "a window selects the line for copy");
    submit_text(&shell, &view, &tune, &drawing, "");
    expect(strcmp(shell.status, "Specify base point or [Displacement] <Displacement>:") == 0 &&
               shell.pick_phase == UCAD_PICK_COPY_BASE,
           "enter finishes the copy selection");
    drawing.modified = 0;
    ucad_shell_key(&shell, UCAD_KEY_ESCAPE, 1);
    expect(strcmp(shell.status, "*Cancel*") == 0 && shell.pick_phase == UCAD_PICK_NONE && drawing.modified == 0,
           "escape before a copy leaves the line");

    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    expect(ucad_drawing_add_line(&drawing, 0.0, 0.0, 4.0, 0.0), "empty selection copy line");
    submit_text(&shell, &view, &tune, &drawing, "copy");
    submit_text(&shell, &view, &tune, &drawing, "");
    expect(strcmp(shell.status, "Nothing selected.") == 0 && shell.pick_phase == UCAD_PICK_NONE,
           "enter with nothing selected ends copy");

    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    expect(ucad_drawing_add_line(&drawing, 0.0, 0.0, 4.0, 0.0), "click copy line");
    drawing.entities[0].selected = 1;
    submit_text(&shell, &view, &tune, &drawing, "copy");
    click_world(&shell, &drawing, &view, viewport, 0.0, 0.0, 0);
    expect(shell.pick_phase == UCAD_PICK_COPY_SECOND, "a click sets the copy base point");
    click_world(&shell, &drawing, &view, viewport, 3.0, 1.0, 0);
    expect(shell.pick_phase == UCAD_PICK_COPY_SECOND && line_marked(&drawing, 3.0, 1.0, 7.0, 1.0, 0),
           "a second click copies by the vector and stays in the command");
    ucad_shell_key(&shell, UCAD_KEY_ESCAPE, 1);
    expect(strcmp(shell.status, "*Cancel*") == 0 && line_marked(&drawing, 3.0, 1.0, 7.0, 1.0, 0) &&
               line_marked(&drawing, 0.0, 0.0, 4.0, 0.0, 1),
           "escape keeps the copies already made");

    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    expect(ucad_drawing_add_line(&drawing, 0.0, 0.0, 4.0, 0.0), "keyword copy line");
    drawing.entities[0].selected = 1;
    submit_text(&shell, &view, &tune, &drawing, "copy 0,0");
    submit_text(&shell, &view, &tune, &drawing, "u");
    expect(strcmp(shell.status, "Point or option keyword required.") == 0 && shell.pick_phase == UCAD_PICK_COPY_SECOND,
           "u before a copy is not undo");
    submit_text(&shell, &view, &tune, &drawing, "e");
    expect(strcmp(shell.status, "Point or option keyword required.") == 0, "e before a copy is not exit");
    ucad_shell_key(&shell, UCAD_KEY_ESCAPE, 1);

    submit_text(&shell, &view, &tune, &drawing, "line");
    submit_text(&shell, &view, &tune, &drawing, "copy");
    expect(shell.draw_mode == UCAD_DRAW_LINE && strcmp(shell.status, "Point or option keyword required.") == 0,
           "copy during line is a point keyword");
    ucad_shell_key(&shell, UCAD_KEY_ESCAPE, 1);
    submit_text(&shell, &view, &tune, &drawing, "line");
    submit_text(&shell, &view, &tune, &drawing, "mirror");
    expect(shell.draw_mode == UCAD_DRAW_LINE && strcmp(shell.status, "Point or option keyword required.") == 0,
           "mirror during line is a point keyword");
    ucad_shell_key(&shell, UCAD_KEY_ESCAPE, 1);

    ucad_shell_init(&shell);
    shell.osnap_on = 0;
    ucad_shell_text(&shell, 'm');
    ucad_shell_text(&shell, 'i');
    {
        char ghost[80];
        ucad_shell_completion(&shell, &view, &tune, 2.0f, &drawing, ghost, sizeof ghost);
        expect(strcmp(ghost, "rror") == 0, "mi completes to mirror");
    }
    ucad_shell_key(&shell, UCAD_KEY_ESCAPE, 1);
    ucad_shell_text(&shell, 'm');
    {
        char ghost[80];
        ucad_shell_completion(&shell, &view, &tune, 2.0f, &drawing, ghost, sizeof ghost);
        expect(strcmp(ghost, "ove") == 0, "m still completes to move");
    }
    ucad_shell_key(&shell, UCAD_KEY_ESCAPE, 1);
    ucad_shell_text(&shell, 'm');
    ucad_shell_text(&shell, 'o');
    {
        char ghost[80];
        ucad_shell_completion(&shell, &view, &tune, 2.0f, &drawing, ghost, sizeof ghost);
        expect(strcmp(ghost, "ve") == 0, "mo still completes to move");
    }
    ucad_shell_key(&shell, UCAD_KEY_ESCAPE, 1);
    ucad_shell_text(&shell, 'c');
    ucad_shell_text(&shell, 'o');
    {
        char ghost[80];
        ucad_shell_completion(&shell, &view, &tune, 2.0f, &drawing, ghost, sizeof ghost);
        expect(strcmp(ghost, "py") == 0, "co completes to copy");
    }
    ucad_shell_key(&shell, UCAD_KEY_ESCAPE, 1);
    ucad_shell_text(&shell, 'c');
    ucad_shell_text(&shell, 'p');
    {
        char ghost[80];
        ucad_shell_completion(&shell, &view, &tune, 2.0f, &drawing, ghost, sizeof ghost);
        expect(strcmp(ghost, "py") == 0, "cp completes to copy");
    }
    ucad_shell_key(&shell, UCAD_KEY_ESCAPE, 1);
    ucad_shell_text(&shell, 'c');
    {
        char ghost[80];
        ucad_shell_completion(&shell, &view, &tune, 2.0f, &drawing, ghost, sizeof ghost);
        expect(strcmp(ghost, "ircle <x,y>: ") == 0, "c still completes to circle");
    }
    ucad_shell_key(&shell, UCAD_KEY_ESCAPE, 1);
    submit_text(&shell, &view, &tune, &drawing, "help");
    expect(strstr(shell.status, "copy") == NULL && strstr(shell.status, "mirror") == NULL &&
               strlen(shell.status) + 1 < sizeof shell.status,
           "help does not list copy or mirror");

    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    expect(ucad_drawing_add_line(&drawing, 0.0, 0.0, 4.0, 0.0), "rubber-band copy line");
    drawing.entities[0].selected = 1;
    ucad_shell_init(&shell);
    shell.osnap_on = 0;
    shell.pick_phase = UCAD_PICK_COPY_SECOND;
    shell.pick_x = 0.0;
    shell.pick_y = 0.0;
    {
        UcadLayout layout;
        UcadFrame frame;
        UcadJobs *jobs = ucad_jobs_create(0);
        float x0 = 0.0f;
        float y0 = 0.0f;
        float x1 = 0.0f;
        float y1 = 0.0f;
        ucad_layout_build(&layout, 800.0f, 600.0f, 1.0f, 0, 0.0f);
        memset(&frame, 0, sizeof frame);
        expect(jobs != NULL, "copy preview job pool");
        if (jobs) {
            ucad_view_init(&view, 16.0);
            view.center_x = 2.0;
            view.center_y = 0.0;
            view.target_center_x = 2.0;
            view.target_center_y = 0.0;
            ucad_scene_build(&frame, jobs, &view, &layout, &shell, &tune, 4.0, 0.0, 1, 60.0, "test", &drawing);
            screen_point(&view, layout.viewport, 0.0, 0.0, &x0, &y0);
            screen_point(&view, layout.viewport, 4.0, 0.0, &x1, &y1);
            expect(has_segment(&frame, x0, y0, x1, y1), "the copy rubber-band runs from the base point to the cursor");
            ucad_frame_reset(&frame);
            shell.pick_phase = UCAD_PICK_MIRROR_SECOND;
            ucad_scene_build(&frame, jobs, &view, &layout, &shell, &tune, 4.0, 0.0, 1, 60.0, "test", &drawing);
            expect(has_segment(&frame, x0, y0, x1, y1), "the mirror line runs from the first point to the cursor");
            ucad_frame_free(&frame);
            ucad_jobs_destroy(jobs);
        }
    }
    ucad_drawing_free(&drawing);
}

static void test_mirror(void)
{
    UcadTuning tune;
    ucad_tuning_default(&tune);
    tune.smooth_tau_sec = 0.0;
    UcadView view;
    ucad_view_init(&view, 10.0);
    UcadViewport viewport = {0.0f, 0.0f, 200.0f, 100.0f};
    UcadShell shell;
    ucad_shell_init(&shell);
    shell.osnap_on = 0;
    UcadDrawing drawing;
    ucad_drawing_init(&drawing);

    expect(ucad_drawing_add_line(&drawing, 0.0, 0.0, 4.0, 0.0), "mirror line");
    expect(ucad_line_label_set(&drawing, 0, "A", 0.5, 1.0, 1.0), "a label on the line to mirror");
    drawing.entities[0].selected = 1;
    drawing.modified = 0;
    submit_text(&shell, &view, &tune, &drawing, "mirror 0,0 0,1 n");
    expect(strcmp(shell.status, "Mirror") == 0 && shell.pick_phase == UCAD_PICK_NONE &&
               line_marked(&drawing, 0.0, 0.0, 4.0, 0.0, 1) && line_marked(&drawing, 0.0, 0.0, -4.0, 0.0, 0) &&
               near(drawing.entities[1].u4, -1.0),
           "the default keeps the source and adds the mirrored line");
    {
        double x = 0.0;
        double y = 0.0;
        double angle = 0.0;
        double width = 0.0;
        double height = 0.0;
        expect(ucad_line_label_geom(&drawing, 1, &x, &y, &angle, &width, &height) && near(x, -2.0) && near(y, 1.0),
               "the mirrored label stays on the image of the line");
    }

    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    ucad_shell_init(&shell);
    shell.osnap_on = 0;
    expect(ucad_drawing_add_line(&drawing, 0.0, 0.0, 4.0, 0.0), "erase-source mirror line");
    drawing.entities[0].selected = 1;
    submit_text(&shell, &view, &tune, &drawing, "mi 0,0 0,1 y");
    expect(strcmp(shell.status, "Mirror") == 0 && count_kind(&drawing, UCAD_ENT_LINE) == 1 &&
               line_marked(&drawing, 0.0, 0.0, -4.0, 0.0, 1),
           "yes mirrors the line in place");

    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    expect(ucad_drawing_add_line(&drawing, 0.0, 0.0, 4.0, 0.0), "enter mirror line");
    drawing.entities[0].selected = 1;
    submit_text(&shell, &view, &tune, &drawing, "mirror 0,0 0,1");
    expect(strcmp(shell.status, "Erase source objects? [Yes/No] <N>:") == 0 &&
               shell.pick_phase == UCAD_PICK_MIRROR_ERASE && count_kind(&drawing, UCAD_ENT_LINE) == 1,
           "the mirror line waits for yes or no");
    submit_text(&shell, &view, &tune, &drawing, "maybe");
    expect(strcmp(shell.status, "Erase source objects? [Yes/No] <N>:") == 0 && count_kind(&drawing, UCAD_ENT_LINE) == 1,
           "another word asks the erase question again");
    drawing.modified = 0;
    ucad_shell_key(&shell, UCAD_KEY_ESCAPE, 1);
    expect(strcmp(shell.status, "*Cancel*") == 0 && shell.pick_phase == UCAD_PICK_NONE && drawing.modified == 0 &&
               has_line(&drawing, 0.0, 0.0, 4.0, 0.0) && count_kind(&drawing, UCAD_ENT_LINE) == 1,
           "escape before yes or no leaves the drawing unchanged");

    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    expect(ucad_drawing_add_line(&drawing, 0.0, 0.0, 4.0, 0.0), "coincident mirror line");
    drawing.entities[0].selected = 1;
    drawing.modified = 0;
    submit_text(&shell, &view, &tune, &drawing, "mirror");
    submit_text(&shell, &view, &tune, &drawing, "0,0");
    expect(shell.pick_phase == UCAD_PICK_MIRROR_SECOND, "the first point asks for the second");
    submit_text(&shell, &view, &tune, &drawing, "0,0");
    expect(strcmp(shell.status, "Points are coincident.") == 0 && shell.pick_phase == UCAD_PICK_MIRROR_SECOND &&
               drawing.modified == 0,
           "coincident mirror points stay on the second prompt");

    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    expect(ucad_drawing_add_circle(&drawing, 5.0, 2.0, 1.0), "mirror circle");
    drawing.entities[0].selected = 1;
    drawing.entities[0].color = 4;
    expect(ucad_entities_mirror(&drawing, 0.0, 0.0, 0.0, 1.0, 1) == 1 && count_kind(&drawing, UCAD_ENT_CIRCLE) == 2 &&
               near(drawing.entities[0].x, 5.0) && near(drawing.entities[0].y, 2.0) &&
               near(drawing.entities[0].u0, 1.0) && near(drawing.entities[1].x, -5.0) &&
               near(drawing.entities[1].y, 2.0) && near(drawing.entities[1].u0, 1.0) &&
               drawing.entities[1].color == 4,
           "a circle mirrors across the Y axis and keeps its radius");

    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    {
        UcadEntity *arc = add_kind(&drawing, UCAD_ENT_ARC);
        expect(arc != NULL, "mirror arc");
        if (arc) {
            arc->u0 = 2.0;
            arc->u1 = 0.0;
            arc->u2 = 90.0;
            arc->selected = 1;
            expect(ucad_entities_mirror(&drawing, 0.0, 0.0, 1.0, 0.0, 0) == 1 && near(arc->u1, 270.0) &&
                       near(arc->u2, 0.0) && near(arc->u0, 2.0) && near(arc->x, 0.0) && near(arc->y, 0.0),
                   "an arc from 0 to 90 mirrors across the X axis");
        }
    }

    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    expect(ucad_drawing_add_rect(&drawing, 0.0, 0.0, 4.0, 2.0), "mirror rectangle");
    drawing.verts[drawing.entities[0].vert0].bulge = 1.0;
    drawing.entities[0].selected = 1;
    expect(ucad_entities_mirror(&drawing, 0.0, 0.0, 1.0, 0.0, 0) == 1, "a rectangle mirrors across the X axis");
    {
        const UcadVertex *vert = &drawing.verts[drawing.entities[0].vert0];
        expect(drawing.entities[0].nvert == 4 && near(vert[0].x, 0.0) && near(vert[0].y, 0.0) &&
                   near(vert[1].x, 4.0) && near(vert[1].y, 0.0) && near(vert[2].x, 4.0) && near(vert[2].y, -2.0) &&
                   near(vert[3].x, 0.0) && near(vert[3].y, -2.0) && near(vert[0].bulge, -1.0) &&
                   vert[1].bulge == 0.0,
               "the rectangle corners flip and the bulge reverses");
    }

    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    {
        UcadEntity *text = add_kind(&drawing, UCAD_ENT_TEXT);
        expect(text != NULL, "mirror text");
        if (text) {
            text->x = 2.0;
            text->y = 3.0;
            text->x2 = 2.0;
            text->y2 = 3.0;
            text->u1 = 0.0;
            text->selected = 1;
            expect(ucad_entities_mirror(&drawing, 0.0, 0.0, 0.0, 1.0, 0) == 1 && near(text->x, -2.0) &&
                       near(text->y, 3.0) && near(text->u1, 0.0),
                   "text mirrors across the Y axis and stays readable");
        }
    }

    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    expect(ucad_drawing_add_line(&drawing, 1.0, 0.0, 4.0, 0.0), "extruded mirror line");
    drawing.entities[0].nz = -1.0;
    drawing.entities[0].selected = 1;
    expect(ucad_entities_mirror(&drawing, 0.0, 0.0, 0.0, 1.0, 0) == 1, "an extruded line mirrors");
    {
        double x0 = 0.0;
        double y0 = 0.0;
        double x1 = 0.0;
        double y1 = 0.0;
        expect(ucad_line_world(&drawing.entities[0], &x0, &y0, &x1, &y1) && near(x0, 1.0) && near(y0, 0.0) &&
                   near(x1, 4.0) && near(y1, 0.0),
               "an extruded line mirrors in world space");
    }

    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    ucad_shell_init(&shell);
    shell.osnap_on = 0;
    expect(ucad_drawing_add_rect(&drawing, 0.0, 0.0, 4.0, 2.0), "hatch mirror rectangle");
    drawing.entities[0].selected = 1;
    submit_text(&shell, &view, &tune, &drawing, "hatch");
    {
        int hatch_i = -1;
        for (int i = 0; i < drawing.ent_count; i++) {
            if (drawing.entities[i].kind == UCAD_ENT_HATCH) {
                hatch_i = i;
            }
        }
        expect(strcmp(shell.status, "Hatch") == 0 && hatch_i >= 0 && drawing.entities[hatch_i].extra1 >= 1,
               "the rectangle hatches with a pattern");
        if (hatch_i >= 0 && drawing.entities[hatch_i].extra1 >= 1) {
            double before = drawing.patterns[drawing.entities[hatch_i].extra0].angle;
            drawing.entities[hatch_i].selected = 1;
            expect(ucad_entities_mirror(&drawing, 0.0, 0.0, 1.0, 0.0, 0) == 1 &&
                       near(drawing.patterns[drawing.entities[hatch_i].extra0].angle, -before),
                   "a hatch pattern mirrors across the X axis");
        }
    }

    ucad_drawing_free(&drawing);
    ucad_shell_init(&shell);
    shell.osnap_on = 0;
    ucad_drawing_init(&drawing);
    expect(ucad_drawing_add_line(&drawing, 0.0, 0.0, 4.0, 0.0), "click mirror line");
    drawing.entities[0].selected = 1;
    submit_text(&shell, &view, &tune, &drawing, "mirror");
    click_world(&shell, &drawing, &view, viewport, 0.0, 0.0, 0);
    expect(shell.pick_phase == UCAD_PICK_MIRROR_SECOND, "a click sets the first mirror point");
    click_world(&shell, &drawing, &view, viewport, 0.0, 1.0, 0);
    expect(shell.pick_phase == UCAD_PICK_MIRROR_ERASE, "a second click asks whether to erase the source");
    submit_text(&shell, &view, &tune, &drawing, "");
    expect(strcmp(shell.status, "Mirror") == 0 && line_marked(&drawing, 0.0, 0.0, -4.0, 0.0, 0) &&
               line_marked(&drawing, 0.0, 0.0, 4.0, 0.0, 1),
           "enter keeps the source");

    ucad_drawing_free(&drawing);
}

static void test_rotate(void)
{
    UcadTuning tune;
    ucad_tuning_default(&tune);
    tune.smooth_tau_sec = 0.0;
    UcadView view;
    ucad_view_init(&view, 10.0);
    UcadViewport viewport = {0.0f, 0.0f, 200.0f, 100.0f};
    UcadShell shell;
    ucad_shell_init(&shell);
    shell.osnap_on = 0;
    UcadDrawing drawing;
    ucad_drawing_init(&drawing);

    expect(ucad_drawing_add_line(&drawing, 0.0, 0.0, 4.0, 0.0), "rotate line");
    expect(ucad_line_label_set(&drawing, 0, "A", 0.5, 1.0, 1.0), "a label on the line to rotate");
    expect(ucad_drawing_add_line(&drawing, 0.0, 1.0, 2.0, 1.0), "unselected rotate neighbor");
    drawing.entities[0].selected = 1;
    drawing.modified = 0;
    expect(ucad_entities_rotate(&drawing, 0.0, 0.0, 90.0, 0) == 1 && drawing.modified == 1 &&
               line_marked(&drawing, 0.0, 0.0, 0.0, 4.0, 1) && has_line(&drawing, 0.0, 1.0, 2.0, 1.0) &&
               near(drawing.entities[0].u4, 1.0),
           "a line turns 90 degrees about an end and the label side stays");

    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    expect(ucad_drawing_add_circle(&drawing, 3.0, 1.0, 2.0), "rotate circle");
    drawing.entities[0].selected = 1;
    expect(ucad_entities_rotate(&drawing, 0.0, 0.0, 90.0, 0) == 1 && near(drawing.entities[0].x, -1.0) &&
               near(drawing.entities[0].y, 3.0) && near(drawing.entities[0].u0, 2.0),
           "a circle center turns and the radius stays");

    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    {
        UcadEntity *arc = add_kind(&drawing, UCAD_ENT_ARC);
        expect(arc != NULL, "rotate arc");
        if (arc) {
            arc->x = 1.0;
            arc->y = 0.0;
            arc->u0 = 2.0;
            arc->u1 = 0.0;
            arc->u2 = 90.0;
            arc->selected = 1;
            expect(ucad_entities_rotate(&drawing, 0.0, 0.0, 90.0, 0) == 1 && near(arc->x, 0.0) && near(arc->y, 1.0) &&
                       near(arc->u0, 2.0) && near(arc->u1, 90.0) && near(arc->u2, 180.0),
                   "an arc adds the angle to both ends");
        }
    }

    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    expect(ucad_drawing_add_text(&drawing, 2.0, 0.0, 2.0, 0.0, 1.0, 0.0, 0, 0, -1, 0, 0.0, "Hi"), "rotate text");
    drawing.entities[0].selected = 1;
    expect(ucad_entities_rotate(&drawing, 0.0, 0.0, 90.0, 0) == 1 && near(drawing.entities[0].x, 0.0) &&
               near(drawing.entities[0].y, 2.0) && near(drawing.entities[0].x2, 0.0) &&
               near(drawing.entities[0].y2, 2.0) && near(drawing.entities[0].u1, 90.0),
           "text turns 90 degrees about the origin");
    expect(ucad_entities_rotate(&drawing, 0.0, 0.0, 90.0, 0) == 1 && near(drawing.entities[0].x, -2.0) &&
               near(drawing.entities[0].y, 0.0) && near(drawing.entities[0].u1, 180.0),
           "another 90 degrees leaves the text upside down");

    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    expect(ucad_drawing_add_rect(&drawing, 0.0, 0.0, 4.0, 2.0), "rotate rectangle");
    drawing.verts[drawing.entities[0].vert0].bulge = 1.0;
    drawing.entities[0].selected = 1;
    expect(ucad_entities_rotate(&drawing, 0.0, 0.0, 90.0, 0) == 1, "a rectangle rotates");
    {
        const UcadVertex *vert = &drawing.verts[drawing.entities[0].vert0];
        expect(drawing.entities[0].nvert == 4 && near(vert[0].x, 0.0) && near(vert[0].y, 0.0) &&
                   near(vert[1].x, 0.0) && near(vert[1].y, 4.0) && near(vert[2].x, -2.0) && near(vert[2].y, 4.0) &&
                   near(vert[3].x, -2.0) && near(vert[3].y, 0.0) && near(vert[0].bulge, 1.0),
               "the rectangle corners turn and the bulge stays");
    }

    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    {
        UcadEntity *ellipse = add_kind(&drawing, UCAD_ENT_ELLIPSE);
        expect(ellipse != NULL, "rotate ellipse");
        if (ellipse) {
            ellipse->x = 2.0;
            ellipse->y = 0.0;
            ellipse->x2 = 3.0;
            ellipse->y2 = 0.0;
            ellipse->u1 = 0.4;
            ellipse->u2 = 1.2;
            ellipse->selected = 1;
            expect(ucad_entities_rotate(&drawing, 0.0, 0.0, 90.0, 0) == 1 && near(ellipse->x, 0.0) &&
                       near(ellipse->y, 2.0) && near(ellipse->x2, 0.0) && near(ellipse->y2, 3.0) &&
                       near(ellipse->u1, 0.4) && near(ellipse->u2, 1.2),
                   "an ellipse turns its axis and keeps its parameters");
        }
    }

    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    {
        UcadEntity *insert = add_kind(&drawing, UCAD_ENT_INSERT);
        expect(insert != NULL, "rotate insert");
        if (insert) {
            insert->x = 2.0;
            insert->y = 0.0;
            insert->u0 = 2.0;
            insert->u2 = 10.0;
            insert->selected = 1;
            expect(ucad_entities_rotate(&drawing, 0.0, 0.0, 90.0, 0) == 1 && near(insert->x, 0.0) &&
                       near(insert->y, 2.0) && near(insert->u0, 2.0) && near(insert->u2, 100.0),
                   "an insert turns and keeps its scale");
        }
    }

    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    {
        UcadEntity *xline = add_kind(&drawing, UCAD_ENT_XLINE);
        expect(xline != NULL, "rotate xline");
        if (xline) {
            xline->x = 2.0;
            xline->y = 0.0;
            xline->x2 = 1.0;
            xline->y2 = 0.0;
            xline->selected = 1;
            expect(ucad_entities_rotate(&drawing, 0.0, 0.0, 90.0, 0) == 1 && near(xline->x, 0.0) &&
                       near(xline->y, 2.0) && near(xline->x2, 0.0) && near(xline->y2, 1.0),
                   "an xline base and direction both turn");
        }
    }

    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    expect(ucad_drawing_add_line(&drawing, 0.0, 0.0, 4.0, 0.0), "zero rotate line");
    drawing.entities[0].selected = 1;
    drawing.modified = 0;
    expect(ucad_entities_rotate(&drawing, 0.0, 0.0, 0.0, 0) == 1 && drawing.modified == 0 &&
               has_line(&drawing, 0.0, 0.0, 4.0, 0.0),
           "angle 0 leaves the drawing unchanged");
    expect(ucad_entities_rotate(&drawing, 0.0, 0.0, 360.0, 0) == 1 && drawing.modified == 0 &&
               has_line(&drawing, 0.0, 0.0, 4.0, 0.0),
           "360 degrees is a no-op");
    expect(ucad_entities_rotate(&drawing, 0.0, 0.0, -360.0, 0) == 1 && drawing.modified == 0 &&
               has_line(&drawing, 0.0, 0.0, 4.0, 0.0),
           "-360 degrees is a no-op");
    expect(ucad_entities_rotate(&drawing, 0.0, 0.0, 0.0, 1) == 1 && drawing.modified == 1 &&
               count_kind(&drawing, UCAD_ENT_LINE) == 2 && line_marked(&drawing, 0.0, 0.0, 4.0, 0.0, 1) &&
               line_marked(&drawing, 0.0, 0.0, 4.0, 0.0, 0),
           "copy mode at angle 0 still adds a coincident copy");

    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    expect(ucad_drawing_add_line(&drawing, 0.0, 0.0, 4.0, 0.0), "copy rotate line");
    drawing.entities[0].selected = 1;
    expect(ucad_entities_rotate(&drawing, 0.0, 0.0, 90.0, 1) == 1 && count_kind(&drawing, UCAD_ENT_LINE) == 2 &&
               line_marked(&drawing, 0.0, 0.0, 4.0, 0.0, 1) && line_marked(&drawing, 0.0, 0.0, 0.0, 4.0, 0),
           "copy mode keeps the original and turns the copy");

    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    expect(ucad_drawing_add_line(&drawing, 0.0, 0.0, 4.0, 0.0), "block-owned rotate line");
    drawing.entities[0].block_owned = 1;
    drawing.entities[0].selected = 1;
    drawing.modified = 0;
    expect(ucad_entities_rotate(&drawing, 0.0, 0.0, 90.0, 0) == 0 && drawing.modified == 0 &&
               has_line(&drawing, 0.0, 0.0, 4.0, 0.0),
           "a block-owned line stays where it is");

    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    expect(ucad_drawing_add_line(&drawing, 1.0, 0.0, 4.0, 0.0), "extruded rotate line");
    drawing.entities[0].nz = -1.0;
    drawing.entities[0].selected = 1;
    expect(ucad_entities_rotate(&drawing, 0.0, 0.0, 90.0, 0) == 1, "an extruded line rotates");
    {
        double x0 = 0.0;
        double y0 = 0.0;
        double x1 = 0.0;
        double y1 = 0.0;
        int got = ucad_line_world(&drawing.entities[0], &x0, &y0, &x1, &y1);
        int forward = near(x0, 0.0) && near(y0, -1.0) && near(x1, 0.0) && near(y1, -4.0);
        int back = near(x0, 0.0) && near(y0, -4.0) && near(x1, 0.0) && near(y1, -1.0);
        expect(got && (forward || back), "an extruded line rotates in world space");
    }

    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    ucad_shell_init(&shell);
    shell.osnap_on = 0;
    expect(ucad_drawing_add_rect(&drawing, 0.0, 0.0, 4.0, 2.0), "hatch rotate rectangle");
    drawing.entities[0].selected = 1;
    submit_text(&shell, &view, &tune, &drawing, "hatch");
    {
        int hatch_i = -1;
        for (int i = 0; i < drawing.ent_count; i++) {
            if (drawing.entities[i].kind == UCAD_ENT_HATCH) {
                hatch_i = i;
            }
        }
        expect(strcmp(shell.status, "Hatch") == 0 && hatch_i >= 0 && drawing.entities[hatch_i].extra1 >= 1,
               "the rectangle hatches before it rotates");
        if (hatch_i >= 0 && drawing.entities[hatch_i].extra1 >= 1) {
            double before = drawing.patterns[drawing.entities[hatch_i].extra0].angle;
            drawing.entities[hatch_i].selected = 1;
            expect(ucad_entities_rotate(&drawing, 0.0, 0.0, 90.0, 0) == 1, "a hatch rotates");
            double after = drawing.patterns[drawing.entities[hatch_i].extra0].angle;
            expect(near(cos(after), -sin(before)) && near(sin(after), cos(before)),
                   "a hatch pattern turns with the hatch");
        }
    }

    ucad_drawing_free(&drawing);
    ucad_shell_init(&shell);
    shell.osnap_on = 0;
    ucad_drawing_init(&drawing);
    expect(ucad_drawing_add_line(&drawing, 0.0, 0.0, 4.0, 0.0), "prompt rotate line");
    submit_text(&shell, &view, &tune, &drawing, "rotate");
    expect(strcmp(shell.status, "Select objects:") == 0 && shell.pick_phase == UCAD_PICK_ROTATE,
           "rotate asks for objects");
    submit_text(&shell, &view, &tune, &drawing, "c");
    expect(strcmp(shell.status, "Select objects:") == 0 && shell.pick_phase == UCAD_PICK_ROTATE &&
               shell.rotate_copy == 0,
           "c during selection is not copy");
    submit_text(&shell, &view, &tune, &drawing, "");
    expect(strcmp(shell.status, "Nothing selected.") == 0 && shell.pick_phase == UCAD_PICK_NONE,
           "enter with nothing selected ends rotate");

    submit_text(&shell, &view, &tune, &drawing, "rotate");
    submit_text(&shell, &view, &tune, &drawing, "2,0");
    submit_text(&shell, &view, &tune, &drawing, "");
    expect(strcmp(shell.status, "Specify base point:") == 0 && shell.pick_phase == UCAD_PICK_ROTATE_BASE &&
               drawing.entities[0].selected,
           "a typed point selects the line");
    submit_text(&shell, &view, &tune, &drawing, "");
    expect(strcmp(shell.status, "Ready") == 0 && shell.pick_phase == UCAD_PICK_NONE &&
               has_line(&drawing, 0.0, 0.0, 4.0, 0.0),
           "enter at the base point ends rotate");

    drawing.entities[0].selected = 1;
    drawing.modified = 0;
    submit_text(&shell, &view, &tune, &drawing, "rotate 0,0");
    expect(strcmp(shell.status, "Specify rotation angle or [Copy/Reference]:") == 0 &&
               shell.pick_phase == UCAD_PICK_ROTATE_ANGLE,
           "a base point asks for an angle");
    submit_text(&shell, &view, &tune, &drawing, "");
    expect(strcmp(shell.status, "Rotate") == 0 && drawing.modified == 0 && has_line(&drawing, 0.0, 0.0, 4.0, 0.0),
           "enter at the angle is 0");

    drawing.entities[0].selected = 1;
    drawing.modified = 0;
    submit_text(&shell, &view, &tune, &drawing, "rotate 0,0 90");
    expect(strcmp(shell.status, "Rotate") == 0 && has_line(&drawing, 0.0, 0.0, 0.0, 4.0),
           "rotate 90 turns the line");

    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    expect(ucad_drawing_add_line(&drawing, 0.0, 0.0, 4.0, 0.0), "negative rotate line");
    drawing.entities[0].selected = 1;
    submit_text(&shell, &view, &tune, &drawing, "rotate 0,0 -90");
    expect(strcmp(shell.status, "Rotate") == 0 && has_line(&drawing, 0.0, 0.0, 0.0, -4.0),
           "a negative angle turns clockwise");

    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    expect(ucad_drawing_add_line(&drawing, 0.0, 0.0, 4.0, 0.0), "relative rotate line");
    drawing.entities[0].selected = 1;
    submit_text(&shell, &view, &tune, &drawing, "rotate 1,1 @0,1");
    expect(strcmp(shell.status, "Rotate") == 0 && has_line(&drawing, 2.0, 0.0, 2.0, 4.0),
           "a point gives the angle from the base");

    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    expect(ucad_drawing_add_line(&drawing, 0.0, 0.0, 4.0, 0.0), "coincident rotate line");
    drawing.entities[0].selected = 1;
    drawing.modified = 0;
    submit_text(&shell, &view, &tune, &drawing, "rotate 0,0 0,0");
    expect(strcmp(shell.status, "Points are coincident.") == 0 && shell.pick_phase == UCAD_PICK_ROTATE_ANGLE &&
               drawing.modified == 0,
           "a point on the base stays on the angle prompt");

    submit_text(&shell, &view, &tune, &drawing, "r");
    expect(strcmp(shell.status, "Specify the reference angle <0>:") == 0 && shell.pick_phase == UCAD_PICK_ROTATE_REF,
           "r during the angle is reference");
    submit_text(&shell, &view, &tune, &drawing, "c");
    expect(strcmp(shell.status, "Point or option keyword required.") == 0 &&
               shell.pick_phase == UCAD_PICK_ROTATE_REF && shell.rotate_copy == 0,
           "c during reference is not copy");
    submit_text(&shell, &view, &tune, &drawing, "1,1");
    expect(shell.pick_phase == UCAD_PICK_ROTATE_REF2, "a reference point asks for the second");
    submit_text(&shell, &view, &tune, &drawing, "1,1");
    expect(strcmp(shell.status, "Points are coincident.") == 0 && shell.pick_phase == UCAD_PICK_ROTATE_REF2,
           "coincident reference points stay");
    submit_text(&shell, &view, &tune, &drawing, "");
    expect(strcmp(shell.status, "Ready") == 0 && shell.pick_phase == UCAD_PICK_NONE && drawing.modified == 0 &&
               has_line(&drawing, 0.0, 0.0, 4.0, 0.0),
           "enter on the reference's second point ends rotate");

    drawing.entities[0].selected = 1;
    drawing.modified = 0;
    submit_text(&shell, &view, &tune, &drawing, "rotate 0,0 r 45 135");
    expect(strcmp(shell.status, "Rotate") == 0 && has_line(&drawing, 0.0, 0.0, 0.0, 4.0),
           "a reference number and a new angle subtract");

    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    expect(ucad_drawing_add_line(&drawing, 0.0, 0.0, 4.0, 0.0), "two-point reference line");
    drawing.entities[0].selected = 1;
    drawing.modified = 0;
    submit_text(&shell, &view, &tune, &drawing, "rotate 0,0 r 2,0 2,2 90");
    expect(strcmp(shell.status, "Rotate") == 0 && drawing.modified == 0 && has_line(&drawing, 0.0, 0.0, 4.0, 0.0),
           "a two-point reference is the angle of that segment");

    drawing.entities[0].selected = 1;
    submit_text(&shell, &view, &tune, &drawing, "rotate 0,0 r 0 p 1,0 1,1");
    expect(strcmp(shell.status, "Rotate") == 0 && has_line(&drawing, 0.0, 0.0, 0.0, 4.0),
           "points give the new angle from their own segment");

    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    expect(ucad_drawing_add_line(&drawing, 0.0, 0.0, 4.0, 0.0), "reference enter line");
    drawing.entities[0].selected = 1;
    drawing.modified = 0;
    submit_text(&shell, &view, &tune, &drawing, "rotate 0,0 r 90");
    expect(strcmp(shell.status, "Specify the new angle or [Points] <0>:") == 0 &&
               shell.pick_phase == UCAD_PICK_ROTATE_NEW,
           "a reference number asks for the new angle");
    submit_text(&shell, &view, &tune, &drawing, "");
    expect(strcmp(shell.status, "Rotate") == 0 && has_line(&drawing, 0.0, 0.0, 0.0, -4.0),
           "enter at the new angle uses 0");

    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    expect(ucad_drawing_add_line(&drawing, 0.0, 0.0, 4.0, 0.0), "copy command line");
    drawing.entities[0].selected = 1;
    drawing.modified = 0;
    submit_text(&shell, &view, &tune, &drawing, "rotate 0,0 c");
    expect(shell.rotate_copy == 1 && shell.pick_phase == UCAD_PICK_ROTATE_ANGLE &&
               strcmp(shell.status, "Specify rotation angle or [Copy/Reference]:") == 0,
           "c keeps the originals and stays on the angle prompt");
    ucad_shell_key(&shell, UCAD_KEY_ESCAPE, 1);
    expect(strcmp(shell.status, "*Cancel*") == 0 && shell.pick_phase == UCAD_PICK_NONE && shell.rotate_copy == 0 &&
               drawing.modified == 0 && count_kind(&drawing, UCAD_ENT_LINE) == 1,
           "escape cancels rotate and clears copy mode");

    drawing.entities[0].selected = 1;
    drawing.modified = 0;
    submit_text(&shell, &view, &tune, &drawing, "rotate 0,0 c");
    submit_text(&shell, &view, &tune, &drawing, "");
    expect(strcmp(shell.status, "Rotate") == 0 && drawing.modified == 1 && count_kind(&drawing, UCAD_ENT_LINE) == 2 &&
               line_marked(&drawing, 0.0, 0.0, 4.0, 0.0, 1),
           "copy mode at enter still duplicates");

    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    expect(ucad_drawing_add_line(&drawing, 0.0, 0.0, 4.0, 0.0), "click rotate line");
    drawing.entities[0].selected = 1;
    submit_text(&shell, &view, &tune, &drawing, "rotate");
    click_world(&shell, &drawing, &view, viewport, 0.0, 0.0, 0);
    expect(shell.pick_phase == UCAD_PICK_ROTATE_ANGLE, "a click sets the base point");
    click_world(&shell, &drawing, &view, viewport, 0.0, 1.0, 0);
    expect(strcmp(shell.status, "Rotate") == 0 && has_line(&drawing, 0.0, 0.0, 0.0, 4.0),
           "a second click is the angle from the base");

    submit_text(&shell, &view, &tune, &drawing, "line");
    submit_text(&shell, &view, &tune, &drawing, "rotate");
    expect(shell.draw_mode == UCAD_DRAW_LINE && strcmp(shell.status, "Point or option keyword required.") == 0,
           "rotate during line is a point keyword");
    ucad_shell_key(&shell, UCAD_KEY_ESCAPE, 1);

    ucad_shell_init(&shell);
    shell.osnap_on = 0;
    ucad_shell_text(&shell, 'r');
    {
        char ghost[80];
        ucad_shell_completion(&shell, &view, &tune, 2.0f, &drawing, ghost, sizeof ghost);
        expect(strcmp(ghost, "ect <x,y>: ") == 0, "r still completes to rect");
    }
    ucad_shell_text(&shell, 'e');
    {
        char ghost[80];
        ucad_shell_completion(&shell, &view, &tune, 2.0f, &drawing, ghost, sizeof ghost);
        expect(strcmp(ghost, "ct <x,y>: ") == 0, "re still completes to rect");
    }
    ucad_shell_key(&shell, UCAD_KEY_ESCAPE, 1);
    ucad_shell_text(&shell, 'r');
    ucad_shell_text(&shell, 'o');
    {
        char ghost[80];
        ucad_shell_completion(&shell, &view, &tune, 2.0f, &drawing, ghost, sizeof ghost);
        expect(strcmp(ghost, "tate") == 0, "ro completes to rotate");
    }
    ucad_shell_text(&shell, 't');
    ucad_shell_text(&shell, 'a');
    {
        char ghost[80];
        ucad_shell_completion(&shell, &view, &tune, 2.0f, &drawing, ghost, sizeof ghost);
        expect(strcmp(ghost, "te") == 0, "rota completes to rotate");
    }
    ucad_shell_key(&shell, UCAD_KEY_ESCAPE, 1);

    snprintf(shell.command, sizeof shell.command, "help");
    shell.command_len = (int)strlen(shell.command);
    shell.caret = shell.command_len;
    shell.command_open = 1;
    ucad_shell_submit(&shell, &view, &tune, 2.0f, NULL, 800.0f, 600.0f);
    expect(strstr(shell.status, "rotate") == NULL && strstr(shell.status, "rect") != NULL &&
               strlen(shell.status) + 1 < sizeof shell.status,
           "help does not list rotate");

    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    expect(ucad_drawing_add_line(&drawing, 0.0, 0.0, 10.0, 0.0), "rubber-band rotate line");
    drawing.entities[0].selected = 1;
    ucad_shell_init(&shell);
    shell.osnap_on = 0;
    shell.pick_phase = UCAD_PICK_ROTATE_BASE;
    shell.pick_x = 0.0;
    shell.pick_y = 0.0;
    {
        UcadLayout layout;
        UcadFrame frame;
        UcadJobs *jobs = ucad_jobs_create(0);
        float x0 = 0.0f;
        float y0 = 0.0f;
        float x1 = 0.0f;
        float y1 = 0.0f;
        ucad_layout_build(&layout, 800.0f, 600.0f, 1.0f, 0, 0.0f);
        memset(&frame, 0, sizeof frame);
        expect(jobs != NULL, "rotate preview job pool");
        if (jobs) {
            ucad_view_init(&view, 16.0);
            view.center_x = 2.0;
            view.center_y = 0.0;
            view.target_center_x = 2.0;
            view.target_center_y = 0.0;
            ucad_scene_build(&frame, jobs, &view, &layout, &shell, &tune, 4.0, 1.0, 1, 60.0, "test", &drawing);
            screen_point(&view, layout.viewport, 0.0, 0.0, &x0, &y0);
            screen_point(&view, layout.viewport, 4.0, 1.0, &x1, &y1);
            expect(!has_segment(&frame, x0, y0, x1, y1), "the base point has no rubber-band");
            ucad_frame_reset(&frame);
            shell.pick_phase = UCAD_PICK_ROTATE_ANGLE;
            ucad_scene_build(&frame, jobs, &view, &layout, &shell, &tune, 4.0, 1.0, 1, 60.0, "test", &drawing);
            expect(has_segment(&frame, x0, y0, x1, y1), "the angle rubber-band runs from the base to the cursor");
            ucad_frame_reset(&frame);
            shell.pick_phase = UCAD_PICK_ROTATE_REF2;
            shell.circle_x = 1.0;
            shell.circle_y = 0.0;
            ucad_scene_build(&frame, jobs, &view, &layout, &shell, &tune, 1.0, 2.0, 1, 60.0, "test", &drawing);
            screen_point(&view, layout.viewport, 1.0, 0.0, &x0, &y0);
            screen_point(&view, layout.viewport, 1.0, 2.0, &x1, &y1);
            expect(has_segment(&frame, x0, y0, x1, y1),
                   "the reference rubber-band runs from the first reference point");
            ucad_frame_free(&frame);
            ucad_jobs_destroy(jobs);
        }
    }

    ucad_drawing_free(&drawing);
}

static int has_open_chain(const UcadDrawing *drawing, const double *xs, const double *ys, int n)
{
    for (int i = 0; i < drawing->ent_count; i++) {
        const UcadEntity *entity = &drawing->entities[i];
        if (entity->kind != UCAD_ENT_POLY || entity->nvert != n || (entity->flags & UCAD_POLY_CLOSED) != 0) {
            continue;
        }
        if (entity->vert0 < 0 || entity->vert0 + n > drawing->vert_count) {
            continue;
        }
        const UcadVertex *vert = &drawing->verts[entity->vert0];
        int forward = 1;
        int back = 1;
        for (int k = 0; k < n; k++) {
            if (!near(vert[k].x, xs[k]) || !near(vert[k].y, ys[k]) || vert[k].bulge != 0.0) {
                forward = 0;
            }
            if (!near(vert[k].x, xs[n - 1 - k]) || !near(vert[k].y, ys[n - 1 - k])) {
                back = 0;
            }
        }
        if (forward || back) {
            return 1;
        }
    }
    return 0;
}

static void test_erase(void)
{
    UcadTuning tune;
    ucad_tuning_default(&tune);
    tune.smooth_tau_sec = 0.0;
    UcadView view;
    ucad_view_init(&view, 10.0);
    UcadViewport viewport = {0.0f, 0.0f, 200.0f, 100.0f};
    UcadShell shell;
    ucad_shell_init(&shell);
    shell.osnap_on = 0;
    UcadDrawing drawing;
    ucad_drawing_init(&drawing);

    expect(ucad_drawing_add_line(&drawing, 0.0, 0.0, 10.0, 0.0), "erase line");
    expect(ucad_drawing_add_line(&drawing, 0.0, 2.0, 4.0, 2.0), "erase neighbor");
    expect(ucad_line_label_set(&drawing, 0, "A", 0.5, 0.0, 1.0), "label on the line being erased");
    drawing.entities[0].color = 3;
    drawing.entities[1].color = 4;
    ucad_line_select_click(&drawing, 5.0, 0.0, 0.0, 0, 1);
    drawing.modified = 0;
    submit_text(&shell, &view, &tune, &drawing, "erase");
    expect(strcmp(shell.status, "Erase") == 0 && shell.pick_phase == UCAD_PICK_NONE && drawing.modified == 1 &&
               drawing.entities[0].kind == UCAD_ENT_NONE && drawing.entities[0].selected == 0 &&
               has_line(&drawing, 0.0, 2.0, 4.0, 2.0) && drawing.entities[1].color == 4 &&
               drawing.entities[1].selected == 0 && ucad_selection_count(&drawing) == 0,
           "erase removes the selected line and leaves the other");
    {
        double x = 0.0;
        double y = 0.0;
        double angle = 0.0;
        double width = 0.0;
        double height = 0.0;
        expect(!ucad_line_label_geom(&drawing, 0, &x, &y, &angle, &width, &height), "erasing a line removes its label");
    }

    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    expect(ucad_drawing_add_rect(&drawing, 0.0, 0.0, 10.0, 4.0), "erase rectangle");
    expect(ucad_drawing_add_line(&drawing, 12.0, 0.0, 16.0, 0.0), "line beside the rectangle");
    drawing.entities[0].selected = 1;
    drawing.entities[0].color = 5;
    drawing.modified = 0;
    submit_text(&shell, &view, &tune, &drawing, "e");
    expect(strcmp(shell.status, "Erase") == 0 && drawing.entities[0].kind == UCAD_ENT_NONE &&
               drawing.entities[0].color == 5 && count_kind(&drawing, UCAD_ENT_LINE) == 1 &&
               has_line(&drawing, 12.0, 0.0, 16.0, 0.0) && drawing.modified == 1,
           "e removes a selected rectangle and leaves the line");

    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    expect(ucad_drawing_add_circle(&drawing, 1.0, 2.0, 3.0), "erase circle");
    drawing.entities[0].selected = 1;
    drawing.entities[0].color = 6;
    drawing.modified = 0;
    expect(ucad_entities_erase(&drawing) == 1 && drawing.entities[0].kind == UCAD_ENT_NONE &&
               drawing.entities[0].color == 6 && drawing.entities[0].selected == 0 && drawing.modified == 1,
           "erase removes a selected circle");

    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    expect(ucad_drawing_add_line(&drawing, 0.0, 0.0, 4.0, 0.0), "hidden erase line");
    expect(ucad_drawing_add_line(&drawing, 0.0, 3.0, 4.0, 3.0), "visible erase neighbor");
    drawing.layers[0].off = 1;
    drawing.entities[0].selected = 1;
    drawing.modified = 0;
    submit_text(&shell, &view, &tune, &drawing, "erase");
    expect(strcmp(shell.status, "Erase") == 0 && drawing.entities[0].kind == UCAD_ENT_NONE &&
               has_line(&drawing, 0.0, 3.0, 4.0, 3.0) && drawing.modified == 1,
           "erase removes a selected line on a hidden layer");

    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    expect(ucad_drawing_add_line(&drawing, 0.0, 0.0, 4.0, 0.0), "block-owned erase line");
    drawing.entities[0].block_owned = 1;
    drawing.entities[0].selected = 1;
    drawing.modified = 0;
    expect(ucad_entities_erase(&drawing) == 0 && drawing.modified == 0 && has_line(&drawing, 0.0, 0.0, 4.0, 0.0) &&
               drawing.entities[0].selected == 1,
           "a block-owned line stays");
    submit_text(&shell, &view, &tune, &drawing, "erase");
    expect(strcmp(shell.status, "Select objects:") == 0 && shell.pick_phase == UCAD_PICK_ERASE &&
               has_line(&drawing, 0.0, 0.0, 4.0, 0.0),
           "a block-owned line does not count as a selection");
    submit_text(&shell, &view, &tune, &drawing, "");
    expect(strcmp(shell.status, "Nothing selected.") == 0 && drawing.modified == 0 &&
               has_line(&drawing, 0.0, 0.0, 4.0, 0.0) && drawing.entities[0].block_owned == 1,
           "enter leaves the block-owned line");

    ucad_shell_init(&shell);
    shell.osnap_on = 0;
    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    expect(ucad_drawing_add_line(&drawing, 0.0, 0.0, 8.0, 0.0), "prompt erase line");
    drawing.modified = 0;
    submit_text(&shell, &view, &tune, &drawing, "erase");
    expect(strcmp(shell.status, "Select objects:") == 0 && shell.pick_phase == UCAD_PICK_ERASE,
           "erase asks for objects");
    submit_text(&shell, &view, &tune, &drawing, "");
    expect(strcmp(shell.status, "Nothing selected.") == 0 && shell.pick_phase == UCAD_PICK_NONE &&
               drawing.modified == 0 && has_line(&drawing, 0.0, 0.0, 8.0, 0.0),
           "enter with nothing selected ends erase");
    submit_text(&shell, &view, &tune, &drawing, "erase");
    click_world(&shell, &drawing, &view, viewport, 0.0, 20.0, 0);
    expect(ucad_selection_count(&drawing) == 0 && shell.pick_phase == UCAD_PICK_ERASE,
           "a miss during erase keeps the prompt");
    submit_text(&shell, &view, &tune, &drawing, "4,0");
    expect(ucad_selection_count(&drawing) == 1 && shell.pick_phase == UCAD_PICK_ERASE,
           "a typed point selects a line during erase");
    submit_text(&shell, &view, &tune, &drawing, "");
    expect(strcmp(shell.status, "Erase") == 0 && drawing.entities[0].kind == UCAD_ENT_NONE &&
               ucad_selection_count(&drawing) == 0,
           "enter erases the line under the typed point");

    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    expect(ucad_drawing_add_line(&drawing, 0.0, 0.0, 10.0, 0.0), "click erase line");
    expect(ucad_drawing_add_line(&drawing, 0.0, 4.0, 6.0, 4.0), "click erase neighbor");
    submit_text(&shell, &view, &tune, &drawing, "e");
    click_world(&shell, &drawing, &view, viewport, 5.0, 0.0, 0);
    click_world(&shell, &drawing, &view, viewport, 3.0, 4.0, 0);
    expect(ucad_selection_count(&drawing) == 2 && shell.pick_phase == UCAD_PICK_ERASE, "two clicks add both lines");
    submit_text(&shell, &view, &tune, &drawing, "");
    expect(strcmp(shell.status, "Erase") == 0 && count_kind(&drawing, UCAD_ENT_LINE) == 0, "enter erases both lines");

    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    expect(ucad_drawing_add_line(&drawing, 0.0, 0.0, 10.0, 0.0), "escape erase line");
    submit_text(&shell, &view, &tune, &drawing, "erase");
    click_world(&shell, &drawing, &view, viewport, 5.0, 0.0, 0);
    drawing.modified = 0;
    ucad_shell_key(&shell, UCAD_KEY_ESCAPE, 1);
    expect(strcmp(shell.status, "*Cancel*") == 0 && shell.pick_phase == UCAD_PICK_NONE && drawing.modified == 0 &&
               has_line(&drawing, 0.0, 0.0, 10.0, 0.0) && drawing.entities[0].selected,
           "escape cancels erase and leaves the line selected");

    submit_text(&shell, &view, &tune, &drawing, "line");
    submit_text(&shell, &view, &tune, &drawing, "e");
    expect(shell.draw_mode == UCAD_DRAW_LINE && strcmp(shell.status, "Point or option keyword required.") == 0 &&
               count_kind(&drawing, UCAD_ENT_LINE) == 1,
           "e during line is not erase");
    ucad_shell_key(&shell, UCAD_KEY_ESCAPE, 1);

    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    expect(ucad_drawing_add_line(&drawing, 0.0, 0.0, 10.0, 0.0), "fillet erase line");
    expect(ucad_drawing_add_line(&drawing, 0.0, 0.0, 0.0, 10.0), "fillet erase mate");
    submit_text(&shell, &view, &tune, &drawing, "fillet");
    submit_text(&shell, &view, &tune, &drawing, "e");
    expect(shell.pick_phase == UCAD_PICK_FILLET_FIRST && count_kind(&drawing, UCAD_ENT_LINE) == 2,
           "e during fillet is not erase");
    ucad_shell_key(&shell, UCAD_KEY_ESCAPE, 1);

    ucad_shell_init(&shell);
    shell.osnap_on = 0;
    ucad_shell_text(&shell, 'e');
    ucad_shell_text(&shell, 'r');
    {
        char ghost[80];
        ucad_shell_completion(&shell, &view, &tune, 2.0f, NULL, ghost, sizeof ghost);
        expect(strcmp(ghost, "ase") == 0, "er completes to erase");
    }
    ucad_shell_key(&shell, UCAD_KEY_ESCAPE, 1);
    ucad_shell_text(&shell, 'x');
    {
        char ghost[80];
        ucad_shell_completion(&shell, &view, &tune, 2.0f, NULL, ghost, sizeof ghost);
        expect(ghost[0] == 0, "x does not complete");
    }
    ucad_shell_key(&shell, UCAD_KEY_ESCAPE, 1);

    snprintf(shell.command, sizeof shell.command, "help");
    shell.command_len = (int)strlen(shell.command);
    shell.caret = shell.command_len;
    shell.command_open = 1;
    ucad_shell_submit(&shell, &view, &tune, 2.0f, NULL, 800.0f, 600.0f);
    expect(strstr(shell.status, "erase") == NULL && strlen(shell.status) + 1 < sizeof shell.status,
           "help does not list erase");

    ucad_shell_init(&shell);
    shell.osnap_on = 0;
    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    expect(ucad_drawing_add_line(&drawing, 0.0, 0.0, 4.0, 0.0), "delete line");
    drawing.entities[0].selected = 1;
    drawing.modified = 0;
    expect(ucad_shell_delete(&shell, &drawing) == 1 && strcmp(shell.status, "Erase") == 0 &&
               drawing.entities[0].kind == UCAD_ENT_NONE && drawing.modified == 1,
           "delete erases the selection");
    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    expect(ucad_drawing_add_line(&drawing, 2.0, 0.0, 6.0, 0.0), "backspace erase line");
    drawing.entities[0].selected = 1;
    drawing.modified = 0;
    expect(!shell.command_open && ucad_shell_delete(&shell, &drawing) == 1 && strcmp(shell.status, "Erase") == 0 &&
               drawing.entities[0].kind == UCAD_ENT_NONE,
           "backspace with the command line closed erases the selection");
    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    expect(ucad_drawing_add_line(&drawing, 0.0, 0.0, 4.0, 0.0), "delete empty line");
    expect(ucad_shell_delete(&shell, &drawing) == 1 && shell.pick_phase == UCAD_PICK_ERASE &&
               strcmp(shell.status, "Select objects:") == 0 && has_line(&drawing, 0.0, 0.0, 4.0, 0.0),
           "delete with nothing selected asks for objects");
    expect(ucad_shell_delete(&shell, &drawing) == 1 && shell.pick_phase == UCAD_PICK_ERASE &&
               strcmp(shell.status, "Select objects:") == 0,
           "delete again stays in that prompt");
    ucad_shell_key(&shell, UCAD_KEY_ESCAPE, 1);

    ucad_shell_init(&shell);
    shell.osnap_on = 0;
    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    expect(ucad_drawing_add_line(&drawing, 1.0, 1.0, 5.0, 1.0), "delete typing line");
    drawing.entities[0].selected = 1;
    ucad_shell_text(&shell, 'a');
    ucad_shell_text(&shell, 'b');
    ucad_shell_text(&shell, 'c');
    ucad_shell_key(&shell, UCAD_KEY_LEFT, 1);
    ucad_shell_key(&shell, UCAD_KEY_LEFT, 1);
    expect(ucad_shell_delete(&shell, &drawing) == 1 && strcmp(shell.command, "ac") == 0 &&
               has_line(&drawing, 1.0, 1.0, 5.0, 1.0) && drawing.entities[0].selected == 1,
           "delete in the command line removes the character at the caret");
    ucad_shell_key(&shell, UCAD_KEY_RIGHT, 1);
    ucad_shell_key(&shell, UCAD_KEY_RIGHT, 1);
    expect(ucad_shell_delete(&shell, &drawing) == 1 && strcmp(shell.command, "ac") == 0 &&
               has_line(&drawing, 1.0, 1.0, 5.0, 1.0),
           "delete at the end of the command line leaves the selection");

    ucad_shell_init(&shell);
    shell.osnap_on = 0;
    snprintf(shell.command, sizeof shell.command, "line 0,0");
    ucad_shell_submit(&shell, &view, &tune, 2.0f, &drawing, 800.0f, 600.0f);
    expect(shell.draw_mode == UCAD_DRAW_LINE && ucad_shell_delete(&shell, &drawing) == 1 &&
               shell.draw_mode == UCAD_DRAW_LINE && has_line(&drawing, 1.0, 1.0, 5.0, 1.0),
           "delete during line leaves the drawing");
    ucad_shell_key(&shell, UCAD_KEY_ESCAPE, 1);

    ucad_drawing_free(&drawing);
}

static int sweep_holds(double start, double end, double deg)
{
    double ccw = end - start;
    double rel = deg - start;
    if (ccw <= 0.0) {
        ccw += 360.0;
    }
    if (rel < 0.0) {
        rel += 360.0;
    }
    if (rel >= 360.0) {
        rel -= 360.0;
    }
    return rel <= ccw + 1.0e-4;
}

static void test_trim(void)
{
    UcadTuning tune;
    ucad_tuning_default(&tune);
    tune.smooth_tau_sec = 0.0;
    UcadView view;
    ucad_view_init(&view, 10.0);
    UcadViewport viewport = {0.0f, 0.0f, 200.0f, 100.0f};
    UcadShell shell;
    ucad_shell_init(&shell);
    shell.osnap_on = 0;
    UcadDrawing drawing;
    ucad_drawing_init(&drawing);

    expect(ucad_drawing_add_line(&drawing, 0.0, 0.0, 10.0, 0.0), "trim target");
    drawing.entities[0].color = 3;
    expect(ucad_drawing_add_line(&drawing, 4.0, -1.0, 4.0, 1.0), "one cutting edge");
    drawing.entities[1].selected = 1;
    drawing.modified = 0;
    expect(ucad_entity_trim(&drawing, 0, 2.0, 0.0, 0) == 1 && has_line(&drawing, 4.0, 0.0, 10.0, 0.0) &&
               drawing.entities[0].color == 3 && drawing.entities[0].selected == 0 && drawing.modified == 1,
           "a pick on the near side shortens the line to the cutting edge");

    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    expect(ucad_drawing_add_line(&drawing, 0.0, 0.0, 10.0, 0.0), "far trim target");
    expect(ucad_drawing_add_line(&drawing, 4.0, -1.0, 4.0, 1.0), "far cutting edge");
    drawing.entities[1].selected = 1;
    expect(ucad_entity_trim(&drawing, 0, 8.0, 0.0, 0) == 1 && has_line(&drawing, 0.0, 0.0, 4.0, 0.0) &&
               count_kind(&drawing, UCAD_ENT_LINE) == 2,
           "a pick on the far side keeps the other end");

    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    expect(ucad_drawing_add_line(&drawing, 0.0, 0.0, 10.0, 0.0), "split trim target");
    expect(ucad_drawing_add_line(&drawing, 3.0, -1.0, 3.0, 1.0), "left cutting edge");
    expect(ucad_drawing_add_line(&drawing, 7.0, -1.0, 7.0, 1.0), "right cutting edge");
    drawing.entities[1].selected = 1;
    drawing.entities[2].selected = 2;
    expect(ucad_entity_trim(&drawing, 0, 5.0, 0.0, 0) == 1 && has_line(&drawing, 0.0, 0.0, 3.0, 0.0) &&
               has_line(&drawing, 7.0, 0.0, 10.0, 0.0) && count_kind(&drawing, UCAD_ENT_LINE) == 4,
           "a pick between two edges splits the line");

    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    expect(ucad_drawing_add_line(&drawing, 0.0, 0.0, 10.0, 0.0), "end pick target");
    expect(ucad_drawing_add_line(&drawing, 3.0, -1.0, 3.0, 1.0), "end pick left edge");
    expect(ucad_drawing_add_line(&drawing, 7.0, -1.0, 7.0, 1.0), "end pick right edge");
    drawing.entities[1].selected = 1;
    drawing.entities[2].selected = 2;
    expect(ucad_entity_trim(&drawing, 0, 1.0, 0.0, 0) == 1 && has_line(&drawing, 3.0, 0.0, 10.0, 0.0) &&
               !has_line(&drawing, 0.0, 0.0, 3.0, 0.0),
           "a pick before both edges stops at the nearer one");

    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    expect(ucad_drawing_add_line(&drawing, 0.0, 0.0, 10.0, 0.0), "parallel target");
    expect(ucad_drawing_add_line(&drawing, 0.0, 1.0, 10.0, 1.0), "parallel edge");
    drawing.entities[1].selected = 1;
    drawing.modified = 0;
    expect(ucad_entity_trim(&drawing, 0, 5.0, 0.0, 0) == 0 && drawing.modified == 0 &&
               has_line(&drawing, 0.0, 0.0, 10.0, 0.0) && has_line(&drawing, 0.0, 1.0, 10.0, 1.0),
           "a parallel edge leaves the line");

    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    expect(ucad_drawing_add_line(&drawing, 0.0, 0.0, 10.0, 0.0), "unselected target");
    expect(ucad_drawing_add_line(&drawing, 4.0, -1.0, 4.0, 1.0), "unselected edge");
    drawing.modified = 0;
    expect(ucad_entity_trim(&drawing, 0, 2.0, 0.0, 0) == 0 && drawing.modified == 0 &&
               has_line(&drawing, 0.0, 0.0, 10.0, 0.0),
           "an unselected edge is ignored");
    expect(ucad_entity_trim(&drawing, 0, 2.0, 0.0, 1) == 1 && has_line(&drawing, 4.0, 0.0, 10.0, 0.0),
           "select all uses that edge");

    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    expect(ucad_drawing_add_line(&drawing, 0.0, 0.0, 10.0, 0.0), "lone trim line");
    drawing.modified = 0;
    expect(ucad_entity_trim(&drawing, 0, 5.0, 0.0, 1) == 0 && drawing.modified == 0 &&
               has_line(&drawing, 0.0, 0.0, 10.0, 0.0),
           "a line is not its own cutting edge");

    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    expect(ucad_drawing_add_line(&drawing, 0.0, 0.0, 10.0, 0.0), "circle cutter target");
    expect(ucad_drawing_add_circle(&drawing, 5.0, 0.0, 2.0), "circle cutter");
    expect(ucad_entity_trim(&drawing, 0, 5.0, 0.0, 1) == 1 && has_line(&drawing, 0.0, 0.0, 3.0, 0.0) &&
               has_line(&drawing, 7.0, 0.0, 10.0, 0.0),
           "a circle cuts the line at both crossings");

    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    expect(ucad_drawing_add_line(&drawing, -10.0, 0.0, 10.0, 0.0), "arc cutter target");
    {
        UcadEntity *arc = add_kind(&drawing, UCAD_ENT_ARC);
        expect(arc != NULL, "arc cutter storage");
        if (arc) {
            arc->x = 0.0;
            arc->y = 0.0;
            arc->u0 = 5.0;
            arc->u1 = 0.0;
            arc->u2 = 180.0;
        }
    }
    expect(ucad_entity_trim(&drawing, 0, 0.0, 0.0, 1) == 1 && has_line(&drawing, -10.0, 0.0, -5.0, 0.0) &&
               has_line(&drawing, 5.0, 0.0, 10.0, 0.0),
           "an arc cuts the line at its ends");

    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    expect(ucad_drawing_add_line(&drawing, 0.0, 0.0, 10.0, 0.0), "ray target");
    {
        UcadEntity *ray = add_kind(&drawing, UCAD_ENT_RAY);
        expect(ray != NULL, "ray storage");
        if (ray) {
            ray->x = 4.0;
            ray->y = 2.0;
            ray->x2 = 0.0;
            ray->y2 = 1.0;
        }
    }
    drawing.modified = 0;
    expect(ucad_entity_trim(&drawing, 0, 2.0, 0.0, 1) == 0 && drawing.modified == 0 &&
               has_line(&drawing, 0.0, 0.0, 10.0, 0.0),
           "a ray does not cut behind its start");
    drawing.entities[1].kind = UCAD_ENT_XLINE;
    expect(ucad_entity_trim(&drawing, 0, 2.0, 0.0, 1) == 1 && has_line(&drawing, 4.0, 0.0, 10.0, 0.0),
           "an xline cuts on both sides of its base");

    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    expect(ucad_drawing_add_line(&drawing, 0.0, 0.0, 10.0, 0.0), "forward ray target");
    {
        UcadEntity *ray = add_kind(&drawing, UCAD_ENT_RAY);
        expect(ray != NULL, "forward ray storage");
        if (ray) {
            ray->x = 4.0;
            ray->y = -2.0;
            ray->x2 = 0.0;
            ray->y2 = 1.0;
        }
    }
    expect(ucad_entity_trim(&drawing, 0, 2.0, 0.0, 1) == 1 && has_line(&drawing, 4.0, 0.0, 10.0, 0.0),
           "a ray cuts in front of its start");

    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    expect(ucad_drawing_add_line(&drawing, -2.0, 2.0, 8.0, 2.0), "rectangle cutter target");
    expect(ucad_drawing_add_rect(&drawing, 0.0, 0.0, 4.0, 4.0), "rectangle cutter");
    expect(ucad_entity_trim(&drawing, 0, 2.0, 2.0, 1) == 1 && has_line(&drawing, -2.0, 2.0, 0.0, 2.0) &&
               has_line(&drawing, 4.0, 2.0, 8.0, 2.0),
           "a rectangle edge cuts the line");

    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    expect(ucad_drawing_add_line(&drawing, 6.0, -1.0, 6.0, 5.0), "rectangle trim edge");
    expect(ucad_drawing_add_rect(&drawing, 0.0, 0.0, 10.0, 4.0), "rectangle to trim");
    drawing.entities[1].color = 5;
    expect(ucad_entity_trim(&drawing, 1, 8.0, 0.0, 1) == 1 && drawing.entities[1].kind == UCAD_ENT_NONE &&
               drawing.entities[1].selected == 0,
           "trimming a rectangle removes the picked span");
    {
        double xs[] = {10.0, 10.0, 0.0, 0.0, 6.0};
        double ys[] = {0.0, 4.0, 4.0, 0.0, 0.0};
        const UcadEntity *poly = NULL;
        for (int i = 0; i < drawing.ent_count; i++) {
            if (drawing.entities[i].kind == UCAD_ENT_POLY) {
                poly = &drawing.entities[i];
            }
        }
        expect(poly && poly->color == 5 && poly->selected == 0 && near(poly->nz, 1.0) &&
                   (poly->flags & UCAD_POLY_CLOSED) == 0 && poly_chain(&drawing, xs, ys, 5, 0),
               "the rectangle opens along the kept chain");
    }

    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    expect(ucad_drawing_add_line(&drawing, 0.0, 0.0, 0.0, 0.0), "open polyline slot");
    {
        UcadVertex *verts = calloc(3, sizeof(UcadVertex));
        expect(verts != NULL, "open polyline vertices");
        if (verts) {
            verts[1].x = 10.0;
            verts[2].x = 20.0;
            drawing.verts = verts;
            drawing.vert_count = 3;
            drawing.vert_cap = 3;
            drawing.entities[0].kind = UCAD_ENT_POLY;
            drawing.entities[0].flags = 0;
            drawing.entities[0].vert0 = 0;
            drawing.entities[0].nvert = 3;
            drawing.entities[0].nz = 1.0;
            expect(ucad_drawing_add_line(&drawing, 6.0, -1.0, 6.0, 1.0), "open polyline cutter");
            expect(ucad_entity_trim(&drawing, 0, 8.0, 0.0, 1) == 1 && drawing.entities[0].kind == UCAD_ENT_NONE,
                   "an open polyline drops the picked span");
            double head_x[] = {0.0, 6.0};
            double head_y[] = {0.0, 0.0};
            double tail_x[] = {10.0, 20.0};
            double tail_y[] = {0.0, 0.0};
            expect(count_kind(&drawing, UCAD_ENT_POLY) == 2 && has_open_chain(&drawing, head_x, head_y, 2) &&
                       has_open_chain(&drawing, tail_x, tail_y, 2),
                   "the open polyline becomes the two kept chains");
        }
    }

    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    expect(ucad_drawing_add_line(&drawing, 0.0, 0.0, 10.0, 0.0), "label trim line");
    expect(ucad_drawing_add_line(&drawing, 4.0, -1.0, 4.0, 1.0), "label trim edge");
    expect(ucad_line_label_set(&drawing, 0, "A", 0.8, 0.0, 1.0), "label on the kept side");
    drawing.entities[1].selected = 1;
    expect(ucad_entity_trim(&drawing, 0, 2.0, 0.0, 0) == 1 && has_line(&drawing, 4.0, 0.0, 10.0, 0.0) &&
               near(drawing.entities[0].u3, (0.8 - 0.4) / (1.0 - 0.4)) &&
               strcmp(stored_text(&drawing, 0), "A") == 0,
           "a label on the kept side stays with that side");

    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    expect(ucad_drawing_add_line(&drawing, 0.0, 0.0, 10.0, 0.0), "cleared label line");
    expect(ucad_drawing_add_line(&drawing, 4.0, -1.0, 4.0, 1.0), "cleared label edge");
    expect(ucad_line_label_set(&drawing, 0, "A", 0.8, 0.0, 1.0), "label on the removed side");
    drawing.entities[1].selected = 1;
    {
        double x = 0.0;
        double y = 0.0;
        double angle = 0.0;
        double width = 0.0;
        double height = 0.0;
        expect(ucad_entity_trim(&drawing, 0, 8.0, 0.0, 0) == 1 && has_line(&drawing, 0.0, 0.0, 4.0, 0.0) &&
                   !ucad_line_label_geom(&drawing, 0, &x, &y, &angle, &width, &height),
               "a label on the removed side is cleared");
    }

    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    expect(ucad_drawing_add_line(&drawing, 0.0, 0.0, 4.0, 0.0), "block-owned trim line");
    expect(ucad_drawing_add_line(&drawing, 2.0, -1.0, 2.0, 1.0), "block-owned trim edge");
    drawing.entities[0].block_owned = 1;
    drawing.entities[1].selected = 1;
    drawing.modified = 0;
    expect(ucad_entity_trim(&drawing, 0, 1.0, 0.0, 0) == 0 && drawing.modified == 0 &&
               has_line(&drawing, 0.0, 0.0, 4.0, 0.0) && drawing.entities[0].block_owned == 1,
           "a block-owned line stays");

    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    expect(ucad_drawing_add_circle(&drawing, 1.0, 1.0, 2.0), "circle trim target");
    expect(ucad_drawing_add_line(&drawing, -2.0, 1.0, 4.0, 1.0), "circle trim edge");
    drawing.entities[0].color = 4;
    drawing.modified = 0;
    expect(ucad_entity_trim(&drawing, 0, 1.0, 3.0, 1) == 1 && drawing.entities[0].kind == UCAD_ENT_ARC &&
               near(drawing.entities[0].x, 1.0) && near(drawing.entities[0].y, 1.0) &&
               near(drawing.entities[0].u0, 2.0) && near(drawing.entities[0].u1, 180.0) &&
               near(drawing.entities[0].u2, 0.0) && drawing.entities[0].color == 4 &&
               drawing.entities[0].selected == 0 && drawing.modified == 1 &&
               has_line(&drawing, -2.0, 1.0, 4.0, 1.0),
           "a pick on the circle removes that semicircle");
    expect(ucad_entity_trim(&drawing, 0, 1.0, -1.0, 1) == 0 && drawing.entities[0].kind == UCAD_ENT_ARC &&
               near(drawing.entities[0].u1, 180.0) && near(drawing.entities[0].u2, 0.0),
           "an arc stays whole when the cutter meets it only at the ends");

    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    expect(ucad_drawing_add_circle(&drawing, 0.0, 0.0, 5.0), "chord circle");
    expect(ucad_drawing_add_line(&drawing, -3.0, -4.0, 3.0, -4.0), "chord edge");
    drawing.modified = 0;
    expect(ucad_entity_trim(&drawing, 0, 0.0, -5.0, 0) == 0 && drawing.modified == 0 &&
               drawing.entities[0].kind == UCAD_ENT_CIRCLE,
           "an unselected chord does not trim the circle");
    drawing.entities[1].selected = 1;
    expect(ucad_entity_trim(&drawing, 0, 0.0, -5.0, 0) == 1 && drawing.entities[0].kind == UCAD_ENT_ARC &&
               near(drawing.entities[0].u0, 5.0) && drawing.entities[1].selected,
           "the selected chord removes the arc under the pick");
    {
        double start = drawing.entities[0].u1;
        double end = drawing.entities[0].u2;
        double ccw = end - start;
        double top = 90.0 - start;
        double bottom = 270.0 - start;
        if (ccw <= 0.0) {
            ccw += 360.0;
        }
        if (top < 0.0) {
            top += 360.0;
        }
        if (bottom < 0.0) {
            bottom += 360.0;
        }
        expect(top <= ccw + 1.0e-4 && bottom > ccw + 1.0e-4, "the bottom arc is gone and the top arc stays");
    }

    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    expect(ucad_drawing_add_circle(&drawing, 5.0, 0.0, 2.0), "mirrored trim circle");
    drawing.entities[0].nz = -1.0;
    expect(ucad_drawing_add_line(&drawing, -8.0, 0.0, -2.0, 0.0), "mirrored trim edge");
    drawing.entities[1].selected = 1;
    expect(ucad_entity_trim(&drawing, 0, -5.0, 2.0, 0) == 1 && drawing.entities[0].kind == UCAD_ENT_ARC &&
               near(drawing.entities[0].x, 5.0) && near(drawing.entities[0].u0, 2.0) &&
               drawing.entities[0].nz == -1.0,
           "a mirrored circle becomes an arc");
    {
        double start = drawing.entities[0].u1;
        double end = drawing.entities[0].u2;
        double ccw = end - start;
        double kept = 270.0 - start;
        double removed = 90.0 - start;
        if (ccw <= 0.0) {
            ccw += 360.0;
        }
        if (kept < 0.0) {
            kept += 360.0;
        }
        if (removed < 0.0) {
            removed += 360.0;
        }
        expect(kept <= ccw + 1.0e-4 && removed > ccw + 1.0e-4, "the mirrored pick removes the upper world arc");
    }

    ucad_shell_init(&shell);
    shell.osnap_on = 0;
    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    expect(ucad_drawing_add_circle(&drawing, 0.0, 0.0, 5.0), "inscribed circle");
    expect(ucad_drawing_add_rect(&drawing, -3.0, -4.0, 3.0, 4.0), "inscribed rectangle");
    drawing.entities[1].selected = 1;
    expect(ucad_entities_explode(&drawing) == 1 && count_kind(&drawing, UCAD_ENT_LINE) == 4,
           "explode the rectangle inside the circle");
    for (int i = 0; i < drawing.ent_count; i++) {
        double x0 = 0.0;
        double y0 = 0.0;
        double x1 = 0.0;
        double y1 = 0.0;
        int bottom = drawing.entities[i].kind == UCAD_ENT_LINE &&
                     ucad_line_world(&drawing.entities[i], &x0, &y0, &x1, &y1) &&
                     ((near(x0, -3.0) && near(y0, -4.0) && near(x1, 3.0) && near(y1, -4.0)) ||
                      (near(x0, 3.0) && near(y0, -4.0) && near(x1, -3.0) && near(y1, -4.0)));
        drawing.entities[i].selected = bottom ? 1 : 0;
    }
    submit_text(&shell, &view, &tune, &drawing, "trim");
    expect(strcmp(shell.status, "Select object to trim:") == 0, "one exploded side is the cutting edge");
    submit_text(&shell, &view, &tune, &drawing, "0,-5");
    expect(strcmp(shell.status, "Select object to trim:") == 0 && drawing.entities[0].kind == UCAD_ENT_ARC &&
               count_kind(&drawing, UCAD_ENT_LINE) == 4,
           "the second click removes the circle section beside that side");
    submit_text(&shell, &view, &tune, &drawing, "");
    expect(strcmp(shell.status, "Trim") == 0 && ucad_selection_model_count(&drawing) == 0, "enter ends the circle trim");

    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    expect(ucad_drawing_add_circle(&drawing, 0.0, 0.0, 10.0), "outer circle");
    expect(ucad_drawing_add_circle(&drawing, 8.0, 0.0, 4.0), "inner circle");
    expect(ucad_entity_trim(&drawing, 1, 12.0, 0.0, 1) == 1 && drawing.entities[1].kind == UCAD_ENT_ARC &&
               near(drawing.entities[1].u0, 4.0),
           "trimming the inner circle leaves the arc inside the outer circle");
    {
        double start = drawing.entities[1].u1;
        double end = drawing.entities[1].u2;
        double ccw = end - start;
        double kept = 180.0 - start;
        double removed = 0.0 - start;
        if (ccw <= 0.0) {
            ccw += 360.0;
        }
        if (kept < 0.0) {
            kept += 360.0;
        }
        if (removed < 0.0) {
            removed += 360.0;
        }
        expect(kept <= ccw + 1.0e-4 && removed > ccw + 1.0e-4, "the inner arc keeps the side inside the outer circle");
    }
    expect(ucad_entity_trim(&drawing, 0, 10.0, 0.0, 0) == 0 && drawing.entities[0].kind == UCAD_ENT_CIRCLE,
           "an unselected arc does not cut the outer circle");
    drawing.entities[1].selected = 1;
    expect(ucad_entity_trim(&drawing, 0, 10.0, 0.0, 0) == 1 && drawing.entities[0].kind == UCAD_ENT_ARC &&
               near(drawing.entities[0].u0, 10.0) && drawing.entities[1].kind == UCAD_ENT_ARC &&
               drawing.entities[1].selected,
           "the inner arc removes the outer section under the pick");
    {
        double start = drawing.entities[0].u1;
        double end = drawing.entities[0].u2;
        double ccw = end - start;
        double kept = 180.0 - start;
        double removed = 0.0 - start;
        if (ccw <= 0.0) {
            ccw += 360.0;
        }
        if (kept < 0.0) {
            kept += 360.0;
        }
        if (removed < 0.0) {
            removed += 360.0;
        }
        expect(kept <= ccw + 1.0e-4 && removed > ccw + 1.0e-4, "the outer arc keeps the far side");
    }

    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    expect(ucad_drawing_add_circle(&drawing, 0.0, 0.0, 10.0), "outer circle for partial arcs");
    {
        UcadEntity *miss = add_kind(&drawing, UCAD_ENT_ARC);
        expect(miss != NULL, "arc that misses the outer circle");
        if (miss) {
            miss->x = 8.0;
            miss->y = 0.0;
            miss->u0 = 4.0;
            miss->u1 = 100.0;
            miss->u2 = 140.0;
            miss->selected = 1;
        }
    }
    expect(ucad_entity_trim(&drawing, 0, 10.0, 0.0, 0) == 0 && drawing.entities[0].kind == UCAD_ENT_CIRCLE,
           "an arc that misses the outer circle leaves it whole");
    drawing.entities[1].u1 = 0.0;
    drawing.entities[1].u2 = 180.0;
    expect(ucad_entity_trim(&drawing, 0, 10.0, 0.0, 0) == 0 && drawing.entities[0].kind == UCAD_ENT_CIRCLE,
           "one partial circle meets the outer circle once and does not cut it");
    {
        UcadEntity *lower = add_kind(&drawing, UCAD_ENT_ARC);
        expect(lower != NULL, "lower partial circle");
        if (lower) {
            lower->x = 8.0;
            lower->y = 0.0;
            lower->u0 = 4.0;
            lower->u1 = 180.0;
            lower->u2 = 360.0;
            lower->selected = 1;
        }
    }
    expect(ucad_entity_trim(&drawing, 0, 10.0, 0.0, 0) == 1 && drawing.entities[0].kind == UCAD_ENT_ARC,
           "two partial circles cut the outer section between them");

    ucad_shell_init(&shell);
    shell.osnap_on = 0;
    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    expect(ucad_drawing_add_circle(&drawing, 0.0, 0.0, 10.0), "shell outer circle");
    expect(ucad_drawing_add_circle(&drawing, 8.0, 0.0, 4.0), "shell inner circle");
    expect(ucad_entity_trim(&drawing, 1, 12.0, 0.0, 1) == 1 && drawing.entities[1].kind == UCAD_ENT_ARC,
           "the shell starts from the trimmed inner arc");
    ucad_selection_clear(&drawing);
    submit_text(&shell, &view, &tune, &drawing, "trim");
    expect(strcmp(shell.status, "Select objects or <select all>:") == 0, "trim asks for the partial circle");
    click_world(&shell, &drawing, &view, viewport, 4.0, 0.0, 0);
    expect(drawing.entities[1].selected && !drawing.entities[0].selected && shell.pick_phase == UCAD_PICK_TRIM_EDGES,
           "a click on the partial circle selects that cutting edge");
    submit_text(&shell, &view, &tune, &drawing, "");
    expect(strcmp(shell.status, "Select object to trim:") == 0, "enter uses the partial circle");
    click_world(&shell, &drawing, &view, viewport, 10.0, 0.0, 0);
    expect(strcmp(shell.status, "Select object to trim:") == 0 && drawing.entities[0].kind == UCAD_ENT_ARC &&
               drawing.entities[1].kind == UCAD_ENT_ARC,
           "the next click removes that section of the outer circle");
    submit_text(&shell, &view, &tune, &drawing, "");
    expect(strcmp(shell.status, "Trim") == 0 && ucad_selection_model_count(&drawing) == 0,
           "enter ends the trim after the arc cut");

    view.pixels_per_unit = 1.0;
    ucad_shell_init(&shell);
    shell.osnap_on = 0;
    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    expect(ucad_drawing_add_circle(&drawing, 0.0, 0.0, 10.0), "wide-aperture outer circle");
    expect(ucad_drawing_add_circle(&drawing, 8.0, 0.0, 4.0), "wide-aperture inner circle");
    expect(ucad_entity_trim(&drawing, 1, 12.0, 0.0, 1) == 1 && drawing.entities[1].kind == UCAD_ENT_ARC,
           "the wide aperture starts from the inner arc");
    drawing.entities[1].selected = 1;
    expect(ucad_entity_at(&drawing, 10.0, 0.0, 5.0) == 1, "a wide aperture still reports the later arc");
    expect(ucad_trim_target_at(&drawing, 10.0, 0.0, 5.0) == 0, "trim keeps the outer circle under that click");
    submit_text(&shell, &view, &tune, &drawing, "trim");
    expect(strcmp(shell.status, "Select object to trim:") == 0, "the selected arc is the cutting edge");
    click_world(&shell, &drawing, &view, viewport, 10.0, 0.0, 0);
    expect(strcmp(shell.status, "Select object to trim:") == 0 && drawing.entities[0].kind == UCAD_ENT_ARC,
           "the outer circle is trimmed when the partial circle is also inside the aperture");
    view.pixels_per_unit = 10.0;

    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    {
        UcadEntity *arc = add_kind(&drawing, UCAD_ENT_ARC);
        expect(arc != NULL, "arc trim target");
        if (arc) {
            arc->u0 = 5.0;
            arc->u1 = 0.0;
            arc->u2 = 180.0;
            arc->color = 4;
        }
    }
    expect(ucad_drawing_add_line(&drawing, 0.0, -1.0, 0.0, 6.0), "arc trim edge");
    drawing.entities[1].selected = 1;
    expect(ucad_entity_trim(&drawing, 0, 3.5355339059327378, 3.5355339059327378, 0) == 1 &&
               drawing.entities[0].kind == UCAD_ENT_ARC && drawing.entities[0].color == 4 &&
               count_kind(&drawing, UCAD_ENT_ARC) == 1 &&
               sweep_holds(drawing.entities[0].u1, drawing.entities[0].u2, 135.0) &&
               !sweep_holds(drawing.entities[0].u1, drawing.entities[0].u2, 45.0),
           "one cutting edge shortens the arc");

    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    {
        UcadEntity *arc = add_kind(&drawing, UCAD_ENT_ARC);
        expect(arc != NULL, "split arc target");
        if (arc) {
            arc->u0 = 5.0;
            arc->u1 = 0.0;
            arc->u2 = 180.0;
            arc->color = 6;
        }
    }
    expect(ucad_drawing_add_line(&drawing, -2.5, -1.0, -2.5, 6.0), "left arc edge");
    expect(ucad_drawing_add_line(&drawing, 2.5, -1.0, 2.5, 6.0), "right arc edge");
    drawing.entities[1].selected = 1;
    drawing.entities[2].selected = 1;
    expect(ucad_entity_trim(&drawing, 0, 0.0, 5.0, 0) == 1 && count_kind(&drawing, UCAD_ENT_ARC) == 2,
           "a pick between two edges splits the arc");
    {
        int right = 0;
        int left = 0;
        int top = 0;
        for (int i = 0; i < drawing.ent_count; i++) {
            const UcadEntity *entity = &drawing.entities[i];
            if (entity->kind != UCAD_ENT_ARC) {
                continue;
            }
            expect(entity->color == 6 && entity->selected == 0 && near(entity->u0, 5.0),
                   "each piece keeps the arc");
            if (sweep_holds(entity->u1, entity->u2, 30.0)) {
                right = 1;
            }
            if (sweep_holds(entity->u1, entity->u2, 150.0)) {
                left = 1;
            }
            if (sweep_holds(entity->u1, entity->u2, 90.0)) {
                top = 1;
            }
        }
        expect(right && left && !top, "the top of the arc is the removed piece");
    }

    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    {
        UcadEntity *arc = add_kind(&drawing, UCAD_ENT_ARC);
        expect(arc != NULL, "mirrored arc trim target");
        if (arc) {
            arc->u0 = 5.0;
            arc->u1 = 0.0;
            arc->u2 = 180.0;
            arc->nz = -1.0;
        }
    }
    expect(ucad_drawing_add_line(&drawing, 0.0, -1.0, 0.0, 6.0), "mirrored arc edge");
    drawing.entities[1].selected = 1;
    expect(ucad_entity_trim(&drawing, 0, -3.5355339059327378, 3.5355339059327378, 0) == 1 &&
               drawing.entities[0].kind == UCAD_ENT_ARC && drawing.entities[0].nz == -1.0 &&
               near(drawing.entities[0].u0, 5.0),
           "a mirrored arc shortens");
    {
        double cx = 0.0;
        double cy = 0.0;
        double radius = 0.0;
        double a0 = 0.0;
        double a1 = 0.0;
        expect(ucad_arc_world(&drawing.entities[0], &cx, &cy, &radius, &a0, &a1), "mirrored arc world sweep");
        double mid = (a0 + a1) * 0.5;
        expect(cx + radius * cos(mid) > 1.0 && cy + radius * sin(mid) > 1.0,
               "the mirrored pick removes the left side");
    }

    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    expect(ucad_drawing_add_rect(&drawing, 0.0, 0.0, 10.0, 4.0), "bulged trim rectangle");
    drawing.verts[drawing.entities[0].vert0].bulge = 0.5;
    expect(ucad_drawing_add_line(&drawing, 6.0, -1.0, 6.0, 5.0), "bulged trim edge");
    expect(ucad_entity_trim(&drawing, 0, 8.0, 0.0, 1) == 2 && drawing.entities[0].kind == UCAD_ENT_POLY &&
               drawing.entities[0].nvert == 4 && drawing.verts[drawing.entities[0].vert0].bulge == 0.5,
           "a bulged polyline cannot be trimmed");
    drawing.verts[drawing.entities[0].vert0].bulge = 0.0;
    drawing.entities[0].flags |= UCAD_POLY_SPLINE;
    expect(ucad_entity_trim(&drawing, 0, 8.0, 0.0, 1) == 2 && drawing.entities[0].nvert == 4,
           "a spline polyline cannot be trimmed");

    ucad_shell_init(&shell);
    shell.osnap_on = 0;
    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    submit_text(&shell, &view, &tune, NULL, "trim");
    expect(strcmp(shell.status, "No drawing") == 0, "trim with a null drawing");
    expect(ucad_drawing_add_line(&drawing, 0.0, 0.0, 10.0, 0.0), "prompt trim line");
    expect(ucad_drawing_add_line(&drawing, 4.0, -1.0, 4.0, 1.0), "prompt trim edge");
    submit_text(&shell, &view, &tune, &drawing, "trim");
    expect(strcmp(shell.status, "Select objects or <select all>:") == 0 && shell.pick_phase == UCAD_PICK_TRIM_EDGES &&
               shell.trim_all == 0,
           "trim asks for cutting edges");
    submit_text(&shell, &view, &tune, &drawing, "4,-0.5");
    expect(drawing.entities[1].selected && !drawing.entities[0].selected && shell.pick_phase == UCAD_PICK_TRIM_EDGES,
           "a typed point selects a cutting edge");
    submit_text(&shell, &view, &tune, &drawing, "");
    expect(strcmp(shell.status, "Select object to trim:") == 0 && shell.pick_phase == UCAD_PICK_TRIM_OBJECT &&
               shell.trim_all == 0 && drawing.entities[1].selected,
           "enter uses the selected cutting edges");
    submit_text(&shell, &view, &tune, &drawing, "50,50");
    expect(strcmp(shell.status, "No object.") == 0 && shell.pick_phase == UCAD_PICK_TRIM_OBJECT &&
               has_line(&drawing, 0.0, 0.0, 10.0, 0.0),
           "a miss stays in trim");
    submit_text(&shell, &view, &tune, &drawing, "2,0");
    expect(strcmp(shell.status, "Select object to trim:") == 0 && has_line(&drawing, 4.0, 0.0, 10.0, 0.0) &&
               drawing.entities[1].selected && shell.trim_done == 1,
           "the typed point removes the near side and stays in the command");
    ucad_shell_key(&shell, UCAD_KEY_ESCAPE, 1);
    expect(strcmp(shell.status, "*Cancel*") == 0 && shell.pick_phase == UCAD_PICK_NONE &&
               has_line(&drawing, 4.0, 0.0, 10.0, 0.0) && drawing.entities[1].selected && shell.trim_done == 0,
           "escape keeps the trim and the cutting edge");

    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    expect(ucad_drawing_add_line(&drawing, 0.0, 0.0, 10.0, 0.0), "select all target");
    expect(ucad_drawing_add_line(&drawing, 3.0, -1.0, 3.0, 1.0), "select all left edge");
    expect(ucad_drawing_add_line(&drawing, 7.0, -1.0, 7.0, 1.0), "select all right edge");
    submit_text(&shell, &view, &tune, &drawing, "tr");
    expect(shell.pick_phase == UCAD_PICK_TRIM_EDGES, "tr starts trim");
    submit_text(&shell, &view, &tune, &drawing, "");
    expect(shell.trim_all == 1 && strcmp(shell.status, "Select object to trim:") == 0, "enter with nothing selects all");
    submit_text(&shell, &view, &tune, &drawing, "5,0");
    expect(has_line(&drawing, 0.0, 0.0, 3.0, 0.0) && has_line(&drawing, 7.0, 0.0, 10.0, 0.0) &&
               shell.pick_phase == UCAD_PICK_TRIM_OBJECT,
           "select all uses both cutting edges");
    submit_text(&shell, &view, &tune, &drawing, "");
    expect(strcmp(shell.status, "Trim") == 0 && shell.pick_phase == UCAD_PICK_NONE && ucad_selection_count(&drawing) == 0,
           "enter after a trim reports Trim and clears the selection");

    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    expect(ucad_drawing_add_line(&drawing, 0.0, 0.0, 10.0, 0.0), "one edge target");
    expect(ucad_drawing_add_line(&drawing, 3.0, -1.0, 3.0, 1.0), "chosen edge");
    expect(ucad_drawing_add_line(&drawing, 7.0, -1.0, 7.0, 1.0), "ignored edge");
    submit_text(&shell, &view, &tune, &drawing, "trim");
    submit_text(&shell, &view, &tune, &drawing, "3,-0.5");
    submit_text(&shell, &view, &tune, &drawing, "");
    submit_text(&shell, &view, &tune, &drawing, "5,0");
    expect(has_line(&drawing, 0.0, 0.0, 3.0, 0.0) && !has_line(&drawing, 7.0, 0.0, 10.0, 0.0) &&
               has_line(&drawing, 7.0, -1.0, 7.0, 1.0),
           "a middle pick uses only the selected cutting edge");
    submit_text(&shell, &view, &tune, &drawing, "");

    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    expect(ucad_drawing_add_line(&drawing, 0.0, 0.0, 10.0, 0.0), "parallel prompt target");
    expect(ucad_drawing_add_line(&drawing, 0.0, 1.0, 10.0, 1.0), "parallel prompt edge");
    drawing.modified = 0;
    submit_text(&shell, &view, &tune, &drawing, "trim");
    submit_text(&shell, &view, &tune, &drawing, "");
    submit_text(&shell, &view, &tune, &drawing, "5,0");
    expect(strcmp(shell.status, "Object does not intersect an edge.") == 0 && shell.pick_phase == UCAD_PICK_TRIM_OBJECT &&
               drawing.modified == 0 && has_line(&drawing, 0.0, 0.0, 10.0, 0.0),
           "no intersection stays in trim");
    submit_text(&shell, &view, &tune, &drawing, "");
    expect(strcmp(shell.status, "Ready") == 0 && shell.pick_phase == UCAD_PICK_NONE && drawing.modified == 0,
           "enter with no trim reports Ready");

    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    expect(ucad_drawing_add_line(&drawing, 4.0, -1.0, 4.0, 1.0), "noun cutter");
    drawing.entities[0].selected = 1;
    expect(ucad_drawing_add_line(&drawing, 0.0, 0.0, 10.0, 0.0), "noun target");
    submit_text(&shell, &view, &tune, &drawing, "trim");
    expect(strcmp(shell.status, "Select object to trim:") == 0 && shell.pick_phase == UCAD_PICK_TRIM_OBJECT &&
               shell.trim_all == 0,
           "a selected cutting edge skips the first prompt");
    submit_text(&shell, &view, &tune, &drawing, "8,0");
    expect(has_line(&drawing, 0.0, 0.0, 4.0, 0.0) && drawing.entities[0].selected, "the selected edge cuts the line");
    submit_text(&shell, &view, &tune, &drawing, "");

    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    expect(ucad_drawing_add_rect(&drawing, 0.0, 0.0, 10.0, 4.0), "prompt rectangle");
    drawing.verts[drawing.entities[0].vert0].bulge = 0.5;
    submit_text(&shell, &view, &tune, &drawing, "trim");
    submit_text(&shell, &view, &tune, &drawing, "");
    submit_text(&shell, &view, &tune, &drawing, "10,2");
    expect(strcmp(shell.status, "Cannot trim this object.") == 0 && shell.pick_phase == UCAD_PICK_TRIM_OBJECT &&
               drawing.entities[0].kind == UCAD_ENT_POLY && drawing.entities[0].nvert == 4,
           "a bulged polyline stays in the command");
    ucad_shell_key(&shell, UCAD_KEY_ESCAPE, 1);

    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    expect(ucad_drawing_add_line(&drawing, 6.0, -1.0, 6.0, 5.0), "click rectangle edge");
    expect(ucad_drawing_add_rect(&drawing, 0.0, 0.0, 10.0, 4.0), "click rectangle");
    submit_text(&shell, &view, &tune, &drawing, "trim");
    click_world(&shell, &drawing, &view, viewport, 6.0, 2.0, 0);
    expect(drawing.entities[0].selected && shell.pick_phase == UCAD_PICK_TRIM_EDGES, "a click selects the cutting edge");
    drag_world(&shell, &drawing, &view, viewport, 0.0, -1.0, 8.0, 1.0, 0);
    expect(shell.pick_phase == UCAD_PICK_TRIM_EDGES, "a drag during edge selection stays in trim");
    submit_text(&shell, &view, &tune, &drawing, "");
    drag_world(&shell, &drawing, &view, viewport, 1.0, -1.0, 9.0, 1.0, 0);
    expect(drawing.entities[1].kind == UCAD_ENT_POLY && drawing.entities[1].nvert == 4 &&
               shell.pick_phase == UCAD_PICK_TRIM_OBJECT,
           "a drag does not trim");
    click_world(&shell, &drawing, &view, viewport, 8.0, 0.0, 0);
    {
        double xs[] = {10.0, 10.0, 0.0, 0.0, 6.0};
        double ys[] = {0.0, 4.0, 4.0, 0.0, 0.0};
        expect(strcmp(shell.status, "Select object to trim:") == 0 && poly_chain(&drawing, xs, ys, 5, 0),
               "a click trims the rectangle edge under the cursor");
    }
    submit_text(&shell, &view, &tune, &drawing, "");

    ucad_shell_init(&shell);
    shell.osnap_on = 1;
    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    expect(ucad_drawing_add_line(&drawing, 5.1, -2.0, 5.1, 2.0), "snap cutter");
    expect(ucad_drawing_add_line(&drawing, 0.0, 0.0, 10.0, 0.0), "snap target");
    submit_text(&shell, &view, &tune, &drawing, "trim");
    submit_text(&shell, &view, &tune, &drawing, "");
    click_world(&shell, &drawing, &view, viewport, 5.4, 0.15, 0);
    expect(has_line(&drawing, 0.0, 0.0, 5.1, 0.0) && !has_line(&drawing, 5.1, 0.0, 10.0, 0.0),
           "the trim pick stays on the cursor side of the cutting edge");
    submit_text(&shell, &view, &tune, &drawing, "");

    ucad_shell_init(&shell);
    shell.osnap_on = 0;
    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    expect(ucad_drawing_add_line(&drawing, 0.0, 0.0, 8.0, 0.0), "line during trim");
    submit_text(&shell, &view, &tune, &drawing, "line");
    submit_text(&shell, &view, &tune, &drawing, "tr");
    expect(shell.draw_mode == UCAD_DRAW_LINE && strcmp(shell.status, "Point or option keyword required.") == 0 &&
               count_kind(&drawing, UCAD_ENT_LINE) == 1,
           "tr during line is not trim");
    ucad_shell_key(&shell, UCAD_KEY_ESCAPE, 1);

    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    expect(ucad_drawing_add_line(&drawing, 0.0, 0.0, 10.0, 0.0), "fillet trim line");
    expect(ucad_drawing_add_line(&drawing, 0.0, 0.0, 0.0, 10.0), "fillet trim mate");
    submit_text(&shell, &view, &tune, &drawing, "fillet");
    submit_text(&shell, &view, &tune, &drawing, "tr");
    expect(shell.pick_phase == UCAD_PICK_FILLET_FIRST &&
               strcmp(shell.status, "Select first object or [Undo/Polyline/Radius/Trim/Multiple]:") == 0 &&
               count_kind(&drawing, UCAD_ENT_LINE) == 2,
           "tr during fillet stays in fillet");
    submit_text(&shell, &view, &tune, &drawing, "t");
    expect(strcmp(shell.status, "Enter Trim mode option [Trim/No trim] <Trim>:") == 0, "t during fillet asks for trim mode");
    submit_text(&shell, &view, &tune, &drawing, "trim");
    expect(shell.fillet_trim == 1 && shell.pick_phase == UCAD_PICK_FILLET_FIRST, "trim during fillet sets trim mode");
    ucad_shell_key(&shell, UCAD_KEY_ESCAPE, 1);

    ucad_shell_init(&shell);
    shell.osnap_on = 0;
    ucad_shell_text(&shell, 't');
    {
        char ghost[80];
        ucad_shell_completion(&shell, &view, &tune, 2.0f, NULL, ghost, sizeof ghost);
        expect(strcmp(ghost, "rackpad <pan>: ") == 0, "t completes to trackpad");
    }
    ucad_shell_key(&shell, UCAD_KEY_ESCAPE, 1);
    ucad_shell_text(&shell, 't');
    ucad_shell_text(&shell, 'r');
    ucad_shell_text(&shell, 'a');
    {
        char ghost[80];
        ucad_shell_completion(&shell, &view, &tune, 2.0f, NULL, ghost, sizeof ghost);
        expect(strcmp(ghost, "ckpad <pan>: ") == 0, "tra completes to trackpad");
    }
    ucad_shell_key(&shell, UCAD_KEY_ESCAPE, 1);
    ucad_shell_text(&shell, 't');
    ucad_shell_text(&shell, 'r');
    {
        char ghost[80];
        ucad_shell_completion(&shell, &view, &tune, 2.0f, NULL, ghost, sizeof ghost);
        expect(strcmp(ghost, "im") == 0, "tr completes to trim");
    }
    ucad_shell_key(&shell, UCAD_KEY_ESCAPE, 1);
    ucad_shell_text(&shell, 't');
    ucad_shell_text(&shell, 'r');
    ucad_shell_text(&shell, 'i');
    {
        char ghost[80];
        ucad_shell_completion(&shell, &view, &tune, 2.0f, NULL, ghost, sizeof ghost);
        expect(strcmp(ghost, "m") == 0, "tri completes to trim");
    }
    ucad_shell_key(&shell, UCAD_KEY_ESCAPE, 1);

    snprintf(shell.command, sizeof shell.command, "help");
    shell.command_len = (int)strlen(shell.command);
    shell.caret = shell.command_len;
    shell.command_open = 1;
    ucad_shell_submit(&shell, &view, &tune, 2.0f, NULL, 800.0f, 600.0f);
    expect(strstr(shell.status, "trim") == NULL && strlen(shell.status) + 1 < sizeof shell.status,
           "help does not list trim");

    ucad_drawing_free(&drawing);
}

static void test_circle_select(void)
{
    UcadTuning tune;
    ucad_tuning_default(&tune);
    tune.smooth_tau_sec = 0.0;
    UcadView view;
    ucad_view_init(&view, 10.0);
    UcadViewport viewport = {0.0f, 0.0f, 200.0f, 100.0f};
    UcadShell shell;
    ucad_shell_init(&shell);
    shell.osnap_on = 0;
    UcadDrawing drawing;
    ucad_drawing_init(&drawing);

    expect(ucad_drawing_add_circle(&drawing, 5.0, 0.0, 2.0), "select circle");
    drawing.entities[0].color = 5;
    {
        double cx = 0.0;
        double cy = 0.0;
        double radius = 0.0;
        expect(ucad_circle_world(&drawing.entities[0], &cx, &cy, &radius) && near(cx, 5.0) && near(cy, 0.0) &&
                   near(radius, 2.0),
               "a circle reports its world center and radius");
    }
    expect(ucad_entity_at(&drawing, 7.0, 0.0, 0.0) == 0, "a point on the stroke hits at pad 0");
    expect(ucad_entity_at(&drawing, 7.05, 0.0, 0.0) < 0, "a point off the stroke misses at pad 0");
    expect(ucad_entity_at(&drawing, 7.05, 0.0, 0.1) == 0, "the same point hits inside the pad");
    expect(ucad_entity_at(&drawing, 5.0, 0.0, 1.0) < 0, "the center misses when it is farther than the pad");
    click_world(&shell, &drawing, &view, viewport, 7.0, 0.0, 0);
    expect(drawing.entities[0].selected && drawing.entities[0].color == 5 && drawing.entities[0].truecolor == -1 &&
               ucad_selection_model_count(&drawing) == 1 && ucad_selection_count(&drawing) == 0,
           "a click on the stroke selects the circle and leaves its color");
    click_world(&shell, &drawing, &view, viewport, 7.0, 0.0, 1);
    expect(!drawing.entities[0].selected, "shift-click removes the circle");
    click_world(&shell, &drawing, &view, viewport, 7.0, 0.0, 1);
    expect(drawing.entities[0].selected, "shift-click adds the circle back");
    click_world(&shell, &drawing, &view, viewport, 0.0, 20.0, 1);
    expect(drawing.entities[0].selected, "shift-click on empty paper keeps the circle");
    click_world(&shell, &drawing, &view, viewport, 5.0, 0.0, 0);
    expect(ucad_selection_model_count(&drawing) == 0, "a click in the interior clears the selection");

    drag_world(&shell, &drawing, &view, viewport, 2.5, -2.5, 7.5, 2.5, 0);
    expect(drawing.entities[0].selected, "a window keeps a circle wholly inside it");
    ucad_selection_clear(&drawing);
    drag_world(&shell, &drawing, &view, viewport, 4.0, -2.5, 7.5, 2.5, 0);
    expect(!drawing.entities[0].selected, "a window misses a circle that sticks out of the box");
    drag_world(&shell, &drawing, &view, viewport, 7.5, 2.5, 4.0, -2.5, 0);
    expect(drawing.entities[0].selected, "a crossing box selects a circle whose stroke meets it");
    ucad_selection_clear(&drawing);
    drag_world(&shell, &drawing, &view, viewport, 6.0, -1.0, 8.0, 1.0, 0);
    expect(!drawing.entities[0].selected, "a window misses a circle that is only touched");
    drag_world(&shell, &drawing, &view, viewport, 8.0, -1.0, 6.0, 1.0, 0);
    expect(drawing.entities[0].selected, "a right-to-left drag selects the touched circle");
    ucad_selection_clear(&drawing);
    drag_world(&shell, &drawing, &view, viewport, 4.0, -1.0, 6.0, 1.0, 0);
    drag_world(&shell, &drawing, &view, viewport, 6.0, 1.0, 4.0, -1.0, 0);
    expect(!drawing.entities[0].selected, "a box inside the circle selects nothing");
    drag_world(&shell, &drawing, &view, viewport, 2.5, -2.5, 7.5, 2.5, 0);
    drag_world(&shell, &drawing, &view, viewport, 2.5, -2.5, 7.5, 2.5, 1);
    expect(!drawing.entities[0].selected, "shift and a window remove the circle");

    drawing.entities[0].block_owned = 1;
    ucad_selection_clear(&drawing);
    click_world(&shell, &drawing, &view, viewport, 7.0, 0.0, 0);
    expect(!drawing.entities[0].selected, "a block-owned circle is not selected");
    drawing.entities[0].block_owned = 0;
    ucad_layer_set_off(&drawing, 0, 1);
    click_world(&shell, &drawing, &view, viewport, 7.0, 0.0, 0);
    expect(!drawing.entities[0].selected, "a circle on a hidden layer is not selected");
    ucad_layer_set_off(&drawing, 0, 0);

    click_world(&shell, &drawing, &view, viewport, 7.0, 0.0, 0);
    drawing.entities[0].truecolor = 0xFFFFFF;
    {
        UcadLayout layout;
        UcadFrame frame;
        UcadJobs *jobs = ucad_jobs_create(0);
        float sx = 0.0f;
        float sy = 0.0f;
        float gx = 0.0f;
        float gy = 0.0f;
        double pixels = 2.0 * (2.0 * 3.141592653589793) * view.pixels_per_unit;
        int steps = (int)ceil(pixels / 8.0);
        double ang = 2.0 * 3.141592653589793 / (double)steps;
        double mx = 5.0 + 2.0 * (1.0 + cos(ang)) * 0.5;
        double my = 2.0 * sin(ang) * 0.5;
        ucad_layout_build(&layout, 800.0f, 600.0f, 1.0f, 0, 0.0f);
        memset(&frame, 0, sizeof frame);
        expect(jobs != NULL, "circle highlight job pool");
        if (jobs) {
            ucad_scene_build(&frame, jobs, &view, &layout, &shell, &tune, 0.0, 0.0, 0, 60.0, "test", &drawing);
            screen_point(&view, layout.viewport, mx, my, &sx, &sy);
            screen_point(&view, layout.viewport, 5.0, 0.0, &gx, &gy);
            int white = 0;
            for (int i = 0; i < frame.line_count; i++) {
                const UcadLine *line = &frame.lines[i];
                float mid_x = (line->x0 + line->x1) * 0.5f;
                float mid_y = (line->y0 + line->y1) * 0.5f;
                if (same_rgb(line->color, 0xFFFFFF) && fabsf(mid_x - sx) < 2.0f && fabsf(mid_y - sy) < 2.0f) {
                    white = 1;
                }
            }
            expect(accent_through(&frame, sx, sy) && !white && accent_grip_at(&frame, gx, gy),
                   "a selected circle is drawn in accent blue with a center grip");
            screen_point(&view, layout.viewport, 7.0, 0.0, &gx, &gy);
            expect(accent_grip_at(&frame, gx, gy) && drawing.entities[0].color == 5 &&
                       drawing.entities[0].truecolor == 0xFFFFFF,
                   "a quadrant grip sits on the stroke and the stored color stays");
            ucad_frame_free(&frame);
            ucad_jobs_destroy(jobs);
        }
    }
    ucad_shell_escape(&shell, &drawing);
    expect(!drawing.entities[0].selected && strcmp(shell.status, "*Cancel*") == 0, "escape clears a selected circle");

    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    expect(ucad_drawing_add_circle(&drawing, 5.0, 3.0, 0.4), "tiny circle");
    click_world(&shell, &drawing, &view, viewport, 5.0, 3.0, 0);
    expect(drawing.entities[0].selected, "a click on a tiny circle hits from the center");

    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    {
        UcadEntity *flat = add_kind(&drawing, UCAD_ENT_CIRCLE);
        expect(flat != NULL, "degenerate circle");
        if (flat) {
            flat->u0 = 0.0;
            flat->x = 5.0;
            click_world(&shell, &drawing, &view, viewport, 5.0, 0.0, 0);
            drag_world(&shell, &drawing, &view, viewport, 4.0, -1.0, 6.0, 1.0, 0);
            expect(!flat->selected, "a circle with no radius is not selected");
        }
    }

    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    expect(ucad_drawing_add_circle(&drawing, 5.0, 0.0, 2.0), "mirrored circle");
    drawing.entities[0].nz = -1.0;
    {
        double cx = 0.0;
        double cy = 0.0;
        double radius = 0.0;
        expect(ucad_circle_world(&drawing.entities[0], &cx, &cy, &radius) && near(cx, -5.0) && near(cy, 0.0) &&
                   near(radius, 2.0),
               "a mirrored circle keeps its radius in world space");
    }
    click_world(&shell, &drawing, &view, viewport, -7.0, 0.0, 0);
    expect(drawing.entities[0].selected, "a click on the mirrored stroke selects the circle");
    ucad_selection_clear(&drawing);
    click_world(&shell, &drawing, &view, viewport, -5.0, 0.0, 0);
    expect(!drawing.entities[0].selected, "the mirrored center stays empty");

    ucad_shell_init(&shell);
    shell.osnap_on = 0;
    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    expect(ucad_drawing_add_circle(&drawing, 5.0, 0.0, 2.0), "erase circle by click");
    submit_text(&shell, &view, &tune, &drawing, "erase");
    click_world(&shell, &drawing, &view, viewport, 7.0, 0.0, 0);
    expect(drawing.entities[0].selected && shell.pick_phase == UCAD_PICK_ERASE, "erase accepts a click on the stroke");
    submit_text(&shell, &view, &tune, &drawing, "");
    expect(strcmp(shell.status, "Erase") == 0 && drawing.entities[0].kind == UCAD_ENT_NONE, "enter erases the circle");

    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    expect(ucad_drawing_add_circle(&drawing, 5.0, 0.0, 2.0), "move circle by click");
    click_world(&shell, &drawing, &view, viewport, 7.0, 0.0, 0);
    submit_text(&shell, &view, &tune, &drawing, "move 0,0 3,0");
    expect(strcmp(shell.status, "Move") == 0 && near(drawing.entities[0].x, 8.0) && near(drawing.entities[0].y, 0.0) &&
               near(drawing.entities[0].u0, 2.0) && drawing.entities[0].selected,
           "move shifts a circle selected on its stroke");

    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    expect(ucad_drawing_add_line(&drawing, 0.0, 0.0, 10.0, 0.0), "trim target under a circle");
    expect(ucad_drawing_add_circle(&drawing, 5.0, 0.0, 2.0), "trim cutter circle");
    click_world(&shell, &drawing, &view, viewport, 5.0, 2.0, 0);
    expect(drawing.entities[1].selected && !drawing.entities[0].selected, "the stroke pick selects the circle");
    submit_text(&shell, &view, &tune, &drawing, "trim");
    expect(strcmp(shell.status, "Select object to trim:") == 0 && shell.pick_phase == UCAD_PICK_TRIM_OBJECT,
           "a selected circle is a cutting edge");
    click_world(&shell, &drawing, &view, viewport, 5.0, 0.0, 0);
    expect(has_line(&drawing, 0.0, 0.0, 3.0, 0.0) && has_line(&drawing, 7.0, 0.0, 10.0, 0.0) &&
               count_kind(&drawing, UCAD_ENT_CIRCLE) == 1,
           "the circle cuts the line under the pick");
    submit_text(&shell, &view, &tune, &drawing, "");
    expect(strcmp(shell.status, "Trim") == 0 && ucad_selection_model_count(&drawing) == 0, "enter ends the trim");

    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    expect(ucad_drawing_add_circle(&drawing, 5.0, 0.0, 2.0), "explode circle");
    click_world(&shell, &drawing, &view, viewport, 7.0, 0.0, 0);
    submit_text(&shell, &view, &tune, &drawing, "explode");
    expect(strcmp(shell.status, "Cannot explode.") == 0 && drawing.entities[0].kind == UCAD_ENT_CIRCLE &&
               drawing.entities[0].selected,
           "a circle stays when explode has no polyline");

    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    expect(ucad_drawing_add_circle(&drawing, 5.0, 0.0, 2.0), "fillet circle");
    submit_text(&shell, &view, &tune, &drawing, "fillet");
    click_world(&shell, &drawing, &view, viewport, 7.0, 0.0, 0);
    expect(strcmp(shell.status, "Cannot fillet these objects.") == 0 && drawing.entities[0].kind == UCAD_ENT_CIRCLE &&
               near(drawing.entities[0].u0, 2.0),
           "a circle pick ends fillet");

    ucad_shell_drop_fillet(&shell);
    ucad_shell_init(&shell);
    shell.osnap_on = 0;
    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    {
        UcadEntity *arc = add_kind(&drawing, UCAD_ENT_ARC);
        expect(arc != NULL, "select arc");
        if (arc) {
            arc->x = 5.0;
            arc->y = 0.0;
            arc->u0 = 2.0;
            arc->u1 = 0.0;
            arc->u2 = 180.0;
            arc->color = 5;
        }
    }
    expect(ucad_circle_world(&drawing.entities[0], NULL, NULL, NULL) == 0, "an arc is not a circle");
    {
        double cx = 0.0;
        double cy = 0.0;
        double radius = 0.0;
        double a0 = 0.0;
        double a1 = 0.0;
        expect(ucad_arc_world(&drawing.entities[0], &cx, &cy, &radius, &a0, &a1) && near(cx, 5.0) && near(cy, 0.0) &&
                   near(radius, 2.0) && near(a0, 0.0) && near(a1, 3.141592653589793),
               "an arc reports its world center, radius, and sweep");
    }
    expect(ucad_entity_at(&drawing, 5.0, 2.0, 0.0) == 0, "a point on the arc hits at pad 0");
    expect(ucad_entity_at(&drawing, 7.0, 0.0, 0.0) == 0, "an arc endpoint hits at pad 0");
    expect(ucad_entity_at(&drawing, 5.0, -2.0, 0.0) < 0, "the rest of the circle misses");
    expect(ucad_entity_at(&drawing, 5.0, 0.0, 1.0) < 0, "the arc center misses when it is farther than the pad");
    click_world(&shell, &drawing, &view, viewport, 5.0, 2.0, 0);
    expect(drawing.entities[0].selected && drawing.entities[0].color == 5 &&
               ucad_selection_model_count(&drawing) == 1 && ucad_selection_count(&drawing) == 0,
           "a click on the sweep selects the arc and leaves its color");
    click_world(&shell, &drawing, &view, viewport, 5.0, 2.0, 1);
    expect(!drawing.entities[0].selected, "shift-click removes the arc");
    click_world(&shell, &drawing, &view, viewport, 5.0, 2.0, 0);
    click_world(&shell, &drawing, &view, viewport, 5.0, 0.0, 0);
    expect(ucad_selection_model_count(&drawing) == 0, "a click in the interior clears the arc");

    drag_world(&shell, &drawing, &view, viewport, 2.5, -0.5, 7.5, 2.5, 0);
    expect(drawing.entities[0].selected, "a window keeps an arc wholly inside it");
    ucad_selection_clear(&drawing);
    drag_world(&shell, &drawing, &view, viewport, 2.5, 0.5, 7.5, 2.5, 0);
    expect(!drawing.entities[0].selected, "a window misses an arc whose ends stick out");
    drag_world(&shell, &drawing, &view, viewport, 6.0, 2.5, 4.0, 1.5, 0);
    expect(drawing.entities[0].selected, "a crossing box selects an arc whose sweep meets it");
    ucad_selection_clear(&drawing);
    drag_world(&shell, &drawing, &view, viewport, 4.0, -2.5, 6.0, -1.5, 0);
    drag_world(&shell, &drawing, &view, viewport, 6.0, -1.5, 4.0, -2.5, 0);
    expect(!drawing.entities[0].selected, "a box on the open side of an arc selects nothing");

    drawing.entities[0].block_owned = 1;
    click_world(&shell, &drawing, &view, viewport, 5.0, 2.0, 0);
    expect(!drawing.entities[0].selected, "a block-owned arc is not selected");
    drawing.entities[0].block_owned = 0;
    ucad_layer_set_off(&drawing, 0, 1);
    click_world(&shell, &drawing, &view, viewport, 5.0, 2.0, 0);
    expect(!drawing.entities[0].selected, "an arc on a hidden layer is not selected");
    ucad_layer_set_off(&drawing, 0, 0);

    click_world(&shell, &drawing, &view, viewport, 5.0, 2.0, 0);
    drawing.entities[0].truecolor = 0xFFFFFF;
    {
        UcadLayout layout;
        UcadFrame frame;
        UcadJobs *jobs = ucad_jobs_create(0);
        float sx = 0.0f;
        float sy = 0.0f;
        float gx = 0.0f;
        float gy = 0.0f;
        double pixels = 2.0 * 3.141592653589793 * view.pixels_per_unit;
        int steps = (int)ceil(pixels / 8.0);
        double ang = 3.141592653589793 / (double)steps;
        double mx = (7.0 + 5.0 + 2.0 * cos(ang)) * 0.5;
        double my = (2.0 * sin(ang)) * 0.5;
        ucad_layout_build(&layout, 800.0f, 600.0f, 1.0f, 0, 0.0f);
        memset(&frame, 0, sizeof frame);
        expect(jobs != NULL, "arc highlight job pool");
        if (jobs) {
            ucad_scene_build(&frame, jobs, &view, &layout, &shell, &tune, 0.0, 0.0, 0, 60.0, "test", &drawing);
            screen_point(&view, layout.viewport, mx, my, &sx, &sy);
            screen_point(&view, layout.viewport, 5.0, 0.0, &gx, &gy);
            int white = 0;
            for (int i = 0; i < frame.line_count; i++) {
                const UcadLine *line = &frame.lines[i];
                float mid_x = (line->x0 + line->x1) * 0.5f;
                float mid_y = (line->y0 + line->y1) * 0.5f;
                if (same_rgb(line->color, 0xFFFFFF) && fabsf(mid_x - sx) < 2.0f && fabsf(mid_y - sy) < 2.0f) {
                    white = 1;
                }
            }
            expect(accent_through(&frame, sx, sy) && !white && accent_grip_at(&frame, gx, gy),
                   "a selected arc is drawn in accent blue with a center grip");
            screen_point(&view, layout.viewport, 7.0, 0.0, &gx, &gy);
            expect(accent_grip_at(&frame, gx, gy), "a grip sits on the arc start");
            screen_point(&view, layout.viewport, 5.0, 2.0, &gx, &gy);
            expect(accent_grip_at(&frame, gx, gy), "a grip sits on the arc midpoint");
            screen_point(&view, layout.viewport, 5.0, -2.0, &sx, &sy);
            expect(!accent_through(&frame, sx, sy) && drawing.entities[0].color == 5 &&
                       drawing.entities[0].truecolor == 0xFFFFFF,
                   "the open side stays empty and the stored color stays");
            ucad_frame_free(&frame);
            ucad_jobs_destroy(jobs);
        }
    }
    ucad_shell_escape(&shell, &drawing);
    expect(!drawing.entities[0].selected && strcmp(shell.status, "*Cancel*") == 0, "escape clears a selected arc");

    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    {
        UcadEntity *arc = add_kind(&drawing, UCAD_ENT_ARC);
        expect(arc != NULL, "mirrored arc");
        if (arc) {
            arc->x = 5.0;
            arc->u0 = 2.0;
            arc->u1 = 0.0;
            arc->u2 = 180.0;
            arc->nz = -1.0;
        }
    }
    click_world(&shell, &drawing, &view, viewport, -5.0, 2.0, 0);
    expect(drawing.entities[0].selected, "a click on the mirrored sweep selects the arc");
    ucad_selection_clear(&drawing);
    click_world(&shell, &drawing, &view, viewport, -5.0, -2.0, 0);
    expect(!drawing.entities[0].selected, "the mirrored gap stays empty");

    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    {
        UcadEntity *flat = add_kind(&drawing, UCAD_ENT_ARC);
        expect(flat != NULL, "degenerate arc");
        if (flat) {
            flat->u0 = 0.0;
            flat->x = 5.0;
            click_world(&shell, &drawing, &view, viewport, 5.0, 0.0, 0);
            expect(!flat->selected, "an arc with no radius is not selected");
        }
    }

    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    {
        UcadEntity *arc = add_kind(&drawing, UCAD_ENT_ARC);
        expect(arc != NULL, "explode arc");
        if (arc) {
            arc->x = 5.0;
            arc->u0 = 2.0;
            arc->u1 = 0.0;
            arc->u2 = 180.0;
        }
    }
    click_world(&shell, &drawing, &view, viewport, 5.0, 2.0, 0);
    submit_text(&shell, &view, &tune, &drawing, "explode");
    expect(strcmp(shell.status, "Cannot explode.") == 0 && drawing.entities[0].kind == UCAD_ENT_ARC &&
               drawing.entities[0].selected,
           "an arc stays when explode has no polyline");

    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    {
        UcadEntity *arc = add_kind(&drawing, UCAD_ENT_ARC);
        expect(arc != NULL, "fillet arc");
        if (arc) {
            arc->x = 5.0;
            arc->u0 = 2.0;
            arc->u1 = 0.0;
            arc->u2 = 180.0;
        }
    }
    submit_text(&shell, &view, &tune, &drawing, "fillet");
    click_world(&shell, &drawing, &view, viewport, 5.0, 2.0, 0);
    expect(strcmp(shell.status, "Cannot fillet these objects.") == 0 && drawing.entities[0].kind == UCAD_ENT_ARC,
           "an arc pick ends fillet");

    ucad_drawing_free(&drawing);
    ucad_shell_drop_fillet(&shell);
}

static void test_hatch(void)
{
    UcadDrawing drawing;
    ucad_drawing_init(&drawing);
    expect(strcmp(drawing.hatch_pattern, "ANSI31") == 0 && near(drawing.hatch_scale, 1.0) &&
               near(drawing.hatch_angle, 0.0) && drawing.hatch_bg == -1 && drawing.hatch_trans == 0 &&
               drawing.hatch_assoc == 1 && drawing.hatch_island == 1 && drawing.hatch_order == 3 &&
               near(drawing.hatch_gap, 0.0) && !drawing.modified,
           "a new drawing uses AutoCAD hatch defaults");
    expect(ucad_hatch_set_pattern(&drawing, "ansi31") && !drawing.modified, "the same pattern does not change the drawing");
    expect(ucad_hatch_set_scale(&drawing, 1.0) && ucad_hatch_set_island(&drawing, 1) && !drawing.modified,
           "the same hatch value does not change the drawing");
    expect(!ucad_hatch_set_pattern(&drawing, "NOPE") && !ucad_hatch_set_scale(&drawing, 0.0) &&
               !ucad_hatch_set_gap(&drawing, -1.0) && !ucad_hatch_set_trans(&drawing, 91) &&
               !ucad_hatch_set_order(&drawing, 5) && !ucad_hatch_set_bg(&drawing, 0) && !ucad_hatch_set_bg(&drawing, 256),
           "hatch values stay inside the AutoCAD ranges");
    expect(ucad_hatch_set_angle(&drawing, -90.0) && near(drawing.hatch_angle, 270.0), "a hatch angle wraps");
    drawing.modified = 0;
    int patterns = ucad_hatch_choice_count(UCAD_HATCH_MENU_PATTERN);
    int solid = 0;
    int ansi = 0;
    int brick = 0;
    int iso = 0;
    int gost = 0;
    int zig = 0;
    char text[96];
    for (int i = 0; i < patterns; i++) {
        ucad_hatch_choice_text(UCAD_HATCH_MENU_PATTERN, i, text, sizeof text);
        if (strcmp(text, "SOLID") == 0) {
            solid = 1;
        }
        if (strcmp(text, "ANSI31") == 0) {
            ansi = 1;
        }
        if (strcmp(text, "BRICK") == 0) {
            brick = 1;
        }
        if (strcmp(text, "ACAD_ISO02W100") == 0) {
            iso = 1;
        }
        if (strcmp(text, "GOST_GLASS") == 0) {
            gost = 1;
        }
        if (strcmp(text, "ZIGZAG") == 0) {
            zig = i == patterns - 1;
        }
    }
    expect(patterns == 72 && solid && ansi && brick && iso && gost && zig, "the pattern list is the acad.pat set");
    expect(ucad_hatch_row_kind(UCAD_HATCH_OPEN_APPEAR, 5) == UCAD_HATCH_COLOR, "appearance ends at alt color");
    ucad_hatch_choice_text(UCAD_HATCH_MENU_ORDER, 3, text, sizeof text);
    expect(strcmp(text, "Send behind boundary") == 0, "draw order 3 is behind the boundary");
    ucad_hatch_choice_text(UCAD_HATCH_MENU_COLOR, 0, text, sizeof text);
    expect(strcmp(text, "None") == 0 && ucad_hatch_choice_count(UCAD_HATCH_MENU_COLOR) == 256,
           "alt color lists none and every ACI");
    UcadSwitchGeom off;
    UcadSwitchGeom on;
    ucad_switch_geom(0.0f, 0.0f, 160.0f, 18.0f, 1.0f, 0, &off);
    ucad_switch_geom(0.0f, 0.0f, 160.0f, 18.0f, 1.0f, 1, &on);
    expect(off.track == 0 && off.knob == 0xFFFFFFu && off.knob_x < off.x + off.w * 0.5f &&
               off.knob_x - off.knob_r >= off.x - 0.01f,
           "an off switch is black with a white knob on the left");
    expect(on.track == 0x3A3A3Au && on.knob == 0xFFFFFFu && on.knob_x > on.x + on.w * 0.5f &&
               on.knob_x + on.knob_r <= on.x + on.w + 0.01f,
           "an on switch is dark gray with a white knob on the right");
    expect(off.h < 18.0f && on.h == off.h && fabsf(off.w - off.knob_r * 2.0f * 2.5f) < 0.05f &&
               fabsf((off.x + off.w) - 160.0f) < 0.05f && fabsf((on.x + on.w) - 160.0f) < 0.05f,
           "a switch is a short pill, 2.5 knob-widths, flush right");

    expect(ucad_hatch_set_pattern(&drawing, "BRICK") && ucad_hatch_set_scale(&drawing, 2.0) &&
               ucad_hatch_set_angle(&drawing, 45.0) && ucad_hatch_set_bg(&drawing, 1) &&
               ucad_hatch_set_trans(&drawing, 30) && ucad_hatch_set_assoc(&drawing, 0) &&
               ucad_hatch_set_island(&drawing, 0) && ucad_hatch_set_order(&drawing, 1) &&
               ucad_hatch_set_gap(&drawing, 0.25),
           "the hatch fields accept AutoCAD values");
    char error[128];
    int unwritten = 0;
    expect(ucad_dxf_save(&drawing, "/tmp/ucad-hatch.dxf", &unwritten, error, sizeof error) && unwritten == 0,
           "the hatch header saves");
    UcadDrawing loaded;
    ucad_drawing_init(&loaded);
    expect(ucad_dxf_load(&loaded, "/tmp/ucad-hatch.dxf", error, sizeof error), "the hatch header loads");
    expect(strcmp(loaded.hatch_pattern, "BRICK") == 0 && near(loaded.hatch_scale, 2.0) && near(loaded.hatch_angle, 45.0) &&
               loaded.hatch_bg == 1 && loaded.hatch_trans == 30 && loaded.hatch_assoc == 0 && loaded.hatch_island == 0 &&
               loaded.hatch_order == 1 && near(loaded.hatch_gap, 0.25) && !loaded.modified,
           "hatch header values round trip");
    ucad_drawing_free(&loaded);
    remove("/tmp/ucad-hatch.dxf");
    UcadDrawing other;
    ucad_drawing_init(&other);
    expect(strcmp(other.hatch_pattern, "ANSI31") == 0 && other.hatch_assoc == 1,
           "another drawing keeps its own hatch defaults");
    ucad_drawing_free(&other);

    drawing.modified = 0;
    UcadShell shell;
    UcadView view;
    UcadTuning tune;
    ucad_shell_init(&shell);
    ucad_view_init(&view, 16.0);
    ucad_tuning_default(&tune);
    snprintf(shell.command, sizeof shell.command, "h");
    shell.command_len = 1;
    shell.command_open = 1;
    shell.caret = 1;
    char ghost[80];
    ucad_shell_completion(&shell, &view, &tune, 1.0f, &drawing, ghost, sizeof ghost);
    expect(strcmp(ghost, "elp") == 0, "h still completes to help");
    snprintf(shell.command, sizeof shell.command, "ha");
    shell.command_len = 2;
    shell.caret = 2;
    ucad_shell_completion(&shell, &view, &tune, 1.0f, &drawing, ghost, sizeof ghost);
    expect(strcmp(ghost, "tch") == 0, "ha completes to hatch");
    submit_text(&shell, &view, &tune, &drawing, "hatch");
    expect(shell.card_count == 1 && shell.cards[0] == UCAD_CARD_HATCH &&
               shell.pick_phase == UCAD_PICK_HATCH_POINT &&
               strcmp(shell.status, "Pick internal point or [Select objects]:") == 0,
           "hatch opens the card and asks for an internal point");
    expect(ucad_hatch_row_count(0) == 3, "appearance and behavior start folded");
    UcadLayout layout;
    ucad_layout_build(&layout, 1000.0f, 800.0f, 1.0f, 0, ucad_panel_width(&shell, &drawing, 1000.0f, 800.0f, 1.0f));
    UcadPanelGeom geom;
    ucad_panel_geometry(&shell, &layout, &drawing, &geom);
    expect(geom.ncard == 1 && geom.cards[0].kind == UCAD_CARD_HATCH, "the hatch card is in the column");
    UcadUnitsBoxes boxes;
    ucad_hatch_boxes(1.0f, geom.cards[0].x, &boxes);
    float appear_y = geom.cards[0].y + boxes.pad + boxes.row_h;
    UcadPanelHit hit;
    expect(ucad_panel_hit(&shell, &layout, &drawing, geom.cards[0].x + boxes.pad + 4.0f, appear_y + 2.0f, &hit) &&
               hit.part == UCAD_HATCH_APPEAR,
           "the appearance header is a hit");
    ucad_hatch_click(&shell, &drawing, &hit);
    expect((shell.hatch_open & UCAD_HATCH_OPEN_APPEAR) && ucad_hatch_row_count(shell.hatch_open) == 7,
           "appearance unfolds pattern, scale, angle, and alt color");
    int pattern_row = -1;
    int open_rows = ucad_hatch_row_count(shell.hatch_open);
    for (int i = 0; i < open_rows; i++) {
        if (ucad_hatch_row_kind(shell.hatch_open, i) == UCAD_HATCH_PATTERN) {
            pattern_row = i;
        }
    }
    float pattern_y = geom.cards[0].y + boxes.pad + (float)pattern_row * boxes.row_h;
    expect(ucad_panel_hit(&shell, &layout, &drawing, boxes.box_x + 6.0f, pattern_y + 2.0f, &hit) &&
               hit.part == UCAD_HATCH_PATTERN,
           "the pattern box is a hit");
    ucad_hatch_click(&shell, &drawing, &hit);
    expect(shell.hatch_menu == UCAD_HATCH_MENU_PATTERN, "the pattern arrow opens the list");
    shell.hatch_scroll = 0;
    ucad_panel_geometry(&shell, &layout, &drawing, &geom);
    expect(geom.units_menu && geom.menu_rows >= 8 && geom.menu_first == 0, "the pattern list shows the acad.pat names");
    expect(ucad_panel_hit(&shell, &layout, &drawing, geom.menu_x + 8.0f, geom.menu_list_y + 2.0f, &hit) &&
               hit.part == UCAD_HATCH_CHOICE && hit.value == 0,
           "the first pattern choice is solid");
    ucad_hatch_click(&shell, &drawing, &hit);
    expect(!shell.hatch_menu && strcmp(drawing.hatch_pattern, "SOLID") == 0 && drawing.modified,
           "the list sets the pattern");

    int behave_row = -1;
    open_rows = ucad_hatch_row_count(shell.hatch_open);
    for (int i = 0; i < open_rows; i++) {
        if (ucad_hatch_row_kind(shell.hatch_open, i) == UCAD_HATCH_BEHAVE) {
            behave_row = i;
        }
    }
    float behave_y = geom.cards[0].y + boxes.pad + (float)behave_row * boxes.row_h;
    expect(ucad_panel_hit(&shell, &layout, &drawing, geom.cards[0].x + boxes.pad + 4.0f, behave_y + 2.0f, &hit) &&
               hit.part == UCAD_HATCH_BEHAVE,
           "the behavior header is a hit");
    ucad_hatch_click(&shell, &drawing, &hit);
    expect(shell.hatch_open & UCAD_HATCH_OPEN_BEHAVE, "behavior unfolds");
    ucad_panel_geometry(&shell, &layout, &drawing, &geom);
    int island_row = -1;
    int order_row = -1;
    open_rows = ucad_hatch_row_count(shell.hatch_open);
    for (int i = 0; i < open_rows; i++) {
        int kind = ucad_hatch_row_kind(shell.hatch_open, i);
        if (kind == UCAD_HATCH_ISLAND) {
            island_row = i;
        }
        if (kind == UCAD_HATCH_ORDER) {
            order_row = i;
        }
    }
    drawing.hatch_island = 1;
    float island_y = geom.cards[0].y + boxes.pad + (float)island_row * boxes.row_h;
    float box_y = island_y + boxes.text_h - boxes.value_h - 2.0f;
    if (box_y < island_y) {
        box_y = island_y;
    }
    UcadSwitchGeom sw;
    ucad_switch_geom(boxes.box_x, box_y, boxes.box_w, boxes.box_h, 1.0f, drawing.hatch_island, &sw);
    UcadFrame frame;
    memset(&frame, 0, sizeof frame);
    UcadJobs *jobs = ucad_jobs_create(0);
    expect(jobs != NULL, "hatch card jobs");
    if (jobs) {
        ucad_scene_build(&frame, jobs, &view, &layout, &shell, &tune, 0.0, 0.0, 0, 60.0, "test", &drawing);
        int gray = 0;
        int knob_right = 0;
        int cap_upper_left = 0;
        float left_cx = sw.x + sw.h * 0.5f;
        float left_cy = sw.y + sw.h * 0.5f;
        for (int i = 0; i < frame.rect_count; i++) {
            UcadRect rect = frame.rects[i];
            if (same_rgb(rect.color, 0x3A3A3A) && rect.w > 4.0f && rect.x >= sw.x - 1.0f &&
                rect.x < sw.x + sw.w) {
                gray++;
            }
        }
        for (int i = 0; i < frame.tri_count; i++) {
            UcadTri tri = frame.tris[i];
            float cx = (tri.x0 + tri.x1 + tri.x2) / 3.0f;
            float cy = (tri.y0 + tri.y1 + tri.y2) / 3.0f;
            if (same_rgb(tri.color, 0x3A3A3A) && cx < left_cx && cy < left_cy && cx >= sw.x - 1.0f &&
                cy >= sw.y - 1.0f) {
                cap_upper_left++;
            }
            if (!same_rgb(tri.color, 0xFFFFFF)) {
                continue;
            }
            if (cx > sw.x + sw.w * 0.5f && cx < sw.x + sw.w + 1.0f && cy >= sw.y - 1.0f && cy <= sw.y + sw.h + 1.0f) {
                knob_right++;
            }
        }
        expect(gray > 0 && knob_right > 0 && cap_upper_left > 0,
               "island detection on draws a dark gray track, a full left cap, and a white knob on the right");
        ucad_frame_free(&frame);
        ucad_jobs_destroy(jobs);
    }
    expect(ucad_panel_hit(&shell, &layout, &drawing, boxes.box_x + 8.0f, island_y + 2.0f, &hit) &&
               hit.part == UCAD_HATCH_ISLAND,
           "the island switch is a hit");
    drawing.modified = 0;
    ucad_hatch_click(&shell, &drawing, &hit);
    expect(drawing.hatch_island == 0 && drawing.modified, "the switch turns island detection off");
    jobs = ucad_jobs_create(0);
    if (jobs) {
        memset(&frame, 0, sizeof frame);
        ucad_switch_geom(boxes.box_x, box_y, boxes.box_w, boxes.box_h, 1.0f, 0, &sw);
        ucad_scene_build(&frame, jobs, &view, &layout, &shell, &tune, 0.0, 0.0, 0, 60.0, "test", &drawing);
        int black = 0;
        int knob_left = 0;
        int cap_lower_right = 0;
        float right_cx = sw.x + sw.w - sw.h * 0.5f;
        float right_cy = sw.y + sw.h * 0.5f;
        for (int i = 0; i < frame.rect_count; i++) {
            UcadRect rect = frame.rects[i];
            if (same_rgb(rect.color, 0x000000) && rect.w > 4.0f && rect.x >= sw.x - 1.0f && rect.x < sw.x + sw.w &&
                rect.y >= sw.y - 1.0f && rect.y < sw.y + sw.h + 1.0f) {
                black++;
            }
        }
        for (int i = 0; i < frame.tri_count; i++) {
            UcadTri tri = frame.tris[i];
            float cx = (tri.x0 + tri.x1 + tri.x2) / 3.0f;
            float cy = (tri.y0 + tri.y1 + tri.y2) / 3.0f;
            if (same_rgb(tri.color, 0x000000) && cx > right_cx && cy > right_cy && cx <= sw.x + sw.w + 1.0f &&
                cy <= sw.y + sw.h + 1.0f) {
                cap_lower_right++;
            }
            if (!same_rgb(tri.color, 0xFFFFFF)) {
                continue;
            }
            if (cx < sw.x + sw.w * 0.5f && cx >= sw.x - 1.0f && cy >= sw.y - 1.0f && cy <= sw.y + sw.h + 1.0f) {
                knob_left++;
            }
        }
        expect(black > 0 && knob_left > 0 && cap_lower_right > 0,
               "island detection off draws a black track, a full right cap, and a white knob on the left");
        ucad_frame_free(&frame);
        ucad_jobs_destroy(jobs);
    }

    float order_y = geom.cards[0].y + boxes.pad + (float)order_row * boxes.row_h;
    expect(ucad_panel_hit(&shell, &layout, &drawing, boxes.box_x + 6.0f, order_y + 2.0f, &hit) &&
               hit.part == UCAD_HATCH_ORDER,
           "the draw order box is a hit");
    ucad_hatch_click(&shell, &drawing, &hit);
    shell.hatch_scroll = 0;
    ucad_panel_geometry(&shell, &layout, &drawing, &geom);
    expect(geom.units_menu && geom.menu_rows >= 5, "draw order lists every AutoCAD order");
    expect(ucad_panel_hit(&shell, &layout, &drawing, geom.menu_x + 8.0f, geom.menu_list_y + boxes.row_h + 2.0f, &hit) &&
               hit.part == UCAD_HATCH_CHOICE && hit.value == 1,
           "the second draw order is send to back");
    ucad_hatch_click(&shell, &drawing, &hit);
    expect(!shell.hatch_menu && drawing.hatch_order == 1, "the list sets the draw order");
    memset(&hit, 0, sizeof hit);
    hit.part = UCAD_HATCH_DISMISS;
    shell.hatch_menu = UCAD_HATCH_MENU_ORDER;
    ucad_hatch_click(&shell, &drawing, &hit);
    expect(!shell.hatch_menu, "a click elsewhere closes the hatch list");

    int alt_row = -1;
    int alt_rows = ucad_hatch_row_count(shell.hatch_open);
    for (int i = 0; i < alt_rows; i++) {
        if (ucad_hatch_row_kind(shell.hatch_open, i) == UCAD_HATCH_COLOR) {
            alt_row = i;
        }
    }
    ucad_panel_geometry(&shell, &layout, &drawing, &geom);
    ucad_hatch_boxes(1.0f, geom.cards[0].x, &boxes);
    float alt_y = geom.cards[0].y + boxes.pad + (float)alt_row * boxes.row_h;
    expect(alt_row > 0 &&
               ucad_panel_hit(&shell, &layout, &drawing, boxes.box_x + 6.0f, alt_y + 2.0f, &hit) &&
               hit.part == UCAD_HATCH_COLOR,
           "the alt color box is a hit");
    ucad_hatch_click(&shell, &drawing, &hit);
    ucad_panel_geometry(&shell, &layout, &drawing, &geom);
    float alt_x = 0.0f;
    float alt_cell_y = 0.0f;
    float alt_s = 0.0f;
    expect(shell.palette_on == 5 && !shell.hatch_menu && geom.palette && geom.pal_kind == 1 && geom.pal_extra == 1 &&
               !geom.units_menu && ucad_palette_cell(&geom, 5, &alt_x, &alt_cell_y, &alt_s),
           "alt color opens the ACI grid");
    expect(ucad_panel_hit(&shell, &layout, &drawing, alt_x + alt_s * 0.5f, alt_cell_y + alt_s * 0.5f, &hit) &&
               hit.action == UCAD_PANEL_HATCH && hit.part == UCAD_HATCH_CHOICE && hit.value == 5,
           "an alt color swatch is a choice");
    ucad_hatch_click(&shell, &drawing, &hit);
    expect(drawing.hatch_bg == 5 && !shell.palette_on, "a swatch sets the alt color");
    expect(ucad_panel_hit(&shell, &layout, &drawing, boxes.box_x + 6.0f, alt_y + 2.0f, &hit) &&
               hit.part == UCAD_HATCH_COLOR,
           "alt color opens again");
    ucad_hatch_click(&shell, &drawing, &hit);
    ucad_panel_geometry(&shell, &layout, &drawing, &geom);
    float none_y = geom.pal_grid_y - geom.pal_extra * geom.pal_extra_h;
    expect(ucad_panel_hit(&shell, &layout, &drawing, geom.pal_x + 8.0f, none_y + 2.0f, &hit) &&
               hit.part == UCAD_HATCH_CHOICE && hit.value == 0,
           "None sits above the alt color swatches");
    ucad_hatch_click(&shell, &drawing, &hit);
    expect(drawing.hatch_bg == -1 && !shell.palette_on, "None clears the alt color");

    submit_text(&shell, &view, &tune, &drawing, "");
    expect(shell.pick_phase == UCAD_PICK_NONE && strcmp(shell.status, "Ready") == 0, "enter ends hatch when nothing was filled");
    submit_text(&shell, &view, &tune, &drawing, "help");
    expect(strstr(shell.status, "hatch") == NULL && strlen(shell.status) + 1 < sizeof shell.status,
           "help does not list hatch");
    ucad_shell_init(&shell);
    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    expect(ucad_drawing_add_rect(&drawing, 0.0, 0.0, 10.0, 4.0), "a rectangle to hatch");
    drawing.modified = 0;
    submit_text(&shell, &view, &tune, &drawing, "hatch");
    expect(shell.pick_phase == UCAD_PICK_HATCH_POINT, "an empty selection asks for an internal point");
    submit_text(&shell, &view, &tune, &drawing, "50,50");
    expect(strcmp(shell.status, "Valid hatch boundary not found.") == 0 && shell.pick_phase == UCAD_PICK_HATCH_POINT &&
               drawing.ent_count == 1,
           "a click outside a closed shape does not hatch");
    submit_text(&shell, &view, &tune, &drawing, "5,2");
    expect(drawing.ent_count == 2 && drawing.entities[0].kind == UCAD_ENT_HATCH &&
               drawing.entities[1].kind == UCAD_ENT_POLY && drawing.entities[0].nvert == 4 &&
               drawing.entities[0].extra1 >= 1 && (drawing.entities[0].flags & UCAD_HATCH_SOLID) == 0 &&
               drawing.modified && shell.pick_phase == UCAD_PICK_HATCH_POINT &&
               strcmp(shell.status, "Pick internal point or [Select objects]:") == 0,
           "an internal point hatches the rectangle behind its boundary");
    submit_text(&shell, &view, &tune, &drawing, "u");
    expect(drawing.entities[0].kind == UCAD_ENT_NONE && shell.pick_phase == UCAD_PICK_HATCH_POINT,
           "undo removes the hatch");
    UcadViewport hatch_view = {0.0f, 0.0f, 800.0f, 600.0f};
    click_world(&shell, &drawing, &view, hatch_view, 5.0, 2.0, 0);
    int clicked = 0;
    for (int i = 0; i < drawing.ent_count; i++) {
        if (drawing.entities[i].kind == UCAD_ENT_HATCH) {
            clicked++;
        }
    }
    expect(clicked == 1 && shell.pick_phase == UCAD_PICK_HATCH_POINT, "a click inside the rectangle hatches it");
    submit_text(&shell, &view, &tune, &drawing, "");
    expect(shell.pick_phase == UCAD_PICK_NONE && strcmp(shell.status, "Hatch") == 0, "enter finishes hatch");

    ucad_shell_init(&shell);
    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    expect(ucad_drawing_add_rect(&drawing, 0.0, 0.0, 10.0, 10.0) && ucad_drawing_add_rect(&drawing, 2.0, 2.0, 8.0, 8.0),
           "an island inside a rectangle");
    submit_text(&shell, &view, &tune, &drawing, "hatch");
    submit_text(&shell, &view, &tune, &drawing, "1,1");
    int loops = 0;
    if (drawing.entities[0].kind == UCAD_ENT_HATCH) {
        const UcadVertex *verts = drawing.verts + drawing.entities[0].vert0;
        for (int i = 0; i < drawing.entities[0].nvert; i++) {
            if (i == 0 || (verts[i].flags & UCAD_VERT_LOOP)) {
                loops++;
            }
        }
    }
    expect(loops == 2 && drawing.entities[0].nvert == 8, "island detection keeps the inner rectangle as a hole");
    drawing.entities[0].kind = UCAD_ENT_NONE;
    drawing.hatch_island = 0;
    submit_text(&shell, &view, &tune, &drawing, "1,1");
    int plain = 0;
    for (int i = 0; i < drawing.ent_count; i++) {
        if (drawing.entities[i].kind == UCAD_ENT_HATCH && drawing.entities[i].nvert == 4) {
            plain++;
        }
    }
    expect(plain == 1, "island detection off fills through the inner rectangle");

    ucad_shell_init(&shell);
    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    expect(ucad_drawing_add_rect(&drawing, 0.0, 0.0, 10.0, 4.0), "a selected rectangle");
    drawing.entities[0].selected = 1;
    submit_text(&shell, &view, &tune, &drawing, "hatch");
    expect(strcmp(shell.status, "Hatch") == 0 && shell.pick_phase == UCAD_PICK_NONE &&
               drawing.entities[0].kind == UCAD_ENT_HATCH && !drawing.entities[1].selected,
           "a selected closed shape hatches immediately");

    ucad_shell_init(&shell);
    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    expect(ucad_hatch_set_pattern(&drawing, "SOLID") && ucad_drawing_add_circle(&drawing, 5.0, 2.0, 1.5),
           "a circle for a solid hatch");
    drawing.modified = 0;
    submit_text(&shell, &view, &tune, &drawing, "hatch");
    submit_text(&shell, &view, &tune, &drawing, "5,2");
    expect(drawing.entities[0].kind == UCAD_ENT_HATCH && (drawing.entities[0].flags & UCAD_HATCH_SOLID) != 0 &&
               drawing.entities[0].nvert == 2 && drawing.entities[0].extra1 == 0 &&
               drawing.verts[drawing.entities[0].vert0].bulge == 1.0,
           "solid fills a circle");

    ucad_shell_init(&shell);
    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    expect(ucad_drawing_add_rect(&drawing, 0.0, 0.0, 10.0, 4.0), "a rectangle for hatch scale");
    submit_text(&shell, &view, &tune, &drawing, "hatch");
    submit_text(&shell, &view, &tune, &drawing, "5,2");
    double space1 = 0.0;
    if (drawing.entities[0].kind == UCAD_ENT_HATCH && drawing.entities[0].extra1 >= 1) {
        const UcadPattern *pat = &drawing.patterns[drawing.entities[0].extra0];
        space1 = hypot(pat->ox, pat->oy);
    }
    expect(near(space1, 0.125), "scale 1 keeps the ANSI31 spacing of 0.125");
    ucad_shell_init(&shell);
    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    expect(ucad_hatch_set_scale(&drawing, 2.0) && ucad_drawing_add_rect(&drawing, 0.0, 0.0, 10.0, 4.0),
           "a rectangle for a larger hatch scale");
    submit_text(&shell, &view, &tune, &drawing, "hatch");
    submit_text(&shell, &view, &tune, &drawing, "5,2");
    double space2 = 0.0;
    if (drawing.entities[0].kind == UCAD_ENT_HATCH && drawing.entities[0].extra1 >= 1) {
        const UcadPattern *pat = &drawing.patterns[drawing.entities[0].extra0];
        space2 = hypot(pat->ox, pat->oy);
    }
    expect(near(space2, 0.25), "a larger hatch scale spreads ANSI31 farther apart");

    ucad_shell_init(&shell);
    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    expect(ucad_hatch_set_bg(&drawing, 1) && ucad_drawing_add_rect(&drawing, 0.0, 0.0, 10.0, 4.0),
           "a rectangle for an alt-color hatch");
    submit_text(&shell, &view, &tune, &drawing, "hatch");
    submit_text(&shell, &view, &tune, &drawing, "5,2");
    expect(drawing.entities[0].kind == UCAD_ENT_HATCH && drawing.entities[0].color == 1,
           "alt color stores ACI 1 on the hatch");
    char color_error[128];
    int color_unwritten = 0;
    expect(ucad_dxf_save(&drawing, "/tmp/ucad-hatch-color.dxf", &color_unwritten, color_error, sizeof color_error) &&
               color_unwritten == 0,
           "a colored hatch saves");
    UcadDrawing colored;
    ucad_drawing_init(&colored);
    expect(ucad_dxf_load(&colored, "/tmp/ucad-hatch-color.dxf", color_error, sizeof color_error) &&
               colored.ent_count > 0 && colored.entities[0].kind == UCAD_ENT_HATCH && colored.entities[0].color == 1,
           "DXF group 62 keeps the hatch color");
    ucad_drawing_free(&colored);
    remove("/tmp/ucad-hatch-color.dxf");
    drawing.entities[0].kind = UCAD_ENT_NONE;
    expect(ucad_hatch_set_bg(&drawing, -1), "none is a valid alt color");
    submit_text(&shell, &view, &tune, &drawing, "5,2");
    int bylayer = 0;
    for (int i = 0; i < drawing.ent_count; i++) {
        if (drawing.entities[i].kind == UCAD_ENT_HATCH && drawing.entities[i].color == 256) {
            bylayer++;
        }
    }
    expect(bylayer == 1, "alt color none keeps the layer color");

    ucad_shell_init(&shell);
    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    submit_text(&shell, &view, &tune, &drawing, "line");
    submit_text(&shell, &view, &tune, &drawing, "hatch");
    expect(shell.draw_mode == UCAD_DRAW_LINE && shell.card_count == 0 &&
               strcmp(shell.status, "Point or option keyword required.") == 0,
           "hatch during line stays a point");
    ucad_drawing_free(&drawing);
}

static int count_rgb_lines(const UcadFrame *frame, unsigned rgb, int before_chrome)
{
    int n = 0;
    int limit = frame->line_count;
    if (before_chrome && frame->chrome_line >= 0 && frame->chrome_line < limit) {
        limit = frame->chrome_line;
    }
    for (int i = 0; i < limit; i++) {
        if (same_rgb(frame->lines[i].color, rgb)) {
            n++;
        }
    }
    return n;
}

static void test_settings(void)
{
    UcadShell shell;
    ucad_shell_init(&shell);
    expect(shell.grid_intensity == 100 && shell.menu_opacity == 95 &&
               (shell.settings_open & UCAD_SETTINGS_OPEN_APPEAR) != 0,
           "grid intensity is 100 and dropdowns are 95 percent solid");
    expect(ucad_settings_row_count(shell.settings_open) == 4, "appearance starts open with both sliders");
    expect(ucad_settings_row_kind(shell.settings_open, 1) == UCAD_SETTINGS_APPEAR, "appearance is the section");
    expect(ucad_settings_row_kind(shell.settings_open, 2) == UCAD_SETTINGS_GRID, "grid intensity is the first slider");
    expect(ucad_settings_row_kind(shell.settings_open, 3) == UCAD_SETTINGS_MENU,
           "dropdown transparency is the second slider");
    expect(ucad_settings_row_count(0) == 2, "a folded appearance leaves the title and the section");

    UcadView view;
    UcadTuning tune;
    UcadDrawing drawing;
    ucad_view_init(&view, 16.0);
    ucad_tuning_default(&tune);
    ucad_drawing_init(&drawing);
    drawing.modified = 0;
    char ghost[80];
    ucad_shell_text(&shell, 's');
    ucad_shell_completion(&shell, &view, &tune, 2.0f, &drawing, ghost, sizeof ghost);
    expect(strcmp(ghost, "ave <->: ") == 0, "s still completes to save");
    ucad_shell_key(&shell, UCAD_KEY_ESCAPE, 1);
    ucad_shell_text(&shell, 's');
    ucad_shell_text(&shell, 'e');
    ucad_shell_completion(&shell, &view, &tune, 2.0f, &drawing, ghost, sizeof ghost);
    expect(strcmp(ghost, "ns <0.0025>: ") == 0, "se still completes to sens");
    ucad_shell_key(&shell, UCAD_KEY_ESCAPE, 1);
    ucad_shell_text(&shell, 's');
    ucad_shell_text(&shell, 'n');
    ucad_shell_completion(&shell, &view, &tune, 2.0f, &drawing, ghost, sizeof ghost);
    expect(strcmp(ghost, "ap <off>: ") == 0, "sn still completes to snap");
    ucad_shell_key(&shell, UCAD_KEY_ESCAPE, 1);
    ucad_shell_text(&shell, 's');
    ucad_shell_text(&shell, 'm');
    ucad_shell_completion(&shell, &view, &tune, 2.0f, &drawing, ghost, sizeof ghost);
    expect(strncmp(ghost, "ooth", 4) == 0, "sm still completes to smooth");
    ucad_shell_key(&shell, UCAD_KEY_ESCAPE, 1);
    ucad_shell_text(&shell, 's');
    ucad_shell_text(&shell, 'e');
    ucad_shell_text(&shell, 't');
    ucad_shell_completion(&shell, &view, &tune, 2.0f, &drawing, ghost, sizeof ghost);
    expect(strcmp(ghost, "tings") == 0, "set completes to settings");

    submit_text(&shell, &view, &tune, &drawing, "settings now");
    expect(shell.card_count == 1 && shell.cards[0] == UCAD_CARD_SETTINGS &&
               strcmp(shell.status, "Global settings") == 0,
           "settings opens the global settings card");
    expect(!drawing.modified, "opening settings leaves the drawing unchanged");

    UcadLayout layout;
    ucad_layout_build(&layout, 1000.0f, 800.0f, 1.0f, 0, ucad_panel_width(&shell, &drawing, 1000.0f, 800.0f, 1.0f));
    UcadPanelGeom geom;
    ucad_panel_geometry(&shell, &layout, &drawing, &geom);
    expect(geom.ncard == 1 && geom.cards[0].kind == UCAD_CARD_SETTINGS, "the settings card is in the column");
    UcadUnitsBoxes boxes;
    ucad_settings_boxes(1.0f, geom.cards[0].x, &boxes);
    UcadUnitsBoxes hatch_boxes;
    UcadUnitsBoxes unit_boxes;
    ucad_hatch_boxes(1.0f, geom.cards[0].x, &hatch_boxes);
    ucad_units_boxes(1.0f, geom.cards[0].x, &unit_boxes);
    float field_w = hatch_boxes.box_w > unit_boxes.box_w ? hatch_boxes.box_w : unit_boxes.box_w;
    expect(fabsf(boxes.box_w - field_w) < 0.01f, "the slider column matches a dropdown field");
    expect(fabsf(boxes.value_scale - (boxes.text_scale - 1.0f / 6.0f)) < 0.001f,
           "the slider readout is one point smaller");
    float grid_y = geom.cards[0].y + boxes.pad + 2.0f * boxes.row_h;
    float menu_row = grid_y + boxes.row_h;
    float grid_box_y = grid_y + boxes.text_h - boxes.value_h - 2.0f;
    if (grid_box_y < grid_y) {
        grid_box_y = grid_y;
    }
    float menu_box_y = menu_row + boxes.text_h - boxes.value_h - 2.0f;
    if (menu_box_y < menu_row) {
        menu_box_y = menu_row;
    }
    UcadSliderGeom grid_slider;
    UcadSliderGeom menu_slider;
    ucad_slider_geom(boxes.box_x, grid_box_y, boxes.box_w, boxes.box_h, 1.0f, boxes.value_scale, 100, 0, &grid_slider);
    ucad_slider_geom(boxes.box_x, menu_box_y, boxes.box_w, boxes.box_h, 1.0f, boxes.value_scale, 95, 1, &menu_slider);
    expect(strcmp(grid_slider.text, "100") == 0 && strcmp(menu_slider.text, "95%") == 0,
           "the readouts are 100 and 95%");
    expect(fabsf(grid_slider.x - boxes.box_x) < 0.01f &&
               fabsf(grid_slider.w + grid_slider.gap + grid_slider.reserved - boxes.box_w) < 0.05f,
           "the slider and its readout fill the value field");
    expect(fabsf(menu_slider.w + menu_slider.gap + menu_slider.reserved - boxes.box_w) < 0.05f &&
               fabsf(menu_slider.value_x + ucad_text_width(menu_slider.text, boxes.value_scale) -
                     (boxes.box_x + boxes.box_w)) < 0.05f,
           "the percent readout ends on the field");
    expect(fabsf(grid_slider.knob_x - (grid_slider.zero_x + grid_slider.span)) < 0.05f,
           "100 keeps the knob at the right end");
    UcadSliderGeom off_slider;
    ucad_slider_geom(boxes.box_x, grid_box_y, boxes.box_w, boxes.box_h, 1.0f, boxes.value_scale, 0, 0, &off_slider);
    expect(fabsf(off_slider.knob_x - off_slider.zero_x) < 0.05f, "0 keeps the knob at the left end");

    UcadFrame frame;
    memset(&frame, 0, sizeof frame);
    UcadJobs *jobs = ucad_jobs_create(0);
    expect(jobs != NULL, "settings card jobs");
    if (jobs) {
        ucad_scene_build(&frame, jobs, &view, &layout, &shell, &tune, 0.0, 0.0, 0, 60.0, "test", &drawing);
        int gray = 0;
        int black = 0;
        int white = 0;
        for (int i = 0; i < frame.rect_count; i++) {
            UcadRect rect = frame.rects[i];
            int on_grid = rect.y + rect.h > grid_slider.y - 0.5f && rect.y < grid_slider.y + grid_slider.h + 0.5f &&
                          rect.x < grid_slider.x + grid_slider.w && rect.x + rect.w > grid_slider.x;
            if (!on_grid) {
                continue;
            }
            if (same_rgb(rect.color, 0x3A3A3A)) {
                gray++;
            }
            if (same_rgb(rect.color, 0x000000)) {
                black++;
            }
        }
        for (int i = 0; i < frame.tri_count; i++) {
            UcadTri tri = frame.tris[i];
            if (!same_rgb(tri.color, 0xFFFFFF)) {
                continue;
            }
            float xs[3] = {tri.x0, tri.x1, tri.x2};
            float ys[3] = {tri.y0, tri.y1, tri.y2};
            for (int v = 0; v < 3; v++) {
                if (fabsf(xs[v] - grid_slider.knob_x) <= grid_slider.knob_r + 0.5f &&
                    fabsf(ys[v] - grid_slider.knob_y) <= grid_slider.knob_r + 0.5f) {
                    white++;
                }
            }
        }
        expect(gray > 0 && black > 0 && white > 0, "the grid slider is a gray and black pill with a white knob");
        int value_glyphs = 0;
        float value_h = 0.0f;
        float name_h = 0.0f;
        for (int i = 0; i < frame.glyph_count; i++) {
            UcadGlyph glyph = frame.glyphs[i];
            if (same_rgb(glyph.color, 0x8A8A8A) && glyph.x >= menu_slider.value_x - 1.0f &&
                glyph.x <= boxes.box_x + boxes.box_w + 1.0f) {
                value_glyphs++;
                if (glyph.h > value_h) {
                    value_h = glyph.h;
                }
            }
            if (same_rgb(glyph.color, 0xCCCCCC) && glyph.x >= geom.cards[0].x && glyph.x < boxes.box_x &&
                glyph.h > name_h) {
                name_h = glyph.h;
            }
        }
        expect(value_glyphs > 0 && name_h > value_h && value_h > 0.0f, "the readout is dark gray and one point smaller");
        int outline = 0;
        for (int i = frame.chrome_line; i < frame.line_count; i++) {
            UcadLine line = frame.lines[i];
            if (!same_rgb(line.color, 0x6A6A6A) || fabsf(line.y0 - line.y1) > 0.6f) {
                continue;
            }
            float x0 = line.x0 < line.x1 ? line.x0 : line.x1;
            float x1 = line.x0 > line.x1 ? line.x0 : line.x1;
            if (x0 >= boxes.box_x - 1.0f && x1 <= boxes.box_x + boxes.box_w + 1.0f && x1 - x0 > boxes.box_w * 0.8f) {
                outline++;
            }
        }
        expect(outline == 0, "a slider has no value-box outline");

        ucad_frame_reset(&frame);
        UcadLayout grid_layout;
        ucad_layout_build(&grid_layout, 1000.0f, 800.0f, 1.0f, 0, 0.0f);
        ucad_scene_build(&frame, jobs, &view, &grid_layout, &shell, &tune, 0.0, 0.0, 0, 60.0, "test", &drawing);
        expect(count_rgb_lines(&frame, 0x454545, 1) > 0 && count_rgb_lines(&frame, 0x2C2C2C, 1) > 0,
               "full intensity draws the major and minor grid");
        shell.grid_intensity = 0;
        ucad_frame_reset(&frame);
        ucad_scene_build(&frame, jobs, &view, &grid_layout, &shell, &tune, 0.0, 0.0, 0, 60.0, "test", &drawing);
        expect(count_rgb_lines(&frame, 0x454545, 1) == 0 && count_rgb_lines(&frame, 0x2C2C2C, 1) == 0,
               "zero intensity turns the grid off");
        shell.grid_intensity = 50;
        ucad_frame_reset(&frame);
        ucad_scene_build(&frame, jobs, &view, &grid_layout, &shell, &tune, 0.0, 0.0, 0, 60.0, "test", &drawing);
        expect(count_rgb_lines(&frame, 0x313131, 1) > 0 && count_rgb_lines(&frame, 0x252525, 1) > 0 &&
                   count_rgb_lines(&frame, 0x454545, 1) == 0,
               "half intensity fades both grid colors toward the paper");
        shell.grid_intensity = 100;
        ucad_frame_free(&frame);
        ucad_jobs_destroy(jobs);
    }

    UcadPanelHit hit;
    expect(ucad_panel_hit(&shell, &layout, &drawing, grid_slider.zero_x, grid_y + 2.0f, &hit) &&
               hit.part == UCAD_SETTINGS_GRID && hit.value == 0,
           "the left end of the grid slider is 0");
    ucad_settings_click(&shell, &hit);
    expect(shell.grid_intensity == 0 && shell.settings_drag == UCAD_SETTINGS_GRID, "a click moves grid intensity");
    ucad_settings_drag(&shell, &layout, &drawing, grid_slider.zero_x + grid_slider.span);
    expect(shell.grid_intensity == 100, "dragging the knob returns grid intensity to 100");
    expect(ucad_panel_hit(&shell, &layout, &drawing, menu_slider.zero_x + menu_slider.span * 0.5f, menu_row + 2.0f,
                          &hit) &&
               hit.part == UCAD_SETTINGS_MENU && hit.value == 50,
           "the middle of the transparency slider is 50");
    ucad_settings_click(&shell, &hit);
    expect(shell.menu_opacity == 50 && !drawing.modified, "dropdown transparency does not change the drawing");
    shell.settings_drag = 0;
    float appear_y = geom.cards[0].y + boxes.pad + boxes.row_h;
    expect(ucad_panel_hit(&shell, &layout, &drawing, geom.cards[0].x + boxes.pad + 4.0f, appear_y + 2.0f, &hit) &&
               hit.part == UCAD_SETTINGS_APPEAR,
           "the appearance header is a hit");
    ucad_settings_click(&shell, &hit);
    expect(ucad_settings_row_count(shell.settings_open) == 2, "appearance folds");
    ucad_settings_click(&shell, &hit);
    expect(ucad_settings_row_count(shell.settings_open) == 4, "appearance opens again");

    shell.menu_opacity = 40;
    ucad_shell_show_units(&shell);
    shell.units_open = UCAD_UNITS_OPEN_LENGTH;
    shell.units_menu = UCAD_UNITS_MENU_LTYPE;
    ucad_layout_build(&layout, 1000.0f, 800.0f, 1.0f, 0, ucad_panel_width(&shell, &drawing, 1000.0f, 800.0f, 1.0f));
    ucad_panel_geometry(&shell, &layout, &drawing, &geom);
    expect(geom.units_menu, "the units list is open for the opacity check");
    memset(&frame, 0, sizeof frame);
    jobs = ucad_jobs_create(0);
    expect(jobs != NULL, "dropdown opacity jobs");
    if (jobs) {
        ucad_scene_build(&frame, jobs, &view, &layout, &shell, &tune, 0.0, 0.0, 0, 60.0, "test", &drawing);
        int veil = 0;
        for (int i = 0; i < frame.rect_count; i++) {
            UcadRect rect = frame.rects[i];
            if (same_rgb(rect.color, 0x1E1E1E) && rect.color.a > 0.39f && rect.color.a < 0.41f &&
                rect.x >= geom.menu_x - 1.0f && rect.y >= geom.menu_y - 1.0f) {
                veil++;
            }
        }
        int veil_late = 0;
        int behind = 0;
        int list_text = 0;
        for (int i = 0; i < frame.rect_count; i++) {
            UcadRect rect = frame.rects[i];
            if (same_rgb(rect.color, 0x1E1E1E) && rect.color.a > 0.39f && rect.color.a < 0.41f &&
                rect.x >= geom.menu_x - 1.0f && rect.y >= geom.menu_y - 1.0f && i >= frame.overlay_rect) {
                veil_late++;
            }
        }
        for (int i = 0; i < frame.glyph_count; i++) {
            UcadGlyph glyph = frame.glyphs[i];
            float gx1 = glyph.x + glyph.w;
            float gy1 = glyph.y + glyph.h;
            int hit = gx1 > geom.menu_x && glyph.x < geom.menu_x + geom.menu_w && gy1 > geom.menu_y &&
                      glyph.y < geom.menu_y + geom.menu_h;
            if (!hit) {
                continue;
            }
            if (i < frame.overlay_glyph) {
                behind++;
            } else {
                list_text++;
            }
        }
        expect(veil > 0 && veil_late > 0 && frame.overlay_glyph > 0 && behind > 0 && list_text > 0,
               "dropdown transparency 40 draws the list over the rows behind it");
        shell.menu_opacity = 95;
        shell.units_menu = 0;
        ucad_shell_show_hatch(&shell);
        shell.hatch_open = UCAD_HATCH_OPEN_BEHAVE;
        shell.hatch_menu = UCAD_HATCH_MENU_ORDER;
        ucad_layout_build(&layout, 1000.0f, 800.0f, 1.0f, 0, ucad_panel_width(&shell, &drawing, 1000.0f, 800.0f, 1.0f));
        ucad_panel_geometry(&shell, &layout, &drawing, &geom);
        ucad_frame_reset(&frame);
        ucad_scene_build(&frame, jobs, &view, &layout, &shell, &tune, 0.0, 0.0, 0, 60.0, "test", &drawing);
        veil = 0;
        for (int i = 0; i < frame.rect_count; i++) {
            UcadRect rect = frame.rects[i];
            if (same_rgb(rect.color, 0x1E1E1E) && rect.color.a > 0.90f && rect.color.a < 1.0f) {
                veil++;
            }
        }
        expect(veil > 0 && geom.units_menu, "the hatch list uses the same 95 percent solidity");
        shell.menu_opacity = 40;
        shell.hatch_menu = 0;
        shell.units_menu = 0;
        ucad_shell_show_layers(&shell, &drawing);
        shell.palette_on = 1;
        shell.palette_layer = 0;
        ucad_layout_build(&layout, 1000.0f, 800.0f, 1.0f, 0, ucad_panel_width(&shell, &drawing, 1000.0f, 800.0f, 1.0f));
        ucad_panel_geometry(&shell, &layout, &drawing, &geom);
        ucad_frame_reset(&frame);
        ucad_scene_build(&frame, jobs, &view, &layout, &shell, &tune, 0.0, 0.0, 0, 60.0, "test", &drawing);
        int palette_fill = 0;
        int palette_header = 0;
        int solid_chip = 0;
        for (int i = 0; i < frame.rect_count; i++) {
            UcadRect rect = frame.rects[i];
            if (i < frame.overlay_rect) {
                continue;
            }
            if (same_rgb(rect.color, 0x1E1E1E) && rect.color.a > 0.39f && rect.color.a < 0.41f &&
                fabsf(rect.x - geom.pal_x) < 1.0f && fabsf(rect.y - geom.pal_y) < 1.0f) {
                palette_fill++;
            }
            if (same_rgb(rect.color, 0x333333) && rect.color.a > 0.39f && rect.color.a < 0.41f &&
                fabsf(rect.x - geom.pal_x) < 1.0f && fabsf(rect.y - geom.pal_y) < 1.0f) {
                palette_header++;
            }
            if (rect.color.a > 0.99f && rect.x >= geom.pal_x && rect.y >= geom.pal_grid_y &&
                rect.x + rect.w <= geom.pal_x + geom.pal_w + 1.0f) {
                solid_chip++;
            }
        }
        expect(geom.palette && frame.overlay_rect >= 0 && geom.pal_x < layout.panel.x && palette_fill > 0 &&
                   palette_header > 0 && solid_chip > 0,
               "dropdown transparency 40 draws the color list over the drawing");
        ucad_frame_free(&frame);
        ucad_jobs_destroy(jobs);
    }

    submit_text(&shell, &view, &tune, &drawing, "help");
    expect(strstr(shell.status, "settings") == NULL && strlen(shell.status) + 1 < sizeof shell.status,
           "help does not list settings");

    ucad_shell_init(&shell);
    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    submit_text(&shell, &view, &tune, &drawing, "line");
    submit_text(&shell, &view, &tune, &drawing, "settings");
    expect(shell.draw_mode == UCAD_DRAW_LINE && shell.card_count == 0 &&
               strcmp(shell.status, "Point or option keyword required.") == 0,
           "settings during line stays a point");

    ucad_shell_init(&shell);
    ucad_shell_show_style(&shell);
    ucad_shell_show_layers(&shell, &drawing);
    ucad_shell_show_units(&shell);
    ucad_shell_show_hatch(&shell);
    ucad_shell_show_settings(&shell);
    expect(shell.card_count == 5, "settings opens with the other cards");
    int saw_settings = 0;
    for (int i = 0; i < shell.card_count; i++) {
        if (shell.cards[i] == UCAD_CARD_SETTINGS) {
            saw_settings = 1;
        }
    }
    expect(saw_settings, "settings does not replace a card that is already open");
    ucad_drawing_free(&drawing);
}

static int make_dir(const char *path)
{
#ifdef _WIN32
    if (_mkdir(path) == 0 || errno == EEXIST) {
        return 1;
    }
#else
    if (mkdir(path, 0700) == 0 || errno == EEXIST) {
        return 1;
    }
#endif
    return 0;
}

static void remove_dir(const char *path)
{
#ifdef _WIN32
    _rmdir(path);
#else
    rmdir(path);
#endif
}

static int read_text(const char *path, char *out, size_t out_n)
{
    FILE *fp = fopen(path, "rb");
    if (!fp || out_n == 0) {
        if (fp) {
            fclose(fp);
        }
        return 0;
    }
    size_t got = fread(out, 1, out_n - 1, fp);
    int extra = fgetc(fp) != EOF;
    fclose(fp);
    out[got] = 0;
    return !extra;
}

static int join_test(char *out, size_t out_n, const char *dir, const char *name)
{
    int wrote = snprintf(out, out_n, "%s/%s", dir, name);
    return wrote > 0 && (size_t)wrote < out_n;
}

static int dir_has_uprj(const char *dir)
{
#ifdef _WIN32
    (void)dir;
    return 1;
#else
    DIR *dp = opendir(dir);
    if (!dp) {
        return 1;
    }
    int found = 0;
    struct dirent *ent;
    while ((ent = readdir(dp)) != NULL) {
        size_t n = strlen(ent->d_name);
        if (n < 6) {
            continue;
        }
        const unsigned char *ext = (const unsigned char *)ent->d_name + n - 5;
        if (tolower(ext[0]) == '.' && tolower(ext[1]) == 'u' && tolower(ext[2]) == 'p' &&
            tolower(ext[3]) == 'r' && tolower(ext[4]) == 'j') {
            found = 1;
        }
    }
    closedir(dp);
    return found;
#endif
}

static void test_config(void)
{
    UcadView view;
    UcadTuning tune;
    ucad_view_init(&view, 16.0);
    ucad_tuning_default(&tune);
    UcadShell shell;
    ucad_shell_init(&shell);
    UcadDrawing drawing;
    ucad_drawing_init(&drawing);
    char ghost[80];

    ucad_shell_text(&shell, 's');
    ucad_shell_completion(&shell, &view, &tune, 2.0f, &drawing, ghost, sizeof ghost);
    expect(strcmp(ghost, "ave <->: ") == 0, "s still completes to save");
    ucad_shell_key(&shell, UCAD_KEY_ESCAPE, 1);
    ucad_shell_text(&shell, 's');
    ucad_shell_text(&shell, 'e');
    ucad_shell_text(&shell, 't');
    ucad_shell_completion(&shell, &view, &tune, 2.0f, &drawing, ghost, sizeof ghost);
    expect(strcmp(ghost, "tings") == 0, "set still completes to settings");
    ucad_shell_key(&shell, UCAD_KEY_ESCAPE, 1);
    ucad_shell_text(&shell, 's');
    ucad_shell_text(&shell, 'g');
    ucad_shell_completion(&shell, &view, &tune, 2.0f, &drawing, ghost, sizeof ghost);
    expect(ghost[0] == 0, "sg does not complete");
    ucad_shell_key(&shell, UCAD_KEY_ESCAPE, 1);
    ucad_shell_text(&shell, 's');
    ucad_shell_text(&shell, 'p');
    ucad_shell_completion(&shell, &view, &tune, 2.0f, &drawing, ghost, sizeof ghost);
    expect(ghost[0] == 0, "sp does not complete");
    ucad_shell_key(&shell, UCAD_KEY_ESCAPE, 1);
    ucad_shell_text(&shell, 's');
    ucad_shell_text(&shell, 'n');
    ucad_shell_text(&shell, 'a');
    ucad_shell_completion(&shell, &view, &tune, 2.0f, &drawing, ghost, sizeof ghost);
    expect(strcmp(ghost, "p <off>: ") == 0, "sna still completes to snap");
    ucad_shell_key(&shell, UCAD_KEY_ESCAPE, 1);
    ucad_shell_text(&shell, 's');
    ucad_shell_text(&shell, 'g');
    ucad_shell_text(&shell, 's');
    ucad_shell_completion(&shell, &view, &tune, 2.0f, &drawing, ghost, sizeof ghost);
    expect(strcmp(ghost, "tingsglobalsave") == 0, "sgs ghosts the rest of settingsglobalsave");
    ucad_shell_key(&shell, UCAD_KEY_TAB, 1);
    expect(strcmp(shell.command, "settingsglobalsave ") == 0, "tab expands sgs");
    ucad_shell_key(&shell, UCAD_KEY_ESCAPE, 1);
    ucad_shell_text(&shell, 's');
    ucad_shell_text(&shell, 'g');
    ucad_shell_text(&shell, 'l');
    ucad_shell_completion(&shell, &view, &tune, 2.0f, &drawing, ghost, sizeof ghost);
    expect(strcmp(ghost, "tingsglobalload") == 0, "sgl ghosts the rest of settingsglobalload");
    ucad_shell_key(&shell, UCAD_KEY_TAB, 1);
    expect(strcmp(shell.command, "settingsglobalload ") == 0, "tab expands sgl");
    ucad_shell_key(&shell, UCAD_KEY_ESCAPE, 1);
    ucad_shell_text(&shell, 's');
    ucad_shell_text(&shell, 'p');
    ucad_shell_text(&shell, 's');
    ucad_shell_completion(&shell, &view, &tune, 2.0f, &drawing, ghost, sizeof ghost);
    expect(strcmp(ghost, "tingsprojectsave") == 0, "sps ghosts the rest of settingsprojectsave");
    ucad_shell_key(&shell, UCAD_KEY_ESCAPE, 1);
    ucad_shell_text(&shell, 's');
    ucad_shell_text(&shell, 'p');
    ucad_shell_text(&shell, 'l');
    ucad_shell_completion(&shell, &view, &tune, 2.0f, &drawing, ghost, sizeof ghost);
    expect(strcmp(ghost, "tingsprojectload") == 0, "spl ghosts the rest of settingsprojectload");
    ucad_shell_key(&shell, UCAD_KEY_TAB, 1);
    expect(strcmp(shell.command, "settingsprojectload ") == 0, "tab expands spl");
    ucad_shell_key(&shell, UCAD_KEY_ESCAPE, 1);
    for (const char *prefix = "settingsg"; *prefix; ) {
        ucad_shell_text(&shell, (unsigned char)*prefix++);
    }
    ucad_shell_completion(&shell, &view, &tune, 2.0f, &drawing, ghost, sizeof ghost);
    expect(strcmp(ghost, "lobalload") == 0, "settingsg completes to settingsglobalload");
    ucad_shell_key(&shell, UCAD_KEY_ESCAPE, 1);
    for (const char *prefix = "settingsp"; *prefix; ) {
        ucad_shell_text(&shell, (unsigned char)*prefix++);
    }
    ucad_shell_completion(&shell, &view, &tune, 2.0f, &drawing, ghost, sizeof ghost);
    expect(strcmp(ghost, "rojectload") == 0, "settingsp completes to settingsprojectload");
    ucad_shell_key(&shell, UCAD_KEY_ESCAPE, 1);

    submit_text(&shell, &view, &tune, NULL, "sgs");
    expect(strcmp(shell.status, "No drawing") == 0, "sgs needs a drawing");
    submit_text(&shell, &view, &tune, NULL, "sgl");
    expect(strcmp(shell.status, "No drawing") == 0, "sgl needs a drawing");
    submit_text(&shell, &view, &tune, NULL, "sps");
    expect(strcmp(shell.status, "No drawing") == 0, "sps needs a drawing");
    submit_text(&shell, &view, &tune, NULL, "spl");
    expect(strcmp(shell.status, "No drawing") == 0, "spl needs a drawing");
    submit_text(&shell, &view, &tune, &drawing, "help");
    expect(strstr(shell.status, "sgs") == NULL && strstr(shell.status, "sgl") == NULL &&
               strstr(shell.status, "spl") == NULL && strstr(shell.status, "settingsglobal") == NULL &&
               strstr(shell.status, "settingsproject") == NULL,
           "help does not list the settings file commands");

    char root[768];
#ifdef _WIN32
    const char *temp = getenv("TEMP");
    if (!temp || !temp[0]) {
        temp = ".";
    }
    int root_n = snprintf(root, sizeof root, "%s/ucad-config-test", temp);
    if (root_n < 0 || (size_t)root_n >= sizeof root || !make_dir(root)) {
        expect(0, "config temp directory");
        ucad_drawing_free(&drawing);
        return;
    }
#else
    int root_n = snprintf(root, sizeof root, "/tmp/ucad-config-XXXXXX");
    if (root_n < 0 || (size_t)root_n >= sizeof root || !mkdtemp(root)) {
        expect(0, "config temp directory");
        ucad_drawing_free(&drawing);
        return;
    }
#endif

    char explicit_path[768];
    char auth_path[768];
    char version_path[768];
    char partial_path[768];
    char override_path[768];
    char garbage_path[768];
    char missing_path[768];
    char job[768];
    char plans[768];
    char orphan[768];
    char bad[768];
    char alpha[768];
    char zeta[768];
    char bad_file[768];
    expect(join_test(explicit_path, sizeof explicit_path, root, "explicit.json") &&
               join_test(auth_path, sizeof auth_path, root, "auth.json") &&
               join_test(version_path, sizeof version_path, root, "version.json") &&
               join_test(partial_path, sizeof partial_path, root, "partial.json") &&
               join_test(override_path, sizeof override_path, root, "override.json") &&
               join_test(garbage_path, sizeof garbage_path, root, "garbage.json") &&
               join_test(missing_path, sizeof missing_path, root, "missing.json") &&
               join_test(job, sizeof job, root, "job") && join_test(plans, sizeof plans, job, "plans") &&
               join_test(orphan, sizeof orphan, root, "orphan") && join_test(bad, sizeof bad, root, "bad") &&
               join_test(alpha, sizeof alpha, job, "alpha_job.uprj") &&
               join_test(zeta, sizeof zeta, job, "zeta_job.uprj") &&
               join_test(bad_file, sizeof bad_file, bad, "bad_job.uprj") && make_dir(job) && make_dir(plans) &&
               make_dir(orphan) && make_dir(bad),
           "config test directories");

    shell.grid_intensity = 0;
    shell.menu_opacity = 40;
    shell.status_show[UCAD_STATUS_XY] = 0;
    shell.status_show[UCAD_STATUS_SNAP] = 0;
    shell.status_show[UCAD_STATUS_FPS] = 0;
    ucad_units_set_lunits(&drawing, 4);
    ucad_units_set_luprec(&drawing, 1);
    ucad_units_set_aunits(&drawing, 3);
    ucad_units_set_auprec(&drawing, 2);
    ucad_units_set_insunits(&drawing, 21);
    ucad_units_set_angbase_deg(&drawing, 90.0);
    ucad_units_set_angdir(&drawing, 1);
    ucad_units_set_lighting(&drawing, 2);
    ucad_hatch_set_pattern(&drawing, "ANSI32");
    ucad_hatch_set_scale(&drawing, 2.5);
    ucad_hatch_set_angle(&drawing, 45.0);
    ucad_hatch_set_bg(&drawing, 5);
    ucad_hatch_set_trans(&drawing, 30);
    ucad_hatch_set_assoc(&drawing, 0);
    ucad_hatch_set_island(&drawing, 0);
    ucad_hatch_set_order(&drawing, 1);
    ucad_hatch_set_gap(&drawing, 0.25);
    ucad_dim_set_height(&drawing, 2.5);
    ucad_dim_set_arrow(&drawing, 0.5);
    ucad_dim_set_exo(&drawing, 0.1);
    ucad_dim_set_layer(&drawing, "DIMS");
    ucad_line_set_color(&drawing, 5);
    ucad_line_set_ltype_name(&drawing, "Dashed");
    ucad_line_set_weight(&drawing, 25);
    ucad_line_set_ltscale(&drawing, 2.0);
    drawing.modified = 1;
    char status[320];
    expect(ucad_config_save_global(&shell, &drawing, explicit_path, status, sizeof status) == 1 &&
               strcmp(status, "Saved global_settings.json") == 0 && drawing.modified,
           "global settings save");
#ifndef _WIN32
    struct stat st;
    expect(stat(explicit_path, &st) == 0 && (st.st_mode & 0777) == 0600, "global settings are private to the user");
#endif
    char body[8192];
    expect(read_text(explicit_path, body, sizeof body) && strstr(body, "\"version\": 1") &&
               strstr(body, "\"auth\": {}") && strstr(body, "\"pattern\": \"ANSI32\"") &&
               strstr(body, "\"layer\": \"DIMS\"") && strstr(body, "\"color\": 5") &&
               strstr(body, "\"linetype\": \"DASHED\"") && strstr(body, "\"lineweight\": 25") &&
               strstr(body, "\"units\": true") && strstr(body, "\"xy_location\": false") &&
               strstr(body, "\"zoom_percentage\": true") &&
               strstr(body, "\"snap_status\": false") && strstr(body, "\"graphics_api\": true") &&
               strstr(body, "\"fps\": false"),
           "global settings json");

    UcadShell loaded;
    UcadDrawing back;
    ucad_shell_init(&loaded);
    ucad_drawing_init(&back);
    expect(ucad_config_load(&loaded, &back, explicit_path, 1) == 1 && !back.modified, "settings reload leaves modified clear");
    expect(loaded.grid_intensity == 0 && loaded.menu_opacity == 40, "grid 0 and dropdown transparency 40 reload");
    expect(loaded.status_show[UCAD_STATUS_UNITS] && !loaded.status_show[UCAD_STATUS_XY] &&
               loaded.status_show[UCAD_STATUS_ZOOM] && !loaded.status_show[UCAD_STATUS_SNAP] &&
               loaded.status_show[UCAD_STATUS_API] && !loaded.status_show[UCAD_STATUS_FPS],
           "status readouts reload");
    expect(back.lunits == 4 && back.luprec == 1 && back.aunits == 3 && back.auprec == 2 && back.insunits == 21 &&
               back.angdir == 1 && back.lightingunits == 2 && near(back.angbase, drawing.angbase),
           "drawing units reload");
    expect(strcmp(back.hatch_pattern, "ANSI32") == 0 && near(back.hatch_scale, 2.5) && near(back.hatch_angle, 45.0) &&
               back.hatch_bg == 5 && back.hatch_trans == 30 && back.hatch_assoc == 0 && back.hatch_island == 0 &&
               back.hatch_order == 1 && near(back.hatch_gap, 0.25),
           "hatch defaults reload");
    expect(near(back.dim_height, 2.5) && near(back.dim_arrow, 0.5) && near(back.dim_exo, 0.1) &&
               strcmp(back.dimlayer, "DIMS") == 0,
           "dimension defaults reload");
    expect(back.line_color == 5 && back.line_weight == 25 && near(back.line_ltscale, 2.0) &&
               back.line_ltype == ucad_ltype_find(&back, "DASHED") && back.line_ltype >= 0,
           "line defaults reload");
    ucad_drawing_free(&back);

    ucad_shell_init(&loaded);
    ucad_drawing_init(&back);
    expect(ucad_config_load(&loaded, &back, explicit_path, 0) == 1 && loaded.grid_intensity == 0 &&
               !loaded.status_show[UCAD_STATUS_FPS] && back.lunits == 2 &&
               strcmp(back.hatch_pattern, "ANSI31") == 0 && strcmp(back.dimlayer, ".") == 0 &&
               back.line_color == 256 && back.line_ltype == -1,
           "a loaded drawing keeps its own units hatch line and dimensions");
    ucad_drawing_free(&back);

    expect(write_text(version_path, "{\"version\": 2, \"settings\": {\"grid_intensity\": 1, \"dropdown_transparency\": 1}}\n"),
           "write a future settings version");
    ucad_shell_init(&loaded);
    expect(ucad_config_load(&loaded, NULL, version_path, 0) == -1 && loaded.grid_intensity == 100,
           "a different settings version is left unread");
    expect(ucad_config_load(&loaded, NULL, missing_path, 0) == 0 && loaded.grid_intensity == 100,
           "a missing settings file keeps the defaults");
    expect(write_text(partial_path, "{\"version\": 1, \"settings\": {\"grid_intensity\": 200, \"dropdown_transparency\": 40}}\n"),
           "write an out-of-range grid");
    ucad_shell_init(&loaded);
    expect(ucad_config_load(&loaded, NULL, partial_path, 0) == 1 && loaded.grid_intensity == 100 &&
               loaded.menu_opacity == 40,
           "an out-of-range grid is ignored");
    expect(write_text(partial_path, "{\"version\": 1, \"status\": {\"fps\": false, \"zoom_percentage\": \"no\"}}\n"),
           "write a partial status block");
    loaded.status_show[UCAD_STATUS_ZOOM] = 0;
    expect(ucad_config_load(&loaded, NULL, partial_path, 0) == 1 && !loaded.status_show[UCAD_STATUS_FPS] &&
               !loaded.status_show[UCAD_STATUS_ZOOM] && loaded.status_show[UCAD_STATUS_XY] &&
               loaded.status_show[UCAD_STATUS_UNITS],
           "a bad status value is skipped and a missing readout stays");
    expect(write_text(override_path, "{\"version\": 1, \"units\": {\"length_type\": 2}, \"dimensions\": {\"units\": 5}}\n"),
           "write diverging unit fields");
    ucad_drawing_init(&back);
    expect(ucad_config_load(NULL, &back, override_path, 1) == 1 && back.lunits == 5 && !back.modified,
           "dimensions units is the same length type and wins");
    ucad_drawing_free(&back);

    expect(write_text(auth_path, "{\n  \"version\": 1,\n  \"auth\": {\"token\": \"secret-hash\"}\n}\n"),
           "write a home auth object");
    shell.grid_intensity = 15;
    expect(ucad_config_save_global(&shell, &drawing, auth_path, status, sizeof status) == 1 &&
               read_text(auth_path, body, sizeof body) && strstr(body, "\"token\": \"secret-hash\"") &&
               strstr(body, "\"grid_intensity\": 15"),
           "saving global settings keeps the auth object");
    expect(write_text(garbage_path, "{"), "write a broken settings file");
    expect(ucad_config_save_global(&shell, &drawing, garbage_path, status, sizeof status) == 1 &&
               ucad_config_load(&loaded, NULL, garbage_path, 0) == 1,
           "a broken global file is replaced");

    const char *seed =
        "{\n"
        "  \"version\": 1,\n"
        "  \"project\": {\n"
        "    \"name\": \"wrong\",\n"
        "    \"files\": [\"keep/one.dxf\"],\n"
        "    \"repository\": {\"host\": \"github\"}\n"
        "  },\n"
        "  \"settings\": {\"grid_intensity\": 3, \"dropdown_transparency\": 95},\n"
        "  \"units\": {\"length_type\": 2, \"length_precision\": 4, \"angle_type\": 0, "
        "\"angle_precision\": 0, \"insertion_scale\": 0, \"base_angle\": 0, "
        "\"angle_direction\": 0, \"lighting\": 0},\n"
        "  \"hatch\": {\"pattern\": \"ANSI31\", \"scale\": 1, \"angle\": 0, \"alt_color\": -1, "
        "\"transparency\": 0, \"associative\": true, \"island\": true, \"draw_order\": 3, \"gap\": 0},\n"
        "  \"dimensions\": {\"text_height\": 1, \"arrow_size\": 1, \"extension_offset\": 0.35, "
        "\"units\": 2, \"layer\": \".\"}\n"
        "}\n";
    expect(write_text(alpha, seed) && write_text(zeta, "zeta-marker\n") && write_text(bad_file, "{"),
           "seed project files");
    char zeta_before[64];
    char alpha_before[8192];
    expect(read_text(zeta, zeta_before, sizeof zeta_before) && read_text(alpha, alpha_before, sizeof alpha_before),
           "read the seeded project");

    shell.grid_intensity = 12;
    shell.menu_opacity = 40;
    int path_n = snprintf(drawing.path, sizeof drawing.path, "%s/floor.dxf", plans);
    expect(path_n > 0 && (size_t)path_n < sizeof drawing.path, "nested drawing path fits");
    expect(ucad_config_save_project(&shell, &drawing, status, sizeof status) == 0 &&
               strcmp(status, "Drawing not associated with a product") == 0 &&
               read_text(alpha, body, sizeof body) && strcmp(body, alpha_before) == 0,
           "a drawing in a subfolder is not a project yet");
    path_n = snprintf(drawing.path, sizeof drawing.path, "%s/floor.dxf", orphan);
    expect(path_n > 0 && (size_t)path_n < sizeof drawing.path &&
               ucad_config_save_project(&shell, &drawing, status, sizeof status) == 0 &&
               strcmp(status, "Drawing not associated with a product") == 0,
           "no project file reports the product error");
    path_n = snprintf(drawing.path, sizeof drawing.path, "%s/floor.dxf", bad);
    expect(path_n > 0 && (size_t)path_n < sizeof drawing.path &&
               ucad_config_save_project(&shell, &drawing, status, sizeof status) == 0 &&
               strcmp(status, "Cannot read project") == 0 && read_text(bad_file, body, sizeof body) &&
               strcmp(body, "{") == 0,
           "a broken project file is left in place");
    submit_text(&shell, &view, &tune, &drawing, "spl");
    expect(strcmp(shell.status, "Cannot read project") == 0 && strcmp(drawing.hatch_pattern, "ANSI32") == 0 &&
               !shell.project_settings && read_text(bad_file, body, sizeof body) && strcmp(body, "{") == 0,
           "a broken project file is not applied");
    path_n = snprintf(drawing.path, sizeof drawing.path, "%s/floor.dxf", orphan);
    expect(path_n > 0 && (size_t)path_n < sizeof drawing.path, "orphan drawing path fits");
    submit_text(&shell, &view, &tune, &drawing, "spl extra");
    expect(strcmp(shell.status, "Drawing not associated with a product") == 0 &&
               strcmp(drawing.hatch_pattern, "ANSI32") == 0 && !shell.project_settings,
           "loading without a project reports the product error");

    path_n = snprintf(drawing.path, sizeof drawing.path, "%s/floor.dxf", job);
    expect(path_n > 0 && (size_t)path_n < sizeof drawing.path && drawing.modified, "project drawing path fits");
    expect(ucad_config_save_project(&shell, &drawing, status, sizeof status) == 1 &&
               strcmp(status, "Saved alpha_job.uprj") == 0 && drawing.modified,
           "project settings save");
#ifndef _WIN32
    expect(stat(alpha, &st) == 0 && (st.st_mode & 0777) == 0644, "a project file stays shareable");
#endif
    expect(read_text(alpha, body, sizeof body) && strstr(body, "\"alpha_job\"") && strstr(body, "keep/one.dxf") &&
               strstr(body, "floor.dxf") && strstr(body, "\"github\"") && strstr(body, "\"grid_intensity\": 12") &&
               strstr(body, "\"auth\"") == NULL && strstr(body, "wrong") == NULL,
           "the project file keeps files and repository and omits auth");
    const char *floor = strstr(body, "floor.dxf");
    expect(floor && strstr(floor + 9, "floor.dxf") == NULL, "the drawing name is listed once");
    expect(read_text(zeta, body, sizeof body) && strcmp(body, zeta_before) == 0,
           "the later project file is left alone");
    expect(ucad_config_save_project(&shell, &drawing, status, sizeof status) == 1 &&
               read_text(alpha, body, sizeof body),
           "saving the project again");
    floor = strstr(body, "floor.dxf");
    expect(floor && strstr(floor + 9, "floor.dxf") == NULL, "a second save does not duplicate the drawing");
    ucad_shell_init(&loaded);
    ucad_drawing_init(&back);
    expect(ucad_config_load(&loaded, &back, alpha, 1) == 1 && loaded.grid_intensity == 12 &&
               loaded.menu_opacity == 40 && !loaded.status_show[UCAD_STATUS_XY] &&
               loaded.status_show[UCAD_STATUS_ZOOM] && !loaded.status_show[UCAD_STATUS_FPS] &&
               back.lunits == 4 && strcmp(back.hatch_pattern, "ANSI32") == 0,
           "a project file reloads the shared settings");
    ucad_drawing_free(&back);

    char saved_home[1024];
    saved_home[0] = 0;
    const char *old_home = getenv("HOME");
    int changed_home = 0;
    if ((!old_home || strlen(old_home) < sizeof saved_home)) {
#ifdef _WIN32
        if (_putenv_s("HOME", root) == 0 && _putenv_s("USERPROFILE", root) == 0) {
            changed_home = 1;
        }
#else
        if (setenv("HOME", root, 1) == 0) {
            changed_home = 1;
        }
#endif
        if (changed_home && old_home) {
            snprintf(saved_home, sizeof saved_home, "%s", old_home);
        }
    }
    if (changed_home) {
        char home_file[768];
        expect(join_test(home_file, sizeof home_file, root, ".ucad/global_settings.json"), "home settings path fits");
        ucad_shell_init(&shell);
        submit_text(&shell, &view, &tune, &drawing, "line");
        submit_text(&shell, &view, &tune, &drawing, "sgs");
        submit_text(&shell, &view, &tune, &drawing, "sgl");
        submit_text(&shell, &view, &tune, &drawing, "sps");
        submit_text(&shell, &view, &tune, &drawing, "spl");
        FILE *early = fopen(home_file, "rb");
        expect(shell.draw_mode == UCAD_DRAW_LINE && strcmp(shell.status, "Point or option keyword required.") == 0 &&
                   early == NULL,
               "settings aliases during line stay point keywords");
        if (early) {
            fclose(early);
        }
        ucad_shell_init(&shell);
        UcadDrawing scratch;
        ucad_drawing_init(&scratch);
        ucad_hatch_set_pattern(&scratch, "SOLID");
        scratch.lunits = 4;
        scratch.modified = 1;
        shell.status_show[UCAD_STATUS_FPS] = 0;
        submit_text(&shell, &view, &tune, &scratch, "sgl");
        expect(strcmp(shell.status, "Loaded global_settings.json") == 0 &&
                   strcmp(scratch.hatch_pattern, "ANSI31") == 0 && scratch.lunits == 2 && scratch.modified &&
                   scratch.line_color == 256 && shell.status_show[UCAD_STATUS_FPS],
               "a missing home file restores startup settings");
        ucad_drawing_free(&scratch);
        ucad_shell_init(&shell);
        submit_text(&shell, &view, &tune, &drawing, "sgs extra");
        expect(strcmp(shell.status, "Saved global_settings.json") == 0, "sgs writes the home settings file");
#ifndef _WIN32
        expect(stat(home_file, &st) == 0 && (st.st_mode & 0777) == 0600, "the home settings file is private");
#endif
        submit_text(&shell, &view, &tune, &drawing, "SGS");
        expect(strcmp(shell.status, "Saved global_settings.json") == 0, "SGS is the same command");
        drawing.modified = 1;
        ucad_hatch_set_pattern(&drawing, "SOLID");
        ucad_shell_show_dim(&shell);
        submit_text(&shell, &view, &tune, &drawing, "sgl");
        expect(strcmp(shell.status, "Loaded global_settings.json") == 0 &&
                   strcmp(drawing.hatch_pattern, "ANSI32") == 0 && drawing.modified && drawing.line_color == 5 &&
                   !shell.project_settings && ucad_shell_card_shown(&shell, UCAD_CARD_DIM),
               "sgl reloads the home hatch and leaves the dimensions card open");
        ucad_hatch_set_pattern(&drawing, "SOLID");
        submit_text(&shell, &view, &tune, &drawing, "sgs");
        expect(strcmp(shell.status, "Saved global_settings.json") == 0 && read_text(home_file, body, sizeof body) &&
                   strstr(body, "\"pattern\": \"SOLID\""),
               "sgs stores the new hatch in the home file");
        ucad_hatch_set_pattern(&drawing, "ANGLE");
        shell.status_show[UCAD_STATUS_FPS] = 0;
        shell.status_show[UCAD_STATUS_XY] = 0;
        submit_text(&shell, &view, &tune, &drawing, "sps");
        expect(strcmp(shell.status, "Saved alpha_job.uprj") == 0 && read_text(alpha, body, sizeof body) &&
                   strstr(body, "\"pattern\": \"ANGLE\"") && strstr(body, "\"alpha_job\"") &&
                   read_text(home_file, body, sizeof body) && strstr(body, "\"pattern\": \"SOLID\""),
               "sps stores the project hatch and leaves the home file");
        ucad_hatch_set_pattern(&drawing, "ANSI37");
        ucad_units_set_lunits(&drawing, 1);
        ucad_line_set_color(&drawing, 1);
        ucad_shell_show_units(&shell);
        expect(ucad_shell_card_shown(&shell, UCAD_CARD_UNITS) && ucad_shell_card_shown(&shell, UCAD_CARD_DIM),
               "units and dimensions are open");
        submit_text(&shell, &view, &tune, &drawing, "spl");
        expect(strcmp(shell.status, "Loaded alpha_job.uprj") == 0 && shell.project_settings &&
                   strcmp(drawing.hatch_pattern, "ANGLE") == 0 && drawing.lunits == 4 && drawing.line_color == 5 &&
                   drawing.modified && !shell.status_show[UCAD_STATUS_FPS] && !shell.status_show[UCAD_STATUS_XY] &&
                   ucad_shell_card_shown(&shell, UCAD_CARD_DIM),
               "spl applies the project over the live settings");
        drawing.modified = 1;
        ucad_hatch_set_pattern(&drawing, "ANSI37");
        ucad_units_set_lunits(&drawing, 1);
        ucad_line_set_color(&drawing, 1);
        expect(ucad_config_close_project(&shell, &drawing) == 1 && !shell.project_settings &&
                   strcmp(drawing.hatch_pattern, "SOLID") == 0 && drawing.lunits == 4 && drawing.line_color == 5 &&
                   drawing.modified && shell.status_show[UCAD_STATUS_FPS] && shell.status_show[UCAD_STATUS_XY] &&
                   !ucad_shell_card_shown(&shell, UCAD_CARD_DIM) &&
                   ucad_shell_card_shown(&shell, UCAD_CARD_UNITS) && ucad_config_close_project(&shell, &drawing) == 0,
               "closing the project resumes global settings and closes dimensions");
        submit_text(&shell, &view, &tune, &drawing, "spl");
        ucad_units_set_lunits(&drawing, 1);
        ucad_line_set_color(&drawing, 1);
        char project_before[8192];
        expect(shell.project_settings && read_text(alpha, project_before, sizeof project_before),
               "the project file is readable before sgs");
        submit_text(&shell, &view, &tune, &drawing, "sgs");
        expect(strcmp(shell.status, "Saved global_settings.json") == 0 && shell.project_settings &&
                   read_text(alpha, body, sizeof body) && strcmp(body, project_before) == 0 &&
                   read_text(home_file, body, sizeof body) && strstr(body, "\"length_type\": 1") &&
                   strstr(body, "\"color\": 1"),
               "sgs writes units and line properties to the home file only");
        char global_after[8192];
        expect(read_text(home_file, global_after, sizeof global_after), "the home file is readable before sps");
        submit_text(&shell, &view, &tune, &drawing, "sps");
        expect(strcmp(shell.status, "Saved alpha_job.uprj") == 0 && shell.project_settings &&
                   read_text(alpha, body, sizeof body) && strstr(body, "\"length_type\": 1") &&
                   strstr(body, "\"color\": 1") && read_text(home_file, body, sizeof body) &&
                   strcmp(body, global_after) == 0,
               "sps writes those changes to the project and leaves the home file");
        if (saved_home[0]) {
#ifdef _WIN32
            _putenv_s("HOME", saved_home);
            _putenv_s("USERPROFILE", saved_home);
#else
            setenv("HOME", saved_home, 1);
#endif
        } else {
#ifdef _WIN32
            _putenv_s("HOME", "");
            _putenv_s("USERPROFILE", "");
#else
            unsetenv("HOME");
#endif
        }
        changed_home = 0;
    }
    expect(!changed_home, "the home directory is restored");

    if (!dir_has_uprj(".")) {
        drawing.path[0] = 0;
        expect(ucad_config_save_project(&shell, &drawing, status, sizeof status) == 0 &&
                   strcmp(status, "Drawing not associated with a product") == 0,
               "a drawing with no path uses the working directory");
    }

    ucad_drawing_free(&drawing);
    remove(explicit_path);
    remove(auth_path);
    remove(version_path);
    remove(partial_path);
    remove(override_path);
    remove(garbage_path);
    remove(alpha);
    remove(zeta);
    remove(bad_file);
    char home_dir[768];
    char home_file[768];
    char tmp_file[800];
    if (join_test(home_dir, sizeof home_dir, root, ".ucad") &&
        join_test(home_file, sizeof home_file, home_dir, "global_settings.json")) {
        snprintf(tmp_file, sizeof tmp_file, "%s.tmp", home_file);
        remove(tmp_file);
        remove(home_file);
        remove_dir(home_dir);
    }
    snprintf(tmp_file, sizeof tmp_file, "%s.tmp", alpha);
    remove(tmp_file);
    remove_dir(plans);
    remove_dir(job);
    remove_dir(orphan);
    remove_dir(bad);
    remove_dir(root);
}

static const UcadEntity *nth_text(const UcadDrawing *drawing, int nth)
{
    if (!drawing) {
        return NULL;
    }
    int seen = 0;
    for (int i = 0; i < drawing->ent_count; i++) {
        if (drawing->entities[i].kind != UCAD_ENT_TEXT || drawing->entities[i].block_owned) {
            continue;
        }
        if (seen == nth) {
            return &drawing->entities[i];
        }
        seen++;
    }
    return NULL;
}

static const char *nth_text_string(const UcadDrawing *drawing, const UcadEntity *entity)
{
    if (!drawing || !entity || !drawing->strings || entity->text0 < 0) {
        return "";
    }
    return drawing->strings + entity->text0;
}

static int text_card_open(const UcadShell *shell)
{
    if (!shell) {
        return 0;
    }
    for (int i = 0; i < shell->card_count; i++) {
        if (shell->cards[i] == UCAD_CARD_TEXT) {
            return 1;
        }
    }
    return 0;
}

static void commit_text_field(UcadShell *shell, UcadDrawing *drawing, int part, const char *text)
{
    UcadPanelHit hit;
    memset(&hit, 0, sizeof hit);
    hit.part = part;
    ucad_text_click(shell, drawing, &hit);
    snprintf(shell->text_text, sizeof shell->text_text, "%s", text ? text : "");
    shell->text_len = (int)strlen(shell->text_text);
    shell->text_caret = shell->text_len;
    ucad_text_input(shell, drawing, UCAD_KEY_RETURN, 0, 0);
}

static void pick_text_choice(UcadShell *shell, UcadDrawing *drawing, int part, int value)
{
    UcadPanelHit hit;
    memset(&hit, 0, sizeof hit);
    hit.part = part;
    ucad_text_click(shell, drawing, &hit);
    memset(&hit, 0, sizeof hit);
    hit.part = UCAD_TEXT_CHOICE;
    hit.value = value;
    ucad_text_click(shell, drawing, &hit);
}

static void test_text(void)
{
    UcadTuning tune;
    ucad_tuning_default(&tune);
    tune.smooth_tau_sec = 0.0;
    UcadView view;
    ucad_view_init(&view, 16.0);
    UcadShell shell;
    ucad_shell_init(&shell);
    UcadDrawing drawing;
    ucad_drawing_init(&drawing);

    expect(drawing.text_style == -1 && near(drawing.text_height, 1.0) && near(drawing.text_rotation, 0.0) &&
               drawing.text_align_h == 0 && drawing.text_align_v == 0 && near(drawing.text_width, 0.0) &&
               !drawing.modified,
           "a new drawing starts with standard text defaults");
    expect((shell.text_open & UCAD_TEXT_OPEN_APPEAR) && (shell.text_open & UCAD_TEXT_OPEN_MULTI),
           "text sections start open");
    expect(ucad_text_row_count(UCAD_TEXT_OPEN_APPEAR | UCAD_TEXT_OPEN_MULTI) == 8, "both text sections show eight rows");
    expect(ucad_text_row_count(0) == 3, "folded text shows the title and two sections");
    expect(ucad_text_row_kind(UCAD_TEXT_OPEN_APPEAR | UCAD_TEXT_OPEN_MULTI, 2) == UCAD_TEXT_STYLE &&
               ucad_text_row_kind(UCAD_TEXT_OPEN_APPEAR | UCAD_TEXT_OPEN_MULTI, 3) == UCAD_TEXT_HEIGHT &&
               ucad_text_row_kind(UCAD_TEXT_OPEN_APPEAR | UCAD_TEXT_OPEN_MULTI, 5) == UCAD_TEXT_JUST &&
               ucad_text_row_kind(UCAD_TEXT_OPEN_APPEAR | UCAD_TEXT_OPEN_MULTI, 7) == UCAD_TEXT_WIDTH,
           "text rows follow style, height, justification, and width");
    expect(!ucad_text_set_height(&drawing, 0.0) && !ucad_text_set_height(&drawing, -1.0) &&
               ucad_text_set_height(&drawing, 2.5) && near(drawing.text_height, 2.5) && !drawing.modified,
           "height must be positive and does not mark the drawing");
    expect(!ucad_text_set_width(&drawing, -0.1) && ucad_text_set_width(&drawing, 4.0) && near(drawing.text_width, 4.0) &&
               ucad_text_set_rotation(&drawing, -15.0) && near(drawing.text_rotation, -15.0) &&
               ucad_text_set_just(&drawing, 1, 0) && drawing.text_align_h == 1 && drawing.text_align_v == 0 &&
               !ucad_text_set_just(&drawing, 3, 0) && !drawing.modified,
           "width, rotation, and justification stay off the modified flag");
    ucad_text_reset(&drawing);
    expect(drawing.text_style == -1 && near(drawing.text_height, 1.0) && near(drawing.text_width, 0.0) &&
               !drawing.modified,
           "resetting text defaults leaves the drawing unmarked");
    expect(ucad_text_choice_count(&drawing, UCAD_TEXT_MENU_STYLE) == 1 &&
               ucad_text_choice_count(&drawing, UCAD_TEXT_MENU_JUST) == 9,
           "an empty style table still offers standard and nine justifications");
    char choice[32];
    ucad_text_choice_text(&drawing, UCAD_TEXT_MENU_STYLE, 0, choice, sizeof choice);
    expect(strcmp(choice, "STANDARD") == 0 && ucad_text_set_style(&drawing, 0) && drawing.text_style == -1,
           "the only style choice on an empty table is standard");

    UcadStyle *fixed = (UcadStyle *)calloc(1, sizeof *fixed);
    expect(fixed != NULL, "fixed style storage");
    if (fixed) {
        snprintf(fixed->name, sizeof fixed->name, "FIXED");
        fixed->height = 2.5;
        fixed->width = 1.0;
        drawing.styles = fixed;
        drawing.style_count = 1;
        drawing.style_cap = 1;
        expect(ucad_text_set_style(&drawing, 0) && drawing.text_style == 0 && ucad_text_height_fixed(&drawing) &&
                   near(ucad_text_place_height(&drawing), 2.5) && !drawing.modified,
               "a style with a fixed height supplies the placed height");
        UcadPanelHit height_hit;
        memset(&height_hit, 0, sizeof height_hit);
        height_hit.part = UCAD_TEXT_HEIGHT;
        ucad_text_click(&shell, &drawing, &height_hit);
        expect(strcmp(shell.status, "Style height is fixed") == 0 && shell.text_edit == 0 &&
                   near(drawing.text_height, 1.0),
               "a click on height reports that the style height is fixed");
        submit_text(&shell, &view, &tune, &drawing, "text 0,0 Tall");
        submit_text(&shell, &view, &tune, &drawing, "");
        const UcadEntity *tall = nth_text(&drawing, 0);
        expect(tall && near(tall->u0, 2.5) && strcmp(nth_text_string(&drawing, tall), "Tall") == 0 &&
                   drawing.modified,
               "placed text uses the fixed style height");
    }

    ucad_shell_init(&shell);
    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    submit_text(&shell, &view, &tune, &drawing, "text");
    expect(shell.card_count == 1 && shell.cards[0] == UCAD_CARD_TEXT && shell.text_phase == UCAD_TEXT_PHASE_START &&
               strcmp(shell.status, "Specify start point of text or [Justify/Align/Fit]:") == 0,
           "text opens the card and asks for a start point");
    submit_text(&shell, &view, &tune, &drawing, "");
    expect(strcmp(shell.status, "Ready") == 0 && shell.text_phase == 0 && count_kind(&drawing, UCAD_ENT_TEXT) == 0 &&
               !drawing.modified,
           "a blank line before any text ends ready");

    ucad_shell_init(&shell);
    submit_text(&shell, &view, &tune, &drawing, "text 0,0 First");
    const UcadEntity *first = nth_text(&drawing, 0);
    expect(first && near(first->x, 0.0) && near(first->y, 0.0) && first->align_h == 0 && first->align_v == 0 &&
               (first->flags & UCAD_TEXT_MTEXT) == 0 && strcmp(nth_text_string(&drawing, first), "First") == 0 &&
               shell.text_phase == UCAD_TEXT_PHASE_LINE && strcmp(shell.status, "Enter text:") == 0,
           "one line places a single text entity and stays in the command");
    submit_text(&shell, &view, &tune, &drawing, "Second");
    const UcadEntity *second = nth_text(&drawing, 1);
    expect(second && near(second->x, 0.0) && near(second->y, -5.0 / 3.0) &&
               strcmp(nth_text_string(&drawing, second), "Second") == 0 && count_kind(&drawing, UCAD_ENT_TEXT) == 2,
           "the next line steps down by height times 5/3");
    submit_text(&shell, &view, &tune, &drawing, "");
    expect(strcmp(shell.status, "Text") == 0 && shell.text_phase == 0 && drawing.modified,
           "a blank line ends text after a line was placed");

    ucad_shell_init(&shell);
    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    ucad_text_set_rotation(&drawing, 90.0);
    submit_text(&shell, &view, &tune, &drawing, "text 0,0 A");
    submit_text(&shell, &view, &tune, &drawing, "B");
    submit_text(&shell, &view, &tune, &drawing, "");
    second = nth_text(&drawing, 1);
    expect(second && near(second->x, 5.0 / 3.0) && near(second->y, 0.0) && near(second->u1, 90.0),
           "a 90 degree rotation steps the next line along +X");

    ucad_shell_init(&shell);
    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    submit_text(&shell, &view, &tune, &drawing, "text 0,0 Hello there");
    first = nth_text(&drawing, 0);
    expect(first && strcmp(nth_text_string(&drawing, first), "Hello there") == 0, "spaces stay inside the text line");
    submit_text(&shell, &view, &tune, &drawing, "");

    ucad_shell_init(&shell);
    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    submit_text(&shell, &view, &tune, &drawing, "text 0,0");
    submit_text(&shell, &view, &tune, &drawing, "osnap");
    first = nth_text(&drawing, 0);
    expect(first && strcmp(nth_text_string(&drawing, first), "osnap") == 0 &&
               shell.text_phase == UCAD_TEXT_PHASE_LINE && strcmp(shell.status, "Enter text:") == 0 &&
               shell.card_count == 1 && shell.cards[0] == UCAD_CARD_TEXT,
           "osnap typed as text is the string, not the snap command");
    submit_text(&shell, &view, &tune, &drawing, "");

    ucad_shell_init(&shell);
    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    submit_text(&shell, &view, &tune, &drawing, "text j mc");
    expect(shell.text_phase == UCAD_TEXT_PHASE_START && drawing.text_align_h == 1 && drawing.text_align_v == 2 &&
               shell.text_fit == 0 && !drawing.modified &&
               strcmp(shell.status, "Specify start point of text or [Justify/Align/Fit]:") == 0,
           "justify middle center updates the drawing and returns to the start point");
    submit_text(&shell, &view, &tune, &drawing, "3,4 Hi");
    submit_text(&shell, &view, &tune, &drawing, "");
    first = nth_text(&drawing, 0);
    expect(first && near(first->x, 3.0) && near(first->y, 4.0) && near(first->x2, 3.0) && near(first->y2, 4.0) &&
               first->align_h == 1 && first->align_v == 2 && strcmp(nth_text_string(&drawing, first), "Hi") == 0,
           "a non-left justification stores the picked point as the alignment point");

    ucad_shell_init(&shell);
    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    submit_text(&shell, &view, &tune, &drawing, "text j foo");
    expect(strcmp(shell.status, "Unknown justification") == 0 && shell.text_phase == UCAD_TEXT_PHASE_JUST &&
               drawing.text_align_h == 0 && drawing.text_align_v == 0,
           "an unknown justification stays on that prompt");
    ucad_shell_key(&shell, UCAD_KEY_ESCAPE, 1);
    expect(strcmp(shell.status, "*Cancel*") == 0 && shell.text_phase == 0, "escape cancels text");

    ucad_shell_init(&shell);
    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    submit_text(&shell, &view, &tune, &drawing, "text a 0,0 10,0 One");
    submit_text(&shell, &view, &tune, &drawing, "Two");
    submit_text(&shell, &view, &tune, &drawing, "");
    first = nth_text(&drawing, 0);
    second = nth_text(&drawing, 1);
    expect(first && second && first->align_h == 3 && first->align_v == 0 && near(first->x, 0.0) &&
               near(first->y, 0.0) && near(first->x2, 10.0) && near(first->y2, 0.0) && near(second->x, 0.0) &&
               near(second->y, -5.0 / 3.0) && near(second->x2, 10.0) && near(second->y2, -5.0 / 3.0) &&
               drawing.text_align_h == 0 && drawing.text_align_v == 0 && strcmp(shell.status, "Text") == 0,
           "aligned text uses the two endpoints and does not change the card justification");

    ucad_shell_init(&shell);
    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    submit_text(&shell, &view, &tune, &drawing, "text a 1,1 1,1");
    expect(strcmp(shell.status, "Points are coincident.") == 0 && shell.text_phase == UCAD_TEXT_PHASE_SECOND,
           "coincident align points stay on the second prompt");
    ucad_shell_key(&shell, UCAD_KEY_ESCAPE, 1);

    ucad_shell_init(&shell);
    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    submit_text(&shell, &view, &tune, &drawing, "text f 0,0 6,0 Fit");
    submit_text(&shell, &view, &tune, &drawing, "");
    first = nth_text(&drawing, 0);
    expect(first && first->align_h == 5 && first->align_v == 0 && near(first->x2, 6.0) &&
               strcmp(nth_text_string(&drawing, first), "Fit") == 0 && strcmp(shell.status, "Text") == 0,
           "fit text uses the two baseline endpoints");

    ucad_shell_init(&shell);
    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    expect(ucad_text_set_width(&drawing, 4.5) && !drawing.modified, "mtext width is a drawing default");
    submit_text(&shell, &view, &tune, &drawing, "mtext 1,2");
    expect(shell.card_count == 1 && shell.cards[0] == UCAD_CARD_TEXT && shell.text_phase == UCAD_TEXT_PHASE_BODY &&
               strcmp(shell.status, "Enter text:") == 0,
           "mtext asks for lines after the insertion point");
    submit_text(&shell, &view, &tune, &drawing, "Hello");
    submit_text(&shell, &view, &tune, &drawing, "there");
    expect(count_kind(&drawing, UCAD_ENT_TEXT) == 0 && shell.text_phase == UCAD_TEXT_PHASE_BODY,
           "mtext holds the lines until a blank enter");
    submit_text(&shell, &view, &tune, &drawing, "");
    first = nth_text(&drawing, 0);
    expect(count_kind(&drawing, UCAD_ENT_TEXT) == 1 && first && (first->flags & UCAD_TEXT_MTEXT) &&
               near(first->x, 1.0) && near(first->y, 2.0) && near(first->u0, 1.0) && near(first->u2, 4.5) &&
               strcmp(nth_text_string(&drawing, first), "Hello\nthere") == 0 && strcmp(shell.status, "Text") == 0,
           "mtext places one entity with a newline and the card width");
    double minx = 0.0;
    double miny = 0.0;
    double maxx = 0.0;
    double maxy = 0.0;
    expect(ucad_drawing_bounds(&drawing, &minx, &miny, &maxx, &maxy) && miny < 2.0 - 1.0,
           "a second mtext line extends below the first baseline");

    char error[128];
    int unwritten = -1;
    expect(ucad_dxf_save(&drawing, "/tmp/ucad-text-out.dxf", &unwritten, error, sizeof error) && unwritten == 0,
           "save mtext");
    UcadDrawing loaded;
    ucad_drawing_init(&loaded);
    expect(ucad_dxf_load(&loaded, "/tmp/ucad-text-out.dxf", error, sizeof error), "reload mtext");
    first = nth_text(&loaded, 0);
    expect(count_kind(&loaded, UCAD_ENT_TEXT) == 1 && first && (first->flags & UCAD_TEXT_MTEXT) &&
               near(first->u2, 4.5) && strcmp(nth_text_string(&loaded, first), "Hello\nthere") == 0,
           "mtext round-trips the paragraph break and group 41 width");
    ucad_drawing_free(&loaded);
    remove("/tmp/ucad-text-out.dxf");

    ucad_shell_init(&shell);
    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    submit_text(&shell, &view, &tune, &drawing, "mtext 0,0");
    submit_text(&shell, &view, &tune, &drawing, "A");
    submit_text(&shell, &view, &tune, &drawing, "A");
    submit_text(&shell, &view, &tune, &drawing, "");
    expect(ucad_drawing_bounds(&drawing, &minx, &miny, &maxx, &maxy) && miny < -1.0,
           "two mtext lines of height 1 reach below -1");

    ucad_shell_init(&shell);
    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    double aa_w = (double)ucad_text_width("AA", 1.0f) / 8.0;
    double full_w = (double)ucad_text_width("AA AA", 1.0f) / 8.0;
    double wrap_w = aa_w > 0.0 && full_w > aa_w ? (aa_w + full_w) * 0.5 : 2.0;
    expect(ucad_text_set_width(&drawing, wrap_w), "wrap width");
    submit_text(&shell, &view, &tune, &drawing, "mtext 0,0 AA AA");
    submit_text(&shell, &view, &tune, &drawing, "");
    expect(ucad_drawing_bounds(&drawing, &minx, &miny, &maxx, &maxy) && miny < -1.0,
           "mtext wraps AA AA inside the card width");

    ucad_shell_init(&shell);
    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    submit_text(&shell, &view, &tune, &drawing, "line");
    submit_text(&shell, &view, &tune, &drawing, "text");
    expect(shell.draw_mode == UCAD_DRAW_LINE && shell.text_phase == 0 && shell.card_count == 0 &&
               strcmp(shell.status, "Point or option keyword required.") == 0,
           "text during line stays a point keyword");
    submit_text(&shell, &view, &tune, &drawing, "mtext");
    expect(shell.draw_mode == UCAD_DRAW_LINE && shell.text_phase == 0 &&
               strcmp(shell.status, "Point or option keyword required.") == 0,
           "mtext during line stays a point keyword");
    ucad_shell_key(&shell, UCAD_KEY_ESCAPE, 1);

    ucad_shell_init(&shell);
    submit_text(&shell, &view, &tune, NULL, "text");
    expect(strcmp(shell.status, "No drawing") == 0 && shell.text_phase == 0, "text without a drawing reports that");

    ucad_shell_init(&shell);
    ucad_shell_text(&shell, 't');
    ucad_shell_text(&shell, 'e');
    {
        char ghost[80];
        ucad_shell_completion(&shell, &view, &tune, 2.0f, NULL, ghost, sizeof ghost);
        expect(strcmp(ghost, "xt") == 0, "te completes to text");
    }
    ucad_shell_key(&shell, UCAD_KEY_ESCAPE, 1);
    ucad_shell_text(&shell, 'm');
    ucad_shell_text(&shell, 't');
    {
        char ghost[80];
        ucad_shell_completion(&shell, &view, &tune, 2.0f, NULL, ghost, sizeof ghost);
        expect(strcmp(ghost, "ext") == 0, "mt completes to mtext");
    }
    ucad_shell_key(&shell, UCAD_KEY_ESCAPE, 1);
    ucad_shell_text(&shell, 't');
    {
        char ghost[80];
        ucad_shell_completion(&shell, &view, &tune, 2.0f, NULL, ghost, sizeof ghost);
        expect(strcmp(ghost, "rackpad <pan>: ") == 0, "t still completes to trackpad");
    }
    ucad_shell_key(&shell, UCAD_KEY_ESCAPE, 1);

    submit_text(&shell, &view, &tune, &drawing, "help");
    expect(strstr(shell.status, "mtext") == NULL && strlen(shell.status) + 1 < sizeof shell.status,
           "help does not list mtext");

    ucad_shell_init(&shell);
    ucad_shell_show_style(&shell);
    ucad_shell_show_layers(&shell, &drawing);
    ucad_shell_show_units(&shell);
    ucad_shell_show_hatch(&shell);
    submit_text(&shell, &view, &tune, &drawing, "text");
    expect(shell.card_count == 5 && shell.text_phase == UCAD_TEXT_PHASE_START, "text opens with the other cards");
    int saw_text = 0;
    for (int i = 0; i < shell.card_count; i++) {
        if (shell.cards[i] == UCAD_CARD_TEXT) {
            saw_text = 1;
        }
    }
    expect(saw_text, "text does not replace a card that is already open");

    UcadPanelHit edit_hit;
    memset(&edit_hit, 0, sizeof edit_hit);
    edit_hit.part = UCAD_TEXT_WIDTH;
    ucad_shell_init(&shell);
    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    ucad_text_click(&shell, &drawing, &edit_hit);
    expect(shell.text_edit == UCAD_TEXT_WIDTH, "a width click opens the number field");
    shell.text_len = 0;
    shell.text_caret = 0;
    shell.text_text[0] = 0;
    ucad_text_input(&shell, &drawing, 0, '2', 1);
    ucad_text_input(&shell, &drawing, UCAD_KEY_RETURN, 0, 0);
    expect(near(drawing.text_width, 2.0) && shell.text_edit == 0 && !drawing.modified &&
               strcmp(shell.status, "Ready") == 0,
           "committing width stores it and does not mark the drawing");
    edit_hit.part = UCAD_TEXT_HEIGHT;
    ucad_text_click(&shell, &drawing, &edit_hit);
    snprintf(shell.text_text, sizeof shell.text_text, "0");
    shell.text_len = 1;
    shell.text_caret = 1;
    ucad_text_input(&shell, &drawing, UCAD_KEY_RETURN, 0, 0);
    expect(strcmp(shell.status, "Height must be positive") == 0 && shell.text_edit == UCAD_TEXT_HEIGHT &&
               near(drawing.text_height, 1.0),
           "a zero height stays in the field");

    ucad_shell_init(&shell);
    shell.osnap_on = 0;
    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    double hi_w = (double)ucad_text_width("Hi", 1.0f) / 8.0;
    expect(hi_w > 0.4 && ucad_drawing_add_text(&drawing, 0.0, 0.0, 3.0, 4.0, 1.0, 0.0, 0, 0, -1, 0, 0.0, "Hi"),
           "add selectable text");
    drawing.entities[0].color = 5;
    expect(ucad_entity_at(&drawing, hi_w * 0.5, 0.5, 0.0) == 0, "a click inside the text box hits");
    expect(ucad_entity_at(&drawing, hi_w * 0.5, -0.25, 0.0) < 0, "a click below the baseline misses");
    expect(ucad_entity_at(&drawing, hi_w * 0.5, -0.05, 0.1) == 0, "the selection pad reaches just below the baseline");
    drawing.entities[0].u1 = 90.0;
    expect(ucad_entity_at(&drawing, -0.5, 0.2, 0.0) == 0, "rotated text hits the mapped interior");
    expect(ucad_entity_at(&drawing, hi_w * 0.5, 0.5, 0.0) < 0, "rotated text misses the unrotated interior");
    drawing.entities[0].u1 = 0.0;
    ucad_lines_select_box(&drawing, -0.2, -0.2, hi_w + 0.2, 1.2, 0, 0);
    expect(drawing.entities[0].selected, "a window keeps text wholly inside it");
    ucad_selection_clear(&drawing);
    ucad_lines_select_box(&drawing, 0.05, 0.05, hi_w - 0.05, 0.95, 0, 0);
    expect(!drawing.entities[0].selected, "a window inside the letters misses the text");
    ucad_lines_select_box(&drawing, hi_w - 0.05, 0.95, 0.05, 0.05, 1, 0);
    expect(drawing.entities[0].selected, "a crossing box inside the letters selects the text");
    ucad_selection_clear(&drawing);
    ucad_lines_select_box(&drawing, 20.0, 20.0, 22.0, 22.0, 1, 0);
    expect(!drawing.entities[0].selected && ucad_entity_at(&drawing, 20.0, 20.0, 0.0) < 0,
           "a far box and a far click miss the text");
    ucad_layer_set_off(&drawing, 0, 1);
    expect(ucad_entity_at(&drawing, hi_w * 0.5, 0.5, 0.0) < 0, "text on a hidden layer is not selected");
    ucad_layer_set_off(&drawing, 0, 0);
    drawing.entities[0].block_owned = 1;
    expect(ucad_entity_at(&drawing, hi_w * 0.5, 0.5, 0.0) < 0, "block-owned text is not selected");
    drawing.entities[0].block_owned = 0;
    shell.osnap_on = 1;
    shell.grid_on = 0;
    shell.osnap_modes = UCAD_OSNAP_END | UCAD_OSNAP_MID | UCAD_OSNAP_CEN | UCAD_OSNAP_NOD | UCAD_OSNAP_QUA |
                        UCAD_OSNAP_INT | UCAD_OSNAP_PER | UCAD_OSNAP_NEA | UCAD_OSNAP_GCE | UCAD_OSNAP_TAN |
                        UCAD_OSNAP_PAR;
    {
        UcadSnap snap;
        ucad_snap_resolve(&drawing, &shell, 16.0, 0.0, 0.0, 0, hi_w * 0.5, 0.5, &snap);
        expect(snap.use && snap.marker == 0 && near(snap.x, hi_w * 0.5) && near(snap.y, 0.5),
               "text is not an object-snap target");
    }
    shell.osnap_on = 0;
    expect(ucad_entity_select_click(&drawing, hi_w * 0.5, 0.5, 0.0, 0, 1) == 1 && drawing.entities[0].selected &&
               drawing.entities[0].color == 5 && drawing.entities[0].truecolor == -1,
           "a click selects the text and leaves its color");
    {
        double ax = 0.0;
        double ay = 0.0;
        expect(ucad_text_anchor(&drawing, &drawing.entities[0], &ax, &ay) && near(ax, 0.0) && near(ay, 0.0),
               "a left text grip sits on the insertion point");
        UcadLayout layout;
        UcadFrame frame;
        UcadJobs *jobs = ucad_jobs_create(0);
        ucad_layout_build(&layout, 800.0f, 600.0f, 1.0f, 0, 0.0f);
        memset(&frame, 0, sizeof frame);
        expect(jobs != NULL, "text highlight job pool");
        if (jobs) {
            float gx = 0.0f;
            float gy = 0.0f;
            int accent_glyphs = 0;
            ucad_scene_build(&frame, jobs, &view, &layout, &shell, &tune, 0.0, 0.0, 0, 60.0, "test", &drawing);
            for (int i = 0; i < frame.glyph_count; i++) {
                if (same_rgb(frame.glyphs[i].color, 0x007ACC)) {
                    accent_glyphs++;
                }
            }
            screen_point(&view, layout.viewport, 0.0, 0.0, &gx, &gy);
            expect(accent_glyphs > 0 && accent_grip_at(&frame, gx, gy) && drawing.entities[0].color == 5,
                   "selected text is drawn in accent blue with a grip");
            ucad_frame_free(&frame);
            ucad_jobs_destroy(jobs);
        }
    }
    expect(ucad_entities_move(&drawing, 4.0, 1.0) == 1 && near(drawing.entities[0].x, 4.0) &&
               near(drawing.entities[0].y, 1.0) && near(drawing.entities[0].x2, 7.0) &&
               near(drawing.entities[0].y2, 5.0) && drawing.entities[0].color == 5,
           "move shifts the text insertion point and the alignment point");
    expect(ucad_entities_erase(&drawing) == 1 && drawing.entities[0].kind == UCAD_ENT_NONE,
           "erase removes the selected text");

    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    expect(ucad_drawing_add_text(&drawing, 0.0, 0.0, 0.0, 0.0, 1.0, 0.0, 0, 0, -1, 1, 0.0, "Hello\nthere"),
           "add selectable mtext");
    {
        double there_w = (double)ucad_text_width("there", 1.0f) / 8.0;
        double hello_w = (double)ucad_text_width("Hello", 1.0f) / 8.0;
        double wide = hello_w > there_w ? hello_w : there_w;
        expect(there_w > 0.2 && ucad_entity_at(&drawing, there_w * 0.5, -5.0 / 3.0 + 0.5, 0.0) == 0,
               "a click on the second mtext line hits");
        ucad_lines_select_box(&drawing, -0.2, -5.0 / 3.0 - 0.2, wide + 0.2, 1.2, 0, 0);
        expect(drawing.entities[0].selected, "a window keeps both mtext lines");
        ucad_selection_clear(&drawing);
        ucad_lines_select_box(&drawing, -0.2, -0.2, wide + 0.2, 1.2, 0, 0);
        expect(!drawing.entities[0].selected, "a window around the first line misses the second");
        ucad_lines_select_box(&drawing, wide + 0.2, -0.5, -0.2, -2.0, 1, 0);
        expect(drawing.entities[0].selected, "a crossing box meets the second mtext line");
    }

    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    expect(ucad_drawing_add_text(&drawing, 5.0, 5.0, 0.0, 0.0, 1.0, 0.0, 1, 2, -1, 0, 0.0, "Hi"),
           "add middle text");
    {
        double ax = 0.0;
        double ay = 0.0;
        expect(ucad_entity_at(&drawing, -hi_w * 0.25, 0.0, 0.0) == 0, "middle text hits left of its alignment point");
        expect(ucad_text_anchor(&drawing, &drawing.entities[0], &ax, &ay) && near(ax, 0.0) && near(ay, 0.0),
               "middle text puts the grip on the alignment point");
    }

    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    expect(ucad_drawing_add_text(&drawing, 0.0, 0.0, 6.0, 0.0, 1.0, 0.0, 5, 0, -1, 0, 0.0, "Fit"), "add fit text");
    {
        double ax = 0.0;
        double ay = 0.0;
        expect(ucad_entity_at(&drawing, 3.0, 0.5, 0.0) == 0 && ucad_entity_at(&drawing, 7.0, 0.5, 0.0) < 0,
               "fit text hits along the baseline between its endpoints");
        expect(ucad_text_anchor(&drawing, &drawing.entities[0], &ax, &ay) && near(ax, 0.0) && near(ay, 0.0),
               "fit text puts the grip on the first endpoint");
    }

    ucad_shell_init(&shell);
    shell.osnap_on = 0;
    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    {
        UcadViewport viewport = {0.0f, 0.0f, 200.0f, 100.0f};
        double hello_w = (double)ucad_text_width("Hello", 1.0f) / 8.0;
        submit_text(&shell, &view, &tune, &drawing, "text 0,0 Hello");
        submit_text(&shell, &view, &tune, &drawing, "");
        expect(shell.text_phase == 0 && count_kind(&drawing, UCAD_ENT_TEXT) == 1, "the text command ends after a blank line");
        click_world(&shell, &drawing, &view, viewport, hello_w * 0.5, 0.5, 0);
        expect(drawing.entities[0].selected && drawing.entities[0].color == 256, "a click on the letters selects the text");
        click_world(&shell, &drawing, &view, viewport, 30.0, 30.0, 0);
        expect(!drawing.entities[0].selected, "a click off the letters clears the text");
        click_world(&shell, &drawing, &view, viewport, hello_w * 0.5, 0.5, 0);
        submit_text(&shell, &view, &tune, &drawing, "move");
        submit_text(&shell, &view, &tune, &drawing, "0,0");
        submit_text(&shell, &view, &tune, &drawing, "4,1");
        expect(strcmp(shell.status, "Move") == 0 && near(drawing.entities[0].x, 4.0) && near(drawing.entities[0].y, 1.0) &&
                   near(drawing.entities[0].x2, 4.0) && near(drawing.entities[0].y2, 1.0) &&
                   drawing.entities[0].color == 256,
               "move shifts the placed text");
    }

    ucad_shell_init(&shell);
    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    {
        UcadViewport viewport = {0.0f, 0.0f, 400.0f, 300.0f};
        double hi_w = (double)ucad_text_width("Hi", 1.0f) / 8.0;
        double hello_w = (double)ucad_text_width("Hello", 1.0f) / 8.0;
        char shown[32];
        expect(hi_w > 0.4 && hello_w > 0.4 && ucad_drawing_add_line(&drawing, 0.0, 0.0, 10.0, 0.0) &&
                   ucad_drawing_add_text(&drawing, 0.0, 5.0, 0.0, 5.0, 1.0, 0.0, 0, 0, -1, 0, 0.0, "Hi"),
               "add a line and text for the card");
        click_world(&shell, &drawing, &view, viewport, 5.0, 0.0, 0);
        expect(drawing.entities[0].selected && !drawing.entities[1].selected && !text_card_open(&shell),
               "highlighting a line does not open the text card");
        click_world(&shell, &drawing, &view, viewport, hi_w * 0.5, 5.5, 0);
        ucad_text_value_text(&drawing, UCAD_TEXT_HEIGHT, shown, sizeof shown);
        expect(drawing.entities[1].selected && text_card_open(&shell) && shell.panel_open && strcmp(shown, "1") == 0,
               "highlighting text opens the text card on that height");
        ucad_text_value_text(&drawing, UCAD_TEXT_ROT, shown, sizeof shown);
        expect(strcmp(shown, "0") == 0, "the card shows the highlighted rotation");
        drawing.modified = 0;
        commit_text_field(&shell, &drawing, UCAD_TEXT_HEIGHT, "");
        expect(strcmp(shell.status, "Enter a number") == 0 && shell.text_edit == UCAD_TEXT_HEIGHT,
               "an empty height stays in the field");
        ucad_text_input(&shell, &drawing, UCAD_KEY_ESCAPE, 0, 0);
        commit_text_field(&shell, &drawing, UCAD_TEXT_HEIGHT, "0");
        expect(strcmp(shell.status, "Height must be positive") == 0 && shell.text_edit == UCAD_TEXT_HEIGHT &&
                   near(drawing.entities[1].u0, 1.0),
               "a zero height does not change the highlighted text");
        ucad_text_input(&shell, &drawing, UCAD_KEY_ESCAPE, 0, 0);
        commit_text_field(&shell, &drawing, UCAD_TEXT_HEIGHT, "3");
        expect(near(drawing.entities[1].u0, 3.0) && near(drawing.text_height, 1.0) && drawing.modified &&
                   shell.text_edit == 0 && strcmp(shell.status, "Ready") == 0 &&
                   drawing.entities[1].color == 256 && drawing.entities[1].truecolor == -1 &&
                   strcmp(nth_text_string(&drawing, &drawing.entities[1]), "Hi") == 0 &&
                   near(drawing.entities[1].x, 0.0) && near(drawing.entities[1].y, 5.0),
               "enter writes the height onto the highlighted text");
        drawing.modified = 0;
        commit_text_field(&shell, &drawing, UCAD_TEXT_HEIGHT, "3");
        expect(!drawing.modified && near(drawing.entities[1].u0, 3.0), "the same height leaves the drawing unmarked");
        click_world(&shell, &drawing, &view, viewport, 40.0, 40.0, 0);
        ucad_text_value_text(&drawing, UCAD_TEXT_HEIGHT, shown, sizeof shown);
        expect(!drawing.entities[1].selected && text_card_open(&shell) && strcmp(shown, "1") == 0,
               "a click off the text keeps the card and shows the next-text height");
        drawing.modified = 0;
        commit_text_field(&shell, &drawing, UCAD_TEXT_HEIGHT, "4");
        expect(near(drawing.text_height, 4.0) && near(drawing.entities[1].u0, 3.0) && !drawing.modified,
               "with no text highlighted, enter updates the default only");
        expect(ucad_drawing_add_text(&drawing, 20.0, 5.0, 20.0, 5.0, 8.0, 0.0, 0, 0, -1, 0, 0.0, "Yo"),
               "add a second text");
        ucad_selection_clear(&drawing);
        drag_world(&shell, &drawing, &view, viewport, -2.0, 4.0, 80.0, 20.0, 0);
        ucad_text_value_text(&drawing, UCAD_TEXT_HEIGHT, shown, sizeof shown);
        expect(drawing.entities[1].selected && drawing.entities[2].selected && text_card_open(&shell) &&
                   strcmp(shown, "*VARIES*") == 0,
               "a window of unlike text opens the card and shows varies");
        {
            UcadPanelHit hit;
            memset(&hit, 0, sizeof hit);
            hit.part = UCAD_TEXT_HEIGHT;
            ucad_text_click(&shell, &drawing, &hit);
            expect(shell.text_edit == UCAD_TEXT_HEIGHT && shell.text_len == 0, "a varied height starts empty");
        }
        commit_text_field(&shell, &drawing, UCAD_TEXT_HEIGHT, "5");
        ucad_text_value_text(&drawing, UCAD_TEXT_HEIGHT, shown, sizeof shown);
        expect(near(drawing.entities[1].u0, 5.0) && near(drawing.entities[2].u0, 5.0) && near(drawing.text_height, 4.0) &&
                   drawing.modified && strcmp(shown, "5") == 0,
               "enter writes one height onto every highlighted text");
        ucad_selection_clear(&drawing);
        click_world(&shell, &drawing, &view, viewport, hi_w * 0.5, 7.0, 0);
        drawing.modified = 0;
        commit_text_field(&shell, &drawing, UCAD_TEXT_ROT, "90");
        expect(near(drawing.entities[1].u1, 90.0) && near(drawing.entities[2].u1, 0.0) && near(drawing.text_rotation, 0.0) &&
                   near(drawing.entities[1].x, 0.0) && near(drawing.entities[1].y, 5.0) && drawing.modified,
               "enter writes the rotation onto the highlighted text only");
        expect(ucad_drawing_add_text(&drawing, 0.0, -5.0, 0.0, -5.0, 1.0, 0.0, 0, 0, -1, 1, 0.0, "Hello"),
               "add mtext");
        ucad_selection_clear(&drawing);
        click_world(&shell, &drawing, &view, viewport, hello_w * 0.5, -4.5, 0);
        ucad_text_value_text(&drawing, UCAD_TEXT_WIDTH, shown, sizeof shown);
        expect(drawing.entities[3].selected && (drawing.entities[3].flags & UCAD_TEXT_MTEXT) && strcmp(shown, "0") == 0,
               "highlighted mtext shows its width");
        drawing.modified = 0;
        commit_text_field(&shell, &drawing, UCAD_TEXT_WIDTH, "-1");
        expect(strcmp(shell.status, "Width must be 0 or greater") == 0 && near(drawing.entities[3].u2, 0.0),
               "a negative width stays in the field");
        ucad_text_input(&shell, &drawing, UCAD_KEY_ESCAPE, 0, 0);
        commit_text_field(&shell, &drawing, UCAD_TEXT_WIDTH, "6");
        expect(near(drawing.entities[3].u2, 6.0) && near(drawing.text_width, 0.0) && drawing.modified &&
                   strcmp(nth_text_string(&drawing, &drawing.entities[3]), "Hello") == 0,
               "enter writes the width onto the highlighted mtext");
        ucad_selection_clear(&drawing);
        click_world(&shell, &drawing, &view, viewport, -1.0, 6.0, 0);
        drawing.modified = 0;
        commit_text_field(&shell, &drawing, UCAD_TEXT_WIDTH, "2");
        expect(near(drawing.text_width, 2.0) && near(drawing.entities[1].u2, 0.0) && near(drawing.entities[3].u2, 6.0) &&
                   !drawing.modified,
               "width on single-line text updates the next mtext default");
        ucad_selection_clear(&drawing);
        drag_world(&shell, &drawing, &view, viewport, -10.0, -10.0, 12.0, 40.0, 0);
        commit_text_field(&shell, &drawing, UCAD_TEXT_WIDTH, "8");
        expect(drawing.entities[1].selected && drawing.entities[3].selected && near(drawing.entities[3].u2, 8.0) &&
                   near(drawing.entities[1].u2, 0.0) && near(drawing.text_width, 2.0) && drawing.modified,
               "enter writes width onto highlighted mtext and leaves single-line text");
        UcadStyle *styles = calloc(2, sizeof *styles);
        expect(styles != NULL, "style table for highlighted text");
        if (styles) {
            snprintf(styles[0].name, sizeof styles[0].name, "NOTES");
            snprintf(styles[1].name, sizeof styles[1].name, "FIXED");
            styles[1].height = 2.5;
            drawing.styles = styles;
            drawing.style_count = 2;
            drawing.style_cap = 2;
            ucad_selection_clear(&drawing);
            click_world(&shell, &drawing, &view, viewport, -1.0, 6.0, 0);
            drawing.entities[1].style = 1;
            drawing.modified = 0;
            ucad_text_value_text(&drawing, UCAD_TEXT_STYLE, shown, sizeof shown);
            expect(strcmp(shown, "FIXED") == 0 && ucad_text_height_fixed(&drawing) && drawing.text_style == -1,
                   "a highlighted fixed style supplies the height row");
            {
                UcadPanelHit hit;
                memset(&hit, 0, sizeof hit);
                hit.part = UCAD_TEXT_HEIGHT;
                ucad_text_click(&shell, &drawing, &hit);
            }
            expect(strcmp(shell.status, "Style height is fixed") == 0 && shell.text_edit == 0 &&
                       near(drawing.entities[1].u0, 5.0) && !drawing.modified,
                   "height on highlighted fixed-style text does not open");
            pick_text_choice(&shell, &drawing, UCAD_TEXT_STYLE, 0);
            ucad_text_value_text(&drawing, UCAD_TEXT_STYLE, shown, sizeof shown);
            expect(drawing.entities[1].style == 0 && near(drawing.entities[1].u0, 5.0) && drawing.text_style == -1 &&
                       drawing.modified && strcmp(shown, "NOTES") == 0 && shell.text_menu == 0,
                   "a style choice updates the highlighted text");
            drawing.modified = 0;
            pick_text_choice(&shell, &drawing, UCAD_TEXT_STYLE, 1);
            expect(drawing.entities[1].style == 1 && near(drawing.entities[1].u0, 2.5) && drawing.modified &&
                       drawing.entities[2].style == -1,
                   "a fixed style writes its height onto the highlighted text");
            drawing.modified = 0;
            pick_text_choice(&shell, &drawing, UCAD_TEXT_JUST, 7);
            ucad_text_value_text(&drawing, UCAD_TEXT_JUST, shown, sizeof shown);
            expect(drawing.entities[1].align_h == 1 && drawing.entities[1].align_v == 0 && drawing.text_align_h == 0 &&
                       drawing.text_align_v == 0 && drawing.entities[2].align_h == 0 && drawing.modified &&
                       strcmp(shown, "Center") == 0 && near(drawing.entities[1].x, 0.0),
                   "a justification choice updates the highlighted text");
        }
        expect(ucad_drawing_add_text(&drawing, 0.0, 0.0, 4.0, 0.0, 1.0, 0.0, 5, 0, -1, 0, 0.0, "Fit"), "add fit text");
        ucad_selection_clear(&drawing);
        click_world(&shell, &drawing, &view, viewport, 2.0, 0.5, 0);
        ucad_text_value_text(&drawing, UCAD_TEXT_ROT, shown, sizeof shown);
        expect(drawing.entities[4].selected && !drawing.entities[1].selected && strcmp(shown, "0") == 0,
               "fit text shows the baseline angle");
        drawing.modified = 0;
        commit_text_field(&shell, &drawing, UCAD_TEXT_ROT, "90");
        expect(near(drawing.entities[4].x, 0.0) && near(drawing.entities[4].y, 0.0) && near(drawing.entities[4].x2, 0.0) &&
                   near(drawing.entities[4].y2, 4.0) && near(drawing.entities[4].u1, 90.0) &&
                   near(drawing.entities[2].u1, 0.0) && drawing.modified,
               "enter turns highlighted fit text about its first endpoint");
        drawing.modified = 0;
        commit_text_field(&shell, &drawing, UCAD_TEXT_ROT, "90");
        expect(!drawing.modified && near(drawing.entities[4].y2, 4.0), "the same fit angle leaves the drawing unmarked");

        ucad_selection_clear(&drawing);
        ucad_shell_init(&shell);
        submit_text(&shell, &view, &tune, &drawing, "move");
        expect(strcmp(shell.status, "Select objects:") == 0 && !text_card_open(&shell),
               "move starts without the text card");
        {
            double yo_w = (double)ucad_text_width("Yo", 1.0f) / 8.0 * 5.0;
            char point[64];
            snprintf(point, sizeof point, "%.4f,%.4f", 20.0 + yo_w * 0.5, 7.5);
            submit_text(&shell, &view, &tune, &drawing, point);
        }
        expect(drawing.entities[2].selected && !drawing.entities[1].selected && text_card_open(&shell) &&
                   strcmp(shell.status, "Select objects:") == 0,
               "a typed select of text opens the text card and stays in the command");
        ucad_shell_key(&shell, UCAD_KEY_ESCAPE, 1);
        expect(shell.pick_phase == UCAD_PICK_NONE && text_card_open(&shell) && strcmp(shell.status, "*Cancel*") == 0,
               "cancel leaves the text card open");

        ucad_shell_init(&shell);
        ucad_shell_show_style(&shell);
        ucad_shell_show_layers(&shell, &drawing);
        ucad_shell_show_units(&shell);
        ucad_shell_show_hatch(&shell);
        ucad_selection_clear(&drawing);
        click_world(&shell, &drawing, &view, viewport, 20.0 + 0.2, 7.5, 0);
        expect(shell.card_count == 5 && text_card_open(&shell) && drawing.entities[2].selected,
               "highlighting text opens the text card beside the others");
    }

    ucad_drawing_free(&drawing);
}

static int dim_card_open(const UcadShell *shell)
{
    if (!shell) {
        return 0;
    }
    for (int i = 0; i < shell->card_count; i++) {
        if (shell->cards[i] == UCAD_CARD_DIM) {
            return 1;
        }
    }
    return 0;
}

static void commit_dim_field(UcadShell *shell, UcadDrawing *drawing, int part, const char *text)
{
    UcadPanelHit hit;
    memset(&hit, 0, sizeof hit);
    hit.part = part;
    ucad_dim_click(shell, drawing, &hit);
    snprintf(shell->dims_text, sizeof shell->dims_text, "%s", text ? text : "");
    shell->dims_len = (int)strlen(shell->dims_text);
    shell->dims_caret = shell->dims_len;
    ucad_dim_input(shell, drawing, UCAD_KEY_RETURN, 0, 0);
}

static int dim_text_is(int lunits, int prec, double length, const char *want)
{
    UcadDrawing drawing;
    ucad_drawing_init(&drawing);
    ucad_units_set_lunits(&drawing, lunits);
    ucad_units_set_luprec(&drawing, prec);
    int added = ucad_drawing_add_dim_linear(&drawing, 0.0, 0.0, length, 0.0, length * 0.5, 2.0, 0.0, NULL);
    UcadDimGeom geom;
    int ok = added && ucad_dim_geom(&drawing, &drawing.entities[0], &geom) && strcmp(geom.text, want) == 0;
    ucad_drawing_free(&drawing);
    return ok;
}

static int line_card_open(const UcadShell *shell)
{
    if (!shell) {
        return 0;
    }
    for (int i = 0; i < shell->card_count; i++) {
        if (shell->cards[i] == UCAD_CARD_LINE) {
            return 1;
        }
    }
    return 0;
}

static void commit_line_field(UcadShell *shell, UcadDrawing *drawing, const char *text)
{
    UcadPanelHit hit;
    memset(&hit, 0, sizeof hit);
    hit.part = UCAD_LINE_LTSCALE;
    ucad_line_click(shell, drawing, &hit);
    snprintf(shell->line_text, sizeof shell->line_text, "%s", text ? text : "");
    shell->line_len = (int)strlen(shell->line_text);
    shell->line_caret = shell->line_len;
    ucad_line_input(shell, drawing, UCAD_KEY_RETURN, 0, 0);
}

static void pick_line_choice(UcadShell *shell, UcadDrawing *drawing, int part, int value)
{
    UcadPanelHit hit;
    memset(&hit, 0, sizeof hit);
    hit.part = part;
    ucad_line_click(shell, drawing, &hit);
    memset(&hit, 0, sizeof hit);
    hit.part = UCAD_LINE_CHOICE;
    hit.value = value;
    ucad_line_click(shell, drawing, &hit);
}

static int pattern_matches(const UcadDrawing *drawing, const char *name, const double *dash, int ndash)
{
    int at = ucad_ltype_find(drawing, name);
    if (!drawing || at < 0 || !drawing->ltypes || !drawing->scalars || drawing->ltypes[at].ndash != ndash) {
        return 0;
    }
    int base = drawing->ltypes[at].dash0;
    for (int i = 0; i < ndash; i++) {
        if (base + i < 0 || base + i >= drawing->scalar_count || !near(drawing->scalars[base + i], dash[i])) {
            return 0;
        }
    }
    return 1;
}

static void test_line_style(void)
{
    UcadTuning tune;
    ucad_tuning_default(&tune);
    tune.smooth_tau_sec = 0.0;
    UcadView view;
    ucad_view_init(&view, 16.0);
    UcadShell shell;
    ucad_shell_init(&shell);
    UcadDrawing drawing;
    ucad_drawing_init(&drawing);
    const double hidden_pat[2] = {0.25, -0.125};
    const double center_pat[4] = {1.25, -0.25, 0.25, -0.25};
    const double phantom_pat[6] = {1.25, -0.25, 0.25, -0.25, 0.25, -0.25};
    const double dashed_pat[2] = {0.5, -0.25};
    const double mypat[2] = {1.0, -0.5};
    char shown[64];

    expect(drawing.line_color == 256 && drawing.line_ltype == -1 && drawing.line_weight == -1 &&
               near(drawing.line_ltscale, 1.0) && ucad_line_row_count(shell.line_open) == 7,
           "a new drawing starts bylayer with both line sections open");
    {
        static const char *want[] = {"ByLayer", "ByBlock", "Continuous", "Dashed",
                                     "Dotted",  "Hidden",  "Center",      "Phantom"};
        int labels_ok = ucad_line_choice_count(&drawing, UCAD_LINE_MENU_LTYPE) == 8;
        for (int i = 0; i < 8; i++) {
            ucad_line_choice_text(&drawing, UCAD_LINE_MENU_LTYPE, i, shown, sizeof shown);
            if (strcmp(shown, want[i]) != 0) {
                labels_ok = 0;
            }
        }
        expect(labels_ok, "the linetype list offers the standard patterns");
    }
    expect(ucad_drawing_add_line(&drawing, 0.0, 0.0, 10.0, 0.0) && drawing.entities[0].color == 256 &&
               drawing.entities[0].truecolor == -1 && drawing.entities[0].ltype == -1 &&
               drawing.entities[0].weight == -1 && near(drawing.entities[0].ltscale, 1.0),
           "a new line copies the bylayer stroke");
    drawing.modified = 0;
    submit_text(&shell, &view, &tune, &drawing, "lstyle");
    expect(strcmp(shell.status, "Line") == 0 && line_card_open(&shell) && !drawing.modified,
           "lstyle opens the line card without marking the drawing");
    submit_text(&shell, &view, &tune, &drawing, "ls");
    expect(strcmp(shell.status, "Unknown command: ls") == 0, "ls is completion only");
    submit_text(&shell, &view, &tune, &drawing, "lt");
    expect(strcmp(shell.status, "Unknown command: lt") == 0, "lt is completion only");
    submit_text(&shell, &view, &tune, &drawing, "help");
    expect(strstr(shell.status, "lstyle") == NULL && strstr(shell.status, "ltype <name>") != NULL,
           "help lists ltype and omits lstyle");

    drawing.modified = 0;
    submit_text(&shell, &view, &tune, &drawing, "lstyle hidden 1,-1");
    expect(strcmp(shell.status, "Linetype hidden already exists") == 0 && ucad_ltype_find(&drawing, "HIDDEN") < 0 &&
               drawing.line_ltype == -1 && !drawing.modified,
           "a reserved name cannot be redefined before it exists");
    submit_text(&shell, &view, &tune, &drawing, "lstyle center");
    expect(strcmp(shell.status, "Linetype Center") == 0 && pattern_matches(&drawing, "CENTER", center_pat, 4) &&
               drawing.line_ltype == ucad_ltype_find(&drawing, "CENTER") && !drawing.modified,
           "lstyle center creates the pattern and makes it current");
    submit_text(&shell, &view, &tune, &drawing, "lstyle hidden");
    expect(strcmp(shell.status, "Linetype Hidden") == 0 && pattern_matches(&drawing, "HIDDEN", hidden_pat, 2),
           "lstyle hidden creates the hidden pattern");
    submit_text(&shell, &view, &tune, &drawing, "lstyle phantom");
    expect(strcmp(shell.status, "Linetype Phantom") == 0 && pattern_matches(&drawing, "PHANTOM", phantom_pat, 6),
           "lstyle phantom creates the phantom pattern");
    submit_text(&shell, &view, &tune, &drawing, "lstyle mypat 1,-0.5");
    expect(strcmp(shell.status, "Linetype mypat") == 0 && pattern_matches(&drawing, "mypat", mypat, 2) &&
               drawing.line_ltype == ucad_ltype_find(&drawing, "mypat") && !drawing.modified,
           "lstyle name dashes defines a pattern and makes it current");
    ucad_line_choice_text(&drawing, UCAD_LINE_MENU_LTYPE, 8, shown, sizeof shown);
    expect(ucad_line_choice_count(&drawing, UCAD_LINE_MENU_LTYPE) == 9 && strcmp(shown, "mypat") == 0,
           "a custom pattern is listed after the standard linetypes");
    drawing.line_ltype = -1;
    submit_text(&shell, &view, &tune, &drawing, "lstyle mypat 2,-1");
    expect(strcmp(shell.status, "Linetype mypat already exists") == 0 && pattern_matches(&drawing, "mypat", mypat, 2) &&
               drawing.line_ltype == -1,
           "defining an existing name keeps the pattern");
    submit_text(&shell, &view, &tune, &drawing, "lstyle nope");
    expect(strcmp(shell.status, "Unknown linetype nope") == 0, "an unknown linetype is reported");
    submit_text(&shell, &view, &tune, &drawing, "lstyle foo");
    expect(strcmp(shell.status, "Unknown linetype foo") == 0, "a name without dashes is unknown");
    submit_text(&shell, &view, &tune, &drawing, "lstyle foo 1,x");
    expect(strcmp(shell.status, "Linetype pattern required") == 0 && ucad_ltype_find(&drawing, "foo") < 0,
           "a bad pattern is rejected");
    submit_text(&shell, &view, &tune, &drawing, "lstyle bylayer");
    expect(strcmp(shell.status, "Linetype ByLayer") == 0 && drawing.line_ltype == -1, "lstyle bylayer clears the pattern");
    submit_text(&shell, &view, &tune, &drawing, "lstyle continuous");
    expect(strcmp(shell.status, "Linetype Continuous") == 0 && drawing.line_ltype == -3, "lstyle continuous stores -3");
    submit_text(&shell, &view, &tune, &drawing, "ltype dashed");
    expect(strcmp(shell.status, "Linetype Dashed") == 0 && pattern_matches(&drawing, "DASHED", dashed_pat, 2) &&
               drawing.entities[0].ltype == -1 && drawing.modified,
           "ltype still sets the current layer");
    drawing.modified = 0;
    drawing.line_color = 1;
    drawing.line_ltype = -3;
    drawing.line_weight = 25;
    drawing.line_ltscale = 2.0;
    expect(ucad_drawing_add_point(&drawing, 1.0, 1.0) && drawing.entities[1].kind == UCAD_ENT_POINT &&
               drawing.entities[1].color == 1 && drawing.entities[1].ltype == -3 && drawing.entities[1].weight == 25 &&
               near(drawing.entities[1].ltscale, 2.0),
           "a new point copies the line card");
    expect(ucad_drawing_add_circle(&drawing, 4.0, 4.0, 1.0) && drawing.entities[2].color == 1 &&
               drawing.entities[2].ltype == -3,
           "a new circle copies the line card");
    expect(ucad_drawing_add_rect(&drawing, 0.0, 0.0, 4.0, 2.0) && drawing.entities[3].color == 1,
           "a new rectangle copies the line card");
    expect(ucad_drawing_add_text(&drawing, 0.0, 8.0, 0.0, 8.0, 1.0, 0.0, 0, 0, -1, 0, 0.0, "Hi") &&
               drawing.entities[4].color == 256 && drawing.entities[4].ltype == -1 &&
               near(drawing.entities[4].ltscale, 1.0),
           "text stays bylayer");
    drawing.line_color = 5;
    expect(ucad_drawing_add_line(&drawing, 0.0, 0.0, 10.0, 0.0) && ucad_drawing_add_line(&drawing, 0.0, 0.0, 0.0, 10.0),
           "two bylayer lines before a fillet");
    int fillet_base = drawing.ent_count - 2;
    drawing.entities[fillet_base].color = 256;
    drawing.entities[fillet_base].ltype = -1;
    drawing.entities[fillet_base + 1].color = 256;
    drawing.line_color = 5;
    expect(ucad_lines_fillet(&drawing, fillet_base, fillet_base + 1, 10.0, 0.0, 0.0, 10.0, 2.0, 1) == 1,
           "fillet still builds an arc");
    {
        const UcadEntity *arc = find_kind(&drawing, UCAD_ENT_ARC);
        expect(arc && arc->color == 256 && arc->ltype == -1 && arc->truecolor == -1,
               "a fillet keeps the source stroke");
    }
    drawing.entities[3].selected = 1;
    drawing.line_color = 3;
    int before_explode = drawing.ent_count;
    expect(ucad_entities_explode(&drawing) >= 1, "explode the stamped rectangle");
    int exploded_ok = 1;
    for (int i = before_explode; i < drawing.ent_count; i++) {
        if (drawing.entities[i].kind == UCAD_ENT_LINE && drawing.entities[i].color != 1) {
            exploded_ok = 0;
        }
    }
    expect(exploded_ok, "exploded edges keep the rectangle stroke");

    ucad_shell_init(&shell);
    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    UcadViewport viewport = {0.0f, 0.0f, 400.0f, 300.0f};
    expect(ucad_drawing_add_line(&drawing, 0.0, 0.0, 10.0, 0.0) &&
               ucad_drawing_add_text(&drawing, 0.0, 5.0, 0.0, 5.0, 1.0, 0.0, 0, 0, -1, 0, 0.0, "Hi"),
           "add a line and text for the line card");
    click_world(&shell, &drawing, &view, viewport, 5.0, 0.0, 0);
    ucad_line_value_text(&drawing, UCAD_LINE_COLOR, shown, sizeof shown);
    expect(drawing.entities[0].selected && line_card_open(&shell) && !text_card_open(&shell) &&
               strcmp(shown, "ByLayer") == 0,
           "highlighting a line opens the line card");
    drawing.entities[0].truecolor = 0x112233;
    drawing.modified = 0;
    pick_line_choice(&shell, &drawing, UCAD_LINE_COLOR, 2);
    expect(drawing.entities[0].color == 1 && drawing.entities[0].truecolor == -1 && drawing.line_color == 256 &&
               drawing.modified && shell.line_menu == 0,
           "a color choice writes the highlighted line and clears truecolor");
    drawing.modified = 0;
    pick_line_choice(&shell, &drawing, UCAD_LINE_COLOR, 2);
    expect(!drawing.modified && drawing.entities[0].color == 1, "the same color leaves the drawing unmarked");
    pick_line_choice(&shell, &drawing, UCAD_LINE_LTYPE, 2);
    expect(drawing.entities[0].ltype == -3 && drawing.line_ltype == -1 && drawing.modified,
           "continuous on the highlighted line stores -3");
    drawing.modified = 0;
    pick_line_choice(&shell, &drawing, UCAD_LINE_LTYPE, 3);
    expect(pattern_matches(&drawing, "DASHED", dashed_pat, 2) &&
               drawing.entities[0].ltype == ucad_ltype_find(&drawing, "DASHED") && drawing.line_ltype == -1 &&
               drawing.modified,
           "dashed on the highlighted line creates the pattern");
    int weight_choice = -1;
    for (int i = 0; i < ucad_lineweight_standard_count(); i++) {
        if (ucad_lineweight_standard_at(i) == 25) {
            weight_choice = 3 + i;
        }
    }
    drawing.modified = 0;
    pick_line_choice(&shell, &drawing, UCAD_LINE_WEIGHT, weight_choice);
    ucad_line_value_text(&drawing, UCAD_LINE_WEIGHT, shown, sizeof shown);
    expect(weight_choice > 2 && drawing.entities[0].weight == 25 && drawing.line_weight == -1 &&
               strcmp(shown, "0.25 mm") == 0 && drawing.modified && drawing.lwdisplay,
           "a lineweight choice writes the highlighted line and shows lineweights");
    int heavy = -1;
    for (int i = 0; i < ucad_lineweight_standard_count(); i++) {
        if (ucad_lineweight_standard_at(i) == 50) {
            heavy = 3 + i;
        }
    }
    pick_line_choice(&shell, &drawing, UCAD_LINE_WEIGHT, heavy);
    int text_kind = drawing.entities[1].kind;
    drawing.entities[1].kind = UCAD_ENT_NONE;
    UcadFrame weight_frame;
    memset(&weight_frame, 0, sizeof weight_frame);
    ucad_drawing_draw(&weight_frame, &view, viewport, &drawing);
    float mid_x = floorf(200.0f + 5.0f * 16.0f) + 0.5f;
    float mid_y = floorf(150.0f) + 0.5f;
    int stroke_blue = 0;
    for (int i = 0; i < weight_frame.tri_count; i++) {
        if (point_in_tri(mid_x, mid_y, &weight_frame.tris[i]) &&
            same_rgb(weight_frame.tris[i].color, 0x007ACC)) {
            stroke_blue = 1;
        }
    }
    expect(heavy > 2 && drawing.entities[0].weight == 50 && weight_frame.tri_count >= 2 && stroke_blue &&
               drawing.entities[0].color == 1,
           "a selected 0.50 mm line is drawn blue across the stroke");
    ucad_frame_free(&weight_frame);
    drawing.entities[1].kind = text_kind;
    {
        UcadDrawing corner;
        UcadFrame joint;
        ucad_drawing_init(&corner);
        memset(&joint, 0, sizeof joint);
        expect(ucad_drawing_add_line(&corner, 0.0, 0.0, 4.0, 0.0) &&
                   ucad_drawing_add_line(&corner, 4.0, 0.0, 4.0, 4.0) &&
                   ucad_drawing_add_circle(&corner, 0.0, 6.0, 0.5),
               "a corner and a circle for a wide stroke");
        corner.lwdisplay = 1;
        corner.entities[0].weight = 200;
        corner.entities[1].weight = 200;
        corner.entities[2].weight = 200;
        ucad_drawing_draw(&joint, &view, viewport, &corner);
        float half = (float)((200.0 / 100.0) * 96.0 / 25.4 * 0.5);
        float cx = floorf(200.0f + 4.0f * 16.0f) + 0.5f;
        float cy = floorf(150.0f) + 0.5f;
        float inset = half * 0.55f;
        int joined = 0;
        int ear = 0;
        float vx = floorf(200.0f + 0.5f * 16.0f) + 0.5f;
        float vy = floorf(150.0f - 6.0f * 16.0f) + 0.5f;
        int round_circle = 0;
        int circle_past = 0;
        for (int i = 0; i < joint.tri_count; i++) {
            const UcadTri *tri = &joint.tris[i];
            if (point_in_tri(cx + inset, cy + inset, tri)) {
                joined = 1;
            }
            if (point_in_tri(cx + half * 1.7f, cy + half * 1.7f, tri)) {
                ear = 1;
            }
            if (point_in_tri(vx + half * 0.7f, vy, tri)) {
                round_circle = 1;
            }
            if (point_in_tri(vx + half * 1.6f, vy, tri)) {
                circle_past = 1;
            }
        }
        expect(joined && !ear && round_circle && !circle_past, "a wide corner and a wide circle stay continuous");
        ucad_frame_free(&joint);
        ucad_drawing_free(&corner);
    }
    drawing.modified = 0;
    commit_line_field(&shell, &drawing, "");
    expect(strcmp(shell.status, "Enter a number") == 0 && shell.line_edit == UCAD_LINE_LTSCALE,
           "an empty linetype scale stays in the field");
    ucad_line_input(&shell, &drawing, UCAD_KEY_ESCAPE, 0, 0);
    commit_line_field(&shell, &drawing, "0");
    expect(strcmp(shell.status, "Linetype scale must be positive") == 0 && shell.line_edit == UCAD_LINE_LTSCALE &&
               near(drawing.entities[0].ltscale, 1.0),
           "a zero linetype scale does not change the line");
    ucad_line_input(&shell, &drawing, UCAD_KEY_ESCAPE, 0, 0);
    commit_line_field(&shell, &drawing, "-1");
    expect(strcmp(shell.status, "Linetype scale must be positive") == 0 && near(drawing.entities[0].ltscale, 1.0),
           "a negative linetype scale does not change the line");
    ucad_line_input(&shell, &drawing, UCAD_KEY_ESCAPE, 0, 0);
    commit_line_field(&shell, &drawing, "2");
    expect(near(drawing.entities[0].ltscale, 2.0) && near(drawing.line_ltscale, 1.0) && drawing.modified &&
               shell.line_edit == 0 && strcmp(shell.status, "Ready") == 0 && drawing.entities[1].color == 256,
           "enter writes the highlighted linetype scale");
    drawing.modified = 0;
    commit_line_field(&shell, &drawing, "2");
    expect(!drawing.modified, "the same linetype scale leaves the drawing unmarked");
    click_world(&shell, &drawing, &view, viewport, 40.0, 40.0, 0);
    ucad_line_value_text(&drawing, UCAD_LINE_COLOR, shown, sizeof shown);
    expect(!drawing.entities[0].selected && line_card_open(&shell) && strcmp(shown, "ByLayer") == 0,
           "clearing the selection leaves the line card on the defaults");
    drawing.modified = 0;
    pick_line_choice(&shell, &drawing, UCAD_LINE_COLOR, 4);
    expect(drawing.line_color == 3 && !drawing.modified && drawing.entities[0].color == 1,
           "with nothing highlighted the color is the next stroke");
    expect(ucad_drawing_add_line(&drawing, 20.0, 0.0, 30.0, 0.0) && drawing.entities[2].color == 3 &&
               drawing.entities[0].color == 1,
           "the next line uses the line card color");

    ucad_selection_clear(&drawing);
    drawing.entities[0].ltype = -1;
    drawing.entities[2].ltype = -3;
    drawing.entities[0].ltscale = 1.0;
    drawing.entities[2].ltscale = 4.0;
    drawing.entities[0].selected = 1;
    drawing.entities[2].selected = 1;
    ucad_line_value_text(&drawing, UCAD_LINE_LTYPE, shown, sizeof shown);
    expect(strcmp(shown, "*VARIES*") == 0 && ucad_line_choice_selected(&drawing, UCAD_LINE_MENU_LTYPE) == -1,
           "different linetypes read *VARIES*");
    ucad_line_value_text(&drawing, UCAD_LINE_LTSCALE, shown, sizeof shown);
    expect(strcmp(shown, "*VARIES*") == 0, "different linetype scales read *VARIES*");
    {
        UcadPanelHit hit;
        memset(&hit, 0, sizeof hit);
        hit.part = UCAD_LINE_LTSCALE;
        ucad_line_click(&shell, &drawing, &hit);
    }
    expect(shell.line_len == 0, "a varying linetype scale starts the field empty");
    ucad_line_input(&shell, &drawing, UCAD_KEY_ESCAPE, 0, 0);
    drawing.modified = 0;
    commit_line_field(&shell, &drawing, "3");
    expect(near(drawing.entities[0].ltscale, 3.0) && near(drawing.entities[2].ltscale, 3.0) &&
               near(drawing.line_ltscale, 1.0) && drawing.modified && drawing.entities[1].ltscale == 1.0,
           "enter writes every highlighted stroke and leaves text alone");

    ucad_shell_init(&shell);
    ucad_selection_clear(&drawing);
    drag_world(&shell, &drawing, &view, viewport, -2.0, -1.0, 16.0, 12.0, 0);
    expect(drawing.entities[0].selected && drawing.entities[1].selected && line_card_open(&shell) &&
               text_card_open(&shell),
           "a window of a line and text opens both cards");

    ucad_shell_init(&shell);
    ucad_shell_show_style(&shell);
    ucad_shell_show_layers(&shell, &drawing);
    ucad_shell_show_units(&shell);
    ucad_shell_show_hatch(&shell);
    ucad_selection_clear(&drawing);
    click_world(&shell, &drawing, &view, viewport, 5.0, 0.0, 0);
    expect(shell.card_count == 5 && line_card_open(&shell) && drawing.entities[0].selected,
           "highlighting a line opens the line card beside the others");

    ucad_shell_init(&shell);
    ucad_selection_clear(&drawing);
    drawing.entities[0].kind = UCAD_ENT_ELLIPSE;
    drawing.entities[0].selected = 1;
    ucad_line_reveal_selection(&shell, &drawing);
    expect(line_card_open(&shell), "a selected ellipse opens the line card");
    ucad_shell_init(&shell);
    ucad_selection_clear(&drawing);
    drawing.entities[0].kind = UCAD_ENT_LINE;
    drawing.entities[0].block_owned = 1;
    drawing.entities[0].selected = 1;
    ucad_line_reveal_selection(&shell, &drawing);
    expect(!line_card_open(&shell), "block-owned geometry does not open the line card");
    drawing.entities[0].block_owned = 0;
    drawing.entities[0].selected = 0;
    if (drawing.entities[1].kind == UCAD_ENT_TEXT) {
        drawing.entities[1].selected = 1;
    }
    ucad_line_reveal_selection(&shell, &drawing);
    expect(!line_card_open(&shell), "highlighted text does not open the line card by itself");

    ucad_shell_init(&shell);
    submit_text(&shell, &view, &tune, &drawing, "line");
    submit_text(&shell, &view, &tune, &drawing, "lstyle");
    expect(strcmp(shell.status, "Point or option keyword required.") == 0 && shell.draw_mode == UCAD_DRAW_LINE,
           "during line, lstyle is a point keyword");

    ucad_shell_init(&shell);
    ucad_selection_clear(&drawing);
    drawing.line_color = 256;
    drawing.modified = 0;
    ucad_shell_show_line(&shell);
    UcadLayout color_layout;
    ucad_layout_build(&color_layout, 1000.0f, 800.0f, 1.0f, 0,
                      ucad_panel_width(&shell, &drawing, 1000.0f, 800.0f, 1.0f));
    UcadPanelGeom color_geom;
    ucad_panel_geometry(&shell, &color_layout, &drawing, &color_geom);
    UcadUnitsBoxes color_boxes;
    ucad_line_boxes(1.0f, color_geom.cards[0].x, &color_boxes);
    int color_row = -1;
    int ltype_row = -1;
    int color_rows = ucad_line_row_count(shell.line_open);
    for (int i = 0; i < color_rows; i++) {
        int kind = ucad_line_row_kind(shell.line_open, i);
        if (kind == UCAD_LINE_COLOR) {
            color_row = i;
        }
        if (kind == UCAD_LINE_LTYPE) {
            ltype_row = i;
        }
    }
    float color_y = color_geom.cards[0].y + color_boxes.pad + (float)color_row * color_boxes.row_h;
    UcadPanelHit color_hit;
    expect(color_row > 0 &&
               ucad_panel_hit(&shell, &color_layout, &drawing, color_boxes.box_x + 6.0f, color_y + 2.0f, &color_hit) &&
               color_hit.part == UCAD_LINE_COLOR,
           "the line color box is a hit");
    ucad_line_click(&shell, &drawing, &color_hit);
    ucad_panel_geometry(&shell, &color_layout, &drawing, &color_geom);
    float swatch_x = 0.0f;
    float swatch_y = 0.0f;
    float swatch_s = 0.0f;
    expect(shell.palette_on == 4 && !shell.line_menu && color_geom.palette && color_geom.pal_kind == 1 &&
               color_geom.pal_extra == 2 && !color_geom.units_menu && color_geom.pal_x < color_layout.panel.x &&
               ucad_palette_cell(&color_geom, 5, &swatch_x, &swatch_y, &swatch_s),
           "line color opens the ACI grid");
    expect(ucad_panel_hit(&shell, &color_layout, &drawing, color_boxes.box_x + 6.0f, color_y + 2.0f, &color_hit) &&
               color_hit.action == UCAD_PANEL_LAYER && color_hit.part == UCAD_LAYER_DISMISS,
           "a second click on line color closes the grid");
    ucad_layer_click(&shell, &drawing, &color_layout, &color_hit, 1.0);
    expect(!shell.palette_on, "the line color grid is closed");
    expect(ucad_panel_hit(&shell, &color_layout, &drawing, color_boxes.box_x + 6.0f, color_y + 2.0f, &color_hit) &&
               color_hit.part == UCAD_LINE_COLOR,
           "line color opens again");
    ucad_line_click(&shell, &drawing, &color_hit);
    ucad_panel_geometry(&shell, &color_layout, &drawing, &color_geom);
    expect(ucad_palette_cell(&color_geom, 5, &swatch_x, &swatch_y, &swatch_s) &&
               ucad_panel_hit(&shell, &color_layout, &drawing, swatch_x + swatch_s * 0.5f, swatch_y + swatch_s * 0.5f,
                              &color_hit) &&
               color_hit.action == UCAD_PANEL_LINE && color_hit.part == UCAD_LINE_CHOICE && color_hit.value == 6,
           "an ACI swatch is the line color choice");
    ucad_line_click(&shell, &drawing, &color_hit);
    expect(drawing.line_color == 5 && !drawing.modified && !shell.palette_on && !shell.line_menu,
           "a swatch sets the next line color");
    expect(ucad_panel_hit(&shell, &color_layout, &drawing, color_boxes.box_x + 6.0f, color_y + 2.0f, &color_hit) &&
               color_hit.part == UCAD_LINE_COLOR,
           "line color opens for ByLayer");
    ucad_line_click(&shell, &drawing, &color_hit);
    ucad_panel_geometry(&shell, &color_layout, &drawing, &color_geom);
    float bylayer_y = color_geom.pal_grid_y - (float)color_geom.pal_extra * color_geom.pal_extra_h;
    expect(ucad_panel_hit(&shell, &color_layout, &drawing, color_geom.pal_x + 8.0f, bylayer_y + 2.0f, &color_hit) &&
               color_hit.part == UCAD_LINE_CHOICE && color_hit.value == 0,
           "ByLayer sits above the line color swatches");
    ucad_line_click(&shell, &drawing, &color_hit);
    expect(drawing.line_color == 256 && !shell.palette_on, "ByLayer clears the line color");
    expect(ucad_panel_hit(&shell, &color_layout, &drawing, color_boxes.box_x + 6.0f, color_y + 2.0f, &color_hit) &&
               color_hit.part == UCAD_LINE_COLOR,
           "line color opens for ByBlock");
    ucad_line_click(&shell, &drawing, &color_hit);
    ucad_panel_geometry(&shell, &color_layout, &drawing, &color_geom);
    float byblock_y = color_geom.pal_grid_y - color_geom.pal_extra_h;
    expect(ucad_panel_hit(&shell, &color_layout, &drawing, color_geom.pal_x + 8.0f, byblock_y + 2.0f, &color_hit) &&
               color_hit.part == UCAD_LINE_CHOICE && color_hit.value == 1,
           "ByBlock sits above the line color swatches");
    ucad_line_click(&shell, &drawing, &color_hit);
    expect(drawing.line_color == 0 && !shell.palette_on, "ByBlock sets the line color");
    float ltype_y = color_geom.cards[0].y + color_boxes.pad + (float)ltype_row * color_boxes.row_h;
    expect(ltype_row > color_row &&
               ucad_panel_hit(&shell, &color_layout, &drawing, color_boxes.box_x + 6.0f, ltype_y + 2.0f, &color_hit) &&
               color_hit.part == UCAD_LINE_LTYPE,
           "the linetype box is still a list");
    ucad_line_click(&shell, &drawing, &color_hit);
    ucad_panel_geometry(&shell, &color_layout, &drawing, &color_geom);
    expect(shell.line_menu == UCAD_LINE_MENU_LTYPE && !shell.palette_on && color_geom.units_menu,
           "linetype stays a scrolling list");
    memset(&color_hit, 0, sizeof color_hit);
    color_hit.part = UCAD_LINE_COLOR;
    ucad_line_click(&shell, &drawing, &color_hit);
    expect(shell.palette_on == 4 && !shell.line_menu, "opening line color closes the linetype list");
    memset(&color_hit, 0, sizeof color_hit);
    color_hit.part = UCAD_LINE_APPEAR;
    ucad_line_click(&shell, &drawing, &color_hit);
    ucad_panel_geometry(&shell, &color_layout, &drawing, &color_geom);
    expect(!(shell.line_open & UCAD_LINE_OPEN_APPEAR) && !shell.palette_on && !color_geom.palette,
           "folding appearance closes the line color grid");
    memset(&color_hit, 0, sizeof color_hit);
    color_hit.part = UCAD_LINE_COLOR;
    ucad_line_click(&shell, &drawing, &color_hit);
    expect(shell.palette_on == 4, "the color control still arms the grid");
    ucad_panel_geometry(&shell, &color_layout, &drawing, &color_geom);
    expect(!color_geom.palette, "the line color grid needs the color row");
    ucad_panel_close_card(&shell, 0);
    expect(!shell.palette_on && !line_card_open(&shell), "closing the line card closes its color grid");

    ucad_drawing_free(&drawing);
    ucad_shell_init(&shell);
}

static void test_dimlinear(void)
{
    UcadTuning tune;
    ucad_tuning_default(&tune);
    tune.smooth_tau_sec = 0.0;
    UcadView view;
    ucad_view_init(&view, 16.0);
    UcadViewport viewport = {0.0f, 0.0f, 400.0f, 300.0f};
    UcadShell shell;
    ucad_shell_init(&shell);
    shell.osnap_on = 0;
    UcadDrawing drawing;
    ucad_drawing_init(&drawing);
    UcadDimGeom geom;

    expect(shell.dim_lock == -1, "a new shell follows the dimension cursor");
    expect(ucad_drawing_add_dim_linear(&drawing, 0.0, 0.0, 10.0, 0.0, 5.0, 2.0, 0.0, NULL), "horizontal dimension");
    expect(drawing.entities[0].kind == UCAD_ENT_DIM && drawing.entities[0].color == 256 &&
               drawing.entities[0].truecolor < 0 && drawing.modified,
           "a dimension is bylayer and marks the drawing");
    expect(ucad_dim_geom(&drawing, &drawing.entities[0], &geom), "horizontal picture");
    expect(near(geom.measure, 10.0) && strcmp(geom.text, "10.0000") == 0, "horizontal measures 10.0000");
    expect(near(geom.dim[0], 0.0) && near(geom.dim[1], 2.0) && near(geom.dim[2], 10.0) && near(geom.dim[3], 2.0),
           "the dimension line sits on y=2");
    expect(near(geom.ext0[0], 0.0) && near(geom.ext0[1], 0.35) && near(geom.ext0[2], 0.0) && near(geom.ext0[3], 2.5),
           "the first extension starts past the origin and overshoots the foot");
    expect(near(geom.ext1[0], 10.0) && near(geom.ext1[1], 0.35) && near(geom.ext1[2], 10.0) && near(geom.ext1[3], 2.5),
           "the second extension matches");
    expect(near(geom.text_x, 5.0) && near(geom.text_y, 2.75) && near(geom.text_h, 1.0),
           "the text sits above the dimension line");

    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    expect(near(ucad_dim_linear_angle(-1, 0.0, 0.0, 0.0, 10.0, 0.0, 12.0, 0.0), 90.0),
           "a point beside the origins is vertical");
    expect(ucad_drawing_add_dim_linear(&drawing, 0.0, 0.0, 10.0, 0.0, 12.0, 0.0, 90.0, NULL), "vertical dimension");
    expect(ucad_dim_geom(&drawing, &drawing.entities[0], &geom) && near(geom.measure, 0.0) && near(geom.dim[0], 12.0) &&
               near(geom.dim[1], 0.0) && near(geom.dim[2], 12.0) && near(geom.dim[3], 0.0),
           "a vertical placement of a horizontal span measures 0");

    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    expect(near(ucad_dim_linear_angle(-1, 0.0, 0.0, 0.0, 10.0, 10.0, 5.0, 12.0), 0.0),
           "a point above a diagonal is horizontal");
    expect(ucad_drawing_add_dim_linear(&drawing, 0.0, 0.0, 10.0, 10.0, 5.0, 12.0, 0.0, NULL), "diagonal dimension");
    expect(ucad_dim_geom(&drawing, &drawing.entities[0], &geom) && near(geom.measure, 10.0) && near(geom.dim[1], 12.0) &&
               near(geom.dim[3], 12.0),
           "a diagonal placed horizontal measures the X component");

    expect(near(ucad_dim_linear_angle(0, 45.0, 0.0, 0.0, 10.0, 0.0, 12.0, 0.0), 0.0), "horizontal lock ignores the cursor");
    expect(near(ucad_dim_linear_angle(1, 0.0, 0.0, 0.0, 10.0, 0.0, 5.0, 2.0), 90.0), "vertical lock ignores the cursor");
    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    expect(ucad_drawing_add_dim_linear(&drawing, 0.0, 0.0, 10.0, 0.0, 5.0, 2.0, 45.0, NULL), "rotated dimension");
    expect(ucad_dim_geom(&drawing, &drawing.entities[0], &geom) && near(geom.measure, 10.0 / sqrt(2.0)),
           "a 45 degree dimension measures 10 over square root 2");

    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    expect(ucad_drawing_add_dim_linear(&drawing, 0.0, 0.0, 10.0, 0.0, 5.0, 2.0, 0.0, "AB"), "override dimension");
    expect(ucad_dim_geom(&drawing, &drawing.entities[0], &geom) && strcmp(geom.text, "AB") == 0,
           "an override replaces the measured text");

    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    expect(ucad_drawing_add_dim_linear(&drawing, 0.0, 0.0, 0.0, 0.0, 1.0, 1.0, 0.0, NULL), "coincident dimension");
    expect(ucad_dim_geom(&drawing, &drawing.entities[0], &geom) && near(geom.measure, 0.0), "coincident origins measure 0");

    ucad_drawing_free(&drawing);
    ucad_shell_init(&shell);
    shell.osnap_on = 0;
    ucad_drawing_init(&drawing);
    submit_text(&shell, &view, &tune, &drawing, "dimlinear");
    expect(strcmp(shell.status, "Specify first extension line origin or <select object>:") == 0 &&
               shell.pick_phase == UCAD_PICK_DIM_FIRST && shell.card_count == 1 && shell.cards[0] == UCAD_CARD_DIM,
           "dimlinear asks for the first origin and opens the dimensions card");
    submit_text(&shell, &view, &tune, &drawing, "0,0");
    expect(strcmp(shell.status, "Specify second extension line origin:") == 0 &&
               shell.pick_phase == UCAD_PICK_DIM_SECOND,
           "the first point asks for the second");
    submit_text(&shell, &view, &tune, &drawing, "");
    expect(strcmp(shell.status, "Ready") == 0 && shell.pick_phase == UCAD_PICK_NONE &&
               count_kind(&drawing, UCAD_ENT_DIM) == 0,
           "enter at the second origin ends the command");

    submit_text(&shell, &view, &tune, &drawing, "dimlinear");
    submit_text(&shell, &view, &tune, &drawing, "0,0");
    submit_text(&shell, &view, &tune, &drawing, "10,0");
    expect(strcmp(shell.status, "Specify dimension line location or [Text/Horizontal/Vertical/Rotated]:") == 0 &&
               shell.pick_phase == UCAD_PICK_DIM_PLACE,
           "two origins ask for the dimension line");
    submit_text(&shell, &view, &tune, &drawing, "90");
    expect(strcmp(shell.status, "Point or option keyword required.") == 0 && shell.pick_phase == UCAD_PICK_DIM_PLACE,
           "a bare number is not an angle");
    submit_text(&shell, &view, &tune, &drawing, "5,2");
    expect(strcmp(shell.status, "Dimlinear") == 0 && shell.pick_phase == UCAD_PICK_NONE &&
               count_kind(&drawing, UCAD_ENT_DIM) == 1,
           "a placement point creates one dimension");
    expect(ucad_dim_geom(&drawing, &drawing.entities[0], &geom) && near(geom.measure, 10.0) &&
               near(drawing.entities[0].u2, 0.0) && strcmp(geom.text, "10.0000") == 0,
           "the command measures the horizontal distance");

    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    submit_text(&shell, &view, &tune, &drawing, "dimlinear");
    submit_text(&shell, &view, &tune, &drawing, "0,0");
    submit_text(&shell, &view, &tune, &drawing, "10,0");
    submit_text(&shell, &view, &tune, &drawing, "h");
    expect(shell.dim_lock == 0 && shell.pick_phase == UCAD_PICK_DIM_PLACE, "horizontal stays on the placement prompt");
    submit_text(&shell, &view, &tune, &drawing, "12,0");
    expect(strcmp(shell.status, "Dimlinear") == 0 && near(drawing.entities[0].u2, 0.0),
           "horizontal forces a horizontal line beside the origins");
    expect(ucad_dim_geom(&drawing, &drawing.entities[0], &geom) && near(geom.measure, 10.0),
           "a forced horizontal dimension still measures X");

    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    submit_text(&shell, &view, &tune, &drawing, "dimlinear");
    submit_text(&shell, &view, &tune, &drawing, "0,0");
    submit_text(&shell, &view, &tune, &drawing, "10,0");
    submit_text(&shell, &view, &tune, &drawing, "v");
    expect(shell.dim_lock == 1, "vertical is remembered");
    submit_text(&shell, &view, &tune, &drawing, "5,2");
    expect(strcmp(shell.status, "Dimlinear") == 0 && near(drawing.entities[0].u2, 90.0),
           "vertical forces a vertical line above the origins");
    expect(ucad_dim_geom(&drawing, &drawing.entities[0], &geom) && near(geom.measure, 0.0),
           "a forced vertical dimension of a horizontal span measures 0");

    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    submit_text(&shell, &view, &tune, &drawing, "dimlinear");
    submit_text(&shell, &view, &tune, &drawing, "0,0");
    submit_text(&shell, &view, &tune, &drawing, "10,0");
    submit_text(&shell, &view, &tune, &drawing, "r");
    expect(strcmp(shell.status, "Specify angle of dimension line <0>:") == 0 && shell.pick_phase == UCAD_PICK_DIM_ANGLE,
           "rotated asks for an angle");
    submit_text(&shell, &view, &tune, &drawing, "");
    expect(shell.dim_lock == 2 && near(shell.dim_angle, 0.0) && shell.pick_phase == UCAD_PICK_DIM_PLACE,
           "enter at the angle is 0");
    submit_text(&shell, &view, &tune, &drawing, "r");
    submit_text(&shell, &view, &tune, &drawing, "1,0");
    expect(shell.pick_phase == UCAD_PICK_DIM_ANGLE2, "a point asks for the second angle point");
    submit_text(&shell, &view, &tune, &drawing, "1,0");
    expect(strcmp(shell.status, "Points are coincident.") == 0 && shell.pick_phase == UCAD_PICK_DIM_ANGLE2,
           "coincident angle points stay");
    submit_text(&shell, &view, &tune, &drawing, "1,1");
    expect(shell.dim_lock == 2 && near(shell.dim_angle, 90.0) && shell.pick_phase == UCAD_PICK_DIM_PLACE,
           "the two points set the dimension-line angle");
    submit_text(&shell, &view, &tune, &drawing, "r");
    submit_text(&shell, &view, &tune, &drawing, "45");
    submit_text(&shell, &view, &tune, &drawing, "5,2");
    expect(strcmp(shell.status, "Dimlinear") == 0 && near(drawing.entities[0].u2, 45.0), "a typed angle is stored");
    expect(ucad_dim_geom(&drawing, &drawing.entities[0], &geom) && near(geom.measure, 10.0 / sqrt(2.0)),
           "the rotated command measures along that angle");

    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    submit_text(&shell, &view, &tune, &drawing, "dimlinear");
    submit_text(&shell, &view, &tune, &drawing, "0,0");
    submit_text(&shell, &view, &tune, &drawing, "10,0");
    submit_text(&shell, &view, &tune, &drawing, "t");
    expect(strcmp(shell.status, "Enter dimension text <measured>:") == 0 && shell.pick_phase == UCAD_PICK_DIM_TEXT,
           "text asks for the override");
    submit_text(&shell, &view, &tune, &drawing, "A B");
    expect(strcmp(shell.dim_text, "A B") == 0 && shell.pick_phase == UCAD_PICK_DIM_PLACE, "the override keeps its space");
    submit_text(&shell, &view, &tune, &drawing, "5,2");
    expect(ucad_dim_geom(&drawing, &drawing.entities[0], &geom) && strcmp(geom.text, "A B") == 0,
           "the placed dimension shows the override");

    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    expect(ucad_drawing_add_line(&drawing, 0.0, 0.0, 10.0, 0.0), "dimension object line");
    submit_text(&shell, &view, &tune, &drawing, "dimlinear");
    submit_text(&shell, &view, &tune, &drawing, "");
    expect(strcmp(shell.status, "Select object to dimension:") == 0 && shell.pick_phase == UCAD_PICK_DIM_OBJECT,
           "enter selects an object");
    submit_text(&shell, &view, &tune, &drawing, "5,5");
    expect(strcmp(shell.status, "No object.") == 0 && shell.pick_phase == UCAD_PICK_DIM_OBJECT &&
               count_kind(&drawing, UCAD_ENT_DIM) == 0,
           "a miss reports No object.");
    submit_text(&shell, &view, &tune, &drawing, "5,0");
    expect(shell.pick_phase == UCAD_PICK_DIM_PLACE, "a point on the line is the object");
    submit_text(&shell, &view, &tune, &drawing, "5,2");
    expect(strcmp(shell.status, "Dimlinear") == 0 && count_kind(&drawing, UCAD_ENT_DIM) == 1, "the object dimension is placed");
    expect(ucad_dim_geom(&drawing, &drawing.entities[1], &geom) && near(geom.measure, 10.0) &&
               near(drawing.entities[1].u2, 0.0),
           "the selected line is measured horizontally");

    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    expect(ucad_drawing_add_rect(&drawing, 0.0, 0.0, 10.0, 4.0), "dimension object rectangle");
    submit_text(&shell, &view, &tune, &drawing, "dimlinear");
    submit_text(&shell, &view, &tune, &drawing, "");
    submit_text(&shell, &view, &tune, &drawing, "5,0");
    submit_text(&shell, &view, &tune, &drawing, "5,2");
    expect(strcmp(shell.status, "Dimlinear") == 0 && count_kind(&drawing, UCAD_ENT_DIM) == 1, "a straight edge can be dimensioned");
    expect(ucad_dim_geom(&drawing, &drawing.entities[drawing.ent_count - 1], &geom) && near(geom.measure, 10.0),
           "the rectangle edge measures its X component");

    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    expect(ucad_drawing_add_line(&drawing, 0.0, 0.0, 10.0, 0.0), "click dimension line");
    submit_text(&shell, &view, &tune, &drawing, "dimlinear");
    submit_text(&shell, &view, &tune, &drawing, "");
    click_world(&shell, &drawing, &view, viewport, 5.0, 0.0, 0);
    expect(shell.pick_phase == UCAD_PICK_DIM_PLACE, "a click selects the line");
    click_world(&shell, &drawing, &view, viewport, 5.0, 2.0, 0);
    expect(strcmp(shell.status, "Dimlinear") == 0 && count_kind(&drawing, UCAD_ENT_DIM) == 1, "a click places the dimension");

    ucad_selection_clear(&drawing);
    click_world(&shell, &drawing, &view, viewport, 5.0, 2.0, 0);
    expect(drawing.ent_count > 1 && drawing.entities[1].selected && drawing.entities[1].color == 256 &&
               line_card_open(&shell),
           "a click on the dimension opens the line card");
    {
        UcadLayout layout;
        UcadFrame frame;
        UcadJobs *jobs = ucad_jobs_create(0);
        float sx = 0.0f;
        float sy = 0.0f;
        ucad_layout_build(&layout, 800.0f, 600.0f, 1.0f, 0, 0.0f);
        layout.viewport = viewport;
        memset(&frame, 0, sizeof frame);
        expect(jobs != NULL, "dimension highlight job pool");
        if (jobs) {
            ucad_scene_build(&frame, jobs, &view, &layout, &shell, &tune, 0.0, 0.0, 0, 60.0, "test", &drawing);
            screen_point(&view, viewport, 5.0, 2.0, &sx, &sy);
            expect(accent_through(&frame, sx, sy) && drawing.entities[1].color == 256,
                   "a selected dimension is drawn in accent blue");
            ucad_frame_free(&frame);
            ucad_jobs_destroy(jobs);
        }
    }

    drawing.entities[1].selected = 1;
    expect(ucad_entities_move(&drawing, 1.0, 2.0) == 1 && near(drawing.entities[1].x, 1.0) &&
               near(drawing.entities[1].y, 2.0) && near(drawing.entities[1].x2, 11.0) &&
               near(drawing.entities[1].y2, 2.0) && near(drawing.entities[1].u0, 6.0) && near(drawing.entities[1].u1, 4.0),
           "move shifts both origins and the placement point");
    expect(ucad_entities_copy(&drawing, 3.0, 1.0, NULL, NULL) == 1 && count_kind(&drawing, UCAD_ENT_DIM) == 2,
           "copy adds a dimension");

    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    expect(ucad_drawing_add_dim_linear(&drawing, 0.0, 0.0, 10.0, 0.0, 5.0, 2.0, 0.0, NULL), "rotate dimension");
    drawing.entities[0].selected = 1;
    expect(ucad_entities_rotate(&drawing, 0.0, 0.0, 90.0, 0) == 1 && near(drawing.entities[0].x, 0.0) &&
               near(drawing.entities[0].y, 0.0) && near(drawing.entities[0].x2, 0.0) && near(drawing.entities[0].y2, 10.0) &&
               near(drawing.entities[0].u0, -2.0) && near(drawing.entities[0].u1, 5.0) && near(drawing.entities[0].u2, 90.0),
           "rotate 90 turns the origins, the placement, and the angle");

    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    expect(ucad_drawing_add_dim_linear(&drawing, 0.0, 0.0, 0.0, 10.0, 2.0, 5.0, 90.0, NULL), "mirror dimension");
    drawing.entities[0].selected = 1;
    expect(ucad_entities_mirror(&drawing, 0.0, 0.0, 1.0, 0.0, 0) == 1 && near(drawing.entities[0].y2, -10.0) &&
               near(drawing.entities[0].u0, 2.0) && near(drawing.entities[0].u1, -5.0) &&
               (near(drawing.entities[0].u2, 90.0) || near(drawing.entities[0].u2, 270.0)),
           "a vertical dimension mirrored across X stays vertical");

    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    expect(ucad_drawing_add_dim_linear(&drawing, 0.0, 0.0, 10.0, 0.0, 5.0, 2.0, 0.0, NULL), "arrow dimension");
    {
        UcadFrame frame;
        memset(&frame, 0, sizeof frame);
        ucad_drawing_draw(&frame, &view, viewport, &drawing);
        expect(frame.tri_count >= 2 && frame.line_count >= 3, "arrows are triangles and the lines stay hairlines");
        ucad_frame_free(&frame);
    }
    shell.osnap_on = 1;
    shell.osnap_modes = UCAD_OSNAP_END;
    shell.osnap_override = 0;
    expect_snap(&drawing, &shell, 0.2, 2.0, 0, 0.0, 0.0, 1, 0, 0, 0.2, 2.0, "a dimension is not an endpoint snap");

    ucad_shell_init(&shell);
    shell.osnap_on = 0;
    ucad_shell_text(&shell, 'd');
    {
        char ghost[80];
        ucad_shell_completion(&shell, &view, &tune, 2.0f, &drawing, ghost, sizeof ghost);
        expect(strcmp(ghost, "imlinear") == 0, "d completes to dimlinear");
    }
    ucad_shell_text(&shell, 'i');
    {
        char ghost[80];
        ucad_shell_completion(&shell, &view, &tune, 2.0f, &drawing, ghost, sizeof ghost);
        expect(strcmp(ghost, "mlinear") == 0, "di completes to dimlinear");
    }
    ucad_shell_text(&shell, 'm');
    {
        char ghost[80];
        ucad_shell_completion(&shell, &view, &tune, 2.0f, &drawing, ghost, sizeof ghost);
        expect(strcmp(ghost, "linear") == 0, "dim completes to dimlinear");
    }
    ucad_shell_key(&shell, UCAD_KEY_ESCAPE, 1);
    submit_text(&shell, &view, &tune, &drawing, "help");
    expect(strstr(shell.status, "dimlinear") == NULL && strstr(shell.status, "dstyle") == NULL &&
               strlen(shell.status) + 1 < sizeof shell.status,
           "help omits dimlinear and dstyle");
    submit_text(&shell, &view, &tune, &drawing, "line");
    submit_text(&shell, &view, &tune, &drawing, "dimlinear");
    expect(shell.draw_mode == UCAD_DRAW_LINE && strcmp(shell.status, "Point or option keyword required.") == 0 &&
               shell.card_count == 0,
           "dimlinear during line is a point keyword");
    ucad_shell_key(&shell, UCAD_KEY_ESCAPE, 1);

    submit_text(&shell, &view, &tune, &drawing, "dimlinear");
    submit_text(&shell, &view, &tune, &drawing, "0,0");
    submit_text(&shell, &view, &tune, &drawing, "10,0");
    submit_text(&shell, &view, &tune, &drawing, "h");
    expect(shell.dim_lock == 0, "horizontal sets the lock");
    ucad_shell_key(&shell, UCAD_KEY_ESCAPE, 1);
    expect(strcmp(shell.status, "*Cancel*") == 0 && shell.pick_phase == UCAD_PICK_NONE && shell.dim_lock == -1,
           "escape clears the dimension lock");

    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    expect(ucad_drawing_add_dim_linear(&drawing, 0.0, 0.0, 10.0, 0.0, 5.0, 2.0, 0.0, NULL), "save dimension");
    char error[128];
    int unwritten = -1;
    expect(ucad_dxf_save(&drawing, "/tmp/ucad-dimlinear.dxf", &unwritten, error, sizeof error) && unwritten == 0,
           "a dimension writes");
    UcadDrawing back;
    ucad_drawing_init(&back);
    expect(ucad_dxf_load(&back, "/tmp/ucad-dimlinear.dxf", error, sizeof error), "a dimension reloads");
    expect(ucad_drawing_model_count(&back) == 1 && nth_kind(&back, UCAD_ENT_INSERT, 0) && !nth_kind(&back, UCAD_ENT_DIM, 0),
           "a saved dimension comes back as an insert");
    double minx = 0.0;
    double miny = 0.0;
    double maxx = 0.0;
    double maxy = 0.0;
    expect(ucad_drawing_bounds(&back, &minx, &miny, &maxx, &maxy) && minx <= 0.05 && maxx >= 9.95 && miny <= 0.4 &&
               maxy >= 2.4,
           "the reloaded picture covers the dimension");
    expect(strcmp(back.dimlayer, ".") == 0, "a new drawing reloads the current dimension layer");
    remove("/tmp/ucad-dimlinear.dxf");
    ucad_drawing_free(&back);
    ucad_drawing_free(&drawing);

    expect(dim_text_is(1, 4, 10.0, "1.0000E+01"), "scientific formats 10");
    expect(dim_text_is(1, 4, 0.0, "0.0000E+00"), "scientific formats 0");
    expect(dim_text_is(1, 2, 0.00125, "1.25E-03"), "scientific formats a small length");
    expect(dim_text_is(3, 4, 10.0, "10.0000\""), "engineering formats inches");
    expect(dim_text_is(3, 4, 15.0, "1'-3.0000\""), "engineering formats feet and inches");
    expect(dim_text_is(3, 4, 12.0, "1'"), "engineering omits a zero inch");
    expect(dim_text_is(3, 4, 0.0, "0\""), "engineering formats zero");
    expect(dim_text_is(4, 4, 10.0, "10\""), "architectural formats whole inches");
    expect(dim_text_is(4, 4, 10.5, "10 1/2\""), "architectural reduces a fraction");
    expect(dim_text_is(4, 4, 15.0, "1'-3\""), "architectural formats feet and inches");
    expect(dim_text_is(4, 4, 12.0, "1'"), "architectural omits a zero inch");
    expect(dim_text_is(4, 4, 0.5, "1/2\""), "architectural formats a fraction of an inch");
    expect(dim_text_is(4, 4, 12.5, "1'-0 1/2\""), "architectural keeps a zero inch beside a fraction");
    expect(dim_text_is(4, 4, 0.0, "0\""), "architectural formats zero");
    expect(dim_text_is(5, 4, 10.5, "10 1/2"), "fractional formats a mixed number");
    expect(dim_text_is(5, 4, 0.5, "1/2"), "fractional formats a proper fraction");
    expect(dim_text_is(5, 4, 10.0, "10"), "fractional formats a whole number");
    expect(dim_text_is(5, 4, 0.0, "0"), "fractional formats zero");

    ucad_drawing_init(&drawing);
    ucad_units_set_lunits(&drawing, 4);
    expect(ucad_drawing_add_dim_linear(&drawing, 0.0, 0.0, 10.0, 0.0, 5.0, 2.0, 0.0, "AB") &&
               ucad_dim_geom(&drawing, &drawing.entities[0], &geom) && strcmp(geom.text, "AB") == 0,
           "an override stays literal in architectural units");
    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    expect(ucad_drawing_add_dim_linear(&drawing, 0.0, 0.0, 10.0, 0.0, 5.0, 2.0, 0.0, NULL), "unit change dimension");
    expect(ucad_dim_geom(&drawing, &drawing.entities[0], &geom) && strcmp(geom.text, "10.0000") == 0,
           "a new dimension starts in decimal");
    ucad_units_set_lunits(&drawing, 4);
    expect(ucad_dim_geom(&drawing, &drawing.entities[0], &geom) && strcmp(geom.text, "10\"") == 0,
           "changing units reformats a measured dimension");
    drawing.text_height = 3.0;
    expect(ucad_drawing_add_dim_linear(&drawing, 0.0, 6.0, 10.0, 6.0, 5.0, 8.0, 0.0, NULL) &&
               near(drawing.entities[1].u3, 1.0) && near(drawing.text_height, 3.0),
           "text height does not size a dimension");
    drawing.modified = 0;
    expect(ucad_dim_set_height(&drawing, 2.0) && near(drawing.dim_height, 2.0) && near(drawing.text_height, 3.0) &&
               near(drawing.entities[0].u3, 1.0) && near(drawing.entities[1].u3, 1.0) && !drawing.modified,
           "the next dimension height does not restyle an old dimension");
    expect(ucad_dim_set_arrow(&drawing, 0.4) && ucad_dim_set_exo(&drawing, 0.0) && near(drawing.entities[0].u4, 1.0) &&
               near(drawing.entities[0].u5, 0.35) && !drawing.modified,
           "arrow size and extension offset do not restyle an old dimension");
    expect(ucad_drawing_add_dim_linear(&drawing, 0.0, 12.0, 10.0, 12.0, 5.0, 14.0, 0.0, NULL), "sized dimension");
    expect(near(drawing.entities[2].u3, 2.0) && near(drawing.entities[2].u4, 0.4) && near(drawing.entities[2].u5, 0.0) &&
               near(drawing.text_height, 3.0),
           "a new dimension bakes the dimension sizes");
    expect(ucad_dim_geom(&drawing, &drawing.entities[2], &geom) && near(geom.ext0[1], 12.0) && near(geom.ext0[3], 15.0) &&
               near(geom.text_h, 2.0),
           "a zero offset starts at the origin and the overshoot follows the baked height");

    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    ucad_dim_set_exo(&drawing, 5.0);
    expect(ucad_drawing_add_dim_linear(&drawing, 0.0, 0.0, 10.0, 0.0, 5.0, 2.0, 0.0, NULL) &&
               ucad_dim_geom(&drawing, &drawing.entities[0], &geom) && near(drawing.entities[0].u5, 5.0) &&
               near(geom.ext0[1], 1.0) && near(geom.ext0[3], 2.5),
           "a large extension offset stops halfway to the dimension line");

    ucad_shell_init(&shell);
    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    char shown[64];
    char arrow_shown[64];
    char exo_shown[64];
    char units_shown[64];
    char layer_shown[64];
    ucad_dim_value_text(&drawing, UCAD_DIM_HEIGHT, shown, sizeof shown);
    ucad_dim_value_text(&drawing, UCAD_DIM_ARROW, arrow_shown, sizeof arrow_shown);
    ucad_dim_value_text(&drawing, UCAD_DIM_EXO, exo_shown, sizeof exo_shown);
    ucad_dim_value_text(&drawing, UCAD_DIM_UNITS, units_shown, sizeof units_shown);
    ucad_dim_value_text(&drawing, UCAD_DIM_DIMLAYER, layer_shown, sizeof layer_shown);
    expect(near(drawing.dim_height, 1.0) && near(drawing.dim_arrow, 1.0) && near(drawing.dim_exo, 0.35) &&
               strcmp(drawing.dimlayer, ".") == 0 && strcmp(shown, "1") == 0 && strcmp(arrow_shown, "1") == 0 &&
               strcmp(exo_shown, "0.35") == 0 && strcmp(units_shown, "Decimal") == 0 &&
               strcmp(layer_shown, "Current") == 0 && ucad_dim_row_count(shell.dims_open) == 8 &&
               ucad_dim_menu_for(UCAD_DIM_UNITS) == UCAD_DIM_MENU_UNITS,
           "a new drawing shows dimension defaults and decimal units");
    drawing.modified = 0;
    submit_text(&shell, &view, &tune, &drawing, "dstyle");
    expect(strcmp(shell.status, "Dimensions") == 0 && dim_card_open(&shell) && shell.card_count == 1 &&
               !drawing.modified,
           "dstyle opens the dimensions card");
    ucad_dstyle_command(&shell, NULL);
    expect(strcmp(shell.status, "No drawing") == 0, "dstyle without a drawing reports that");

    ucad_shell_init(&shell);
    submit_text(&shell, &view, &tune, &drawing, "dstyle");
    commit_dim_field(&shell, &drawing, UCAD_DIM_HEIGHT, "");
    expect(strcmp(shell.status, "Enter a number") == 0, "an empty dimension field asks for a number");
    commit_dim_field(&shell, &drawing, UCAD_DIM_HEIGHT, "0");
    expect(strcmp(shell.status, "Text height must be positive") == 0 && near(drawing.dim_height, 1.0),
           "text height must be positive");
    commit_dim_field(&shell, &drawing, UCAD_DIM_ARROW, "-1");
    expect(strcmp(shell.status, "Arrow size must be positive") == 0 && near(drawing.dim_arrow, 1.0),
           "arrow size must be positive");
    commit_dim_field(&shell, &drawing, UCAD_DIM_EXO, "-1");
    expect(strcmp(shell.status, "Extension offset must be 0 or greater") == 0 && near(drawing.dim_exo, 0.35),
           "extension offset must be 0 or greater");
    drawing.modified = 0;
    commit_dim_field(&shell, &drawing, UCAD_DIM_EXO, "0");
    expect(near(drawing.dim_exo, 0.0) && !drawing.modified, "a zero extension offset is a default");
    commit_dim_field(&shell, &drawing, UCAD_DIM_HEIGHT, "2.5");
    expect(near(drawing.dim_height, 2.5) && near(drawing.text_height, 1.0) && !drawing.modified,
           "the card sets the next dimension height");

    expect(ucad_drawing_add_dim_linear(&drawing, 0.0, 0.0, 10.0, 0.0, 5.0, 2.0, 0.0, NULL) &&
               ucad_drawing_add_dim_linear(&drawing, 0.0, 4.0, 10.0, 4.0, 5.0, 6.0, 0.0, NULL),
           "two dimensions for the card");
    drawing.entities[0].u3 = 1.2;
    drawing.entities[1].u3 = 1.8;
    drawing.entities[0].selected = 1;
    drawing.entities[1].selected = 1;
    ucad_dim_value_text(&drawing, UCAD_DIM_HEIGHT, shown, sizeof shown);
    expect(strcmp(shown, "*VARIES*") == 0, "mixed dimension heights read *VARIES*");
    drawing.modified = 0;
    commit_dim_field(&shell, &drawing, UCAD_DIM_HEIGHT, "3");
    expect(near(drawing.entities[0].u3, 3.0) && near(drawing.entities[1].u3, 3.0) && near(drawing.dim_height, 2.5) &&
               drawing.modified,
           "editing a selection writes those dimensions");
    drawing.entities[1].selected = 0;
    drawing.modified = 0;
    commit_dim_field(&shell, &drawing, UCAD_DIM_HEIGHT, "3");
    expect(near(drawing.entities[0].u3, 3.0) && near(drawing.entities[1].u3, 3.0) && !drawing.modified,
           "the same dimension height does not mark the drawing");
    commit_dim_field(&shell, &drawing, UCAD_DIM_ARROW, "0.5");
    commit_dim_field(&shell, &drawing, UCAD_DIM_EXO, "0.1");
    expect(near(drawing.entities[0].u4, 0.5) && near(drawing.entities[0].u5, 0.1) && near(drawing.entities[1].u4, 1.0) &&
               near(drawing.entities[1].u5, 0.0) && near(drawing.dim_arrow, 1.0) && near(drawing.dim_exo, 0.0),
           "a selected dimension keeps its own arrow and offset");

    int dims = ucad_layer_add(&drawing);
    expect(dims > 0 && ucad_layer_rename(&drawing, dims, "DIMS") == 1, "a dimension layer can be named");
    drawing.modified = 0;
    UcadPanelHit hit;
    memset(&hit, 0, sizeof hit);
    shell.units_menu = 1;
    shell.hatch_menu = 1;
    shell.text_menu = 1;
    shell.line_menu = 1;
    hit.part = UCAD_DIM_DIMLAYER;
    ucad_dim_click(&shell, &drawing, &hit);
    expect(shell.dims_menu == UCAD_DIM_MENU_LAYER && shell.units_menu == 0 && shell.hatch_menu == 0 &&
               shell.text_menu == 0 && shell.line_menu == 0,
           "the dimension layer list closes the other lists");
    ucad_dim_choice_text(&drawing, UCAD_DIM_MENU_LAYER, 0, shown, sizeof shown);
    char layer_choice[64];
    ucad_dim_choice_text(&drawing, UCAD_DIM_MENU_LAYER, dims + 1, layer_choice, sizeof layer_choice);
    expect(strcmp(shown, "Current") == 0 && strcmp(layer_choice, "DIMS") == 0, "the list offers Current and DIMS");
    memset(&hit, 0, sizeof hit);
    hit.part = UCAD_DIM_CHOICE;
    hit.value = dims + 1;
    ucad_dim_click(&shell, &drawing, &hit);
    ucad_dim_value_text(&drawing, UCAD_DIM_DIMLAYER, shown, sizeof shown);
    expect(strcmp(drawing.dimlayer, "DIMS") == 0 && strcmp(shown, "DIMS") == 0 && drawing.entities[0].layer == 0 &&
               drawing.modified && shell.dims_menu == 0,
           "dimension layer is the next dimension, not the selection");
    int before = drawing.ent_count;
    expect(ucad_drawing_add_dim_linear(&drawing, 20.0, 0.0, 30.0, 0.0, 25.0, 2.0, 0.0, NULL) &&
               drawing.entities[before].layer == dims && drawing.entities[0].layer == 0,
           "a named dimension layer receives only the new dimension");
    ucad_layer_set_off(&drawing, dims, 1);
    drawing.layers[dims].frozen = 1;
    int off_at = drawing.ent_count;
    expect(ucad_drawing_add_dim_linear(&drawing, 40.0, 0.0, 50.0, 0.0, 45.0, 2.0, 0.0, NULL) &&
               drawing.entities[off_at].layer == dims,
           "an off frozen dimension layer still receives the dimension");
    ucad_layer_set_current(&drawing, dims);
    ucad_dim_set_layer(&drawing, "Missing");
    int miss_at = drawing.ent_count;
    expect(ucad_drawing_add_dim_linear(&drawing, 60.0, 0.0, 70.0, 0.0, 65.0, 2.0, 0.0, NULL) &&
               drawing.entities[miss_at].layer == dims && strcmp(drawing.dimlayer, "Missing") == 0 &&
               ucad_dim_choice_selected(&drawing, UCAD_DIM_MENU_LAYER) < 0,
           "a missing dimension layer keeps the name and uses the current layer");

    char error2[128];
    int unwritten2 = -1;
    ucad_dim_set_layer(&drawing, "DIMS");
    expect(ucad_dxf_save(&drawing, "/tmp/ucad-dimlayer.dxf", &unwritten2, error2, sizeof error2),
           "dimension layer writes");
    UcadDrawing layer_back;
    ucad_drawing_init(&layer_back);
    expect(ucad_dxf_load(&layer_back, "/tmp/ucad-dimlayer.dxf", error2, sizeof error2) &&
               strcmp(layer_back.dimlayer, "DIMS") == 0,
           "dimension layer reloads");
    remove("/tmp/ucad-dimlayer.dxf");
    ucad_drawing_free(&layer_back);

    ucad_shell_init(&shell);
    ucad_shell_text(&shell, 'd');
    ucad_shell_text(&shell, 's');
    {
        char ghost[80];
        ucad_shell_completion(&shell, &view, &tune, 2.0f, &drawing, ghost, sizeof ghost);
        expect(strcmp(ghost, "tyle") == 0, "ds completes to dstyle");
    }
    ucad_shell_key(&shell, UCAD_KEY_ESCAPE, 1);
    submit_text(&shell, &view, &tune, &drawing, "line");
    submit_text(&shell, &view, &tune, &drawing, "dstyle");
    expect(shell.draw_mode == UCAD_DRAW_LINE && strcmp(shell.status, "Point or option keyword required.") == 0 &&
               !dim_card_open(&shell),
           "dstyle during line is a point keyword");
    ucad_shell_key(&shell, UCAD_KEY_ESCAPE, 1);

    ucad_shell_init(&shell);
    ucad_shell_show_style(&shell);
    ucad_shell_show_layers(&shell, &drawing);
    ucad_shell_show_units(&shell);
    ucad_shell_show_hatch(&shell);
    submit_text(&shell, &view, &tune, &drawing, "dstyle");
    expect(shell.card_count == 5 && dim_card_open(&shell) && strcmp(shell.status, "Dimensions") == 0,
           "dstyle opens with the other cards");

    ucad_shell_init(&shell);
    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    expect(ucad_drawing_add_text(&drawing, 0.0, 8.0, 0.0, 8.0, 1.0, 0.0, 0, 0, -1, 0, 0.0, "Hi") &&
               ucad_drawing_add_line(&drawing, 0.0, 0.0, 10.0, 0.0) &&
               ucad_drawing_add_dim_linear(&drawing, 0.0, 0.0, 10.0, 0.0, 5.0, 2.0, 0.0, NULL),
           "text, a line, and a dimension");
    drag_world(&shell, &drawing, &view, viewport, 12.0, -1.0, -1.0, 12.0, 0);
    expect(shell.card_count == 3 && shell.cards[0] == UCAD_CARD_TEXT && shell.cards[1] == UCAD_CARD_LINE &&
               shell.cards[2] == UCAD_CARD_DIM,
           "a selection opens text, then line, then dimensions");

    ucad_shell_init(&shell);
    ucad_shell_show_style(&shell);
    ucad_shell_show_layers(&shell, &drawing);
    drag_world(&shell, &drawing, &view, viewport, 12.0, -1.0, -1.0, 12.0, 0);
    expect(shell.card_count == 5 && text_card_open(&shell) && line_card_open(&shell) && dim_card_open(&shell) &&
               shell.cards[2] == UCAD_CARD_TEXT && shell.cards[3] == UCAD_CARD_LINE &&
               shell.cards[4] == UCAD_CARD_DIM,
           "a selection opens text, then line, then dimensions");

    ucad_shell_init(&shell);
    ucad_shell_show_style(&shell);
    ucad_shell_show_layers(&shell, &drawing);
    ucad_shell_show_units(&shell);
    drag_world(&shell, &drawing, &view, viewport, 12.0, -1.0, -1.0, 12.0, 0);
    expect(shell.card_count == 6 && text_card_open(&shell) && line_card_open(&shell) && dim_card_open(&shell),
           "a selection opens text, line, and dimensions with other cards open");

    ucad_shell_init(&shell);
    ucad_selection_clear(&drawing);
    ucad_shell_show_style(&shell);
    ucad_shell_show_layers(&shell, &drawing);
    click_world(&shell, &drawing, &view, viewport, 5.0, 2.0, 0);
    expect(shell.card_count == 4 && !text_card_open(&shell) && line_card_open(&shell) && dim_card_open(&shell) &&
               shell.cards[2] == UCAD_CARD_LINE && shell.cards[3] == UCAD_CARD_DIM,
           "a dimension opens the line card and then the dimensions card");
    memset(&hit, 0, sizeof hit);
    hit.part = UCAD_DIM_UNITS;
    ucad_dim_click(&shell, &drawing, &hit);
    expect(shell.dims_menu == UCAD_DIM_MENU_UNITS && ucad_dim_choice_count(&drawing, shell.dims_menu) == 5 &&
               ucad_dim_choice_selected(&drawing, shell.dims_menu) == 1,
           "the units row opens the length types");
    ucad_dim_choice_text(&drawing, UCAD_DIM_MENU_UNITS, 0, shown, sizeof shown);
    expect(strcmp(shown, "Architectural") == 0, "architectural is the first length type");
    memset(&hit, 0, sizeof hit);
    hit.part = UCAD_DIM_CHOICE;
    hit.value = 0;
    ucad_dim_click(&shell, &drawing, &hit);
    expect(drawing.lunits == 4 && shell.dims_menu == 0 &&
               ucad_dim_geom(&drawing, &drawing.entities[2], &geom) && strcmp(geom.text, "10\"") == 0,
           "choosing a length type reformats the measured dimension");

    ucad_drawing_free(&drawing);
}

static int file_contains(const char *path, const char *text)
{
    FILE *fp = fopen(path, "rb");
    if (!fp || !text) {
        if (fp) {
            fclose(fp);
        }
        return 0;
    }
    if (fseek(fp, 0, SEEK_END) != 0) {
        fclose(fp);
        return 0;
    }
    long size = ftell(fp);
    if (size < 0 || fseek(fp, 0, SEEK_SET) != 0) {
        fclose(fp);
        return 0;
    }
    char *buf = (char *)malloc((size_t)size + 1);
    if (!buf) {
        fclose(fp);
        return 0;
    }
    size_t got = fread(buf, 1, (size_t)size, fp);
    fclose(fp);
    buf[got] = 0;
    int found = strstr(buf, text) != NULL;
    free(buf);
    return found;
}

static int file_has_bytes(const char *path, const unsigned char *needle, size_t n)
{
    FILE *fp = fopen(path, "rb");
    if (!fp) {
        return 0;
    }
    if (fseek(fp, 0, SEEK_END) != 0) {
        fclose(fp);
        return 0;
    }
    long size = ftell(fp);
    if (size < 0 || (size_t)size < n || fseek(fp, 0, SEEK_SET) != 0) {
        fclose(fp);
        return 0;
    }
    unsigned char *buf = (unsigned char *)malloc((size_t)size);
    if (!buf) {
        fclose(fp);
        return 0;
    }
    size_t got = fread(buf, 1, (size_t)size, fp);
    fclose(fp);
    int found = 0;
    if (got >= n) {
        for (size_t i = 0; i + n <= got; i++) {
            if (memcmp(buf + i, needle, n) == 0) {
                found = 1;
                break;
            }
        }
    }
    free(buf);
    return found;
}

static int files_equal(const char *a, const char *b)
{
    FILE *fa = fopen(a, "rb");
    FILE *fb = fopen(b, "rb");
    if (!fa || !fb) {
        if (fa) {
            fclose(fa);
        }
        if (fb) {
            fclose(fb);
        }
        return 0;
    }
    int same = 1;
    for (;;) {
        int ca = fgetc(fa);
        int cb = fgetc(fb);
        if (ca != cb) {
            same = 0;
            break;
        }
        if (ca == EOF) {
            break;
        }
    }
    fclose(fa);
    fclose(fb);
    return same;
}

static void test_dxfio(void)
{
    expect(ucad_dxf_value_kind(280) == UCAD_DXF_INT16, "group 280 is a 16-bit integer");
    expect(ucad_dxf_value_kind(289) == UCAD_DXF_INT16, "group 289 is a 16-bit integer");
    expect(ucad_dxf_value_kind(290) == UCAD_DXF_BYTE, "group 290 is one byte");
    expect(ucad_dxf_value_kind(1004) == UCAD_DXF_CHUNK, "group 1004 is a binary chunk");
    expect(ucad_dxf_value_kind(1000) == UCAD_DXF_STRING && ucad_dxf_value_kind(1009) == UCAD_DXF_STRING,
           "groups 1000 and 1009 are strings");
    expect(ucad_dxf_value_kind(1010) == UCAD_DXF_DOUBLE, "group 1010 is a double");
    expect(ucad_dxf_value_kind(240) == UCAD_DXF_STRING, "group 240 is a string");
    expect(ucad_dxf_value_kind(210) == UCAD_DXF_DOUBLE, "group 210 is a double");
    expect(ucad_dxf_value_kind(999) == UCAD_DXF_STRING, "group 999 is a string");
    expect(ucad_dxf_value_kind(500) == UCAD_DXF_UNKNOWN && ucad_dxf_value_kind(-1) == UCAD_DXF_UNKNOWN,
           "an unknown group code has no width");

    char error[512];
    int comments = 0;
    expect(write_text("/tmp/ucad-cvt-a.dxf",
                      "0\nSECTION\n2\nHEADER\n10\n10\n0\nENDSEC\n0\nEOF\n"),
           "write a short double");
    expect(write_text("/tmp/ucad-cvt-b.dxf",
                      "0\nSECTION\n2\nHEADER\n10\n10.0\n0\nENDSEC\n0\nEOF\n"),
           "write the same double with a decimal");
    expect(ucad_dxf_convert("/tmp/ucad-cvt-a.dxf", "/tmp/ucad-cvt-a-bin.dxf", 1, 1, &comments, error, sizeof error),
           "ascii to binary checks the pair hash");
    expect(ucad_dxf_convert("/tmp/ucad-cvt-b.dxf", "/tmp/ucad-cvt-b-bin.dxf", 1, 1, &comments, error, sizeof error),
           "the spelled-out double converts");
    expect(files_equal("/tmp/ucad-cvt-a-bin.dxf", "/tmp/ucad-cvt-b-bin.dxf"),
           "10 and 10.0 become the same binary pairs");
    int sniffed = 0;
    expect(ucad_dxf_is_binary("/tmp/ucad-cvt-a.dxf", &sniffed) && sniffed == 0, "an ascii file sniffs as ascii");
    expect(ucad_dxf_is_binary("/tmp/ucad-cvt-a-bin.dxf", &sniffed) && sniffed == 1, "a converted file sniffs as binary");

    expect(write_text("/tmp/ucad-cvt-cmt.dxf",
                      "0\nSECTION\n2\nENTITIES\n999\nthis is a comment\n0\nLINE\n8\n0\n"
                      "10\n1\n20\n2\n11\n3\n21\n4\n0\nENDSEC\n0\nEOF\n"),
           "write a comment and a line");
    comments = 0;
    expect(ucad_dxf_convert("/tmp/ucad-cvt-cmt.dxf", "/tmp/ucad-cvt-cmt-bin.dxf", 1, 1, &comments, error,
                            sizeof error) &&
               comments == 1,
           "one comment is omitted and the other pairs match");
    expect(ucad_dxf_convert("/tmp/ucad-cvt-cmt-bin.dxf", "/tmp/ucad-cvt-cmt-back.dxf", 0, 1, &comments, error,
                            sizeof error),
           "binary converts back to ascii");
    expect(!file_contains("/tmp/ucad-cvt-cmt-back.dxf", "this is a comment") &&
               file_contains("/tmp/ucad-cvt-cmt-back.dxf", "LINE\n"),
           "the comment is gone and the line remains");

    expect(write_text("/tmp/ucad-cvt-space.dxf",
                      "0\nSECTION\n2\nENTITIES\n0\nTEXT\n1\nAB \n0\nENDSEC\n0\nEOF\n"),
           "write a trailing space");
    expect(ucad_dxf_convert("/tmp/ucad-cvt-space.dxf", "/tmp/ucad-cvt-space-bin.dxf", 1, 1, &comments, error,
                            sizeof error) &&
               ucad_dxf_convert("/tmp/ucad-cvt-space-bin.dxf", "/tmp/ucad-cvt-space-back.dxf", 0, 0, &comments, error,
                                sizeof error) &&
               file_contains("/tmp/ucad-cvt-space-back.dxf", "AB \n"),
           "a trailing space survives the round trip");

    expect(write_text("/tmp/ucad-cvt-280.dxf", "0\nSECTION\n2\nHEADER\n280\n7\n0\nENDSEC\n0\nEOF\n"),
           "write group 280");
    expect(ucad_dxf_convert("/tmp/ucad-cvt-280.dxf", "/tmp/ucad-cvt-280-bin.dxf", 1, 1, &comments, error, sizeof error),
           "group 280 converts");
    const unsigned char wide_280[] = {0x18, 0x01, 0x07, 0x00, 0x00, 0x00, 0x45};
    expect(file_has_bytes("/tmp/ucad-cvt-280-bin.dxf", wide_280, sizeof wide_280),
           "group 280 is two bytes on the wire");

    expect(write_text("/tmp/ucad-cvt-290.dxf", "0\nSECTION\n2\nHEADER\n290\n2\n0\nENDSEC\n0\nEOF\n"),
           "write group 290");
    expect(ucad_dxf_convert("/tmp/ucad-cvt-290.dxf", "/tmp/ucad-cvt-290-bin.dxf", 1, 1, &comments, error, sizeof error),
           "group 290 converts");
    const unsigned char wide_290[] = {0x22, 0x01, 0x02, 0x00, 0x00, 0x45};
    expect(file_has_bytes("/tmp/ucad-cvt-290-bin.dxf", wide_290, sizeof wide_290), "group 290 is one byte on the wire");

    expect(write_text("/tmp/ucad-cvt-1000.dxf", "0\nSECTION\n2\nHEADER\n1000\nABC\n0\nENDSEC\n0\nEOF\n"),
           "write group 1000");
    expect(ucad_dxf_convert("/tmp/ucad-cvt-1000.dxf", "/tmp/ucad-cvt-1000-bin.dxf", 1, 1, &comments, error,
                            sizeof error) &&
               ucad_dxf_convert("/tmp/ucad-cvt-1000-bin.dxf", "/tmp/ucad-cvt-1000-back.dxf", 0, 0, &comments, error,
                                sizeof error) &&
               file_contains("/tmp/ucad-cvt-1000-back.dxf", "1000\nABC\n"),
           "group 1000 round-trips as a string");
    expect(write_text("/tmp/ucad-cvt-odd.dxf", "0\nSECTION\n2\nHEADER\n310\nABC\n0\nENDSEC\n0\nEOF\n"),
           "write an odd chunk");
    expect(!ucad_dxf_convert("/tmp/ucad-cvt-odd.dxf", "/tmp/ucad-cvt-odd-bin.dxf", 1, 1, &comments, error, sizeof error) &&
               strcmp(error, "Cannot read DXF") == 0,
           "an odd chunk fails");
    expect(write_text("/tmp/ucad-cvt-500.dxf", "0\nSECTION\n2\nHEADER\n500\n1\n0\nENDSEC\n0\nEOF\n"),
           "write an unknown code");
    expect(!ucad_dxf_convert("/tmp/ucad-cvt-500.dxf", "/tmp/ucad-cvt-500-bin.dxf", 1, 0, &comments, error, sizeof error) &&
               strcmp(error, "Cannot read DXF") == 0,
           "an unknown code fails");

    unsigned char narrow[80];
    size_t n = 0;
    const unsigned char sentinel[22] = {'A', 'u', 't', 'o', 'C', 'A', 'D', ' ', 'B', 'i', 'n', 'a', 'r', 'y', ' ',
                                         'D', 'X', 'F', '\r', '\n', 0x1A, 0x00};
    memcpy(narrow, sentinel, 22);
    n = 22;
    narrow[n++] = 0x00;
    memcpy(narrow + n, "SECTION", 8);
    n += 8;
    narrow[n++] = 0x02;
    memcpy(narrow + n, "HEADER", 7);
    n += 7;
    narrow[n++] = 0xFF;
    narrow[n++] = 0x18;
    narrow[n++] = 0x01;
    narrow[n++] = 0x07;
    narrow[n++] = 0x00;
    narrow[n++] = 0x00;
    memcpy(narrow + n, "ENDSEC", 7);
    n += 7;
    narrow[n++] = 0x00;
    memcpy(narrow + n, "EOF", 4);
    n += 4;
    FILE *narrow_fp = fopen("/tmp/ucad-cvt-narrow.dxf", "wb");
    expect(narrow_fp != NULL, "narrow fixture");
    if (narrow_fp) {
        fwrite(narrow, 1, n, narrow_fp);
        fclose(narrow_fp);
    }
    expect(ucad_dxf_convert("/tmp/ucad-cvt-narrow.dxf", "/tmp/ucad-cvt-narrow-ascii.dxf", 0, 1, &comments, error,
                            sizeof error) &&
               file_contains("/tmp/ucad-cvt-narrow-ascii.dxf", "280\n7\n"),
           "a pre-R13 group 280 reads as 7");
    UcadDrawing narrow_drawing;
    ucad_drawing_init(&narrow_drawing);
    expect(ucad_dxf_load(&narrow_drawing, "/tmp/ucad-cvt-narrow.dxf", error, sizeof error) &&
               narrow_drawing.dxf_binary == 1,
           "a narrow binary file loads as binary");
    ucad_drawing_free(&narrow_drawing);

    expect(write_text("/tmp/ucad-cvt-line.dxf",
                      "0\nSECTION\n2\nENTITIES\n0\nLINE\n8\n0\n10\n1.5\n20\n2.5\n11\n3.5\n21\n4.5\n"
                      "0\nENDSEC\n0\nEOF\n"),
           "write a line to convert");
    expect(ucad_dxf_convert("/tmp/ucad-cvt-line.dxf", "/tmp/ucad-cvt-line-bin.dxf", 1, 1, &comments, error,
                            sizeof error),
           "the line converts to binary");
    UcadDrawing loaded;
    ucad_drawing_init(&loaded);
    expect(ucad_dxf_load(&loaded, "/tmp/ucad-cvt-line-bin.dxf", error, sizeof error) && loaded.dxf_binary == 1,
           "a converted line loads as binary");
    const UcadEntity *line = nth_kind(&loaded, UCAD_ENT_LINE, 0);
    expect(line && near(line->x, 1.5) && near(line->y, 2.5) && near(line->x2, 3.5) && near(line->y2, 4.5),
           "the converted line keeps its coordinates");
    ucad_drawing_free(&loaded);

    UcadDrawing made;
    ucad_drawing_init(&made);
    expect(ucad_drawing_add_line(&made, 1.25, 2.5, 3.75, 4.0), "a line to save as binary");
    int unwritten = 0;
    expect(ucad_dxf_save_fmt(&made, "/tmp/ucad-bin-line.dxf", 1, &unwritten, error, sizeof error),
           "save_fmt writes binary");
    ucad_drawing_init(&loaded);
    expect(ucad_dxf_load(&loaded, "/tmp/ucad-bin-line.dxf", error, sizeof error) && loaded.dxf_binary == 1,
           "a binary save reloads as binary");
    line = nth_kind(&loaded, UCAD_ENT_LINE, 0);
    expect(line && near(line->x, 1.25) && near(line->y, 2.5) && near(line->x2, 3.75) && near(line->y2, 4.0),
           "a binary save keeps the line");
    ucad_drawing_free(&loaded);
    expect(ucad_drawing_add_dim_linear(&made, 0.0, 0.0, 10.0, 0.0, 5.0, 1.0, 0.0, NULL), "a dimension to save");
    expect(ucad_dxf_save_fmt(&made, "/tmp/ucad-bin-dim.dxf", 1, &unwritten, error, sizeof error),
           "a binary dimension saves");
    ucad_drawing_init(&loaded);
    expect(ucad_dxf_load(&loaded, "/tmp/ucad-bin-dim.dxf", error, sizeof error) && !nth_kind(&loaded, UCAD_ENT_DIM, 0) &&
               nth_kind(&loaded, UCAD_ENT_INSERT, 0),
           "a reloaded dimension stays an insert");
    ucad_drawing_free(&loaded);
    ucad_drawing_free(&made);

    UcadTuning tune;
    ucad_tuning_default(&tune);
    UcadView view;
    ucad_view_init(&view, 16.0);
    UcadShell shell;
    ucad_shell_init(&shell);
    UcadDrawing drawing;
    ucad_drawing_init(&drawing);
    snprintf(shell.command, sizeof shell.command, "open");
    ucad_shell_submit(&shell, &view, &tune, 2.0f, NULL, 800.0f, 600.0f);
    expect(strcmp(shell.status, "No drawing") == 0 && shell.card_count == 0, "bare open with no drawing");

    ucad_shell_text(&shell, 'd');
    ucad_shell_text(&shell, 'x');
    char ghost[32];
    ucad_shell_completion(&shell, &view, &tune, 2.0f, &drawing, ghost, sizeof ghost);
    expect(strcmp(ghost, "fcvt") == 0, "dx completes to dxfcvt");
    ucad_shell_key(&shell, UCAD_KEY_ESCAPE, 1);
    snprintf(shell.command, sizeof shell.command, "dxfcvt");
    ucad_shell_submit(&shell, &view, &tune, 2.0f, &drawing, 800.0f, 600.0f);
    expect(strcmp(shell.status, "dxfcvt bin <src> <dst>") == 0, "dxfcvt explains its arguments");
    snprintf(shell.command, sizeof shell.command, "dxfcvt check /tmp/ucad-cvt-line.dxf");
    ucad_shell_submit(&shell, &view, &tune, 2.0f, &drawing, 800.0f, 600.0f);
    expect(strcmp(shell.status, "Checked ucad-cvt-line.dxf") == 0, "dxfcvt check names the file");
    snprintf(shell.command, sizeof shell.command, "line");
    ucad_shell_submit(&shell, &view, &tune, 2.0f, &drawing, 800.0f, 600.0f);
    snprintf(shell.command, sizeof shell.command, "dxfcvt bin a b");
    ucad_shell_submit(&shell, &view, &tune, 2.0f, &drawing, 800.0f, 600.0f);
    expect(strcmp(shell.status, "Point or option keyword required.") == 0 && shell.card_count == 0,
           "dxfcvt during line is a point keyword");
    ucad_shell_key(&shell, UCAD_KEY_ESCAPE, 1);

    ucad_shell_show_file(&shell, &drawing, 0);
    expect(ucad_file_row_count(shell.file_open) == 9 && ucad_file_row_kind(shell.file_open, 1) == UCAD_FILE_PROJECT &&
               ucad_file_row_kind(shell.file_open, 2) == UCAD_FILE_FILE &&
               ucad_file_row_kind(shell.file_open, 3) == UCAD_FILE_OPEN &&
               ucad_file_row_kind(shell.file_open, 7) == UCAD_FILE_FORMAT &&
               ucad_file_row_kind(shell.file_open, 8) == UCAD_FILE_TAGS,
           "the file section lists open, save, format, and tags");
    UcadUnitsBoxes file_boxes;
    ucad_file_boxes(1.0f, 0.0f, &file_boxes);
    float browse_x = 0.0f;
    float browse_y = 0.0f;
    float browse_w = 0.0f;
    float browse_h = 0.0f;
    ucad_file_browse_rect(&file_boxes, 10.0f, 1.0f, &browse_x, &browse_y, &browse_w, &browse_h);
    expect(file_boxes.browse_w > 0.0f && file_boxes.browse_w < file_boxes.box_w && browse_w == file_boxes.browse_w &&
               browse_x + browse_w == file_boxes.box_x + file_boxes.box_w,
           "browse is a button on the right of the path");
    char format_name[32];
    ucad_file_choice_text(UCAD_FILE_MENU_FORMAT, 0, format_name, sizeof format_name);
    expect(strcmp(format_name, "ASCII DXF") == 0, "format lists ascii dxf");
    ucad_file_choice_text(UCAD_FILE_MENU_FORMAT, 1, format_name, sizeof format_name);
    expect(strcmp(format_name, "Binary DXF") == 0, "format lists binary dxf");
    snprintf(shell.file_open_text, sizeof shell.file_open_text, "~/no-such-ucad-file");
    shell.file_open_len = (int)strlen(shell.file_open_text);
    shell.file_open_caret = shell.file_open_len;
    ucad_file_input(&shell, &drawing, &view, &tune, 800.0f, 600.0f, UCAD_KEY_RETURN, 0, 0);
    expect(strstr(shell.status, "Cannot open") != NULL, "a missing tilde path fails to open");
    const char *home = getenv("HOME");
    if (home && home[0]) {
        expect(strstr(shell.status, home) != NULL && strchr(shell.status, '~') == NULL,
               "the status shows the expanded home path");
    }
    UcadPanelHit hit;
    memset(&hit, 0, sizeof hit);
    hit.part = UCAD_FILE_OPEN_BROWSE;
    ucad_file_click(&shell, &drawing, &hit);
    expect(strcmp(shell.status, "Browse is not available yet") == 0 && shell.file_press == UCAD_FILE_OPEN_BROWSE,
           "browse reports that it is unavailable");
    hit.part = UCAD_FILE_PROJECT;
    ucad_file_click(&shell, &drawing, &hit);
    expect(strcmp(shell.status, "Project is not available yet") == 0 && (shell.file_open & UCAD_FILE_OPEN_FILE),
           "project stays unavailable");
    hit.part = UCAD_FILE_FILE;
    ucad_file_click(&shell, &drawing, &hit);
    expect(!(shell.file_open & UCAD_FILE_OPEN_FILE) && ucad_file_row_count(shell.file_open) == 3 &&
               ucad_file_row_kind(shell.file_open, 3) == 0,
           "folding file hides format");
    ucad_panel_collapse(&shell);

    expect(write_text("/tmp/ucad-card-open.dxf",
                      "0\nSECTION\n2\nENTITIES\n0\nLINE\n8\n0\n10\n0\n20\n0\n11\n4\n21\n2\n0\nENDSEC\n0\nEOF\n"),
           "write a file for the open card");
    UcadDocs card_docs;
    ucad_docs_init(&card_docs, 16.0);
    UcadShell card_shell;
    ucad_shell_init(&card_shell);
    card_shell.docs = &card_docs;
    snprintf(card_docs.items[0].drawing.name, sizeof card_docs.items[0].drawing.name, "stay.dxf");
    snprintf(card_docs.items[0].drawing.path, sizeof card_docs.items[0].drawing.path, "/tmp/ucad-stay-bin.dxf");
    card_docs.items[0].drawing.dxf_binary = 1;
    ucad_shell_show_file(&card_shell, &card_docs.items[0].drawing, 0);
    expect(card_shell.file_binary == 1 && strcmp(card_shell.file_save_text, "/tmp/ucad-stay-bin.dxf") == 0,
           "the open card starts on the binary drawing");
    snprintf(card_shell.file_open_text, sizeof card_shell.file_open_text, "/tmp/ucad-card-open.dxf");
    card_shell.file_open_len = (int)strlen(card_shell.file_open_text);
    card_shell.file_open_caret = card_shell.file_open_len;
    snprintf(card_shell.file_tags, sizeof card_shell.file_tags, "keep");
    card_shell.file_tags_len = (int)strlen(card_shell.file_tags);
    card_shell.file_tags_caret = card_shell.file_tags_len;
    ucad_file_input(&card_shell, &card_docs.items[0].drawing, &card_docs.items[0].view, &tune, 800.0f, 600.0f,
                    UCAD_KEY_RETURN, 0, 0);
    expect(card_docs.count == 2 && card_docs.active == 1 &&
               strcmp(card_docs.items[1].drawing.name, "ucad-card-open.dxf") == 0 &&
               ucad_drawing_model_count(&card_docs.items[1].drawing) == 1 &&
               card_docs.items[1].drawing.dxf_binary == 0 &&
               strcmp(card_docs.items[0].drawing.name, "stay.dxf") == 0,
           "enter on open adds a tab and makes it active");
    expect(card_shell.file_binary == 0 && strcmp(card_shell.file_save_text, "/tmp/ucad-card-open.dxf") == 0 &&
               strcmp(card_shell.file_open_text, "/tmp/ucad-card-open.dxf") == 0 &&
               strcmp(card_shell.file_tags, "keep") == 0,
           "opening an ascii file switches format and the save name");
    ucad_docs_free(&card_docs);
    remove("/tmp/ucad-card-open.dxf");

    expect(ucad_dxf_save(&drawing, "/tmp/ucad-replace.dxf", &unwritten, error, sizeof error), "an ascii file to replace");
    ucad_shell_show_file(&shell, &drawing, 1);
    shell.file_binary = 1;
    snprintf(shell.file_save_text, sizeof shell.file_save_text, "/tmp/ucad-replace.dxf");
    shell.file_save_len = (int)strlen(shell.file_save_text);
    shell.file_save_caret = shell.file_save_len;
    ucad_file_input(&shell, &drawing, &view, &tune, 800.0f, 600.0f, UCAD_KEY_RETURN, 0, 0);
    expect(strcmp(shell.status, "ucad-replace.dxf is ASCII. Replace it with binary? [Yes/No] <N>") == 0 &&
               shell.file_phase == 1,
           "a different encoding asks before replacing");
    expect(ucad_dxf_is_binary("/tmp/ucad-replace.dxf", &sniffed) && sniffed == 0, "the question does not write");
    snprintf(shell.command, sizeof shell.command, "n");
    ucad_shell_submit(&shell, &view, &tune, 2.0f, &drawing, 800.0f, 600.0f);
    expect(strcmp(shell.status, "Ready") == 0 && ucad_dxf_is_binary("/tmp/ucad-replace.dxf", &sniffed) && sniffed == 0,
           "n leaves the ascii file");
    shell.file_edit = UCAD_FILE_SAVE;
    ucad_file_input(&shell, &drawing, &view, &tune, 800.0f, 600.0f, UCAD_KEY_RETURN, 0, 0);
    shell.command[0] = 0;
    shell.command_len = 0;
    ucad_shell_submit(&shell, &view, &tune, 2.0f, &drawing, 800.0f, 600.0f);
    expect(strcmp(shell.status, "Ready") == 0 && ucad_dxf_is_binary("/tmp/ucad-replace.dxf", &sniffed) && sniffed == 0,
           "enter leaves the ascii file");
    shell.file_edit = UCAD_FILE_SAVE;
    ucad_file_input(&shell, &drawing, &view, &tune, 800.0f, 600.0f, UCAD_KEY_RETURN, 0, 0);
    snprintf(shell.command, sizeof shell.command, "y");
    ucad_shell_submit(&shell, &view, &tune, 2.0f, &drawing, 800.0f, 600.0f);
    expect(strstr(shell.status, "Saved") != NULL && drawing.dxf_binary == 1 &&
               ucad_dxf_is_binary("/tmp/ucad-replace.dxf", &sniffed) && sniffed == 1,
           "y replaces the file with binary");

    ucad_shell_show_file(&shell, &drawing, 1);
    expect(shell.file_binary == 1 && shell.file_edit == UCAD_FILE_SAVE, "format starts as the drawing's encoding");
    snprintf(shell.file_save_text, sizeof shell.file_save_text, "/tmp/ucad-new-bin.dxf");
    shell.file_save_len = (int)strlen(shell.file_save_text);
    shell.file_save_caret = shell.file_save_len;
    ucad_file_input(&shell, &drawing, &view, &tune, 800.0f, 600.0f, UCAD_KEY_RETURN, 0, 0);
    expect(shell.file_phase == 0 && strstr(shell.status, "Saved") != NULL &&
               ucad_dxf_is_binary("/tmp/ucad-new-bin.dxf", &sniffed) && sniffed == 1,
           "a new path does not ask");
    snprintf(shell.file_tags, sizeof shell.file_tags, "ucad-self, round");
    shell.file_tags_len = (int)strlen(shell.file_tags);
    shell.file_tags_caret = shell.file_tags_len;
    shell.file_edit = UCAD_FILE_TAGS;
    ucad_file_input(&shell, &drawing, &view, &tune, 800.0f, 600.0f, UCAD_KEY_RETURN, 0, 0);
    expect(strstr(shell.status, "Saved") != NULL && ucad_dxf_is_binary("/tmp/ucad-new-bin.dxf", &sniffed) &&
               sniffed == 1,
           "enter on tags saves in the chosen format");
    char tags[256];
    int tagged = ucad_platform_tag_text("/tmp/ucad-new-bin.dxf", tags, sizeof tags);
#ifdef __APPLE__
    expect(tagged && strcmp(tags, "ucad-self, round") == 0, "finder tags round trip");
#else
    expect(!tagged && strstr(shell.status, "Tags are available on macOS") != NULL, "tags are reported off macOS");
#endif
    ucad_panel_collapse(&shell);

#ifndef _WIN32
    mkdir("/tmp/ucad-tab-complete", 0755);
    mkdir("/tmp/ucad-tab-complete/subdir", 0755);
    expect(write_text("/tmp/ucad-tab-complete/unique.txt", "x"), "a unique completion file");
    expect(write_text("/tmp/ucad-tab-complete/aaa", "x"), "completion aaa");
    expect(write_text("/tmp/ucad-tab-complete/aab", "x"), "completion aab");
    expect(write_text("/tmp/ucad-tab-complete/.hidden", "x"), "a hidden completion file");
    ucad_shell_show_file(&shell, &drawing, 0);
    snprintf(shell.file_open_text, sizeof shell.file_open_text, "/tmp/ucad-tab-complete/uni");
    shell.file_open_len = (int)strlen(shell.file_open_text);
    shell.file_open_caret = shell.file_open_len;
    ucad_file_input(&shell, &drawing, &view, &tune, 800.0f, 600.0f, UCAD_KEY_TAB, 0, 0);
    expect(strcmp(shell.file_open_text, "/tmp/ucad-tab-complete/unique.txt") == 0, "tab completes a unique file");
    snprintf(shell.file_open_text, sizeof shell.file_open_text, "/tmp/ucad-tab-complete/sub");
    shell.file_open_len = (int)strlen(shell.file_open_text);
    shell.file_open_caret = shell.file_open_len;
    ucad_file_input(&shell, &drawing, &view, &tune, 800.0f, 600.0f, UCAD_KEY_TAB, 0, 0);
    expect(strcmp(shell.file_open_text, "/tmp/ucad-tab-complete/subdir/") == 0, "tab adds a slash for a directory");
    snprintf(shell.file_open_text, sizeof shell.file_open_text, "/tmp/ucad-tab-complete/a");
    shell.file_open_len = (int)strlen(shell.file_open_text);
    shell.file_open_caret = shell.file_open_len;
    ucad_file_input(&shell, &drawing, &view, &tune, 800.0f, 600.0f, UCAD_KEY_TAB, 0, 0);
    expect(strcmp(shell.file_open_text, "/tmp/ucad-tab-complete/aa") == 0, "tab extends the common prefix");
    snprintf(shell.file_open_text, sizeof shell.file_open_text, "/tmp/ucad-tab-complete/aa");
    shell.file_open_len = (int)strlen(shell.file_open_text);
    shell.file_open_caret = shell.file_open_len;
    ucad_file_input(&shell, &drawing, &view, &tune, 800.0f, 600.0f, UCAD_KEY_TAB, 0, 0);
    expect(strcmp(shell.file_open_text, "/tmp/ucad-tab-complete/aa") == 0, "tab leaves aa when aaa and aab both match");
    snprintf(shell.file_open_text, sizeof shell.file_open_text, "/tmp/ucad-tab-complete/h");
    shell.file_open_len = (int)strlen(shell.file_open_text);
    shell.file_open_caret = shell.file_open_len;
    ucad_file_input(&shell, &drawing, &view, &tune, 800.0f, 600.0f, UCAD_KEY_TAB, 0, 0);
    expect(strcmp(shell.file_open_text, "/tmp/ucad-tab-complete/h") == 0, "tab skips a dotfile");
    snprintf(shell.file_open_text, sizeof shell.file_open_text, "/tmp/ucad-tab-complete/.h");
    shell.file_open_len = (int)strlen(shell.file_open_text);
    shell.file_open_caret = shell.file_open_len;
    ucad_file_input(&shell, &drawing, &view, &tune, 800.0f, 600.0f, UCAD_KEY_TAB, 0, 0);
    expect(strcmp(shell.file_open_text, "/tmp/ucad-tab-complete/.hidden") == 0, "tab completes a dotfile from a dot");
    ucad_panel_collapse(&shell);
#endif
    ucad_shell_show_file(&shell, &drawing, 1);
    snprintf(shell.file_save_text, sizeof shell.file_save_text, "/tmp/ucad-caret.dxf");
    shell.file_save_len = (int)strlen(shell.file_save_text);
    shell.file_save_caret = 8;
    ucad_file_input(&shell, &drawing, &view, &tune, 800.0f, 600.0f, UCAD_KEY_LEFT, 0, 0);
    expect(shell.file_save_caret == 7, "left moves the save caret back");
    ucad_file_input(&shell, &drawing, &view, &tune, 800.0f, 600.0f, UCAD_KEY_RIGHT, 0, 0);
    expect(shell.file_save_caret == 8, "right moves the save caret forward");
    ucad_file_input(&shell, &drawing, &view, &tune, 800.0f, 600.0f, UCAD_KEY_UP, 0, 0);
    expect(shell.file_save_caret == 0 && shell.file_edit == UCAD_FILE_SAVE, "up moves the save caret to the start");
    ucad_file_input(&shell, &drawing, &view, &tune, 800.0f, 600.0f, UCAD_KEY_LEFT, 0, 0);
    expect(shell.file_save_caret == 0, "left at the start stays there");
    ucad_file_input(&shell, &drawing, &view, &tune, 800.0f, 600.0f, UCAD_KEY_DOWN, 0, 0);
    expect(shell.file_save_caret == shell.file_save_len, "down moves the save caret to the end");
    ucad_file_input(&shell, &drawing, &view, &tune, 800.0f, 600.0f, UCAD_KEY_RIGHT, 0, 0);
    expect(shell.file_save_caret == shell.file_save_len, "right at the end stays there");
    shell.file_edit = UCAD_FILE_OPEN;
    snprintf(shell.file_open_text, sizeof shell.file_open_text, "/tmp/open.dxf");
    shell.file_open_len = (int)strlen(shell.file_open_text);
    shell.file_open_caret = 4;
    ucad_file_input(&shell, &drawing, &view, &tune, 800.0f, 600.0f, UCAD_KEY_UP, 0, 0);
    expect(shell.file_open_caret == 0 && shell.file_edit == UCAD_FILE_OPEN, "up moves the open caret to the start");
    ucad_file_input(&shell, &drawing, &view, &tune, 800.0f, 600.0f, UCAD_KEY_DOWN, 0, 0);
    expect(shell.file_open_caret == shell.file_open_len, "down moves the open caret to the end");
    ucad_drawing_free(&drawing);
}

static int file_card_index(const UcadPanelGeom *geom)
{
    if (!geom) {
        return -1;
    }
    for (int i = 0; i < geom->ncard; i++) {
        if (geom->cards[i].kind == UCAD_CARD_FILE) {
            return i;
        }
    }
    return -1;
}

static int file_row_of(const UcadShell *shell, int kind)
{
    if (!shell) {
        return -1;
    }
    int n = ucad_file_row_count(shell->file_open);
    for (int r = 0; r < n; r++) {
        if (ucad_file_row_kind(shell->file_open, r) == kind) {
            return r;
        }
    }
    return -1;
}

static float file_box_top(const UcadCardGeom *card, const UcadUnitsBoxes *boxes, int row, float scale)
{
    float ry = card->y + boxes->pad + (float)row * boxes->row_h;
    float box_y = ry + boxes->text_h - boxes->value_h - 2.0f * scale;
    if (box_y < ry) {
        box_y = ry;
    }
    return box_y;
}

/* 1 when a scrolled field outline, button, chevron, or letter leaves the column body. */
static int column_ink_escapes(const UcadFrame *frame, float x0, float y0, float x1, float y1)
{
    const float slop = 0.75f;
    if (!frame) {
        return 1;
    }
    for (int i = 0; i < frame->line_count; i++) {
        UcadLine line = frame->lines[i];
        if (!same_rgb(line.color, 0x6A6A6A)) {
            continue;
        }
        float min_x = line.x0 < line.x1 ? line.x0 : line.x1;
        if (min_x < x0 - 1.0f) {
            continue;
        }
        if (line.x0 < x0 - slop || line.x1 < x0 - slop || line.x0 > x1 + slop || line.x1 > x1 + slop ||
            line.y0 < y0 - slop || line.y1 < y0 - slop || line.y0 > y1 + slop || line.y1 > y1 + slop) {
            return 1;
        }
    }
    for (int i = 0; i < frame->rect_count; i++) {
        UcadRect rect = frame->rects[i];
        if (!same_rgb(rect.color, 0x333333) || rect.x + rect.w < x0 || rect.x > x1) {
            continue;
        }
        if (rect.x < x0 - slop || rect.x + rect.w > x1 + slop || rect.y < y0 - slop || rect.y + rect.h > y1 + slop) {
            return 1;
        }
    }
    for (int i = 0; i < frame->tri_count; i++) {
        UcadTri tri = frame->tris[i];
        float xs[3] = {tri.x0, tri.x1, tri.x2};
        float ys[3] = {tri.y0, tri.y1, tri.y2};
        float min_x = xs[0];
        float max_x = xs[0];
        for (int k = 1; k < 3; k++) {
            if (xs[k] < min_x) {
                min_x = xs[k];
            }
            if (xs[k] > max_x) {
                max_x = xs[k];
            }
        }
        if (min_x < x0 - 1.0f || max_x < x0 - 0.5f || min_x > x1 + 0.5f) {
            continue;
        }
        for (int k = 0; k < 3; k++) {
            if (xs[k] < x0 - slop || xs[k] > x1 + slop || ys[k] < y0 - slop || ys[k] > y1 + slop) {
                return 1;
            }
        }
    }
    for (int i = 0; i < frame->glyph_count; i++) {
        UcadGlyph glyph = frame->glyphs[i];
        if (glyph.x + glyph.w < x0 - 0.5f || glyph.x > x1 + 0.5f) {
            continue;
        }
        int hits = glyph.y + glyph.h > y0 + 0.5f && glyph.y < y1 - 0.5f;
        int outside = glyph.x < x0 - 0.5f || glyph.x + glyph.w > x1 + 0.5f || glyph.y < y0 - 0.5f ||
                      glyph.y + glyph.h > y1 + 0.5f;
        if (hits && outside) {
            return 1;
        }
    }
    return 0;
}

static int column_cut(const UcadFrame *frame, float x0, float x1, float edge)
{
    if (!frame) {
        return 0;
    }
    for (int i = 0; i < frame->line_count; i++) {
        UcadLine line = frame->lines[i];
        if (!same_rgb(line.color, 0x6A6A6A)) {
            continue;
        }
        float min_x = line.x0 < line.x1 ? line.x0 : line.x1;
        float max_x = line.x0 > line.x1 ? line.x0 : line.x1;
        if (min_x < x0 - 1.0f || max_x > x1 + 1.0f) {
            continue;
        }
        if (fabsf(line.y0 - edge) < 0.2f || fabsf(line.y1 - edge) < 0.2f) {
            return 1;
        }
    }
    return 0;
}

static int near_px(float value, float expected)
{
    return fabsf(value - expected) <= 0.05f;
}

static float status_cluster_right(const UcadOsnapIcon *icon)
{
    if (!icon) {
        return 0.0f;
    }
    if (icon->suffix[0]) {
        return icon->suffix_x + ucad_text_width(icon->suffix, icon->text_scale);
    }
    if (icon->show_snap) {
        return icon->cx;
    }
    return icon->text_x + ucad_text_width(icon->prefix, icon->text_scale);
}

static void test_status_menu(void)
{
    static const char *titles[] = {"Units", "X/Y location", "Zoom Percentage", "Snap status", "Graphics API", "fps"};
    expect(ucad_status_menu_count() == UCAD_STATUS_COUNT, "view lists every status readout");
    int listed = 1;
    for (int i = 0; i < UCAD_STATUS_COUNT; i++) {
        if (ucad_status_menu_id(i) != UCAD_MENU_STATUS + i || strcmp(ucad_status_menu_title(i), titles[i]) != 0) {
            listed = 0;
        }
    }
    expect(listed && ucad_status_menu_id(UCAD_STATUS_COUNT) == 0 && ucad_status_menu_title(-1)[0] == 0,
           "view names the status readouts in order");

    UcadShell shell;
    ucad_shell_init(&shell);
    UcadDrawing drawing;
    ucad_drawing_init(&drawing);
    int all = 1;
    for (int i = 0; i < UCAD_STATUS_COUNT; i++) {
        if (!ucad_shell_status_shown(&shell, i)) {
            all = 0;
        }
    }
    ucad_shell_toggle_status(&shell, UCAD_MENU_QUIT);
    ucad_shell_toggle_status(&shell, UCAD_CARD_STYLE);
    for (int i = 0; i < UCAD_STATUS_COUNT; i++) {
        if (!ucad_shell_status_shown(&shell, i)) {
            all = 0;
        }
    }
    expect(all && shell.card_count == 0, "every status readout starts on");

    UcadView view;
    ucad_view_init(&view, 16.0);
    UcadLayout layout;
    ucad_layout_build(&layout, 800.0f, 600.0f, 1.0f, 0, 0.0f);
    float right = layout.status.x + layout.status.w - 12.0f;
    UcadOsnapIcon icon;
    expect(ucad_osnap_icon(&layout, &view, &shell, &drawing, 1.0f, 1, 1.5, 2.5, "test", 60.0, &icon) && icon.show_snap &&
               strcmp(icon.prefix, "Unitless   x 1.5   y 2.5   100%") == 0 &&
               strcmp(icon.suffix, "test   60 fps") == 0 && near_px(status_cluster_right(&icon), right) &&
               icon.text_x < icon.ax && icon.ax < icon.suffix_x,
           "the status cluster shows units, location, zoom, the mark, the api, and fps");
    float text_x = icon.text_x;
    float ax = icon.ax;
    float suffix_x = icon.suffix_x;
    float fps_x = icon.suffix_x + ucad_text_width("test   ", icon.text_scale);
    float zoom_x = icon.text_x + ucad_text_width("Unitless   x 1.5   y 2.5   ", icon.text_scale);

    ucad_shell_toggle_status(&shell, UCAD_MENU_STATUS + UCAD_STATUS_FPS);
    expect(!ucad_shell_status_shown(&shell, UCAD_STATUS_FPS) &&
               ucad_osnap_icon(&layout, &view, &shell, &drawing, 1.0f, 1, 1.5, 2.5, "test", 60.0, &icon) &&
               strcmp(icon.suffix, "test") == 0 && icon.ax > ax && icon.text_x > text_x &&
               near_px(icon.suffix_x, suffix_x + ucad_text_width("   60 fps", icon.text_scale)) &&
               near_px(status_cluster_right(&icon), right),
           "hiding fps slides the other readouts right");
    float moved_hx = icon.ax;
    float moved_hy = layout.status.y + layout.status.h * 0.5f;
    expect(!ucad_status_osnap_click(&shell, &layout, &view, &drawing, 1.0f, 1, 1.5, 2.5, "test", 60.0, ax, moved_hy) &&
               ucad_status_osnap_click(&shell, &layout, &view, &drawing, 1.0f, 1, 1.5, 2.5, "test", 60.0, moved_hx,
                                       moved_hy) &&
               shell.card_count == 1 && shell.cards[0] == UCAD_CARD_OSNAP,
           "the snap click follows the mark");
    ucad_shell_toggle_card(&shell, &drawing, UCAD_CARD_OSNAP);
    expect(shell.card_count == 0, "the status test closes object snaps");
    ucad_shell_toggle_status(&shell, UCAD_MENU_STATUS + UCAD_STATUS_FPS);

    ucad_shell_toggle_status(&shell, UCAD_MENU_STATUS + UCAD_STATUS_API);
    expect(ucad_osnap_icon(&layout, &view, &shell, &drawing, 1.0f, 1, 1.5, 2.5, "test", 60.0, &icon) &&
               strcmp(icon.suffix, "60 fps") == 0 && near_px(icon.suffix_x, fps_x) && icon.ax > ax &&
               near_px(status_cluster_right(&icon), right),
           "hiding the graphics api leaves fps in place and slides the mark right");
    ucad_shell_toggle_status(&shell, UCAD_MENU_STATUS + UCAD_STATUS_API);

    ucad_shell_toggle_status(&shell, UCAD_MENU_STATUS + UCAD_STATUS_SNAP);
    expect(!ucad_shell_status_shown(&shell, UCAD_STATUS_SNAP) && shell.osnap_on &&
               ucad_osnap_icon(&layout, &view, &shell, &drawing, 1.0f, 1, 1.5, 2.5, "test", 60.0, &icon) &&
               !icon.show_snap && strcmp(icon.prefix, "Unitless   x 1.5   y 2.5   100%   test   60 fps") == 0 &&
               icon.suffix[0] == 0 &&
               near_px(icon.text_x + ucad_text_width("Unitless   x 1.5   y 2.5   100%   ", icon.text_scale),
                       suffix_x) &&
               near_px(status_cluster_right(&icon), right),
           "hiding the snap mark closes the gap and leaves the api in place");
    expect(!ucad_status_osnap_click(&shell, &layout, &view, &drawing, 1.0f, 1, 1.5, 2.5, "test", 60.0, moved_hx, moved_hy) &&
               shell.card_count == 0,
           "a hidden snap mark does not open object snaps");
    ucad_shell_toggle_status(&shell, UCAD_MENU_STATUS + UCAD_STATUS_SNAP);

    ucad_shell_toggle_status(&shell, UCAD_MENU_STATUS + UCAD_STATUS_ZOOM);
    expect(ucad_osnap_icon(&layout, &view, &shell, &drawing, 1.0f, 1, 1.5, 2.5, "test", 60.0, &icon) &&
               strcmp(icon.prefix, "Unitless   x 1.5   y 2.5") == 0 && strcmp(icon.suffix, "test   60 fps") == 0 &&
               near_px(icon.ax, ax) && near_px(icon.suffix_x, suffix_x) && icon.text_x > text_x,
           "hiding zoom slides the location right and leaves the mark in place");
    ucad_shell_toggle_status(&shell, UCAD_MENU_STATUS + UCAD_STATUS_ZOOM);

    ucad_shell_toggle_status(&shell, UCAD_MENU_STATUS + UCAD_STATUS_XY);
    expect(ucad_osnap_icon(&layout, &view, &shell, &drawing, 1.0f, 1, 1.5, 2.5, "test", 60.0, &icon) &&
               strcmp(icon.prefix, "Unitless   100%") == 0 &&
               near_px(icon.text_x + ucad_text_width("Unitless   ", icon.text_scale), zoom_x) &&
               near_px(icon.ax, ax) && near_px(icon.suffix_x, suffix_x),
           "hiding the location leaves zoom where it was");
    ucad_shell_toggle_status(&shell, UCAD_MENU_STATUS + UCAD_STATUS_XY);
    expect(ucad_osnap_icon(&layout, &view, &shell, &drawing, 1.0f, 0, 1.5, 2.5, "test", 60.0, &icon) &&
               strcmp(icon.prefix, "Unitless   100%") == 0 &&
               near_px(icon.text_x + ucad_text_width("Unitless   ", icon.text_scale), zoom_x),
           "outside the drawing the location stays hidden while it is checked");

    ucad_shell_toggle_status(&shell, UCAD_MENU_STATUS + UCAD_STATUS_UNITS);
    expect(!ucad_shell_status_shown(&shell, UCAD_STATUS_UNITS) &&
               ucad_osnap_icon(&layout, &view, &shell, &drawing, 1.0f, 1, 1.5, 2.5, "test", 60.0, &icon) &&
               strcmp(icon.prefix, "x 1.5   y 2.5   100%") == 0 && strcmp(icon.suffix, "test   60 fps") == 0 &&
               near_px(icon.text_x, text_x + ucad_text_width("Unitless   ", icon.text_scale)) &&
               near_px(icon.ax, ax) && near_px(icon.suffix_x, suffix_x),
           "hiding units slides the location right and leaves the mark in place");
    ucad_shell_toggle_status(&shell, UCAD_MENU_STATUS + UCAD_STATUS_UNITS);
    ucad_units_set_insunits(&drawing, 1);
    expect(ucad_osnap_icon(&layout, &view, &shell, &drawing, 1.0f, 1, 1.5, 2.5, "test", 60.0, &icon) &&
               strcmp(icon.prefix, "Inches   x 1.5   y 2.5   100%") == 0,
           "inches is the insertion scale on the status bar");
    ucad_units_set_insunits(&drawing, 4);
    expect(ucad_osnap_icon(&layout, &view, &shell, &drawing, 1.0f, 1, 1.5, 2.5, "test", 60.0, &icon) &&
               strcmp(icon.prefix, "Millimeters   x 1.5   y 2.5   100%") == 0,
           "millimeters is the insertion scale on the status bar");
    ucad_units_set_insunits(&drawing, 0);

    for (int i = 0; i < UCAD_STATUS_COUNT; i++) {
        shell.status_show[i] = 0;
    }
    expect(ucad_osnap_icon(&layout, &view, &shell, &drawing, 1.0f, 1, 1.5, 2.5, "test", 60.0, &icon) && !icon.show_snap &&
               icon.prefix[0] == 0 && icon.suffix[0] == 0 &&
               !ucad_status_osnap_click(&shell, &layout, &view, &drawing, 1.0f, 1, 1.5, 2.5, "test", 60.0, moved_hx,
                                        moved_hy),
           "turning every readout off clears the right side of the status bar");
    expect(ucad_osnap_icon(&layout, &view, NULL, NULL, 1.0f, 0, 0.0, 0.0, "test", 60.0, &icon) && icon.show_snap &&
               strcmp(icon.prefix, "Unitless   100%") == 0 && strcmp(icon.suffix, "test   60 fps") == 0,
           "a missing shell still draws the status cluster");

    ucad_shell_init(&shell);
    UcadTuning tune;
    ucad_tuning_default(&tune);
    UcadFrame frame;
    memset(&frame, 0, sizeof frame);
    UcadJobs *jobs = ucad_jobs_create(0);
    expect(jobs != NULL, "status readout job pool");
    if (jobs) {
        ucad_scene_build(&frame, jobs, &view, &layout, &shell, &tune, 1.5, 2.5, 1, 60.0, "test", &drawing);
        expect(ucad_osnap_icon(&layout, &view, &shell, &drawing, 1.0f, 1, 1.5, 2.5, "test", 60.0, &icon) &&
                   count_marker(&frame) == 3 && has_segment(&frame, icon.ax, icon.ay, icon.bx, icon.by),
               "the status mark is drawn while snap status is on");
        float mark_ax = icon.ax;
        float mark_ay = icon.ay;
        float mark_bx = icon.bx;
        float mark_by = icon.by;
        ucad_shell_toggle_status(&shell, UCAD_MENU_STATUS + UCAD_STATUS_SNAP);
        ucad_frame_reset(&frame);
        ucad_scene_build(&frame, jobs, &view, &layout, &shell, &tune, 1.5, 2.5, 1, 60.0, "test", &drawing);
        expect(count_marker(&frame) == 0 && !has_segment(&frame, mark_ax, mark_ay, mark_bx, mark_by),
               "hiding snap status removes the mark");
        ucad_frame_free(&frame);
        ucad_jobs_destroy(jobs);
    }
    ucad_drawing_free(&drawing);
}

static void test_card_menu(void)
{
    static const char *titles[] = {"Style",         "Layers",     "Drawing Units", "Hatch/Fill", "Global settings",
                                   "Object Snaps",  "Text",       "Line",          "Dimensions", "Open/Save"};
    static const int kinds[] = {UCAD_CARD_STYLE, UCAD_CARD_LAYERS, UCAD_CARD_UNITS,    UCAD_CARD_HATCH, UCAD_CARD_SETTINGS,
                                UCAD_CARD_OSNAP, UCAD_CARD_TEXT,   UCAD_CARD_LINE,     UCAD_CARD_DIM,   UCAD_CARD_FILE};
    expect(ucad_card_menu_count() == 10, "view lists every card");
    int listed = 1;
    for (int i = 0; i < 10; i++) {
        if (ucad_card_menu_kind(i) != kinds[i] || strcmp(ucad_card_menu_title(i), titles[i]) != 0) {
            listed = 0;
        }
    }
    expect(listed && ucad_card_menu_kind(10) == 0 && ucad_card_menu_title(-1)[0] == 0, "view names the cards in order");

    UcadShell shell;
    ucad_shell_init(&shell);
    UcadDrawing drawing;
    ucad_drawing_init(&drawing);
    ucad_shell_toggle_card(&shell, &drawing, UCAD_CARD_STYLE);
    expect(shell.card_count == 1 && shell.cards[0] == UCAD_CARD_STYLE && shell.panel_open &&
               ucad_shell_card_shown(&shell, UCAD_CARD_STYLE),
           "view shows style and checks it");
    ucad_shell_toggle_card(&shell, &drawing, UCAD_CARD_STYLE);
    expect(shell.card_count == 0 && !shell.panel_open && !ucad_shell_card_shown(&shell, UCAD_CARD_STYLE),
           "view closes style and clears the check");
    ucad_shell_show_style(&shell);
    ucad_shell_show_units(&shell);
    ucad_shell_show_hatch(&shell);
    ucad_shell_show_settings(&shell);
    expect(shell.card_count == 4, "four cards are open");
    ucad_shell_toggle_card(&shell, &drawing, UCAD_CARD_LINE);
    expect(shell.card_count == 5 && ucad_shell_card_shown(&shell, UCAD_CARD_LINE), "view opens a fifth card");
    ucad_shell_toggle_card(&shell, &drawing, UCAD_CARD_UNITS);
    expect(shell.card_count == 4 && !ucad_shell_card_shown(&shell, UCAD_CARD_UNITS) &&
               ucad_shell_card_shown(&shell, UCAD_CARD_STYLE),
           "view closes one open card");
    ucad_shell_toggle_card(&shell, &drawing, UCAD_CARD_FILE);
    expect(ucad_shell_card_shown(&shell, UCAD_CARD_FILE) && shell.file_edit == UCAD_FILE_OPEN && shell.card_count == 5,
           "view opens open/save");
    ucad_shell_toggle_card(&shell, &drawing, UCAD_CARD_FILE);
    expect(!ucad_shell_card_shown(&shell, UCAD_CARD_FILE) && shell.card_count == 4, "view closes open/save");
    ucad_panel_collapse(&shell);
    for (int i = 0; i < ucad_card_menu_count(); i++) {
        ucad_shell_toggle_card(&shell, &drawing, ucad_card_menu_kind(i));
    }
    expect(shell.card_count == ucad_card_menu_count(), "every card can be open");
    UcadLayout menu_layout;
    ucad_layout_build(&menu_layout, 900.0f, 360.0f, 1.0f, 0,
                      ucad_panel_width(&shell, &drawing, 900.0f, 360.0f, 1.0f));
    UcadPanelGeom menu_geom;
    ucad_panel_geometry(&shell, &menu_layout, &drawing, &menu_geom);
    float menu_view = menu_geom.y + menu_geom.h - menu_geom.body;
    expect(menu_geom.ncard == shell.card_count && menu_geom.gutter > 1.0f && menu_geom.content_h > menu_view,
           "a tall column draws a scrollbar");
    int file_i = file_card_index(&menu_geom);
    int format_row = file_row_of(&shell, UCAD_FILE_FORMAT);
    int browse_row = file_row_of(&shell, UCAD_FILE_OPEN_BROWSE);
    UcadUnitsBoxes file_boxes;
    ucad_file_boxes(1.0f, file_i >= 0 ? menu_geom.cards[file_i].x : 0.0f, &file_boxes);
    float view_top = menu_geom.body;
    float view_bot = menu_geom.y + menu_geom.h;
    float max_scroll = menu_geom.content_h - (view_bot - view_top);
    if (max_scroll < 0.0f) {
        max_scroll = 0.0f;
    }
    float format_at_rest = 0.0f;
    if (file_i >= 0 && format_row >= 0) {
        format_at_rest = file_box_top(&menu_geom.cards[file_i], &file_boxes, format_row, 1.0f);
    }
    shell.panel_scroll = format_at_rest - (view_bot - file_boxes.box_h * 0.45f);
    if (shell.panel_scroll < 0.0f) {
        shell.panel_scroll = 0.0f;
    }
    if (shell.panel_scroll > max_scroll) {
        shell.panel_scroll = max_scroll;
    }
    ucad_panel_geometry(&shell, &menu_layout, &drawing, &menu_geom);
    file_i = file_card_index(&menu_geom);
    float format_y = file_i >= 0 && format_row >= 0
                         ? file_box_top(&menu_geom.cards[file_i], &file_boxes, format_row, 1.0f)
                         : 0.0f;
    expect(file_i >= 0 && format_row >= 0 && format_y < view_bot - 1.0f &&
               format_y + file_boxes.box_h > view_bot + 1.0f,
           "the format field crosses the column bottom");
    float clip_r = menu_geom.x + menu_geom.w - menu_geom.gutter;
    UcadView menu_view_cam;
    ucad_view_init(&menu_view_cam, 16.0);
    UcadTuning menu_tune;
    ucad_tuning_default(&menu_tune);
    UcadFrame menu_frame;
    memset(&menu_frame, 0, sizeof menu_frame);
    UcadJobs *menu_jobs = ucad_jobs_create(0);
    expect(menu_jobs != NULL, "column clip jobs");
    if (menu_jobs) {
        ucad_frame_reset(&menu_frame);
        ucad_scene_build(&menu_frame, menu_jobs, &menu_view_cam, &menu_layout, &shell, &menu_tune, 0.0, 0.0, 0, 60.0,
                         "test", &drawing);
        expect(!column_ink_escapes(&menu_frame, menu_geom.x, view_top, clip_r, view_bot) &&
                   column_cut(&menu_frame, menu_geom.x, clip_r, view_bot),
               "a format field scrolled past the column stays inside it");
        float browse_at = file_i >= 0 && browse_row >= 0
                              ? file_box_top(&menu_geom.cards[file_i], &file_boxes, browse_row, 1.0f) + shell.panel_scroll
                              : 0.0f;
        shell.panel_scroll = browse_at - (view_bot - file_boxes.box_h * 0.45f);
        if (shell.panel_scroll < 0.0f) {
            shell.panel_scroll = 0.0f;
        }
        if (shell.panel_scroll > max_scroll) {
            shell.panel_scroll = max_scroll;
        }
        ucad_panel_geometry(&shell, &menu_layout, &drawing, &menu_geom);
        file_i = file_card_index(&menu_geom);
        float browse_y = file_i >= 0 && browse_row >= 0
                             ? file_box_top(&menu_geom.cards[file_i], &file_boxes, browse_row, 1.0f)
                             : 0.0f;
        expect(browse_row >= 0 && browse_y < view_bot - 1.0f && browse_y + file_boxes.box_h > view_bot + 1.0f,
               "a browse button crosses the column bottom");
        ucad_frame_reset(&menu_frame);
        ucad_scene_build(&menu_frame, menu_jobs, &menu_view_cam, &menu_layout, &shell, &menu_tune, 0.0, 0.0, 0, 60.0,
                         "test", &drawing);
        int browse_cut = 0;
        for (int i = 0; i < menu_frame.rect_count; i++) {
            UcadRect rect = menu_frame.rects[i];
            if (same_rgb(rect.color, 0x333333) && rect.x >= menu_geom.x - 1.0f && rect.x <= clip_r &&
                fabsf(rect.y + rect.h - view_bot) < 0.2f) {
                browse_cut = 1;
            }
        }
        expect(!column_ink_escapes(&menu_frame, menu_geom.x, view_top, clip_r, view_bot) && browse_cut,
               "a browse button scrolled past the column stays inside it");
        ucad_frame_free(&menu_frame);
        ucad_jobs_destroy(menu_jobs);
    }
    ucad_shell_quit(&shell, &drawing);
    expect(shell.request_quit == 1 && shell.close_phase == 0, "quit from the menu leaves a clean drawing");
    drawing.modified = 1;
    shell.request_quit = 0;
    ucad_shell_quit(&shell, &drawing);
    expect(shell.request_quit == 0 && shell.close_phase == 1, "quit from the menu asks before discarding a change");
    ucad_drawing_free(&drawing);
}

static void test_measure(void)
{
    UcadTuning tune;
    ucad_tuning_default(&tune);
    UcadView view;
    ucad_view_init(&view, 16.0);
    UcadShell shell;
    ucad_shell_init(&shell);
    UcadDrawing drawing;
    ucad_drawing_init(&drawing);
    char text[64];
    char error[64];
    double value = 0.0;
    const char *end = NULL;

    ucad_format_length(&drawing, 10.0, text, sizeof text);
    expect(strcmp(text, "10.0000") == 0, "decimal length uses four places");
    ucad_format_angle(&drawing, 0.0, text, sizeof text);
    expect(strcmp(text, "0") == 0, "a horizontal angle is 0 at the default precision");

    expect(ucad_units_set_insunits(&drawing, 4), "millimeters");
    expect(ucad_parse_measure(&drawing, "45mm", &value, &end, error, sizeof error) == 1 && end && *end == 0 &&
               near(value, 45.0),
           "45mm in a millimeter drawing is 45");
    expect(ucad_parse_measure(&drawing, "1\"", &value, &end, error, sizeof error) == 1 && end && *end == 0 &&
               near(value, 25.4),
           "one inch in a millimeter drawing is 25.4");
    expect(ucad_units_set_insunits(&drawing, 1), "inches");
    expect(ucad_parse_measure(&drawing, "500mil", &value, &end, error, sizeof error) == 1 && end && *end == 0 &&
               near(value, 0.5),
           "500mil in an inch drawing is 0.5");
    expect(ucad_units_set_insunits(&drawing, 0), "unitless");
    expect(ucad_parse_measure(&drawing, "3'", &value, &end, error, sizeof error) == 1 && end && *end == 0 &&
               near(value, 36.0),
           "3 feet in a unitless drawing is 36");
    expect(ucad_parse_measure(&drawing, "3'-4-1/2\"", &value, &end, error, sizeof error) == 1 && end && *end == 0 &&
               near(value, 40.5),
           "feet and inches with a fraction stay one token");
    expect(ucad_parse_measure(&drawing, "1/2\"", &value, &end, error, sizeof error) == 1 && end && *end == 0 &&
               near(value, 0.5),
           "a bare inch fraction is half an inch");
    error[0] = 0;
    expect(ucad_parse_measure(&drawing, "45mm", &value, &end, error, sizeof error) == -1 &&
               strcmp(error, "Drawing unit is unitless") == 0,
           "a metric suffix on a unitless drawing is refused");
    error[0] = 0;
    expect(ucad_parse_measure(&drawing, "1A", &value, &end, error, sizeof error) == -1 &&
               strcmp(error, "Drawing unit is unitless") == 0,
           "an angstrom on a unitless drawing is refused");
    error[0] = 0;
    expect(ucad_parse_measure(&drawing, "1pm", &value, &end, error, sizeof error) == -1 &&
               strcmp(error, "Drawing unit is unitless") == 0,
           "a picometer on a unitless drawing is refused");
    expect(ucad_parse_measure(&drawing, "1AU", &value, &end, error, sizeof error) == 0,
           "a letter after A is not an angstrom");

    expect(ucad_units_set_insunits(&drawing, 11), "angstroms");
    expect(ucad_parse_measure(&drawing, "1A", &value, &end, error, sizeof error) == 1 && end && *end == 0 &&
               near(value, 1.0),
           "1A in an angstrom drawing is 1");
    expect(ucad_parse_measure(&drawing, "1a", &value, &end, error, sizeof error) == 1 && end && *end == 0 &&
               near(value, 1.0),
           "1a is the same angstrom");
    expect(ucad_parse_measure(&drawing, "100pm", &value, &end, error, sizeof error) == 1 && end && *end == 0 &&
               near(value, 1.0),
           "100pm in an angstrom drawing is 1");
    expect(ucad_parse_measure(&drawing, "1PM", &value, &end, error, sizeof error) == 1 && end && *end == 0 &&
               near(value, 0.01),
           "1PM in an angstrom drawing is 0.01");
    expect(ucad_parse_measure(&drawing, "1nm", &value, &end, error, sizeof error) == 1 && end && *end == 0 &&
               near(value, 10.0),
           "1nm in an angstrom drawing is 10");
    expect(ucad_units_set_insunits(&drawing, 1), "inches for angstroms");
    expect(ucad_parse_measure(&drawing, "254000000A", &value, &end, error, sizeof error) == 1 && end && *end == 0 &&
               near(value, 1.0),
           "254000000A in an inch drawing is one inch");
    expect(ucad_parse_measure(&drawing, "25400000000pm", &value, &end, error, sizeof error) == 1 && end &&
               *end == 0 && near(value, 1.0),
           "25400000000pm in an inch drawing is one inch");

    ucad_shell_init(&shell);
    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    submit_text(&shell, &view, &tune, &drawing, "line 0,0 +10");
    expect(shell.draw_mode == UCAD_DRAW_LINE && !shell.aim_valid && has_line(&drawing, 0.0, 0.0, 10.0, 0.0),
           "a distance with no pointer runs east");

    ucad_shell_init(&shell);
    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    submit_text(&shell, &view, &tune, &drawing, "line 0,0");
    ucad_shell_set_aim(&shell, 0.0, 4.0);
    submit_text(&shell, &view, &tune, &drawing, "+10");
    expect(has_line(&drawing, 0.0, 0.0, 0.0, 10.0), "a distance follows the pointer");

    ucad_shell_init(&shell);
    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    expect(ucad_units_set_insunits(&drawing, 4), "millimeters for an absolute point");
    submit_text(&shell, &view, &tune, &drawing, "line 0,0 +10mm,0");
    expect(has_line(&drawing, 0.0, 0.0, 10.0, 0.0), "a suffixed pair stays an absolute point");
    ucad_shell_key(&shell, UCAD_KEY_ESCAPE, 1);
    submit_text(&shell, &view, &tune, &drawing, "line 5,5 +10mm,0");
    expect(has_line(&drawing, 5.0, 5.0, 10.0, 0.0), "the leading plus is not a relative point");

    ucad_shell_init(&shell);
    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    submit_text(&shell, &view, &tune, &drawing, "line 0,0 @10<90");
    expect(has_line(&drawing, 0.0, 0.0, 0.0, 10.0), "a polar point is not a direct distance");
    ucad_shell_key(&shell, UCAD_KEY_ESCAPE, 1);
    expect(ucad_units_set_insunits(&drawing, 4), "millimeters for polar");
    submit_text(&shell, &view, &tune, &drawing, "line 0,0 @10mm<90");
    expect(has_line(&drawing, 0.0, 0.0, 0.0, 10.0), "a suffix converts the polar radius");
    ucad_shell_key(&shell, UCAD_KEY_ESCAPE, 1);
    expect(ucad_units_set_insunits(&drawing, 0), "unitless for feet");
    submit_text(&shell, &view, &tune, &drawing, "line 0,0 @3'<45");
    expect(has_line(&drawing, 0.0, 0.0, 36.0 * cos(45.0 * 3.141592653589793 / 180.0),
                    36.0 * sin(45.0 * 3.141592653589793 / 180.0)),
           "feet convert before the polar angle");

    ucad_shell_init(&shell);
    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    submit_text(&shell, &view, &tune, &drawing, "line +10");
    expect(strcmp(shell.status, "Point or option keyword required.") == 0 && ucad_drawing_model_count(&drawing) == 0,
           "the first point does not take a distance");

    ucad_shell_init(&shell);
    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    submit_text(&shell, &view, &tune, &drawing, "rect 0,0 +10");
    expect(strcmp(shell.status, "Point or option keyword required.") == 0 && shell.draw_mode == UCAD_DRAW_RECT &&
               ucad_drawing_model_count(&drawing) == 0,
           "a rectangle still wants a corner");

    ucad_shell_init(&shell);
    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    submit_text(&shell, &view, &tune, &drawing, "line 0,0");
    ucad_shell_set_aim(&shell, 0.0, 0.0);
    submit_text(&shell, &view, &tune, &drawing, "+10");
    expect(strcmp(shell.status, "Points are coincident.") == 0 && ucad_drawing_model_count(&drawing) == 0,
           "a pointer on the last point does not place a distance");

    ucad_shell_init(&shell);
    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    submit_text(&shell, &view, &tune, &drawing, "line 0,0 -5");
    expect(strcmp(shell.status, "Value must be positive and nonzero.") == 0 &&
               ucad_drawing_model_count(&drawing) == 0,
           "a negative distance is refused");

    ucad_shell_init(&shell);
    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    submit_text(&shell, &view, &tune, &drawing, "line 0,0 45mm");
    expect(strcmp(shell.status, "Drawing unit is unitless") == 0 && ucad_drawing_model_count(&drawing) == 0,
           "a metric distance on a unitless drawing is refused");
    ucad_shell_key(&shell, UCAD_KEY_ESCAPE, 1);
    submit_text(&shell, &view, &tune, &drawing, "line 0,0 +1A");
    expect(strcmp(shell.status, "Drawing unit is unitless") == 0 && ucad_drawing_model_count(&drawing) == 0,
           "an angstrom distance on a unitless drawing is refused");

    ucad_shell_init(&shell);
    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    expect(ucad_units_set_insunits(&drawing, 11), "angstroms for a distance");
    submit_text(&shell, &view, &tune, &drawing, "line 0,0 +10A");
    expect(has_line(&drawing, 0.0, 0.0, 10.0, 0.0), "10A with no pointer runs east");
    ucad_shell_key(&shell, UCAD_KEY_ESCAPE, 1);
    submit_text(&shell, &view, &tune, &drawing, "line 0,0 100pm,0");
    expect(has_line(&drawing, 0.0, 0.0, 1.0, 0.0), "100pm,0 in an angstrom drawing is the point (1, 0)");

    ucad_shell_init(&shell);
    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    expect(ucad_units_set_insunits(&drawing, 4), "millimeters for a circle");
    submit_text(&shell, &view, &tune, &drawing, "circle 0,0 45mm");
    const UcadEntity *circle = last_circle(&drawing);
    expect(circle && near(circle->u0, 45.0), "a circle radius accepts a suffix");
    submit_text(&shell, &view, &tune, &drawing, "circle 0,0 d 2\"");
    circle = last_circle(&drawing);
    expect(circle && near(circle->u0, 25.4), "a diameter uses the same suffix");

    ucad_shell_init(&shell);
    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    expect(ucad_drawing_add_line(&drawing, 0.0, 0.0, 4.0, 0.0), "move distance line");
    drawing.entities[0].selected = 1;
    submit_text(&shell, &view, &tune, &drawing, "move 0,0");
    ucad_shell_set_aim(&shell, 0.0, 3.0);
    submit_text(&shell, &view, &tune, &drawing, "+10");
    expect(strcmp(shell.status, "Move") == 0 && has_line(&drawing, 0.0, 10.0, 4.0, 10.0),
           "move takes a distance on the second point");

    ucad_shell_init(&shell);
    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    expect(ucad_drawing_add_line(&drawing, 0.0, 0.0, 4.0, 0.0), "rotate suffix line");
    drawing.entities[0].selected = 1;
    submit_text(&shell, &view, &tune, &drawing, "rotate 0,0 45mm");
    expect(strcmp(shell.status, "Point or option keyword required.") == 0 &&
               has_line(&drawing, 0.0, 0.0, 4.0, 0.0),
           "a rotate angle does not take a length suffix");

    ucad_shell_init(&shell);
    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    expect(ucad_units_set_insunits(&drawing, 1), "inches for a return trip");
    submit_text(&shell, &view, &tune, &drawing, "line 0,0");
    ucad_shell_set_aim(&shell, 0.2, -4.0);
    submit_text(&shell, &view, &tune, &drawing, "+25.4mm");
    expect(has_line(&drawing, 0.0, 0.0, 0.0, -1.0), "25.4mm down in an inch drawing is one inch");
    ucad_shell_set_aim(&shell, -0.15, 3.0);
    submit_text(&shell, &view, &tune, &drawing, "+1\"");
    expect(has_line(&drawing, 0.0, -1.0, 0.0, 0.0), "one inch back up meets the start");

    ucad_shell_init(&shell);
    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    expect(ucad_units_set_insunits(&drawing, 4), "millimeters for a return trip");
    submit_text(&shell, &view, &tune, &drawing, "line 0,0");
    ucad_shell_set_aim(&shell, 0.4, -8.0);
    submit_text(&shell, &view, &tune, &drawing, "25.4mm");
    expect(has_line(&drawing, 0.0, 0.0, 0.0, -25.4), "25.4mm down in a millimeter drawing is 25.4");
    ucad_shell_set_aim(&shell, -0.3, 10.0);
    submit_text(&shell, &view, &tune, &drawing, "1\"");
    expect(has_line(&drawing, 0.0, -25.4, 0.0, 0.0), "one inch up meets a 25.4mm descent");

    ucad_shell_init(&shell);
    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    submit_text(&shell, &view, &tune, &drawing, "line 0,0");
    ucad_shell_set_aim(&shell, 1.73205080757, 1.0);
    submit_text(&shell, &view, &tune, &drawing, "+10");
    expect(has_line(&drawing, 0.0, 0.0, 10.0 * 1.73205080757 / hypot(1.73205080757, 1.0),
                    10.0 * 1.0 / hypot(1.73205080757, 1.0)),
           "a pointer 30 degrees off an axis keeps that angle");

    ucad_shell_init(&shell);
    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    expect(ucad_units_set_insunits(&drawing, 1), "inches for a radius distance");
    submit_text(&shell, &view, &tune, &drawing, "circle 0,0 +2\"");
    {
        const UcadEntity *radius = last_circle(&drawing);
        expect(radius && near(radius->u0, 2.0) && strcmp(shell.status, "Circle") == 0,
               "a circle radius places the circle at the typed distance");
    }
    submit_text(&shell, &view, &tune, &drawing, "circle 0,0 10");
    submit_text(&shell, &view, &tune, &drawing, "dimradius");
    submit_text(&shell, &view, &tune, &drawing, "10,0");
    ucad_shell_set_aim(&shell, 4.0, 0.3);
    submit_text(&shell, &view, &tune, &drawing, "+2\"");
    {
        const UcadEntity *dim = NULL;
        for (int i = 0; i < drawing.ent_count; i++) {
            if (drawing.entities[i].kind == UCAD_ENT_DIM && drawing.entities[i].flags == UCAD_DIM_RADIUS) {
                dim = &drawing.entities[i];
            }
        }
        expect(dim && strcmp(shell.status, "Dimradius") == 0 && near(dim->u0, 2.0) && near(dim->u1, 0.0),
               "dimradius places a point at the typed distance");
    }

    ucad_shell_init(&shell);
    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    shell.draw_mode = UCAD_DRAW_LINE;
    shell.draw_points = 1;
    shell.draw_x = 0.0;
    shell.draw_y = 0.0;
    UcadLayout layout;
    ucad_layout_build(&layout, 800.0f, 600.0f, 1.0f, 0, 0.0f);
    UcadFrame frame;
    memset(&frame, 0, sizeof frame);
    UcadJobs *jobs = ucad_jobs_create(0);
    expect(jobs != NULL, "length readout job pool");
    if (jobs) {
        ucad_scene_build(&frame, jobs, &view, &layout, &shell, &tune, 10.0, 0.0, 1, 60.0, "test", &drawing);
        const char *label = "10.0000  0";
        float text_scale = 2.0f * layout.scale;
        float tw = ucad_text_width(label, text_scale);
        float th = 8.0f * text_scale;
        double gap = (double)th * 0.5 + 4.0 * (double)layout.scale;
        double mx = 0.0;
        double my = 0.0;
        ucad_view_world_to_screen(&view, layout.viewport, 5.0, 0.0, &mx, &my);
        float tx = (float)mx - tw * 0.5f;
        float ty = (float)(my - gap) - th * 0.5f;
        int glyphs = 0;
        for (int i = 0; i < frame.glyph_count; i++) {
            UcadGlyph glyph = frame.glyphs[i];
            if (glyph.color.r > 0.99f && glyph.color.g > 0.99f && glyph.color.b > 0.99f && glyph.color.a > 0.99f &&
                glyph.x >= tx - 2.0f && glyph.x <= tx + tw + 2.0f && glyph.y >= ty - 2.0f &&
                glyph.y <= ty + th + 2.0f) {
                glyphs++;
            }
        }
        expect(glyphs == 8, "the line preview shows the formatted length");
        ucad_frame_free(&frame);
        ucad_jobs_destroy(jobs);
    }

    ucad_shell_init(&shell);
    submit_text(&shell, &view, &tune, NULL, "help");
    expect(strlen(shell.status) == 318 && strncmp(shell.status, "help  -units", 12) == 0, "help is unchanged");
    ucad_drawing_free(&drawing);
}

static void test_dimradius(void)
{
    UcadTuning tune;
    ucad_tuning_default(&tune);
    tune.smooth_tau_sec = 0.0;
    UcadView view;
    ucad_view_init(&view, 16.0);
    UcadShell shell;
    ucad_shell_init(&shell);
    shell.osnap_on = 0;
    UcadDrawing drawing;
    ucad_drawing_init(&drawing);
    UcadDimGeom geom;

    expect(ucad_drawing_add_dim_linear(&drawing, 0.0, 0.0, 10.0, 0.0, 5.0, 2.0, 0.0, NULL) &&
               drawing.entities[0].flags == 0,
           "a linear dimension is not a radius");
    expect(ucad_dim_geom(&drawing, &drawing.entities[0], &geom) && !geom.radial && strcmp(geom.text, "10.0000") == 0,
           "a linear dimension still measures without an R");
    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    expect(!ucad_drawing_add_dim_radius(&drawing, 0.0, 0.0, 10.0, 0.0, 0.0, NULL), "a radius on the center is refused");
    expect(!ucad_drawing_add_dim_radius(&drawing, 0.0, 0.0, 0.0, 15.0, 0.0, NULL), "a zero radius is refused");
    expect(ucad_drawing_add_dim_radius(&drawing, 0.0, 0.0, 10.0, 15.0, 0.0, NULL), "outside radius");
    expect(drawing.entities[0].kind == UCAD_ENT_DIM && drawing.entities[0].flags == UCAD_DIM_RADIUS &&
               drawing.modified,
           "a radius dimension is marked and changes the drawing");
    expect(ucad_dim_geom(&drawing, &drawing.entities[0], &geom) && geom.radial && near(geom.measure, 10.0) &&
               strcmp(geom.text, "R10.0000") == 0,
           "an outside radius measures 10 and prefixes R");
    expect(near(geom.arrow0[0], 10.0) && near(geom.arrow0[1], 0.0) && near(geom.arrow0[2], 11.0) &&
               near(geom.dim[0], 0.0) && near(geom.dim[2], 15.0) && near(geom.text_x, 15.0) && near(geom.text_y, 0.75),
           "the outside arrow is on the circle and the text is past it");
    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    expect(ucad_drawing_add_dim_radius(&drawing, 0.0, 0.0, 10.0, 4.0, 0.0, NULL), "inside radius");
    expect(ucad_dim_geom(&drawing, &drawing.entities[0], &geom) && near(geom.measure, 10.0) &&
               near(geom.arrow0[0], 10.0) && near(geom.arrow0[2], 9.0) && near(geom.dim[2], 10.0) &&
               near(geom.text_x, 5.0) && near(geom.text_y, 0.75),
           "an inside radius keeps the text on the line and the arrow toward the arc");
    ucad_units_set_lunits(&drawing, 4);
    expect(ucad_dim_geom(&drawing, &drawing.entities[0], &geom) && strcmp(geom.text, "R10\"") == 0,
           "a radius follows the length format");
    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    expect(ucad_drawing_add_dim_radius(&drawing, 0.0, 0.0, 10.0, 15.0, 0.0, "AB") &&
               ucad_dim_geom(&drawing, &drawing.entities[0], &geom) && strcmp(geom.text, "AB") == 0,
           "a radius override replaces the R");

    drawing.entities[0].selected = 1;
    expect(ucad_entities_move(&drawing, 3.0, 4.0) == 1, "move a radius");
    expect(ucad_dim_geom(&drawing, &drawing.entities[0], &geom) && near(geom.measure, 10.0) &&
               near(geom.arrow0[0], 13.0) && near(geom.arrow0[1], 4.0),
           "moving a radius keeps the measurement");
    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    expect(ucad_drawing_add_dim_radius(&drawing, 0.0, 0.0, 10.0, 15.0, 0.0, NULL), "rotate radius");
    drawing.entities[0].selected = 1;
    expect(ucad_entities_rotate(&drawing, 0.0, 0.0, 90.0, 0) == 1, "rotate the radius");
    expect(ucad_dim_geom(&drawing, &drawing.entities[0], &geom) && near(geom.measure, 10.0) &&
               near(geom.arrow0[0], 0.0) && near(geom.arrow0[1], 10.0),
           "rotating a radius turns the arrow with the circle");
    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    expect(ucad_drawing_add_dim_radius(&drawing, 0.0, 0.0, 10.0, 15.0, 0.0, NULL), "mirror radius");
    drawing.entities[0].selected = 1;
    expect(ucad_entities_mirror(&drawing, 0.0, 0.0, 0.0, 1.0, 0) == 1, "mirror the radius");
    expect(ucad_dim_geom(&drawing, &drawing.entities[0], &geom) && near(geom.measure, 10.0) &&
               near(geom.arrow0[0], -10.0) && near(geom.arrow0[1], 0.0) && near(geom.text_x, -15.0),
           "mirroring a radius reflects the arrow");

    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    expect(ucad_drawing_add_line(&drawing, 0.0, 0.0, 20.0, 0.0) && ucad_drawing_add_circle(&drawing, 0.0, 0.0, 10.0),
           "a line and a circle share a point");
    double cx = 0.0;
    double cy = 0.0;
    double radius = 0.0;
    expect(ucad_dim_radius_at(&drawing, 10.0, 0.0, 0.0, &cx, &cy, &radius) && near(cx, 0.0) && near(radius, 10.0),
           "a radius pick prefers the circle under a line");
    expect(!ucad_dim_radius_at(&drawing, 0.0, 0.0, 0.0, &cx, &cy, &radius), "the center is not the circle");
    expect(write_text("/tmp/ucad-dimradius-arc.dxf",
                      "0\nSECTION\n2\nENTITIES\n0\nARC\n8\n0\n10\n0\n20\n0\n40\n10\n50\n0\n51\n90\n0\nENDSEC\n0\nEOF\n"),
           "write an arc");
    UcadDrawing arc;
    ucad_drawing_init(&arc);
    char error[128];
    expect(ucad_dxf_load(&arc, "/tmp/ucad-dimradius-arc.dxf", error, sizeof error), "load an arc");
    expect(ucad_dim_radius_at(&arc, 10.0, 0.0, 0.0, &cx, &cy, &radius) && near(radius, 10.0),
           "a radius pick hits the start of an arc");
    expect(ucad_dim_radius_at(&arc, 0.0, 10.0, 0.0, &cx, &cy, &radius), "a radius pick hits the end of an arc");
    expect(!ucad_dim_radius_at(&arc, 0.0, -10.0, 0.0, &cx, &cy, &radius), "the open side of an arc is a miss");
    remove("/tmp/ucad-dimradius-arc.dxf");
    ucad_drawing_free(&arc);

    ucad_shell_init(&shell);
    shell.osnap_on = 0;
    submit_text(&shell, &view, &tune, &drawing, "dimradius");
    expect(strcmp(shell.status, "Select arc or circle:") == 0 && shell.pick_phase == UCAD_PICK_DIM_RADIUS &&
               shell.card_count == 1 && shell.cards[0] == UCAD_CARD_DIM,
           "dimradius asks for an arc or a circle and opens the dimensions card");
    submit_text(&shell, &view, &tune, &drawing, "0,0");
    expect(strcmp(shell.status, "No object.") == 0 && shell.pick_phase == UCAD_PICK_DIM_RADIUS,
           "a miss stays on the radius prompt");
    submit_text(&shell, &view, &tune, &drawing, "");
    expect(strcmp(shell.status, "Ready") == 0 && shell.pick_phase == UCAD_PICK_NONE &&
               count_kind(&drawing, UCAD_ENT_DIM) == 0,
           "enter ends a radius before a pick");
    submit_text(&shell, &view, &tune, &drawing, "dimradius");
    submit_text(&shell, &view, &tune, &drawing, "10,0");
    expect(strcmp(shell.status, "Specify dimension line location or [Text]:") == 0 &&
               shell.pick_phase == UCAD_PICK_DIM_RADIUS_PLACE,
           "a point on the circle asks for the dimension line");
    submit_text(&shell, &view, &tune, &drawing, "h");
    expect(strcmp(shell.status, "Point or option keyword required.") == 0 &&
               shell.pick_phase == UCAD_PICK_DIM_RADIUS_PLACE,
           "horizontal is not a radius option");
    submit_text(&shell, &view, &tune, &drawing, "0,0");
    expect(strcmp(shell.status, "Points are coincident.") == 0 && shell.pick_phase == UCAD_PICK_DIM_RADIUS_PLACE,
           "the center is not a radius location");
    submit_text(&shell, &view, &tune, &drawing, "t");
    expect(strcmp(shell.status, "Enter dimension text <measured>:") == 0 && shell.pick_phase == UCAD_PICK_DIM_TEXT,
           "text asks for the radius override");
    submit_text(&shell, &view, &tune, &drawing, "");
    expect(shell.dim_text[0] == 0 && shell.pick_phase == UCAD_PICK_DIM_RADIUS_PLACE,
           "enter keeps the measured radius");
    submit_text(&shell, &view, &tune, &drawing, "15,0");
    expect(strcmp(shell.status, "Dimradius") == 0 && count_kind(&drawing, UCAD_ENT_DIM) == 1, "one radius is placed");
    expect(ucad_dim_geom(&drawing, &drawing.entities[drawing.ent_count - 1], &geom) && near(geom.measure, 10.0) &&
               strcmp(geom.text, "R10.0000") == 0 && near(geom.arrow0[0], 10.0) && near(geom.arrow0[1], 0.0),
           "the command measures the circle");

    ucad_shell_key(&shell, UCAD_KEY_ESCAPE, 1);
    ucad_shell_text(&shell, 'd');
    {
        char ghost[80];
        ucad_shell_completion(&shell, &view, &tune, 2.0f, &drawing, ghost, sizeof ghost);
        expect(strcmp(ghost, "imlinear") == 0, "d still completes to dimlinear");
    }
    ucad_shell_key(&shell, UCAD_KEY_ESCAPE, 1);
    ucad_shell_text(&shell, 'd');
    ucad_shell_text(&shell, 'i');
    ucad_shell_text(&shell, 'm');
    ucad_shell_text(&shell, 'r');
    {
        char ghost[80];
        ucad_shell_completion(&shell, &view, &tune, 2.0f, &drawing, ghost, sizeof ghost);
        expect(strcmp(ghost, "adius") == 0, "dimr completes to dimradius");
    }
    ucad_shell_key(&shell, UCAD_KEY_ESCAPE, 1);
    submit_text(&shell, &view, &tune, &drawing, "help");
    expect(strstr(shell.status, "dimradius") == NULL && strlen(shell.status) == 318, "help omits dimradius");
    submit_text(&shell, &view, &tune, &drawing, "line");
    submit_text(&shell, &view, &tune, &drawing, "dimradius");
    expect(shell.draw_mode == UCAD_DRAW_LINE && strcmp(shell.status, "Point or option keyword required.") == 0,
           "dimradius during line is a point keyword");
    ucad_shell_key(&shell, UCAD_KEY_ESCAPE, 1);

    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    expect(ucad_drawing_add_dim_radius(&drawing, 0.0, 0.0, 10.0, 15.0, 0.0, NULL), "save radius");
    int unwritten = -1;
    expect(ucad_dxf_save(&drawing, "/tmp/ucad-dimradius.dxf", &unwritten, error, sizeof error) && unwritten == 0,
           "a radius writes");
    expect(file_contains("/tmp/ucad-dimradius.dxf", "70\n4\n3\nSTANDARD\n") &&
               file_contains("/tmp/ucad-dimradius.dxf", "15\n10\n25\n0\n") &&
               file_contains("/tmp/ucad-dimradius.dxf", "R10.0000"),
           "a radius is group 70 value 4 with the arrow point and the R text");
    UcadDrawing back;
    ucad_drawing_init(&back);
    expect(ucad_dxf_load(&back, "/tmp/ucad-dimradius.dxf", error, sizeof error), "a radius reloads");
    expect(ucad_drawing_model_count(&back) == 1 && nth_kind(&back, UCAD_ENT_INSERT, 0) && !nth_kind(&back, UCAD_ENT_DIM, 0),
           "a saved radius comes back as an insert");
    double minx = 0.0;
    double miny = 0.0;
    double maxx = 0.0;
    double maxy = 0.0;
    expect(ucad_drawing_bounds(&back, &minx, &miny, &maxx, &maxy) && minx <= 0.05 && maxx >= 14.95,
           "the reloaded picture covers the radial line");
    remove("/tmp/ucad-dimradius.dxf");
    ucad_drawing_free(&back);

    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    expect(ucad_drawing_add_dim_linear(&drawing, 0.0, 0.0, 10.0, 0.0, 5.0, 2.0, 0.0, NULL), "save a linear beside it");
    unwritten = -1;
    expect(ucad_dxf_save(&drawing, "/tmp/ucad-dimradius-linear.dxf", &unwritten, error, sizeof error) && unwritten == 0 &&
               file_contains("/tmp/ucad-dimradius-linear.dxf", "70\n0\n3\nSTANDARD\n") &&
               !file_contains("/tmp/ucad-dimradius-linear.dxf", "70\n4\n3\nSTANDARD\n"),
           "a linear dimension does not take the radius type");
    remove("/tmp/ucad-dimradius-linear.dxf");
    ucad_drawing_free(&drawing);
}

static void expect_prefix(UcadShell *shell, UcadView *view, UcadTuning *tune, UcadDrawing *drawing,
                          const char *typed, const char *ghost, const char *message)
{
    ucad_shell_key(shell, UCAD_KEY_ESCAPE, 1);
    for (const char *p = typed; p && *p; p++) {
        ucad_shell_text(shell, (unsigned char)*p);
    }
    char out[80];
    ucad_shell_completion(shell, view, tune, 2.0f, drawing, out, sizeof out);
    expect(strcmp(out, ghost) == 0, message);
}

static int arc_stored(const UcadDrawing *drawing, double cx, double cy, double radius, double a0, double a1)
{
    const UcadEntity *arc = nth_kind(drawing, UCAD_ENT_ARC, 0);
    return arc && near(arc->x, cx) && near(arc->y, cy) && near(arc->u0, radius) && near(arc->u1, a0) &&
           near(arc->u2, a1);
}

static void test_arc(void)
{
    UcadTuning tune;
    ucad_tuning_default(&tune);
    tune.smooth_tau_sec = 0.0;
    UcadView view;
    ucad_view_init(&view, 16.0);
    UcadShell shell;
    ucad_shell_init(&shell);
    shell.osnap_on = 0;
    UcadDrawing drawing;
    ucad_drawing_init(&drawing);

    expect(!ucad_drawing_add_arc(&drawing, 0.0, 0.0, 10.0, 0.0, 0.0), "equal arc angles are refused");
    expect(!ucad_drawing_add_arc(&drawing, 0.0, 0.0, 0.0, 0.0, 90.0), "a zero arc radius is refused");

    submit_text(&shell, &view, &tune, &drawing, "arc");
    expect(strcmp(shell.status, "Specify start point of arc or [Center]:") == 0 && shell.draw_mode == UCAD_DRAW_ARC &&
               shell.circle_kind == UCAD_ARC_3P,
           "arc starts at three points");
    submit_text(&shell, &view, &tune, &drawing, "");
    expect(strcmp(shell.status, "Ready") == 0 && shell.draw_mode == UCAD_DRAW_NONE &&
               count_kind(&drawing, UCAD_ENT_ARC) == 0,
           "enter at the first arc prompt ends ready");
    submit_text(&shell, &view, &tune, &drawing, "arc");
    ucad_shell_key(&shell, UCAD_KEY_ESCAPE, 1);
    expect(strcmp(shell.status, "*Cancel*") == 0 && shell.draw_mode == UCAD_DRAW_NONE &&
               count_kind(&drawing, UCAD_ENT_ARC) == 0,
           "escape cancels an arc");

    submit_text(&shell, &view, &tune, &drawing, "arc");
    submit_text(&shell, &view, &tune, &drawing, "10,0");
    submit_text(&shell, &view, &tune, &drawing, "0,10");
    submit_text(&shell, &view, &tune, &drawing, "-10,0");
    expect(strcmp(shell.status, "Arc") == 0 && count_kind(&drawing, UCAD_ENT_ARC) == 1 &&
               arc_stored(&drawing, 0.0, 0.0, 10.0, 0.0, 180.0),
           "three points store the counterclockwise semicircle");
    submit_text(&shell, &view, &tune, &drawing, "dimradius");
    submit_text(&shell, &view, &tune, &drawing, "0,-10");
    expect(strcmp(shell.status, "No object.") == 0 && shell.pick_phase == UCAD_PICK_DIM_RADIUS,
           "the open side of a new arc is a miss");
    submit_text(&shell, &view, &tune, &drawing, "0,10");
    expect(strcmp(shell.status, "Specify dimension line location or [Text]:") == 0 &&
               shell.pick_phase == UCAD_PICK_DIM_RADIUS_PLACE,
           "dimradius picks the new arc");
    ucad_shell_key(&shell, UCAD_KEY_ESCAPE, 1);

    submit_text(&shell, &view, &tune, &drawing, "arc");
    submit_text(&shell, &view, &tune, &drawing, "0,0");
    submit_text(&shell, &view, &tune, &drawing, "1,0");
    submit_text(&shell, &view, &tune, &drawing, "2,0");
    expect(strcmp(shell.status, "Arc does not exist.") == 0 && shell.draw_mode == UCAD_DRAW_ARC &&
               count_kind(&drawing, UCAD_ENT_ARC) == 1,
           "collinear points stay in the arc command");
    ucad_shell_key(&shell, UCAD_KEY_ESCAPE, 1);

    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    ucad_shell_init(&shell);
    shell.osnap_on = 0;
    submit_text(&shell, &view, &tune, &drawing, "arc");
    submit_text(&shell, &view, &tune, &drawing, "c");
    expect(strcmp(shell.status, "Specify center point of arc:") == 0 && shell.circle_kind == UCAD_ARC_CSE,
           "center on the first prompt is center start end");
    submit_text(&shell, &view, &tune, &drawing, "0,0");
    expect(strcmp(shell.status, "Specify start point of arc:") == 0, "center start end asks for the start");
    submit_text(&shell, &view, &tune, &drawing, "10,0");
    expect(strcmp(shell.status, "Specify end point of arc or [Angle]:") == 0, "center start end asks for the end");
    submit_text(&shell, &view, &tune, &drawing, "0,10");
    expect(strcmp(shell.status, "Arc") == 0 && arc_stored(&drawing, 0.0, 0.0, 10.0, 0.0, 90.0),
           "center start end stores 0 to 90");

    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    ucad_shell_init(&shell);
    shell.osnap_on = 0;
    submit_text(&shell, &view, &tune, &drawing, "arc");
    submit_text(&shell, &view, &tune, &drawing, "10,0");
    expect(strcmp(shell.status, "Specify second point of arc or [Center]:") == 0, "the second prompt offers center");
    submit_text(&shell, &view, &tune, &drawing, "c");
    expect(strcmp(shell.status, "Specify center point of arc:") == 0 && shell.circle_kind == UCAD_ARC_SCE,
           "center on the second prompt is start center end");
    submit_text(&shell, &view, &tune, &drawing, "0,0");
    expect(strcmp(shell.status, "Specify end point of arc or [Angle]:") == 0, "start center end asks for the end");
    submit_text(&shell, &view, &tune, &drawing, "0,10");
    expect(strcmp(shell.status, "Arc") == 0 && arc_stored(&drawing, 0.0, 0.0, 10.0, 0.0, 90.0),
           "start center end stores 0 to 90");

    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    ucad_shell_init(&shell);
    shell.osnap_on = 0;
    submit_text(&shell, &view, &tune, &drawing, "arc");
    submit_text(&shell, &view, &tune, &drawing, "c");
    submit_text(&shell, &view, &tune, &drawing, "0,0");
    submit_text(&shell, &view, &tune, &drawing, "10,0");
    submit_text(&shell, &view, &tune, &drawing, "a");
    expect(strcmp(shell.status, "Specify included angle:") == 0 && shell.circle_kind == UCAD_ARC_SCA,
           "angle asks for the included angle");
    ucad_shell_pick(&shell, &drawing, 1.0, 1.0, 0.0);
    expect(strcmp(shell.status, "Point or option keyword required.") == 0 && shell.circle_kind == UCAD_ARC_SCA,
           "a click is not an included angle");
    submit_text(&shell, &view, &tune, &drawing, "0");
    expect(strcmp(shell.status, "Arc does not exist.") == 0 && shell.draw_mode == UCAD_DRAW_ARC &&
               count_kind(&drawing, UCAD_ENT_ARC) == 0,
           "a zero included angle stays in the command");
    submit_text(&shell, &view, &tune, &drawing, "360");
    expect(strcmp(shell.status, "Arc does not exist.") == 0 && shell.draw_mode == UCAD_DRAW_ARC,
           "a full turn stays in the command");
    submit_text(&shell, &view, &tune, &drawing, "90");
    expect(strcmp(shell.status, "Arc") == 0 && arc_stored(&drawing, 0.0, 0.0, 10.0, 0.0, 90.0),
           "a positive included angle runs counterclockwise");

    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    ucad_shell_init(&shell);
    shell.osnap_on = 0;
    submit_text(&shell, &view, &tune, &drawing, "arc");
    submit_text(&shell, &view, &tune, &drawing, "c");
    submit_text(&shell, &view, &tune, &drawing, "0,0");
    submit_text(&shell, &view, &tune, &drawing, "10,0");
    submit_text(&shell, &view, &tune, &drawing, "a");
    submit_text(&shell, &view, &tune, &drawing, "-90");
    expect(strcmp(shell.status, "Arc") == 0 && arc_stored(&drawing, 0.0, 0.0, 10.0, 270.0, 0.0),
           "a negative included angle is stored counterclockwise");

    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    ucad_shell_init(&shell);
    shell.osnap_on = 0;
    expect(ucad_drawing_add_arc(&drawing, 0.0, 0.0, 10.0, 0.0, 90.0), "an arc for the radius clamp");
    submit_text(&shell, &view, &tune, &drawing, "dimradius");
    submit_text(&shell, &view, &tune, &drawing, "10,0");
    submit_text(&shell, &view, &tune, &drawing, "0,-15");
    expect(strcmp(shell.status, "Dimradius") == 0, "a radius on an arc is placed");
    UcadDimGeom geom;
    expect(ucad_dim_geom(&drawing, nth_kind(&drawing, UCAD_ENT_DIM, 0), &geom) && near(geom.arrow0[0], 10.0) &&
               near(geom.arrow0[1], 0.0),
           "a radius that misses the sweep snaps to the nearer end");
    submit_text(&shell, &view, &tune, &drawing, "dimradius");
    submit_text(&shell, &view, &tune, &drawing, "10,0");
    submit_text(&shell, &view, &tune, &drawing, "15,15");
    expect(ucad_dim_geom(&drawing, nth_kind(&drawing, UCAD_ENT_DIM, 1), &geom) &&
               near(geom.arrow0[0], 10.0 / sqrt(2.0)) && near(geom.arrow0[1], 10.0 / sqrt(2.0)),
           "a radius on the sweep stays on that ray");

    expect_prefix(&shell, &view, &tune, &drawing, "a", "rc <x,y>: ", "a completes to arc");
    expect_prefix(&shell, &view, &tune, &drawing, "c", "ircle <x,y>: ", "c still completes to circle");
    ucad_shell_key(&shell, UCAD_KEY_ESCAPE, 1);
    submit_text(&shell, &view, &tune, &drawing, "help");
    expect(strlen(shell.status) == 318 && strstr(shell.status, "arc") == NULL &&
               strstr(shell.status, "dimdiameter") == NULL && strstr(shell.status, "dimangular") == NULL,
           "help omits arc, dimdiameter, and dimangular");
    submit_text(&shell, &view, &tune, &drawing, "line");
    submit_text(&shell, &view, &tune, &drawing, "arc");
    expect(shell.draw_mode == UCAD_DRAW_LINE && strcmp(shell.status, "Point or option keyword required.") == 0,
           "arc during line is a point keyword");
    ucad_shell_key(&shell, UCAD_KEY_ESCAPE, 1);
    ucad_drawing_free(&drawing);
}

static void test_dimdiameter(void)
{
    UcadTuning tune;
    ucad_tuning_default(&tune);
    tune.smooth_tau_sec = 0.0;
    UcadView view;
    ucad_view_init(&view, 16.0);
    UcadShell shell;
    ucad_shell_init(&shell);
    shell.osnap_on = 0;
    UcadDrawing drawing;
    ucad_drawing_init(&drawing);
    UcadDimGeom geom;
    char error[128];

    expect(!ucad_drawing_add_dim_diameter(&drawing, 0.0, 0.0, 10.0, 0.0, 0.0, NULL),
           "a diameter on the center is refused");
    expect(!ucad_drawing_add_dim_diameter(&drawing, 0.0, 0.0, 0.0, 15.0, 0.0, NULL),
           "a zero diameter radius is refused");
    expect(ucad_drawing_add_dim_diameter(&drawing, 0.0, 0.0, 10.0, 15.0, 0.0, NULL), "outside diameter");
    expect(drawing.entities[0].kind == UCAD_ENT_DIM && drawing.entities[0].flags == UCAD_DIM_DIAMETER,
           "a diameter dimension is marked");
    expect(ucad_dim_geom(&drawing, &drawing.entities[0], &geom) && near(geom.measure, 20.0) &&
               strcmp(geom.text, "D20.0000") == 0 && near(geom.dim[2], 15.0) && near(geom.text_x, 15.0) &&
               near(geom.text_y, 0.75) && near(geom.arrow0[0], 10.0) && near(geom.arrow0[2], 9.0) &&
               near(geom.arrow1[0], -10.0) && near(geom.arrow1[2], -9.0),
           "an outside diameter measures 20 and points both arrows outward");
    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    expect(ucad_drawing_add_dim_diameter(&drawing, 0.0, 0.0, 10.0, 4.0, 0.0, NULL), "inside diameter");
    expect(ucad_dim_geom(&drawing, &drawing.entities[0], &geom) && near(geom.text_x, 0.0) && near(geom.text_y, 0.75) &&
               near(geom.arrow0[2], 11.0) && near(geom.arrow1[2], -11.0),
           "an inside diameter centers the text and points both arrows inward");

    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    expect(ucad_drawing_add_circle(&drawing, 0.0, 0.0, 10.0), "a circle for dimdiameter");
    submit_text(&shell, &view, &tune, &drawing, "dimdiameter");
    expect(strcmp(shell.status, "Select arc or circle:") == 0 && shell.pick_phase == UCAD_PICK_DIM_DIAMETER &&
               shell.card_count == 1 && shell.cards[0] == UCAD_CARD_DIM,
           "dimdiameter asks for an arc or a circle and opens the dimensions card");
    submit_text(&shell, &view, &tune, &drawing, "0,0");
    expect(strcmp(shell.status, "No object.") == 0 && shell.pick_phase == UCAD_PICK_DIM_DIAMETER,
           "a diameter miss stays on the prompt");
    submit_text(&shell, &view, &tune, &drawing, "");
    expect(strcmp(shell.status, "Ready") == 0 && count_kind(&drawing, UCAD_ENT_DIM) == 0,
           "enter ends a diameter before a pick");
    submit_text(&shell, &view, &tune, &drawing, "dimdiameter");
    submit_text(&shell, &view, &tune, &drawing, "10,0");
    expect(strcmp(shell.status, "Specify dimension line location or [Text]:") == 0 &&
               shell.pick_phase == UCAD_PICK_DIM_DIAMETER_PLACE,
           "a point on the circle asks for the diameter line");
    submit_text(&shell, &view, &tune, &drawing, "h");
    expect(strcmp(shell.status, "Point or option keyword required.") == 0, "horizontal is not a diameter option");
    submit_text(&shell, &view, &tune, &drawing, "90");
    expect(strcmp(shell.status, "Point or option keyword required.") == 0 &&
               shell.pick_phase == UCAD_PICK_DIM_DIAMETER_PLACE,
           "a bare number does not place a diameter");
    submit_text(&shell, &view, &tune, &drawing, "+15");
    expect(strcmp(shell.status, "Dimdiameter") == 0 && count_kind(&drawing, UCAD_ENT_DIM) == 1, "one diameter is placed");
    expect(ucad_dim_geom(&drawing, nth_kind(&drawing, UCAD_ENT_DIM, 0), &geom) && near(geom.measure, 20.0) &&
               strcmp(geom.text, "D20.0000") == 0 && near(geom.arrow0[0], 10.0) && near(geom.arrow0[1], 0.0),
           "a marked length with no pointer places the diameter east");

    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    expect(ucad_drawing_add_arc(&drawing, 0.0, 0.0, 10.0, 0.0, 90.0), "an arc for the diameter clamp");
    submit_text(&shell, &view, &tune, &drawing, "dimdiameter");
    submit_text(&shell, &view, &tune, &drawing, "10,0");
    submit_text(&shell, &view, &tune, &drawing, "0,-15");
    expect(strcmp(shell.status, "Dimdiameter") == 0, "a diameter on an arc is placed");
    expect(ucad_dim_geom(&drawing, nth_kind(&drawing, UCAD_ENT_DIM, 0), &geom) && near(geom.arrow0[0], 10.0) &&
               near(geom.arrow0[1], 0.0),
           "a diameter that misses the sweep snaps the near arrow to the end");
    submit_text(&shell, &view, &tune, &drawing, "dimdiameter");
    submit_text(&shell, &view, &tune, &drawing, "10,0");
    submit_text(&shell, &view, &tune, &drawing, "15,15");
    expect(ucad_dim_geom(&drawing, nth_kind(&drawing, UCAD_ENT_DIM, 1), &geom) &&
               near(geom.arrow0[0], 10.0 / sqrt(2.0)) && near(geom.arrow0[1], 10.0 / sqrt(2.0)),
           "a diameter on the sweep is not snapped");

    expect_prefix(&shell, &view, &tune, &drawing, "dimd", "iameter", "dimd completes to dimdiameter");
    expect_prefix(&shell, &view, &tune, &drawing, "d", "imlinear", "d still completes to dimlinear");
    expect_prefix(&shell, &view, &tune, &drawing, "di", "mlinear", "di still completes to dimlinear");
    expect_prefix(&shell, &view, &tune, &drawing, "dim", "linear", "dim still completes to dimlinear");
    ucad_shell_key(&shell, UCAD_KEY_ESCAPE, 1);
    submit_text(&shell, &view, &tune, &drawing, "line");
    submit_text(&shell, &view, &tune, &drawing, "dimdiameter");
    expect(shell.draw_mode == UCAD_DRAW_LINE && strcmp(shell.status, "Point or option keyword required.") == 0,
           "dimdiameter during line is a point keyword");
    ucad_shell_key(&shell, UCAD_KEY_ESCAPE, 1);

    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    expect(ucad_drawing_add_dim_diameter(&drawing, 0.0, 0.0, 10.0, 15.0, 0.0, NULL), "save diameter");
    int unwritten = -1;
    expect(ucad_dxf_save(&drawing, "/tmp/ucad-dimdiameter.dxf", &unwritten, error, sizeof error) && unwritten == 0,
           "a diameter writes");
    expect(file_contains("/tmp/ucad-dimdiameter.dxf", "70\n3\n3\nSTANDARD\n") &&
               file_contains("/tmp/ucad-dimdiameter.dxf", "15\n10\n25\n0\n") &&
               file_contains("/tmp/ucad-dimdiameter.dxf", "D20.0000"),
           "a diameter is group 70 value 3 with the arrow point and the D text");
    UcadDrawing back;
    ucad_drawing_init(&back);
    expect(ucad_dxf_load(&back, "/tmp/ucad-dimdiameter.dxf", error, sizeof error), "a diameter reloads");
    expect(nth_kind(&back, UCAD_ENT_INSERT, 0) && !nth_kind(&back, UCAD_ENT_DIM, 0),
           "a saved diameter comes back as an insert");
    remove("/tmp/ucad-dimdiameter.dxf");
    ucad_drawing_free(&back);
    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    expect(ucad_drawing_add_dim_linear(&drawing, 0.0, 0.0, 10.0, 0.0, 5.0, 2.0, 0.0, NULL), "save a linear beside diameter");
    unwritten = -1;
    expect(ucad_dxf_save(&drawing, "/tmp/ucad-dimdiameter-linear.dxf", &unwritten, error, sizeof error) &&
               unwritten == 0 && !file_contains("/tmp/ucad-dimdiameter-linear.dxf", "70\n3\n3\nSTANDARD\n"),
           "a linear dimension does not take the diameter type");
    remove("/tmp/ucad-dimdiameter-linear.dxf");
    ucad_drawing_free(&drawing);
}

static void test_dimangular(void)
{
    UcadTuning tune;
    ucad_tuning_default(&tune);
    tune.smooth_tau_sec = 0.0;
    UcadView view;
    ucad_view_init(&view, 16.0);
    UcadShell shell;
    ucad_shell_init(&shell);
    shell.osnap_on = 0;
    UcadDrawing drawing;
    ucad_drawing_init(&drawing);
    UcadDimGeom geom;
    char error[128];
    const double leg = 5.0 * sqrt(2.0);

    expect(!ucad_drawing_add_dim_angular(&drawing, 0.0, 0.0, 0.0, 0.0, 0.0, 10.0, 5.0, 0, NULL),
           "a leg on the vertex is refused");
    expect(!ucad_drawing_add_dim_angular(&drawing, 0.0, 0.0, 10.0, 0.0, 0.0, 10.0, 0.0, 0, NULL),
           "a zero angular radius is refused");
    expect(ucad_drawing_add_line(&drawing, 0.0, 0.0, 10.0, 0.0) && ucad_drawing_add_line(&drawing, 0.0, 0.0, 0.0, 10.0),
           "two lines for an angle");
    submit_text(&shell, &view, &tune, &drawing, "dimangular");
    expect(strcmp(shell.status, "Select arc, circle, line, or <specify vertex>:") == 0 &&
               shell.pick_phase == UCAD_PICK_DIM_ANGULAR && shell.card_count == 1 && shell.cards[0] == UCAD_CARD_DIM,
           "dimangular asks for an object and opens the dimensions card");
    submit_text(&shell, &view, &tune, &drawing, "1,1");
    expect(strcmp(shell.status, "No object.") == 0 && shell.pick_phase == UCAD_PICK_DIM_ANGULAR,
           "an angular miss stays on the prompt");
    submit_text(&shell, &view, &tune, &drawing, "5,0");
    expect(strcmp(shell.status, "Select second line:") == 0 && shell.pick_phase == UCAD_PICK_DIM_ANGULAR_LINE,
           "the first line asks for the second");
    submit_text(&shell, &view, &tune, &drawing, "0,5");
    expect(strcmp(shell.status, "Specify dimension arc line location or [Text]:") == 0 &&
               shell.pick_phase == UCAD_PICK_DIM_ANGULAR_PLACE,
           "two lines ask for the dimension arc");
    submit_text(&shell, &view, &tune, &drawing, "90");
    expect(strcmp(shell.status, "Point or option keyword required.") == 0, "a bare number does not place an angle");
    submit_text(&shell, &view, &tune, &drawing, "h");
    expect(strcmp(shell.status, "Point or option keyword required.") == 0, "horizontal is not an angular option");
    submit_text(&shell, &view, &tune, &drawing, "5,5");
    expect(strcmp(shell.status, "Dimangular") == 0 && count_kind(&drawing, UCAD_ENT_DIM) == 1, "one angle is placed");
    const UcadEntity *dim = nth_kind(&drawing, UCAD_ENT_DIM, 0);
    expect(dim && dim->flags == UCAD_DIM_ANGULAR && near(dim->x, 0.0) && near(dim->y, 0.0) && near(dim->x2, 10.0) &&
               near(dim->y2, 0.0) && near(dim->u0, 0.0) && near(dim->u1, 10.0) && dim->extra0 == 0 &&
               near(dim->u2, leg),
           "two lines store the vertex, the far ends, and the place radius");
    expect(ucad_dim_geom(&drawing, dim, &geom) && near(geom.measure, 90.0) && strcmp(geom.text, "90") == 0,
           "two lines measure 90");

    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    ucad_shell_init(&shell);
    shell.osnap_on = 0;
    expect(ucad_drawing_add_line(&drawing, 0.0, 0.0, 10.0, 0.0) && ucad_drawing_add_line(&drawing, 0.0, 1.0, 10.0, 1.0),
           "parallel lines");
    submit_text(&shell, &view, &tune, &drawing, "dimangular");
    submit_text(&shell, &view, &tune, &drawing, "5,0");
    submit_text(&shell, &view, &tune, &drawing, "5,1");
    expect(strcmp(shell.status, "Lines are parallel.") == 0 && shell.pick_phase == UCAD_PICK_DIM_ANGULAR_LINE &&
               count_kind(&drawing, UCAD_ENT_DIM) == 0,
           "parallel lines stay on the second line");
    ucad_shell_key(&shell, UCAD_KEY_ESCAPE, 1);

    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    ucad_shell_init(&shell);
    shell.osnap_on = 0;
    submit_text(&shell, &view, &tune, &drawing, "dimangular");
    submit_text(&shell, &view, &tune, &drawing, "");
    expect(strcmp(shell.status, "Specify angle vertex:") == 0 && shell.pick_phase == UCAD_PICK_DIM_ANGULAR_VERTEX,
           "enter starts the three-point angle");
    submit_text(&shell, &view, &tune, &drawing, "0,0");
    expect(strcmp(shell.status, "Specify first angle endpoint:") == 0, "the vertex asks for the first end");
    submit_text(&shell, &view, &tune, &drawing, "10,0");
    expect(strcmp(shell.status, "Specify second angle endpoint:") == 0, "the first end asks for the second");
    submit_text(&shell, &view, &tune, &drawing, "0,10");
    submit_text(&shell, &view, &tune, &drawing, "5,5");
    dim = nth_kind(&drawing, UCAD_ENT_DIM, 0);
    expect(strcmp(shell.status, "Dimangular") == 0 && dim && near(dim->x, 0.0) && near(dim->x2, 10.0) &&
               near(dim->u0, 0.0) && near(dim->u1, 10.0) && dim->extra0 == 0 && near(dim->u2, leg) &&
               ucad_dim_geom(&drawing, dim, &geom) && near(geom.measure, 90.0) && strcmp(geom.text, "90") == 0,
           "three points store the same 90 degree wedge");

    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    ucad_shell_init(&shell);
    shell.osnap_on = 0;
    expect(ucad_drawing_add_circle(&drawing, 0.0, 0.0, 10.0), "a circle for an angle");
    submit_text(&shell, &view, &tune, &drawing, "dimangular");
    submit_text(&shell, &view, &tune, &drawing, "10,0");
    expect(strcmp(shell.status, "Specify second angle endpoint:") == 0 &&
               shell.pick_phase == UCAD_PICK_DIM_ANGULAR_SECOND,
           "a circle asks for the second end");
    submit_text(&shell, &view, &tune, &drawing, "0,10");
    submit_text(&shell, &view, &tune, &drawing, "5,5");
    dim = nth_kind(&drawing, UCAD_ENT_DIM, 0);
    expect(dim && near(dim->x2, 10.0) && near(dim->y2, 0.0) && near(dim->u0, 0.0) && near(dim->u1, 10.0) &&
               near(dim->u2, leg) && ucad_dim_geom(&drawing, dim, &geom) && near(geom.measure, 90.0),
           "a circle angle uses the place radius, not the circle radius");

    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    ucad_shell_init(&shell);
    shell.osnap_on = 0;
    expect(ucad_drawing_add_arc(&drawing, 0.0, 0.0, 10.0, 0.0, 90.0), "an arc for a fixed angle");
    submit_text(&shell, &view, &tune, &drawing, "dimangular");
    submit_text(&shell, &view, &tune, &drawing, "10,0");
    expect(shell.pick_phase == UCAD_PICK_DIM_ANGULAR_PLACE, "an arc goes straight to the dimension arc");
    submit_text(&shell, &view, &tune, &drawing, "20,20");
    dim = nth_kind(&drawing, UCAD_ENT_DIM, 0);
    expect(dim && dim->extra0 == 0 && near(dim->u2, 20.0 * sqrt(2.0)) && near(dim->x2, 10.0) && near(dim->u0, 0.0) &&
               near(dim->u1, 10.0) && ucad_dim_geom(&drawing, dim, &geom) && near(geom.measure, 90.0),
           "an arc keeps its sweep and the place sets the radius");
    drawing.entities[drawing.ent_count - 1].selected = 1;
    double kept = drawing.entities[drawing.ent_count - 1].u2;
    expect(ucad_entities_rotate(&drawing, 0.0, 0.0, 90.0, 0) == 1, "rotate the angle");
    dim = nth_kind(&drawing, UCAD_ENT_DIM, 0);
    expect(dim && near(dim->u2, kept) && ucad_dim_geom(&drawing, dim, &geom) && near(geom.measure, 90.0),
           "rotating an angle keeps the radius and the measure");

    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    expect(ucad_drawing_add_dim_angular(&drawing, 0.0, 0.0, 10.0, 0.0, 0.0, 10.0, 20.0 * sqrt(2.0), 0, NULL),
           "an angle to mirror");
    drawing.entities[0].selected = 1;
    expect(ucad_entities_mirror(&drawing, 0.0, 0.0, 1.0, 0.0, 0) == 1, "mirror the angle across the x axis");
    expect(drawing.entities[0].extra0 == 1 && ucad_dim_geom(&drawing, &drawing.entities[0], &geom) &&
               near(geom.measure, 90.0),
           "mirroring an angle flips the wedge and keeps the measure");

    expect_prefix(&shell, &view, &tune, &drawing, "dima", "ngular", "dima completes to dimangular");
    expect_prefix(&shell, &view, &tune, &drawing, "di", "mlinear", "di still completes to dimlinear beside dimangular");
    expect_prefix(&shell, &view, &tune, &drawing, "dim", "linear", "dim still completes to dimlinear beside dimangular");
    ucad_shell_key(&shell, UCAD_KEY_ESCAPE, 1);
    submit_text(&shell, &view, &tune, &drawing, "help");
    expect(strlen(shell.status) == 318 && strstr(shell.status, "dimangular") == NULL, "help omits dimangular");
    submit_text(&shell, &view, &tune, &drawing, "line");
    submit_text(&shell, &view, &tune, &drawing, "dimangular");
    expect(shell.draw_mode == UCAD_DRAW_LINE && strcmp(shell.status, "Point or option keyword required.") == 0,
           "dimangular during line is a point keyword");
    ucad_shell_key(&shell, UCAD_KEY_ESCAPE, 1);

    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    expect(ucad_drawing_add_dim_angular(&drawing, 0.0, 0.0, 10.0, 0.0, 0.0, 10.0, leg, 0, NULL), "save angle");
    int unwritten = -1;
    expect(ucad_dxf_save(&drawing, "/tmp/ucad-dimangular.dxf", &unwritten, error, sizeof error) && unwritten == 0 &&
               file_contains("/tmp/ucad-dimangular.dxf", "70\n5\n3\nSTANDARD\n"),
           "an angle is group 70 value 5");
    UcadDrawing back;
    ucad_drawing_init(&back);
    expect(ucad_dxf_load(&back, "/tmp/ucad-dimangular.dxf", error, sizeof error), "an angle reloads");
    expect(nth_kind(&back, UCAD_ENT_INSERT, 0) && !nth_kind(&back, UCAD_ENT_DIM, 0),
           "a saved angle comes back as an insert");
    remove("/tmp/ucad-dimangular.dxf");
    ucad_drawing_free(&back);
    ucad_drawing_free(&drawing);
    ucad_drawing_init(&drawing);
    expect(ucad_drawing_add_dim_linear(&drawing, 0.0, 0.0, 10.0, 0.0, 5.0, 2.0, 0.0, NULL), "save a linear beside an angle");
    unwritten = -1;
    expect(ucad_dxf_save(&drawing, "/tmp/ucad-dimangular-linear.dxf", &unwritten, error, sizeof error) &&
               unwritten == 0 && !file_contains("/tmp/ucad-dimangular-linear.dxf", "70\n5\n3\nSTANDARD\n"),
           "a linear dimension does not take the angular type");
    remove("/tmp/ucad-dimangular-linear.dxf");
    ucad_drawing_free(&drawing);
}

int ucad_self_test(void)
{
    g_failed = 0;
    test_view();
    test_scroll_resolution();
    test_clip();
    test_font();
    test_jobs();
    test_shell();
    test_ghost_draw();
    test_tune_file();
    test_spirv();
    test_dxf();
    test_draw();
    test_snap();
    test_tabs();
    test_layers();
    test_line_labels();
    test_units();
    test_hatch();
    test_settings();
    test_config();
    test_measure();
    test_text();
    test_line_style();
    test_circles();
    test_select();
    test_circle_select();
    test_fillet();
    test_move();
    test_copy();
    test_mirror();
    test_rotate();
    test_dimlinear();
    test_dimradius();
    test_arc();
    test_dimdiameter();
    test_dimangular();
    test_dxfio();
    test_status_menu();
    test_card_menu();
    test_erase();
    test_trim();
    if (!ucad_gpu_self_test()) {
        fprintf(stderr, "fail: gpu self-test\n");
        g_failed = 1;
    }
    if (g_failed) {
        fprintf(stderr, "ucad self-test failed\n");
        return 1;
    }
    printf("ucad self-test passed\n");
    return 0;
}
