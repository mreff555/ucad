#include "ucad.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_failed;

static void expect(int condition, const char *message)
{
    if (!condition) {
        fprintf(stderr, "fail: %s\n", message);
        g_failed = 1;
    }
}

static int near(double value, double expected)
{
    double scale = fabs(expected);
    if (scale < 1.0) {
        scale = 1.0;
    }
    return fabs(value - expected) <= 1.0e-6 * scale;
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
    tune.wheel_pixels_per_line = 80.0;
    double dx = 0.0;
    double dy = 0.0;
    ucad_scroll_to_pixels(&tune, 0.0, 1.0, 0, &dx, &dy);
    expect(near(dy, 80.0), "one wheel line becomes wheel_pixels_per_line");
    ucad_scroll_to_pixels(&tune, 0.0, 12.0, 1, &dx, &dy);
    expect(near(dy, 12.0), "precise scroll keeps pixel deltas");
    tune.wheel_pixels_per_line = 40.0;
    ucad_scroll_to_pixels(&tune, -2.0, 0.0, 0, &dx, &dy);
    expect(near(dx, -80.0), "wheel resolution hook scales both axes");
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
    ucad_shell_submit(&shell, &view, &tune, 2.0f);
    ucad_view_smooth(&view, 1.0, &tune);
    expect(!shell.command_open, "command line closes");
    expect(near(view.pixels_per_unit, 20.0), "ppu command sets the zoom");
}

static void test_tune_file(void)
{
    const char *path = "/tmp/ucad-input-test.conf";
    FILE *file = fopen(path, "w");
    expect(file != NULL, "write tuning fixture");
    if (!file) {
        return;
    }
    fputs("zoom_per_pixel 0.01\nwheel_pixels_per_line 40\nprecise_scroll zoom\n# comment\n", file);
    fclose(file);
    UcadTuning tune;
    ucad_tuning_default(&tune);
    expect(ucad_tuning_load_file(&tune, path), "load tuning file");
    expect(near(tune.zoom_per_pixel, 0.01), "zoom_per_pixel hook");
    expect(near(tune.wheel_pixels_per_line, 40.0), "wheel hook");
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

int ucad_self_test(void)
{
    g_failed = 0;
    test_view();
    test_scroll_resolution();
    test_clip();
    test_font();
    test_jobs();
    test_shell();
    test_tune_file();
    test_spirv();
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
