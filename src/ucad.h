#ifndef UCAD_H
#define UCAD_H

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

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
    UCAD_KEY_TAB,
    UCAD_KEY_DELETE,
    UCAD_KEY_UP,
    UCAD_KEY_DOWN
} UcadKey;

/* Command lines kept for Up and Down. A settings panel can keep fewer. */
enum { UCAD_HISTORY_MAX = 100 };

typedef enum UcadEventKind {
    UCAD_EVENT_CLOSE = 1,
    UCAD_EVENT_RESIZE,
    UCAD_EVENT_MOUSE_MOVE,
    UCAD_EVENT_MOUSE_BUTTON,
    UCAD_EVENT_SCROLL,
    UCAD_EVENT_KEY,
    UCAD_EVENT_TEXT,
    /* key is a card kind, UCAD_MENU_STATUS plus a status index, or UCAD_MENU_QUIT. */
    UCAD_EVENT_MENU
} UcadEventKind;

enum { UCAD_MENU_QUIT = 1000 };

/* View > Status. The menu id is UCAD_MENU_STATUS plus the index.
   The index order is left to right on the status bar. */
enum {
    UCAD_STATUS_UNITS = 0,
    UCAD_STATUS_XY,
    UCAD_STATUS_ZOOM,
    UCAD_STATUS_SNAP,
    UCAD_STATUS_API,
    UCAD_STATUS_FPS,
    UCAD_STATUS_COUNT
};

enum { UCAD_MENU_STATUS = 1100 };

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
/* Check marks on the View menu. shown holds the card kinds currently in the column. */
void ucad_platform_sync_cards(UcadPlatform *platform, const int *shown, int shown_count);
/* Check marks on View > Status. shown[i] is 1 when that readout is drawn. */
void ucad_platform_sync_status(UcadPlatform *platform, const int *shown, int shown_count);
/* Finder tags. An empty list leaves the file alone and returns 1.
   macOS stores a comma-separated list. Other platforms return 0 when it is not empty. */
int ucad_platform_set_tags(const char *path, const char *csv);
int ucad_platform_tag_text(const char *path, char *out, size_t out_n);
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
/* Width of the first length bytes. CR and LF add nothing. */
float ucad_text_width_span(const char *text, int length, float scale);
int ucad_text_glyphs(UcadGlyph *out, int cap, float x, float y, float scale,
                     UcadColor color, const char *text);

enum {
    UCAD_DRAW_NONE = 0,
    UCAD_DRAW_LINE = 1,
    UCAD_DRAW_RECT = 2,
    UCAD_DRAW_CIRCLE = 3,
    UCAD_DRAW_ARC = 4
};

/* Pick-first commands. 0 is idle selection. Join asks for lines. Break asks for one line, then two points.
   Explode asks for polylines when none are already selected. Fillet asks for two lines, or one polyline.
   The first fillet line is highlighted until the second object is chosen. Move asks for objects, then a
   base point and a second point. Erase asks for objects when none are selected, then removes them.
   Trim asks for cutting edges, then the part of a line, straight polyline, or circle to remove.
   Hatch asks for an internal point, or for closed objects to fill. Copy asks for a base point,
   then a second point, and stays for more copies. Mirror asks for two points on the mirror line,
   then whether to erase the source. Rotate asks for a base point, then an angle.
   Reference measures that angle from another angle. Copy rotates copies and keeps
   the originals. */
enum {
    UCAD_PICK_NONE = 0,
    UCAD_PICK_JOIN = 1,
    UCAD_PICK_BREAK_OBJECT = 2,
    UCAD_PICK_BREAK_FIRST = 3,
    UCAD_PICK_BREAK_SECOND = 4,
    UCAD_PICK_EXPLODE = 5,
    UCAD_PICK_FILLET_FIRST = 6,
    UCAD_PICK_FILLET_SECOND = 7,
    UCAD_PICK_FILLET_RADIUS = 8,
    UCAD_PICK_FILLET_TRIM = 9,
    UCAD_PICK_FILLET_POLY = 10,
    UCAD_PICK_MOVE = 11,
    UCAD_PICK_MOVE_BASE = 12,
    UCAD_PICK_MOVE_SECOND = 13,
    UCAD_PICK_MOVE_DISP = 14,
    UCAD_PICK_ERASE = 15,
    UCAD_PICK_TRIM_EDGES = 16,
    UCAD_PICK_TRIM_OBJECT = 17,
    UCAD_PICK_HATCH_POINT = 18,
    UCAD_PICK_HATCH_OBJS = 19,
    UCAD_PICK_COPY = 20,
    UCAD_PICK_COPY_BASE = 21,
    UCAD_PICK_COPY_SECOND = 22,
    UCAD_PICK_COPY_DISP = 23,
    UCAD_PICK_MIRROR = 24,
    UCAD_PICK_MIRROR_FIRST = 25,
    UCAD_PICK_MIRROR_SECOND = 26,
    UCAD_PICK_MIRROR_ERASE = 27,
    UCAD_PICK_ROTATE = 28,
    UCAD_PICK_ROTATE_BASE = 29,
    UCAD_PICK_ROTATE_ANGLE = 30,
    UCAD_PICK_ROTATE_REF = 31,
    UCAD_PICK_ROTATE_REF2 = 32,
    UCAD_PICK_ROTATE_NEW = 33,
    UCAD_PICK_ROTATE_NEW1 = 34,
    UCAD_PICK_ROTATE_NEW2 = 35,
    UCAD_PICK_DIM_FIRST = 36,
    UCAD_PICK_DIM_SECOND = 37,
    UCAD_PICK_DIM_OBJECT = 38,
    UCAD_PICK_DIM_PLACE = 39,
    UCAD_PICK_DIM_ANGLE = 40,
    UCAD_PICK_DIM_ANGLE2 = 41,
    UCAD_PICK_DIM_TEXT = 42,
    UCAD_PICK_DIM_RADIUS = 43,
    UCAD_PICK_DIM_RADIUS_PLACE = 44,
    UCAD_PICK_DIM_DIAMETER = 45,
    UCAD_PICK_DIM_DIAMETER_PLACE = 46,
    UCAD_PICK_DIM_ANGULAR = 47,
    UCAD_PICK_DIM_ANGULAR_LINE = 48,
    UCAD_PICK_DIM_ANGULAR_VERTEX = 49,
    UCAD_PICK_DIM_ANGULAR_FIRST = 50,
    UCAD_PICK_DIM_ANGULAR_SECOND = 51,
    UCAD_PICK_DIM_ANGULAR_PLACE = 52
};

enum {
    UCAD_CIRCLE_CENTER = 0,
    UCAD_CIRCLE_DIAMETER = 1,
    UCAD_CIRCLE_2P = 2,
    UCAD_CIRCLE_3P = 3,
    UCAD_CIRCLE_TTR = 4
};

/* ARC reuses circle_kind while draw_mode is ARC. begin_draw forces CENTER, so these
   values stay clear of the circle kinds and are set after that. */
enum {
    UCAD_ARC_3P = 10,
    UCAD_ARC_SCE = 11,
    UCAD_ARC_CSE = 12,
    UCAD_ARC_SCA = 13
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
    UCAD_OSNAP_NONE = 1 << 8,
    UCAD_OSNAP_GCE = 1 << 9,
    UCAD_OSNAP_TAN = 1 << 10,
    UCAD_OSNAP_PAR = 1 << 11
};

typedef struct UcadDocs UcadDocs;

/* One of each card. The column scrolls when they do not fit. */
enum { UCAD_PANEL_CARDS = 16 };

