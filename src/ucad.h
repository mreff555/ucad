#ifndef UCAD_H
#define UCAD_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Logical pixels of one world unit at 100% zoom, before the display scale. */
#define UCAD_REFERENCE_LOGICAL_PX 16.0

typedef struct UcadColor {
    float r, g, b, a;
} UcadColor;

typedef struct UcadRect {
    float x, y, w, h;
    UcadColor color;
} UcadRect;

typedef struct UcadLine {
    float x0, y0, x1, y1;
    UcadColor color;
} UcadLine;

typedef struct UcadTri {
    float x0, y0, x1, y1, x2, y2;
    UcadColor color;
} UcadTri;

/* A wipeout mask is drawn after lines[0, after_line) and before the lines that follow. */
typedef struct UcadMask {
    int after_line;
    int tri0;
    int ntri;
} UcadMask;

typedef struct UcadGlyph {
    float x, y, w, h;
    float u0, v0, u1, v1;
    /* World CCW radians. UI text stays 0. The quad edges are derived from this. */
    float angle;
    /* tan(oblique). Positive leans the top to the right of the baseline. UI text stays 0. */
    float shear;
    UcadColor color;
} UcadGlyph;

typedef struct UcadViewport {
    float x, y, w, h;
} UcadViewport;

/*
 * World space is Y-up. Screen pixels are Y-down, origin at the top-left of
 * the framebuffer. pixels_per_unit is backing pixels per world unit.
 * Targets are what input asks for. The visible view chases them.
 */
typedef struct UcadView {
    double center_x;
    double center_y;
    double pixels_per_unit;
    double target_center_x;
    double target_center_y;
    double target_log_ppu;
} UcadView;

/*
 * zoomfactor matches AutoCAD. Each mouse notch multiplies the view by
 * 1 + zoomfactor/100, so 60 is 1.6x and 100 is 2x. Precise trackpad zoom is
 * scaled in log space against that 1.6x step, so the default keeps the
 * previous trackpad feel. Notch pan is a fixed pixel step and ignores zoomfactor.
 */
#define UCAD_ZOOMFACTOR_DEFAULT 60.0
#define UCAD_ZOOMFACTOR_MIN 3.0
#define UCAD_ZOOMFACTOR_MAX 100.0
#define UCAD_NOTCH_PAN_PX 80.0
typedef struct UcadTuning {
    double zoom_per_pixel;
    double zoomfactor;
    double pan_gain;
    double smooth_tau_sec;
    double min_pixels_per_unit;
    double max_pixels_per_unit;
    double grid_minor_px;
    int precise_scroll_pans;
} UcadTuning;

typedef enum UcadKey {
    UCAD_KEY_NONE = 0,
    UCAD_KEY_ESCAPE,
    UCAD_KEY_RETURN,
    UCAD_KEY_BACKSPACE,
    UCAD_KEY_LEFT,
    UCAD_KEY_RIGHT,
    UCAD_KEY_SPACE,
    UCAD_KEY_TAB
} UcadKey;

typedef enum UcadEventKind {
    UCAD_EVENT_CLOSE = 1,
    UCAD_EVENT_RESIZE,
    UCAD_EVENT_MOUSE_MOVE,
    UCAD_EVENT_MOUSE_BUTTON,
    UCAD_EVENT_SCROLL,
    UCAD_EVENT_KEY,
    UCAD_EVENT_TEXT
} UcadEventKind;

enum {
    UCAD_MOD_SHIFT = 1,
    UCAD_MOD_CTRL = 2,
    UCAD_MOD_ALT = 4,
    UCAD_MOD_SUPER = 8
};

enum {
    UCAD_SHELL_IGNORED = 0,
    UCAD_SHELL_HANDLED = 1,
    UCAD_SHELL_SUBMIT = 2
};

typedef struct UcadEvent {
    int kind;
    double x, y;
    double dx, dy;
    int button;
    int pressed;
    int precise;
    int key;
    int mods;
    unsigned text;
    uint32_t width_px;
    uint32_t height_px;
    float scale;
} UcadEvent;

typedef struct UcadNative UcadNative;
typedef struct UcadPlatform UcadPlatform;

enum {
    UCAD_CURSOR_ARROW = 0,
    UCAD_CURSOR_RESIZE_X = 1
};

int ucad_platform_open(UcadPlatform **out, int width_pt, int height_pt);
void ucad_platform_close(UcadPlatform *platform);
int ucad_platform_poll(UcadPlatform *platform, UcadEvent *out, int max_events);
UcadNative *ucad_platform_native(UcadPlatform *platform);
void ucad_platform_set_cursor(UcadPlatform *platform, int cursor);
double ucad_time_sec(void);