typedef struct UcadShell {
    int activity;
    int command_open;
    char command[512];
    int command_len;
    int caret;
    char status[320];
    /* Active LINE, RECT, CIRCLE, or ARC. Segments already accepted stay on Escape. */
    int draw_mode;
    int draw_points;
    int draw_anchor;
    double draw_x0, draw_y0;
    double draw_x, draw_y;
    /* CIRCLE. circle_kind is center, diameter, 2P, 3P, or TTR.
       During ARC it is 3P, SCE, CSE, or the included-angle prompt.
       circle_radius is the last radius and stays 0 until a circle is drawn.
       circle_x, circle_y is the extra construction point. */
    int circle_kind;
    double circle_radius;
    double circle_x, circle_y;
    int have_last;
    double last_x, last_y;
    /* Last pointer, unsnapped. A typed distance uses it. 0 sends that distance east.
       travel_* is the last committed line segment, used when the pointer is nearly along it. */
    int aim_valid;
    double aim_x, aim_y;
    int travel_valid;
    double travel_x, travel_y;
    int saved_have_last;
    double saved_last_x, saved_last_y;
    int osnap_on;
    int osnap_modes;
    int osnap_override;
    /* Parallel acquisition. osnap_par is 1 when a unit direction is stored.
       It sticks until the point is accepted, Escape, or the command ends. */
    int osnap_par;
    double osnap_par_x, osnap_par_y;
    int grid_on;
    double grid_spacing;
    /* View > Status. 1 draws that readout. The index order is left to right. */
    int status_show[UCAD_STATUS_COUNT];
    /* Right-hand column. A drag sticks until the column closes. */
    int panel_open;
    int panel_user;
    float panel_width;
    float panel_scroll;
    int panel_drag;
    int panel_reveal;
    int cards[UCAD_PANEL_CARDS];
    int card_count;
    char last_command[512];
    int last_len;
    /* Documents for close and bd. NULL keeps the one drawing passed to submit. */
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
    /* 1 layer color, 2 layer linetype, 3 layer lineweight, 4 line color, 5 hatch color. */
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
    /* Hatch/Fill. hatch_open bits expand a section. hatch_menu is the dropdown.
       hatch_edit types scale, angle, transparency, or gap tolerance. */
    int hatch_open;
    int hatch_menu;
    int hatch_scroll;
    int hatch_edit;
    char hatch_text[32];
    int hatch_len;
    int hatch_caret;
    /* Text. text_open bits expand a section. text_menu is the dropdown.
       text_edit types height, rotation, or width. text_phase runs text or mtext.
       text_fit is 0, 3 (aligned), or 5 (fit) for this command only.
       text_body accumulates mtext lines. Defaults live on the drawing. */
    int text_open;
    int text_menu;
    int text_scroll;
    int text_edit;
    char text_text[32];
    int text_len;
    int text_caret;
    int text_phase;
    int text_fit;
    int text_count;
    double text_x, text_y, text_x2, text_y2;
    char text_body[4096];
    int text_body_len;
    /* Line. line_open bits expand a section. line_menu is the dropdown.
       line_edit types the linetype scale. Defaults live on the drawing. */
    int line_open;
    int line_menu;
    int line_scroll;
    int line_edit;
    char line_text[32];
    int line_len;
    int line_caret;
    /* Dimensions card. dims_open bits expand a section. dims_menu is the layer list.
       dims_edit types text height, arrow size, or extension offset.
       Defaults live on the drawing. $DIMLAYER is the layer of the next dimension. */
    int dims_open;
    int dims_menu;
    int dims_scroll;
    int dims_edit;
    char dims_text[32];
    int dims_len;
    int dims_caret;
    /* Open/Save. file_open expands the File section. Project does not expand.
       file_binary is the format about to be written. file_phase 1 waits for the
       replace answer. file_dest is that resolved path. file_press is the browse
       button held down. */
    int file_open;
    int file_menu;
    int file_scroll;
    int file_edit;
    int file_press;
    char file_open_text[512];
    int file_open_len;
    int file_open_caret;
    char file_save_text[512];
    int file_save_len;
    int file_save_caret;
    char file_tags[256];
    int file_tags_len;
    int file_tags_caret;
    int file_binary;
    int file_phase;
    char file_dest[512];
    /* Global settings. One copy for the window. A drawing does not store these.
       grid_intensity is 0 (grid hidden) through 100 (full major and minor color).
       menu_opacity is how solid an open list is, 0 through 100.
       settings_open expands a section. settings_drag is the slider under the pointer. */
    int grid_intensity;
    int menu_opacity;
    /* 1 after a project file is loaded, until that project closes or global settings reload. */
    int project_settings;
    int settings_open;
    int settings_drag;
    /* Join, break, move, and fillet. pick_line is the line being broken, or the first fillet line.
       pick_x, pick_y is the move base or that fillet pick. The sel box is a screen drag. */
    int pick_phase;
    int pick_line;
    double pick_x, pick_y;
    int sel_down;
    int sel_dragging;
    float sel_x0, sel_y0, sel_x1, sel_y1;
    /* FILLET. fillet_radius survives the command and Escape. fillet_trim is 1 to trim the lines.
       fillet_undo is the in-command undo list. */
    double fillet_radius;
    int fillet_trim;
    int fillet_multiple;
    int fillet_back;
    int fillet_done;
    void *fillet_undo;
    /* TRIM. trim_all uses every object as a cutting edge. trim_done is 1 after a trim. */
    int trim_all;
    int trim_done;
    /* COPY. Each node is one batch of copies so Undo can drop the last batch. */
    void *copy_undo;
    /* ROTATE. rotate_copy keeps the originals for this command.
       rotate_ref is the reference angle in degrees. */
    int rotate_copy;
    double rotate_ref;
    /* DIMLINEAR, DIMRADIUS, DIMDIAMETER, and DIMANGULAR. dim_lock is -1 to follow the cursor,
       0 horizontal, 1 vertical, and 2 rotated. During a radius or diameter it is 1 when the
       picked stroke is an arc. During an angular dimension, 1 keeps the arc's own sweep.
       dim_angle is the rotated angle in degrees. An empty dim_text uses the measured value.
       dim_radial is 1 for a radius, 2 for a diameter, and 3 for an angular dimension.
       dim_ax, dim_ay is the first point of a two-point dimension-line angle, the arc sweep
       in radians while a radius or diameter is placed, or the second leg of an angular dimension. */
    int dim_lock;
    int dim_radial;
    double dim_angle;
    char dim_text[64];
    double dim_ax, dim_ay;
    /* QUIT. quitting walks each modified tab through the save prompt.
       request_quit asks the window loop to exit. */
    int quitting;
    int request_quit;
    /* Command history. history_limit is how many lines Up and Down keep.
       history_browse is -1 on the line being typed. */
    int history_limit;
    int history_count;
    int history_browse;
    char history[UCAD_HISTORY_MAX][512];
    char history_draft[512];
    int history_draft_len;
    int history_draft_caret;
    int history_draft_open;
} UcadShell;

enum {
    UCAD_CARD_STYLE = 1,
    UCAD_CARD_LAYERS = 2,
    UCAD_CARD_UNITS = 3,
    UCAD_CARD_HATCH = 4,
    UCAD_CARD_SETTINGS = 5,
    UCAD_CARD_OSNAP = 6,
    UCAD_CARD_TEXT = 7,
    UCAD_CARD_LINE = 8,
    UCAD_CARD_DIM = 9,
    UCAD_CARD_FILE = 10
};

enum {
    UCAD_PANEL_NONE = 0,
    UCAD_PANEL_COLLAPSE = 1,
    UCAD_PANEL_DRAG = 2,
    UCAD_PANEL_CLOSE = 3,
    UCAD_PANEL_LINEWEIGHT = 4,
    UCAD_PANEL_LAYER = 5,
    UCAD_PANEL_UNITS = 6,
    UCAD_PANEL_HATCH = 7,
    UCAD_PANEL_SETTINGS = 8,
    UCAD_PANEL_OSNAP = 9,
    UCAD_PANEL_TEXT = 10,
    UCAD_PANEL_LINE = 11,
    UCAD_PANEL_DIM = 12,
    UCAD_PANEL_FILE = 13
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
    UCAD_HATCH_APPEAR = 1,
    UCAD_HATCH_BEHAVE = 2,
    UCAD_HATCH_PATTERN = 3,
    UCAD_HATCH_SCALE = 4,
    UCAD_HATCH_ANGLE = 5,
    UCAD_HATCH_COLOR = 6,
    UCAD_HATCH_TRANS = 8,
    UCAD_HATCH_ASSOC = 9,
    UCAD_HATCH_ISLAND = 10,
    UCAD_HATCH_ORDER = 11,
    UCAD_HATCH_GAP = 12,
    UCAD_HATCH_CHOICE = 13,
    UCAD_HATCH_DISMISS = 14
};

enum { UCAD_HATCH_OPEN_APPEAR = 1, UCAD_HATCH_OPEN_BEHAVE = 2 };

enum { UCAD_SETTINGS_APPEAR = 1, UCAD_SETTINGS_GRID = 2, UCAD_SETTINGS_MENU = 3 };

enum {
    UCAD_OSNAP_ROW_END = 1,
    UCAD_OSNAP_ROW_MID = 2,
    UCAD_OSNAP_ROW_CEN = 3,
    UCAD_OSNAP_ROW_GCE = 4,
    UCAD_OSNAP_ROW_NOD = 5,
    UCAD_OSNAP_ROW_QUA = 6,
    UCAD_OSNAP_ROW_INT = 7,
    UCAD_OSNAP_ROW_PER = 8,
    UCAD_OSNAP_ROW_TAN = 9,
    UCAD_OSNAP_ROW_NEA = 10,
    UCAD_OSNAP_ROW_PAR = 11,
    UCAD_OSNAP_ROW_GRID = 12
};

enum { UCAD_SETTINGS_OPEN_APPEAR = 1 };

enum {
    UCAD_TEXT_APPEAR = 1,
    UCAD_TEXT_STYLE = 2,
    UCAD_TEXT_HEIGHT = 3,
    UCAD_TEXT_ROT = 4,
    UCAD_TEXT_JUST = 5,
    UCAD_TEXT_MULTI = 6,
    UCAD_TEXT_WIDTH = 7,
    UCAD_TEXT_CHOICE = 8,
    UCAD_TEXT_DISMISS = 9
};

enum { UCAD_TEXT_OPEN_APPEAR = 1, UCAD_TEXT_OPEN_MULTI = 2 };

enum { UCAD_TEXT_MENU_STYLE = 1, UCAD_TEXT_MENU_JUST = 2 };

enum {
    UCAD_LINE_APPEAR = 1,
    UCAD_LINE_COLOR = 2,
    UCAD_LINE_LTYPE = 3,
    UCAD_LINE_WEIGHT = 4,
    UCAD_LINE_SCALE = 5,
    UCAD_LINE_LTSCALE = 6,
    UCAD_LINE_CHOICE = 7,
    UCAD_LINE_DISMISS = 8
};

enum { UCAD_LINE_OPEN_APPEAR = 1, UCAD_LINE_OPEN_SCALE = 2 };

enum { UCAD_LINE_MENU_COLOR = 1, UCAD_LINE_MENU_LTYPE = 2, UCAD_LINE_MENU_WEIGHT = 3 };

enum {
    UCAD_DIM_APPEAR = 1,
    UCAD_DIM_HEIGHT = 2,
    UCAD_DIM_ARROW = 3,
    UCAD_DIM_EXO = 4,
    UCAD_DIM_UNITS = 5,
    UCAD_DIM_LAYER = 6,
    UCAD_DIM_DIMLAYER = 7,
    UCAD_DIM_CHOICE = 8,
    UCAD_DIM_DISMISS = 9
};

enum { UCAD_DIM_OPEN_APPEAR = 1, UCAD_DIM_OPEN_LAYER = 2 };

enum { UCAD_DIM_MENU_LAYER = 1, UCAD_DIM_MENU_UNITS = 2 };

enum {
    UCAD_FILE_PROJECT = 1,
    UCAD_FILE_FILE = 2,
    UCAD_FILE_OPEN = 3,
    UCAD_FILE_OPEN_BROWSE = 4,
    UCAD_FILE_SAVE = 5,
    UCAD_FILE_SAVE_BROWSE = 6,
    UCAD_FILE_FORMAT = 7,
    UCAD_FILE_TAGS = 8,
    UCAD_FILE_CHOICE = 9,
    UCAD_FILE_DISMISS = 10
};

enum { UCAD_FILE_OPEN_FILE = 1 };

enum { UCAD_FILE_MENU_FORMAT = 1 };

/* Binary DXF value tags. 280-289 are 16-bit, the same width as 270-279. */
enum {
    UCAD_DXF_UNKNOWN = 0,
    UCAD_DXF_STRING = 1,
    UCAD_DXF_DOUBLE = 2,
    UCAD_DXF_INT16 = 3,
    UCAD_DXF_INT32 = 4,
    UCAD_DXF_INT64 = 5,
    UCAD_DXF_BYTE = 6,
    UCAD_DXF_CHUNK = 7
};

enum {
    UCAD_TEXT_PHASE_START = 1,
    UCAD_TEXT_PHASE_SECOND = 2,
    UCAD_TEXT_PHASE_LINE = 3,
    UCAD_TEXT_PHASE_INSERT = 4,
    UCAD_TEXT_PHASE_BODY = 5,
    UCAD_TEXT_PHASE_JUST = 6
};

enum { UCAD_HATCH_MENU_PATTERN = 1, UCAD_HATCH_MENU_COLOR = 2, UCAD_HATCH_MENU_ORDER = 3 };

/* Short pill. Flat top and bottom, round ends, 2.5 times the knob width, right justified.
   Off keeps the knob on the left. On keeps it on the right. */
typedef struct UcadSwitchGeom {
    float x, y, w, h;
    float knob_x, knob_y, knob_r;
    unsigned track;
    unsigned knob;
} UcadSwitchGeom;

/* Long pill in the value column. The track and the readout together are box_w.
   0 keeps the knob on the left. 100 keeps it on the right. text is the readout. */
typedef struct UcadSliderGeom {
    float x, y, w, h;
    float knob_x, knob_y, knob_r;
    float zero_x, span;
    float value_x, value_y;
    float gap;
    float reserved;
    char text[8];
} UcadSliderGeom;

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
    float browse_w;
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
    UcadCardGeom cards[UCAD_PANEL_CARDS];
    int palette;
    float pal_x, pal_y, pal_w, pal_h;
    float pal_cell, pal_gap;
    float pal_grid_x, pal_grid_y;
    float pal_header;
    /* 1 is the color grid. 2 is the linetype list. 3 is the lineweight list.
       Line and hatch color use that same grid. pal_extra is the labeled rows above it. */
    int pal_kind;
    int pal_rows;
    int pal_extra;
    float pal_extra_h;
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
void ucad_shell_set_aim(UcadShell *shell, double x, double y);
/* Frees the in-command fillet undo list. The radius and trim mode stay. */
void ucad_shell_drop_fillet(UcadShell *shell);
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
void ucad_shell_show_hatch(UcadShell *shell);
void ucad_layer_boxes(float scale, float card_x, UcadLayerBoxes *out);
void ucad_units_boxes(float scale, float card_x, UcadUnitsBoxes *out);
void ucad_hatch_boxes(float scale, float card_x, UcadUnitsBoxes *out);
int ucad_units_row_count(int open_mask);
int ucad_units_row_kind(int open_mask, int row);
int ucad_units_menu_for(int kind);
void ucad_units_click(UcadShell *shell, UcadDrawing *drawing, const UcadPanelHit *hit);
/* 1 when the custom-angle edit or an open dropdown consumed the key or text. */
int ucad_units_input(UcadShell *shell, UcadDrawing *drawing, int key, unsigned text, int is_text);
void ucad_units_scroll(UcadShell *shell, double dy);
void ucad_hatch_click(UcadShell *shell, UcadDrawing *drawing, const UcadPanelHit *hit);
/* 1 when a typed hatch field or an open dropdown consumed the key or text. */
int ucad_hatch_input(UcadShell *shell, UcadDrawing *drawing, int key, unsigned text, int is_text);
void ucad_hatch_scroll(UcadShell *shell, double dy);
void ucad_shell_show_settings(UcadShell *shell);
void ucad_settings_boxes(float scale, float card_x, UcadUnitsBoxes *out);
int ucad_settings_row_count(int open_mask);
int ucad_settings_row_kind(int open_mask, int row);
/* percent appends %. The readout column is wide enough for "100%". */
void ucad_slider_geom(float box_x, float box_y, float box_w, float box_h, float scale, float value_scale,
                      int value, int percent, UcadSliderGeom *out);