void ucad_view_init(UcadView *view, double pixels_per_unit);
void ucad_view_screen_to_world(const UcadView *view, UcadViewport vp,
                               double sx, double sy, double *wx, double *wy);
void ucad_view_world_to_screen(const UcadView *view, UcadViewport vp,
                               double wx, double wy, double *sx, double *sy);
void ucad_scroll_to_pixels(const UcadTuning *tune, double dx, double dy, int precise,
                           double *out_dx, double *out_dy);
void ucad_view_zoom_at(UcadView *view, UcadViewport vp, double cursor_x, double cursor_y,
                       double scroll_up_px, const UcadTuning *tune);
void ucad_view_zoom_by(UcadView *view, UcadViewport vp, double cursor_x, double cursor_y,
                       double factor, const UcadTuning *tune);
void ucad_view_fit(UcadView *view, double min_x, double min_y, double max_x, double max_y,
                   float width_px, float height_px, const UcadTuning *tune);
double ucad_zoomfactor_scale(const UcadTuning *tune, double lines);
double ucad_zoomfactor_precise_gain(const UcadTuning *tune);
void ucad_view_pan_pixels(UcadView *view, double dx_right_px, double dy_up_px,
                          const UcadTuning *tune);
void ucad_view_smooth(UcadView *view, double dt_sec, const UcadTuning *tune);
void ucad_view_set_ppu(UcadView *view, double pixels_per_unit, const UcadTuning *tune);
void ucad_view_set_center(UcadView *view, double x, double y);
void ucad_view_scale_by(UcadView *view, double factor);

void ucad_tuning_default(UcadTuning *tune);
int ucad_tuning_load_file(UcadTuning *tune, const char *path);
int ucad_tuning_load_search(UcadTuning *tune, char *used, size_t used_n);

typedef struct UcadJobs UcadJobs;
UcadJobs *ucad_jobs_create(int workers);
void ucad_jobs_destroy(UcadJobs *jobs);
void ucad_jobs_parallel_for(UcadJobs *jobs, size_t count, size_t grain,
                            void (*fn)(void *ctx, size_t begin, size_t end), void *ctx);

int ucad_font_atlas(uint8_t **pixels, int *width, int *height);
void ucad_font_atlas_free(uint8_t *pixels);
float ucad_text_width(const char *text, float scale);
int ucad_text_glyphs(UcadGlyph *out, int cap, float x, float y, float scale,
                     UcadColor color, const char *text);

enum {
    UCAD_DRAW_NONE = 0,
    UCAD_DRAW_LINE = 1,
    UCAD_DRAW_RECT = 2
};

enum {
    UCAD_OSNAP_END = 1 << 0,
    UCAD_OSNAP_MID = 1 << 1,
    UCAD_OSNAP_CEN = 1 << 2,
    UCAD_OSNAP_NOD = 1 << 3,
    UCAD_OSNAP_QUA = 1 << 4,
    UCAD_OSNAP_INT = 1 << 5,
    UCAD_OSNAP_PER = 1 << 6,
    UCAD_OSNAP_NEA = 1 << 7,
    UCAD_OSNAP_NONE = 1 << 8
};

typedef struct UcadDocs UcadDocs;

typedef struct UcadShell {
    int activity;
    int command_open;
    char command[512];
    int command_len;
    int caret;
    char status[320];
    /* Active LINE or RECT. Segments already accepted stay on Escape. */
    int draw_mode;
    int draw_points;
    int draw_anchor;
    double draw_x0, draw_y0;
    double draw_x, draw_y;
    int have_last;
    double last_x, last_y;
    int saved_have_last;
    double saved_last_x, saved_last_y;
    int osnap_on;
    int osnap_modes;
    int osnap_override;
    int grid_on;
    double grid_spacing;
    /* Right-hand column. A drag sticks until the column closes. */
    int panel_open;
    int panel_user;
    float panel_width;
    float panel_scroll;
    int panel_drag;
    int panel_reveal;
    int cards[4];
    int card_count;
    char last_command[512];
    int last_len;
    /* Documents for close and db. NULL keeps the one drawing passed to submit. */
    UcadDocs *docs;
    /* 1 asks Yes/No/Cancel. 2 asks for a path. close_index is the tab. */
    int close_phase;
    int close_index;
    /* Layer manager. layer_row is the selected layer. layer_edit renames it. */
    int layer_row;
    int layer_edit;
    char layer_text[256];
    int layer_len;
    int layer_caret;
    int palette_on;
    int palette_layer;
    double layer_click_time;
    int layer_click_row;
    /* 1 asks for a LAYDEL name. 2 asks Yes/No before deleting a layer that has objects. */
    int layer_delete_phase;
    int layer_delete_index;
    /* Line label. -1 is none. Phase 1 picks a line. Phase 2 reads the text. */
    int label_entity;
    int label_drag;
    int label_phase;
    int label_line;
    /* Drawing units. units_open bits expand a section. units_menu is the dropdown.
       units_edit types the custom angle. units_phase is the -UNITS prompt. */
    int units_open;
    int units_menu;
    int units_scroll;
    int units_edit;
    char units_text[32];
    int units_len;
    int units_caret;
    int units_phase;
} UcadShell;

enum { UCAD_CARD_STYLE = 1, UCAD_CARD_LAYERS = 2, UCAD_CARD_UNITS = 3 };

enum {
    UCAD_PANEL_NONE = 0,
    UCAD_PANEL_COLLAPSE = 1,
    UCAD_PANEL_DRAG = 2,
    UCAD_PANEL_CLOSE = 3,
    UCAD_PANEL_LINEWEIGHT = 4,
    UCAD_PANEL_LAYER = 5,
    UCAD_PANEL_UNITS = 6
};

enum {
    UCAD_UNITS_LENGTH = 1,
    UCAD_UNITS_ANGLE = 2,
    UCAD_UNITS_INSERT = 3,
    UCAD_UNITS_DIR = 4,
    UCAD_UNITS_LIGHT = 5,
    UCAD_UNITS_LTYPE = 6,
    UCAD_UNITS_LPREC = 7,
    UCAD_UNITS_ATYPE = 8,
    UCAD_UNITS_APREC = 9,
    UCAD_UNITS_INSUNITS = 10,
    UCAD_UNITS_BASE = 11,
    UCAD_UNITS_CUSTOM = 12,
    UCAD_UNITS_LIGHTING = 13,
    UCAD_UNITS_CHOICE = 14,
    UCAD_UNITS_DISMISS = 15
};

enum {
    UCAD_UNITS_OPEN_LENGTH = 1,
    UCAD_UNITS_OPEN_ANGLE = 2,
    UCAD_UNITS_OPEN_INSERT = 4,
    UCAD_UNITS_OPEN_DIR = 8,
    UCAD_UNITS_OPEN_LIGHT = 16
};

enum {
    UCAD_UNITS_MENU_LTYPE = 1,
    UCAD_UNITS_MENU_LPREC = 2,
    UCAD_UNITS_MENU_ATYPE = 3,
    UCAD_UNITS_MENU_APREC = 4,
    UCAD_UNITS_MENU_INS = 5,
    UCAD_UNITS_MENU_BASE = 6,
    UCAD_UNITS_MENU_LIGHT = 7
};

enum {
    UCAD_LAYER_PICK = 1,
    UCAD_LAYER_ACTIVE = 2,
    UCAD_LAYER_BULB = 3,
    UCAD_LAYER_ADD = 4,
    UCAD_LAYER_REMOVE = 5,
    UCAD_LAYER_NAME = 6,
    UCAD_LAYER_COLOR = 7,
    UCAD_LAYER_SWATCH = 8,
    UCAD_LAYER_DISMISS = 9,
    UCAD_LAYER_LTYPE = 10,
    UCAD_LAYER_LWEIGHT = 11,
    UCAD_LAYER_CHOICE = 12
};

typedef struct UcadPanelHit {
    int action;
    int card;
    int row;
    int part;
    int value;
} UcadPanelHit;

/* Column positions for one layer row. y is the row top passed by the caller. */
typedef struct UcadLayerBoxes {
    float row_h;
    float pad;
    float text_scale;
    float value_scale;
    float text_h;
    float active_x, active_w;
    float name_x, name_w;
    float add_x, add_w;
    float remove_x, remove_w;
    float bulb_x, bulb_w;
    float swatch_x, swatch_s;
    float hex_x, hex_w;
    float ltype_x, ltype_w;
    float weight_x, weight_w;
    float width;
} UcadLayerBoxes;

/* Shared column for every units value box. y of a row is computed by the caller. */
typedef struct UcadUnitsBoxes {
    float row_h;
    float pad;
    float text_scale;
    float value_scale;
    float text_h;
    float value_h;
    float indent;
    float box_x, box_w, box_h;
    float arrow;
    float width;
} UcadUnitsBoxes;

typedef struct UcadCardGeom {
    int kind;
    float x, y, w, h;
    float close_x, close_y, close_w, close_h;
    float row_x, row_y, row_w, row_h;
} UcadCardGeom;

typedef struct UcadPanelGeom {
    int open;
    float x, y, w, h;
    float header;
    /* Top of the card stack. A chrome gap sits between the header bar and this. */
    float body;
    float gutter;
    float scroll;
    float content_h;
    float close_x, close_y, close_w, close_h;
    int ncard;
    UcadCardGeom cards[4];
    int palette;
    float pal_x, pal_y, pal_w, pal_h;
    float pal_cell, pal_gap;
    float pal_grid_x, pal_grid_y;
    float pal_header;
    /* 1 is the color grid. 2 is the linetype list. 3 is the lineweight list. */
    int pal_kind;
    int pal_rows;
    /* Units dropdown. menu_first is the first visible choice. */
    int units_menu;
    float menu_x, menu_y, menu_w, menu_h;
    float menu_row_h;
    int menu_rows;
    int menu_first;
    float menu_list_y;
} UcadPanelGeom;