int ucad_slider_value_at(const UcadSliderGeom *slider, float x);
void ucad_settings_click(UcadShell *shell, const UcadPanelHit *hit);
void ucad_settings_drag(UcadShell *shell, const UcadLayout *layout, const UcadDrawing *drawing, float x);
void ucad_shell_show_osnap(UcadShell *shell);
void ucad_osnap_boxes(float scale, float card_x, UcadUnitsBoxes *out);
int ucad_osnap_row_count(void);
int ucad_osnap_row_kind(int row);
int ucad_osnap_row_bit(int kind);
/* 1 when object snap is on and this row's mode is in the mask. */
int ucad_osnap_switch_on(const UcadShell *shell, int kind);
void ucad_osnap_add(UcadShell *shell, int bit);
void ucad_osnap_remove(UcadShell *shell, int bit);
/* Clears the one-shot override and a parallel direction after a point or a cancel. */
void ucad_osnap_drop_point(UcadShell *shell);
void ucad_osnap_click(UcadShell *shell, const UcadPanelHit *hit);
/* Status readouts packed against the right edge of the bar. prefix is the text
   to the left of the snap mark, or every readout when that mark is hidden.
   suffix is the text to its right. show_snap is 0 when the mark is hidden, and
   the hit pad is then empty. crossed is 1 when no object-snap mode is active. */
typedef struct UcadOsnapIcon {
    float x, y, w, h;
    float ax, ay;
    float bx, by;
    float cx, cy;
    float text_x, text_y, text_scale;
    float suffix_x;
    char prefix[160];
    char suffix[64];
    int crossed;
    int show_snap;
} UcadOsnapIcon;
int ucad_osnap_icon(const UcadLayout *layout, const UcadView *view, const UcadShell *shell,
                    const UcadDrawing *drawing, float scale, int cursor_inside, double cursor_x, double cursor_y,
                    const char *backend, double fps, UcadOsnapIcon *out);
/* 1 when the point is on the icon. That opens the Object Snaps card. */
int ucad_status_osnap_click(UcadShell *shell, const UcadLayout *layout, const UcadView *view,
                            const UcadDrawing *drawing, float scale, int cursor_inside, double cursor_x,
                            double cursor_y, const char *backend, double fps, float x, float y);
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
/* Delete. An open command line removes the character at the caret.
   With the line closed and no command running, this is erase. Returns 1 when the key was used. */
int ucad_shell_delete(UcadShell *shell, UcadDrawing *drawing);
/* Pick, drag, or release a line label. Screen coordinates. Drag stays on the line axis. */
void ucad_shell_label_press(UcadShell *shell, UcadDrawing *drawing, const UcadView *view,
                            UcadViewport viewport, double sx, double sy);
void ucad_shell_label_drag(UcadShell *shell, UcadDrawing *drawing, const UcadView *view,
                           UcadViewport viewport, double sx, double sy);
void ucad_shell_label_release(UcadShell *shell);
/* Idle, join, explode, and move drags. A short release picks one line, or a polyline when idle,
   exploding, or moving. A longer drag boxes those objects. Break-point and move-point phases take
   the click as a point. Fillet object phases take the click as a pick and ignore a drag.
   Screen coordinates. */
void ucad_shell_select_press(UcadShell *shell, UcadDrawing *drawing, double sx, double sy);
void ucad_shell_select_move(UcadShell *shell, double sx, double sy);
void ucad_shell_select_release(UcadShell *shell, UcadDrawing *drawing, const UcadView *view,
                               UcadViewport viewport, double sx, double sy, int shift);
/* Clear the line selection, then handle Escape. */
void ucad_shell_escape(UcadShell *shell, UcadDrawing *drawing);
/*
 * Model space, in AutoCAD's sense. block_owned entities belong to a BLOCK.
 * LINE: (x,y)-(x2,y2). selected is the pick order, or 0, and is not written.
 * A label is text0, along u3 in [0,1], side u4 in world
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
 * MTEXT stores the reference width in u2. 0 does not wrap. Newlines in the
 * string are paragraph breaks.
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
 * DIM: linear dimension when flags is 0. (x,y) and (x2,y2) are the extension origins.
 * (u0,u1) is a point on the dimension line. u2 is that line's angle in degrees.
 * A radius (flags 1) or diameter (flags 2) stores the center in (x,y), the chord point
 * in (x2,y2), and the placement in (u0,u1). u2 stays 0. An angular dimension (flags 3)
 * stores the vertex in (x,y), one leg point in (x2,y2), the other in (u0,u1), and the
 * dimension-arc radius in u2. extra0 is 0 for the CCW wedge from the first leg to the
 * second, and 1 for the other wedge. u3 is the text height, u4 the arrow size, and u5
 * the extension offset, baked when the dimension is created. text0 is an override, or
 * -1 when the text is the measured value.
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
    UCAD_ENT_TOLERANCE,
    UCAD_ENT_DIM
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

/* 0 is a linear dimension. Radius, diameter, and angular keep these values. */
enum { UCAD_DIM_RADIUS = 1, UCAD_DIM_DIAMETER = 2, UCAD_DIM_ANGULAR = 3 };

enum { UCAD_ANG_LINE = 1, UCAD_ANG_ARC = 2, UCAD_ANG_CIRCLE = 3 };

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
    double u0, u1, u2, u3, u4, u5;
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
    /* 0, or the order this object was picked. Not written to DXF. */
    int selected;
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
    /* Hatch/Fill defaults for this tab. Names are the acad.pat set. */
    char hatch_pattern[32];
    double hatch_scale;
    double hatch_angle; /* Degrees. */
    int hatch_bg; /* -1 keeps the layer color. 1..255 is the hatch entity ACI. */
    int hatch_trans; /* 0..90. */
    int hatch_assoc;
    int hatch_island;
    int hatch_order; /* 0 none, 1 back, 2 front, 3 behind boundary, 4 in front of boundary. */
    double hatch_gap;
    /* Text defaults for this tab. Not written as header variables.
       text_style -1 is STANDARD. A style height above 0 replaces text_height.
       text_width 0 does not wrap mtext. */
    int text_style;
    double text_height;
    double text_rotation;
    int text_align_h;
    int text_align_v;
    double text_width;
    /* Stroke defaults for the next line, point, rectangle, or circle.
       Not written as header variables. 256, -1, -1, and 1 follow the layer. */
    int line_color;
    int line_ltype;
    int line_weight;
    double line_ltscale;
    /* Next dimension. Height, arrow, and extension offset are not header variables.
       dimlayer is $DIMLAYER. "." uses the current layer. A name places each new
       dimension on that layer and leaves dimensions already drawn where they are. */
    double dim_height;
    double dim_arrow;
    double dim_exo;
    char dimlayer[256];
    int sel_seq; /* Next line pick order. Not written. */
    int modified; /* Differs from the last successful save or load. */
    int untitled; /* "Drawing N" while name is empty. 0 is shown as Drawing 1. */
    char name[256];
    char path[512];
    int dxf_binary; /* 0 ASCII, 1 binary. Not a header variable. */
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
/* binary 1 writes AutoCAD binary DXF. The caller records that choice on the drawing. */
int ucad_dxf_save_fmt(const UcadDrawing *drawing, const char *path, int binary, int *unwritten,
                      char *error, size_t error_n);