typedef struct UcadSnap {
    int use;
    int marker;
    int grid;
    double x, y;
} UcadSnap;

typedef struct UcadLayout {
    float scale;
    UcadViewport activity;
    UcadViewport tabs;
    UcadViewport status;
    UcadViewport command;
    UcadViewport viewport;
    UcadViewport panel;
} UcadLayout;

typedef struct UcadDrawing UcadDrawing;

void ucad_shell_init(UcadShell *shell);
/* Logical pixels between chrome windows, snapped to device pixels. */
float ucad_chrome_gap(float scale);
void ucad_layout_build(UcadLayout *layout, float width_px, float height_px, float scale,
                       int command_open, float panel_px);
/* The three resize dots, stacked vertically. spacing is the center pitch. */
int ucad_split_metrics(const UcadLayout *layout, float *cx, float *cy, float *radius, float *spacing);
int ucad_split_hit(const UcadLayout *layout, float x, float y);
float ucad_panel_width(const UcadShell *shell, const UcadDrawing *drawing, float width_px,
                       float height_px, float scale);
void ucad_panel_geometry(const UcadShell *shell, const UcadLayout *layout, const UcadDrawing *drawing,
                         UcadPanelGeom *out);
int ucad_panel_hit(const UcadShell *shell, const UcadLayout *layout, const UcadDrawing *drawing, float x,
                   float y, UcadPanelHit *hit);
void ucad_shell_show_style(UcadShell *shell);
void ucad_shell_show_layers(UcadShell *shell, const UcadDrawing *drawing);
void ucad_shell_show_units(UcadShell *shell);
void ucad_layer_boxes(float scale, float card_x, UcadLayerBoxes *out);
void ucad_units_boxes(float scale, float card_x, UcadUnitsBoxes *out);
int ucad_units_row_count(int open_mask);
int ucad_units_row_kind(int open_mask, int row);
int ucad_units_menu_for(int kind);
void ucad_units_click(UcadShell *shell, UcadDrawing *drawing, const UcadPanelHit *hit);
/* 1 when the custom-angle edit or an open dropdown consumed the key or text. */
int ucad_units_input(UcadShell *shell, UcadDrawing *drawing, int key, unsigned text, int is_text);
void ucad_units_scroll(UcadShell *shell, double dy);
void ucad_layer_label(const char *name, char *out, size_t out_n);
int ucad_palette_cell(const UcadPanelGeom *geom, int aci, float *x, float *y, float *s);
int ucad_palette_aci_at(const UcadPanelGeom *geom, float x, float y);
void ucad_layer_click(UcadShell *shell, UcadDrawing *drawing, const UcadLayout *layout,
                      const UcadPanelHit *hit, double now);
/* 1 when the layer rename or palette consumed the key or text. */
int ucad_layer_input(UcadShell *shell, UcadDrawing *drawing, int key, unsigned text, int is_text);
void ucad_panel_collapse(UcadShell *shell);
void ucad_panel_close_card(UcadShell *shell, int index);
void ucad_panel_scroll(UcadShell *shell, const UcadLayout *layout, const UcadDrawing *drawing, double dy);
/* cursor_x is the pointer. The dots stay centered on it. */
void ucad_panel_drag_to(UcadShell *shell, float window_w, float window_h, float scale, float cursor_x);
void ucad_panel_reveal(UcadShell *shell, const UcadLayout *layout, const UcadDrawing *drawing);
int ucad_shell_text(UcadShell *shell, unsigned codepoint);
int ucad_shell_key(UcadShell *shell, int key, int pressed);
/* Pick, drag, or release a line label. Screen coordinates. Drag stays on the line axis. */
void ucad_shell_label_press(UcadShell *shell, UcadDrawing *drawing, const UcadView *view,
                            UcadViewport viewport, double sx, double sy);
void ucad_shell_label_drag(UcadShell *shell, UcadDrawing *drawing, const UcadView *view,
                           UcadViewport viewport, double sx, double sy);
void ucad_shell_label_release(UcadShell *shell);
/*
 * Model space, in AutoCAD's sense. block_owned entities belong to a BLOCK.
 * LINE: (x,y)-(x2,y2). A label is text0, along u3 in [0,1], side u4 in world
 * units (positive is left of travel), and height u2. Empty text is no label.
 * POINT: (x,y).
 * CIRCLE: center (x,y), radius u0.
 * ARC: center (x,y), radius u0, start/end degrees u1/u2, counterclockwise.
 * ELLIPSE: center (x,y), major axis (x2,y2) relative to center, minor/major u0,
 * start/end parameter radians u1/u2.
 * POLY: vert0/nvert, flags bit 0 closed, bit 2 spline-fit. Vertex bulge is
 * tan(sweep/4), left of travel. A spline-frame vertex (flag 16) is not drawn.
 * Vertex sw/ew are the start and end width of the segment leaving that vertex.
 * TEXT: (x,y) insertion, (x2,y2) alignment point, height u0, rotation degrees u1,
 * align_h/align_v, string at text0. flags bit 0 marks MTEXT, bit 1 an ATTRIB.
 * INSERT: (x,y), scales u0/u1, rotation degrees u2, column/row spacing u3/u4,
 * extra0/extra1 counts, block index, name at text0 until resolved.
 * SPLINE: vert0/nvert controls, or fit points when extra0 <= 1. extra0 is the
 * degree, extra1 the knot count, text0 the knot index in the scalar pool.
 * Vertex sw is the weight, and 0 means 1. flags are DXF group 70.
 * HATCH: vert0/nvert boundary. Flag 32 starts a loop and flag 64 closes it.
 * flags bit 0 is a solid fill. extra0/extra1 select pattern lines.
 * XLINE and RAY: (x,y) is the finite point and (x2,y2) the direction.
 * SOLID and TRACE: vert0/nvert corners in file order.
 * MLINE: vert0/nvert is the path. text0 names the MLINESTYLE. u0 is the scale.
 * extra1 is the justification (0 top, 1 zero, 2 bottom). flags is group 71.
 * MULTILEADER: vert0/nvert leader polylines, a UCAD_VERT_LOOP on each start.
 * x,y and u0,u1 are the text insert, height, and rotation in degrees. u2 is the arrow size.
 * WIPEOUT: vert0/nvert is the mask polygon in the entity plane.
 * TOLERANCE: text0 is the plain frame, x,y the insert, u0 the height, u1 the rotation.
 * (nx,ny,nz) is the extrusion axis, default (0,0,1). z and z2 are elevations.
 * color 256 is bylayer, 0 is byblock. truecolor is -1 or 0xRRGGBB.
 * ltype -1 is bylayer, -2 byblock, -3 continuous. weight -1 is bylayer, -2 byblock,
 * -3 the default 0.25 mm. ltscale multiplies $LTSCALE. style -1 uses the entity height.
 */
enum {
    UCAD_ENT_NONE = 0,
    UCAD_ENT_LINE,
    UCAD_ENT_POINT,
    UCAD_ENT_CIRCLE,
    UCAD_ENT_ARC,
    UCAD_ENT_ELLIPSE,
    UCAD_ENT_POLY,
    UCAD_ENT_TEXT,
    UCAD_ENT_INSERT,
    UCAD_ENT_SPLINE,
    UCAD_ENT_HATCH,
    UCAD_ENT_XLINE,
    UCAD_ENT_RAY,
    UCAD_ENT_SOLID,
    UCAD_ENT_TRACE,
    UCAD_ENT_MLINE,
    UCAD_ENT_MLEADER,
    UCAD_ENT_WIPEOUT,
    UCAD_ENT_TOLERANCE
};

enum {
    UCAD_POLY_CLOSED = 1,
    UCAD_POLY_SPLINE = 4
};

enum {
    UCAD_VERT_SPLINE_FRAME = 16,
    UCAD_VERT_LOOP = 32,
    UCAD_VERT_CLOSED = 64
};

enum { UCAD_TEXT_MTEXT = 1, UCAD_TEXT_ATTRIB = 2 };

enum { UCAD_HATCH_SOLID = 1 };

typedef struct UcadVertex {
    double x, y, z, bulge;
    double sw, ew;
    int flags;
} UcadVertex;

typedef struct UcadPattern {
    double angle;
    double bx, by, ox, oy;
    int dash0;
    int ndash;
} UcadPattern;

typedef struct UcadLtype {
    char name[256];
    int dash0;
    int ndash;
} UcadLtype;

typedef struct UcadStyle {
    char name[256];
    double height;
    double width;
    double oblique;
} UcadStyle;

typedef struct UcadMlineElem {
    double offset;
    int color;
    char ltype[64];
} UcadMlineElem;

typedef struct UcadMlineStyle {
    char name[256];
    int flags;
    int fill_color;
    double start_angle;
    double end_angle;
    int elem0;
    int nelem;
} UcadMlineStyle;