/* 1 when the file opened. binary is 1 only for a sentinel at byte 0. A missing file returns 0. */
int ucad_dxf_is_binary(const char *path, int *binary);
int ucad_dxf_value_kind(int code);
/* 1 pair, 0 clean EOF, -1 a short or unknown value. The payload is consumed either way. */
int ucad_dxf_read_binary_text(FILE *fp, int wide, int *code, char *value, size_t value_n);
/* Position fp on the first pair. 1 when the seek works. */
int ucad_dxf_prepare(FILE *fp, int *binary, int *wide);
/* 1 when the typed pairs match. check 1 also converts the output back. comments may be NULL. */
int ucad_dxf_convert(const char *src, const char *dst, int to_binary, int check, int *comments,
                     char *error, size_t error_n);
int ucad_dxf_write_code(FILE *fp, int code);
int ucad_dxf_write_string(FILE *fp, int code, const char *text);
int ucad_dxf_write_int(FILE *fp, int code, long long value);
int ucad_dxf_write_real(FILE *fp, int code, double value);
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
int ucad_drawing_add_circle(UcadDrawing *drawing, double x, double y, double radius);
/* 1 when the arc was added. Equal angles, a radius that is not positive, or a value that
   is not finite adds nothing. Degrees are stored counterclockwise in [0, 360). */
int ucad_drawing_add_arc(UcadDrawing *drawing, double x, double y, double radius, double start_deg,
                         double end_deg);
/* Picture of one dimension. ext0 and ext1 are the extension lines. A radius or diameter
   leaves those at the arrow and sets radial. one_arrow skips the second arrow. arc_dim
   draws the dimension line as an arc from arc_a0 to arc_a1, counterclockwise, in radians.
   dim is the straight dimension line. Each arrow is tip, left barb, right barb. text is
   the measured value or the override. A measured radius starts with R, a diameter with D. */
typedef struct UcadDimGeom {
    double measure;
    double ext0[4];
    double ext1[4];
    double dim[4];
    double arrow0[6];
    double arrow1[6];
    double text_x, text_y, text_h;
    char text[64];
    int radial;
    int one_arrow;
    int arc_dim;
    double arc_cx, arc_cy, arc_r, arc_a0, arc_a1;
} UcadDimGeom;
/* 1 when the dimension was added. 0 when a value is not finite or memory ran out.
   text_override NULL or empty stores the measured length. Text height, arrow size, and
   the extension offset are copied from the drawing and do not follow later changes.
   A dimension layer other than "." places the new dimension on that layer. */
int ucad_drawing_add_dim_linear(UcadDrawing *drawing, double x1, double y1, double x2, double y2, double qx,
                                double qy, double angle_deg, const char *text_override);
/* 1 when the radius dimension was added. The arrow lands on the circle in the direction from
   the center through qx,qy. A placement on the center, a radius that is not positive, or a
   value that is not finite adds nothing. Text height and arrow size are copied from the drawing. */
int ucad_drawing_add_dim_radius(UcadDrawing *drawing, double cx, double cy, double radius, double qx,
                                double qy, const char *text_override);
/* 1 when the diameter dimension was added. The chord runs through the center toward qx,qy.
   A placement on the center, a radius that is not positive, or a value that is not finite
   adds nothing. */
int ucad_drawing_add_dim_diameter(UcadDrawing *drawing, double cx, double cy, double radius, double qx,
                                  double qy, const char *text_override);
/* 1 when the angular dimension was added. The arc is centered on the vertex at radius.
   wedge 0 is counterclockwise from the first leg to the second. wedge 1 is the other way.
   A radius that is not positive, a leg on the vertex, or a value that is not finite adds nothing. */
int ucad_drawing_add_dim_angular(UcadDrawing *drawing, double vx, double vy, double x1, double y1, double x2,
                                 double y2, double radius, int wedge, const char *text_override);
/* 0 when the placement lies on the counterclockwise sweep from leg 1 to leg 2. 1 is the other sweep. */
int ucad_dim_angular_wedge(double vx, double vy, double x1, double y1, double x2, double y2, double qx,
                           double qy);
/* Dimension-line angle in degrees. lock -1 follows the cursor, 0 is horizontal, 1 is vertical,
   and 2 uses rotated. An equal cursor offset prefers horizontal. */
double ucad_dim_linear_angle(int lock, double rotated, double x1, double y1, double x2, double y2, double qx,
                             double qy);
/* 1 when entity is a dimension and out receives its world picture. */
int ucad_dim_geom(const UcadDrawing *drawing, const UcadEntity *entity, UcadDimGeom *out);
/* 1 and the endpoints of the nearest line or straight polyline edge within pad. A bulge is skipped.
   pad 0 still hits a point on the segment. */
int ucad_dim_segment_at(const UcadDrawing *drawing, double x, double y, double pad, double *x0, double *y0,
                        double *x1, double *y1);
/* 1 and the world center and radius of the nearest circle or arc stroke within pad.
   The open side of an arc misses, except a point within pad of an endpoint. pad 0 still
   hits a point on the stroke. A line is not a target. */
int ucad_dim_radius_at(const UcadDrawing *drawing, double x, double y, double pad, double *cx, double *cy,
                       double *radius);
/* Same stroke test as ucad_dim_radius_at. is_arc is 1 for an arc, and a0,a1 are that sweep in radians. */
int ucad_dim_curve_at(const UcadDrawing *drawing, double x, double y, double pad, double *cx, double *cy,
                      double *radius, double *a0, double *a1, int *is_arc);
/* Nearest line, arc, or circle stroke. kind is UCAD_ANG_LINE, UCAD_ANG_ARC, or UCAD_ANG_CIRCLE. */
typedef struct UcadAngularHit {
    int kind;
    double x0, y0, x1, y1;
    double cx, cy, radius;
    double a0, a1;
} UcadAngularHit;
int ucad_dim_angular_at(const UcadDrawing *drawing, double x, double y, double pad, UcadAngularHit *hit);
/* 1 when the text was added. Height must be positive. mtext stores width in u2.
   style -1 uses the entity height. A newline in string is a paragraph break. */
int ucad_drawing_add_text(UcadDrawing *drawing, double x, double y, double x2, double y2, double height,
                          double rotation, int align_h, int align_v, int style, int mtext, double width,
                          const char *string);
/* Fill one closed boundary around a point, or each selected closed boundary.
   Returns how many hatches were added, or -1 if memory ran out. out_index receives the last one. */
int ucad_drawing_hatch_point(UcadDrawing *drawing, double x, double y, int *out_index);
int ucad_drawing_hatch_selected(UcadDrawing *drawing, int *out_index);
/* Circle through three points. 0 when the points are collinear or a radius is not positive. */
int ucad_circle_through(double x0, double y0, double x1, double y1, double x2, double y2, double *cx,
                        double *cy, double *radius);
/* 1 and the center when a tangent circle exists. 0 when the objects were found and no
   circle fits. -1 when a pick misses. pad is the world tolerance. 0 still hits a point
   on the object. Lines, circles, arcs, xlines, rays, and polyline edges are targets. */