typedef struct UcadEntity {
    int kind;
    int layer;
    int color;
    int truecolor;
    int flags;
    int block_owned;
    int source;
    double x, y, x2, y2;
    double z, z2;
    double nx, ny, nz;
    double u0, u1, u2, u3, u4;
    int extra0, extra1;
    int align_h, align_v;
    int vert0;
    int nvert;
    int text0;
    int block;
    /* ltype: -1 bylayer, -2 byblock, -3 continuous, >=0 table index.
     * weight: -1 bylayer, -2 byblock, -3 default, else hundredths of a millimetre. */
    int ltype;
    int weight;
    double ltscale;
    int style;
} UcadEntity;

typedef struct UcadLayer {
    char name[256];
    char ltype_name[256];
    int color;
    int off;
    int frozen;
    int ltype;
    int lineweight;
} UcadLayer;

typedef struct UcadBlock {
    char name[256];
    double base_x, base_y;
    int ent0;
    int nent;
} UcadBlock;

struct UcadDrawing {
    UcadLayer *layers;
    int layer_count;
    int layer_cap;
    int current_layer; /* Active layer. New entities are created on it. */
    UcadBlock *blocks;
    int block_count;
    int block_cap;
    UcadEntity *entities;
    int ent_count;
    int ent_cap;
    UcadVertex *verts;
    int vert_count;
    int vert_cap;
    char *strings;
    int string_len;
    int string_cap;
    double *scalars;
    int scalar_count;
    int scalar_cap;
    UcadPattern *patterns;
    int pattern_count;
    int pattern_cap;
    UcadLtype *ltypes;
    int ltype_count;
    int ltype_cap;
    UcadStyle *styles;
    int style_count;
    int style_cap;
    UcadMlineElem *melems;
    int melem_count;
    int melem_cap;
    UcadMlineStyle *mstyles;
    int mstyle_count;
    int mstyle_cap;
    double ltscale;
    double dimtxt;
    double dimscale;
    int lwdisplay;
    int skipped;
    int pdmode;
    double pdsize;
    int insunits; /* $INSUNITS. Stored and written. Geometry stays in the file's numbers. */
    int lunits; /* $LUNITS 1..5. Default 2, decimal. Geometry is not rescaled. */
    int luprec; /* $LUPREC 0..8. Default 4. */
    int aunits; /* $AUNITS 0..4. Default 0, decimal degrees. */
    int auprec; /* $AUPREC 0..8. */
    double angbase; /* $ANGBASE, radians counterclockwise from east. */
    int angdir; /* $ANGDIR. 1 measures angles clockwise. */
    int lightingunits; /* $LIGHTINGUNITS. 0 generic, 1 foot-candles, 2 lux. */
    int modified; /* Differs from the last successful save or load. */
    int untitled; /* "Drawing N" while name is empty. 0 is shown as Drawing 1. */
    char name[256];
    char path[512];
};

#define UCAD_DOC_MAX 32

typedef struct UcadDoc {
    UcadDrawing drawing;
    UcadView view;
} UcadDoc;

struct UcadDocs {
    UcadDoc items[UCAD_DOC_MAX];
    int count;
    int active;
    int next_untitled;
    double ppu;
};

void ucad_drawing_init(UcadDrawing *drawing);
void ucad_drawing_free(UcadDrawing *drawing);
void ucad_docs_init(UcadDocs *docs, double ppu);
void ucad_docs_free(UcadDocs *docs);
int ucad_docs_add(UcadDocs *docs);
void ucad_docs_close(UcadDocs *docs, int index);
int ucad_dxf_load(UcadDrawing *drawing, const char *path, char *error, size_t error_n);
int ucad_dxf_save(const UcadDrawing *drawing, const char *path, int *unwritten, char *error,
                  size_t error_n);
int ucad_drawing_model_count(const UcadDrawing *drawing);
int ucad_drawing_bounds(const UcadDrawing *drawing, double *min_x, double *min_y, double *max_x,
                        double *max_y);
void ucad_aci_rgb(int aci, int *r, int *g, int *b);
void ucad_drawing_status(const UcadDrawing *drawing, char *out, size_t out_n);
void ucad_drawing_fit_view(UcadView *view, const UcadTuning *tune, const UcadDrawing *drawing,
                           float width_px, float height_px);
int ucad_drawing_add_line(UcadDrawing *drawing, double x0, double y0, double x1, double y1);
int ucad_drawing_add_point(UcadDrawing *drawing, double x, double y);
int ucad_drawing_add_rect(UcadDrawing *drawing, double x0, double y0, double x1, double y1);
int ucad_drawing_pop_line(UcadDrawing *drawing, double *x, double *y);
/* 1 when the line keeps the label. along is clamped to [0,1]. height <= 0 uses the style or 1.
   side is stored as given, including 0. */
int ucad_line_label_set(UcadDrawing *drawing, int index, const char *text, double along, double side,
                        double height);
/* Signed offset for a new label: a quarter-height gap past the glyphs, on the readable side.
   height <= 0 uses the style or 1. 0 when the line has no axis. */
double ucad_line_label_default_side(const UcadDrawing *drawing, int index, double height);
/* Anchor, baseline angle in radians, and the text box. 0 when the line has no label. */
int ucad_line_label_geom(const UcadDrawing *drawing, int index, double *x, double *y, double *angle,
                         double *width, double *height);
/* Project the cursor onto the line. Within snap_px, along snaps to the center and the side snaps
   to the gap, the stroke, or the opposite gap. */
int ucad_line_label_move(UcadDrawing *drawing, int index, double wx, double wy, double pixels_per_unit,
                         double snap_px);
/* Last model-space hit, or -1. Hidden and block-owned entities are skipped. pad is world units. */
int ucad_line_label_at(const UcadDrawing *drawing, double wx, double wy, double pad);
int ucad_line_at(const UcadDrawing *drawing, double wx, double wy, double pad);
/* add returns the new index, or -1. remove returns 1, 0 if it is the only layer, -1 if it has objects. */
int ucad_layer_add(UcadDrawing *drawing);
int ucad_layer_remove(UcadDrawing *drawing, int index);
/* 1 when a non-empty entity, including one owned by a block, uses the layer. */
int ucad_layer_has_objects(const UcadDrawing *drawing, int index);
/* Deletes objects on the layer, then removes it. Returns 1, or 0 if it is the only layer. */
int ucad_layer_delete(UcadDrawing *drawing, int index);
/* Case-insensitive layer lookup. -1 when the name is missing. */
int ucad_layer_find(const UcadDrawing *drawing, const char *name);
/* rename returns 1, 0 if the name is invalid, -1 if another layer already uses it. */
int ucad_layer_rename(UcadDrawing *drawing, int index, const char *name);
void ucad_layer_set_current(UcadDrawing *drawing, int index);
void ucad_layer_set_off(UcadDrawing *drawing, int index, int off);
void ucad_layer_set_color(UcadDrawing *drawing, int index, int aci);
/* 1 when the layer keeps the linetype. continuous, dashed, and dotted are built in.
   Any other name must already be in the drawing. */
int ucad_layer_set_ltype(UcadDrawing *drawing, int index, const char *name);
/* hundredths of a millimetre, or -3 for Default. 1 when the layer keeps that weight. */
int ucad_layer_set_lineweight(UcadDrawing *drawing, int index, int hundredths);
void ucad_layer_ltype_text(const UcadDrawing *drawing, int index, char *out, size_t out_n);
void ucad_lineweight_text(int hundredths, char *out, size_t out_n);
int ucad_ltype_choice_count(const UcadDrawing *drawing);
void ucad_ltype_choice_text(const UcadDrawing *drawing, int choice, char *out, size_t out_n);
int ucad_ltype_choice_selected(const UcadDrawing *drawing, int index);
int ucad_layer_apply_ltype_choice(UcadDrawing *drawing, int index, int choice);
int ucad_lineweight_choice_count(const UcadDrawing *drawing, int index);
void ucad_lineweight_choice_text(const UcadDrawing *drawing, int index, int choice, char *out, size_t out_n);
int ucad_lineweight_choice_selected(const UcadDrawing *drawing, int index);
int ucad_layer_apply_lineweight_choice(UcadDrawing *drawing, int index, int choice);
/* 1 when the drawing keeps the value. The same value does not mark the drawing changed.
   Angle degrees are 0 through 359.9. angbase_deg accepts any finite angle and wraps it. */
int ucad_units_set_lunits(UcadDrawing *drawing, int value);
int ucad_units_set_luprec(UcadDrawing *drawing, int value);
int ucad_units_set_aunits(UcadDrawing *drawing, int value);
int ucad_units_set_auprec(UcadDrawing *drawing, int value);
int ucad_units_set_insunits(UcadDrawing *drawing, int value);
int ucad_units_set_lighting(UcadDrawing *drawing, int value);
int ucad_units_set_angdir(UcadDrawing *drawing, int clockwise);
int ucad_units_set_angle_deg(UcadDrawing *drawing, double degrees);
int ucad_units_set_angbase_deg(UcadDrawing *drawing, double degrees);
void ucad_units_angle_text(double angbase, char *out, size_t out_n);
int ucad_units_choice_count(int menu);
void ucad_units_choice_text(int menu, int type, int choice, char *out, size_t out_n);
int ucad_units_choice_selected(const UcadDrawing *drawing, int menu);
int ucad_units_apply_choice(UcadDrawing *drawing, int menu, int choice);
void ucad_units_value_text(const UcadDrawing *drawing, int kind, char *out, size_t out_n);
void ucad_snap_resolve(const UcadDrawing *drawing, const UcadShell *shell, double pixels_per_unit,
                       double from_x, double from_y, int have_from, double x, double y, UcadSnap *out);