int ucad_circle_tangent(const UcadDrawing *drawing, double x0, double y0, double x1, double y1,
                        double radius, double pad, double *cx, double *cy);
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
/* World endpoints of a line, including its extrusion. 0 when the entity is missing. */
int ucad_line_world(const UcadEntity *entity, double *x0, double *y0, double *x1, double *y1);
/* World center and radius of a circle, including its extrusion. 0 when it is not a circle
   or the radius is not positive. */
int ucad_circle_world(const UcadEntity *entity, double *cx, double *cy, double *radius);
/* World center, radius, and sweep of an arc, including its extrusion. a0 and a1 are world
   radians, drawn from a0 toward a1. 0 when it is not an arc or the radius is not positive. */
int ucad_arc_world(const UcadEntity *entity, double *cx, double *cy, double *radius, double *a0, double *a1);
/* Selected model lines. Hidden and block-owned lines are not counted. */
int ucad_selection_count(const UcadDrawing *drawing);
/* Selected lines, polylines, circles, arcs, text, and dimensions. Hidden and block-owned objects are not counted. */
int ucad_selection_model_count(const UcadDrawing *drawing);
/* The line index when exactly one line is selected, otherwise -1. */
int ucad_selection_line(const UcadDrawing *drawing);
void ucad_selection_clear(UcadDrawing *drawing);
/* 1 added, 0 removed, -1 missed. Shift toggles. A miss clears only when clear_on_miss is set and Shift is up. */
int ucad_line_select_click(UcadDrawing *drawing, double x, double y, double pad, int shift, int clear_on_miss);
/* The same rules as a line click. A polyline edge, a circle stroke, an arc stroke, text, and a
   dimension's extension lines, dimension line, and text are targets.
   The interior of a circle or an arc is empty paper. An arc hit stays on its sweep. Text hits its letters. */
int ucad_entity_select_click(UcadDrawing *drawing, double x, double y, double pad, int shift, int clear_on_miss);
/* Window keeps lines, polylines, circles, arcs, text, and dimensions wholly inside. Crossing also keeps a stroke
   that meets the box, text whose box meets it, and a dimension whose picture meets it. Shift removes. */
void ucad_lines_select_box(UcadDrawing *drawing, double x0, double y0, double x1, double y1, int crossing,
                           int shift);
/* One drawn polyline segment, in order, including the closing edge. 1 is a line, 2 is a bulge arc,
   and 0 means which is past the end. Arc angles are radians, drawn from a0 toward a1. Width is ignored. */
int ucad_poly_segment(const UcadDrawing *drawing, int index, int which, int *arc, double *x0, double *y0,
                      double *x1, double *y1, double *cx, double *cy, double *radius, double *a0, double *a1);
/* 1 when selected lines became a line or a polyline. 0 when fewer than two can join.
   -1 on allocation failure. Collinear lines become one line and a gap closes. Lines that
   meet end to end become one polyline. The result stays selected and keeps the first
   line's layer and color. */
int ucad_lines_join(UcadDrawing *drawing);
/* 1 when the line was split or trimmed. 0 when the points do not change it. -1 on allocation failure.
   The points are projected onto the segment. A coincident pair splits with no gap. */
int ucad_line_break(UcadDrawing *drawing, int index, double x0, double y0, double x1, double y1);
/* 1 when the picked portion was removed. 0 when no cutting edge crosses it.
   2 when this object cannot be trimmed. -1 on allocation failure.
   all_edges 0 uses the other selected objects as edges. The picked object is not its own edge.
   A line is shortened or split. A straight polyline opens around the removed span.
   A circle becomes an arc: the picked span between cutting edges is removed.
   An arc shortens to the nearest cutting edges, or becomes two arcs when the pick
   falls between them. A selected arc cuts where its sweep meets the target. */
int ucad_entity_trim(UcadDrawing *drawing, int index, double x, double y, int all_edges);
/* 1 when at least one selected polyline became lines and arcs. 0 when none did. -1 on allocation failure.
   Width is discarded. The polyline is removed. Objects that cannot explode stay selected. */
int ucad_entities_explode(UcadDrawing *drawing);
/* 1 when at least one selected object was removed. 0 when none was.
   Block-owned objects stay. A removed object's selection is cleared. */
int ucad_entities_erase(UcadDrawing *drawing);
/* 1 when at least one selected object can move. 0 when none can. dx and dy are world units.
   A zero vector leaves the geometry and the modified flag alone. The selection stays.
   A line label stays on the line. Block-owned objects stay. */
int ucad_entities_move(UcadDrawing *drawing, double dx, double dy);
/* How many copies were added, or -1 if memory ran out. 0 when nothing selected can be copied.
   Each copy is the same object shifted by dx, dy. A zero vector still adds a coincident copy.
   Originals stay selected. Copies are not selected. out_first is the first new entity. */
int ucad_entities_copy(UcadDrawing *drawing, double dx, double dy, int *out_first, int *out_count);
/* How many objects were mirrored, or -1 if memory ran out. 0 when the two points coincide or
   nothing selected can be mirrored. keep_source leaves the originals and mirrors the copies.
   Otherwise the selected objects themselves are reflected. */
int ucad_entities_mirror(UcadDrawing *drawing, double ax, double ay, double bx, double by, int keep_source);
/* How many objects were rotated, or -1 if memory ran out. 0 when nothing selected can rotate.
   degrees is counterclockwise about (bx, by) in world space. A multiple of 360, including 0,
   leaves the geometry and the modified flag alone. keep_source copies first and rotates the copies,
   and a multiple of 360 still adds a coincident copy. Text turns with the angle. Block-owned objects stay. */
int ucad_entities_rotate(UcadDrawing *drawing, double bx, double by, double degrees, int keep_source);
/* Last model line, polyline edge, circle stroke, arc stroke, or text within pad, or -1. The interior
   of a circle or an arc is a miss. An arc misses off its sweep. Text hits its letters. Does not
   change the selection. */
int ucad_entity_at(const UcadDrawing *drawing, double x, double y, double pad);
/* World point a selected text grip sits on. That is the insertion point, or the alignment point when
   the text is positioned from one. 0 when the entity is not text. */
int ucad_text_anchor(const UcadDrawing *drawing, const UcadEntity *entity, double *x, double *y);
/* Closest trim stroke within pad, or -1. An equal distance keeps an unselected object, so a
   selected cutting edge does not take a click that is also on the outer circle. */
int ucad_trim_target_at(const UcadDrawing *drawing, double x, double y, double pad);
/* 1 when the corner was filleted. 2 when that radius leaves the lines unchanged.
   0 when these objects cannot be filleted. -1 on allocation failure. -2 when the lines are parallel.
   The picks choose the kept side. radius 0 meets at the intersection. trim 0 leaves the endpoints. */
int ucad_lines_fillet(UcadDrawing *drawing, int first, int second, double x0, double y0, double x1, double y1,
                      double radius, int trim);
/* 1 when a straight polyline gained arcs. 2 when there is nothing to change.
   0 when it cannot be filleted. -1 on allocation failure. -3 when the radius does not fit.
   Width is discarded. The polyline stays one object. */
int ucad_poly_fillet(UcadDrawing *drawing, int index, double radius);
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
/* Table index of that name, or -1. The match ignores case. */
int ucad_ltype_find(const UcadDrawing *drawing, const char *name);
/* Create the pattern when the name is missing. An existing name keeps its dashes.
   Returns the table index, or -1. */
int ucad_ltype_ensure(UcadDrawing *drawing, const char *name, const double *dash, int ndash);
int ucad_lineweight_standard_count(void);
int ucad_lineweight_standard_at(int index);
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
/* Length and angle text in the drawing's $LUNITS / $AUNITS format. */
void ucad_format_length(const UcadDrawing *drawing, double value, char *out, size_t out_n);
void ucad_format_angle(const UcadDrawing *drawing, double degrees, char *out, size_t out_n);
/* 1 when text starts with a length, converted into drawing units. *end is the first unused byte.
   0 when text is not a length. -1 when a suffix needs a drawing unit and $INSUNITS is unitless. */
int ucad_parse_measure(const UcadDrawing *drawing, const char *text, double *out, const char **end, char *error,
                       size_t error_n);
/* Hatch/Fill defaults. The same value does not mark the drawing changed. */
void ucad_hatch_reset(UcadDrawing *drawing);
int ucad_hatch_set_pattern(UcadDrawing *drawing, const char *name);
int ucad_hatch_set_scale(UcadDrawing *drawing, double scale);
int ucad_hatch_set_angle(UcadDrawing *drawing, double degrees);
int ucad_hatch_set_bg(UcadDrawing *drawing, int aci);
int ucad_hatch_set_trans(UcadDrawing *drawing, int value);
int ucad_hatch_set_assoc(UcadDrawing *drawing, int on);
int ucad_hatch_set_island(UcadDrawing *drawing, int on);
int ucad_hatch_set_order(UcadDrawing *drawing, int order);
int ucad_hatch_set_gap(UcadDrawing *drawing, double gap);
int ucad_hatch_row_count(int open_mask);
int ucad_hatch_row_kind(int open_mask, int row);
int ucad_hatch_menu_for(int kind);
int ucad_hatch_choice_count(int menu);
void ucad_hatch_choice_text(int menu, int choice, char *out, size_t out_n);
int ucad_hatch_choice_selected(const UcadDrawing *drawing, int menu);
int ucad_hatch_apply_choice(UcadDrawing *drawing, int menu, int choice);
void ucad_hatch_value_text(const UcadDrawing *drawing, int kind, char *out, size_t out_n);
/* Text defaults for the next text. Setting a default does not mark the drawing.
   Editing highlighted text marks the drawing. */
void ucad_text_reset(UcadDrawing *drawing);
int ucad_text_set_style(UcadDrawing *drawing, int index);
int ucad_text_set_height(UcadDrawing *drawing, double height);
int ucad_text_set_rotation(UcadDrawing *drawing, double degrees);
int ucad_text_set_width(UcadDrawing *drawing, double width);
int ucad_text_set_just(UcadDrawing *drawing, int align_h, int align_v);
int ucad_text_height_fixed(const UcadDrawing *drawing);
double ucad_text_place_height(const UcadDrawing *drawing);
int ucad_text_row_count(int open_mask);
int ucad_text_row_kind(int open_mask, int row);
const char *ucad_text_row_label(int kind);
void ucad_text_value_text(const UcadDrawing *drawing, int kind, char *out, size_t out_n);
int ucad_text_menu_for(int kind);
int ucad_text_choice_count(const UcadDrawing *drawing, int menu);
void ucad_text_choice_text(const UcadDrawing *drawing, int menu, int choice, char *out, size_t out_n);
int ucad_text_choice_selected(const UcadDrawing *drawing, int menu);
int ucad_text_apply_choice(UcadDrawing *drawing, int menu, int choice);
void ucad_text_prompt(const UcadShell *shell, char *out, size_t out_n);
void ucad_text_boxes(float scale, float card_x, UcadUnitsBoxes *out);
void ucad_shell_show_text(UcadShell *shell);
/* Open the Text card when the selection includes text. A full column stays as it is. */
void ucad_text_reveal_selection(UcadShell *shell, const UcadDrawing *drawing);
void ucad_text_click(UcadShell *shell, UcadDrawing *drawing, const UcadPanelHit *hit);
/* 1 when a typed text field or an open dropdown consumed the key or text. */
int ucad_text_input(UcadShell *shell, UcadDrawing *drawing, int key, unsigned text, int is_text);
void ucad_text_scroll(UcadShell *shell, const UcadDrawing *drawing, double dy);
/* Stroke defaults for the next line, point, rectangle, or circle.
   Setting a default does not mark the drawing.
   Editing highlighted stroke objects marks the drawing. */
void ucad_line_reset(UcadDrawing *drawing);
int ucad_line_set_color(UcadDrawing *drawing, int color);
int ucad_line_set_ltype(UcadDrawing *drawing, int ltype);
/* ByLayer, ByBlock, Continuous, a built-in pattern, or a name already on the drawing. */
int ucad_line_set_ltype_name(UcadDrawing *drawing, const char *name);
int ucad_line_set_weight(UcadDrawing *drawing, int hundredths);
int ucad_line_set_ltscale(UcadDrawing *drawing, double scale);
int ucad_line_row_count(int open_mask);
int ucad_line_row_kind(int open_mask, int row);
const char *ucad_line_row_label(int kind);
void ucad_line_value_text(const UcadDrawing *drawing, int kind, char *out, size_t out_n);
int ucad_line_menu_for(int kind);
int ucad_line_choice_count(const UcadDrawing *drawing, int menu);
void ucad_line_choice_text(const UcadDrawing *drawing, int menu, int choice, char *out, size_t out_n);
int ucad_line_choice_selected(const UcadDrawing *drawing, int menu);
int ucad_line_apply_choice(UcadDrawing *drawing, int menu, int choice);
/* 1 when the color row draws a swatch. rgb is 0xRRGGBB. */
int ucad_line_swatch(const UcadDrawing *drawing, unsigned *rgb);
void ucad_line_boxes(float scale, float card_x, UcadUnitsBoxes *out);
void ucad_shell_show_line(UcadShell *shell);
/* Open the Line card when the selection includes a stroke object. A full column stays as it is. */
void ucad_line_reveal_selection(UcadShell *shell, const UcadDrawing *drawing);
void ucad_line_click(UcadShell *shell, UcadDrawing *drawing, const UcadPanelHit *hit);
/* 1 when a typed scale field or an open dropdown consumed the key or text. */
int ucad_line_input(UcadShell *shell, UcadDrawing *drawing, int key, unsigned text, int is_text);
void ucad_line_scroll(UcadShell *shell, const UcadDrawing *drawing, double dy);
/* `lstyle` with no argument opens the card. A name sets the next stroke. */
void ucad_lstyle_command(UcadShell *shell, UcadDrawing *drawing, const char *argument);
/* Dimension defaults for the next dimension. Height, arrow, and extension offset
   do not mark the drawing. $DIMLAYER does, and only when the name changes.
   Editing highlighted dimensions marks the drawing. */