void ucad_shell_submit(UcadShell *shell, UcadView *view, UcadTuning *tune, float scale,
                       UcadDrawing *drawing, float view_w, float view_h);
void ucad_shell_pick(UcadShell *shell, UcadDrawing *drawing, double x, double y);
void ucad_shell_snap_miss(UcadShell *shell);
void ucad_shell_completion(const UcadShell *shell, const UcadView *view, const UcadTuning *tune,
                           float scale, const UcadDrawing *drawing, char *out, size_t out_n);
int ucad_shell_activity_at(const UcadLayout *layout, float x, float y);
int ucad_tab_rect(const UcadShell *shell, const UcadLayout *layout, int index, float *x, float *y,
                  float *w, float *h);
int ucad_tab_at(const UcadShell *shell, const UcadLayout *layout, float x, float y);

typedef struct UcadFrame {
    UcadRect *rects;
    int rect_count;
    int rect_cap;
    UcadLine *lines;
    int line_count;
    int line_cap;
    UcadGlyph *glyphs;
    int glyph_count;
    int glyph_cap;
    UcadTri *tris;
    int tri_count;
    int tri_cap;
    UcadTri *masks;
    int mask_count;
    int mask_cap;
    UcadMask *mask_spans;
    int mask_span_count;
    int mask_span_cap;
    /* Lines and triangles before these indexes are clipped to the drawing.
       Chrome after them is drawn on top of the window fills. */
    int chrome_line;
    int chrome_tri;
} UcadFrame;

void ucad_drawing_draw(UcadFrame *frame, const UcadView *view, UcadViewport viewport,
                       const UcadDrawing *drawing);

void ucad_frame_reset(UcadFrame *frame);
void ucad_frame_free(UcadFrame *frame);
int ucad_frame_rect(UcadFrame *frame, UcadRect rect);
int ucad_frame_line(UcadFrame *frame, UcadLine line);
int ucad_frame_tri(UcadFrame *frame, UcadTri tri);
int ucad_frame_mask(UcadFrame *frame, UcadTri tri, int after_line);
void ucad_frame_text(UcadFrame *frame, float x, float y, float scale, UcadColor color,
                     const char *message);
/* x,y is the unrotated top-left. angle is world CCW radians about the baseline. */
void ucad_frame_text_rotated(UcadFrame *frame, float x, float y, float scale, float angle,
                             float x_factor, float shear, UcadColor color, const char *message);

void ucad_scene_build(UcadFrame *frame, UcadJobs *jobs, const UcadView *view,
                      const UcadLayout *layout, const UcadShell *shell,
                      const UcadTuning *tune, double cursor_wx, double cursor_wy,
                      int cursor_inside, double fps, const char *backend,
                      const UcadDrawing *drawing);

int ucad_clip_line(float *x0, float *y0, float *x1, float *y1,
                   float xmin, float ymin, float xmax, float ymax);

float ucad_srgb_to_linear(float channel);

typedef struct UcadGpu UcadGpu;

typedef struct UcadGpuInfo {
    char backend[32];
    char device[128];
} UcadGpuInfo;

int ucad_gpu_create(UcadNative *native, UcadGpu **out);
void ucad_gpu_destroy(UcadGpu *gpu);
void ucad_gpu_resize(UcadGpu *gpu, uint32_t width_px, uint32_t height_px, float scale);
int ucad_gpu_begin(UcadGpu *gpu, UcadColor clear);
void ucad_gpu_scissor(UcadGpu *gpu, int x, int y, int w, int h);
void ucad_gpu_rects(UcadGpu *gpu, const UcadRect *rects, int count);
void ucad_gpu_lines(UcadGpu *gpu, const UcadLine *lines, int count);
void ucad_gpu_tris(UcadGpu *gpu, const UcadTri *tris, int count);
void ucad_gpu_glyphs(UcadGpu *gpu, const UcadGlyph *glyphs, int count);
void ucad_gpu_end(UcadGpu *gpu);
void ucad_gpu_info(const UcadGpu *gpu, UcadGpuInfo *info);
int ucad_gpu_self_test(void);

typedef struct UcadSpirv {
    uint32_t *words;
    int count;
} UcadSpirv;

int ucad_spirv_quad_vs(UcadSpirv *out);
int ucad_spirv_line_vs(UcadSpirv *out);
int ucad_spirv_solid_fs(UcadSpirv *out);
int ucad_spirv_glyph_fs(UcadSpirv *out);
void ucad_spirv_free(UcadSpirv *module);
int ucad_spirv_valid(const UcadSpirv *module);

int ucad_self_test(void);

#ifdef __cplusplus
}
#endif

#endif