void ucad_dim_reset(UcadDrawing *drawing);
int ucad_dim_set_height(UcadDrawing *drawing, double height);
int ucad_dim_set_arrow(UcadDrawing *drawing, double size);
int ucad_dim_set_exo(UcadDrawing *drawing, double offset);
int ucad_dim_set_layer(UcadDrawing *drawing, const char *name);
int ucad_dim_row_count(int open_mask);
int ucad_dim_row_kind(int open_mask, int row);
const char *ucad_dim_row_label(int kind);
void ucad_dim_value_text(const UcadDrawing *drawing, int kind, char *out, size_t out_n);
int ucad_dim_menu_for(int kind);
int ucad_dim_choice_count(const UcadDrawing *drawing, int menu);
void ucad_dim_choice_text(const UcadDrawing *drawing, int menu, int choice, char *out, size_t out_n);
int ucad_dim_choice_selected(const UcadDrawing *drawing, int menu);
int ucad_dim_apply_choice(UcadDrawing *drawing, int menu, int choice);
void ucad_dim_boxes(float scale, float card_x, UcadUnitsBoxes *out);
void ucad_shell_show_dim(UcadShell *shell);
/* Open the Dimensions card when the selection includes a dimension. A full column stays as it is. */
void ucad_dim_reveal_selection(UcadShell *shell, const UcadDrawing *drawing);
void ucad_dim_click(UcadShell *shell, UcadDrawing *drawing, const UcadPanelHit *hit);
/* 1 when a typed field or an open dropdown consumed the key or text. */
int ucad_dim_input(UcadShell *shell, UcadDrawing *drawing, int key, unsigned text, int is_text);
void ucad_dim_scroll(UcadShell *shell, const UcadDrawing *drawing, double dy);
/* `dstyle` opens the Dimensions card. */
void ucad_dstyle_command(UcadShell *shell, UcadDrawing *drawing);
/* Expand a leading ~ to the home directory. The rest of the path is copied as typed. */
int ucad_path_expand(const char *input, char *out, size_t out_n);
int ucad_file_row_count(int open_mask);
int ucad_file_row_kind(int open_mask, int row);
const char *ucad_file_row_label(int kind);
void ucad_file_value_text(const UcadShell *shell, int kind, char *out, size_t out_n);
int ucad_file_menu_for(int kind);
int ucad_file_choice_count(const UcadShell *shell, int menu);
void ucad_file_choice_text(int menu, int choice, char *out, size_t out_n);
int ucad_file_choice_selected(const UcadShell *shell, int menu);
void ucad_file_apply_choice(UcadShell *shell, int menu, int choice);
void ucad_file_boxes(float scale, float card_x, UcadUnitsBoxes *out);
void ucad_file_browse_rect(const UcadUnitsBoxes *boxes, float row_y, float scale, float *x, float *y, float *w,
                           float *h);
/* focus 0 is the Open field and 1 is Save as. An already-open card keeps the other field. */
void ucad_shell_show_file(UcadShell *shell, const UcadDrawing *drawing, int focus_save);
/* View menu order. A kind of 0 is past the list. */
int ucad_card_menu_count(void);
int ucad_card_menu_kind(int index);
const char *ucad_card_menu_title(int index);
int ucad_shell_card_shown(const UcadShell *shell, int kind);
/* Shows the card, or closes it when it is already in the column. */
void ucad_shell_toggle_card(UcadShell *shell, UcadDrawing *drawing, int kind);
/* View > Status. An id outside the status block is ignored. */
int ucad_status_menu_count(void);
int ucad_status_menu_id(int index);
const char *ucad_status_menu_title(int index);
int ucad_shell_status_shown(const UcadShell *shell, int index);
void ucad_shell_toggle_status(UcadShell *shell, int id);
/* Same questions as the quit command. */
void ucad_shell_quit(UcadShell *shell, UcadDrawing *drawing);
void ucad_file_click(UcadShell *shell, UcadDrawing *drawing, const UcadPanelHit *hit);
/* 1 when the path field or an open dropdown consumed the key or text. */
int ucad_file_input(UcadShell *shell, UcadDrawing *drawing, UcadView *view, UcadTuning *tune, float view_w,
                    float view_h, int key, unsigned text, int is_text);
/* Enter in the path field. 1 when the file was opened or saved. */
int ucad_file_commit(UcadShell *shell, UcadDrawing *drawing, UcadView *view, UcadTuning *tune, float view_w,
                     float view_h);
void ucad_file_scroll(UcadShell *shell, double dy);
void ucad_switch_geom(float box_x, float box_y, float box_w, float box_h, float scale, int on,
                      UcadSwitchGeom *out);
void ucad_snap_resolve(const UcadDrawing *drawing, const UcadShell *shell, double pixels_per_unit,
                       double from_x, double from_y, int have_from, double x, double y, UcadSnap *out);
/* Remember the closest straight segment inside the aperture while parallel is active.
   Leaving the segment does not clear the direction. */
void ucad_osnap_track(UcadShell *shell, const UcadDrawing *drawing, double pixels_per_unit, double from_x,
                      double from_y, int have_from, double x, double y);

/* JSON settings. path NULL is ~/.ucad/global_settings.json (USERPROFILE on Windows).
   apply_drawing writes units, hatch, line, and dimensions and does not mark the drawing.
   1 applied, 0 missing, -1 unreadable. */
int ucad_config_load(UcadShell *shell, UcadDrawing *drawing, const char *path, int apply_drawing);
/* status receives a short result. 1 when the file is written. */
int ucad_config_save_global(const UcadShell *shell, const UcadDrawing *drawing, const char *path,
                            char *status, size_t status_n);
int ucad_config_save_project(const UcadShell *shell, const UcadDrawing *drawing, char *status,
                             size_t status_n);
/* Force the home file onto the window and the drawing. A missing file restores startup defaults.
   1 when startup settings are in effect. */
int ucad_config_load_global(UcadShell *shell, UcadDrawing *drawing, char *status, size_t status_n);
/* Overlay the .uprj beside the drawing. 1 when that file is applied. */
int ucad_config_load_project(UcadShell *shell, UcadDrawing *drawing, char *status, size_t status_n);
/* Drop a loaded project: home settings resume, and the Dimensions card closes.
   1 when a project overlay was active. */
int ucad_config_close_project(UcadShell *shell, UcadDrawing *drawing);

void ucad_shell_submit(UcadShell *shell, UcadView *view, UcadTuning *tune, float scale,
                       UcadDrawing *drawing, float view_w, float view_h);
void ucad_shell_pick(UcadShell *shell, UcadDrawing *drawing, double x, double y, double pad);
void ucad_shell_snap_miss(UcadShell *shell);
void ucad_shell_completion(const UcadShell *shell, const UcadView *view, const UcadTuning *tune,
                           float scale, const UcadDrawing *drawing, char *out, size_t out_n);
int ucad_shell_activity_at(const UcadLayout *layout, float x, float y);
int ucad_tab_rect(const UcadShell *shell, const UcadLayout *layout, int index, float *x, float *y,
                  float *w, float *h);
int ucad_tab_at(const UcadShell *shell, const UcadLayout *layout, float x, float y);
int ucad_tab_close_rect(const UcadShell *shell, const UcadLayout *layout, int index, float *x, float *y,
                        float *w, float *h);
int ucad_tab_close_at(const UcadShell *shell, const UcadLayout *layout, float x, float y);
/* Close that tab the same way `bd <n>` does. */
void ucad_shell_close_tab(UcadShell *shell, UcadDrawing *drawing, int index);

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
       Chrome after them is drawn on top of the window fills.
       Dropdown fills start at the overlay indexes and are drawn after the
       chrome glyphs, so a paper list can cover the rows behind it.
       -1 means there is no dropdown. */
    int chrome_line;
    int chrome_tri;
    int overlay_rect;
    int overlay_line;
    int overlay_tri;
    int overlay_glyph;
} UcadFrame;

/* White picture of the dimension that a placement point would create. The user's drawing is left as it is. */
void ucad_dim_preview(UcadFrame *frame, const UcadView *view, UcadViewport viewport, const UcadDrawing *drawing,
                      double x1, double y1, double x2, double y2, double qx, double qy, int lock, double rotated,
                      const char *text_override);
void ucad_dim_radius_preview(UcadFrame *frame, const UcadView *view, UcadViewport viewport,
                             const UcadDrawing *drawing, double cx, double cy, double radius, double qx, double qy,
                             const char *text_override);
void ucad_dim_diameter_preview(UcadFrame *frame, const UcadView *view, UcadViewport viewport,
                               const UcadDrawing *drawing, double cx, double cy, double radius, double qx, double qy,
                               const char *text_override);
/* fixed 1 keeps the counterclockwise wedge from leg 1 to leg 2. The pick only sets the radius. */
void ucad_dim_angular_preview(UcadFrame *frame, const UcadView *view, UcadViewport viewport,
                              const UcadDrawing *drawing, double vx, double vy, double x1, double y1, double x2,
                              double y2, double qx, double qy, int fixed, const char *text_override);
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
