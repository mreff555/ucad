#include "ucad.h"

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const double k_pi = 3.141592653589793;

enum {
    DXF_MAX_ENTITIES = 2000000,
    DXF_MAX_VERTS = 8000000,
    DXF_MAX_LAYERS = 100000,
    DXF_MAX_BLOCKS = 100000,
    DXF_MAX_STRINGS = 32000000,
    DXF_MAX_SCALARS = 8000000,
    DXF_MAX_PATTERNS = 1000000,
    DXF_MAX_LTYPES = 100000,
    DXF_MAX_STYLES = 100000,
    DXF_MAX_MSTYLES = 100000,
    DXF_MAX_MELEMS = 100000,
    DXF_INSERT_DEPTH = 8,
    DXF_ARRAY_CAP = 32
};

enum {
    READ_LINE = 1,
    READ_POINT,
    READ_CIRCLE,
    READ_ARC,
    READ_ELLIPSE,
    READ_LWPOLY,
    READ_POLY,
    READ_TEXT,
    READ_MTEXT,
    READ_INSERT,
    READ_ATTRIB,
    READ_XLINE,
    READ_RAY
};

typedef struct DxfIn {
    FILE *fp;
    int code;
    char value[8192];
    int pushed;
    int oom;
    int saw_section;
    int binary;
    int wide;
    char error[160];
    char clayer[256];
} DxfIn;

typedef struct Scratch {
    int paper;
    int layer;
    int color;
    int truecolor;
    int flags;
    int have_sx;
    int have_sy;
    int have_cols;
    int have_rows;
    int have_11;
    int have_21;
    int align_h;
    int align_v;
    int mtext_att;
    int have_mtext_w;
    double mtext_w;
    int vert_open;
    int vflags;
    double x, y, x2, y2;
    double z, z2;
    double nx, ny, nz;
    double ax, ay;
    double u0, u1, u2, u3, u4;
    double sx, sy, rot;
    int extra0, extra1;
    double vx, vy, vz, vbulge;
    double vsw, vew;
    double const_width;
    int have_vsw;
    int have_vew;
    int vert0;
    char text[8192];
    int text_len;
    char ltype_name[256];
    char style_name[256];
    int have_ltype;
    int have_style;
    int have_ltscale;
    int have_weight;
    int weight;
    double ltscale;
    /* UCAD xdata on a LINE: the label, then along, side, and height. */
    int xdata;
    int xdata_n;
    int have_label;
    char label[256];
} Scratch;

typedef struct Xform {
    double m00, m01, m10, m11, tx, ty;
} Xform;

typedef struct Walk {
    const UcadDrawing *drawing;
    Xform xf;
    int in_layer;
    int in_color;
    int in_true;
    int in_ltype;
    int in_weight;
    const double *dash;
    int ndash;
    double dash_scale;
    int dash_i;
    double dash_into;
    float weight_px;
    int depth;
    int collect;
    int have;
    double min_x, min_y, max_x, max_y;
    UcadFrame *frame;
    const UcadView *view;
    UcadViewport viewport;
    struct SnapIn *snap;
    int masking;
} Walk;

static int same_text(const char *a, const char *b)
{
    if (!a || !b) {
        return 0;
    }
    while (*a && *b) {
        unsigned char ca = (unsigned char)*a++;
        unsigned char cb = (unsigned char)*b++;
        if (tolower(ca) != tolower(cb)) {
            return 0;
        }
    }
    return *a == 0 && *b == 0;
}

static void copy_str(char *dst, size_t dst_n, const char *src)
{
    size_t i = 0;
    if (!src) {
        src = "";
    }
    if (dst_n == 0) {
        return;
    }
    while (src[i] && i + 1 < dst_n) {
        dst[i] = src[i];
        i++;
    }
    dst[i] = 0;
}

static double num(const char *text)
{
    double value = strtod(text ? text : "", NULL);
    if (!isfinite(value)) {
        return 0.0;
    }
    return value;
}

static int grow_to(void **ptr, int *cap, int need, int limit, size_t elem)
{
    if (need <= *cap) {
        return 1;
    }
    if (need > limit || elem == 0) {
        return 0;
    }
    int next = *cap > 0 ? *cap : 16;
    while (next < need) {
        if (next > limit / 2) {
            next = limit;
            break;
        }
        next *= 2;
    }
    if (next < need || next > limit) {
        return 0;
    }
    void *memory = realloc(*ptr, (size_t)next * elem);
    if (!memory) {
        return 0;
    }
    *ptr = memory;
    *cap = next;
    return 1;
}

void ucad_aci_rgb(int aci, int *r, int *g, int *b)
{
    int red = 255;
    int green = 255;
    int blue = 255;
    if (aci >= 1 && aci <= 9) {
        static const int basic[9][3] = {
            {255, 0, 0},   {255, 255, 0}, {0, 255, 0}, {0, 255, 255}, {0, 0, 255},
            {255, 0, 255}, {255, 255, 255}, {128, 128, 128}, {192, 192, 192},
        };
        red = basic[aci - 1][0];
        green = basic[aci - 1][1];
        blue = basic[aci - 1][2];
    } else if (aci >= 10 && aci <= 249) {
        static const int rise[4] = {0, 63, 127, 191};
        static const int fall[4] = {255, 191, 127, 63};
        static const int values[5] = {255, 165, 127, 76, 38};
        int index = aci - 10;
        int hue = index / 10;
        int shade = index % 10;
        int step = hue % 4;
        int rising = rise[step];
        int falling = fall[step];
        int base_r = 0;
        int base_g = 0;
        int base_b = 0;
        switch (hue / 4) {
        case 0:
            base_r = 255;
            base_g = rising;
            break;
        case 1:
            base_r = falling;
            base_g = 255;
            break;
        case 2:
            base_g = 255;
            base_b = rising;
            break;
        case 3:
            base_g = falling;
            base_b = 255;
            break;
        case 4:
            base_r = rising;
            base_b = 255;
            break;
        default:
            base_r = 255;
            base_b = falling;
            break;
        }
        int value = values[shade / 2];
        red = (base_r * value + 127) / 255;
        green = (base_g * value + 127) / 255;
        blue = (base_b * value + 127) / 255;
        if (shade % 2 == 1) {
            int peak = red;
            if (green > peak) {
                peak = green;
            }
            if (blue > peak) {
                peak = blue;
            }
            red = red + (peak - red) / 2;
            green = green + (peak - green) / 2;
            blue = blue + (peak - blue) / 2;
        }
    } else if (aci >= 250 && aci <= 255) {
        static const int gray[6] = {0x33, 0x5B, 0x84, 0xAD, 0xD6, 0xFF};
        red = green = blue = gray[aci - 250];
    }
    if (r) {
        *r = red;
    }
    if (g) {
        *g = green;
    }
    if (b) {
        *b = blue;
    }
}

static UcadColor rgb_color(int red, int green, int blue)
{
    UcadColor color;
    color.r = ucad_srgb_to_linear(red / 255.0f);
    color.g = ucad_srgb_to_linear(green / 255.0f);
    color.b = ucad_srgb_to_linear(blue / 255.0f);
    color.a = 1.0f;
    return color;
}

void ucad_drawing_init(UcadDrawing *drawing)
{
    if (!drawing) {
        return;
    }
    memset(drawing, 0, sizeof *drawing);
    if (!grow_to((void **)&drawing->layers, &drawing->layer_cap, 1, DXF_MAX_LAYERS, sizeof(UcadLayer))) {
        return;
    }
    memset(&drawing->layers[0], 0, sizeof drawing->layers[0]);
    drawing->layers[0].name[0] = '0';
    drawing->layers[0].color = 7;
    drawing->layers[0].ltype = -1;
    drawing->layers[0].lineweight = -3;
    drawing->layer_count = 1;
    drawing->ltscale = 1.0;
    drawing->dimtxt = 0.18;
    drawing->dimscale = 1.0;
    drawing->lunits = 2;
    drawing->luprec = 4;
    ucad_hatch_reset(drawing);
    ucad_text_reset(drawing);
    ucad_line_reset(drawing);
    ucad_dim_reset(drawing);
}

static int units_set_int(UcadDrawing *drawing, int *field, int value, int lo, int hi)
{
    if (!drawing || !field || value < lo || value > hi) {
        return 0;
    }
    if (*field == value) {
        return 1;
    }
    *field = value;
    drawing->modified = 1;
    return 1;
}

static double units_degrees(double radians)
{
    double deg = radians * (180.0 / k_pi);
    deg = fmod(deg, 360.0);
    if (deg < 0.0) {
        deg += 360.0;
    }
    if (!(deg < 360.0)) {
        deg = 0.0;
    }
    return deg;
}

static int units_base_index(double radians)
{
    double deg = units_degrees(radians);
    static const double marks[] = {0.0, 90.0, 180.0, 270.0};
    for (int i = 0; i < 4; i++) {
        double delta = fabs(deg - marks[i]);
        if (delta < 1e-3 || fabs(delta - 360.0) < 1e-3) {
            return i;
        }
    }
    return 4;
}

int ucad_units_set_lunits(UcadDrawing *drawing, int value)
{
    return units_set_int(drawing, drawing ? &drawing->lunits : NULL, value, 1, 5);
}

int ucad_units_set_luprec(UcadDrawing *drawing, int value)
{
    return units_set_int(drawing, drawing ? &drawing->luprec : NULL, value, 0, 8);
}

int ucad_units_set_aunits(UcadDrawing *drawing, int value)
{
    return units_set_int(drawing, drawing ? &drawing->aunits : NULL, value, 0, 4);
}

int ucad_units_set_auprec(UcadDrawing *drawing, int value)
{
    return units_set_int(drawing, drawing ? &drawing->auprec : NULL, value, 0, 8);
}

int ucad_units_set_insunits(UcadDrawing *drawing, int value)
{
    return units_set_int(drawing, drawing ? &drawing->insunits : NULL, value, 0, 21);
}

int ucad_units_set_lighting(UcadDrawing *drawing, int value)
{
    return units_set_int(drawing, drawing ? &drawing->lightingunits : NULL, value, 0, 2);
}

int ucad_units_set_angdir(UcadDrawing *drawing, int clockwise)
{
    return units_set_int(drawing, drawing ? &drawing->angdir : NULL, clockwise ? 1 : 0, 0, 1);
}

int ucad_units_set_angle_deg(UcadDrawing *drawing, double degrees)
{
    if (!drawing || !isfinite(degrees) || degrees < 0.0 || degrees > 359.9) {
        return 0;
    }
    double current = units_degrees(drawing->angbase);
    if (fabs(current - degrees) < 1e-4 || fabs(current - degrees - 360.0) < 1e-4) {
        return 1;
    }
    drawing->angbase = degrees * (k_pi / 180.0);
    drawing->modified = 1;
    return 1;
}

int ucad_units_set_angbase_deg(UcadDrawing *drawing, double degrees)
{
    if (!drawing || !isfinite(degrees)) {
        return 0;
    }
    degrees = fmod(degrees, 360.0);
    if (degrees < 0.0) {
        degrees += 360.0;
    }
    if (!(degrees < 359.95)) {
        degrees = 0.0;
    } else if (degrees > 359.9) {
        degrees = 359.9;
    }
    return ucad_units_set_angle_deg(drawing, degrees);
}

void ucad_units_angle_text(double angbase, char *out, size_t out_n)
{
    if (!out || out_n == 0) {
        return;
    }
    double deg = units_degrees(angbase);
    if (deg > 359.9) {
        deg = 0.0;
    }
    snprintf(out, out_n, "%.1f", deg);
}

static void units_copy(char *out, size_t out_n, const char *text)
{
    if (!out || out_n == 0) {
        return;
    }
    snprintf(out, out_n, "%s", text ? text : "");
}

static void units_places(char *out, size_t out_n, const char *head, int places, const char *tail)
{
    char body[64];
    int len = snprintf(body, sizeof body, "%s0", head ? head : "");
    if (places > 0 && len > 0 && (size_t)len + (size_t)places + 1 < sizeof body) {
        body[len++] = '.';
        for (int i = 0; i < places; i++) {
            body[len++] = '0';
        }
        body[len] = 0;
    }
    snprintf(out, out_n, "%s%s", body, tail ? tail : "");
}

static void units_dms(char *out, size_t out_n, int places)
{
    if (places <= 0) {
        units_copy(out, out_n, "0d");
    } else if (places == 1) {
        units_copy(out, out_n, "0d00'");
    } else if (places == 2) {
        units_copy(out, out_n, "0d00'00\"");
    } else {
        char frac[32];
        frac[0] = '.';
        int n = places - 2;
        if (n > 16) {
            n = 16;
        }
        for (int i = 0; i < n; i++) {
            frac[i + 1] = '0';
        }
        frac[n + 1] = 0;
        snprintf(out, out_n, "0d00'00%s\"", frac);
    }
}

static const int k_ltype_order[] = {4, 2, 3, 5, 1};
static const char *k_ltype_name[] = {"Architectural", "Decimal", "Engineering", "Fractional", "Scientific"};
static const char *k_angle_name[] = {"Decimal Degrees", "Deg/Min/Sec", "Grads", "Radians", "Surveyor's Units"};
static const char *k_base_name[] = {"East", "North", "West", "South", "Custom"};
static const char *k_light_name[] = {"Generic", "Foot-Candles", "Lux"};
static const int k_ins_order[] = {0, 1, 2, 21, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20};
_Static_assert(sizeof k_ins_order / sizeof k_ins_order[0] == 22, "insertion scale order");
static const char *k_ins_name[] = {
    "Unitless",        "Inches",     "Feet",         "Miles",        "Millimeters", "Centimeters",
    "Meters",          "Kilometers", "Microinches",  "Mils",         "Yards",       "Angstroms",
    "Nanometers",      "Microns",    "Decimeters",   "Decameters",   "Hectometers", "Gigameters",
    "Astronomical Units", "Light Years", "Parsecs",  "US Survey Feet"};
_Static_assert(sizeof k_ins_name / sizeof k_ins_name[0] == 22, "insertion scale names");

static const char *units_ltype_name(int lunits)
{
    switch (lunits) {
    case 1:
        return "Scientific";
    case 3:
        return "Engineering";
    case 4:
        return "Architectural";
    case 5:
        return "Fractional";
    default:
        return "Decimal";
    }
}

static void units_linear_prec(int lunits, int places, char *out, size_t out_n)
{
    if (places < 0) {
        places = 0;
    }
    if (places > 8) {
        places = 8;
    }
    if (lunits == 4) {
        if (places <= 0) {
            units_copy(out, out_n, "0'-0\"");
        } else {
            snprintf(out, out_n, "0'-0 1/%d\"", 1 << places);
        }
        return;
    }
    if (lunits == 5) {
        if (places <= 0) {
            units_copy(out, out_n, "0");
        } else {
            snprintf(out, out_n, "0 1/%d", 1 << places);
        }
        return;
    }
    if (lunits == 3) {
        if (places <= 0) {
            units_copy(out, out_n, "0'-0\"");
        } else {
            units_places(out, out_n, "0'-0", places, "\"");
        }
        return;
    }
    if (lunits == 1) {
        units_places(out, out_n, "", places, "E+01");
        return;
    }
    units_places(out, out_n, "", places, "");
}

static void units_angle_prec(int aunits, int places, char *out, size_t out_n)
{
    if (places < 0) {
        places = 0;
    }
    if (places > 8) {
        places = 8;
    }
    if (aunits == 1) {
        units_dms(out, out_n, places);
        return;
    }
    if (aunits == 4) {
        char dms[48];
        units_dms(dms, sizeof dms, places);
        snprintf(out, out_n, "N %s E", dms);
        return;
    }
    if (aunits == 2) {
        units_places(out, out_n, "", places, "g");
        return;
    }
    if (aunits == 3) {
        units_places(out, out_n, "", places, "r");
        return;
    }
    units_places(out, out_n, "", places, "");
}

int ucad_units_choice_count(int menu)
{
    if (menu == UCAD_UNITS_MENU_LTYPE || menu == UCAD_UNITS_MENU_ATYPE || menu == UCAD_UNITS_MENU_BASE) {
        return 5;
    }
    if (menu == UCAD_UNITS_MENU_LPREC || menu == UCAD_UNITS_MENU_APREC) {
        return 9;
    }
    if (menu == UCAD_UNITS_MENU_INS) {
        return 22;
    }
    if (menu == UCAD_UNITS_MENU_LIGHT) {
        return 3;
    }
    return 0;
}

void ucad_units_choice_text(int menu, int type, int choice, char *out, size_t out_n)
{
    if (!out || out_n == 0) {
        return;
    }
    out[0] = 0;
    if (menu == UCAD_UNITS_MENU_LTYPE && choice >= 0 && choice < 5) {
        units_copy(out, out_n, k_ltype_name[choice]);
        return;
    }
    if (menu == UCAD_UNITS_MENU_LPREC && choice >= 0 && choice <= 8) {
        units_linear_prec(type >= 1 && type <= 5 ? type : 2, choice, out, out_n);
        return;
    }
    if (menu == UCAD_UNITS_MENU_ATYPE && choice >= 0 && choice < 5) {
        units_copy(out, out_n, k_angle_name[choice]);
        return;
    }
    if (menu == UCAD_UNITS_MENU_APREC && choice >= 0 && choice <= 8) {
        units_angle_prec(type >= 0 && type <= 4 ? type : 0, choice, out, out_n);
        return;
    }
    if (menu == UCAD_UNITS_MENU_INS && choice >= 0 && choice < 22) {
        int code = k_ins_order[choice];
        units_copy(out, out_n, k_ins_name[code]);
        return;
    }
    if (menu == UCAD_UNITS_MENU_BASE && choice >= 0 && choice < 5) {
        units_copy(out, out_n, k_base_name[choice]);
        return;
    }
    if (menu == UCAD_UNITS_MENU_LIGHT && choice >= 0 && choice < 3) {
        units_copy(out, out_n, k_light_name[choice]);
    }
}

int ucad_units_choice_selected(const UcadDrawing *drawing, int menu)
{
    int lunits = drawing ? drawing->lunits : 2;
    int luprec = drawing ? drawing->luprec : 4;
    int aunits = drawing ? drawing->aunits : 0;
    int auprec = drawing ? drawing->auprec : 0;
    int insunits = drawing ? drawing->insunits : 0;
    int light = drawing ? drawing->lightingunits : 0;
    if (menu == UCAD_UNITS_MENU_LTYPE) {
        for (int i = 0; i < 5; i++) {
            if (k_ltype_order[i] == lunits) {
                return i;
            }
        }
        return 1;
    }
    if (menu == UCAD_UNITS_MENU_LPREC) {
        return luprec >= 0 && luprec <= 8 ? luprec : 4;
    }
    if (menu == UCAD_UNITS_MENU_ATYPE) {
        return aunits >= 0 && aunits <= 4 ? aunits : 0;
    }
    if (menu == UCAD_UNITS_MENU_APREC) {
        return auprec >= 0 && auprec <= 8 ? auprec : 0;
    }
    if (menu == UCAD_UNITS_MENU_INS) {
        for (int i = 0; i < 22; i++) {
            if (k_ins_order[i] == insunits) {
                return i;
            }
        }
        return 0;
    }
    if (menu == UCAD_UNITS_MENU_BASE) {
        return units_base_index(drawing ? drawing->angbase : 0.0);
    }
    if (menu == UCAD_UNITS_MENU_LIGHT) {
        return light >= 0 && light <= 2 ? light : 0;
    }
    return 0;
}

int ucad_units_apply_choice(UcadDrawing *drawing, int menu, int choice)
{
    if (!drawing) {
        return 0;
    }
    if (menu == UCAD_UNITS_MENU_LTYPE) {
        if (choice < 0 || choice >= 5) {
            return 0;
        }
        return ucad_units_set_lunits(drawing, k_ltype_order[choice]);
    }
    if (menu == UCAD_UNITS_MENU_LPREC) {
        return ucad_units_set_luprec(drawing, choice);
    }
    if (menu == UCAD_UNITS_MENU_ATYPE) {
        return ucad_units_set_aunits(drawing, choice);
    }
    if (menu == UCAD_UNITS_MENU_APREC) {
        return ucad_units_set_auprec(drawing, choice);
    }
    if (menu == UCAD_UNITS_MENU_INS) {
        if (choice < 0 || choice >= 22) {
            return 0;
        }
        return ucad_units_set_insunits(drawing, k_ins_order[choice]);
    }
    if (menu == UCAD_UNITS_MENU_BASE) {
        static const double degrees[] = {0.0, 90.0, 180.0, 270.0};
        if (choice < 0 || choice > 4) {
            return 0;
        }
        if (choice == 4) {
            return 1;
        }
        return ucad_units_set_angle_deg(drawing, degrees[choice]);
    }
    if (menu == UCAD_UNITS_MENU_LIGHT) {
        return ucad_units_set_lighting(drawing, choice);
    }
    return 0;
}

void ucad_units_value_text(const UcadDrawing *drawing, int kind, char *out, size_t out_n)
{
    if (!out || out_n == 0) {
        return;
    }
    out[0] = 0;
    int lunits = drawing && drawing->lunits >= 1 && drawing->lunits <= 5 ? drawing->lunits : 2;
    int luprec = drawing && drawing->luprec >= 0 && drawing->luprec <= 8 ? drawing->luprec : 4;
    int aunits = drawing && drawing->aunits >= 0 && drawing->aunits <= 4 ? drawing->aunits : 0;
    int auprec = drawing && drawing->auprec >= 0 && drawing->auprec <= 8 ? drawing->auprec : 0;
    int insunits = drawing ? drawing->insunits : 0;
    int light = drawing ? drawing->lightingunits : 0;
    if (kind == UCAD_UNITS_LTYPE) {
        units_copy(out, out_n, units_ltype_name(lunits));
    } else if (kind == UCAD_UNITS_LPREC) {
        units_linear_prec(lunits, luprec, out, out_n);
    } else if (kind == UCAD_UNITS_ATYPE) {
        units_copy(out, out_n, k_angle_name[aunits]);
    } else if (kind == UCAD_UNITS_APREC) {
        units_angle_prec(aunits, auprec, out, out_n);
    } else if (kind == UCAD_UNITS_INSUNITS) {
        if (insunits >= 0 && insunits <= 21) {
            units_copy(out, out_n, k_ins_name[insunits]);
        } else {
            snprintf(out, out_n, "%d", insunits);
        }
    } else if (kind == UCAD_UNITS_BASE) {
        units_copy(out, out_n, k_base_name[units_base_index(drawing ? drawing->angbase : 0.0)]);
    } else if (kind == UCAD_UNITS_CUSTOM) {
        ucad_units_angle_text(drawing ? drawing->angbase : 0.0, out, out_n);
    } else if (kind == UCAD_UNITS_LIGHTING) {
        if (light < 0 || light > 2) {
            light = 0;
        }
        units_copy(out, out_n, k_light_name[light]);
    }
}

void ucad_drawing_free(UcadDrawing *drawing)
{
    if (!drawing) {
        return;
    }
    free(drawing->layers);
    free(drawing->blocks);
    free(drawing->entities);
    free(drawing->verts);
    free(drawing->strings);
    free(drawing->scalars);
    free(drawing->patterns);
    free(drawing->ltypes);
    free(drawing->styles);
    free(drawing->melems);
    free(drawing->mstyles);
    memset(drawing, 0, sizeof *drawing);
}

int ucad_drawing_model_count(const UcadDrawing *drawing)
{
    if (!drawing) {
        return 0;
    }
    int count = 0;
    for (int i = 0; i < drawing->ent_count; i++) {
        if (drawing->entities[i].kind != UCAD_ENT_NONE && !drawing->entities[i].block_owned) {
            count++;
        }
    }
    return count;
}

void ucad_drawing_status(const UcadDrawing *drawing, char *out, size_t out_n)
{
    if (!out || out_n == 0) {
        return;
    }
    if (!drawing) {
        snprintf(out, out_n, "No drawing");
        return;
    }
    int count = ucad_drawing_model_count(drawing);
    const char *name = drawing->name[0] ? drawing->name : "drawing";
    if (drawing->skipped > 0) {
        snprintf(out, out_n, "Opened %s (%d entities, %d skipped)", name, count, drawing->skipped);
    } else {
        snprintf(out, out_n, "Opened %s (%d entities)", name, count);
    }
}

static void entity_clear(UcadEntity *entity)
{
    memset(entity, 0, sizeof *entity);
    entity->color = 256;
    entity->truecolor = -1;
    entity->block = -1;
    entity->text0 = -1;
    entity->nz = 1.0;
    entity->ltype = -1;
    entity->weight = -1;
    entity->ltscale = 1.0;
    entity->style = -1;
}

static UcadEntity *new_model_entity(UcadDrawing *drawing)
{
    if (!drawing) {
        return NULL;
    }
    if (!grow_to((void **)&drawing->entities, &drawing->ent_cap, drawing->ent_count + 1, DXF_MAX_ENTITIES,
                 sizeof(UcadEntity))) {
        return NULL;
    }
    UcadEntity *entity = &drawing->entities[drawing->ent_count++];
    entity_clear(entity);
    entity->layer = 0;
    if (drawing->current_layer >= 0 && drawing->current_layer < drawing->layer_count) {
        entity->layer = drawing->current_layer;
    }
    entity->source = 1;
    return entity;
}

/* The next line, point, rectangle, or circle copies the Line card.
   Derived geometry keeps the source look after new_model_entity. */
static void stamp_line_style(const UcadDrawing *drawing, UcadEntity *entity)
{
    int color = 256;
    int ltype = -1;
    int weight = -1;
    double scale = 1.0;
    if (drawing) {
        if (drawing->line_color == 0 || drawing->line_color == 256 ||
            (drawing->line_color >= 1 && drawing->line_color <= 255)) {
            color = drawing->line_color;
        }
        ltype = drawing->line_ltype;
        weight = drawing->line_weight;
        if (isfinite(drawing->line_ltscale) && drawing->line_ltscale > 0.0) {
            scale = drawing->line_ltscale;
        }
    }
    entity->color = color;
    entity->truecolor = -1;
    entity->ltype = ltype;
    entity->weight = weight;
    entity->ltscale = scale;
}

static int push_vert(UcadDrawing *drawing, double x, double y)
{
    if (!grow_to((void **)&drawing->verts, &drawing->vert_cap, drawing->vert_count + 1, DXF_MAX_VERTS,
                 sizeof(UcadVertex))) {
        return 0;
    }
    UcadVertex *vert = &drawing->verts[drawing->vert_count++];
    vert->x = x;
    vert->y = y;
    vert->z = 0.0;
    vert->bulge = 0.0;
    vert->sw = 0.0;
    vert->ew = 0.0;
    vert->flags = 0;
    return 1;
}

int ucad_drawing_add_line(UcadDrawing *drawing, double x0, double y0, double x1, double y1)
{
    UcadEntity *entity = new_model_entity(drawing);
    if (!entity) {
        return 0;
    }
    entity->kind = UCAD_ENT_LINE;
    entity->x = x0;
    entity->y = y0;
    entity->x2 = x1;
    entity->y2 = y1;
    stamp_line_style(drawing, entity);
    drawing->modified = 1;
    return 1;
}

int ucad_drawing_add_point(UcadDrawing *drawing, double x, double y)
{
    UcadEntity *entity = new_model_entity(drawing);
    if (!entity) {
        return 0;
    }
    entity->kind = UCAD_ENT_POINT;
    entity->x = x;
    entity->y = y;
    stamp_line_style(drawing, entity);
    drawing->modified = 1;
    return 1;
}

int ucad_drawing_add_rect(UcadDrawing *drawing, double x0, double y0, double x1, double y1)
{
    if (!drawing) {
        return 0;
    }
    int base = drawing->vert_count;
    if (!push_vert(drawing, x0, y0) || !push_vert(drawing, x1, y0) || !push_vert(drawing, x1, y1) ||
        !push_vert(drawing, x0, y1)) {
        drawing->vert_count = base;
        return 0;
    }
    UcadEntity *entity = new_model_entity(drawing);
    if (!entity) {
        drawing->vert_count = base;
        return 0;
    }
    entity->kind = UCAD_ENT_POLY;
    entity->flags = UCAD_POLY_CLOSED;
    entity->vert0 = base;
    entity->nvert = 4;
    stamp_line_style(drawing, entity);
    drawing->modified = 1;
    return 1;
}

static int intern_text(UcadDrawing *drawing, const char *text);

int ucad_drawing_add_text(UcadDrawing *drawing, double x, double y, double x2, double y2, double height,
                          double rotation, int align_h, int align_v, int style, int mtext, double width,
                          const char *string)
{
    if (!drawing || !(height > 0.0) || !isfinite(height) || !isfinite(x) || !isfinite(y) || !isfinite(x2) ||
        !isfinite(y2) || !isfinite(rotation)) {
        return 0;
    }
    if (mtext && (!isfinite(width) || width < 0.0)) {
        width = 0.0;
    }
    UcadEntity *entity = new_model_entity(drawing);
    if (!entity) {
        return 0;
    }
    int at = intern_text(drawing, string ? string : "");
    if (at < 0) {
        drawing->ent_count--;
        return 0;
    }
    entity->kind = UCAD_ENT_TEXT;
    entity->x = x;
    entity->y = y;
    entity->x2 = x2;
    entity->y2 = y2;
    entity->u0 = height;
    entity->u1 = rotation;
    entity->u2 = mtext ? width : 0.0;
    entity->align_h = align_h;
    entity->align_v = align_v;
    entity->style = style;
    entity->text0 = at;
    entity->flags = mtext ? UCAD_TEXT_MTEXT : 0;
    drawing->modified = 1;
    return 1;
}

int ucad_drawing_add_circle(UcadDrawing *drawing, double x, double y, double radius)
{
    if (!drawing || !(radius > 0.0) || !isfinite(x) || !isfinite(y) || !isfinite(radius)) {
        return 0;
    }
    UcadEntity *entity = new_model_entity(drawing);
    if (!entity) {
        return 0;
    }
    entity->kind = UCAD_ENT_CIRCLE;
    entity->x = x;
    entity->y = y;
    entity->u0 = radius;
    stamp_line_style(drawing, entity);
    drawing->modified = 1;
    return 1;
}

int ucad_drawing_add_arc(UcadDrawing *drawing, double x, double y, double radius, double start_deg, double end_deg)
{
    if (!drawing || !(radius > 0.0) || !isfinite(x) || !isfinite(y) || !isfinite(radius) || !isfinite(start_deg) ||
        !isfinite(end_deg)) {
        return 0;
    }
    start_deg = fmod(start_deg, 360.0);
    if (start_deg < 0.0) {
        start_deg += 360.0;
    }
    end_deg = fmod(end_deg, 360.0);
    if (end_deg < 0.0) {
        end_deg += 360.0;
    }
    if (fabs(start_deg - end_deg) < 1.0e-6) {
        return 0;
    }
    UcadEntity *entity = new_model_entity(drawing);
    if (!entity) {
        return 0;
    }
    entity->kind = UCAD_ENT_ARC;
    entity->x = x;
    entity->y = y;
    entity->u0 = radius;
    entity->u1 = start_deg;
    entity->u2 = end_deg;
    stamp_line_style(drawing, entity);
    drawing->modified = 1;
    return 1;
}

int ucad_circle_through(double x0, double y0, double x1, double y1, double x2, double y2, double *cx,
                        double *cy, double *radius)
{
    double d = 2.0 * (x0 * (y1 - y2) + x1 * (y2 - y0) + x2 * (y0 - y1));
    if (!isfinite(d) || fabs(d) < 1.0e-12) {
        return 0;
    }
    double a2 = x0 * x0 + y0 * y0;
    double b2 = x1 * x1 + y1 * y1;
    double c2 = x2 * x2 + y2 * y2;
    double ux = (a2 * (y1 - y2) + b2 * (y2 - y0) + c2 * (y0 - y1)) / d;
    double uy = (a2 * (x2 - x1) + b2 * (x0 - x2) + c2 * (x1 - x0)) / d;
    double rr = hypot(ux - x0, uy - y0);
    if (!isfinite(ux) || !isfinite(uy) || !(rr > 1.0e-12)) {
        return 0;
    }
    if (cx) {
        *cx = ux;
    }
    if (cy) {
        *cy = uy;
    }
    if (radius) {
        *radius = rr;
    }
    return 1;
}

static void map_ocs(const UcadEntity *entity, double x, double y, double z, double *ox, double *oy);
static int poly_kept(const UcadEntity *entity, const UcadVertex *vert);
static int bulge_info(double x0, double y0, double x1, double y1, double bulge, double *cx, double *cy,
                      double *radius, double *a0, double *a1);
static int layer_hidden(const UcadDrawing *drawing, int layer);
static int poly_span_ok(const UcadDrawing *drawing, const UcadEntity *entity);

enum { TAN_SEG = 1, TAN_XLINE = 2, TAN_RAY = 3, TAN_CIRCLE = 4, TAN_ARC = 5 };

typedef struct TanTarget {
    int kind;
    int id;
    int seg;
    double x0, y0, x1, y1;
    double cx, cy, r;
    double a0, a1;
    double px, py;
} TanTarget;

static int sweep_contains(double ang, double a0, double a1)
{
    double sweep = a1 - a0;
    double rel = ang - a0;
    const double turn = k_pi * 2.0;
    if (sweep >= 0.0) {
        while (rel < -1.0e-9) {
            rel += turn;
        }
        while (rel >= turn) {
            rel -= turn;
        }
        return rel <= sweep + 1.0e-6;
    }
    while (rel > 1.0e-9) {
        rel -= turn;
    }
    while (rel <= -turn) {
        rel += turn;
    }
    return rel >= sweep - 1.0e-6;
}

static void world_xy(const UcadEntity *entity, double x, double y, double z, double *ox, double *oy)
{
    map_ocs(entity, x, y, z, ox, oy);
}

static void world_arc_sweep(const UcadEntity *entity, double cx, double cy, double a0, double a1, double *wa0,
                            double *wa1)
{
    double sweep = a1 - a0;
    double step = a0 + sweep * 0.01;
    if (fabs(sweep) < 1.0e-8) {
        step = a0;
    }
    double sx = 0.0;
    double sy = 0.0;
    double mx = 0.0;
    double my = 0.0;
    world_xy(entity, cx + cos(a0), cy + sin(a0), entity->z, &sx, &sy);
    world_xy(entity, cx + cos(step), cy + sin(step), entity->z, &mx, &my);
    double wcx = 0.0;
    double wcy = 0.0;
    world_xy(entity, cx, cy, entity->z, &wcx, &wcy);
    *wa0 = atan2(sy - wcy, sx - wcx);
    double rel = atan2(my - wcy, mx - wcx) - *wa0;
    while (rel > k_pi) {
        rel -= k_pi * 2.0;
    }
    while (rel < -k_pi) {
        rel += k_pi * 2.0;
    }
    double sign = rel >= 0.0 ? 1.0 : -1.0;
    *wa1 = *wa0 + sign * fabs(sweep);
}

static double seg_dist2(double px, double py, double x0, double y0, double x1, double y1, int domain, double *qx,
                        double *qy)
{
    double dx = x1 - x0;
    double dy = y1 - y0;
    double len2 = dx * dx + dy * dy;
    double t = 0.0;
    if (len2 > 0.0) {
        t = ((px - x0) * dx + (py - y0) * dy) / len2;
        if (domain == TAN_SEG) {
            if (t < 0.0) {
                t = 0.0;
            }
            if (t > 1.0) {
                t = 1.0;
            }
        } else if (domain == TAN_RAY && t < 0.0) {
            t = 0.0;
        }
    }
    *qx = x0 + t * dx;
    *qy = y0 + t * dy;
    double ex = px - *qx;
    double ey = py - *qy;
    return ex * ex + ey * ey;
}

static void consider_target(TanTarget *best, double *best_d, const TanTarget *cand, double dist2, double limit2)
{
    if (!isfinite(dist2) || dist2 > limit2) {
        return;
    }
    if (*best_d >= 0.0 && dist2 > *best_d) {
        return;
    }
    *best = *cand;
    *best_d = dist2;
}

static int nearer_target(const UcadDrawing *drawing, double x, double y, double pad, TanTarget *out)
{
    if (!drawing || !isfinite(x) || !isfinite(y)) {
        return 0;
    }
    if (!isfinite(pad) || pad < 1.0e-8) {
        pad = 1.0e-8;
    }
    double limit2 = pad * pad;
    TanTarget best;
    memset(&best, 0, sizeof best);
    double best_d = -1.0;
    for (int i = 0; i < drawing->ent_count; i++) {
        const UcadEntity *entity = &drawing->entities[i];
        if (!entity || entity->kind == UCAD_ENT_NONE || entity->block_owned || layer_hidden(drawing, entity->layer)) {
            continue;
        }
        if (entity->kind == UCAD_ENT_LINE || entity->kind == UCAD_ENT_XLINE || entity->kind == UCAD_ENT_RAY) {
            double x0 = 0.0;
            double y0 = 0.0;
            double x1 = 0.0;
            double y1 = 0.0;
            world_xy(entity, entity->x, entity->y, entity->z, &x0, &y0);
            world_xy(entity, entity->x2, entity->y2, entity->z2, &x1, &y1);
            TanTarget cand;
            memset(&cand, 0, sizeof cand);
            cand.id = i;
            cand.seg = -1;
            cand.px = x;
            cand.py = y;
            cand.x0 = x0;
            cand.y0 = y0;
            if (entity->kind == UCAD_ENT_LINE) {
                cand.kind = TAN_SEG;
                cand.x1 = x1;
                cand.y1 = y1;
            } else {
                double dx = x1 - x0;
                double dy = y1 - y0;
                double len = hypot(dx, dy);
                if (!(len > 1.0e-12)) {
                    continue;
                }
                cand.kind = entity->kind == UCAD_ENT_RAY ? TAN_RAY : TAN_XLINE;
                cand.x1 = dx / len;
                cand.y1 = dy / len;
            }
            double qx = 0.0;
            double qy = 0.0;
            double dist2 = seg_dist2(x, y, cand.x0, cand.y0, cand.kind == TAN_SEG ? cand.x1 : cand.x0 + cand.x1,
                                     cand.kind == TAN_SEG ? cand.y1 : cand.y0 + cand.y1, cand.kind, &qx, &qy);
            consider_target(&best, &best_d, &cand, dist2, limit2);
            continue;
        }
        if (entity->kind == UCAD_ENT_CIRCLE || entity->kind == UCAD_ENT_ARC) {
            if (!(entity->u0 > 0.0)) {
                continue;
            }
            double cx = 0.0;
            double cy = 0.0;
            world_xy(entity, entity->x, entity->y, entity->z, &cx, &cy);
            double sx = 0.0;
            double sy = 0.0;
            world_xy(entity, entity->x + entity->u0, entity->y, entity->z, &sx, &sy);
            double radius = hypot(sx - cx, sy - cy);
            if (!(radius > 1.0e-12)) {
                continue;
            }
            TanTarget cand;
            memset(&cand, 0, sizeof cand);
            cand.kind = entity->kind == UCAD_ENT_ARC ? TAN_ARC : TAN_CIRCLE;
            cand.id = i;
            cand.seg = -1;
            cand.cx = cx;
            cand.cy = cy;
            cand.r = radius;
            cand.px = x;
            cand.py = y;
            if (cand.kind == TAN_ARC) {
                double a0 = entity->u1 * (k_pi / 180.0);
                double a1 = entity->u2 * (k_pi / 180.0);
                if (a1 <= a0) {
                    a1 += k_pi * 2.0;
                }
                world_arc_sweep(entity, entity->x, entity->y, a0, a1, &cand.a0, &cand.a1);
            }
            double dx = x - cx;
            double dy = y - cy;
            double len = hypot(dx, dy);
            double qx = cx + radius;
            double qy = cy;
            if (len > 1.0e-15) {
                qx = cx + dx / len * radius;
                qy = cy + dy / len * radius;
            }
            double dist2 = 0.0;
            if (cand.kind == TAN_ARC && !sweep_contains(atan2(qy - cy, qx - cx), cand.a0, cand.a1)) {
                double ex = cx + radius * cos(cand.a0);
                double ey = cy + radius * sin(cand.a0);
                double fx = cx + radius * cos(cand.a1);
                double fy = cy + radius * sin(cand.a1);
                double d0 = (x - ex) * (x - ex) + (y - ey) * (y - ey);
                double d1 = (x - fx) * (x - fx) + (y - fy) * (y - fy);
                dist2 = d0 < d1 ? d0 : d1;
            } else {
                double gap = len - radius;
                dist2 = gap * gap;
            }
            consider_target(&best, &best_d, &cand, dist2, limit2);
            continue;
        }
        if (entity->kind == UCAD_ENT_POLY && poly_span_ok(drawing, entity) && entity->nvert >= 2) {
            int prev = -1;
            int first = -1;
            for (int v = 0; v < entity->nvert; v++) {
                const UcadVertex *vert = &drawing->verts[entity->vert0 + v];
                if (!poly_kept(entity, vert)) {
                    continue;
                }
                if (prev >= 0) {
                    const UcadVertex *a = &drawing->verts[entity->vert0 + prev];
                    double x0 = 0.0;
                    double y0 = 0.0;
                    double x1 = 0.0;
                    double y1 = 0.0;
                    world_xy(entity, a->x, a->y, a->z, &x0, &y0);
                    world_xy(entity, vert->x, vert->y, vert->z, &x1, &y1);
                    TanTarget cand;
                    memset(&cand, 0, sizeof cand);
                    cand.id = i;
                    cand.seg = prev;
                    cand.px = x;
                    cand.py = y;
                    double bcx = 0.0;
                    double bcy = 0.0;
                    double br = 0.0;
                    double ba0 = 0.0;
                    double ba1 = 0.0;
                    if (bulge_info(x0, y0, x1, y1, a->bulge, &bcx, &bcy, &br, &ba0, &ba1)) {
                        cand.kind = TAN_ARC;
                        cand.cx = bcx;
                        cand.cy = bcy;
                        cand.r = br;
                        cand.a0 = ba0;
                        cand.a1 = ba1;
                        double dx = x - bcx;
                        double dy = y - bcy;
                        double len = hypot(dx, dy);
                        double qx = bcx + br;
                        double qy = bcy;
                        if (len > 1.0e-15) {
                            qx = bcx + dx / len * br;
                            qy = bcy + dy / len * br;
                        }
                        double dist2 = 0.0;
                        if (!sweep_contains(atan2(qy - bcy, qx - bcx), cand.a0, cand.a1)) {
                            double ex = bcx + br * cos(cand.a0);
                            double ey = bcy + br * sin(cand.a0);
                            double fx = bcx + br * cos(cand.a1);
                            double fy = bcy + br * sin(cand.a1);
                            double d0 = (x - ex) * (x - ex) + (y - ey) * (y - ey);
                            double d1 = (x - fx) * (x - fx) + (y - fy) * (y - fy);
                            dist2 = d0 < d1 ? d0 : d1;
                        } else {
                            double gap = len - br;
                            dist2 = gap * gap;
                        }
                        consider_target(&best, &best_d, &cand, dist2, limit2);
                    } else if (hypot(x1 - x0, y1 - y0) > 1.0e-12) {
                        cand.kind = TAN_SEG;
                        cand.x0 = x0;
                        cand.y0 = y0;
                        cand.x1 = x1;
                        cand.y1 = y1;
                        double qx = 0.0;
                        double qy = 0.0;
                        double dist2 = seg_dist2(x, y, x0, y0, x1, y1, TAN_SEG, &qx, &qy);
                        consider_target(&best, &best_d, &cand, dist2, limit2);
                    }
                } else {
                    first = v;
                }
                prev = v;
            }
            if ((entity->flags & UCAD_POLY_CLOSED) && first >= 0 && prev >= 0 && prev != first) {
                const UcadVertex *a = &drawing->verts[entity->vert0 + prev];
                const UcadVertex *b = &drawing->verts[entity->vert0 + first];
                double x0 = 0.0;
                double y0 = 0.0;
                double x1 = 0.0;
                double y1 = 0.0;
                world_xy(entity, a->x, a->y, a->z, &x0, &y0);
                world_xy(entity, b->x, b->y, b->z, &x1, &y1);
                TanTarget cand;
                memset(&cand, 0, sizeof cand);
                cand.id = i;
                cand.seg = prev;
                cand.px = x;
                cand.py = y;
                double bcx = 0.0;
                double bcy = 0.0;
                double br = 0.0;
                double ba0 = 0.0;
                double ba1 = 0.0;
                if (bulge_info(x0, y0, x1, y1, a->bulge, &bcx, &bcy, &br, &ba0, &ba1)) {
                    cand.kind = TAN_ARC;
                    cand.cx = bcx;
                    cand.cy = bcy;
                    cand.r = br;
                    cand.a0 = ba0;
                    cand.a1 = ba1;
                    double dx = x - bcx;
                    double dy = y - bcy;
                    double len = hypot(dx, dy);
                    double qx = bcx + (len > 1.0e-15 ? dx / len * br : br);
                    double qy = bcy + (len > 1.0e-15 ? dy / len * br : 0.0);
                    double dist2 = (len - br) * (len - br);
                    if (!sweep_contains(atan2(qy - bcy, qx - bcx), cand.a0, cand.a1)) {
                        double ex = bcx + br * cos(cand.a0);
                        double ey = bcy + br * sin(cand.a0);
                        double fx = bcx + br * cos(cand.a1);
                        double fy = bcy + br * sin(cand.a1);
                        double d0 = (x - ex) * (x - ex) + (y - ey) * (y - ey);
                        double d1 = (x - fx) * (x - fx) + (y - fy) * (y - fy);
                        dist2 = d0 < d1 ? d0 : d1;
                    }
                    consider_target(&best, &best_d, &cand, dist2, limit2);
                } else if (hypot(x1 - x0, y1 - y0) > 1.0e-12) {
                    cand.kind = TAN_SEG;
                    cand.x0 = x0;
                    cand.y0 = y0;
                    cand.x1 = x1;
                    cand.y1 = y1;
                    double qx = 0.0;
                    double qy = 0.0;
                    consider_target(&best, &best_d, &cand, seg_dist2(x, y, x0, y0, x1, y1, TAN_SEG, &qx, &qy),
                                    limit2);
                }
            }
        }
    }
    if (best_d < 0.0) {
        return 0;
    }
    *out = best;
    return 1;
}

static int same_target(const TanTarget *a, const TanTarget *b)
{
    return a->id == b->id && a->seg == b->seg && a->kind == b->kind;
}

static int intersect_lines(double px, double py, double dx, double dy, double qx, double qy, double ex, double ey,
                           double *ox, double *oy)
{
    double den = dx * ey - dy * ex;
    if (fabs(den) < 1.0e-12) {
        double sep = fabs((qx - px) * (-dy) + (qy - py) * dx);
        if (sep > 1.0e-7) {
            return 0;
        }
        *ox = px;
        *oy = py;
        return 2;
    }
    double t = ((qx - px) * ey - (qy - py) * ex) / den;
    *ox = px + t * dx;
    *oy = py + t * dy;
    return 1;
}

static int intersect_line_circle(double px, double py, double dx, double dy, double cx, double cy, double r,
                                 double *ax, double *ay, double *bx, double *by)
{
    double fx = px - cx;
    double fy = py - cy;
    double b = fx * dx + fy * dy;
    double c = fx * fx + fy * fy - r * r;
    double disc = b * b - c;
    if (disc < -1.0e-8) {
        return 0;
    }
    if (disc < 0.0) {
        disc = 0.0;
    }
    double s = sqrt(disc);
    *ax = px + (-b - s) * dx;
    *ay = py + (-b - s) * dy;
    *bx = px + (-b + s) * dx;
    *by = py + (-b + s) * dy;
    return s < 1.0e-10 ? 1 : 2;
}

static int intersect_circles(double x0, double y0, double r0, double x1, double y1, double r1, double *ax, double *ay,
                             double *bx, double *by)
{
    double dx = x1 - x0;
    double dy = y1 - y0;
    double d = hypot(dx, dy);
    if (!(d > 1.0e-12) || d > r0 + r1 + 1.0e-6 || d < fabs(r0 - r1) - 1.0e-6) {
        return 0;
    }
    double a = (r0 * r0 - r1 * r1 + d * d) / (2.0 * d);
    double h2 = r0 * r0 - a * a;
    if (h2 < -1.0e-8) {
        return 0;
    }
    if (h2 < 0.0) {
        h2 = 0.0;
    }
    double h = sqrt(h2);
    double xm = x0 + a * dx / d;
    double ym = y0 + a * dy / d;
    double rx = -dy * (h / d);
    double ry = dx * (h / d);
    *ax = xm + rx;
    *ay = ym + ry;
    *bx = xm - rx;
    *by = ym - ry;
    return h < 1.0e-10 ? 1 : 2;
}

static int tangent_point(const TanTarget *o, double cx, double cy, double radius, double *tx, double *ty)
{
    double tol = 1.0e-5 * (1.0 + radius + o->r);
    if (o->kind == TAN_CIRCLE || o->kind == TAN_ARC) {
        double dx = cx - o->cx;
        double dy = cy - o->cy;
        double dist = hypot(dx, dy);
        if (!(dist > 1.0e-12)) {
            return 0;
        }
        int external = fabs(dist - (radius + o->r)) <= tol;
        int internal = fabs(dist - fabs(radius - o->r)) <= tol;
        if (!external && !internal) {
            return 0;
        }
        double ux = dx / dist;
        double uy = dy / dist;
        if (internal && radius >= o->r) {
            *tx = o->cx - ux * o->r;
            *ty = o->cy - uy * o->r;
        } else {
            *tx = o->cx + ux * o->r;
            *ty = o->cy + uy * o->r;
        }
        if (o->kind == TAN_ARC && !sweep_contains(atan2(*ty - o->cy, *tx - o->cx), o->a0, o->a1)) {
            return 0;
        }
        return 1;
    }
    double dx = 0.0;
    double dy = 0.0;
    double len = 1.0;
    if (o->kind == TAN_SEG) {
        dx = o->x1 - o->x0;
        dy = o->y1 - o->y0;
        len = hypot(dx, dy);
        if (!(len > 1.0e-12)) {
            return 0;
        }
        dx /= len;
        dy /= len;
    } else {
        dx = o->x1;
        dy = o->y1;
    }
    double t = (cx - o->x0) * dx + (cy - o->y0) * dy;
    double fx = o->x0 + t * dx;
    double fy = o->y0 + t * dy;
    if (fabs(hypot(cx - fx, cy - fy) - radius) > tol) {
        return 0;
    }
    if (o->kind == TAN_SEG) {
        double along = t / len;
        if (along < -1.0e-6 || along > 1.0 + 1.0e-6) {
            return 0;
        }
    } else if (o->kind == TAN_RAY && t < -1.0e-6) {
        return 0;
    }
    *tx = fx;
    *ty = fy;
    return 1;
}

static void line_locus(const TanTarget *o, double radius, int sign, double *px, double *py, double *dx, double *dy)
{
    double vx = o->kind == TAN_SEG ? o->x1 - o->x0 : o->x1;
    double vy = o->kind == TAN_SEG ? o->y1 - o->y0 : o->y1;
    double len = o->kind == TAN_SEG ? hypot(vx, vy) : 1.0;
    if (len < 1.0e-12) {
        len = 1.0;
    }
    vx /= len;
    vy /= len;
    *dx = vx;
    *dy = vy;
    *px = o->x0 - vy * radius * (double)sign;
    *py = o->y0 + vx * radius * (double)sign;
}

static void keep_center(const TanTarget *a, const TanTarget *b, double radius, double cx, double cy, double *best_x,
                        double *best_y, double *best_score, double *best_tie, int *found)
{
    double ax = 0.0;
    double ay = 0.0;
    double bx = 0.0;
    double by = 0.0;
    if (!tangent_point(a, cx, cy, radius, &ax, &ay) || !tangent_point(b, cx, cy, radius, &bx, &by)) {
        return;
    }
    double score = (ax - a->px) * (ax - a->px) + (ay - a->py) * (ay - a->py) + (bx - b->px) * (bx - b->px) +
                   (by - b->py) * (by - b->py);
    double tie = (cx - a->px) * (cx - a->px) + (cy - a->py) * (cy - a->py) + (cx - b->px) * (cx - b->px) +
                 (cy - b->py) * (cy - b->py);
    if (*found && (score > *best_score + 1.0e-8 || (fabs(score - *best_score) <= 1.0e-8 && tie >= *best_tie))) {
        return;
    }
    *best_x = cx;
    *best_y = cy;
    *best_score = score;
    *best_tie = tie;
    *found = 1;
}

int ucad_circle_tangent(const UcadDrawing *drawing, double x0, double y0, double x1, double y1, double radius,
                        double pad, double *cx, double *cy)
{
    if (!(radius > 0.0) || !isfinite(radius)) {
        return 0;
    }
    TanTarget a;
    TanTarget b;
    if (!nearer_target(drawing, x0, y0, pad, &a) || !nearer_target(drawing, x1, y1, pad, &b)) {
        return -1;
    }
    if (same_target(&a, &b)) {
        return 0;
    }
    int a_line = a.kind == TAN_SEG || a.kind == TAN_XLINE || a.kind == TAN_RAY;
    int b_line = b.kind == TAN_SEG || b.kind == TAN_XLINE || b.kind == TAN_RAY;
    double best_x = 0.0;
    double best_y = 0.0;
    double best_score = 0.0;
    double best_tie = 0.0;
    int found = 0;
    for (int sa = 0; sa < 2; sa++) {
        for (int sb = 0; sb < 2; sb++) {
            double apx = 0.0;
            double apy = 0.0;
            double adx = 1.0;
            double ady = 0.0;
            double bpx = 0.0;
            double bpy = 0.0;
            double bdx = 1.0;
            double bdy = 0.0;
            double ar = radius + a.r;
            double br = radius + b.r;
            if (!a_line && sa == 1) {
                ar = fabs(radius - a.r);
            }
            if (!b_line && sb == 1) {
                br = fabs(radius - b.r);
            }
            if ((!a_line && !(ar > 1.0e-12)) || (!b_line && !(br > 1.0e-12))) {
                continue;
            }
            if (a_line) {
                line_locus(&a, radius, sa == 0 ? 1 : -1, &apx, &apy, &adx, &ady);
            }
            if (b_line) {
                line_locus(&b, radius, sb == 0 ? 1 : -1, &bpx, &bpy, &bdx, &bdy);
            }
            double ix = 0.0;
            double iy = 0.0;
            double jx = 0.0;
            double jy = 0.0;
            int hits = 0;
            if (a_line && b_line) {
                hits = intersect_lines(apx, apy, adx, ady, bpx, bpy, bdx, bdy, &ix, &iy);
                if (hits == 2) {
                    double mx = (a.px + b.px) * 0.5;
                    double my = (a.py + b.py) * 0.5;
                    double t = (mx - apx) * adx + (my - apy) * ady;
                    ix = apx + t * adx;
                    iy = apy + t * ady;
                    hits = 1;
                }
            } else if (a_line) {
                hits = intersect_line_circle(apx, apy, adx, ady, b.cx, b.cy, br, &ix, &iy, &jx, &jy);
            } else if (b_line) {
                hits = intersect_line_circle(bpx, bpy, bdx, bdy, a.cx, a.cy, ar, &ix, &iy, &jx, &jy);
            } else {
                hits = intersect_circles(a.cx, a.cy, ar, b.cx, b.cy, br, &ix, &iy, &jx, &jy);
            }
            if (hits >= 1) {
                keep_center(&a, &b, radius, ix, iy, &best_x, &best_y, &best_score, &best_tie, &found);
            }
            if (hits == 2) {
                keep_center(&a, &b, radius, jx, jy, &best_x, &best_y, &best_score, &best_tie, &found);
            }
        }
    }
    if (!found) {
        return 0;
    }
    if (cx) {
        *cx = best_x;
    }
    if (cy) {
        *cy = best_y;
    }
    return 1;
}

int ucad_drawing_pop_line(UcadDrawing *drawing, double *x, double *y)
{
    if (!drawing || drawing->ent_count <= 0) {
        return 0;
    }
    UcadEntity *entity = &drawing->entities[drawing->ent_count - 1];
    if (entity->kind != UCAD_ENT_LINE || entity->block_owned) {
        return 0;
    }
    if (x) {
        *x = entity->x;
    }
    if (y) {
        *y = entity->y;
    }
    drawing->ent_count--;
    drawing->modified = 1;
    return 1;
}

static int find_layer(const UcadDrawing *drawing, const char *name)
{
    for (int i = 0; i < drawing->layer_count; i++) {
        if (same_text(drawing->layers[i].name, name)) {
            return i;
        }
    }
    return -1;
}

/* "Layer N" with N all digits. Edited names do not count, so a delete does not reuse or rename. */
static int default_layer_number(const char *name, int *out)
{
    static const char prefix[] = "Layer ";
    if (!name) {
        return 0;
    }
    for (int i = 0; prefix[i]; i++) {
        if (name[i] != prefix[i]) {
            return 0;
        }
    }
    const char *num = name + 6;
    if (!num[0]) {
        return 0;
    }
    int n = 0;
    for (const char *scan = num; *scan; scan++) {
        if (*scan < '0' || *scan > '9') {
            return 0;
        }
        n = n * 10 + (*scan - '0');
        if (n > 1000000) {
            return 0;
        }
    }
    if (out) {
        *out = n;
    }
    return 1;
}

static int layer_name_ok(const char *name)
{
    if (!name || !name[0]) {
        return 0;
    }
    for (const char *scan = name; *scan; scan++) {
        unsigned char ch = (unsigned char)*scan;
        if (ch < 32 || ch == '<' || ch == '>' || ch == '/' || ch == '\\' || ch == '"' || ch == ':' ||
            ch == ';' || ch == '?' || ch == '*' || ch == '|' || ch == ',' || ch == '=' || ch == '`') {
            return 0;
        }
    }
    return 1;
}

int ucad_layer_add(UcadDrawing *drawing)
{
    if (!drawing) {
        return -1;
    }
    if (!grow_to((void **)&drawing->layers, &drawing->layer_cap, drawing->layer_count + 1, DXF_MAX_LAYERS,
                 sizeof(UcadLayer))) {
        return -1;
    }
    /* "0" is the drawing's first layer, so generated names start at Layer 1. */
    int number = 1;
    for (int i = 0; i < drawing->layer_count; i++) {
        int n = 0;
        if (default_layer_number(drawing->layers[i].name, &n) && n >= number) {
            number = n + 1;
        }
    }
    char name[256];
    for (;;) {
        snprintf(name, sizeof name, "Layer %d", number);
        if (find_layer(drawing, name) < 0) {
            break;
        }
        number++;
        if (number > 1000000) {
            return -1;
        }
    }
    UcadLayer *layer = &drawing->layers[drawing->layer_count];
    memset(layer, 0, sizeof *layer);
    copy_str(layer->name, sizeof layer->name, name);
    layer->color = 7;
    layer->ltype = -1;
    layer->lineweight = -3;
    drawing->layer_count++;
    drawing->modified = 1;
    return drawing->layer_count - 1;
}

int ucad_layer_remove(UcadDrawing *drawing, int index)
{
    if (!drawing || !drawing->layers || index < 0 || index >= drawing->layer_count) {
        return 0;
    }
    if (drawing->layer_count <= 1) {
        return 0;
    }
    if (drawing->entities) {
        for (int i = 0; i < drawing->ent_count; i++) {
            UcadEntity *entity = &drawing->entities[i];
            if (entity->kind != UCAD_ENT_NONE && entity->layer == index) {
                return -1;
            }
        }
    }
    memmove(&drawing->layers[index], &drawing->layers[index + 1],
            (size_t)(drawing->layer_count - index - 1) * sizeof(UcadLayer));
    drawing->layer_count--;
    if (drawing->entities) {
        for (int i = 0; i < drawing->ent_count; i++) {
            if (drawing->entities[i].layer > index) {
                drawing->entities[i].layer--;
            }
        }
    }
    if (drawing->current_layer > index) {
        drawing->current_layer--;
    } else if (drawing->current_layer >= drawing->layer_count) {
        drawing->current_layer = drawing->layer_count - 1;
    }
    if (drawing->current_layer < 0) {
        drawing->current_layer = 0;
    }
    drawing->modified = 1;
    return 1;
}

int ucad_layer_has_objects(const UcadDrawing *drawing, int index)
{
    if (!drawing || !drawing->layers || !drawing->entities || index < 0 || index >= drawing->layer_count) {
        return 0;
    }
    for (int i = 0; i < drawing->ent_count; i++) {
        const UcadEntity *entity = &drawing->entities[i];
        if (entity->kind != UCAD_ENT_NONE && entity->layer == index) {
            return 1;
        }
    }
    return 0;
}

int ucad_layer_delete(UcadDrawing *drawing, int index)
{
    if (!drawing || !drawing->layers || index < 0 || index >= drawing->layer_count) {
        return 0;
    }
    if (drawing->layer_count <= 1) {
        return 0;
    }
    if (drawing->entities) {
        for (int i = 0; i < drawing->ent_count; i++) {
            UcadEntity *entity = &drawing->entities[i];
            if (entity->kind != UCAD_ENT_NONE && entity->layer == index) {
                entity->kind = UCAD_ENT_NONE;
                entity->layer = 0;
            }
        }
    }
    return ucad_layer_remove(drawing, index);
}

int ucad_layer_find(const UcadDrawing *drawing, const char *name)
{
    if (!drawing || !drawing->layers || !name) {
        return -1;
    }
    return find_layer(drawing, name);
}

int ucad_layer_rename(UcadDrawing *drawing, int index, const char *name)
{
    if (!drawing || !drawing->layers || index < 0 || index >= drawing->layer_count) {
        return 0;
    }
    char trimmed[256];
    const char *start = name ? name : "";
    while (*start == ' ') {
        start++;
    }
    copy_str(trimmed, sizeof trimmed, start);
    int len = (int)strlen(trimmed);
    while (len > 0 && trimmed[len - 1] == ' ') {
        trimmed[--len] = 0;
    }
    if (!layer_name_ok(trimmed)) {
        return 0;
    }
    if (strcmp(drawing->layers[index].name, trimmed) == 0) {
        return 1;
    }
    for (int i = 0; i < drawing->layer_count; i++) {
        if (i != index && same_text(drawing->layers[i].name, trimmed)) {
            return -1;
        }
    }
    copy_str(drawing->layers[index].name, sizeof drawing->layers[index].name, trimmed);
    drawing->modified = 1;
    return 1;
}

void ucad_layer_set_current(UcadDrawing *drawing, int index)
{
    if (!drawing || index < 0 || index >= drawing->layer_count) {
        return;
    }
    if (drawing->current_layer == index) {
        return;
    }
    drawing->current_layer = index;
    drawing->modified = 1;
}

void ucad_layer_set_off(UcadDrawing *drawing, int index, int off)
{
    if (!drawing || !drawing->layers || index < 0 || index >= drawing->layer_count) {
        return;
    }
    off = off ? 1 : 0;
    if (drawing->layers[index].off == off) {
        return;
    }
    drawing->layers[index].off = off;
    drawing->modified = 1;
}

void ucad_layer_set_color(UcadDrawing *drawing, int index, int aci)
{
    if (!drawing || !drawing->layers || index < 0 || index >= drawing->layer_count) {
        return;
    }
    if (aci < 1) {
        aci = 1;
    }
    if (aci > 255) {
        aci = 255;
    }
    if (drawing->layers[index].color == aci) {
        return;
    }
    drawing->layers[index].color = aci;
    drawing->modified = 1;
}

static int find_ltype(const UcadDrawing *drawing, const char *name)
{
    if (!drawing || !name || !name[0]) {
        return -1;
    }
    for (int i = 0; i < drawing->ltype_count; i++) {
        if (same_text(drawing->ltypes[i].name, name)) {
            return i;
        }
    }
    return -1;
}

static int push_scalar(UcadDrawing *drawing, double value)
{
    if (!drawing ||
        !grow_to((void **)&drawing->scalars, &drawing->scalar_cap, drawing->scalar_count + 1, DXF_MAX_SCALARS,
                 sizeof(double))) {
        return 0;
    }
    drawing->scalars[drawing->scalar_count++] = value;
    return 1;
}

/* Create the pattern when the drawing does not already have that name. */
static int ensure_ltype(UcadDrawing *drawing, const char *name, const double *dash, int ndash)
{
    int found = find_ltype(drawing, name);
    if (found >= 0) {
        return found;
    }
    int saved = drawing->scalar_count;
    int dash0 = saved;
    for (int i = 0; i < ndash; i++) {
        if (!push_scalar(drawing, dash[i])) {
            drawing->scalar_count = saved;
            return -1;
        }
    }
    if (!grow_to((void **)&drawing->ltypes, &drawing->ltype_cap, drawing->ltype_count + 1, DXF_MAX_LTYPES,
                 sizeof(UcadLtype))) {
        drawing->scalar_count = saved;
        return -1;
    }
    UcadLtype *ltype = &drawing->ltypes[drawing->ltype_count];
    memset(ltype, 0, sizeof *ltype);
    copy_str(ltype->name, sizeof ltype->name, name);
    ltype->dash0 = dash0;
    ltype->ndash = ndash;
    return drawing->ltype_count++;
}

int ucad_ltype_find(const UcadDrawing *drawing, const char *name)
{
    return find_ltype(drawing, name);
}

int ucad_ltype_ensure(UcadDrawing *drawing, const char *name, const double *dash, int ndash)
{
    if (!drawing || !name || !name[0] || ndash < 0 || (ndash > 0 && !dash)) {
        return -1;
    }
    return ensure_ltype(drawing, name, dash, ndash);
}

static int ltype_alias(const char *name)
{
    if (!name || !name[0]) {
        return -1;
    }
    if (same_text(name, "CONTINUOUS") || same_text(name, "SOLID") || same_text(name, "CONT")) {
        return 0;
    }
    if (same_text(name, "DASHED") || same_text(name, "DASH")) {
        return 1;
    }
    if (same_text(name, "DOT") || same_text(name, "DOTTED")) {
        return 2;
    }
    return 3;
}

static int layer_is_continuous(const UcadLayer *layer)
{
    if (!layer || layer->ltype >= 0) {
        return 0;
    }
    return !layer->ltype_name[0] || same_text(layer->ltype_name, "CONTINUOUS") ||
           same_text(layer->ltype_name, "BYLAYER");
}

static const int k_lineweights[] = {0,   5,   9,   13,  15,  18,  20,  25,  30,  35,  40,  50,
                                    53,  60,  70,  80,  90,  100, 106, 120, 140, 158, 200, 211};

int ucad_lineweight_standard_count(void)
{
    return (int)(sizeof k_lineweights / sizeof k_lineweights[0]);
}

int ucad_lineweight_standard_at(int index)
{
    if (index < 0 || index >= ucad_lineweight_standard_count()) {
        return -9999;
    }
    return k_lineweights[index];
}

static int lineweight_known(int hundredths)
{
    if (hundredths == -3) {
        return 1;
    }
    for (int i = 0; i < (int)(sizeof k_lineweights / sizeof k_lineweights[0]); i++) {
        if (k_lineweights[i] == hundredths) {
            return 1;
        }
    }
    return 0;
}

static int ltype_builtin_name(const char *name)
{
    return !name || !name[0] || same_text(name, "CONTINUOUS") || same_text(name, "DASHED") || same_text(name, "DOT") ||
           same_text(name, "BYLAYER") || same_text(name, "BYBLOCK");
}

static void pretty_ltype(const char *raw, char *out, size_t out_n)
{
    if (!out || out_n == 0) {
        return;
    }
    if (!raw || !raw[0] || same_text(raw, "CONTINUOUS") || same_text(raw, "BYLAYER") || same_text(raw, "BYBLOCK")) {
        snprintf(out, out_n, "Continuous");
        return;
    }
    if (same_text(raw, "DASHED")) {
        snprintf(out, out_n, "Dashed");
        return;
    }
    if (same_text(raw, "DOT")) {
        snprintf(out, out_n, "Dotted");
        return;
    }
    copy_str(out, out_n, raw);
}

static int layer_ltype_raw(const UcadDrawing *drawing, int index, char *out, size_t out_n)
{
    if (!out || out_n == 0) {
        return 0;
    }
    out[0] = 0;
    if (!drawing || !drawing->layers || index < 0 || index >= drawing->layer_count) {
        copy_str(out, out_n, "CONTINUOUS");
        return 1;
    }
    const UcadLayer *layer = &drawing->layers[index];
    if (layer->ltype >= 0 && layer->ltype < drawing->ltype_count && drawing->ltypes &&
        drawing->ltypes[layer->ltype].name[0]) {
        copy_str(out, out_n, drawing->ltypes[layer->ltype].name);
        return 1;
    }
    if (layer->ltype_name[0] && !same_text(layer->ltype_name, "CONTINUOUS") &&
        !same_text(layer->ltype_name, "BYLAYER") && !same_text(layer->ltype_name, "BYBLOCK")) {
        copy_str(out, out_n, layer->ltype_name);
        return 1;
    }
    copy_str(out, out_n, "CONTINUOUS");
    return 1;
}

static int ltype_choice_raw(const UcadDrawing *drawing, int choice, char *out, size_t out_n)
{
    if (!out || out_n == 0 || choice < 0) {
        return 0;
    }
    if (choice == 0) {
        copy_str(out, out_n, "CONTINUOUS");
        return 1;
    }
    if (choice == 1) {
        copy_str(out, out_n, "DASHED");
        return 1;
    }
    if (choice == 2) {
        copy_str(out, out_n, "DOT");
        return 1;
    }
    int extra = choice - 3;
    if (!drawing || !drawing->ltypes) {
        return 0;
    }
    for (int i = 0; i < drawing->ltype_count; i++) {
        const char *name = drawing->ltypes[i].name;
        if (ltype_builtin_name(name)) {
            continue;
        }
        if (extra == 0) {
            copy_str(out, out_n, name);
            return 1;
        }
        extra--;
    }
    return 0;
}

int ucad_layer_set_ltype(UcadDrawing *drawing, int index, const char *name)
{
    if (!drawing || !drawing->layers || index < 0 || index >= drawing->layer_count) {
        return 0;
    }
    int alias = ltype_alias(name);
    if (alias < 0) {
        return 0;
    }
    UcadLayer *layer = &drawing->layers[index];
    if (alias == 0) {
        if (layer_is_continuous(layer)) {
            return 1;
        }
        layer->ltype = -1;
        layer->ltype_name[0] = 0;
        drawing->modified = 1;
        return 1;
    }
    const char *stored = alias == 1 ? "DASHED" : "DOT";
    if (alias == 3) {
        int found = find_ltype(drawing, name);
        if (found < 0 || !drawing->ltypes) {
            return 0;
        }
        stored = drawing->ltypes[found].name;
        if (layer->ltype == found && same_text(layer->ltype_name, stored)) {
            return 1;
        }
        layer->ltype = found;
        copy_str(layer->ltype_name, sizeof layer->ltype_name, stored);
        drawing->modified = 1;
        return 1;
    }
    /* AutoCAD acad.lin: DASHED is 0.5 on, 0.25 off. DOT is a point, then a 0.25 gap. */
    const double dashed_pat[2] = {0.5, -0.25};
    const double dotted_pat[2] = {0.0, -0.25};
    int at = ensure_ltype(drawing, stored, alias == 1 ? dashed_pat : dotted_pat, 2);
    if (at < 0) {
        return 0;
    }
    if (layer->ltype == at && same_text(layer->ltype_name, stored)) {
        return 1;
    }
    layer->ltype = at;
    copy_str(layer->ltype_name, sizeof layer->ltype_name, stored);
    drawing->modified = 1;
    return 1;
}

int ucad_layer_set_lineweight(UcadDrawing *drawing, int index, int hundredths)
{
    if (!drawing || !drawing->layers || index < 0 || index >= drawing->layer_count || !lineweight_known(hundredths)) {
        return 0;
    }
    if (drawing->layers[index].lineweight == hundredths) {
        return 1;
    }
    drawing->layers[index].lineweight = hundredths;
    drawing->modified = 1;
    return 1;
}

void ucad_layer_ltype_text(const UcadDrawing *drawing, int index, char *out, size_t out_n)
{
    char raw[256];
    layer_ltype_raw(drawing, index, raw, sizeof raw);
    pretty_ltype(raw, out, out_n);
}

void ucad_lineweight_text(int hundredths, char *out, size_t out_n)
{
    if (!out || out_n == 0) {
        return;
    }
    if (hundredths < 0) {
        snprintf(out, out_n, "Default");
        return;
    }
    snprintf(out, out_n, "%.2f mm", (double)hundredths / 100.0);
}

int ucad_ltype_choice_count(const UcadDrawing *drawing)
{
    int extra = 0;
    if (drawing && drawing->ltypes) {
        for (int i = 0; i < drawing->ltype_count; i++) {
            if (!ltype_builtin_name(drawing->ltypes[i].name)) {
                extra++;
            }
        }
    }
    return 3 + extra;
}

void ucad_ltype_choice_text(const UcadDrawing *drawing, int choice, char *out, size_t out_n)
{
    char raw[256];
    if (!ltype_choice_raw(drawing, choice, raw, sizeof raw)) {
        if (out && out_n) {
            out[0] = 0;
        }
        return;
    }
    pretty_ltype(raw, out, out_n);
}

int ucad_ltype_choice_selected(const UcadDrawing *drawing, int index)
{
    char raw[256];
    layer_ltype_raw(drawing, index, raw, sizeof raw);
    int count = ucad_ltype_choice_count(drawing);
    for (int i = 0; i < count; i++) {
        char choice[256];
        if (ltype_choice_raw(drawing, i, choice, sizeof choice) && same_text(raw, choice)) {
            return i;
        }
    }
    return 0;
}

int ucad_layer_apply_ltype_choice(UcadDrawing *drawing, int index, int choice)
{
    char raw[256];
    if (!ltype_choice_raw(drawing, choice, raw, sizeof raw)) {
        return 0;
    }
    return ucad_layer_set_ltype(drawing, index, raw);
}

static int lineweight_choice_value(const UcadDrawing *drawing, int index, int choice)
{
    int standard = (int)(sizeof k_lineweights / sizeof k_lineweights[0]);
    if (choice < 0) {
        return -9999;
    }
    if (choice == 0) {
        return -3;
    }
    if (choice <= standard) {
        return k_lineweights[choice - 1];
    }
    if (drawing && drawing->layers && index >= 0 && index < drawing->layer_count && choice == standard + 1) {
        int weight = drawing->layers[index].lineweight;
        if (!lineweight_known(weight)) {
            return weight;
        }
    }
    return -9999;
}

int ucad_lineweight_choice_count(const UcadDrawing *drawing, int index)
{
    int count = 1 + (int)(sizeof k_lineweights / sizeof k_lineweights[0]);
    if (drawing && drawing->layers && index >= 0 && index < drawing->layer_count &&
        !lineweight_known(drawing->layers[index].lineweight)) {
        count++;
    }
    return count;
}

void ucad_lineweight_choice_text(const UcadDrawing *drawing, int index, int choice, char *out, size_t out_n)
{
    int value = lineweight_choice_value(drawing, index, choice);
    if (value == -9999) {
        if (out && out_n) {
            out[0] = 0;
        }
        return;
    }
    ucad_lineweight_text(value, out, out_n);
}

int ucad_lineweight_choice_selected(const UcadDrawing *drawing, int index)
{
    int weight = -3;
    if (drawing && drawing->layers && index >= 0 && index < drawing->layer_count) {
        weight = drawing->layers[index].lineweight;
    }
    int count = ucad_lineweight_choice_count(drawing, index);
    for (int i = 0; i < count; i++) {
        if (lineweight_choice_value(drawing, index, i) == weight) {
            return i;
        }
    }
    return 0;
}

int ucad_layer_apply_lineweight_choice(UcadDrawing *drawing, int index, int choice)
{
    if (!drawing || !drawing->layers || index < 0 || index >= drawing->layer_count) {
        return 0;
    }
    int value = lineweight_choice_value(drawing, index, choice);
    if (value == -9999) {
        return 0;
    }
    if (drawing->layers[index].lineweight == value) {
        return 1;
    }
    return ucad_layer_set_lineweight(drawing, index, value);
}

static int find_style(const UcadDrawing *drawing, const char *name)
{
    if (!drawing || !name || !name[0]) {
        return -1;
    }
    for (int i = 0; i < drawing->style_count; i++) {
        if (same_text(drawing->styles[i].name, name)) {
            return i;
        }
    }
    return -1;
}

static void apply_stroke(UcadDrawing *drawing, UcadEntity *entity, const Scratch *scratch)
{
    entity->ltype = -1;
    entity->weight = -1;
    entity->ltscale = 1.0;
    entity->style = -1;
    if (scratch->have_ltype && scratch->ltype_name[0]) {
        if (same_text(scratch->ltype_name, "BYBLOCK")) {
            entity->ltype = -2;
        } else if (same_text(scratch->ltype_name, "BYLAYER")) {
            entity->ltype = -1;
        } else if (same_text(scratch->ltype_name, "CONTINUOUS")) {
            entity->ltype = -3;
        } else {
            int found = find_ltype(drawing, scratch->ltype_name);
            entity->ltype = found >= 0 ? found : -3;
        }
    }
    if (scratch->have_weight) {
        entity->weight = scratch->weight;
    }
    if (scratch->have_ltscale) {
        entity->ltscale = scratch->ltscale;
    }
    if (scratch->have_style && scratch->style_name[0]) {
        entity->style = find_style(drawing, scratch->style_name);
    }
}

static int find_block(const UcadDrawing *drawing, const char *name)
{
    if (!name || !name[0]) {
        return -1;
    }
    for (int i = 0; i < drawing->block_count; i++) {
        if (same_text(drawing->blocks[i].name, name)) {
            return i;
        }
    }
    return -1;
}

static int layer_index(DxfIn *in, UcadDrawing *drawing, const char *name)
{
    if (!name || !name[0]) {
        return 0;
    }
    int found = find_layer(drawing, name);
    if (found >= 0) {
        return found;
    }
    if (!grow_to((void **)&drawing->layers, &drawing->layer_cap, drawing->layer_count + 1, DXF_MAX_LAYERS,
                 sizeof(UcadLayer))) {
        in->oom = 1;
        return 0;
    }
    UcadLayer *layer = &drawing->layers[drawing->layer_count];
    memset(layer, 0, sizeof *layer);
    copy_str(layer->name, sizeof layer->name, name);
    layer->color = 7;
    layer->ltype = -1;
    layer->lineweight = -3;
    drawing->layer_count++;
    return drawing->layer_count - 1;
}

static UcadEntity *add_entity(DxfIn *in, UcadDrawing *drawing)
{
    if (!grow_to((void **)&drawing->entities, &drawing->ent_cap, drawing->ent_count + 1, DXF_MAX_ENTITIES,
                 sizeof(UcadEntity))) {
        in->oom = 1;
        return NULL;
    }
    UcadEntity *entity = &drawing->entities[drawing->ent_count++];
    entity_clear(entity);
    return entity;
}

static int add_vert(DxfIn *in, UcadDrawing *drawing, double x, double y, double z, double bulge, int flags,
                    double sw, double ew)
{
    if (!grow_to((void **)&drawing->verts, &drawing->vert_cap, drawing->vert_count + 1, DXF_MAX_VERTS,
                 sizeof(UcadVertex))) {
        in->oom = 1;
        return 0;
    }
    UcadVertex *vert = &drawing->verts[drawing->vert_count++];
    vert->x = x;
    vert->y = y;
    vert->z = z;
    vert->bulge = bulge;
    vert->sw = sw;
    vert->ew = ew;
    vert->flags = flags;
    return 1;
}

static int add_scalar(DxfIn *in, UcadDrawing *drawing, double value)
{
    if (!grow_to((void **)&drawing->scalars, &drawing->scalar_cap, drawing->scalar_count + 1, DXF_MAX_SCALARS,
                 sizeof(double))) {
        in->oom = 1;
        return 0;
    }
    drawing->scalars[drawing->scalar_count++] = value;
    return 1;
}

static int intern_text(UcadDrawing *drawing, const char *text)
{
    if (!drawing) {
        return -1;
    }
    if (!text) {
        text = "";
    }
    int bytes = (int)strlen(text) + 1;
    if (!grow_to((void **)&drawing->strings, &drawing->string_cap, drawing->string_len + bytes, DXF_MAX_STRINGS,
                 1)) {
        return -1;
    }
    int at = drawing->string_len;
    memcpy(drawing->strings + at, text, (size_t)bytes);
    drawing->string_len += bytes;
    return at;
}

static int intern(DxfIn *in, UcadDrawing *drawing, const char *text)
{
    int at = intern_text(drawing, text);
    if (at < 0 && in) {
        in->oom = 1;
    }
    return at;
}

static int read_line(FILE *fp, char *buf, int cap)
{
    if (!fgets(buf, cap, fp)) {
        return 0;
    }
    size_t n = strlen(buf);
    if ((n == 0 || buf[n - 1] != '\n') && !feof(fp)) {
        int ch;
        while ((ch = fgetc(fp)) != EOF && ch != '\n') {
        }
    }
    while (n > 0 && (buf[n - 1] == '\n' || buf[n - 1] == '\r' || buf[n - 1] == ' ' || buf[n - 1] == '\t')) {
        buf[--n] = 0;
    }
    return 1;
}

static int pull(DxfIn *in)
{
    if (in->pushed) {
        in->pushed = 0;
        return 1;
    }
    if (in->binary) {
        int code = 0;
        int rc = ucad_dxf_read_binary_text(in->fp, in->wide, &code, in->value, sizeof in->value);
        if (rc < 0) {
            snprintf(in->error, sizeof in->error, "Cannot read DXF");
            return 0;
        }
        if (rc == 0) {
            return 0;
        }
        in->code = code;
        return 1;
    }
    char code_line[128];
    if (!read_line(in->fp, code_line, (int)sizeof code_line)) {
        return 0;
    }
    if (!read_line(in->fp, in->value, (int)sizeof in->value)) {
        return 0;
    }
    in->code = atoi(code_line);
    return 1;
}

static void push_pair(DxfIn *in)
{
    in->pushed = 1;
}

static void scratch_init(Scratch *scratch, const UcadDrawing *drawing)
{
    memset(scratch, 0, sizeof *scratch);
    scratch->color = 256;
    scratch->truecolor = -1;
    scratch->nz = 1.0;
    scratch->vert0 = drawing->vert_count;
}

static void flush_vert(DxfIn *in, UcadDrawing *drawing, Scratch *scratch)
{
    if (!scratch->vert_open) {
        return;
    }
    scratch->vert_open = 0;
    double sw = scratch->have_vsw ? scratch->vsw : scratch->const_width;
    double ew = scratch->have_vew ? scratch->vew : scratch->const_width;
    scratch->have_vsw = 0;
    scratch->have_vew = 0;
    scratch->vsw = 0.0;
    scratch->vew = 0.0;
    add_vert(in, drawing, scratch->vx, scratch->vy, 0.0, scratch->vbulge, 0, sw, ew);
}

static int hex_nibble(int ch)
{
    if (ch >= '0' && ch <= '9') {
        return ch - '0';
    }
    if (ch >= 'a' && ch <= 'f') {
        return ch - 'a' + 10;
    }
    if (ch >= 'A' && ch <= 'F') {
        return ch - 'A' + 10;
    }
    return -1;
}

/* \U+XXXX is four hex digits. ASCII is kept. Anything the atlas cannot draw becomes '?'. */
static int take_ucode(const char *src, int i, int *advance, char *out)
{
    if (src[i] != '\\' || (src[i + 1] != 'U' && src[i + 1] != 'u') || src[i + 2] != '+') {
        return 0;
    }
    int h0 = hex_nibble((unsigned char)src[i + 3]);
    int h1 = hex_nibble((unsigned char)src[i + 4]);
    int h2 = hex_nibble((unsigned char)src[i + 5]);
    int h3 = hex_nibble((unsigned char)src[i + 6]);
    if (h0 < 0 || h1 < 0 || h2 < 0 || h3 < 0) {
        return 0;
    }
    int cp = (h0 << 12) | (h1 << 8) | (h2 << 4) | h3;
    *out = (cp >= 32 && cp <= 126) ? (char)cp : '?';
    *advance = 7;
    return 1;
}

static void decode_ucodes(char *text)
{
    if (!text) {
        return;
    }
    char *dst = text;
    for (char *src = text; *src;) {
        int advance = 0;
        char decoded = 0;
        if (take_ucode(src, 0, &advance, &decoded)) {
            *dst++ = decoded;
            src += advance;
            continue;
        }
        *dst++ = *src++;
    }
    *dst = 0;
}

static void mtext_append(char *dst, int *len, int cap, const char *src)
{
    if (!src || cap <= 1) {
        return;
    }
    for (int i = 0; src[i] && *len < cap - 1;) {
        unsigned char ch = (unsigned char)src[i];
        if (ch == '{' || ch == '}') {
            i++;
            continue;
        }
        if (ch == '\\' && src[i + 1]) {
            int advance = 0;
            char decoded = 0;
            if (take_ucode(src, i, &advance, &decoded)) {
                dst[(*len)++] = decoded;
                i += advance;
                continue;
            }
            unsigned char next = (unsigned char)src[i + 1];
            i += 2;
            if (next == 'P' || next == 'p') {
                dst[(*len)++] = '\n';
                continue;
            }
            if (next == '~') {
                dst[(*len)++] = ' ';
                continue;
            }
            if (next == '\\' || next == '{' || next == '}') {
                dst[(*len)++] = (char)next;
                continue;
            }
            if (strchr("CcHhFfQqWwAaTtSs", next)) {
                while (src[i] && src[i] != ';') {
                    i++;
                }
                if (src[i] == ';') {
                    i++;
                }
            }
            continue;
        }
        dst[(*len)++] = (char)ch;
        i++;
    }
    dst[*len] = 0;
}

static int take_group(DxfIn *in, UcadDrawing *drawing, Scratch *scratch, int kind)
{
    int code = in->code;
    if (code == 1001) {
        scratch->xdata = same_text(in->value, "UCAD");
        scratch->xdata_n = 0;
        if (scratch->xdata) {
            scratch->have_label = 0;
            scratch->label[0] = 0;
        }
        return 1;
    }
    if (code == 1000 && scratch->xdata) {
        int n = 0;
        const char *src = in->value;
        for (int i = 0; src[i] && n < 255; i++) {
            char ch = src[i];
            if (ch == '\n' || ch == '\r') {
                continue;
            }
            scratch->label[n++] = ch;
        }
        scratch->label[n] = 0;
        scratch->have_label = scratch->label[0] != 0;
        return 1;
    }
    if (code == 1040 && scratch->xdata) {
        double value = num(in->value);
        if (scratch->xdata_n == 0) {
            scratch->u3 = value;
        } else if (scratch->xdata_n == 1) {
            scratch->u4 = value;
        } else if (scratch->xdata_n == 2) {
            scratch->u2 = value;
        }
        if (scratch->xdata_n < 3) {
            scratch->xdata_n++;
        }
        return 1;
    }
    if (code == 8) {
        scratch->layer = layer_index(in, drawing, in->value);
        return !in->oom;
    }
    if (code == 6) {
        copy_str(scratch->ltype_name, sizeof scratch->ltype_name, in->value);
        scratch->have_ltype = 1;
        return 1;
    }
    if (code == 7) {
        copy_str(scratch->style_name, sizeof scratch->style_name, in->value);
        scratch->have_style = 1;
        return 1;
    }
    if (code == 48) {
        scratch->ltscale = num(in->value);
        scratch->have_ltscale = 1;
        return 1;
    }
    if (code == 370) {
        scratch->weight = atoi(in->value);
        scratch->have_weight = 1;
        return 1;
    }
    if (code == 62) {
        scratch->color = atoi(in->value);
        return 1;
    }
    if (code == 67) {
        scratch->paper = atoi(in->value) == 1;
        return 1;
    }
    if (code == 420) {
        scratch->truecolor = (int)(strtoul(in->value, NULL, 10) & 0xFFFFFFu);
        return 1;
    }
    if (kind == READ_LWPOLY && code == 10) {
        flush_vert(in, drawing, scratch);
        scratch->vx = num(in->value);
        scratch->vy = 0.0;
        scratch->vz = 0.0;
        scratch->vbulge = 0.0;
        scratch->vsw = 0.0;
        scratch->vew = 0.0;
        scratch->have_vsw = 0;
        scratch->have_vew = 0;
        scratch->vflags = 0;
        scratch->vert_open = 1;
        return !in->oom;
    }
    if (kind == READ_LWPOLY && code == 20) {
        scratch->vy = num(in->value);
        return 1;
    }
    if (kind == READ_LWPOLY && code == 42) {
        scratch->vbulge = num(in->value);
        return 1;
    }
    if (code == 10) {
        scratch->x = num(in->value);
        return 1;
    }
    if (code == 20) {
        scratch->y = num(in->value);
        return 1;
    }
    if (code == 11) {
        scratch->x2 = num(in->value);
        scratch->ax = scratch->x2;
        scratch->have_11 = 1;
        return 1;
    }
    if (code == 21) {
        scratch->y2 = num(in->value);
        scratch->ay = scratch->y2;
        scratch->have_21 = 1;
        return 1;
    }
    if (code == 30) {
        scratch->z = num(in->value);
        return 1;
    }
    if (code == 31) {
        scratch->z2 = num(in->value);
        return 1;
    }
    if (code == 38 && kind == READ_LWPOLY) {
        scratch->z = num(in->value);
        return 1;
    }
    if (code == 210) {
        scratch->nx = num(in->value);
        return 1;
    }
    if (code == 220) {
        scratch->ny = num(in->value);
        return 1;
    }
    if (code == 230) {
        scratch->nz = num(in->value);
        return 1;
    }
    if (kind == READ_LWPOLY && scratch->vert_open && code == 40) {
        scratch->vsw = num(in->value);
        scratch->have_vsw = 1;
        return 1;
    }
    if (kind == READ_LWPOLY && scratch->vert_open && code == 41) {
        scratch->vew = num(in->value);
        scratch->have_vew = 1;
        return 1;
    }
    if (kind == READ_LWPOLY && code == 43) {
        scratch->const_width = num(in->value);
        return 1;
    }
    if (code == 40) {
        scratch->u0 = num(in->value);
        return 1;
    }
    if (code == 41) {
        if (kind == READ_MTEXT) {
            scratch->mtext_w = num(in->value);
            scratch->have_mtext_w = 1;
            return 1;
        }
        scratch->u1 = num(in->value);
        scratch->sx = scratch->u1;
        scratch->have_sx = 1;
        return 1;
    }
    if (code == 42 && kind != READ_LWPOLY) {
        scratch->u2 = num(in->value);
        scratch->sy = scratch->u2;
        scratch->have_sy = 1;
        return 1;
    }
    if (code == 50) {
        double value = num(in->value);
        if (kind == READ_MTEXT) {
            value *= 180.0 / k_pi;
        }
        scratch->rot = value;
        scratch->u1 = value;
        return 1;
    }
    if (code == 51 && kind == READ_ARC) {
        scratch->u2 = num(in->value);
        return 1;
    }
    if (code == 44) {
        scratch->u3 = num(in->value);
        return 1;
    }
    if (code == 45) {
        scratch->u4 = num(in->value);
        return 1;
    }
    if (code == 70) {
        int flags = atoi(in->value);
        scratch->flags = flags;
        scratch->extra0 = flags;
        scratch->have_cols = 1;
        return 1;
    }
    if (code == 71) {
        scratch->extra1 = atoi(in->value);
        scratch->have_rows = 1;
        if (kind == READ_MTEXT) {
            scratch->mtext_att = scratch->extra1;
        }
        return 1;
    }
    if (code == 72) {
        if (kind == READ_TEXT || kind == READ_ATTRIB) {
            scratch->align_h = atoi(in->value);
        }
        return 1;
    }
    if (code == 73) {
        if (kind == READ_TEXT || kind == READ_ATTRIB) {
            scratch->align_v = atoi(in->value);
        }
        return 1;
    }
    if (code == 1 && kind == READ_MTEXT) {
        mtext_append(scratch->text, &scratch->text_len, (int)sizeof scratch->text, in->value);
        return 1;
    }
    if (code == 3 && kind == READ_MTEXT) {
        mtext_append(scratch->text, &scratch->text_len, (int)sizeof scratch->text, in->value);
        return 1;
    }
    if (code == 2) {
        /* ATTRIB group 2 is the tag. Group 1 is the text that is drawn. */
        if (kind == READ_ATTRIB) {
            return 1;
        }
        copy_str(scratch->text, sizeof scratch->text, in->value);
        scratch->text_len = (int)strlen(scratch->text);
        return 1;
    }
    if ((code == 1 || code == 3) && kind != READ_INSERT) {
        copy_str(scratch->text, sizeof scratch->text, in->value);
        scratch->text_len = (int)strlen(scratch->text);
        return 1;
    }
    return 1;
}

static int read_until_zero(DxfIn *in, UcadDrawing *drawing, Scratch *scratch, int kind)
{
    while (pull(in)) {
        if (in->code == 0) {
            push_pair(in);
            return !in->oom;
        }
        if (!take_group(in, drawing, scratch, kind)) {
            return 0;
        }
    }
    return !in->oom;
}

static void mtext_alignment(int attachment, int *align_h, int *align_v)
{
    if (attachment < 1 || attachment > 9) {
        *align_h = 0;
        *align_v = 0;
        return;
    }
    int col = (attachment - 1) % 3;
    int row = (attachment - 1) / 3;
    *align_h = col;
    *align_v = row == 0 ? 3 : row == 1 ? 2 : 1;
}

static int commit_entity(DxfIn *in, UcadDrawing *drawing, Scratch *scratch, int kind, int source,
                         int block_owned)
{
    if (kind == READ_LWPOLY) {
        flush_vert(in, drawing, scratch);
    }
    if (in->oom) {
        return 0;
    }
    if (scratch->paper) {
        drawing->vert_count = scratch->vert0;
        return 1;
    }
    int ent_kind = UCAD_ENT_LINE;
    if (kind == READ_POINT) {
        ent_kind = UCAD_ENT_POINT;
    } else if (kind == READ_CIRCLE) {
        ent_kind = UCAD_ENT_CIRCLE;
    } else if (kind == READ_ARC) {
        ent_kind = UCAD_ENT_ARC;
    } else if (kind == READ_ELLIPSE) {
        ent_kind = UCAD_ENT_ELLIPSE;
    } else if (kind == READ_LWPOLY || kind == READ_POLY) {
        ent_kind = UCAD_ENT_POLY;
    } else if (kind == READ_TEXT || kind == READ_MTEXT || kind == READ_ATTRIB) {
        ent_kind = UCAD_ENT_TEXT;
    } else if (kind == READ_INSERT) {
        ent_kind = UCAD_ENT_INSERT;
    } else if (kind == READ_XLINE) {
        ent_kind = UCAD_ENT_XLINE;
    } else if (kind == READ_RAY) {
        ent_kind = UCAD_ENT_RAY;
    }
    UcadEntity *entity = add_entity(in, drawing);
    if (!entity) {
        return 0;
    }
    entity->kind = ent_kind;
    entity->layer = scratch->layer;
    entity->color = scratch->color;
    entity->truecolor = scratch->truecolor;
    entity->flags = scratch->flags;
    entity->block_owned = block_owned;
    entity->source = source;
    entity->x = scratch->x;
    entity->y = scratch->y;
    entity->x2 = scratch->x2;
    entity->y2 = scratch->y2;
    entity->z = scratch->z;
    entity->z2 = scratch->z2;
    entity->nx = scratch->nx;
    entity->ny = scratch->ny;
    entity->nz = scratch->nz;
    entity->u0 = scratch->u0;
    entity->u1 = scratch->u1;
    entity->u2 = scratch->u2;
    entity->u3 = scratch->u3;
    entity->u4 = scratch->u4;
    entity->extra0 = scratch->extra0;
    entity->extra1 = scratch->extra1;
    entity->vert0 = scratch->vert0;
    entity->nvert = drawing->vert_count - scratch->vert0;
    apply_stroke(drawing, entity, scratch);
    if (kind == READ_LWPOLY) {
        for (int i = 0; i < entity->nvert; i++) {
            drawing->verts[entity->vert0 + i].z = entity->z;
        }
    }
    if (kind == READ_INSERT) {
        entity->u0 = scratch->have_sx ? scratch->sx : 1.0;
        entity->u1 = scratch->have_sy ? scratch->sy : entity->u0;
        entity->u2 = scratch->rot;
        entity->extra0 = scratch->have_cols ? scratch->extra0 : 1;
        entity->extra1 = scratch->have_rows ? scratch->extra1 : 1;
        entity->text0 = intern(in, drawing, scratch->text);
        if (entity->text0 < 0) {
            return 0;
        }
    } else if (kind == READ_TEXT || kind == READ_MTEXT || kind == READ_ATTRIB) {
        decode_ucodes(scratch->text);
        entity->u0 = scratch->u0;
        entity->u1 = scratch->rot;
        entity->align_h = scratch->align_h;
        entity->align_v = scratch->align_v;
        entity->flags = 0;
        if (kind == READ_MTEXT) {
            mtext_alignment(scratch->mtext_att, &entity->align_h, &entity->align_v);
            entity->flags = UCAD_TEXT_MTEXT;
            entity->u2 = 0.0;
            if (scratch->have_mtext_w && isfinite(scratch->mtext_w) && scratch->mtext_w > 0.0) {
                entity->u2 = scratch->mtext_w;
            }
        } else if (kind == READ_ATTRIB) {
            entity->flags = UCAD_TEXT_ATTRIB;
        }
        entity->text0 = intern(in, drawing, scratch->text);
        if (entity->text0 < 0) {
            return 0;
        }
    } else if (kind == READ_ELLIPSE) {
        entity->u0 = scratch->u0;
        entity->u1 = scratch->u1;
        entity->u2 = scratch->have_sy ? scratch->u2 : 0.0;
    } else if (kind == READ_LINE && scratch->have_label && scratch->label[0]) {
        entity->text0 = intern(in, drawing, scratch->label);
        if (entity->text0 < 0) {
            return 0;
        }
        if (scratch->xdata_n < 1 || !isfinite(entity->u3)) {
            entity->u3 = 0.5;
        }
        if (entity->u3 < 0.0) {
            entity->u3 = 0.0;
        }
        if (entity->u3 > 1.0) {
            entity->u3 = 1.0;
        }
        if (scratch->xdata_n < 2 || !isfinite(entity->u4)) {
            entity->u4 = 0.0;
        }
        if (scratch->xdata_n < 3 || !(entity->u2 > 0.0) || !isfinite(entity->u2)) {
            entity->u2 = 1.0;
        }
    }
    return 1;
}

static int read_simple(DxfIn *in, UcadDrawing *drawing, int kind, int source, int block_owned)
{
    Scratch scratch;
    scratch_init(&scratch, drawing);
    if (!read_until_zero(in, drawing, &scratch, kind)) {
        return 0;
    }
    return commit_entity(in, drawing, &scratch, kind, source, block_owned);
}

static int consume_rest(DxfIn *in)
{
    while (pull(in)) {
        if (in->code == 0) {
            push_pair(in);
            return 1;
        }
    }
    return 1;
}

static int skip_unknown(DxfIn *in, UcadDrawing *drawing)
{
    int paper = 0;
    while (pull(in)) {
        if (in->code == 0) {
            push_pair(in);
            break;
        }
        if (in->code == 67 && atoi(in->value) == 1) {
            paper = 1;
        }
    }
    if (!paper) {
        drawing->skipped++;
    }
    return 1;
}

static int parse_polyline(DxfIn *in, UcadDrawing *drawing, int source, int block_owned)
{
    Scratch scratch;
    scratch_init(&scratch, drawing);
    if (!read_until_zero(in, drawing, &scratch, READ_POLY)) {
        return 0;
    }
    int paper = scratch.paper;
    int vert0 = drawing->vert_count;
    for (;;) {
        if (!pull(in)) {
            break;
        }
        if (in->code == 0 && same_text(in->value, "VERTEX")) {
            double x = 0.0;
            double y = 0.0;
            double z = scratch.z;
            double bulge = 0.0;
            double sw = 0.0;
            double ew = 0.0;
            int have_sw = 0;
            int have_ew = 0;
            int vflags = 0;
            int have_z = 0;
            while (pull(in)) {
                if (in->code == 0) {
                    push_pair(in);
                    break;
                }
                if (in->code == 10) {
                    x = num(in->value);
                } else if (in->code == 20) {
                    y = num(in->value);
                } else if (in->code == 30) {
                    z = num(in->value);
                    have_z = 1;
                } else if (in->code == 40) {
                    sw = num(in->value);
                    have_sw = 1;
                } else if (in->code == 41) {
                    ew = num(in->value);
                    have_ew = 1;
                } else if (in->code == 42) {
                    bulge = num(in->value);
                } else if (in->code == 70) {
                    vflags = atoi(in->value);
                }
            }
            if (!have_z) {
                z = scratch.z;
            }
            if (!have_sw) {
                sw = scratch.u0;
            }
            if (!have_ew) {
                ew = scratch.u1;
            }
            if (!paper && !add_vert(in, drawing, x, y, z, bulge, vflags, sw, ew)) {
                return 0;
            }
            continue;
        }
        if (in->code == 0 && same_text(in->value, "SEQEND")) {
            if (!consume_rest(in)) {
                return 0;
            }
            break;
        }
        push_pair(in);
        break;
    }
    if (paper) {
        drawing->vert_count = vert0;
        return 1;
    }
    scratch.vert0 = vert0;
    scratch.paper = 0;
    return commit_entity(in, drawing, &scratch, READ_POLY, source, block_owned);
}

static int take_style(DxfIn *in, UcadDrawing *drawing, Scratch *scratch)
{
    int code = in->code;
    if (code == 8) {
        scratch->layer = layer_index(in, drawing, in->value);
        return 1;
    }
    if (code == 6) {
        copy_str(scratch->ltype_name, sizeof scratch->ltype_name, in->value);
        scratch->have_ltype = 1;
        return 1;
    }
    if (code == 7) {
        copy_str(scratch->style_name, sizeof scratch->style_name, in->value);
        scratch->have_style = 1;
        return 1;
    }
    if (code == 48) {
        scratch->ltscale = num(in->value);
        scratch->have_ltscale = 1;
        return 1;
    }
    if (code == 370) {
        scratch->weight = atoi(in->value);
        scratch->have_weight = 1;
        return 1;
    }
    if (code == 62) {
        scratch->color = atoi(in->value);
        return 1;
    }
    if (code == 67) {
        scratch->paper = atoi(in->value) == 1;
        return 1;
    }
    if (code == 420) {
        scratch->truecolor = (int)(strtoul(in->value, NULL, 10) & 0xFFFFFFu);
        return 1;
    }
    if (code == 210) {
        scratch->nx = num(in->value);
        return 1;
    }
    if (code == 220) {
        scratch->ny = num(in->value);
        return 1;
    }
    if (code == 230) {
        scratch->nz = num(in->value);
        return 1;
    }
    return 0;
}

static void stamp_entity(UcadDrawing *drawing, UcadEntity *entity, const Scratch *scratch, int source,
                         int block_owned)
{
    entity->layer = scratch->layer;
    entity->color = scratch->color;
    entity->truecolor = scratch->truecolor;
    entity->block_owned = block_owned;
    entity->source = source;
    entity->nx = scratch->nx;
    entity->ny = scratch->ny;
    entity->nz = scratch->nz;
    entity->z = scratch->z;
    apply_stroke(drawing, entity, scratch);
}

static int grow_buf(void **ptr, int *cap, int need, size_t elem)
{
    if (need <= *cap) {
        return 1;
    }
    int next = *cap > 0 ? *cap : 8;
    while (next < need) {
        if (next > 1000000) {
            return 0;
        }
        next *= 2;
    }
    void *memory = realloc(*ptr, (size_t)next * elem);
    if (!memory) {
        return 0;
    }
    *ptr = memory;
    *cap = next;
    return 1;
}

/* Clamped NURBS. Degree is capped at 16. Weight <= 0 is treated as 1. */
static int de_boor(const double *knots, int nknots, const UcadVertex *ctrl, int n, int degree, double u, double *x,
                   double *y)
{
    if (!knots || !ctrl || n < 2 || degree < 1 || degree > 16 || nknots < n + degree + 1) {
        return 0;
    }
    if (u <= knots[degree]) {
        *x = ctrl[0].x;
        *y = ctrl[0].y;
        return 1;
    }
    if (u >= knots[n]) {
        *x = ctrl[n - 1].x;
        *y = ctrl[n - 1].y;
        return 1;
    }
    int span = degree;
    for (int i = degree; i < n; i++) {
        if (u < knots[i + 1] || i == n - 1) {
            span = i;
            break;
        }
    }
    double hx[17];
    double hy[17];
    double hw[17];
    for (int j = 0; j <= degree; j++) {
        int idx = span - degree + j;
        if (idx < 0 || idx >= n) {
            return 0;
        }
        double w = ctrl[idx].sw > 0.0 ? ctrl[idx].sw : 1.0;
        hx[j] = ctrl[idx].x * w;
        hy[j] = ctrl[idx].y * w;
        hw[j] = w;
    }
    for (int r = 1; r <= degree; r++) {
        for (int j = degree; j >= r; j--) {
            int i = span - degree + j;
            double left = knots[i];
            double right = knots[i + degree - r + 1];
            double den = right - left;
            double a = den == 0.0 ? 0.0 : (u - left) / den;
            hx[j] = (1.0 - a) * hx[j - 1] + a * hx[j];
            hy[j] = (1.0 - a) * hy[j - 1] + a * hy[j];
            hw[j] = (1.0 - a) * hw[j - 1] + a * hw[j];
        }
    }
    if (!(fabs(hw[degree]) > 1.0e-18)) {
        return 0;
    }
    *x = hx[degree] / hw[degree];
    *y = hy[degree] / hw[degree];
    return 1;
}

static int commit_block_ref(DxfIn *in, UcadDrawing *drawing, Scratch *scratch, int source, int block_owned)
{
    if (scratch->paper) {
        return 1;
    }
    /* A dimension picture is the anonymous block, already in world space. */
    if (!scratch->text[0]) {
        drawing->skipped++;
        return 1;
    }
    UcadEntity *entity = add_entity(in, drawing);
    if (!entity) {
        return 0;
    }
    entity->kind = UCAD_ENT_INSERT;
    stamp_entity(drawing, entity, scratch, source, block_owned);
    entity->nx = 0.0;
    entity->ny = 0.0;
    entity->nz = 1.0;
    entity->z = 0.0;
    entity->x = 0.0;
    entity->y = 0.0;
    entity->u0 = 1.0;
    entity->u1 = 1.0;
    entity->u2 = 0.0;
    entity->extra0 = 1;
    entity->extra1 = 1;
    entity->text0 = intern(in, drawing, scratch->text);
    return entity->text0 >= 0;
}

static int parse_spline(DxfIn *in, UcadDrawing *drawing, int source, int block_owned)
{
    Scratch scratch;
    scratch_init(&scratch, drawing);
    int degree = 0;
    int flags = 0;
    double *knots = NULL;
    double *weights = NULL;
    double *cx = NULL;
    double *cy = NULL;
    double *cz = NULL;
    double *fx = NULL;
    double *fy = NULL;
    double *fz = NULL;
    int nknots = 0;
    int kcap = 0;
    int nw = 0;
    int wcap = 0;
    int nc = 0;
    int ccap = 0;
    int nf = 0;
    int fcap = 0;
    int open_ctrl = 0;
    int open_fit = 0;
    int ok = 1;
    while (ok && pull(in)) {
        if (in->code == 0) {
            push_pair(in);
            break;
        }
        if (take_style(in, drawing, &scratch)) {
            ok = !in->oom;
            continue;
        }
        double value = num(in->value);
        if (in->code == 70) {
            flags = atoi(in->value);
        } else if (in->code == 71) {
            degree = atoi(in->value);
        } else if (in->code == 40) {
            ok = grow_buf((void **)&knots, &kcap, nknots + 1, sizeof(double));
            if (ok) {
                knots[nknots++] = value;
            }
        } else if (in->code == 41) {
            ok = grow_buf((void **)&weights, &wcap, nw + 1, sizeof(double));
            if (ok) {
                weights[nw++] = value;
            }
        } else if (in->code == 10) {
            ok = grow_buf((void **)&cx, &ccap, nc + 1, sizeof(double));
            int saved = ccap;
            ccap = nc;
            ok = ok && grow_buf((void **)&cy, &ccap, nc + 1, sizeof(double));
            ccap = nc;
            ok = ok && grow_buf((void **)&cz, &ccap, nc + 1, sizeof(double));
            if (saved > ccap) {
                ccap = saved;
            }
            if (ok) {
                cx[nc] = value;
                cy[nc] = 0.0;
                cz[nc] = 0.0;
                nc++;
                open_ctrl = 1;
                open_fit = 0;
            }
        } else if (in->code == 20 && open_ctrl && nc > 0) {
            cy[nc - 1] = value;
        } else if (in->code == 30 && open_ctrl && nc > 0) {
            cz[nc - 1] = value;
        } else if (in->code == 11) {
            ok = grow_buf((void **)&fx, &fcap, nf + 1, sizeof(double));
            int saved = fcap;
            fcap = nf;
            ok = ok && grow_buf((void **)&fy, &fcap, nf + 1, sizeof(double));
            fcap = nf;
            ok = ok && grow_buf((void **)&fz, &fcap, nf + 1, sizeof(double));
            if (saved > fcap) {
                fcap = saved;
            }
            if (ok) {
                fx[nf] = value;
                fy[nf] = 0.0;
                fz[nf] = 0.0;
                nf++;
                open_fit = 1;
                open_ctrl = 0;
            }
        } else if (in->code == 21 && open_fit && nf > 0) {
            fy[nf - 1] = value;
        } else if (in->code == 31 && open_fit && nf > 0) {
            fz[nf - 1] = value;
        }
    }
    if (!ok) {
        in->oom = 1;
    }
    int use_fit = ok && nc < 2 && nf >= 2;
    if (ok && !use_fit && degree < 1 && nknots > nc && nc >= 2) {
        degree = nknots - nc - 1;
    }
    if (ok && !use_fit && degree < 1 && nc >= 2) {
        degree = 1;
    }
    int use_ctrl = ok && !use_fit && nc >= 2 && degree >= 1;
    if (scratch.paper || !ok) {
        free(knots);
        free(weights);
        free(cx);
        free(cy);
        free(cz);
        free(fx);
        free(fy);
        free(fz);
        return ok && !in->oom;
    }
    if (!use_ctrl && !use_fit) {
        drawing->skipped++;
        free(knots);
        free(weights);
        free(cx);
        free(cy);
        free(cz);
        free(fx);
        free(fy);
        free(fz);
        return 1;
    }
    int vert0 = drawing->vert_count;
    if (use_fit) {
        degree = 1;
        for (int i = 0; ok && i < nf; i++) {
            ok = add_vert(in, drawing, fx[i], fy[i], fz[i], 0.0, 0, 0.0, 0.0);
        }
        nknots = 0;
    } else {
        for (int i = 0; ok && i < nc; i++) {
            double w = 0.0;
            if (i < nw && weights[i] > 0.0 && fabs(weights[i] - 1.0) > 1.0e-12) {
                w = weights[i];
            }
            ok = add_vert(in, drawing, cx[i], cy[i], cz[i], 0.0, 0, w, 0.0);
        }
    }
    int knot0 = -1;
    int stored = 0;
    if (ok && use_ctrl && nknots == nc + degree + 1) {
        knot0 = drawing->scalar_count;
        stored = nknots;
        for (int i = 0; ok && i < nknots; i++) {
            ok = add_scalar(in, drawing, knots[i]);
        }
    }
    UcadEntity *entity = ok ? add_entity(in, drawing) : NULL;
    if (ok && !entity) {
        ok = 0;
    }
    if (entity) {
        entity->kind = UCAD_ENT_SPLINE;
        stamp_entity(drawing, entity, &scratch, source, block_owned);
        entity->flags = flags;
        entity->extra0 = degree;
        entity->extra1 = stored;
        entity->text0 = knot0;
        entity->vert0 = vert0;
        entity->nvert = drawing->vert_count - vert0;
    }
    free(knots);
    free(weights);
    free(cx);
    free(cy);
    free(cz);
    free(fx);
    free(fy);
    free(fz);
    return ok && !in->oom;
}

static int hatch_add(DxfIn *in, UcadDrawing *drawing, double x, double y, double bulge, int *pending)
{
    int flags = 0;
    if (pending && *pending) {
        flags = *pending;
        *pending = 0;
    }
    return add_vert(in, drawing, x, y, 0.0, bulge, flags, 0.0, 0.0);
}

static int hatch_join(DxfIn *in, UcadDrawing *drawing, int vert0, double x, double y, double bulge, int *pending)
{
    if (pending && *pending == 0 && drawing->vert_count > vert0) {
        UcadVertex *prev = &drawing->verts[drawing->vert_count - 1];
        if (hypot(prev->x - x, prev->y - y) < 1.0e-8) {
            prev->bulge = bulge;
            return 1;
        }
    }
    return hatch_add(in, drawing, x, y, bulge, pending);
}

static int add_pattern_line(DxfIn *in, UcadDrawing *drawing, UcadPattern pattern);

static int hatch_commit_edge(DxfIn *in, UcadDrawing *drawing, int vert0, int *pending, int edge_type, int edge_ccw,
                             int edge_degree, int have10, int have11, int have40, int have50, int have51, double e10x,
                             double e10y, double e11x, double e11y, double e40, double e50, double e51,
                             const double *sknot, int snk, const UcadVertex *sctrl, int snc)
{
    int ok = 1;
    if (edge_type != 4 && have10) {
        if (edge_type == 1 && have11) {
            ok = hatch_join(in, drawing, vert0, e10x, e10y, 0.0, pending) &&
                 hatch_add(in, drawing, e11x, e11y, 0.0, pending);
        } else if (edge_type == 2 && have40 && have50 && have51 && e40 > 0.0) {
            double a0 = e50 * (k_pi / 180.0);
            double sweep = (e51 - e50) * (k_pi / 180.0);
            if (edge_ccw) {
                if (sweep <= 1.0e-12) {
                    sweep += k_pi * 2.0;
                }
            } else if (sweep >= -1.0e-12) {
                sweep -= k_pi * 2.0;
            }
            double bulge = tan(sweep * 0.25);
            double x0 = e10x + e40 * cos(a0);
            double y0 = e10y + e40 * sin(a0);
            double x1 = e10x + e40 * cos(a0 + sweep);
            double y1 = e10y + e40 * sin(a0 + sweep);
            ok = hatch_join(in, drawing, vert0, x0, y0, bulge, pending) &&
                 hatch_add(in, drawing, x1, y1, 0.0, pending);
        } else if (edge_type == 3 && have11 && have40 && have50 && have51) {
            double sweep = e51 - e50;
            if (edge_ccw) {
                if (sweep <= 1.0e-12) {
                    sweep += k_pi * 2.0;
                }
            } else if (sweep >= -1.0e-12) {
                sweep -= k_pi * 2.0;
            }
            double ratio = e40 > 0.0 ? e40 : 1.0;
            int steps = 24;
            for (int s = 0; ok && s <= steps; s++) {
                double t = e50 + sweep * ((double)s / (double)steps);
                double x = e10x + e11x * cos(t) - e11y * ratio * sin(t);
                double y = e10y + e11y * cos(t) + e11x * ratio * sin(t);
                if (s == steps && drawing->vert_count > vert0) {
                    const UcadVertex *first = NULL;
                    for (int v = drawing->vert_count - 1; v >= vert0; v--) {
                        if (drawing->verts[v].flags & UCAD_VERT_LOOP) {
                            first = &drawing->verts[v];
                            break;
                        }
                    }
                    if (first && hypot(first->x - x, first->y - y) < 1.0e-8) {
                        break;
                    }
                }
                ok = hatch_add(in, drawing, x, y, 0.0, pending);
            }
        }
    } else if (edge_type == 4 && snc >= 2 && sctrl && sknot) {
        int degree = edge_degree;
        if (degree < 1) {
            degree = 1;
        }
        if (degree > snc - 1) {
            degree = snc - 1;
        }
        if (degree > 16) {
            degree = 16;
        }
        double local_knots[84];
        const double *use = sknot;
        int nk = snk;
        if (nk != snc + degree + 1) {
            int m = snc;
            nk = snc + degree + 1;
            if (nk > 84) {
                nk = 84;
            }
            for (int i = 0; i < nk; i++) {
                if (i <= degree) {
                    local_knots[i] = 0.0;
                } else if (i >= m) {
                    local_knots[i] = (double)(m - degree);
                } else {
                    local_knots[i] = (double)(i - degree);
                }
            }
            use = local_knots;
        }
        int steps = 32;
        for (int s = 0; ok && s <= steps; s++) {
            double u0 = use[degree];
            double u1 = use[snc < nk ? snc : nk - 1];
            double u = u0 + (u1 - u0) * ((double)s / (double)steps);
            double x = sctrl[0].x;
            double y = sctrl[0].y;
            if (degree >= 1) {
                de_boor(use, nk, sctrl, snc, degree, u, &x, &y);
            }
            ok = hatch_add(in, drawing, x, y, 0.0, pending);
        }
    }
    return ok;
}

typedef struct CatLine {
    double angle;
    double x, y, dx, dy;
    double dash[4];
    int ndash;
} CatLine;

typedef struct CatPat {
    const char *name;
    const CatLine *lines;
    int n;
} CatPat;

static const CatLine k_ansi31[] = {{45, 0, 0, 0, 0.125, {0}, 0}};
static const CatLine k_ansi32[] = {{45, 0, 0, 0, 0.375, {0}, 0}, {45, 0.176776695, 0, 0, 0.375, {0}, 0}};
static const CatLine k_ansi33[] = {{45, 0, 0, 0, 0.25, {0}, 0},
                                   {45, 0.176776695, 0, 0, 0.25, {0.125, -0.0625}, 2}};
static const CatLine k_ansi34[] = {{45, 0, 0, 0, 0.75, {0}, 0},
                                   {45, 0.176776695, 0, 0, 0.75, {0}, 0},
                                   {45, 0.353553391, 0, 0, 0.75, {0}, 0},
                                   {45, 0.530330086, 0, 0, 0.75, {0}, 0}};
static const CatLine k_ansi35[] = {{45, 0, 0, 0, 0.25, {0}, 0},
                                   {45, 0.176776695, 0, 0, 0.25, {0.3125, -0.0625, 0, -0.0625}, 4}};
static const CatLine k_ansi36[] = {{45, 0, 0, 0.21875, 0.125, {0.3125, -0.0625, 0, -0.0625}, 4}};
static const CatLine k_ansi37[] = {{45, 0, 0, 0, 0.125, {0}, 0}, {135, 0, 0, 0, 0.125, {0}, 0}};
static const CatLine k_ansi38[] = {{45, 0, 0, 0, 0.125, {0}, 0},
                                   {135, 0, 0, 0.25, 0.125, {0.3125, -0.1875}, 2}};
static const CatLine k_linepat[] = {{0, 0, 0, 0, 0.125, {0}, 0}};
static const CatLine k_netpat[] = {{0, 0, 0, 0, 0.125, {0}, 0}, {90, 0, 0, 0, 0.125, {0}, 0}};
static const CatLine k_dotspat[] = {{0, 0, 0, 0.03125, 0.0625, {0, -0.0625}, 2}};

static const CatPat k_catalog[] = {
    {"ANSI31", k_ansi31, 1}, {"ANSI32", k_ansi32, 2}, {"ANSI33", k_ansi33, 2}, {"ANSI34", k_ansi34, 4},
    {"ANSI35", k_ansi35, 2}, {"ANSI36", k_ansi36, 1}, {"ANSI37", k_ansi37, 2}, {"ANSI38", k_ansi38, 2},
    {"LINE", k_linepat, 1},  {"NET", k_netpat, 2},    {"DOTS", k_dotspat, 1},
};

static int catalog_line(DxfIn *in, UcadDrawing *drawing, const CatLine *line, double scale, double hatch_deg,
                        double extra_deg)
{
    double er = extra_deg * (k_pi / 180.0);
    double ec = cos(er);
    double es = sin(er);
    double lr = line->angle * (k_pi / 180.0);
    double dirx = cos(lr);
    double diry = sin(lr);
    double vx = dirx * line->dx + (-diry) * line->dy;
    double vy = diry * line->dx + dirx * line->dy;
    double x0 = line->x * ec - line->y * es;
    double y0 = line->x * es + line->y * ec;
    double ox0 = vx * ec - vy * es;
    double oy0 = vx * es + vy * ec;
    double hr = hatch_deg * (k_pi / 180.0);
    double hc = cos(hr);
    double hs = sin(hr);
    double sc = scale > 1.0e-12 ? scale : 1.0;
    UcadPattern pat;
    memset(&pat, 0, sizeof pat);
    pat.angle = (line->angle + extra_deg + hatch_deg) * (k_pi / 180.0);
    pat.bx = sc * (x0 * hc - y0 * hs);
    pat.by = sc * (x0 * hs + y0 * hc);
    pat.ox = sc * (ox0 * hc - oy0 * hs);
    pat.oy = sc * (ox0 * hs + oy0 * hc);
    pat.dash0 = drawing->scalar_count;
    pat.ndash = 0;
    for (int i = 0; i < line->ndash && i < 4; i++) {
        int at = drawing->scalar_count;
        if (!add_scalar(in, drawing, line->dash[i] * sc)) {
            return 0;
        }
        if (pat.ndash == 0) {
            pat.dash0 = at;
        }
        pat.ndash++;
    }
    return add_pattern_line(in, drawing, pat);
}

/* Named patterns whose lines were not stored on the HATCH. Unknown names stay unpatterned. */
static int catalog_hatch(DxfIn *in, UcadDrawing *drawing, const char *name, double scale, double angle_deg,
                         int doubled)
{
    const CatPat *pat = NULL;
    for (int i = 0; i < (int)(sizeof k_catalog / sizeof k_catalog[0]); i++) {
        if (same_text(k_catalog[i].name, name)) {
            pat = &k_catalog[i];
            break;
        }
    }
    if (!pat) {
        return 0;
    }
    for (int i = 0; i < pat->n; i++) {
        if (!catalog_line(in, drawing, &pat->lines[i], scale, angle_deg, 0.0)) {
            return 0;
        }
        if (doubled && !catalog_line(in, drawing, &pat->lines[i], scale, angle_deg, 90.0)) {
            return 0;
        }
    }
    return 1;
}

static int parse_hatch(DxfIn *in, UcadDrawing *drawing, int source, int block_owned)
{
    enum { HS_TOP = 0, HS_POLY, HS_EDGE, HS_PAT };
    enum { EDGE_KNOTS = 128, EDGE_CTRL = 64 };
    Scratch scratch;
    scratch_init(&scratch, drawing);
    int vert0 = drawing->vert_count;
    int pat0 = drawing->pattern_count;
    int scalar0 = drawing->scalar_count;
    int mode = HS_TOP;
    int solid = 0;
    int pending = 0;
    int poly_header = 0;
    int accept_poly = 0;
    int vert_left = 0;
    int poly_open = 0;
    int edge_open = 0;
    int edge_type = 0;
    int edge_ccw = 1;
    int edge_degree = 3;
    int have10 = 0;
    int have11 = 0;
    int have40 = 0;
    int have50 = 0;
    int have51 = 0;
    int seeds = 0;
    int snk = 0;
    int snc = 0;
    double e10x = 0.0;
    double e10y = 0.0;
    double e11x = 0.0;
    double e11y = 0.0;
    double e40 = 0.0;
    double e50 = 0.0;
    double e51 = 0.0;
    double sknot[EDGE_KNOTS];
    UcadVertex sctrl[EDGE_CTRL];
    int pat_open = 0;
    UcadPattern pat;
    memset(&pat, 0, sizeof pat);
    char name[64];
    name[0] = 0;
    double pat_scale = 1.0;
    double pat_angle = 0.0;
    int pat_double = 0;
    int ok = 1;

    while (ok && pull(in)) {
        if (in->code == 0) {
            push_pair(in);
            break;
        }
        if (seeds > 0 && (in->code == 10 || in->code == 20)) {
            if (in->code == 20) {
                seeds--;
            }
            continue;
        }
        if (take_style(in, drawing, &scratch)) {
            ok = !in->oom;
            continue;
        }
        int code = in->code;
        double value = num(in->value);
        if (mode == HS_TOP && (code == 41 || code == 52 || code == 77)) {
            if (code == 41 && value > 0.0) {
                pat_scale = value;
            } else if (code == 52) {
                pat_angle = value;
            } else if (code == 77) {
                pat_double = atoi(in->value) != 0;
            }
            continue;
        }
        if (code == 2) {
            copy_str(name, sizeof name, in->value);
            if (same_text(name, "SOLID")) {
                solid = 1;
            }
            continue;
        }
        if (code == 70) {
            scratch.flags = atoi(in->value);
            if (scratch.flags & 1) {
                solid = 1;
            }
            continue;
        }
        if (code == 30 && mode == HS_TOP) {
            scratch.z = value;
            continue;
        }
        if (code == 92) {
            edge_open = 0;
            poly_open = 0;
            accept_poly = 0;
            pending = UCAD_VERT_LOOP | UCAD_VERT_CLOSED;
            poly_header = (atoi(in->value) & 2) != 0;
            mode = poly_header ? HS_POLY : HS_EDGE;
            continue;
        }
        if (code == 72 && mode == HS_POLY && poly_header) {
            continue;
        }
        if (code == 73 && mode == HS_POLY && poly_header) {
            if (atoi(in->value)) {
                pending |= UCAD_VERT_CLOSED;
            } else {
                pending &= ~UCAD_VERT_CLOSED;
            }
            continue;
        }
        if (code == 93 && mode == HS_POLY) {
            vert_left = atoi(in->value);
            accept_poly = vert_left > 0;
            continue;
        }
        if (code == 93 && mode == HS_EDGE) {
            continue;
        }
        if (code == 10 && mode == HS_POLY && accept_poly && vert_left > 0) {
            poly_header = 0;
            ok = hatch_add(in, drawing, value, 0.0, 0.0, &pending);
            poly_open = 1;
            vert_left--;
            if (vert_left <= 0) {
                accept_poly = 0;
            }
            continue;
        }
        if (code == 20 && mode == HS_POLY && poly_open && drawing->vert_count > vert0) {
            drawing->verts[drawing->vert_count - 1].y = value;
            continue;
        }
        if (code == 42 && mode == HS_POLY && poly_open && drawing->vert_count > vert0) {
            drawing->verts[drawing->vert_count - 1].bulge = value;
            continue;
        }
        if (code == 72 && !(mode == HS_POLY && poly_header)) {
            if (edge_open) {
                ok = hatch_commit_edge(in, drawing, vert0, &pending, edge_type, edge_ccw, edge_degree, have10, have11,
                                       have40, have50, have51, e10x, e10y, e11x, e11y, e40, e50, e51, sknot, snk,
                                       sctrl, snc);
            }
            mode = HS_EDGE;
            poly_header = 0;
            edge_open = 1;
            edge_type = atoi(in->value);
            edge_ccw = 1;
            edge_degree = 3;
            have10 = have11 = have40 = have50 = have51 = 0;
            snk = 0;
            snc = 0;
            continue;
        }
        if (mode == HS_EDGE && edge_open && edge_type == 4) {
            if (code == 94) {
                edge_degree = atoi(in->value);
            } else if (code == 40 && snk < EDGE_KNOTS) {
                sknot[snk++] = value;
            } else if (code == 10 && snc < EDGE_CTRL) {
                memset(&sctrl[snc], 0, sizeof sctrl[snc]);
                sctrl[snc].x = value;
                snc++;
            } else if (code == 20 && snc > 0) {
                sctrl[snc - 1].y = value;
            } else if (code == 42 && snc > 0) {
                sctrl[snc - 1].sw = value;
            }
            if (code == 10 || code == 20 || code == 40 || code == 42 || code == 94) {
                continue;
            }
        }
        if (mode == HS_EDGE && edge_open && edge_type != 4) {
            if (code == 10) {
                e10x = value;
                have10 = 1;
                continue;
            }
            if (code == 20) {
                e10y = value;
                continue;
            }
            if (code == 11) {
                e11x = value;
                have11 = 1;
                continue;
            }
            if (code == 21) {
                e11y = value;
                continue;
            }
            if (code == 40) {
                e40 = value;
                have40 = 1;
                continue;
            }
            if (code == 50) {
                e50 = value;
                have50 = 1;
                continue;
            }
            if (code == 51) {
                e51 = value;
                have51 = 1;
                continue;
            }
            if (code == 73) {
                edge_ccw = atoi(in->value) != 0;
                continue;
            }
        }
        if (code == 97 || code == 75 || code == 76 || code == 78 || code == 98 || code == 52 || code == 41 ||
            code == 77) {
            if (edge_open) {
                ok = hatch_commit_edge(in, drawing, vert0, &pending, edge_type, edge_ccw, edge_degree, have10, have11,
                                       have40, have50, have51, e10x, e10y, e11x, e11y, e40, e50, e51, sknot, snk,
                                       sctrl, snc);
            }
            edge_open = 0;
            poly_open = 0;
            accept_poly = 0;
            if (code == 78) {
                mode = HS_PAT;
            } else if (code == 98) {
                mode = HS_TOP;
                seeds = atoi(in->value);
            } else {
                mode = HS_TOP;
            }
            if (code == 41 && value > 0.0) {
                pat_scale = value;
            } else if (code == 52) {
                pat_angle = value;
            } else if (code == 77) {
                pat_double = atoi(in->value) != 0;
            }
            continue;
        }
        if (code == 53 && mode == HS_PAT) {
            if (pat_open) {
                ok = add_pattern_line(in, drawing, pat);
            }
            memset(&pat, 0, sizeof pat);
            pat.angle = value * (k_pi / 180.0);
            pat.dash0 = drawing->scalar_count;
            pat_open = 1;
            continue;
        }
        if (mode == HS_PAT && pat_open) {
            if (code == 43) {
                pat.bx = value;
            } else if (code == 44) {
                pat.by = value;
            } else if (code == 45) {
                pat.ox = value;
            } else if (code == 46) {
                pat.oy = value;
            } else if (code == 49) {
                int at = drawing->scalar_count;
                ok = add_scalar(in, drawing, value);
                if (pat.ndash == 0) {
                    pat.dash0 = at;
                }
                pat.ndash++;
            }
        }
    }
    if (pat_open && ok) {
        ok = add_pattern_line(in, drawing, pat);
    }
    if (!ok || in->oom) {
        drawing->vert_count = vert0;
        drawing->pattern_count = pat0;
        drawing->scalar_count = scalar0;
        return 0;
    }
    if (scratch.paper) {
        drawing->vert_count = vert0;
        drawing->pattern_count = pat0;
        drawing->scalar_count = scalar0;
        return 1;
    }
    int nvert = drawing->vert_count - vert0;
    if (nvert < 3) {
        drawing->vert_count = vert0;
        drawing->pattern_count = pat0;
        drawing->scalar_count = scalar0;
        drawing->skipped++;
        return 1;
    }
    if (!solid && drawing->pattern_count == pat0) {
        if (!catalog_hatch(in, drawing, name, pat_scale, pat_angle, pat_double)) {
            drawing->vert_count = vert0;
            drawing->pattern_count = pat0;
            drawing->scalar_count = scalar0;
            if (in->oom) {
                return 0;
            }
            drawing->skipped++;
            return 1;
        }
    }
    UcadEntity *entity = add_entity(in, drawing);
    if (!entity) {
        return 0;
    }
    entity->kind = UCAD_ENT_HATCH;
    stamp_entity(drawing, entity, &scratch, source, block_owned);
    entity->flags = solid ? UCAD_HATCH_SOLID : 0;
    entity->vert0 = vert0;
    entity->nvert = nvert;
    entity->extra0 = pat0;
    entity->extra1 = drawing->pattern_count - pat0;
    return 1;
}

static int add_pattern_line(DxfIn *in, UcadDrawing *drawing, UcadPattern pattern)
{
    if (!grow_to((void **)&drawing->patterns, &drawing->pattern_cap, drawing->pattern_count + 1, DXF_MAX_PATTERNS,
                 sizeof(UcadPattern))) {
        in->oom = 1;
        return 0;
    }
    drawing->patterns[drawing->pattern_count++] = pattern;
    return 1;
}

typedef struct HatchRing {
    double *x;
    double *y;
    int n;
    int cap;
    double area;
    int entity;
    int circle;
    double cx, cy, radius;
} HatchRing;

static void ring_clear(HatchRing *ring)
{
    free(ring->x);
    free(ring->y);
    memset(ring, 0, sizeof *ring);
}

static int ring_push(HatchRing *ring, double x, double y)
{
    if (!isfinite(x) || !isfinite(y)) {
        return 0;
    }
    if (ring->n >= ring->cap) {
        int next = ring->cap > 0 ? ring->cap * 2 : 16;
        double *nx = realloc(ring->x, (size_t)next * sizeof(double));
        double *ny = realloc(ring->y, (size_t)next * sizeof(double));
        if (!nx || !ny) {
            if (nx) {
                ring->x = nx;
            }
            if (ny) {
                ring->y = ny;
            }
            return 0;
        }
        ring->x = nx;
        ring->y = ny;
        ring->cap = next;
    }
    ring->x[ring->n] = x;
    ring->y[ring->n] = y;
    ring->n++;
    return 1;
}

static double ring_area(const HatchRing *ring)
{
    if (!ring || ring->n < 3) {
        return 0.0;
    }
    double area = 0.0;
    for (int i = 0; i < ring->n; i++) {
        int j = (i + 1) % ring->n;
        area += ring->x[i] * ring->y[j] - ring->x[j] * ring->y[i];
    }
    return fabs(area) * 0.5;
}

static int ring_point(const HatchRing *ring, double x, double y)
{
    if (!ring) {
        return 0;
    }
    if (ring->circle) {
        return hypot(x - ring->cx, y - ring->cy) < ring->radius;
    }
    if (ring->n < 3) {
        return 0;
    }
    int inside = 0;
    for (int i = 0; i < ring->n; i++) {
        double x0 = ring->x[i];
        double y0 = ring->y[i];
        double x1 = ring->x[(i + 1) % ring->n];
        double y1 = ring->y[(i + 1) % ring->n];
        if ((y0 > y) == (y1 > y)) {
            continue;
        }
        double den = y1 - y0;
        if (fabs(den) < 1.0e-18) {
            continue;
        }
        double xint = x0 + (y - y0) / den * (x1 - x0);
        if (x < xint) {
            inside = !inside;
        }
    }
    return inside;
}

static int ring_inside(const HatchRing *inner, const HatchRing *outer)
{
    if (!inner || !outer || !(inner->area + 1.0e-8 < outer->area)) {
        return 0;
    }
    if (inner->circle && outer->circle) {
        return hypot(inner->cx - outer->cx, inner->cy - outer->cy) + inner->radius < outer->radius - 1.0e-8;
    }
    if (inner->circle) {
        if (!ring_point(outer, inner->cx, inner->cy)) {
            return 0;
        }
        for (int i = 0; i < 8; i++) {
            double ang = (double)i * (k_pi * 0.25);
            if (!ring_point(outer, inner->cx + inner->radius * cos(ang), inner->cy + inner->radius * sin(ang))) {
                return 0;
            }
        }
        return 1;
    }
    if (inner->n < 3) {
        return 0;
    }
    for (int i = 0; i < inner->n; i++) {
        if (!ring_point(outer, inner->x[i], inner->y[i])) {
            return 0;
        }
    }
    return 1;
}

static int ring_from_entity(const UcadDrawing *drawing, int index, HatchRing *ring)
{
    memset(ring, 0, sizeof *ring);
    if (!drawing || index < 0 || index >= drawing->ent_count) {
        return 0;
    }
    const UcadEntity *entity = &drawing->entities[index];
    if (entity->kind == UCAD_ENT_NONE || entity->block_owned || layer_hidden(drawing, entity->layer)) {
        return 0;
    }
    ring->entity = index;
    if (entity->kind == UCAD_ENT_CIRCLE && entity->u0 > 1.0e-12) {
        double cx = 0.0;
        double cy = 0.0;
        double ex = 0.0;
        double ey = 0.0;
        world_xy(entity, entity->x, entity->y, entity->z, &cx, &cy);
        world_xy(entity, entity->x + entity->u0, entity->y, entity->z, &ex, &ey);
        double radius = hypot(ex - cx, ey - cy);
        if (!(radius > 1.0e-12) || !isfinite(cx) || !isfinite(cy)) {
            return 0;
        }
        ring->circle = 1;
        ring->cx = cx;
        ring->cy = cy;
        ring->radius = radius;
        ring->area = k_pi * radius * radius;
        return 1;
    }
    if (entity->kind != UCAD_ENT_POLY || entity->nvert < 3 || entity->vert0 < 0 ||
        entity->vert0 + entity->nvert > drawing->vert_count) {
        return 0;
    }
    const UcadVertex *verts = drawing->verts + entity->vert0;
    int usable = 0;
    for (int i = 0; i < entity->nvert; i++) {
        if ((verts[i].flags & UCAD_VERT_SPLINE_FRAME) == 0) {
            usable++;
        }
    }
    if (usable < 3) {
        return 0;
    }
    for (int i = 0; i < entity->nvert; i++) {
        if (verts[i].flags & UCAD_VERT_SPLINE_FRAME) {
            continue;
        }
        int j = i + 1;
        while (j < entity->nvert && (verts[j].flags & UCAD_VERT_SPLINE_FRAME)) {
            j++;
        }
        int closed_edge = j >= entity->nvert;
        const UcadVertex *b = closed_edge ? verts : &verts[j];
        if (closed_edge) {
            for (int k = 0; k < entity->nvert; k++) {
                if ((verts[k].flags & UCAD_VERT_SPLINE_FRAME) == 0) {
                    b = &verts[k];
                    break;
                }
            }
        }
        double x0 = 0.0;
        double y0 = 0.0;
        double x1 = 0.0;
        double y1 = 0.0;
        world_xy(entity, verts[i].x, verts[i].y, verts[i].z, &x0, &y0);
        world_xy(entity, b->x, b->y, b->z, &x1, &y1);
        double cx = 0.0;
        double cy = 0.0;
        double radius = 0.0;
        double a0 = 0.0;
        double a1 = 0.0;
        if (fabs(verts[i].bulge) > 1.0e-8 &&
            bulge_info(verts[i].x, verts[i].y, b->x, b->y, verts[i].bulge, &cx, &cy, &radius, &a0, &a1)) {
            int steps = 8;
            for (int s = 0; s < steps; s++) {
                double t = a0 + (a1 - a0) * ((double)s / (double)steps);
                double lx = cx + radius * cos(t);
                double ly = cy + radius * sin(t);
                double wx = 0.0;
                double wy = 0.0;
                world_xy(entity, lx, ly, verts[i].z, &wx, &wy);
                if (!ring_push(ring, wx, wy)) {
                    ring_clear(ring);
                    return 0;
                }
            }
        } else if (!ring_push(ring, x0, y0)) {
            ring_clear(ring);
            return 0;
        }
        if (!closed_edge) {
            i = j - 1;
        }
    }
    if (ring->n >= 2) {
        double dx = ring->x[0] - ring->x[ring->n - 1];
        double dy = ring->y[0] - ring->y[ring->n - 1];
        if (hypot(dx, dy) < 1.0e-8) {
            ring->n--;
        }
    }
    int closed = (entity->flags & UCAD_POLY_CLOSED) != 0;
    if (!closed && ring->n >= 3) {
        double dx = ring->x[0] - ring->x[ring->n - 1];
        double dy = ring->y[0] - ring->y[ring->n - 1];
        double gap = hypot(dx, dy);
        if (gap <= drawing->hatch_gap || gap < 1.0e-8) {
            closed = 1;
        }
    }
    if (!closed || ring->n < 3) {
        ring_clear(ring);
        return 0;
    }
    ring->area = ring_area(ring);
    if (!(ring->area > 1.0e-10)) {
        ring_clear(ring);
        return 0;
    }
    return 1;
}

static int collect_rings(const UcadDrawing *drawing, int selected_only, HatchRing **out, int *nout)
{
    *out = NULL;
    *nout = 0;
    if (!drawing) {
        return 0;
    }
    int cap = 8;
    HatchRing *rings = calloc((size_t)cap, sizeof(HatchRing));
    if (!rings) {
        return -1;
    }
    int n = 0;
    for (int i = 0; i < drawing->ent_count; i++) {
        if (selected_only && !drawing->entities[i].selected) {
            continue;
        }
        HatchRing ring;
        if (!ring_from_entity(drawing, i, &ring)) {
            continue;
        }
        if (n >= cap) {
            int next = cap * 2;
            HatchRing *grown = realloc(rings, (size_t)next * sizeof(HatchRing));
            if (!grown) {
                ring_clear(&ring);
                for (int k = 0; k < n; k++) {
                    ring_clear(&rings[k]);
                }
                free(rings);
                return -1;
            }
            rings = grown;
            cap = next;
        }
        rings[n++] = ring;
    }
    *out = rings;
    *nout = n;
    return 0;
}

static void rings_free(HatchRing *rings, int n)
{
    if (!rings) {
        return;
    }
    for (int i = 0; i < n; i++) {
        ring_clear(&rings[i]);
    }
    free(rings);
}

static int push_hatch_scalar(UcadDrawing *drawing, double value)
{
    if (!isfinite(value)) {
        value = 0.0;
    }
    if (!grow_to((void **)&drawing->scalars, &drawing->scalar_cap, drawing->scalar_count + 1, DXF_MAX_SCALARS,
                 sizeof(double))) {
        return 0;
    }
    drawing->scalars[drawing->scalar_count++] = value;
    return 1;
}

static int push_hatch_pattern(UcadDrawing *drawing, UcadPattern pattern)
{
    if (!grow_to((void **)&drawing->patterns, &drawing->pattern_cap, drawing->pattern_count + 1, DXF_MAX_PATTERNS,
                 sizeof(UcadPattern))) {
        return 0;
    }
    drawing->patterns[drawing->pattern_count++] = pattern;
    return 1;
}

static int push_hatch_family(UcadDrawing *drawing, const CatLine *line, double scale, double hatch_deg)
{
    double lr = line->angle * (k_pi / 180.0);
    double dirx = cos(lr);
    double diry = sin(lr);
    double vx = dirx * line->dx + (-diry) * line->dy;
    double vy = diry * line->dx + dirx * line->dy;
    double hr = hatch_deg * (k_pi / 180.0);
    double hc = cos(hr);
    double hs = sin(hr);
    double sc = scale > 1.0e-12 ? scale : 1.0;
    UcadPattern pat;
    memset(&pat, 0, sizeof pat);
    pat.angle = (line->angle + hatch_deg) * (k_pi / 180.0);
    pat.bx = sc * (line->x * hc - line->y * hs);
    pat.by = sc * (line->x * hs + line->y * hc);
    pat.ox = sc * (vx * hc - vy * hs);
    pat.oy = sc * (vx * hs + vy * hc);
    pat.dash0 = drawing->scalar_count;
    pat.ndash = 0;
    for (int i = 0; i < line->ndash && i < 4; i++) {
        int at = drawing->scalar_count;
        if (!push_hatch_scalar(drawing, line->dash[i] * sc)) {
            return 0;
        }
        if (pat.ndash == 0) {
            pat.dash0 = at;
        }
        pat.ndash++;
    }
    return push_hatch_pattern(drawing, pat);
}

static int push_hatch_loop(UcadDrawing *drawing, const HatchRing *ring)
{
    if (ring->circle) {
        if (!push_vert(drawing, ring->cx + ring->radius, ring->cy) || !push_vert(drawing, ring->cx - ring->radius, ring->cy)) {
            return 0;
        }
        UcadVertex *vert = drawing->verts + drawing->vert_count - 2;
        vert[0].bulge = 1.0;
        vert[0].flags = UCAD_VERT_LOOP | UCAD_VERT_CLOSED;
        vert[1].bulge = 1.0;
        return 1;
    }
    for (int i = 0; i < ring->n; i++) {
        if (!push_vert(drawing, ring->x[i], ring->y[i])) {
            return 0;
        }
        if (i == 0) {
            drawing->verts[drawing->vert_count - 1].flags = UCAD_VERT_LOOP | UCAD_VERT_CLOSED;
        }
    }
    return 1;
}

static int place_new_hatch(UcadDrawing *drawing, int boundary_min, int boundary_max)
{
    int from = drawing->ent_count - 1;
    int dest = from;
    int order = drawing->hatch_order;
    if (order == 1) {
        dest = 0;
    } else if (order == 3 && boundary_min >= 0 && boundary_min < from) {
        dest = boundary_min;
    } else if (order == 4 && boundary_max >= 0) {
        dest = boundary_max + 1;
        if (dest > from) {
            dest = from;
        }
    }
    if (dest == from) {
        return from;
    }
    UcadEntity entity = drawing->entities[from];
    memmove(&drawing->entities[dest + 1], &drawing->entities[dest], (size_t)(from - dest) * sizeof(UcadEntity));
    drawing->entities[dest] = entity;
    return dest;
}

static int emit_hatch_rings(UcadDrawing *drawing, const HatchRing *outer, const int *islands, int nisland,
                            const HatchRing *rings, int *out_index)
{
    int vert0 = drawing->vert_count;
    int pat0 = drawing->pattern_count;
    int scalar0 = drawing->scalar_count;
    int ent0 = drawing->ent_count;
    if (!push_hatch_loop(drawing, outer)) {
        drawing->vert_count = vert0;
        return -1;
    }
    int boundary_min = outer->entity;
    int boundary_max = outer->entity;
    if (drawing->hatch_island) {
        for (int i = 0; i < nisland; i++) {
            const HatchRing *island = &rings[islands[i]];
            if (!push_hatch_loop(drawing, island)) {
                drawing->vert_count = vert0;
                drawing->pattern_count = pat0;
                drawing->scalar_count = scalar0;
                return -1;
            }
            if (island->entity < boundary_min) {
                boundary_min = island->entity;
            }
            if (island->entity > boundary_max) {
                boundary_max = island->entity;
            }
        }
    }
    int solid = same_text(drawing->hatch_pattern, "SOLID");
    if (!solid) {
        const char *name = drawing->hatch_pattern[0] ? drawing->hatch_pattern : "ANSI31";
        const CatPat *pat = NULL;
        for (int i = 0; i < (int)(sizeof k_catalog / sizeof k_catalog[0]); i++) {
            if (same_text(k_catalog[i].name, name)) {
                pat = &k_catalog[i];
                break;
            }
        }
        double scale = drawing->hatch_scale > 0.0 ? drawing->hatch_scale : 1.0;
        double angle = drawing->hatch_angle;
        int ok = 1;
        if (pat) {
            for (int i = 0; ok && i < pat->n; i++) {
                ok = push_hatch_family(drawing, &pat->lines[i], scale, angle);
            }
        } else {
            static const CatLine generic = {0.0, 0.0, 0.0, 0.0, 0.125, {0.0, 0.0, 0.0, 0.0}, 0};
            ok = push_hatch_family(drawing, &generic, scale, angle);
        }
        if (!ok) {
            drawing->vert_count = vert0;
            drawing->pattern_count = pat0;
            drawing->scalar_count = scalar0;
            return -1;
        }
    }
    UcadEntity *entity = new_model_entity(drawing);
    if (!entity) {
        drawing->vert_count = vert0;
        drawing->pattern_count = pat0;
        drawing->scalar_count = scalar0;
        drawing->ent_count = ent0;
        return -1;
    }
    entity->kind = UCAD_ENT_HATCH;
    if (drawing->hatch_bg >= 1 && drawing->hatch_bg <= 255) {
        entity->color = drawing->hatch_bg;
    }
    entity->flags = solid ? UCAD_HATCH_SOLID : 0;
    entity->vert0 = vert0;
    entity->nvert = drawing->vert_count - vert0;
    entity->extra0 = pat0;
    entity->extra1 = solid ? 0 : drawing->pattern_count - pat0;
    int at = place_new_hatch(drawing, boundary_min, boundary_max);
    drawing->modified = 1;
    if (out_index) {
        *out_index = at;
    }
    return 1;
}

int ucad_drawing_hatch_point(UcadDrawing *drawing, double x, double y, int *out_index)
{
    if (out_index) {
        *out_index = -1;
    }
    if (!drawing || !isfinite(x) || !isfinite(y)) {
        return 0;
    }
    HatchRing *rings = NULL;
    int n = 0;
    if (collect_rings(drawing, 0, &rings, &n) < 0) {
        return -1;
    }
    int best = -1;
    for (int i = 0; i < n; i++) {
        if (!ring_point(&rings[i], x, y)) {
            continue;
        }
        if (best < 0 || rings[i].area < rings[best].area - 1.0e-8 ||
            (fabs(rings[i].area - rings[best].area) <= 1.0e-8 && rings[i].entity > rings[best].entity)) {
            best = i;
        }
    }
    if (best < 0) {
        rings_free(rings, n);
        return 0;
    }
    int islands[256];
    int nisland = 0;
    if (drawing->hatch_island) {
        for (int i = 0; i < n && nisland < 256; i++) {
            if (i != best && ring_inside(&rings[i], &rings[best])) {
                islands[nisland++] = i;
            }
        }
    }
    int added = emit_hatch_rings(drawing, &rings[best], islands, nisland, rings, out_index);
    rings_free(rings, n);
    return added < 0 ? -1 : added;
}

int ucad_drawing_hatch_selected(UcadDrawing *drawing, int *out_index)
{
    if (out_index) {
        *out_index = -1;
    }
    if (!drawing) {
        return 0;
    }
    HatchRing *rings = NULL;
    int n = 0;
    if (collect_rings(drawing, 1, &rings, &n) < 0) {
        return -1;
    }
    int *used = calloc((size_t)n, sizeof(int));
    if (n > 0 && !used) {
        rings_free(rings, n);
        return -1;
    }
    int added = 0;
    for (int guard = 0; guard < n; guard++) {
        int outer = -1;
        for (int i = 0; i < n; i++) {
            if (used[i]) {
                continue;
            }
            if (outer < 0 || rings[i].area > rings[outer].area) {
                outer = i;
            }
        }
        if (outer < 0) {
            break;
        }
        int islands[256];
        int nisland = 0;
        if (drawing->hatch_island) {
            for (int i = 0; i < n && nisland < 256; i++) {
                if (i != outer && !used[i] && ring_inside(&rings[i], &rings[outer])) {
                    islands[nisland++] = i;
                }
            }
        }
        int index = -1;
        int one = emit_hatch_rings(drawing, &rings[outer], islands, nisland, rings, &index);
        if (one < 0) {
            free(used);
            rings_free(rings, n);
            return -1;
        }
        added += one;
        if (out_index) {
            *out_index = index;
        }
        used[outer] = 1;
        for (int i = 0; i < nisland; i++) {
            used[islands[i]] = 1;
        }
    }
    free(used);
    rings_free(rings, n);
    return added;
}

static int parse_face(DxfIn *in, UcadDrawing *drawing, int source, int block_owned, int trace)
{
    Scratch scratch;
    scratch_init(&scratch, drawing);
    double px[4] = {0, 0, 0, 0};
    double py[4] = {0, 0, 0, 0};
    double pz[4] = {0, 0, 0, 0};
    int have[4] = {0, 0, 0, 0};
    while (pull(in)) {
        if (in->code == 0) {
            push_pair(in);
            break;
        }
        if (take_style(in, drawing, &scratch)) {
            if (in->oom) {
                return 0;
            }
            continue;
        }
        int tens = in->code / 10;
        int slot = in->code % 10;
        if ((tens < 1 || tens > 3) || slot < 0 || slot > 3) {
            continue;
        }
        double value = num(in->value);
        if (tens == 1) {
            px[slot] = value;
            have[slot] = 1;
        } else if (tens == 2) {
            py[slot] = value;
        } else {
            pz[slot] = value;
        }
    }
    if (scratch.paper) {
        return 1;
    }
    int n = 0;
    if (have[0] && have[1] && have[2]) {
        n = 3;
    }
    if (n == 3 && have[3] && hypot(px[3] - px[2], py[3] - py[2]) > 1.0e-9) {
        n = 4;
    }
    if (n < 3) {
        drawing->skipped++;
        return 1;
    }
    int vert0 = drawing->vert_count;
    for (int i = 0; i < n; i++) {
        if (!add_vert(in, drawing, px[i], py[i], pz[i], 0.0, 0, 0.0, 0.0)) {
            return 0;
        }
    }
    UcadEntity *entity = add_entity(in, drawing);
    if (!entity) {
        return 0;
    }
    entity->kind = trace ? UCAD_ENT_TRACE : UCAD_ENT_SOLID;
    stamp_entity(drawing, entity, &scratch, source, block_owned);
    entity->vert0 = vert0;
    entity->nvert = n;
    return 1;
}

static int parse_leader(DxfIn *in, UcadDrawing *drawing, int source, int block_owned)
{
    Scratch scratch;
    scratch_init(&scratch, drawing);
    int vert0 = drawing->vert_count;
    int open = 0;
    double vx = 0.0;
    double vy = 0.0;
    double vz = 0.0;
    while (pull(in)) {
        if (in->code == 0) {
            push_pair(in);
            break;
        }
        if (take_style(in, drawing, &scratch)) {
            if (in->oom) {
                return 0;
            }
            continue;
        }
        if (in->code == 2) {
            copy_str(scratch.text, sizeof scratch.text, in->value);
            scratch.text_len = (int)strlen(scratch.text);
        } else if (in->code == 10) {
            if (open && !add_vert(in, drawing, vx, vy, vz, 0.0, 0, 0.0, 0.0)) {
                return 0;
            }
            vx = num(in->value);
            vy = 0.0;
            vz = scratch.z;
            open = 1;
        } else if (in->code == 20 && open) {
            vy = num(in->value);
        } else if (in->code == 30 && open) {
            vz = num(in->value);
        }
    }
    if (open && !add_vert(in, drawing, vx, vy, vz, 0.0, 0, 0.0, 0.0)) {
        return 0;
    }
    if (scratch.paper) {
        drawing->vert_count = vert0;
        return 1;
    }
    if (scratch.text[0]) {
        drawing->vert_count = vert0;
        return commit_block_ref(in, drawing, &scratch, source, block_owned);
    }
    if (drawing->vert_count - vert0 < 2) {
        drawing->vert_count = vert0;
        drawing->skipped++;
        return 1;
    }
    scratch.vert0 = vert0;
    scratch.paper = 0;
    scratch.flags = 0;
    return commit_entity(in, drawing, &scratch, READ_POLY, source, block_owned);
}

static int parse_dimension(DxfIn *in, UcadDrawing *drawing, int source, int block_owned)
{
    Scratch scratch;
    scratch_init(&scratch, drawing);
    while (pull(in)) {
        if (in->code == 0) {
            push_pair(in);
            break;
        }
        if (take_style(in, drawing, &scratch)) {
            if (in->oom) {
                return 0;
            }
            continue;
        }
        if (in->code == 2) {
            copy_str(scratch.text, sizeof scratch.text, in->value);
            scratch.text_len = (int)strlen(scratch.text);
        }
    }
    if (scratch.paper) {
        return 1;
    }
    return commit_block_ref(in, drawing, &scratch, source, block_owned);
}

static const char *gdt_word(char letter)
{
    switch (tolower((unsigned char)letter)) {
    case 'a':
        return "STR";
    case 'b':
        return "FLT";
    case 'c':
        return "CIR";
    case 'd':
        return "CYL";
    case 'e':
        return "LPRF";
    case 'f':
        return "SPRF";
    case 'g':
        return "ANG";
    case 'h':
        return "PER";
    case 'i':
        return "PAR";
    case 'j':
        return "POS";
    case 'k':
        return "CON";
    case 'l':
        return "LMC";
    case 'm':
        return "MMC";
    case 'n':
        return "DIA";
    case 'p':
        return "PROJ";
    case 'q':
        return "TRUN";
    case 'r':
        return "RRUN";
    case 's':
        return "RFS";
    case 't':
        return "TAN";
    case 'u':
        return "FREE";
    default:
        return NULL;
    }
}

static void append_word(char *out, int *n, int cap, const char *word)
{
    if (!word) {
        return;
    }
    for (int i = 0; word[i] && *n < cap - 1; i++) {
        out[(*n)++] = word[i];
    }
}

/* Feature-control text becomes ASCII. {\Fgdt;j}%%v0.1 is "POS | 0.1". */
static void tolerance_plain(char *text)
{
    if (!text) {
        return;
    }
    char out[8192];
    int n = 0;
    for (int i = 0; text[i] && n < (int)sizeof out - 1;) {
        if (text[i] == '%' && text[i + 1] == '%' && text[i + 2]) {
            char spec = text[i + 2];
            if (spec == 'v' || spec == 'V') {
                append_word(out, &n, (int)sizeof out, " | ");
                i += 3;
                continue;
            }
            if (spec == 'c' || spec == 'C') {
                append_word(out, &n, (int)sizeof out, "DIA");
                i += 3;
                continue;
            }
            if (spec == 'd' || spec == 'D') {
                append_word(out, &n, (int)sizeof out, " deg");
                i += 3;
                continue;
            }
            if (spec == 'p' || spec == 'P') {
                append_word(out, &n, (int)sizeof out, " +/-");
                i += 3;
                continue;
            }
        }
        int p = i;
        if (text[p] == '{') {
            p++;
        }
        if (text[p] == '\\' && tolower((unsigned char)text[p + 1]) == 'f' &&
            tolower((unsigned char)text[p + 2]) == 'g' && tolower((unsigned char)text[p + 3]) == 'd' &&
            tolower((unsigned char)text[p + 4]) == 't' && text[p + 5] == ';') {
            char letter = text[p + 6];
            int next = p + 7;
            if (text[next] == '}') {
                next++;
            }
            const char *word = gdt_word(letter);
            if (word) {
                append_word(out, &n, (int)sizeof out, word);
            } else if (letter && n < (int)sizeof out - 1) {
                out[n++] = letter;
            }
            i = next;
            continue;
        }
        if (text[i] == '{' || text[i] == '}') {
            i++;
            continue;
        }
        out[n++] = text[i++];
    }
    out[n] = 0;
    copy_str(text, 8192, out);
}

static int parse_mline(DxfIn *in, UcadDrawing *drawing, int source, int block_owned)
{
    Scratch scratch;
    scratch_init(&scratch, drawing);
    char style[256];
    style[0] = 0;
    double scale = 1.0;
    int have_scale = 0;
    int just = 0;
    int mflags = 1;
    int vert0 = drawing->vert_count;
    int open = 0;
    double x = 0.0;
    double y = 0.0;
    double z = 0.0;
    while (pull(in)) {
        if (in->code == 0) {
            push_pair(in);
            break;
        }
        if (take_style(in, drawing, &scratch)) {
            if (in->oom) {
                return 0;
            }
            continue;
        }
        if (in->code == 2) {
            copy_str(style, sizeof style, in->value);
        } else if (in->code == 40) {
            scale = num(in->value);
            have_scale = 1;
        } else if (in->code == 70) {
            just = atoi(in->value);
        } else if (in->code == 71) {
            mflags = atoi(in->value);
        } else if (in->code == 10) {
            if (open && !add_vert(in, drawing, x, y, z, 0.0, 0, 0.0, 0.0)) {
                return 0;
            }
            x = num(in->value);
            y = 0.0;
            z = scratch.z;
            open = 1;
        } else if (in->code == 20 && open) {
            y = num(in->value);
        } else if (in->code == 30 && open) {
            z = num(in->value);
        }
    }
    if (open && !add_vert(in, drawing, x, y, z, 0.0, 0, 0.0, 0.0)) {
        return 0;
    }
    if (scratch.paper) {
        drawing->vert_count = vert0;
        return 1;
    }
    if (drawing->vert_count - vert0 < 2) {
        drawing->vert_count = vert0;
        drawing->skipped++;
        return 1;
    }
    UcadEntity *entity = add_entity(in, drawing);
    if (!entity) {
        return 0;
    }
    entity->kind = UCAD_ENT_MLINE;
    stamp_entity(drawing, entity, &scratch, source, block_owned);
    entity->flags = mflags;
    entity->u0 = have_scale ? scale : 1.0;
    entity->extra1 = just;
    entity->vert0 = vert0;
    entity->nvert = drawing->vert_count - vert0;
    entity->text0 = intern(in, drawing, style);
    if (entity->text0 < 0) {
        return 0;
    }
    return 1;
}

static int leader_close(DxfIn *in, UcadDrawing *drawing, int *line_start, int have_land, double land_x,
                        double land_y, int have_dog, double dog_x, double dog_y, double dogleg_len)
{
    if (!line_start || *line_start < 0) {
        return 1;
    }
    if (drawing->vert_count > *line_start && have_land) {
        UcadVertex *last = &drawing->verts[drawing->vert_count - 1];
        if (hypot(last->x - land_x, last->y - land_y) > 1.0e-9) {
            if (!add_vert(in, drawing, land_x, land_y, last->z, 0.0, 0, 0.0, 0.0)) {
                return 0;
            }
        }
        double dlen = hypot(dog_x, dog_y);
        if (have_dog && fabs(dogleg_len) > 1.0e-12 && dlen > 1.0e-12) {
            if (!add_vert(in, drawing, land_x + dog_x / dlen * dogleg_len, land_y + dog_y / dlen * dogleg_len,
                          last->z, 0.0, 0, 0.0, 0.0)) {
                return 0;
            }
        }
    }
    if (drawing->vert_count > *line_start) {
        drawing->verts[*line_start].flags |= UCAD_VERT_LOOP;
    }
    *line_start = -1;
    return 1;
}

static int parse_mleader(DxfIn *in, UcadDrawing *drawing, int source, int block_owned)
{
    enum { ML_TOP = 0, ML_CTX, ML_TEXT, ML_LEADER, ML_LINE };
    Scratch scratch;
    scratch_init(&scratch, drawing);
    int state = ML_TOP;
    int vert0 = drawing->vert_count;
    int line_start = -1;
    int pt_open = 0;
    double px = 0.0;
    double py = 0.0;
    double pz = 0.0;
    double height = 0.0;
    int have_height = 0;
    double arrow = 0.0;
    double insert_x = 0.0;
    double insert_y = 0.0;
    int have_insert = 0;
    double dir_x = 1.0;
    double dir_y = 0.0;
    int have_dir = 0;
    double rot = 0.0;
    int have_rot = 0;
    double land_x = 0.0;
    double land_y = 0.0;
    int have_land = 0;
    double dog_x = 1.0;
    double dog_y = 0.0;
    int have_dog = 0;
    double dogleg_len = 0.0;
    while (pull(in)) {
        if (in->code == 0) {
            push_pair(in);
            break;
        }
        if (take_style(in, drawing, &scratch)) {
            if (in->oom) {
                return 0;
            }
            continue;
        }
        if (in->code == 300 && same_text(in->value, "CONTEXT_DATA{")) {
            state = ML_CTX;
            continue;
        }
        if (in->code == 301) {
            state = ML_TOP;
            continue;
        }
        if (in->code == 302 && same_text(in->value, "LEADER{")) {
            if (!leader_close(in, drawing, &line_start, have_land, land_x, land_y, have_dog, dog_x, dog_y,
                              dogleg_len)) {
                return 0;
            }
            state = ML_LEADER;
            have_land = 0;
            have_dog = 0;
            dogleg_len = 0.0;
            continue;
        }
        if (in->code == 303) {
            if (pt_open && !add_vert(in, drawing, px, py, pz, 0.0, 0, 0.0, 0.0)) {
                return 0;
            }
            pt_open = 0;
            if (!leader_close(in, drawing, &line_start, have_land, land_x, land_y, have_dog, dog_x, dog_y,
                              dogleg_len)) {
                return 0;
            }
            state = ML_CTX;
            continue;
        }
        if (in->code == 304 && same_text(in->value, "LEADER_LINE{")) {
            if (pt_open && !add_vert(in, drawing, px, py, pz, 0.0, 0, 0.0, 0.0)) {
                return 0;
            }
            pt_open = 0;
            if (!leader_close(in, drawing, &line_start, have_land, land_x, land_y, have_dog, dog_x, dog_y,
                              dogleg_len)) {
                return 0;
            }
            state = ML_LINE;
            line_start = drawing->vert_count;
            continue;
        }
        if (in->code == 305) {
            if (pt_open && !add_vert(in, drawing, px, py, pz, 0.0, 0, 0.0, 0.0)) {
                return 0;
            }
            pt_open = 0;
            if (!leader_close(in, drawing, &line_start, have_land, land_x, land_y, have_dog, dog_x, dog_y,
                              dogleg_len)) {
                return 0;
            }
            state = ML_LEADER;
            continue;
        }
        if (in->code == 304) {
            mtext_append(scratch.text, &scratch.text_len, (int)sizeof scratch.text, in->value);
            if (state == ML_CTX) {
                state = ML_TEXT;
            }
            continue;
        }
        if (state == ML_CTX || state == ML_TEXT) {
            if (in->code == 41 && !have_height) {
                height = num(in->value);
                have_height = 1;
            } else if (in->code == 140) {
                arrow = num(in->value);
            } else if (in->code == 290 && atoi(in->value) == 1 && state == ML_CTX) {
                state = ML_TEXT;
            } else if (in->code == 12) {
                insert_x = num(in->value);
            } else if (in->code == 22) {
                insert_y = num(in->value);
                have_insert = 1;
            } else if (in->code == 13) {
                dir_x = num(in->value);
            } else if (in->code == 23) {
                dir_y = num(in->value);
                have_dir = 1;
            } else if (in->code == 42 && state == ML_TEXT) {
                rot = num(in->value);
                have_rot = 1;
            }
            continue;
        }
        if (state == ML_LEADER) {
            if (in->code == 10) {
                land_x = num(in->value);
            } else if (in->code == 20) {
                land_y = num(in->value);
                have_land = 1;
            } else if (in->code == 11) {
                dog_x = num(in->value);
            } else if (in->code == 21) {
                dog_y = num(in->value);
                have_dog = 1;
            } else if (in->code == 40) {
                dogleg_len = num(in->value);
            }
            continue;
        }
        if (state == ML_LINE) {
            if (in->code == 10) {
                if (pt_open && !add_vert(in, drawing, px, py, pz, 0.0, 0, 0.0, 0.0)) {
                    return 0;
                }
                px = num(in->value);
                py = 0.0;
                pz = 0.0;
                pt_open = 1;
            } else if (in->code == 20 && pt_open) {
                py = num(in->value);
            } else if (in->code == 30 && pt_open) {
                pz = num(in->value);
            }
        }
    }
    if (pt_open && !add_vert(in, drawing, px, py, pz, 0.0, 0, 0.0, 0.0)) {
        return 0;
    }
    if (!leader_close(in, drawing, &line_start, have_land, land_x, land_y, have_dog, dog_x, dog_y, dogleg_len)) {
        return 0;
    }
    if (scratch.paper) {
        drawing->vert_count = vert0;
        return 1;
    }
    int nvert = drawing->vert_count - vert0;
    if (nvert < 2 && !scratch.text[0]) {
        drawing->vert_count = vert0;
        drawing->skipped++;
        return 1;
    }
    if (!have_height || !(height > 0.0)) {
        double sc = drawing->dimscale == 0.0 ? 1.0 : drawing->dimscale;
        height = drawing->dimtxt > 0.0 ? drawing->dimtxt * sc : 1.0;
    }
    double angle = 0.0;
    if (have_dir && hypot(dir_x, dir_y) > 1.0e-12) {
        angle = atan2(dir_y, dir_x) * (180.0 / k_pi);
    } else if (have_rot) {
        angle = rot * (180.0 / k_pi);
    }
    UcadEntity *entity = add_entity(in, drawing);
    if (!entity) {
        return 0;
    }
    entity->kind = UCAD_ENT_MLEADER;
    stamp_entity(drawing, entity, &scratch, source, block_owned);
    entity->vert0 = vert0;
    entity->nvert = nvert;
    entity->x = have_insert ? insert_x : 0.0;
    entity->y = have_insert ? insert_y : 0.0;
    entity->u0 = height;
    entity->u1 = angle;
    entity->u2 = arrow;
    entity->text0 = -1;
    if (scratch.text[0]) {
        entity->text0 = intern(in, drawing, scratch.text);
        if (entity->text0 < 0) {
            return 0;
        }
    }
    return 1;
}

static int parse_wipeout(DxfIn *in, UcadDrawing *drawing, int source, int block_owned)
{
    Scratch scratch;
    scratch_init(&scratch, drawing);
    int vert0 = drawing->vert_count;
    double ix = 0.0;
    double iy = 0.0;
    double ux = 0.0;
    double uy = 0.0;
    double vx = 0.0;
    double vy = 0.0;
    double sizex = 0.0;
    double sizey = 0.0;
    int clip_on = 1;
    int clip_type = 1;
    int open = 0;
    double px = 0.0;
    double py = 0.0;
    while (pull(in)) {
        if (in->code == 0) {
            push_pair(in);
            break;
        }
        if (take_style(in, drawing, &scratch)) {
            if (in->oom) {
                return 0;
            }
            continue;
        }
        if (in->code == 10) {
            ix = num(in->value);
        } else if (in->code == 20) {
            iy = num(in->value);
        } else if (in->code == 11) {
            ux = num(in->value);
        } else if (in->code == 21) {
            uy = num(in->value);
        } else if (in->code == 12) {
            vx = num(in->value);
        } else if (in->code == 22) {
            vy = num(in->value);
        } else if (in->code == 13) {
            sizex = num(in->value);
        } else if (in->code == 23) {
            sizey = num(in->value);
        } else if (in->code == 280) {
            clip_on = atoi(in->value) != 0;
        } else if (in->code == 71) {
            clip_type = atoi(in->value);
        } else if (in->code == 14) {
            if (open && !add_vert(in, drawing, px, py, 0.0, 0.0, 0, 0.0, 0.0)) {
                return 0;
            }
            px = num(in->value);
            py = 0.0;
            open = 1;
        } else if (in->code == 24 && open) {
            py = num(in->value);
        }
    }
    if (open && !add_vert(in, drawing, px, py, 0.0, 0.0, 0, 0.0, 0.0)) {
        return 0;
    }
    if (scratch.paper) {
        drawing->vert_count = vert0;
        return 1;
    }
    int n = drawing->vert_count - vert0;
    if (!clip_on || n < 2) {
        drawing->vert_count = vert0;
        if (sizex != 0.0 || sizey != 0.0) {
            if (!add_vert(in, drawing, 0.0, 0.0, 0.0, 0.0, 0, 0.0, 0.0) ||
                !add_vert(in, drawing, sizex, 0.0, 0.0, 0.0, 0, 0.0, 0.0) ||
                !add_vert(in, drawing, sizex, sizey, 0.0, 0.0, 0, 0.0, 0.0) ||
                !add_vert(in, drawing, 0.0, sizey, 0.0, 0.0, 0, 0.0, 0.0)) {
                return 0;
            }
            n = 4;
            clip_type = 2;
        }
    }
    if (clip_type == 1 && n == 2) {
        double x0 = drawing->verts[vert0].x;
        double y0 = drawing->verts[vert0].y;
        double x1 = drawing->verts[vert0 + 1].x;
        double y1 = drawing->verts[vert0 + 1].y;
        drawing->vert_count = vert0;
        if (!add_vert(in, drawing, x0, y0, 0.0, 0.0, 0, 0.0, 0.0) ||
            !add_vert(in, drawing, x1, y0, 0.0, 0.0, 0, 0.0, 0.0) ||
            !add_vert(in, drawing, x1, y1, 0.0, 0.0, 0, 0.0, 0.0) ||
            !add_vert(in, drawing, x0, y1, 0.0, 0.0, 0, 0.0, 0.0)) {
            return 0;
        }
        n = 4;
    }
    if (hypot(ux, uy) < 1.0e-15 && hypot(vx, vy) < 1.0e-15) {
        ux = 1.0;
        vy = 1.0;
    }
    for (int i = 0; i < n; i++) {
        UcadVertex *vert = &drawing->verts[vert0 + i];
        double pxw = vert->x;
        double pyw = vert->y;
        vert->x = ix + pxw * ux + pyw * vx;
        vert->y = iy + pxw * uy + pyw * vy;
        vert->z = 0.0;
    }
    if (n >= 2 && hypot(drawing->verts[vert0].x - drawing->verts[vert0 + n - 1].x,
                        drawing->verts[vert0].y - drawing->verts[vert0 + n - 1].y) < 1.0e-9) {
        n--;
        drawing->vert_count = vert0 + n;
    }
    if (n < 3) {
        drawing->vert_count = vert0;
        drawing->skipped++;
        return 1;
    }
    if (drawing->vert_count > vert0) {
        drawing->verts[vert0].flags |= UCAD_VERT_CLOSED;
    }
    UcadEntity *entity = add_entity(in, drawing);
    if (!entity) {
        return 0;
    }
    entity->kind = UCAD_ENT_WIPEOUT;
    stamp_entity(drawing, entity, &scratch, source, block_owned);
    entity->vert0 = vert0;
    entity->nvert = n;
    return 1;
}

static int parse_tolerance(DxfIn *in, UcadDrawing *drawing, int source, int block_owned)
{
    Scratch scratch;
    scratch_init(&scratch, drawing);
    double dir_x = 1.0;
    double dir_y = 0.0;
    while (pull(in)) {
        if (in->code == 0) {
            push_pair(in);
            break;
        }
        if (take_style(in, drawing, &scratch)) {
            if (in->oom) {
                return 0;
            }
            continue;
        }
        if (in->code == 1 || (in->code == 3 && !scratch.text[0])) {
            copy_str(scratch.text, sizeof scratch.text, in->value);
            scratch.text_len = (int)strlen(scratch.text);
        } else if (in->code == 10) {
            scratch.x = num(in->value);
        } else if (in->code == 20) {
            scratch.y = num(in->value);
        } else if (in->code == 30) {
            scratch.z = num(in->value);
        } else if (in->code == 11) {
            dir_x = num(in->value);
        } else if (in->code == 21) {
            dir_y = num(in->value);
        }
    }
    if (scratch.paper) {
        return 1;
    }
    if (!scratch.text[0]) {
        drawing->skipped++;
        return 1;
    }
    decode_ucodes(scratch.text);
    tolerance_plain(scratch.text);
    if (!scratch.text[0]) {
        drawing->skipped++;
        return 1;
    }
    double sc = drawing->dimscale == 0.0 ? 1.0 : drawing->dimscale;
    double height = drawing->dimtxt > 0.0 ? drawing->dimtxt * sc : 0.18;
    double angle = 0.0;
    if (hypot(dir_x, dir_y) > 1.0e-12) {
        angle = atan2(dir_y, dir_x) * (180.0 / k_pi);
    }
    UcadEntity *entity = add_entity(in, drawing);
    if (!entity) {
        return 0;
    }
    entity->kind = UCAD_ENT_TOLERANCE;
    stamp_entity(drawing, entity, &scratch, source, block_owned);
    entity->x = scratch.x;
    entity->y = scratch.y;
    entity->z = scratch.z;
    entity->u0 = height;
    entity->u1 = angle;
    entity->text0 = intern(in, drawing, scratch.text);
    if (entity->text0 < 0) {
        return 0;
    }
    return 1;
}

static int handle_entity(DxfIn *in, UcadDrawing *drawing, int source, int block_owned)
{
    char type[64];
    copy_str(type, sizeof type, in->value);
    if (same_text(type, "LINE")) {
        return read_simple(in, drawing, READ_LINE, source, block_owned);
    }
    if (same_text(type, "POINT")) {
        return read_simple(in, drawing, READ_POINT, source, block_owned);
    }
    if (same_text(type, "CIRCLE")) {
        return read_simple(in, drawing, READ_CIRCLE, source, block_owned);
    }
    if (same_text(type, "ARC")) {
        return read_simple(in, drawing, READ_ARC, source, block_owned);
    }
    if (same_text(type, "ELLIPSE")) {
        return read_simple(in, drawing, READ_ELLIPSE, source, block_owned);
    }
    if (same_text(type, "LWPOLYLINE")) {
        return read_simple(in, drawing, READ_LWPOLY, source, block_owned);
    }
    if (same_text(type, "POLYLINE")) {
        return parse_polyline(in, drawing, source, block_owned);
    }
    if (same_text(type, "TEXT")) {
        return read_simple(in, drawing, READ_TEXT, source, block_owned);
    }
    if (same_text(type, "MTEXT")) {
        return read_simple(in, drawing, READ_MTEXT, source, block_owned);
    }
    if (same_text(type, "INSERT")) {
        return read_simple(in, drawing, READ_INSERT, source, block_owned);
    }
    if (same_text(type, "ATTRIB")) {
        return read_simple(in, drawing, READ_ATTRIB, source, block_owned);
    }
    if (same_text(type, "ATTDEF")) {
        return consume_rest(in);
    }
    if (same_text(type, "XLINE")) {
        return read_simple(in, drawing, READ_XLINE, source, block_owned);
    }
    if (same_text(type, "RAY")) {
        return read_simple(in, drawing, READ_RAY, source, block_owned);
    }
    if (same_text(type, "SPLINE")) {
        return parse_spline(in, drawing, source, block_owned);
    }
    if (same_text(type, "HATCH")) {
        return parse_hatch(in, drawing, source, block_owned);
    }
    if (same_text(type, "DIMENSION")) {
        return parse_dimension(in, drawing, source, block_owned);
    }
    if (same_text(type, "LEADER")) {
        return parse_leader(in, drawing, source, block_owned);
    }
    if (same_text(type, "SOLID")) {
        return parse_face(in, drawing, source, block_owned, 0);
    }
    if (same_text(type, "TRACE")) {
        return parse_face(in, drawing, source, block_owned, 1);
    }
    if (same_text(type, "MLINE")) {
        return parse_mline(in, drawing, source, block_owned);
    }
    if (same_text(type, "MULTILEADER") || same_text(type, "MLEADER")) {
        return parse_mleader(in, drawing, source, block_owned);
    }
    if (same_text(type, "WIPEOUT")) {
        return parse_wipeout(in, drawing, source, block_owned);
    }
    if (same_text(type, "TOLERANCE")) {
        return parse_tolerance(in, drawing, source, block_owned);
    }
    if (same_text(type, "VERTEX") || same_text(type, "SEQEND") || same_text(type, "ENDBLK")) {
        return consume_rest(in);
    }
    return skip_unknown(in, drawing);
}

static int skip_entity_tree(DxfIn *in)
{
    int polyline = same_text(in->value, "POLYLINE");
    if (!consume_rest(in)) {
        return 0;
    }
    if (!polyline) {
        return 1;
    }
    for (;;) {
        if (!pull(in)) {
            return 1;
        }
        if (in->code == 0 && same_text(in->value, "VERTEX")) {
            if (!consume_rest(in)) {
                return 0;
            }
            continue;
        }
        if (in->code == 0 && same_text(in->value, "SEQEND")) {
            return consume_rest(in);
        }
        push_pair(in);
        return 1;
    }
}

static int skip_until(DxfIn *in, const char *marker)
{
    while (pull(in)) {
        if (in->code == 0 && same_text(in->value, marker)) {
            return 1;
        }
    }
    return 1;
}

static int parse_layers(DxfIn *in, UcadDrawing *drawing)
{
    while (pull(in)) {
        if (in->code == 0 && same_text(in->value, "ENDTAB")) {
            return 1;
        }
        if (in->code != 0 || !same_text(in->value, "LAYER")) {
            if (in->code == 0 && !consume_rest(in)) {
                return 0;
            }
            continue;
        }
        char name[256];
        name[0] = 0;
        char ltype_name[256];
        ltype_name[0] = 0;
        int color = 7;
        int off = 0;
        int frozen = 0;
        int lineweight = -3;
        while (pull(in)) {
            if (in->code == 0) {
                push_pair(in);
                break;
            }
            if (in->code == 2) {
                copy_str(name, sizeof name, in->value);
            } else if (in->code == 6) {
                copy_str(ltype_name, sizeof ltype_name, in->value);
            } else if (in->code == 62) {
                int value = atoi(in->value);
                if (value < 0) {
                    off = 1;
                    value = -value;
                }
                color = value;
            } else if (in->code == 70 && (atoi(in->value) & 1)) {
                frozen = 1;
            } else if (in->code == 370) {
                lineweight = atoi(in->value);
            }
        }
        if (!name[0]) {
            continue;
        }
        int index = find_layer(drawing, name);
        UcadLayer *layer = NULL;
        if (index >= 0) {
            layer = &drawing->layers[index];
        } else {
            index = layer_index(in, drawing, name);
            if (in->oom) {
                return 0;
            }
            layer = &drawing->layers[index];
        }
        layer->color = color > 0 ? color : 7;
        layer->off = off;
        layer->frozen = frozen;
        layer->lineweight = lineweight;
        copy_str(layer->ltype_name, sizeof layer->ltype_name, ltype_name);
    }
    return 1;
}

static int add_ltype(DxfIn *in, UcadDrawing *drawing, const char *name, int dash0, int ndash)
{
    if (!name || !name[0]) {
        return 1;
    }
    int index = find_ltype(drawing, name);
    UcadLtype *ltype = NULL;
    if (index >= 0) {
        ltype = &drawing->ltypes[index];
    } else {
        if (!grow_to((void **)&drawing->ltypes, &drawing->ltype_cap, drawing->ltype_count + 1, DXF_MAX_LTYPES,
                     sizeof(UcadLtype))) {
            in->oom = 1;
            return 0;
        }
        ltype = &drawing->ltypes[drawing->ltype_count++];
        memset(ltype, 0, sizeof *ltype);
        copy_str(ltype->name, sizeof ltype->name, name);
    }
    ltype->dash0 = dash0;
    ltype->ndash = ndash;
    return 1;
}

static int parse_ltypes(DxfIn *in, UcadDrawing *drawing)
{
    while (pull(in)) {
        if (in->code == 0 && same_text(in->value, "ENDTAB")) {
            return 1;
        }
        if (in->code != 0 || !same_text(in->value, "LTYPE")) {
            if (in->code == 0 && !consume_rest(in)) {
                return 0;
            }
            continue;
        }
        char name[256];
        name[0] = 0;
        int dash0 = drawing->scalar_count;
        int ndash = 0;
        while (pull(in)) {
            if (in->code == 0) {
                push_pair(in);
                break;
            }
            if (in->code == 2 && !name[0]) {
                copy_str(name, sizeof name, in->value);
            } else if (in->code == 49) {
                if (!add_scalar(in, drawing, num(in->value))) {
                    return 0;
                }
                ndash++;
            }
        }
        if (!add_ltype(in, drawing, name, dash0, ndash)) {
            return 0;
        }
    }
    return 1;
}

static int add_style(DxfIn *in, UcadDrawing *drawing, const char *name, double height, double width,
                     double oblique)
{
    if (!name || !name[0]) {
        return 1;
    }
    if (!(width > 0.0)) {
        width = 1.0;
    }
    int index = find_style(drawing, name);
    UcadStyle *style = NULL;
    if (index >= 0) {
        style = &drawing->styles[index];
    } else {
        if (!grow_to((void **)&drawing->styles, &drawing->style_cap, drawing->style_count + 1, DXF_MAX_STYLES,
                     sizeof(UcadStyle))) {
            in->oom = 1;
            return 0;
        }
        style = &drawing->styles[drawing->style_count++];
        memset(style, 0, sizeof *style);
        copy_str(style->name, sizeof style->name, name);
    }
    style->height = height;
    style->width = width;
    style->oblique = oblique;
    return 1;
}

static int parse_styles(DxfIn *in, UcadDrawing *drawing)
{
    while (pull(in)) {
        if (in->code == 0 && same_text(in->value, "ENDTAB")) {
            return 1;
        }
        if (in->code != 0 || !same_text(in->value, "STYLE")) {
            if (in->code == 0 && !consume_rest(in)) {
                return 0;
            }
            continue;
        }
        char name[256];
        name[0] = 0;
        double height = 0.0;
        double width = 1.0;
        double oblique = 0.0;
        int saw_width = 0;
        while (pull(in)) {
            if (in->code == 0) {
                push_pair(in);
                break;
            }
            if (in->code == 2 && !name[0]) {
                copy_str(name, sizeof name, in->value);
            } else if (in->code == 40) {
                height = num(in->value);
            } else if (in->code == 41) {
                width = num(in->value);
                saw_width = 1;
            } else if (in->code == 50) {
                oblique = num(in->value);
            }
        }
        if (!saw_width) {
            width = 1.0;
        }
        if (!add_style(in, drawing, name, height, width, oblique)) {
            return 0;
        }
    }
    return 1;
}

static int parse_tables(DxfIn *in, UcadDrawing *drawing)
{
    while (pull(in)) {
        if (in->code == 0 && same_text(in->value, "ENDSEC")) {
            return 1;
        }
        if (in->code == 0 && same_text(in->value, "EOF")) {
            push_pair(in);
            return 1;
        }
        if (in->code != 0 || !same_text(in->value, "TABLE")) {
            continue;
        }
        char table[64];
        table[0] = 0;
        while (pull(in)) {
            if (in->code == 2 && !table[0]) {
                copy_str(table, sizeof table, in->value);
            } else if (in->code == 0) {
                push_pair(in);
                break;
            }
        }
        if (same_text(table, "LAYER")) {
            if (!parse_layers(in, drawing)) {
                return 0;
            }
        } else if (same_text(table, "LTYPE")) {
            if (!parse_ltypes(in, drawing)) {
                return 0;
            }
        } else if (same_text(table, "STYLE")) {
            if (!parse_styles(in, drawing)) {
                return 0;
            }
        } else if (!skip_until(in, "ENDTAB")) {
            return 0;
        }
    }
    return 1;
}

static int parse_entities(DxfIn *in, UcadDrawing *drawing, int source, int block_owned)
{
    while (pull(in)) {
        if (in->code == 0 && (same_text(in->value, "ENDSEC") || same_text(in->value, "ENDBLK"))) {
            return 1;
        }
        if (in->code == 0 && same_text(in->value, "EOF")) {
            push_pair(in);
            return 1;
        }
        if (in->code == 0) {
            if (!handle_entity(in, drawing, source, block_owned)) {
                return 0;
            }
        }
    }
    return 1;
}

static int parse_block(DxfIn *in, UcadDrawing *drawing)
{
    char name[256];
    name[0] = 0;
    double base_x = 0.0;
    double base_y = 0.0;
    while (pull(in)) {
        if (in->code == 0) {
            push_pair(in);
            break;
        }
        if (in->code == 2 || in->code == 3) {
            if (!name[0] || in->code == 2) {
                copy_str(name, sizeof name, in->value);
            }
        } else if (in->code == 10) {
            base_x = num(in->value);
        } else if (in->code == 20) {
            base_y = num(in->value);
        }
    }
    int model = same_text(name, "*MODEL_SPACE");
    int paper = same_text(name, "*PAPER_SPACE");
    int ent0 = drawing->ent_count;
    if (paper) {
        for (;;) {
            if (!pull(in)) {
                break;
            }
            if (in->code == 0 && same_text(in->value, "ENDBLK")) {
                return consume_rest(in);
            }
            if (in->code == 0 && same_text(in->value, "ENDSEC")) {
                push_pair(in);
                return 1;
            }
            if (in->code == 0 && !skip_entity_tree(in)) {
                return 0;
            }
        }
        return 1;
    }
    if (!parse_entities(in, drawing, model ? 2 : 0, model ? 0 : 1)) {
        return 0;
    }
    /* parse_entities consumed ENDBLK's type. The body still has to be read. */
    if (!consume_rest(in)) {
        return 0;
    }
    if (model || !name[0]) {
        return 1;
    }
    if (!grow_to((void **)&drawing->blocks, &drawing->block_cap, drawing->block_count + 1, DXF_MAX_BLOCKS,
                 sizeof(UcadBlock))) {
        in->oom = 1;
        return 0;
    }
    UcadBlock *block = &drawing->blocks[drawing->block_count++];
    memset(block, 0, sizeof *block);
    copy_str(block->name, sizeof block->name, name);
    block->base_x = base_x;
    block->base_y = base_y;
    block->ent0 = ent0;
    block->nent = drawing->ent_count - ent0;
    return 1;
}

static int parse_blocks(DxfIn *in, UcadDrawing *drawing)
{
    while (pull(in)) {
        if (in->code == 0 && same_text(in->value, "ENDSEC")) {
            return 1;
        }
        if (in->code == 0 && same_text(in->value, "EOF")) {
            push_pair(in);
            return 1;
        }
        if (in->code == 0 && same_text(in->value, "BLOCK")) {
            if (!parse_block(in, drawing)) {
                return 0;
            }
        } else if (in->code == 0 && !consume_rest(in)) {
            return 0;
        }
    }
    return 1;
}

static int parse_header(DxfIn *in, UcadDrawing *drawing)
{
    char name[64];
    name[0] = 0;
    while (pull(in)) {
        if (in->code == 0 && same_text(in->value, "ENDSEC")) {
            return 1;
        }
        if (in->code == 0 && same_text(in->value, "EOF")) {
            push_pair(in);
            return 1;
        }
        if (in->code == 9) {
            copy_str(name, sizeof name, in->value);
            continue;
        }
        if (same_text(name, "$PDMODE") && in->code == 70) {
            drawing->pdmode = atoi(in->value);
        } else if (same_text(name, "$PDSIZE") && in->code == 40) {
            drawing->pdsize = num(in->value);
        } else if (same_text(name, "$LTSCALE") && in->code == 40) {
            drawing->ltscale = num(in->value);
        } else if (same_text(name, "$LWDISPLAY") &&
                   (in->code == 290 || in->code == 280 || in->code == 70)) {
            drawing->lwdisplay = atoi(in->value) != 0;
        } else if (same_text(name, "$DIMTXT") && in->code == 40) {
            drawing->dimtxt = num(in->value);
        } else if (same_text(name, "$DIMSCALE") && in->code == 40) {
            drawing->dimscale = num(in->value);
        } else if (same_text(name, "$DIMLAYER") && in->code == 1) {
            copy_str(drawing->dimlayer, sizeof drawing->dimlayer, in->value);
            if (!drawing->dimlayer[0]) {
                copy_str(drawing->dimlayer, sizeof drawing->dimlayer, ".");
            }
        } else if (same_text(name, "$INSUNITS") && in->code == 70) {
            drawing->insunits = atoi(in->value);
        } else if (same_text(name, "$LUNITS") && in->code == 70) {
            int value = atoi(in->value);
            if (value >= 1 && value <= 5) {
                drawing->lunits = value;
            }
        } else if (same_text(name, "$LUPREC") && in->code == 70) {
            int value = atoi(in->value);
            if (value >= 0 && value <= 8) {
                drawing->luprec = value;
            }
        } else if (same_text(name, "$AUNITS") && in->code == 70) {
            int value = atoi(in->value);
            if (value >= 0 && value <= 4) {
                drawing->aunits = value;
            }
        } else if (same_text(name, "$AUPREC") && in->code == 70) {
            int value = atoi(in->value);
            if (value >= 0 && value <= 8) {
                drawing->auprec = value;
            }
        } else if (same_text(name, "$ANGBASE") && in->code == 50) {
            double radians = num(in->value);
            if (isfinite(radians)) {
                drawing->angbase = radians;
            }
        } else if (same_text(name, "$ANGDIR") && in->code == 70) {
            drawing->angdir = atoi(in->value) != 0;
        } else if (same_text(name, "$LIGHTINGUNITS") && in->code == 70) {
            int value = atoi(in->value);
            if (value >= 0 && value <= 2) {
                drawing->lightingunits = value;
            }
        } else if (same_text(name, "$CLAYER") && in->code == 8) {
            copy_str(in->clayer, sizeof in->clayer, in->value);
        } else if (same_text(name, "$UCADHPNAME") && in->code == 1) {
            ucad_hatch_set_pattern(drawing, in->value);
        } else if (same_text(name, "$UCADHPSCALE") && in->code == 40) {
            ucad_hatch_set_scale(drawing, num(in->value));
        } else if (same_text(name, "$UCADHPANG") && in->code == 40) {
            ucad_hatch_set_angle(drawing, num(in->value));
        } else if (same_text(name, "$UCADHPBG") && in->code == 70) {
            ucad_hatch_set_bg(drawing, atoi(in->value));
        } else if (same_text(name, "$UCADHPTRANS") && in->code == 70) {
            ucad_hatch_set_trans(drawing, atoi(in->value));
        } else if (same_text(name, "$UCADHPASSOC") && in->code == 70) {
            ucad_hatch_set_assoc(drawing, atoi(in->value) != 0);
        } else if (same_text(name, "$UCADHPISLAND") && in->code == 70) {
            ucad_hatch_set_island(drawing, atoi(in->value) != 0);
        } else if (same_text(name, "$UCADHPORDER") && in->code == 70) {
            ucad_hatch_set_order(drawing, atoi(in->value));
        } else if (same_text(name, "$UCADHPGAP") && in->code == 40) {
            ucad_hatch_set_gap(drawing, num(in->value));
        }
    }
    return 1;
}

static int parse_mlinestyle(DxfIn *in, UcadDrawing *drawing)
{
    char name[256];
    name[0] = 0;
    int flags = 0;
    int fill = 256;
    double start_angle = k_pi / 2.0;
    double end_angle = k_pi / 2.0;
    int elem0 = drawing->melem_count;
    int open = 0;
    UcadMlineElem elem;
    memset(&elem, 0, sizeof elem);
    elem.color = 256;
    while (pull(in)) {
        if (in->code == 0) {
            push_pair(in);
            break;
        }
        if (in->code == 2 && !name[0]) {
            copy_str(name, sizeof name, in->value);
        } else if (in->code == 70) {
            flags = atoi(in->value);
        } else if (in->code == 62 && !open) {
            fill = atoi(in->value);
        } else if (in->code == 51) {
            start_angle = num(in->value);
        } else if (in->code == 52) {
            end_angle = num(in->value);
        } else if (in->code == 49) {
            if (open) {
                if (!grow_to((void **)&drawing->melems, &drawing->melem_cap, drawing->melem_count + 1,
                             DXF_MAX_MELEMS, sizeof(UcadMlineElem))) {
                    in->oom = 1;
                    return 0;
                }
                drawing->melems[drawing->melem_count++] = elem;
            }
            memset(&elem, 0, sizeof elem);
            elem.offset = num(in->value);
            elem.color = 256;
            open = 1;
        } else if (in->code == 62 && open) {
            elem.color = atoi(in->value);
        } else if (in->code == 6 && open) {
            copy_str(elem.ltype, sizeof elem.ltype, in->value);
        }
    }
    if (open) {
        if (!grow_to((void **)&drawing->melems, &drawing->melem_cap, drawing->melem_count + 1, DXF_MAX_MELEMS,
                     sizeof(UcadMlineElem))) {
            in->oom = 1;
            return 0;
        }
        drawing->melems[drawing->melem_count++] = elem;
    }
    if (!name[0]) {
        drawing->melem_count = elem0;
        return 1;
    }
    if (!grow_to((void **)&drawing->mstyles, &drawing->mstyle_cap, drawing->mstyle_count + 1, DXF_MAX_MSTYLES,
                 sizeof(UcadMlineStyle))) {
        in->oom = 1;
        return 0;
    }
    UcadMlineStyle *style = &drawing->mstyles[drawing->mstyle_count++];
    memset(style, 0, sizeof *style);
    copy_str(style->name, sizeof style->name, name);
    style->flags = flags;
    style->fill_color = fill;
    style->start_angle = start_angle;
    style->end_angle = end_angle;
    style->elem0 = elem0;
    style->nelem = drawing->melem_count - elem0;
    return 1;
}

static int parse_objects(DxfIn *in, UcadDrawing *drawing)
{
    while (pull(in)) {
        if (in->code == 0 && same_text(in->value, "ENDSEC")) {
            return 1;
        }
        if (in->code == 0 && same_text(in->value, "EOF")) {
            push_pair(in);
            return 1;
        }
        if (in->code == 0 && same_text(in->value, "MLINESTYLE")) {
            if (!parse_mlinestyle(in, drawing)) {
                return 0;
            }
        } else if (in->code == 0 && !consume_rest(in)) {
            return 0;
        }
    }
    return 1;
}

static int parse_section_body(DxfIn *in, UcadDrawing *drawing, const char *section)
{
    if (same_text(section, "HEADER")) {
        return parse_header(in, drawing);
    }
    if (same_text(section, "OBJECTS")) {
        return parse_objects(in, drawing);
    }
    if (same_text(section, "CLASSES") || same_text(section, "THUMBNAILIMAGE")) {
        return skip_until(in, "ENDSEC");
    }
    if (same_text(section, "TABLES")) {
        return parse_tables(in, drawing);
    }
    if (same_text(section, "BLOCKS")) {
        return parse_blocks(in, drawing);
    }
    if (same_text(section, "ENTITIES")) {
        return parse_entities(in, drawing, 1, 0);
    }
    return skip_until(in, "ENDSEC");
}

static int parse_dxf(DxfIn *in, UcadDrawing *drawing)
{
    if (drawing->layer_count == 0) {
        ucad_drawing_init(drawing);
        if (drawing->layer_count == 0) {
            in->oom = 1;
            return 0;
        }
    }
    while (pull(in)) {
        if (in->oom) {
            return 0;
        }
        if (in->code == 0 && same_text(in->value, "EOF")) {
            break;
        }
        if (in->code != 0 || !same_text(in->value, "SECTION")) {
            continue;
        }
        in->saw_section = 1;
        char section[64];
        section[0] = 0;
        while (pull(in)) {
            if (in->code == 2) {
                copy_str(section, sizeof section, in->value);
                break;
            }
            if (in->code == 0) {
                push_pair(in);
                break;
            }
        }
        if (!parse_section_body(in, drawing, section)) {
            return 0;
        }
    }
    if (in->clayer[0]) {
        int found = find_layer(drawing, in->clayer);
        if (found >= 0) {
            drawing->current_layer = found;
        }
    }
    if (in->error[0] || in->oom) {
        return 0;
    }
    return 1;
}

static const char *entity_string(const UcadDrawing *drawing, int offset)
{
    if (!drawing->strings || offset < 0 || offset >= drawing->string_len) {
        return "";
    }
    return drawing->strings + offset;
}

static void bind_layer_ltypes(UcadDrawing *drawing)
{
    if (!drawing) {
        return;
    }
    for (int i = 0; i < drawing->layer_count; i++) {
        UcadLayer *layer = &drawing->layers[i];
        if (!layer->ltype_name[0] || same_text(layer->ltype_name, "CONTINUOUS") ||
            same_text(layer->ltype_name, "BYLAYER") || same_text(layer->ltype_name, "BYBLOCK")) {
            layer->ltype = -1;
            continue;
        }
        int found = find_ltype(drawing, layer->ltype_name);
        layer->ltype = found >= 0 ? found : -1;
    }
}

static void finish_drawing(UcadDrawing *drawing)
{
    bind_layer_ltypes(drawing);
    int from_entities = 0;
    for (int i = 0; i < drawing->ent_count; i++) {
        UcadEntity *entity = &drawing->entities[i];
        if (entity->source == 1 && entity->kind != UCAD_ENT_NONE && !entity->block_owned) {
            from_entities++;
        }
    }
    /* ENTITIES wins. A writer that also filled *MODEL_SPACE would draw twice. */
    if (from_entities) {
        for (int i = 0; i < drawing->ent_count; i++) {
            if (drawing->entities[i].source == 2) {
                drawing->entities[i].kind = UCAD_ENT_NONE;
            }
        }
    }
    for (int i = 0; i < drawing->ent_count; i++) {
        UcadEntity *entity = &drawing->entities[i];
        if (entity->kind != UCAD_ENT_INSERT) {
            continue;
        }
        int index = find_block(drawing, entity_string(drawing, entity->text0));
        if (index < 0) {
            entity->kind = UCAD_ENT_NONE;
            drawing->skipped++;
        } else {
            entity->block = index;
        }
    }
}

static void set_names(UcadDrawing *drawing, const char *path)
{
    snprintf(drawing->path, sizeof drawing->path, "%s", path);
    const char *base = path;
    for (const char *scan = path; *scan; scan++) {
        if (*scan == '/' || *scan == '\\') {
            base = scan + 1;
        }
    }
    snprintf(drawing->name, sizeof drawing->name, "%s", base);
}

static int open_dxf(FILE *fp, DxfIn *in, char *error, size_t error_n)
{
    int binary = 0;
    int wide = 1;
    if (!ucad_dxf_prepare(fp, &binary, &wide)) {
        if (error && error_n) {
            snprintf(error, error_n, "Not a DXF file");
        }
        return 0;
    }
    if (in) {
        in->binary = binary;
        in->wide = wide;
    }
    return 1;
}

int ucad_dxf_load(UcadDrawing *drawing, const char *path, char *error, size_t error_n)
{
    if (error && error_n) {
        error[0] = 0;
    }
    if (!drawing || !path || !path[0]) {
        if (error && error_n) {
            snprintf(error, error_n, "Cannot open %s", path ? path : "");
        }
        return 0;
    }
    FILE *fp = fopen(path, "rb");
    if (!fp) {
        if (error && error_n) {
            snprintf(error, error_n, "Cannot open %s", path);
        }
        return 0;
    }
    UcadDrawing next;
    ucad_drawing_init(&next);
    DxfIn in;
    memset(&in, 0, sizeof in);
    in.fp = fp;
    if (!open_dxf(fp, &in, error, error_n)) {
        fclose(fp);
        ucad_drawing_free(&next);
        return 0;
    }
    int parsed = parse_dxf(&in, &next);
    fclose(fp);
    if (!parsed || in.oom || !in.saw_section) {
        if (error && error_n) {
            if (in.oom) {
                snprintf(error, error_n, "Out of memory");
            } else if (in.error[0]) {
                snprintf(error, error_n, "%s", in.error);
            } else {
                snprintf(error, error_n, "Not a DXF file");
            }
        }
        ucad_drawing_free(&next);
        return 0;
    }
    finish_drawing(&next);
    set_names(&next, path);
    next.modified = 0;
    next.dxf_binary = in.binary ? 1 : 0;
    ucad_drawing_free(drawing);
    *drawing = next;
    return 1;
}

static Xform xform_identity(void)
{
    Xform xf;
    xf.m00 = 1.0;
    xf.m01 = 0.0;
    xf.m10 = 0.0;
    xf.m11 = 1.0;
    xf.tx = 0.0;
    xf.ty = 0.0;
    return xf;
}

static Xform xform_mul(Xform parent, Xform local)
{
    Xform out;
    out.m00 = parent.m00 * local.m00 + parent.m01 * local.m10;
    out.m01 = parent.m00 * local.m01 + parent.m01 * local.m11;
    out.m10 = parent.m10 * local.m00 + parent.m11 * local.m10;
    out.m11 = parent.m10 * local.m01 + parent.m11 * local.m11;
    out.tx = parent.m00 * local.tx + parent.m01 * local.ty + parent.tx;
    out.ty = parent.m10 * local.tx + parent.m11 * local.ty + parent.ty;
    return out;
}

static void xform_apply(Xform xf, double x, double y, double *ox, double *oy)
{
    *ox = xf.m00 * x + xf.m01 * y + xf.tx;
    *oy = xf.m10 * x + xf.m11 * y + xf.ty;
}

/* AutoCAD arbitrary axis. N=(0,0,1) is identity. N=(0,0,-1) maps (x,y) to (-x,y). */
static Xform entity_ocs(const UcadEntity *entity, double z)
{
    double nx = entity->nx;
    double ny = entity->ny;
    double nz = entity->nz;
    double len = hypot(nx, hypot(ny, nz));
    if (len < 1.0e-12) {
        return xform_identity();
    }
    nx /= len;
    ny /= len;
    nz /= len;
    if (fabs(nx) < 1.0e-9 && fabs(ny) < 1.0e-9 && nz > 0.0) {
        return xform_identity();
    }
    double ax = 0.0;
    double ay = 0.0;
    double az = 0.0;
    if (fabs(nx) < (1.0 / 64.0) && fabs(ny) < (1.0 / 64.0)) {
        ax = nz;
        ay = 0.0;
        az = -nx;
    } else {
        ax = -ny;
        ay = nx;
        az = 0.0;
    }
    double alen = hypot(ax, hypot(ay, az));
    if (alen < 1.0e-12) {
        return xform_identity();
    }
    ax /= alen;
    ay /= alen;
    az /= alen;
    double bx = ny * az - nz * ay;
    double by = nz * ax - nx * az;
    Xform xf;
    xf.m00 = ax;
    xf.m01 = bx;
    xf.m10 = ay;
    xf.m11 = by;
    xf.tx = nx * z;
    xf.ty = ny * z;
    return xf;
}

static void map_ocs(const UcadEntity *entity, double x, double y, double z, double *ox, double *oy)
{
    xform_apply(entity_ocs(entity, z), x, y, ox, oy);
}

static Xform push_ocs(Walk *walk, const UcadEntity *entity, double z)
{
    Xform saved = walk->xf;
    Xform ocs = entity_ocs(entity, z);
    if (ocs.m00 != 1.0 || ocs.m01 != 0.0 || ocs.m10 != 0.0 || ocs.m11 != 1.0 || ocs.tx != 0.0 ||
        ocs.ty != 0.0) {
        walk->xf = xform_mul(saved, ocs);
    }
    return saved;
}

static int poly_kept(const UcadEntity *entity, const UcadVertex *vert)
{
    if ((entity->flags & UCAD_POLY_SPLINE) && (vert->flags & UCAD_VERT_SPLINE_FRAME)) {
        return 0;
    }
    return 1;
}

static int poly_uniform_z(const UcadDrawing *drawing, const UcadEntity *entity, double *z)
{
    int seen = 0;
    double value = entity->z;
    if (!drawing || entity->vert0 < 0 || entity->nvert < 0) {
        *z = entity->z;
        return 1;
    }
    for (int i = 0; i < entity->nvert; i++) {
        const UcadVertex *vert = &drawing->verts[entity->vert0 + i];
        if (!poly_kept(entity, vert)) {
            continue;
        }
        if (!seen) {
            value = vert->z;
            seen = 1;
        } else if (fabs(vert->z - value) > 1.0e-9) {
            return 0;
        }
    }
    *z = seen ? value : entity->z;
    return 1;
}

static void note(Walk *walk, double x, double y)
{
    if (!walk->collect || !isfinite(x) || !isfinite(y)) {
        return;
    }
    if (!walk->have) {
        walk->have = 1;
        walk->min_x = walk->max_x = x;
        walk->min_y = walk->max_y = y;
        return;
    }
    if (x < walk->min_x) {
        walk->min_x = x;
    }
    if (y < walk->min_y) {
        walk->min_y = y;
    }
    if (x > walk->max_x) {
        walk->max_x = x;
    }
    if (y > walk->max_y) {
        walk->max_y = y;
    }
}

static void screen_segment(Walk *walk, double x0, double y0, double x1, double y1, UcadColor color)
{
    if (!walk->frame || !walk->view) {
        return;
    }
    double sx0 = 0.0;
    double sy0 = 0.0;
    double sx1 = 0.0;
    double sy1 = 0.0;
    ucad_view_world_to_screen(walk->view, walk->viewport, x0, y0, &sx0, &sy0);
    ucad_view_world_to_screen(walk->view, walk->viewport, x1, y1, &sx1, &sy1);
    float ax = floorf((float)sx0) + 0.5f;
    float ay = floorf((float)sy0) + 0.5f;
    float bx = floorf((float)sx1) + 0.5f;
    float by = floorf((float)sy1) + 0.5f;
    if (!ucad_clip_line(&ax, &ay, &bx, &by, walk->viewport.x, walk->viewport.y,
                        walk->viewport.x + walk->viewport.w, walk->viewport.y + walk->viewport.h)) {
        return;
    }
    UcadLine line;
    line.x0 = ax;
    line.y0 = ay;
    line.x1 = bx;
    line.y1 = by;
    line.color = color;
    ucad_frame_line(walk->frame, line);
}

static void paint_thick(Walk *walk, float x0, float y0, float x1, float y1, float width_px, UcadColor color)
{
    float half = width_px * 0.5f;
    float dx = x1 - x0;
    float dy = y1 - y0;
    float len = hypotf(dx, dy);
    float hx = half;
    float hy = 0.0f;
    if (len >= 1.0e-4f) {
        hx = -dy / len * half;
        hy = dx / len * half;
    }
    UcadTri a;
    UcadTri b;
    a.color = color;
    b.color = color;
    a.x0 = x0 + hx;
    a.y0 = y0 + hy;
    a.x1 = x0 - hx;
    a.y1 = y0 - hy;
    a.x2 = x1 - hx;
    a.y2 = y1 - hy;
    b.x0 = x0 + hx;
    b.y0 = y0 + hy;
    b.x1 = x1 - hx;
    b.y1 = y1 - hy;
    b.x2 = x1 + hx;
    b.y2 = y1 + hy;
    ucad_frame_tri(walk->frame, a);
    ucad_frame_tri(walk->frame, b);
}

/* Twelve slices keep a point at 0.7 of the radius inside the polygon. */
static void paint_disc(Walk *walk, float x, float y, float radius, UcadColor color)
{
    const int slices = 12;
    if (!walk->frame || !(radius > 0.0f)) {
        return;
    }
    for (int i = 0; i < slices; i++) {
        float a0 = (float)((double)i * (k_pi * 2.0) / (double)slices);
        float a1 = (float)((double)(i + 1) * (k_pi * 2.0) / (double)slices);
        UcadTri tri;
        tri.color = color;
        tri.x0 = x;
        tri.y0 = y;
        tri.x1 = x + cosf(a0) * radius;
        tri.y1 = y + sinf(a0) * radius;
        tri.x2 = x + cosf(a1) * radius;
        tri.y2 = y + sinf(a1) * radius;
        ucad_frame_tri(walk->frame, tri);
    }
}

/* An end on the viewport boundary is a clip, including an xline that pixel-snaps inside. */
static int end_inside(const UcadViewport *vp, float x, float y)
{
    float xmin = vp->x + 0.5f;
    float ymin = vp->y + 0.5f;
    float xmax = vp->x + vp->w - 0.5f;
    float ymax = vp->y + vp->h - 0.5f;
    return x > xmin && y > ymin && x < xmax && y < ymax;
}

static void paint_world(Walk *walk, double x0, double y0, double x1, double y1, UcadColor color)
{
    if (!walk->frame || !walk->view) {
        return;
    }
    double sx0 = 0.0;
    double sy0 = 0.0;
    double sx1 = 0.0;
    double sy1 = 0.0;
    ucad_view_world_to_screen(walk->view, walk->viewport, x0, y0, &sx0, &sy0);
    ucad_view_world_to_screen(walk->view, walk->viewport, x1, y1, &sx1, &sy1);
    float sax = floorf((float)sx0) + 0.5f;
    float say = floorf((float)sy0) + 0.5f;
    float sbx = floorf((float)sx1) + 0.5f;
    float sby = floorf((float)sy1) + 0.5f;
    float ax = sax;
    float ay = say;
    float bx = sbx;
    float by = sby;
    if (!ucad_clip_line(&ax, &ay, &bx, &by, walk->viewport.x, walk->viewport.y,
                        walk->viewport.x + walk->viewport.w, walk->viewport.y + walk->viewport.h)) {
        return;
    }
    if (!(walk->weight_px > 0.0f)) {
        UcadLine line;
        line.x0 = ax;
        line.y0 = ay;
        line.x1 = bx;
        line.y1 = by;
        line.color = color;
        ucad_frame_line(walk->frame, line);
        return;
    }
    /* A disc on an unclipped end is the round cap. Segments that share that
     * vertex get a round join from the same disc. A clipped end stays square.
     * The quad tucks into the disc so the shared edge does not crack. Extending
     * by the full radius would leave square corners outside the disc. */
    int cap0 = fabsf(ax - sax) < 0.01f && fabsf(ay - say) < 0.01f &&
               end_inside(&walk->viewport, (float)sx0, (float)sy0);
    int cap1 = fabsf(bx - sbx) < 0.01f && fabsf(by - sby) < 0.01f &&
               end_inside(&walk->viewport, (float)sx1, (float)sy1);
    float half = walk->weight_px * 0.5f;
    float dx = sbx - sax;
    float dy = sby - say;
    float len = hypotf(dx, dy);
    float qx0 = ax;
    float qy0 = ay;
    float qx1 = bx;
    float qy1 = by;
    if (len >= 1.0e-4f) {
        float tuck = 0.5f;
        if (tuck > half) {
            tuck = half * 0.25f;
        }
        float ux = dx / len;
        float uy = dy / len;
        if (cap0) {
            qx0 -= ux * tuck;
            qy0 -= uy * tuck;
        }
        if (cap1) {
            qx1 += ux * tuck;
            qy1 += uy * tuck;
        }
    }
    paint_thick(walk, qx0, qy0, qx1, qy1, walk->weight_px, color);
    if (cap0) {
        paint_disc(walk, sax, say, half, color);
    }
    if (cap1) {
        paint_disc(walk, sbx, sby, half, color);
    }
}

/* Returns 1 when *remain is the leftover length of the current element.
 * A zero-length element is a dot: *remain is 0, *pen is 1, and the element advances. */
static int dash_peek(Walk *walk, double *remain, int *pen)
{
    if (!walk->dash || walk->ndash <= 0 || !(walk->dash_scale > 0.0)) {
        return 0;
    }
    if (walk->dash_i < 0 || walk->dash_i >= walk->ndash) {
        walk->dash_i = 0;
        walk->dash_into = 0.0;
    }
    double raw = walk->dash[walk->dash_i];
    double el = fabs(raw) * walk->dash_scale;
    if (el < 1.0e-12) {
        *remain = 0.0;
        *pen = 1;
        walk->dash_i++;
        walk->dash_into = 0.0;
        return 1;
    }
    double consumed = walk->dash_into * walk->dash_scale;
    if (consumed >= el - 1.0e-12) {
        walk->dash_i++;
        walk->dash_into = 0.0;
        return 0;
    }
    *remain = el - consumed;
    *pen = raw >= 0.0;
    return 1;
}

static void dash_consume(Walk *walk, double taken)
{
    if (!walk->dash || walk->dash_i < 0 || walk->dash_i >= walk->ndash || !(walk->dash_scale > 0.0)) {
        return;
    }
    walk->dash_into += taken / walk->dash_scale;
    if (walk->dash_into >= fabs(walk->dash[walk->dash_i]) - 1.0e-9) {
        walk->dash_i++;
        walk->dash_into = 0.0;
    }
}

static void dash_skip(Walk *walk, double distance)
{
    if (!walk->dash || walk->ndash <= 0 || !(walk->dash_scale > 0.0) || !isfinite(distance)) {
        return;
    }
    double period = 0.0;
    for (int i = 0; i < walk->ndash; i++) {
        period += fabs(walk->dash[i]) * walk->dash_scale;
    }
    if (!(period > 1.0e-9)) {
        return;
    }
    double left = fmod(distance, period);
    if (left < 0.0) {
        left += period;
    }
    int guard = 0;
    while (left > 1.0e-9 && guard++ < 100000) {
        double remain = 0.0;
        int pen = 0;
        if (!dash_peek(walk, &remain, &pen)) {
            continue;
        }
        (void)pen;
        if (remain <= 1.0e-12) {
            continue;
        }
        double take = remain < left ? remain : left;
        dash_consume(walk, take);
        left -= take;
    }
}

static void styled_run(Walk *walk, double x0, double y0, double x1, double y1, UcadColor color)
{
    double len = hypot(x1 - x0, y1 - y0);
    int solid = !walk->dash || walk->ndash <= 0 || !(walk->dash_scale > 0.0);
    if (!solid) {
        double period = 0.0;
        for (int i = 0; i < walk->ndash; i++) {
            period += fabs(walk->dash[i]) * walk->dash_scale;
        }
        if (!(period > 1.0e-9)) {
            solid = 1;
        }
    }
    if (solid || len < 1.0e-12) {
        paint_world(walk, x0, y0, x1, y1, color);
        return;
    }
    double ux = (x1 - x0) / len;
    double uy = (y1 - y0) / len;
    double pos = 0.0;
    int guard = 0;
    while (pos < len - 1.0e-9 && guard++ < 200000) {
        double remain = 0.0;
        int pen = 0;
        if (!dash_peek(walk, &remain, &pen)) {
            continue;
        }
        if (remain <= 1.0e-12) {
            if (pen) {
                double bit = 0.5;
                if (walk->view && walk->view->pixels_per_unit > 0.0) {
                    bit = 0.5 / walk->view->pixels_per_unit;
                }
                paint_world(walk, x0 + ux * pos, y0 + uy * pos, x0 + ux * (pos + bit), y0 + uy * (pos + bit),
                            color);
            }
            continue;
        }
        double room = len - pos;
        double take = remain < room ? remain : room;
        if (pen) {
            paint_world(walk, x0 + ux * pos, y0 + uy * pos, x0 + ux * (pos + take), y0 + uy * (pos + take),
                        color);
        }
        dash_consume(walk, take);
        pos += take;
    }
}

static void stroke(Walk *walk, double x0, double y0, double x1, double y1, UcadColor color)
{
    double ax = 0.0;
    double ay = 0.0;
    double bx = 0.0;
    double by = 0.0;
    xform_apply(walk->xf, x0, y0, &ax, &ay);
    xform_apply(walk->xf, x1, y1, &bx, &by);
    note(walk, ax, ay);
    note(walk, bx, by);
    styled_run(walk, ax, ay, bx, by, color);
}

static int steps_for(const Walk *walk, double radius, double sweep)
{
    if (!walk->view) {
        return 48;
    }
    double sx = hypot(walk->xf.m00, walk->xf.m10);
    double sy = hypot(walk->xf.m01, walk->xf.m11);
    double scale = sx > sy ? sx : sy;
    double pixels = fabs(radius) * fabs(sweep) * walk->view->pixels_per_unit * scale;
    if (!isfinite(pixels) || pixels < 1.0) {
        return 2;
    }
    int steps = (int)ceil(pixels / 8.0);
    if (steps < 2) {
        steps = 2;
    }
    if (steps > 256) {
        steps = 256;
    }
    return steps;
}

static int bulge_info(double x0, double y0, double x1, double y1, double bulge, double *cx, double *cy,
                      double *radius, double *a0, double *a1)
{
    double dx = x1 - x0;
    double dy = y1 - y0;
    double chord = hypot(dx, dy);
    if (fabs(bulge) < 1.0e-8 || chord < 1.0e-12) {
        return 0;
    }
    double alpha = 4.0 * atan(bulge);
    double half = alpha * 0.5;
    double sine = sin(half);
    if (fabs(sine) < 1.0e-8) {
        return 0;
    }
    /* Positive bulge is to the left of start→end. a1 = a0 - alpha, so bulge 1
     * from (0,0) to (10,0) passes through (5,+5). */
    double signed_radius = chord / (2.0 * sine);
    double offset = signed_radius * cos(half);
    double nx = -dy / chord;
    double ny = dx / chord;
    *cx = (x0 + x1) * 0.5 + nx * offset;
    *cy = (y0 + y1) * 0.5 + ny * offset;
    *radius = fabs(signed_radius);
    *a0 = atan2(y0 - *cy, x0 - *cx);
    *a1 = *a0 - alpha;
    return 1;
}

static void bulge_arc(Walk *walk, double x0, double y0, double x1, double y1, double bulge, UcadColor color)
{
    double cx = 0.0;
    double cy = 0.0;
    double radius = 0.0;
    double a0 = 0.0;
    double a1 = 0.0;
    if (!bulge_info(x0, y0, x1, y1, bulge, &cx, &cy, &radius, &a0, &a1)) {
        stroke(walk, x0, y0, x1, y1, color);
        return;
    }
    double alpha = a0 - a1;
    int steps = steps_for(walk, radius, alpha);
    double px = x0;
    double py = y0;
    for (int i = 1; i <= steps; i++) {
        double t = a0 + (a1 - a0) * ((double)i / (double)steps);
        double qx = i == steps ? x1 : cx + radius * cos(t);
        double qy = i == steps ? y1 : cy + radius * sin(t);
        stroke(walk, px, py, qx, qy, color);
        px = qx;
        py = qy;
    }
}

static void tess_curve(Walk *walk, double cx, double cy, double mx, double my, double nx, double ny,
                       double t0, double t1, UcadColor color)
{
    if (t1 < t0) {
        t1 += k_pi * 2.0;
    }
    double sweep = t1 - t0;
    if (sweep < 1.0e-12) {
        double x = cx + mx * cos(t0) + nx * sin(t0);
        double y = cy + my * cos(t0) + ny * sin(t0);
        stroke(walk, x, y, x, y, color);
        return;
    }
    double radius = hypot(mx, my);
    double minor = hypot(nx, ny);
    if (minor > radius) {
        radius = minor;
    }
    int steps = steps_for(walk, radius, sweep);
    double px = cx + mx * cos(t0) + nx * sin(t0);
    double py = cy + my * cos(t0) + ny * sin(t0);
    for (int i = 1; i <= steps; i++) {
        double t = t0 + sweep * ((double)i / (double)steps);
        double qx = i == steps ? cx + mx * cos(t1) + nx * sin(t1) : cx + mx * cos(t) + nx * sin(t);
        double qy = i == steps ? cy + my * cos(t1) + ny * sin(t1) : cy + my * cos(t) + ny * sin(t);
        stroke(walk, px, py, qx, qy, color);
        px = qx;
        py = qy;
    }
}

static int effective_layer(const Walk *walk, const UcadEntity *entity)
{
    int layer = entity->layer;
    if (layer == 0 && walk->in_layer >= 0) {
        return walk->in_layer;
    }
    if (layer < 0 || !walk->drawing || layer >= walk->drawing->layer_count) {
        return 0;
    }
    return layer;
}

static int layer_hidden(const UcadDrawing *drawing, int layer)
{
    if (!drawing || layer < 0 || layer >= drawing->layer_count) {
        return 0;
    }
    return drawing->layers[layer].off || drawing->layers[layer].frozen;
}

static int label_axes(const UcadEntity *entity, double *x0, double *y0, double *dx, double *dy, double *nx,
                      double *ny, double *len)
{
    double ax = 0.0;
    double ay = 0.0;
    double bx = 0.0;
    double by = 0.0;
    map_ocs(entity, entity->x, entity->y, entity->z, &ax, &ay);
    map_ocs(entity, entity->x2, entity->y2, entity->z2, &bx, &by);
    double vx = bx - ax;
    double vy = by - ay;
    double length = hypot(vx, vy);
    if (!(length > 1.0e-12)) {
        return 0;
    }
    *x0 = ax;
    *y0 = ay;
    *dx = vx / length;
    *dy = vy / length;
    /* Left of the direction of travel. */
    *nx = -(*dy);
    *ny = *dx;
    *len = length;
    return 1;
}

/* The readable baseline is travel, flipped so it does not run left or straight down. */
static int label_flipped(double dx, double dy)
{
    return dx < -1.0e-12 || (fabs(dx) <= 1.0e-12 && dy < 0.0);
}

static double label_angle(double dx, double dy)
{
    double bx = dx;
    double by = dy;
    if (label_flipped(dx, dy)) {
        bx = -bx;
        by = -by;
    }
    return atan2(by, bx);
}

/* Middle alignment sits on the anchor, so the gap is half the height plus a quarter. */
static double label_clearance(double height)
{
    return 0.75 * height;
}

/* Positive side is left of travel. The sign puts that gap on the readable side. */
static double label_default_side(double dx, double dy, double height)
{
    double clearance = label_clearance(height);
    return label_flipped(dx, dy) ? -clearance : clearance;
}

static double label_default_height(const UcadDrawing *drawing, const UcadEntity *entity)
{
    if (drawing && entity && drawing->styles && entity->style >= 0 && entity->style < drawing->style_count) {
        double height = drawing->styles[entity->style].height;
        if (height > 0.0 && isfinite(height)) {
            return height;
        }
    }
    if (drawing && drawing->styles) {
        for (int i = 0; i < drawing->style_count; i++) {
            double height = drawing->styles[i].height;
            if (same_text(drawing->styles[i].name, "STANDARD") && height > 0.0 && isfinite(height)) {
                return height;
            }
        }
    }
    return 1.0;
}

static int clean_label(const char *text, char *out)
{
    out[0] = 0;
    if (!text) {
        return 0;
    }
    int n = 0;
    for (const char *p = text; *p && n < 255; p++) {
        unsigned char ch = (unsigned char)*p;
        if (ch == '\n' || ch == '\r') {
            continue;
        }
        out[n++] = (char)ch;
    }
    out[n] = 0;
    return n > 0;
}

static int label_geom(const UcadDrawing *drawing, const UcadEntity *entity, double *x, double *y, double *angle,
                      double *width, double *height)
{
    if (!drawing || !entity || entity->kind != UCAD_ENT_LINE || entity->block_owned) {
        return 0;
    }
    const char *text = entity_string(drawing, entity->text0);
    if (!text[0]) {
        return 0;
    }
    double x0 = 0.0;
    double y0 = 0.0;
    double dx = 0.0;
    double dy = 0.0;
    double nx = 0.0;
    double ny = 0.0;
    double len = 0.0;
    if (!label_axes(entity, &x0, &y0, &dx, &dy, &nx, &ny, &len)) {
        return 0;
    }
    double along = entity->u3;
    double side = entity->u4;
    if (!isfinite(along)) {
        along = 0.5;
    }
    if (along < 0.0) {
        along = 0.0;
    }
    if (along > 1.0) {
        along = 1.0;
    }
    if (!isfinite(side)) {
        side = 0.0;
    }
    double text_h = entity->u2 > 0.0 && isfinite(entity->u2) ? entity->u2 : label_default_height(drawing, entity);
    double text_w = (double)ucad_text_width(text, 1.0f) * text_h / 8.0;
    if (!(text_w > 0.0)) {
        text_w = 0.6 * text_h * (double)strlen(text);
    }
    if (x) {
        *x = x0 + along * dx * len + side * nx;
    }
    if (y) {
        *y = y0 + along * dy * len + side * ny;
    }
    if (angle) {
        *angle = label_angle(dx, dy);
    }
    if (width) {
        *width = text_w;
    }
    if (height) {
        *height = text_h;
    }
    return 1;
}

int ucad_line_label_set(UcadDrawing *drawing, int index, const char *text, double along, double side,
                        double height)
{
    if (!drawing || index < 0 || index >= drawing->ent_count) {
        return 0;
    }
    UcadEntity *entity = &drawing->entities[index];
    if (entity->kind != UCAD_ENT_LINE || entity->block_owned) {
        return 0;
    }
    double x0 = 0.0;
    double y0 = 0.0;
    double dx = 0.0;
    double dy = 0.0;
    double nx = 0.0;
    double ny = 0.0;
    double len = 0.0;
    if (!label_axes(entity, &x0, &y0, &dx, &dy, &nx, &ny, &len)) {
        return 0;
    }
    char buf[256];
    if (!clean_label(text, buf)) {
        return 0;
    }
    if (!isfinite(along) || !isfinite(side) || !isfinite(height)) {
        return 0;
    }
    if (along < 0.0) {
        along = 0.0;
    }
    if (along > 1.0) {
        along = 1.0;
    }
    if (!(height > 0.0)) {
        height = label_default_height(drawing, entity);
    }
    const char *old = entity_string(drawing, entity->text0);
    if (strcmp(old, buf) == 0 && fabs(entity->u3 - along) <= 1.0e-12 && fabs(entity->u4 - side) <= 1.0e-12 &&
        fabs(entity->u2 - height) <= 1.0e-12) {
        return 1;
    }
    int at = intern_text(drawing, buf);
    if (at < 0) {
        return 0;
    }
    entity->text0 = at;
    entity->u3 = along;
    entity->u4 = side;
    entity->u2 = height;
    drawing->modified = 1;
    return 1;
}

double ucad_line_label_default_side(const UcadDrawing *drawing, int index, double height)
{
    if (!drawing || index < 0 || index >= drawing->ent_count) {
        return 0.0;
    }
    const UcadEntity *entity = &drawing->entities[index];
    double x0 = 0.0;
    double y0 = 0.0;
    double dx = 0.0;
    double dy = 0.0;
    double nx = 0.0;
    double ny = 0.0;
    double len = 0.0;
    if (!label_axes(entity, &x0, &y0, &dx, &dy, &nx, &ny, &len)) {
        return 0.0;
    }
    (void)x0;
    (void)y0;
    (void)nx;
    (void)ny;
    (void)len;
    if (!(height > 0.0) || !isfinite(height)) {
        height = label_default_height(drawing, entity);
    }
    return label_default_side(dx, dy, height);
}

int ucad_line_label_geom(const UcadDrawing *drawing, int index, double *x, double *y, double *angle, double *width,
                         double *height)
{
    if (!drawing || index < 0 || index >= drawing->ent_count) {
        return 0;
    }
    return label_geom(drawing, &drawing->entities[index], x, y, angle, width, height);
}

int ucad_line_label_move(UcadDrawing *drawing, int index, double wx, double wy, double pixels_per_unit,
                         double snap_px)
{
    if (!drawing || index < 0 || index >= drawing->ent_count || !isfinite(wx) || !isfinite(wy)) {
        return 0;
    }
    UcadEntity *entity = &drawing->entities[index];
    if (!label_geom(drawing, entity, NULL, NULL, NULL, NULL, NULL)) {
        return 0;
    }
    double x0 = 0.0;
    double y0 = 0.0;
    double dx = 0.0;
    double dy = 0.0;
    double nx = 0.0;
    double ny = 0.0;
    double len = 0.0;
    if (!label_axes(entity, &x0, &y0, &dx, &dy, &nx, &ny, &len)) {
        return 0;
    }
    double along = ((wx - x0) * dx + (wy - y0) * dy) / len;
    double side = (wx - x0) * nx + (wy - y0) * ny;
    if (along < 0.0) {
        along = 0.0;
    }
    if (along > 1.0) {
        along = 1.0;
    }
    double tol = 0.0;
    if (isfinite(pixels_per_unit) && pixels_per_unit > 0.0 && isfinite(snap_px) && snap_px > 0.0) {
        tol = snap_px / pixels_per_unit;
    }
    if (fabs(along - 0.5) * len <= tol) {
        along = 0.5;
    }
    if (tol > 0.0) {
        double text_h = entity->u2 > 0.0 && isfinite(entity->u2) ? entity->u2 : label_default_height(drawing, entity);
        double clearance = label_clearance(text_h);
        double targets[3] = {-clearance, 0.0, clearance};
        double best = side;
        double best_d = tol + 1.0;
        for (int i = 0; i < 3; i++) {
            double d = fabs(side - targets[i]);
            if (d <= tol && d < best_d) {
                best = targets[i];
                best_d = d;
            }
        }
        side = best;
    }
    if (fabs(entity->u3 - along) <= 1.0e-12 && fabs(entity->u4 - side) <= 1.0e-12) {
        return 0;
    }
    entity->u3 = along;
    entity->u4 = side;
    drawing->modified = 1;
    return 1;
}

static int label_skipped(const UcadDrawing *drawing, const UcadEntity *entity)
{
    if (!entity || entity->kind == UCAD_ENT_NONE || entity->block_owned) {
        return 1;
    }
    return layer_hidden(drawing, entity->layer);
}

int ucad_line_label_at(const UcadDrawing *drawing, double wx, double wy, double pad)
{
    if (!drawing || !isfinite(wx) || !isfinite(wy)) {
        return -1;
    }
    if (!isfinite(pad) || pad < 0.0) {
        pad = 0.0;
    }
    int found = -1;
    for (int i = 0; i < drawing->ent_count; i++) {
        const UcadEntity *entity = &drawing->entities[i];
        if (label_skipped(drawing, entity)) {
            continue;
        }
        double ax = 0.0;
        double ay = 0.0;
        double angle = 0.0;
        double width = 0.0;
        double height = 0.0;
        if (!label_geom(drawing, entity, &ax, &ay, &angle, &width, &height)) {
            continue;
        }
        double c = cos(angle);
        double s = sin(angle);
        double lx = c * (wx - ax) + s * (wy - ay);
        double ly = -s * (wx - ax) + c * (wy - ay);
        if (fabs(lx) <= width * 0.5 + pad && fabs(ly) <= height * 0.5 + pad) {
            found = i;
        }
    }
    return found;
}

int ucad_line_at(const UcadDrawing *drawing, double wx, double wy, double pad)
{
    if (!drawing || !isfinite(wx) || !isfinite(wy)) {
        return -1;
    }
    if (!isfinite(pad) || pad < 0.0) {
        pad = 0.0;
    }
    int found = -1;
    double pad2 = pad * pad;
    for (int i = 0; i < drawing->ent_count; i++) {
        const UcadEntity *entity = &drawing->entities[i];
        if (label_skipped(drawing, entity) || entity->kind != UCAD_ENT_LINE) {
            continue;
        }
        double x0 = 0.0;
        double y0 = 0.0;
        double dx = 0.0;
        double dy = 0.0;
        double nx = 0.0;
        double ny = 0.0;
        double len = 0.0;
        if (!label_axes(entity, &x0, &y0, &dx, &dy, &nx, &ny, &len)) {
            continue;
        }
        double along = ((wx - x0) * dx + (wy - y0) * dy) / len;
        if (along < 0.0) {
            along = 0.0;
        }
        if (along > 1.0) {
            along = 1.0;
        }
        double px = x0 + along * dx * len;
        double py = y0 + along * dy * len;
        double ex = wx - px;
        double ey = wy - py;
        if (ex * ex + ey * ey <= pad2) {
            found = i;
        }
    }
    return found;
}

static int line_pickable(const UcadDrawing *drawing, const UcadEntity *entity)
{
    if (!entity || entity->kind != UCAD_ENT_LINE || entity->block_owned) {
        return 0;
    }
    return !label_skipped(drawing, entity);
}

static int entity_pickable(const UcadDrawing *drawing, const UcadEntity *entity)
{
    if (!entity || entity->block_owned) {
        return 0;
    }
    if (entity->kind != UCAD_ENT_LINE && entity->kind != UCAD_ENT_POLY && entity->kind != UCAD_ENT_CIRCLE &&
        entity->kind != UCAD_ENT_ARC && entity->kind != UCAD_ENT_TEXT && entity->kind != UCAD_ENT_DIM) {
        return 0;
    }
    return !label_skipped(drawing, entity);
}

static int line_world(const UcadEntity *entity, double *x0, double *y0, double *x1, double *y1)
{
    if (!entity) {
        return 0;
    }
    world_xy(entity, entity->x, entity->y, entity->z, x0, y0);
    world_xy(entity, entity->x2, entity->y2, entity->z2, x1, y1);
    return isfinite(*x0) && isfinite(*y0) && isfinite(*x1) && isfinite(*y1);
}

int ucad_line_world(const UcadEntity *entity, double *x0, double *y0, double *x1, double *y1)
{
    double ax = 0.0;
    double ay = 0.0;
    double bx = 0.0;
    double by = 0.0;
    if (!line_world(entity, &ax, &ay, &bx, &by)) {
        return 0;
    }
    if (x0) {
        *x0 = ax;
    }
    if (y0) {
        *y0 = ay;
    }
    if (x1) {
        *x1 = bx;
    }
    if (y1) {
        *y1 = by;
    }
    return 1;
}

int ucad_circle_world(const UcadEntity *entity, double *cx, double *cy, double *radius)
{
    if (!entity || entity->kind != UCAD_ENT_CIRCLE || !(entity->u0 > 0.0)) {
        return 0;
    }
    double wx = 0.0;
    double wy = 0.0;
    double sx = 0.0;
    double sy = 0.0;
    world_xy(entity, entity->x, entity->y, entity->z, &wx, &wy);
    world_xy(entity, entity->x + entity->u0, entity->y, entity->z, &sx, &sy);
    double r = hypot(sx - wx, sy - wy);
    if (!(r > 0.0) || !isfinite(wx) || !isfinite(wy) || !isfinite(r)) {
        return 0;
    }
    if (cx) {
        *cx = wx;
    }
    if (cy) {
        *cy = wy;
    }
    if (radius) {
        *radius = r;
    }
    return 1;
}

int ucad_arc_world(const UcadEntity *entity, double *cx, double *cy, double *radius, double *a0, double *a1)
{
    if (!entity || entity->kind != UCAD_ENT_ARC || !(entity->u0 > 0.0)) {
        return 0;
    }
    double wx = 0.0;
    double wy = 0.0;
    double sx = 0.0;
    double sy = 0.0;
    world_xy(entity, entity->x, entity->y, entity->z, &wx, &wy);
    world_xy(entity, entity->x + entity->u0, entity->y, entity->z, &sx, &sy);
    double r = hypot(sx - wx, sy - wy);
    if (!(r > 0.0) || !isfinite(wx) || !isfinite(wy) || !isfinite(r)) {
        return 0;
    }
    double ra0 = entity->u1 * (k_pi / 180.0);
    double ra1 = entity->u2 * (k_pi / 180.0);
    if (ra1 <= ra0) {
        ra1 += k_pi * 2.0;
    }
    double wa0 = 0.0;
    double wa1 = 0.0;
    world_arc_sweep(entity, entity->x, entity->y, ra0, ra1, &wa0, &wa1);
    if (!isfinite(wa0) || !isfinite(wa1)) {
        return 0;
    }
    if (cx) {
        *cx = wx;
    }
    if (cy) {
        *cy = wy;
    }
    if (radius) {
        *radius = r;
    }
    if (a0) {
        *a0 = wa0;
    }
    if (a1) {
        *a1 = wa1;
    }
    return 1;
}

static double coord_scale(double x, double y, double scale)
{
    double ax = fabs(x);
    double ay = fabs(y);
    if (ax > scale) {
        scale = ax;
    }
    if (ay > scale) {
        scale = ay;
    }
    return scale;
}

static double line_tol(double scale)
{
    double tol = 1.0e-8 * (scale > 1.0 ? scale : 1.0);
    if (tol < 1.0e-9) {
        tol = 1.0e-9;
    }
    return tol;
}

static void select_add(UcadDrawing *drawing, UcadEntity *entity)
{
    if (!drawing || !entity || entity->selected) {
        return;
    }
    if (drawing->sel_seq >= 0x7ffffffe) {
        drawing->sel_seq = 0;
    }
    entity->selected = ++drawing->sel_seq;
}

static void clear_label_fields(UcadEntity *entity)
{
    entity->text0 = -1;
    entity->u2 = 0.0;
    entity->u3 = 0.0;
    entity->u4 = 0.0;
}

static void copy_line_look(UcadEntity *dst, const UcadEntity *src)
{
    dst->layer = src->layer;
    dst->color = src->color;
    dst->truecolor = src->truecolor;
    dst->flags = src->flags;
    dst->ltype = src->ltype;
    dst->weight = src->weight;
    dst->ltscale = src->ltscale;
    dst->style = src->style;
    dst->source = src->source;
}

static void set_world_line(UcadEntity *entity, double x0, double y0, double x1, double y1)
{
    entity->kind = UCAD_ENT_LINE;
    entity->x = x0;
    entity->y = y0;
    entity->x2 = x1;
    entity->y2 = y1;
    entity->z = 0.0;
    entity->z2 = 0.0;
    entity->nx = 0.0;
    entity->ny = 0.0;
    entity->nz = 1.0;
}

static int poly_mirrored(const UcadEntity *entity)
{
    double ox = 0.0;
    double oy = 0.0;
    double ux = 0.0;
    double uy = 0.0;
    double vx = 0.0;
    double vy = 0.0;
    map_ocs(entity, 0.0, 0.0, 0.0, &ox, &oy);
    map_ocs(entity, 1.0, 0.0, 0.0, &ux, &uy);
    map_ocs(entity, 0.0, 1.0, 0.0, &vx, &vy);
    return (ux - ox) * (vy - oy) - (uy - oy) * (vx - ox) < 0.0;
}

static int poly_segment_at(const UcadDrawing *drawing, const UcadEntity *entity, int which, int *arc, double *x0,
                           double *y0, double *x1, double *y1, double *cx, double *cy, double *radius, double *a0,
                           double *a1)
{
    if (!drawing || !entity || entity->kind != UCAD_ENT_POLY || which < 0 || !poly_span_ok(drawing, entity) ||
        entity->nvert < 2) {
        return 0;
    }
    int mirror = poly_mirrored(entity);
    int first = -1;
    int prev = -1;
    int kept = 0;
    int seen = 0;
    for (int i = 0; i < entity->nvert; i++) {
        const UcadVertex *vert = &drawing->verts[entity->vert0 + i];
        if (!poly_kept(entity, vert)) {
            continue;
        }
        if (first < 0) {
            first = i;
        }
        if (prev >= 0) {
            if (seen == which) {
                const UcadVertex *a = &drawing->verts[entity->vert0 + prev];
                double ax = 0.0;
                double ay = 0.0;
                double bx = 0.0;
                double by = 0.0;
                double bulge = mirror ? -a->bulge : a->bulge;
                double ccx = 0.0;
                double ccy = 0.0;
                double rad = 0.0;
                double sa = 0.0;
                double ea = 0.0;
                map_ocs(entity, a->x, a->y, a->z, &ax, &ay);
                map_ocs(entity, vert->x, vert->y, vert->z, &bx, &by);
                if (x0) {
                    *x0 = ax;
                }
                if (y0) {
                    *y0 = ay;
                }
                if (x1) {
                    *x1 = bx;
                }
                if (y1) {
                    *y1 = by;
                }
                if (bulge_info(ax, ay, bx, by, bulge, &ccx, &ccy, &rad, &sa, &ea)) {
                    if (arc) {
                        *arc = 1;
                    }
                    if (cx) {
                        *cx = ccx;
                    }
                    if (cy) {
                        *cy = ccy;
                    }
                    if (radius) {
                        *radius = rad;
                    }
                    if (a0) {
                        *a0 = sa;
                    }
                    if (a1) {
                        *a1 = ea;
                    }
                } else if (arc) {
                    *arc = 0;
                }
                return 1;
            }
            seen++;
        }
        prev = i;
        kept++;
    }
    if ((entity->flags & UCAD_POLY_CLOSED) && kept >= 2 && first >= 0 && prev >= 0 && prev != first && seen == which) {
        const UcadVertex *a = &drawing->verts[entity->vert0 + prev];
        const UcadVertex *b = &drawing->verts[entity->vert0 + first];
        double ax = 0.0;
        double ay = 0.0;
        double bx = 0.0;
        double by = 0.0;
        double bulge = mirror ? -a->bulge : a->bulge;
        double ccx = 0.0;
        double ccy = 0.0;
        double rad = 0.0;
        double sa = 0.0;
        double ea = 0.0;
        map_ocs(entity, a->x, a->y, a->z, &ax, &ay);
        map_ocs(entity, b->x, b->y, b->z, &bx, &by);
        if (x0) {
            *x0 = ax;
        }
        if (y0) {
            *y0 = ay;
        }
        if (x1) {
            *x1 = bx;
        }
        if (y1) {
            *y1 = by;
        }
        if (bulge_info(ax, ay, bx, by, bulge, &ccx, &ccy, &rad, &sa, &ea)) {
            if (arc) {
                *arc = 1;
            }
            if (cx) {
                *cx = ccx;
            }
            if (cy) {
                *cy = ccy;
            }
            if (radius) {
                *radius = rad;
            }
            if (a0) {
                *a0 = sa;
            }
            if (a1) {
                *a1 = ea;
            }
        } else if (arc) {
            *arc = 0;
        }
        return 1;
    }
    return 0;
}

int ucad_poly_segment(const UcadDrawing *drawing, int index, int which, int *arc, double *x0, double *y0, double *x1,
                      double *y1, double *cx, double *cy, double *radius, double *a0, double *a1)
{
    if (!drawing || index < 0 || index >= drawing->ent_count) {
        return 0;
    }
    int kind = poly_segment_at(drawing, &drawing->entities[index], which, arc, x0, y0, x1, y1, cx, cy, radius, a0, a1);
    if (!kind) {
        return 0;
    }
    return arc && *arc ? 2 : 1;
}

static int point_in_box(double x, double y, double min_x, double min_y, double max_x, double max_y)
{
    return x >= min_x && x <= max_x && y >= min_y && y <= max_y;
}

static int out_code(double x, double y, double min_x, double min_y, double max_x, double max_y)
{
    int code = 0;
    if (x < min_x) {
        code |= 1;
    } else if (x > max_x) {
        code |= 2;
    }
    if (y < min_y) {
        code |= 4;
    } else if (y > max_y) {
        code |= 8;
    }
    return code;
}

static int segment_hits_box(double x0, double y0, double x1, double y1, double min_x, double min_y, double max_x,
                            double max_y)
{
    int c0 = out_code(x0, y0, min_x, min_y, max_x, max_y);
    int c1 = out_code(x1, y1, min_x, min_y, max_x, max_y);
    for (int guard = 0; guard < 8; guard++) {
        if ((c0 | c1) == 0) {
            return 1;
        }
        if (c0 & c1) {
            return 0;
        }
        int code = c0 ? c0 : c1;
        double x = x0;
        double y = y0;
        if (code & 8) {
            if (!(fabs(y1 - y0) > 0.0)) {
                return 0;
            }
            x = x0 + (x1 - x0) * (max_y - y0) / (y1 - y0);
            y = max_y;
        } else if (code & 4) {
            if (!(fabs(y1 - y0) > 0.0)) {
                return 0;
            }
            x = x0 + (x1 - x0) * (min_y - y0) / (y1 - y0);
            y = min_y;
        } else if (code & 2) {
            if (!(fabs(x1 - x0) > 0.0)) {
                return 0;
            }
            y = y0 + (y1 - y0) * (max_x - x0) / (x1 - x0);
            x = max_x;
        } else {
            if (!(fabs(x1 - x0) > 0.0)) {
                return 0;
            }
            y = y0 + (y1 - y0) * (min_x - x0) / (x1 - x0);
            x = min_x;
        }
        if (code == c0) {
            x0 = x;
            y0 = y;
            c0 = out_code(x0, y0, min_x, min_y, max_x, max_y);
        } else {
            x1 = x;
            y1 = y;
            c1 = out_code(x1, y1, min_x, min_y, max_x, max_y);
        }
    }
    return 0;
}

int ucad_selection_count(const UcadDrawing *drawing)
{
    if (!drawing) {
        return 0;
    }
    int count = 0;
    for (int i = 0; i < drawing->ent_count; i++) {
        const UcadEntity *entity = &drawing->entities[i];
        if (entity->selected && line_pickable(drawing, entity)) {
            count++;
        }
    }
    return count;
}

int ucad_selection_model_count(const UcadDrawing *drawing)
{
    if (!drawing) {
        return 0;
    }
    int count = 0;
    for (int i = 0; i < drawing->ent_count; i++) {
        const UcadEntity *entity = &drawing->entities[i];
        if (entity->selected && entity_pickable(drawing, entity)) {
            count++;
        }
    }
    return count;
}

int ucad_selection_line(const UcadDrawing *drawing)
{
    if (!drawing) {
        return -1;
    }
    int found = -1;
    for (int i = 0; i < drawing->ent_count; i++) {
        const UcadEntity *entity = &drawing->entities[i];
        if (!entity->selected || !line_pickable(drawing, entity)) {
            continue;
        }
        if (found >= 0) {
            return -1;
        }
        found = i;
    }
    return found;
}

void ucad_selection_clear(UcadDrawing *drawing)
{
    if (!drawing) {
        return;
    }
    for (int i = 0; i < drawing->ent_count; i++) {
        drawing->entities[i].selected = 0;
    }
}

int ucad_line_select_click(UcadDrawing *drawing, double x, double y, double pad, int shift, int clear_on_miss)
{
    if (!drawing || !isfinite(x) || !isfinite(y)) {
        return -1;
    }
    int hit = ucad_line_at(drawing, x, y, pad);
    if (hit < 0) {
        if (shift == 0 && clear_on_miss) {
            ucad_selection_clear(drawing);
        }
        return -1;
    }
    UcadEntity *entity = &drawing->entities[hit];
    if (shift) {
        if (entity->selected) {
            entity->selected = 0;
            return 0;
        }
        select_add(drawing, entity);
        return 1;
    }
    select_add(drawing, entity);
    return 1;
}

static double dist2_segment(double x, double y, double x0, double y0, double x1, double y1)
{
    double dx = x1 - x0;
    double dy = y1 - y0;
    double len2 = dx * dx + dy * dy;
    double along = 0.0;
    if (len2 > 0.0) {
        along = ((x - x0) * dx + (y - y0) * dy) / len2;
        if (along < 0.0) {
            along = 0.0;
        }
        if (along > 1.0) {
            along = 1.0;
        }
    }
    double px = x0 + along * dx;
    double py = y0 + along * dy;
    double ex = x - px;
    double ey = y - py;
    return ex * ex + ey * ey;
}

static int angle_on_travel(double ang, double a0, double a1)
{
    double sweep = a1 - a0;
    double rel = ang - a0;
    const double turn = k_pi * 2.0;
    if (!(fabs(sweep) > 1.0e-12)) {
        return 0;
    }
    if (sweep > 0.0) {
        while (rel < -1.0e-9) {
            rel += turn;
        }
        while (rel >= turn) {
            rel -= turn;
        }
        return rel <= sweep + 1.0e-6;
    }
    while (rel > 1.0e-9) {
        rel -= turn;
    }
    while (rel <= -turn) {
        rel += turn;
    }
    return rel >= sweep - 1.0e-6;
}

static double dist2_bulge(double x, double y, double x0, double y0, double x1, double y1, double cx, double cy,
                          double radius, double a0, double a1)
{
    double ang = atan2(y - cy, x - cx);
    if (angle_on_travel(ang, a0, a1)) {
        double gap = hypot(x - cx, y - cy) - radius;
        return gap * gap;
    }
    double d0 = (x - x0) * (x - x0) + (y - y0) * (y - y0);
    double d1 = (x - x1) * (x - x1) + (y - y1) * (y - y1);
    return d0 < d1 ? d0 : d1;
}

static int text_hits_point(const UcadDrawing *drawing, const UcadEntity *entity, double wx, double wy, double pad);
static int text_in_box(const UcadDrawing *drawing, const UcadEntity *entity, double min_x, double min_y, double max_x,
                       double max_y, int crossing);
static int dim_hits_point(const UcadDrawing *drawing, const UcadEntity *entity, double wx, double wy, double pad);
static int dim_in_box(const UcadDrawing *drawing, const UcadEntity *entity, double min_x, double min_y, double max_x,
                      double max_y, int crossing);

static int entity_at(const UcadDrawing *drawing, double wx, double wy, double pad)
{
    if (!drawing || !isfinite(wx) || !isfinite(wy)) {
        return -1;
    }
    if (!isfinite(pad) || pad < 0.0) {
        pad = 0.0;
    }
    int found = -1;
    double pad2 = pad * pad;
    for (int i = 0; i < drawing->ent_count; i++) {
        const UcadEntity *entity = &drawing->entities[i];
        if (!entity_pickable(drawing, entity)) {
            continue;
        }
        if (entity->kind == UCAD_ENT_LINE) {
            double x0 = 0.0;
            double y0 = 0.0;
            double x1 = 0.0;
            double y1 = 0.0;
            if (!line_world(entity, &x0, &y0, &x1, &y1)) {
                continue;
            }
            if (dist2_segment(wx, wy, x0, y0, x1, y1) <= pad2) {
                found = i;
            }
            continue;
        }
        if (entity->kind == UCAD_ENT_CIRCLE) {
            double cx = 0.0;
            double cy = 0.0;
            double radius = 0.0;
            if (!ucad_circle_world(entity, &cx, &cy, &radius)) {
                continue;
            }
            double gap = hypot(wx - cx, wy - cy) - radius;
            if (fabs(gap) <= pad) {
                found = i;
            }
            continue;
        }
        if (entity->kind == UCAD_ENT_ARC) {
            double cx = 0.0;
            double cy = 0.0;
            double radius = 0.0;
            double a0 = 0.0;
            double a1 = 0.0;
            if (!ucad_arc_world(entity, &cx, &cy, &radius, &a0, &a1)) {
                continue;
            }
            double gap = hypot(wx - cx, wy - cy) - radius;
            if (fabs(gap) <= pad && angle_on_travel(atan2(wy - cy, wx - cx), a0, a1)) {
                found = i;
                continue;
            }
            double ex = cx + radius * cos(a0);
            double ey = cy + radius * sin(a0);
            if (hypot(wx - ex, wy - ey) <= pad) {
                found = i;
                continue;
            }
            ex = cx + radius * cos(a1);
            ey = cy + radius * sin(a1);
            if (hypot(wx - ex, wy - ey) <= pad) {
                found = i;
            }
            continue;
        }
        if (entity->kind == UCAD_ENT_TEXT) {
            if (text_hits_point(drawing, entity, wx, wy, pad)) {
                found = i;
            }
            continue;
        }
        if (entity->kind == UCAD_ENT_DIM) {
            if (dim_hits_point(drawing, entity, wx, wy, pad)) {
                found = i;
            }
            continue;
        }
        int which = 0;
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
        while (poly_segment_at(drawing, entity, which, &arc, &x0, &y0, &x1, &y1, &cx, &cy, &radius, &a0, &a1)) {
            double dist2 = arc ? dist2_bulge(wx, wy, x0, y0, x1, y1, cx, cy, radius, a0, a1)
                               : dist2_segment(wx, wy, x0, y0, x1, y1);
            if (dist2 <= pad2) {
                found = i;
            }
            which++;
        }
    }
    return found;
}

int ucad_entity_at(const UcadDrawing *drawing, double x, double y, double pad)
{
    return entity_at(drawing, x, y, pad);
}

int ucad_entity_select_click(UcadDrawing *drawing, double x, double y, double pad, int shift, int clear_on_miss)
{
    if (!drawing || !isfinite(x) || !isfinite(y)) {
        return -1;
    }
    int hit = entity_at(drawing, x, y, pad);
    if (hit < 0) {
        if (shift == 0 && clear_on_miss) {
            ucad_selection_clear(drawing);
        }
        return -1;
    }
    UcadEntity *entity = &drawing->entities[hit];
    if (shift) {
        if (entity->selected) {
            entity->selected = 0;
            return 0;
        }
        select_add(drawing, entity);
        return 1;
    }
    select_add(drawing, entity);
    return 1;
}

static int poly_in_box(const UcadDrawing *drawing, const UcadEntity *entity, double min_x, double min_y, double max_x,
                       double max_y, int crossing)
{
    int saw = 0;
    int all_inside = 1;
    int touched = 0;
    int which = 0;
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
    while (poly_segment_at(drawing, entity, which, &arc, &x0, &y0, &x1, &y1, &cx, &cy, &radius, &a0, &a1)) {
        saw = 1;
        if (!point_in_box(x0, y0, min_x, min_y, max_x, max_y) || !point_in_box(x1, y1, min_x, min_y, max_x, max_y)) {
            all_inside = 0;
        }
        if (point_in_box(x0, y0, min_x, min_y, max_x, max_y) || point_in_box(x1, y1, min_x, min_y, max_x, max_y)) {
            touched = 1;
        }
        if (!arc) {
            if (segment_hits_box(x0, y0, x1, y1, min_x, min_y, max_x, max_y)) {
                touched = 1;
            }
        } else {
            const int steps = 24;
            double px = x0;
            double py = y0;
            for (int step = 1; step <= steps; step++) {
                double t = a0 + (a1 - a0) * ((double)step / (double)steps);
                double qx = step == steps ? x1 : cx + radius * cos(t);
                double qy = step == steps ? y1 : cy + radius * sin(t);
                if (!point_in_box(qx, qy, min_x, min_y, max_x, max_y)) {
                    all_inside = 0;
                } else {
                    touched = 1;
                }
                if (segment_hits_box(px, py, qx, qy, min_x, min_y, max_x, max_y)) {
                    touched = 1;
                }
                px = qx;
                py = qy;
            }
        }
        which++;
    }
    if (!saw) {
        return 0;
    }
    return crossing ? touched : all_inside;
}

/* A window contains the whole circle. A crossing box meets the circumference. */
static int circle_in_box(const UcadEntity *entity, double min_x, double min_y, double max_x, double max_y, int crossing)
{
    double cx = 0.0;
    double cy = 0.0;
    double radius = 0.0;
    if (!ucad_circle_world(entity, &cx, &cy, &radius)) {
        return 0;
    }
    int inside = point_in_box(cx - radius, cy, min_x, min_y, max_x, max_y) &&
                 point_in_box(cx + radius, cy, min_x, min_y, max_x, max_y) &&
                 point_in_box(cx, cy - radius, min_x, min_y, max_x, max_y) &&
                 point_in_box(cx, cy + radius, min_x, min_y, max_x, max_y);
    if (!crossing) {
        return inside;
    }
    double qx = cx < min_x ? min_x : (cx > max_x ? max_x : cx);
    double qy = cy < min_y ? min_y : (cy > max_y ? max_y : cy);
    double near_d = hypot(cx - qx, cy - qy);
    double far_d = hypot(cx - min_x, cy - min_y);
    double d10 = hypot(cx - max_x, cy - min_y);
    double d01 = hypot(cx - min_x, cy - max_y);
    double d11 = hypot(cx - max_x, cy - max_y);
    if (d10 > far_d) {
        far_d = d10;
    }
    if (d01 > far_d) {
        far_d = d01;
    }
    if (d11 > far_d) {
        far_d = d11;
    }
    return near_d <= radius && far_d >= radius;
}

/* A window contains the whole sweep. A crossing box meets that stroke. */
static int arc_in_box(const UcadEntity *entity, double min_x, double min_y, double max_x, double max_y, int crossing)
{
    double cx = 0.0;
    double cy = 0.0;
    double radius = 0.0;
    double a0 = 0.0;
    double a1 = 0.0;
    if (!ucad_arc_world(entity, &cx, &cy, &radius, &a0, &a1)) {
        return 0;
    }
    const int steps = 24;
    int all_inside = 1;
    int touched = 0;
    double px = cx + radius * cos(a0);
    double py = cy + radius * sin(a0);
    for (int step = 0; step <= steps; step++) {
        double t = a0 + (a1 - a0) * ((double)step / (double)steps);
        double qx = cx + radius * cos(t);
        double qy = cy + radius * sin(t);
        if (step == steps) {
            qx = cx + radius * cos(a1);
            qy = cy + radius * sin(a1);
        }
        if (!point_in_box(qx, qy, min_x, min_y, max_x, max_y)) {
            all_inside = 0;
        } else {
            touched = 1;
        }
        if (step > 0 && segment_hits_box(px, py, qx, qy, min_x, min_y, max_x, max_y)) {
            touched = 1;
        }
        px = qx;
        py = qy;
    }
    return crossing ? touched : all_inside;
}

void ucad_lines_select_box(UcadDrawing *drawing, double x0, double y0, double x1, double y1, int crossing, int shift)
{
    if (!drawing || !isfinite(x0) || !isfinite(y0) || !isfinite(x1) || !isfinite(y1)) {
        return;
    }
    double min_x = x0 < x1 ? x0 : x1;
    double max_x = x0 < x1 ? x1 : x0;
    double min_y = y0 < y1 ? y0 : y1;
    double max_y = y0 < y1 ? y1 : y0;
    for (int i = 0; i < drawing->ent_count; i++) {
        UcadEntity *entity = &drawing->entities[i];
        if (!entity_pickable(drawing, entity)) {
            continue;
        }
        int hit = 0;
        if (entity->kind == UCAD_ENT_POLY) {
            hit = poly_in_box(drawing, entity, min_x, min_y, max_x, max_y, crossing);
        } else if (entity->kind == UCAD_ENT_CIRCLE) {
            hit = circle_in_box(entity, min_x, min_y, max_x, max_y, crossing);
        } else if (entity->kind == UCAD_ENT_ARC) {
            hit = arc_in_box(entity, min_x, min_y, max_x, max_y, crossing);
        } else if (entity->kind == UCAD_ENT_TEXT) {
            hit = text_in_box(drawing, entity, min_x, min_y, max_x, max_y, crossing);
        } else if (entity->kind == UCAD_ENT_DIM) {
            hit = dim_in_box(drawing, entity, min_x, min_y, max_x, max_y, crossing);
        } else {
            double ax = 0.0;
            double ay = 0.0;
            double bx = 0.0;
            double by = 0.0;
            if (!line_world(entity, &ax, &ay, &bx, &by)) {
                continue;
            }
            int inside = point_in_box(ax, ay, min_x, min_y, max_x, max_y) &&
                         point_in_box(bx, by, min_x, min_y, max_x, max_y);
            hit = inside;
            if (!hit && crossing) {
                hit = segment_hits_box(ax, ay, bx, by, min_x, min_y, max_x, max_y);
            }
        }
        if (!hit) {
            continue;
        }
        if (shift) {
            entity->selected = 0;
        } else {
            select_add(drawing, entity);
        }
    }
}

static int on_infinite_line(double x, double y, double x0, double y0, double dx, double dy, double len, double tol)
{
    double cross = (x - x0) * dy - (y - y0) * dx;
    return fabs(cross) / len <= tol;
}

typedef struct JoinLine {
    int index;
    int order;
    double x0, y0, x1, y1;
} JoinLine;

typedef struct JoinSeg {
    int head;
    int nline;
    int order;
    int look;
    double x0, y0, x1, y1;
    int link[2];
    int link_at[2];
    int used;
    int emit;
} JoinSeg;

static int join_find(int *parent, int i)
{
    int root = i;
    while (parent[root] != root) {
        root = parent[root];
    }
    while (parent[i] != root) {
        int next = parent[i];
        parent[i] = root;
        i = next;
    }
    return root;
}

static void join_point(const JoinSeg *seg, int end, double *x, double *y)
{
    if (end == 0) {
        *x = seg->x0;
        *y = seg->y0;
    } else {
        *x = seg->x1;
        *y = seg->y1;
    }
}

static int join_degree(const JoinSeg *seg)
{
    return (seg->link[0] >= 0) + (seg->link[1] >= 0);
}

static int join_other_end(const JoinSeg *segs, int start)
{
    int prev = -1;
    int cur = start;
    for (int guard = 0; guard < 100000; guard++) {
        int next = -1;
        if (segs[cur].link[0] >= 0 && segs[cur].link[0] != prev) {
            next = segs[cur].link[0];
        }
        if (segs[cur].link[1] >= 0 && segs[cur].link[1] != prev) {
            next = segs[cur].link[1];
        }
        if (next < 0 || next == start) {
            return cur;
        }
        prev = cur;
        cur = next;
    }
    return cur;
}

static void join_label(UcadDrawing *drawing, UcadEntity *created, const UcadEntity *saved, double nx0, double ny0,
                       double nx1, double ny1)
{
    const char *label = entity_string(drawing, saved->text0);
    if (!label[0]) {
        clear_label_fields(created);
        return;
    }
    double along = saved->u3;
    if (!isfinite(along)) {
        along = 0.5;
    }
    if (along < 0.0) {
        along = 0.0;
    }
    if (along > 1.0) {
        along = 1.0;
    }
    double sdx = saved->x2 - saved->x;
    double sdy = saved->y2 - saved->y;
    double slen = hypot(sdx, sdy);
    double ux = slen > 0.0 ? sdx / slen : 1.0;
    double uy = slen > 0.0 ? sdy / slen : 0.0;
    double ax = saved->x + along * sdx;
    double ay = saved->y + along * sdy;
    double ndx = nx1 - nx0;
    double ndy = ny1 - ny0;
    double nlen2 = ndx * ndx + ndy * ndy;
    double new_along = 0.5;
    if (nlen2 > 0.0) {
        new_along = ((ax - nx0) * ndx + (ay - ny0) * ndy) / nlen2;
    }
    if (new_along < 0.0) {
        new_along = 0.0;
    }
    if (new_along > 1.0) {
        new_along = 1.0;
    }
    double side = saved->u4;
    if (ux * ndx + uy * ndy < 0.0) {
        side = -side;
    }
    created->text0 = saved->text0;
    created->u2 = saved->u2;
    created->u3 = new_along;
    created->u4 = side;
}

static int emit_join_line(UcadDrawing *drawing, const UcadEntity *look, double x0, double y0, double x1, double y1)
{
    UcadEntity saved = *look;
    UcadEntity *created = new_model_entity(drawing);
    if (!created) {
        return 0;
    }
    set_world_line(created, x0, y0, x1, y1);
    copy_line_look(created, &saved);
    join_label(drawing, created, &saved, x0, y0, x1, y1);
    select_add(drawing, created);
    return 1;
}

static int emit_join_poly(UcadDrawing *drawing, const UcadEntity *look, const double *xs, const double *ys, int n,
                          int closed)
{
    UcadEntity saved = *look;
    int base = drawing->vert_count;
    for (int i = 0; i < n; i++) {
        if (!push_vert(drawing, xs[i], ys[i])) {
            drawing->vert_count = base;
            return 0;
        }
    }
    UcadEntity *created = new_model_entity(drawing);
    if (!created) {
        drawing->vert_count = base;
        return 0;
    }
    copy_line_look(created, &saved);
    created->kind = UCAD_ENT_POLY;
    created->flags = closed ? UCAD_POLY_CLOSED : 0;
    created->vert0 = base;
    created->nvert = n;
    created->nz = 1.0;
    clear_label_fields(created);
    select_add(drawing, created);
    return 1;
}

static void undo_join_emits(UcadDrawing *drawing, int ent0, int vert0)
{
    for (int i = ent0; i < drawing->ent_count; i++) {
        drawing->entities[i].kind = UCAD_ENT_NONE;
        drawing->entities[i].selected = 0;
    }
    drawing->vert_count = vert0;
}

static int join_emit_open(UcadDrawing *drawing, JoinSeg *segs, int start, double *px, double *py)
{
    int free_end = segs[start].link[0] < 0 ? 0 : 1;
    int prev = -1;
    int cur = start;
    int at = free_end;
    int look = segs[start].look;
    int look_order = segs[start].order;
    join_point(&segs[cur], at, &px[0], &py[0]);
    int count = 1;
    for (int guard = 0; guard < 100000; guard++) {
        segs[cur].used = 1;
        segs[cur].emit = 1;
        if (segs[cur].order < look_order) {
            look_order = segs[cur].order;
            look = segs[cur].look;
        }
        int other = 1 - at;
        join_point(&segs[cur], other, &px[count], &py[count]);
        count++;
        int next = segs[cur].link[other];
        if (next < 0 || next == prev) {
            break;
        }
        int arrive = segs[cur].link_at[other];
        prev = cur;
        cur = next;
        at = arrive;
    }
    UcadEntity saved = drawing->entities[look];
    return emit_join_poly(drawing, &saved, px, py, count, 0);
}

static int join_emit_closed(UcadDrawing *drawing, JoinSeg *segs, int start, double *px, double *py)
{
    int look = segs[start].look;
    int look_order = segs[start].order;
    int cur = start;
    int at = 0;
    join_point(&segs[cur], at, &px[0], &py[0]);
    int count = 1;
    for (int guard = 0; guard < 100000; guard++) {
        segs[cur].used = 1;
        if (segs[cur].order < look_order) {
            look_order = segs[cur].order;
            look = segs[cur].look;
        }
        int other = 1 - at;
        int next = segs[cur].link[other];
        int arrive = segs[cur].link_at[other];
        if (next < 0 || next == start) {
            break;
        }
        join_point(&segs[cur], other, &px[count], &py[count]);
        count++;
        cur = next;
        at = arrive;
    }
    if (count < 3) {
        return 1;
    }
    UcadEntity saved = drawing->entities[look];
    if (!emit_join_poly(drawing, &saved, px, py, count, 1)) {
        return 0;
    }
    cur = start;
    at = 0;
    for (int guard = 0; guard < 100000; guard++) {
        segs[cur].emit = 1;
        int other = 1 - at;
        int next = segs[cur].link[other];
        int arrive = segs[cur].link_at[other];
        if (next < 0 || next == start) {
            break;
        }
        cur = next;
        at = arrive;
    }
    return 1;
}

int ucad_lines_join(UcadDrawing *drawing)
{
    if (!drawing) {
        return 0;
    }
    int slots = 0;
    for (int i = 0; i < drawing->ent_count; i++) {
        if (drawing->entities[i].selected && line_pickable(drawing, &drawing->entities[i])) {
            slots++;
        }
    }
    if (slots < 2) {
        return 0;
    }
    JoinLine *lines = calloc((size_t)slots, sizeof(JoinLine));
    JoinSeg *segs = calloc((size_t)slots, sizeof(JoinSeg));
    int *parent = calloc((size_t)slots, sizeof(int));
    int *gnext = calloc((size_t)slots, sizeof(int));
    int *ghead = calloc((size_t)slots, sizeof(int));
    double *px = calloc((size_t)slots + 1, sizeof(double));
    double *py = calloc((size_t)slots + 1, sizeof(double));
    if (!lines || !segs || !parent || !gnext || !ghead || !px || !py) {
        free(lines);
        free(segs);
        free(parent);
        free(gnext);
        free(ghead);
        free(px);
        free(py);
        return -1;
    }
    int n = 0;
    double scale = 1.0;
    for (int i = 0; i < drawing->ent_count; i++) {
        UcadEntity *entity = &drawing->entities[i];
        if (!entity->selected || !line_pickable(drawing, entity)) {
            continue;
        }
        double x0 = 0.0;
        double y0 = 0.0;
        double x1 = 0.0;
        double y1 = 0.0;
        if (!line_world(entity, &x0, &y0, &x1, &y1)) {
            continue;
        }
        scale = coord_scale(x0, y0, scale);
        scale = coord_scale(x1, y1, scale);
        if (!(hypot(x1 - x0, y1 - y0) > line_tol(scale))) {
            continue;
        }
        lines[n].index = i;
        lines[n].order = entity->selected;
        lines[n].x0 = x0;
        lines[n].y0 = y0;
        lines[n].x1 = x1;
        lines[n].y1 = y1;
        parent[n] = n;
        ghead[n] = -1;
        n++;
    }
    if (n < 2) {
        free(lines);
        free(segs);
        free(parent);
        free(gnext);
        free(ghead);
        free(px);
        free(py);
        return 0;
    }
    double tol = line_tol(scale);
    for (int i = 0; i < n; i++) {
        double dx = lines[i].x1 - lines[i].x0;
        double dy = lines[i].y1 - lines[i].y0;
        double len = hypot(dx, dy);
        if (!(len > tol)) {
            continue;
        }
        for (int j = i + 1; j < n; j++) {
            if (on_infinite_line(lines[j].x0, lines[j].y0, lines[i].x0, lines[i].y0, dx, dy, len, tol) &&
                on_infinite_line(lines[j].x1, lines[j].y1, lines[i].x0, lines[i].y0, dx, dy, len, tol)) {
                parent[join_find(parent, j)] = join_find(parent, i);
            }
        }
    }
    for (int i = 0; i < n; i++) {
        int root = join_find(parent, i);
        gnext[i] = ghead[root];
        ghead[root] = i;
    }
    int nseg = 0;
    for (int root = 0; root < n; root++) {
        if (ghead[root] < 0 || join_find(parent, root) != root) {
            continue;
        }
        JoinSeg *seg = &segs[nseg];
        seg->head = ghead[root];
        seg->link[0] = -1;
        seg->link[1] = -1;
        seg->nline = 0;
        seg->order = lines[seg->head].order;
        seg->look = lines[seg->head].index;
        int look_slot = seg->head;
        for (int k = seg->head; k >= 0; k = gnext[k]) {
            seg->nline++;
            if (lines[k].order < seg->order) {
                seg->order = lines[k].order;
                seg->look = lines[k].index;
                look_slot = k;
            }
        }
        double dx = lines[look_slot].x1 - lines[look_slot].x0;
        double dy = lines[look_slot].y1 - lines[look_slot].y0;
        double len = hypot(dx, dy);
        double ux = dx / len;
        double uy = dy / len;
        double min_t = 0.0;
        double max_t = len;
        seg->x0 = lines[look_slot].x0;
        seg->y0 = lines[look_slot].y0;
        seg->x1 = lines[look_slot].x1;
        seg->y1 = lines[look_slot].y1;
        for (int k = seg->head; k >= 0; k = gnext[k]) {
            double ends[2][2] = {{lines[k].x0, lines[k].y0}, {lines[k].x1, lines[k].y1}};
            for (int e = 0; e < 2; e++) {
                double t = (ends[e][0] - lines[look_slot].x0) * ux + (ends[e][1] - lines[look_slot].y0) * uy;
                if (t < min_t) {
                    min_t = t;
                    seg->x0 = ends[e][0];
                    seg->y0 = ends[e][1];
                }
                if (t > max_t) {
                    max_t = t;
                    seg->x1 = ends[e][0];
                    seg->y1 = ends[e][1];
                }
            }
        }
        nseg++;
    }
    /* An endpoint that meets more than one other endpoint is a branch and stays open. */
    for (int a = 0; a < nseg; a++) {
        for (int ea = 0; ea < 2; ea++) {
            int hits = 0;
            int best_b = -1;
            int best_eb = 0;
            double ax = 0.0;
            double ay = 0.0;
            join_point(&segs[a], ea, &ax, &ay);
            for (int b = 0; b < nseg; b++) {
                if (a == b) {
                    continue;
                }
                for (int eb = 0; eb < 2; eb++) {
                    double bx = 0.0;
                    double by = 0.0;
                    join_point(&segs[b], eb, &bx, &by);
                    if (hypot(ax - bx, ay - by) <= tol) {
                        hits++;
                        best_b = b;
                        best_eb = eb;
                    }
                }
            }
            if (hits == 1) {
                segs[a].link[ea] = best_b;
                segs[a].link_at[ea] = best_eb;
            }
        }
    }
    for (int a = 0; a < nseg; a++) {
        for (int ea = 0; ea < 2; ea++) {
            int b = segs[a].link[ea];
            if (b < 0) {
                continue;
            }
            int eb = segs[a].link_at[ea];
            if (segs[b].link[eb] != a || segs[b].link_at[eb] != ea) {
                segs[a].link[ea] = -1;
            }
        }
    }
    int ent0 = drawing->ent_count;
    int vert0 = drawing->vert_count;
    int failed = 0;
    int made = 0;
    for (int i = 0; i < nseg; i++) {
        if (segs[i].used || join_degree(&segs[i]) != 1) {
            continue;
        }
        int other = join_other_end(segs, i);
        int start = segs[other].order < segs[i].order ? other : i;
        if (!join_emit_open(drawing, segs, start, px, py)) {
            failed = 1;
            break;
        }
        made++;
    }
    if (!failed) {
        for (int i = 0; i < nseg; i++) {
            if (segs[i].used || join_degree(&segs[i]) != 2) {
                continue;
            }
            int start = i;
            int prev = -1;
            int cur = i;
            for (int guard = 0; guard < nseg + 1; guard++) {
                if (segs[cur].order < segs[start].order) {
                    start = cur;
                }
                int next = -1;
                for (int e = 0; e < 2; e++) {
                    if (segs[cur].link[e] >= 0 && segs[cur].link[e] != prev) {
                        next = segs[cur].link[e];
                    }
                }
                if (next < 0 || next == i) {
                    break;
                }
                prev = cur;
                cur = next;
            }
            if (!join_emit_closed(drawing, segs, start, px, py)) {
                failed = 1;
                break;
            }
            if (segs[start].emit) {
                made++;
            }
        }
    }
    if (!failed) {
        for (int i = 0; i < nseg; i++) {
            if (segs[i].used || segs[i].nline < 2) {
                continue;
            }
            UcadEntity saved = drawing->entities[segs[i].look];
            if (!emit_join_line(drawing, &saved, segs[i].x0, segs[i].y0, segs[i].x1, segs[i].y1)) {
                failed = 1;
                break;
            }
            segs[i].emit = 1;
            segs[i].used = 1;
            made++;
        }
    }
    if (failed) {
        undo_join_emits(drawing, ent0, vert0);
        free(lines);
        free(segs);
        free(parent);
        free(gnext);
        free(ghead);
        free(px);
        free(py);
        return -1;
    }
    if (made == 0) {
        free(lines);
        free(segs);
        free(parent);
        free(gnext);
        free(ghead);
        free(px);
        free(py);
        return 0;
    }
    for (int s = 0; s < nseg; s++) {
        if (!segs[s].emit) {
            continue;
        }
        for (int k = segs[s].head; k >= 0; k = gnext[k]) {
            UcadEntity *entity = &drawing->entities[lines[k].index];
            entity->kind = UCAD_ENT_NONE;
            entity->selected = 0;
            clear_label_fields(entity);
        }
    }
    drawing->modified = 1;
    free(lines);
    free(segs);
    free(parent);
    free(gnext);
    free(ghead);
    free(px);
    free(py);
    return 1;
}

int ucad_line_break(UcadDrawing *drawing, int index, double px, double py, double qx, double qy)
{
    if (!drawing || index < 0 || index >= drawing->ent_count) {
        return 0;
    }
    if (!isfinite(px) || !isfinite(py) || !isfinite(qx) || !isfinite(qy)) {
        return 0;
    }
    UcadEntity saved = drawing->entities[index];
    if (!line_pickable(drawing, &saved)) {
        return 0;
    }
    double x0 = 0.0;
    double y0 = 0.0;
    double x1 = 0.0;
    double y1 = 0.0;
    if (!line_world(&saved, &x0, &y0, &x1, &y1)) {
        return 0;
    }
    double dx = x1 - x0;
    double dy = y1 - y0;
    double len2 = dx * dx + dy * dy;
    double scale = coord_scale(x0, y0, 1.0);
    scale = coord_scale(x1, y1, scale);
    if (!(len2 > line_tol(scale) * line_tol(scale))) {
        return 0;
    }
    double t0 = ((px - x0) * dx + (py - y0) * dy) / len2;
    double t1 = ((qx - x0) * dx + (qy - y0) * dy) / len2;
    if (t0 > t1) {
        double swap = t0;
        t0 = t1;
        t1 = swap;
    }
    if (t0 < 0.0) {
        t0 = 0.0;
    }
    if (t1 > 1.0) {
        t1 = 1.0;
    }
    double tol = line_tol(scale) / sqrt(len2);
    int point_break = t1 - t0 <= tol;
    if (point_break && (t0 <= tol || t0 >= 1.0 - tol)) {
        return 0;
    }
    if (point_break) {
        t1 = t0;
    }
    int keep_left = t0 > tol;
    int keep_right = t1 < 1.0 - tol;
    double along = saved.u3;
    if (!isfinite(along)) {
        along = 0.5;
    }
    if (along < 0.0) {
        along = 0.0;
    }
    if (along > 1.0) {
        along = 1.0;
    }
    int has_label = entity_string(drawing, saved.text0)[0] != 0;
    int label_left = 0;
    int label_right = 0;
    double left_along = 0.0;
    double right_along = 0.0;
    if (has_label && keep_left && along <= t0 + 1.0e-9) {
        label_left = 1;
        left_along = t0 > 1.0e-12 ? along / t0 : 0.0;
    } else if (has_label && keep_right && along >= t1 - 1.0e-9) {
        label_right = 1;
        right_along = (1.0 - t1) > 1.0e-12 ? (along - t1) / (1.0 - t1) : 0.0;
    }
    double lx1 = x0 + t0 * dx;
    double ly1 = y0 + t0 * dy;
    double rx0 = x0 + t1 * dx;
    double ry0 = y0 + t1 * dy;
    if (!keep_left && !keep_right) {
        UcadEntity *entity = &drawing->entities[index];
        entity->kind = UCAD_ENT_NONE;
        entity->selected = 0;
        clear_label_fields(entity);
        drawing->modified = 1;
        return 1;
    }
    if (keep_left && keep_right) {
        UcadEntity *created = new_model_entity(drawing);
        if (!created) {
            return -1;
        }
        UcadEntity *entity = &drawing->entities[index];
        set_world_line(entity, x0, y0, lx1, ly1);
        copy_line_look(entity, &saved);
        if (label_left) {
            entity->text0 = saved.text0;
            entity->u2 = saved.u2;
            entity->u3 = left_along;
            entity->u4 = saved.u4;
        } else {
            clear_label_fields(entity);
        }
        entity->selected = 0;
        created = &drawing->entities[drawing->ent_count - 1];
        set_world_line(created, rx0, ry0, x1, y1);
        copy_line_look(created, &saved);
        if (label_right) {
            created->text0 = saved.text0;
            created->u2 = saved.u2;
            created->u3 = right_along;
            created->u4 = saved.u4;
        } else {
            clear_label_fields(created);
        }
        created->selected = 0;
        drawing->modified = 1;
        return 1;
    }
    UcadEntity *entity = &drawing->entities[index];
    if (keep_left) {
        set_world_line(entity, x0, y0, lx1, ly1);
        copy_line_look(entity, &saved);
        if (label_left) {
            entity->text0 = saved.text0;
            entity->u2 = saved.u2;
            entity->u3 = left_along;
            entity->u4 = saved.u4;
        } else {
            clear_label_fields(entity);
        }
    } else {
        set_world_line(entity, rx0, ry0, x1, y1);
        copy_line_look(entity, &saved);
        if (label_right) {
            entity->text0 = saved.text0;
            entity->u2 = saved.u2;
            entity->u3 = right_along;
            entity->u4 = saved.u4;
        } else {
            clear_label_fields(entity);
        }
    }
    entity->selected = 0;
    drawing->modified = 1;
    return 1;
}

static int trim_push(double **ts, int *n, int *cap, double t, double tol)
{
    if (!(t > tol && t < 1.0 - tol) || !isfinite(t)) {
        return 1;
    }
    for (int i = 0; i < *n; i++) {
        if (fabs((*ts)[i] - t) <= tol) {
            return 1;
        }
    }
    if (*n + 1 > *cap) {
        int next = *cap > 0 ? *cap * 2 : 8;
        double *grown = realloc(*ts, (size_t)next * sizeof(double));
        if (!grown) {
            return 0;
        }
        *ts = grown;
        *cap = next;
    }
    (*ts)[(*n)++] = t;
    return 1;
}

static int trim_cross_t(double ax, double ay, double bx, double by, double cx, double cy, double dx, double dy,
                        double umin, double umax, double *t)
{
    double rx = bx - ax;
    double ry = by - ay;
    double sx = dx - cx;
    double sy = dy - cy;
    double n1 = hypot(rx, ry);
    double n2 = hypot(sx, sy);
    double den = rx * sy - ry * sx;
    if (!(n1 > 1.0e-12) || !(n2 > 1.0e-12) || fabs(den) / (n1 * n2) < 1.0e-12) {
        return 0;
    }
    double uu = ((cx - ax) * ry - (cy - ay) * rx) / den;
    if (uu < umin - 1.0e-9 || uu > umax + 1.0e-9) {
        return 0;
    }
    *t = ((cx - ax) * sy - (cy - ay) * sx) / den;
    return isfinite(*t);
}

static int trim_on_sweep(double x0, double y0, double x1, double y1, double t, double cx, double cy, double a0,
                         double a1)
{
    double px = x0 + t * (x1 - x0);
    double py = y0 + t * (y1 - y0);
    return sweep_contains(atan2(py - cy, px - cx), a0, a1);
}

static int trim_circle_hits(double x0, double y0, double x1, double y1, double cx, double cy, double radius, int arc,
                            double a0, double a1, double **ts, int *n, int *cap, double tol)
{
    double dx = x1 - x0;
    double dy = y1 - y0;
    double fx = x0 - cx;
    double fy = y0 - cy;
    double aa = dx * dx + dy * dy;
    if (!(aa > 0.0) || !(radius > 0.0)) {
        return 1;
    }
    double bb = 2.0 * (fx * dx + fy * dy);
    double cc = fx * fx + fy * fy - radius * radius;
    double disc = bb * bb - 4.0 * aa * cc;
    if (disc < -1.0e-8 * aa) {
        return 1;
    }
    if (disc < 0.0) {
        disc = 0.0;
    }
    double root = sqrt(disc);
    double hit[2];
    int count = 1;
    hit[0] = (-bb - root) / (2.0 * aa);
    hit[1] = (-bb + root) / (2.0 * aa);
    if (root > 1.0e-12) {
        count = 2;
    }
    for (int i = 0; i < count; i++) {
        if (arc && !trim_on_sweep(x0, y0, x1, y1, hit[i], cx, cy, a0, a1)) {
            continue;
        }
        if (!trim_push(ts, n, cap, hit[i], tol)) {
            return 0;
        }
    }
    return 1;
}

static int trim_from_cutter(const UcadDrawing *drawing, const UcadEntity *cutter, double x0, double y0, double x1,
                            double y1, double **ts, int *n, int *cap, double tol)
{
    if (cutter->kind == UCAD_ENT_LINE) {
        double cx = 0.0;
        double cy = 0.0;
        double dx = 0.0;
        double dy = 0.0;
        double t = 0.0;
        if (!line_world(cutter, &cx, &cy, &dx, &dy)) {
            return 1;
        }
        if (trim_cross_t(x0, y0, x1, y1, cx, cy, dx, dy, 0.0, 1.0, &t) && !trim_push(ts, n, cap, t, tol)) {
            return 0;
        }
        return 1;
    }
    if (cutter->kind == UCAD_ENT_XLINE || cutter->kind == UCAD_ENT_RAY) {
        double px = 0.0;
        double py = 0.0;
        double qx = 0.0;
        double qy = 0.0;
        double t = 0.0;
        map_ocs(cutter, cutter->x, cutter->y, cutter->z, &px, &py);
        map_ocs(cutter, cutter->x + cutter->x2, cutter->y + cutter->y2, cutter->z, &qx, &qy);
        double umin = cutter->kind == UCAD_ENT_RAY ? 0.0 : -1.0e300;
        if (trim_cross_t(x0, y0, x1, y1, px, py, qx, qy, umin, 1.0e300, &t) && !trim_push(ts, n, cap, t, tol)) {
            return 0;
        }
        return 1;
    }
    if (cutter->kind == UCAD_ENT_CIRCLE || cutter->kind == UCAD_ENT_ARC) {
        if (!(cutter->u0 > 0.0)) {
            return 1;
        }
        double cx = 0.0;
        double cy = 0.0;
        double sx = 0.0;
        double sy = 0.0;
        world_xy(cutter, cutter->x, cutter->y, cutter->z, &cx, &cy);
        world_xy(cutter, cutter->x + cutter->u0, cutter->y, cutter->z, &sx, &sy);
        double radius = hypot(sx - cx, sy - cy);
        double a0 = 0.0;
        double a1 = 0.0;
        int arc = cutter->kind == UCAD_ENT_ARC;
        if (arc) {
            double ra0 = cutter->u1 * (k_pi / 180.0);
            double ra1 = cutter->u2 * (k_pi / 180.0);
            if (ra1 <= ra0) {
                ra1 += k_pi * 2.0;
            }
            world_arc_sweep(cutter, cutter->x, cutter->y, ra0, ra1, &a0, &a1);
        }
        return trim_circle_hits(x0, y0, x1, y1, cx, cy, radius, arc, a0, a1, ts, n, cap, tol);
    }
    if (cutter->kind == UCAD_ENT_POLY && poly_span_ok(drawing, cutter) && cutter->nvert >= 2) {
        int which = 0;
        int arc = 0;
        double ax = 0.0;
        double ay = 0.0;
        double bx = 0.0;
        double by = 0.0;
        double cx = 0.0;
        double cy = 0.0;
        double radius = 0.0;
        double a0 = 0.0;
        double a1 = 0.0;
        while (poly_segment_at(drawing, cutter, which, &arc, &ax, &ay, &bx, &by, &cx, &cy, &radius, &a0, &a1)) {
            if (arc) {
                if (!trim_circle_hits(x0, y0, x1, y1, cx, cy, radius, 1, a0, a1, ts, n, cap, tol)) {
                    return 0;
                }
            } else {
                double t = 0.0;
                if (trim_cross_t(x0, y0, x1, y1, ax, ay, bx, by, 0.0, 1.0, &t) && !trim_push(ts, n, cap, t, tol)) {
                    return 0;
                }
            }
            which++;
        }
    }
    return 1;
}

static int trim_collect(const UcadDrawing *drawing, int target, double x0, double y0, double x1, double y1,
                        int all_edges, double **ts, int *n, double tol)
{
    int cap = 0;
    *ts = NULL;
    *n = 0;
    for (int i = 0; i < drawing->ent_count; i++) {
        const UcadEntity *cutter = &drawing->entities[i];
        if (i == target || cutter->kind == UCAD_ENT_NONE || cutter->block_owned || layer_hidden(drawing, cutter->layer)) {
            continue;
        }
        if (!all_edges && !cutter->selected) {
            continue;
        }
        if (!trim_from_cutter(drawing, cutter, x0, y0, x1, y1, ts, n, &cap, tol)) {
            free(*ts);
            *ts = NULL;
            *n = 0;
            return 0;
        }
    }
    return 1;
}

static int trim_span(const double *ts, int n, double pick, double tol, double *left, double *right)
{
    double lo = 0.0;
    double hi = 1.0;
    int bounded = 0;
    for (int i = 0; i < n; i++) {
        if (ts[i] < pick - tol && ts[i] > lo) {
            lo = ts[i];
            bounded = 1;
        }
        if (ts[i] > pick + tol && ts[i] < hi) {
            hi = ts[i];
            bounded = 1;
        }
    }
    if (!bounded || !(hi - lo > tol)) {
        return 0;
    }
    *left = lo;
    *right = hi;
    return 1;
}

static int trim_pick_t(double x0, double y0, double x1, double y1, double x, double y, double *pick, double *tol)
{
    double dx = x1 - x0;
    double dy = y1 - y0;
    double len = hypot(dx, dy);
    double scale = coord_scale(x0, y0, 1.0);
    scale = coord_scale(x1, y1, scale);
    if (!(len > line_tol(scale))) {
        return 0;
    }
    double t = ((x - x0) * dx + (y - y0) * dy) / (len * len);
    if (t < -0.05 || t > 1.05) {
        return 0;
    }
    if (t < 0.0) {
        t = 0.0;
    }
    if (t > 1.0) {
        t = 1.0;
    }
    *pick = t;
    *tol = line_tol(scale) / len;
    return 1;
}

static int trim_line(UcadDrawing *drawing, int index, double x, double y, int all_edges)
{
    UcadEntity saved = drawing->entities[index];
    double x0 = 0.0;
    double y0 = 0.0;
    double x1 = 0.0;
    double y1 = 0.0;
    double pick = 0.0;
    double tol = 0.0;
    if (!line_pickable(drawing, &saved) || !line_world(&saved, &x0, &y0, &x1, &y1) ||
        !trim_pick_t(x0, y0, x1, y1, x, y, &pick, &tol)) {
        return 0;
    }
    double *ts = NULL;
    int n = 0;
    if (!trim_collect(drawing, index, x0, y0, x1, y1, all_edges, &ts, &n, tol)) {
        return -1;
    }
    double left = 0.0;
    double right = 1.0;
    int spanned = trim_span(ts, n, pick, tol, &left, &right);
    free(ts);
    if (!spanned) {
        return 0;
    }
    double dx = x1 - x0;
    double dy = y1 - y0;
    return ucad_line_break(drawing, index, x0 + left * dx, y0 + left * dy, x0 + right * dx, y0 + right * dy);
}

static int trim_poly_straight(const UcadDrawing *drawing, const UcadEntity *entity)
{
    if (!poly_span_ok(drawing, entity) || entity->nvert < 2 || (entity->flags & UCAD_POLY_SPLINE)) {
        return 0;
    }
    for (int i = 0; i < entity->nvert; i++) {
        const UcadVertex *vert = &drawing->verts[entity->vert0 + i];
        if (!poly_kept(entity, vert)) {
            continue;
        }
        if (fabs(vert->bulge) > 1.0e-12) {
            return 0;
        }
    }
    return 1;
}

static int trim_chain_add(double *xs, double *ys, int *n, int cap, double x, double y, double tol)
{
    if (*n > 0 && hypot(xs[*n - 1] - x, ys[*n - 1] - y) <= tol) {
        return 1;
    }
    if (*n >= cap) {
        return 0;
    }
    xs[*n] = x;
    ys[*n] = y;
    (*n)++;
    return 1;
}

static int trim_emit_poly(UcadDrawing *drawing, const UcadEntity *look, const double *xs, const double *ys, int n)
{
    if (n < 2) {
        return 1;
    }
    UcadEntity saved = *look;
    int base = drawing->vert_count;
    for (int i = 0; i < n; i++) {
        if (!push_vert(drawing, xs[i], ys[i])) {
            drawing->vert_count = base;
            return 0;
        }
    }
    UcadEntity *created = new_model_entity(drawing);
    if (!created) {
        drawing->vert_count = base;
        return 0;
    }
    copy_line_look(created, &saved);
    created->kind = UCAD_ENT_POLY;
    created->flags = 0;
    created->vert0 = base;
    created->nvert = n;
    created->nz = 1.0;
    created->selected = 0;
    clear_label_fields(created);
    return 1;
}

static void trim_rollback(UcadDrawing *drawing, int ent0, int vert0)
{
    for (int i = ent0; i < drawing->ent_count; i++) {
        drawing->entities[i].kind = UCAD_ENT_NONE;
        drawing->entities[i].selected = 0;
    }
    drawing->vert_count = vert0;
}

static int trim_poly(UcadDrawing *drawing, int index, double x, double y, int all_edges)
{
    UcadEntity saved = drawing->entities[index];
    if (!entity_pickable(drawing, &saved) || saved.kind != UCAD_ENT_POLY || !trim_poly_straight(drawing, &saved)) {
        return 2;
    }
    int closed = (saved.flags & UCAD_POLY_CLOSED) != 0;
    int n = 0;
    for (int i = 0; i < saved.nvert; i++) {
        if (poly_kept(&saved, &drawing->verts[saved.vert0 + i])) {
            n++;
        }
    }
    int nseg = closed ? n : n - 1;
    if (n < 2 || nseg < 1) {
        return 2;
    }
    double *xs = calloc((size_t)n, sizeof(double));
    double *ys = calloc((size_t)n, sizeof(double));
    if (!xs || !ys) {
        free(xs);
        free(ys);
        return -1;
    }
    int kept = 0;
    for (int i = 0; i < saved.nvert; i++) {
        const UcadVertex *vert = &drawing->verts[saved.vert0 + i];
        if (!poly_kept(&saved, vert)) {
            continue;
        }
        map_ocs(&saved, vert->x, vert->y, vert->z, &xs[kept], &ys[kept]);
        kept++;
    }
    int which = -1;
    double best = -1.0;
    double pick = 0.0;
    double tol = 0.0;
    double sx0 = 0.0;
    double sy0 = 0.0;
    double sx1 = 0.0;
    double sy1 = 0.0;
    for (int seg = 0; seg < nseg; seg++) {
        int b = closed && seg + 1 == n ? 0 : seg + 1;
        double dist = hypot(x - xs[seg], y - ys[seg]);
        double dx = xs[b] - xs[seg];
        double dy = ys[b] - ys[seg];
        double len2 = dx * dx + dy * dy;
        double t = 0.0;
        double qx = xs[seg];
        double qy = ys[seg];
        if (len2 > 0.0) {
            t = ((x - xs[seg]) * dx + (y - ys[seg]) * dy) / len2;
            if (t < 0.0) {
                t = 0.0;
            }
            if (t > 1.0) {
                t = 1.0;
            }
            qx = xs[seg] + t * dx;
            qy = ys[seg] + t * dy;
            dist = hypot(x - qx, y - qy);
        }
        if (which < 0 || dist < best) {
            which = seg;
            best = dist;
            sx0 = xs[seg];
            sy0 = ys[seg];
            sx1 = xs[b];
            sy1 = ys[b];
        }
    }
    if (which < 0 || !trim_pick_t(sx0, sy0, sx1, sy1, x, y, &pick, &tol)) {
        free(xs);
        free(ys);
        return 0;
    }
    double *ts = NULL;
    int hits = 0;
    if (!trim_collect(drawing, index, sx0, sy0, sx1, sy1, all_edges, &ts, &hits, tol)) {
        free(xs);
        free(ys);
        return -1;
    }
    double left = 0.0;
    double right = 1.0;
    int spanned = trim_span(ts, hits, pick, tol, &left, &right);
    free(ts);
    if (!spanned) {
        free(xs);
        free(ys);
        return 0;
    }
    double px0 = sx0 + left * (sx1 - sx0);
    double py0 = sy0 + left * (sy1 - sy0);
    double px1 = sx0 + right * (sx1 - sx0);
    double py1 = sy0 + right * (sy1 - sy0);
    double scale = coord_scale(sx0, sy0, 1.0);
    scale = coord_scale(sx1, sy1, scale);
    double gap = line_tol(scale);
    int cap = n + 2;
    double *cx = calloc((size_t)cap, sizeof(double));
    double *cy = calloc((size_t)cap, sizeof(double));
    double *dxs = NULL;
    double *dys = NULL;
    if (!closed) {
        dxs = calloc((size_t)cap, sizeof(double));
        dys = calloc((size_t)cap, sizeof(double));
    }
    if (!cx || !cy || (!closed && (!dxs || !dys))) {
        free(xs);
        free(ys);
        free(cx);
        free(cy);
        free(dxs);
        free(dys);
        return -1;
    }
    int ent0 = drawing->ent_count;
    int vert0 = drawing->vert_count;
    int failed = 0;
    if (closed) {
        int count = 0;
        if (right < 1.0 - tol) {
            trim_chain_add(cx, cy, &count, cap, px1, py1, gap);
        }
        int start = (which + 1) % n;
        for (int i = 0; i < n; i++) {
            int at = (start + i) % n;
            trim_chain_add(cx, cy, &count, cap, xs[at], ys[at], gap);
        }
        if (left > tol) {
            trim_chain_add(cx, cy, &count, cap, px0, py0, gap);
        }
        if (count >= 2 && !trim_emit_poly(drawing, &saved, cx, cy, count)) {
            failed = 1;
        }
    } else {
        int head = 0;
        int tail = 0;
        for (int i = 0; i <= which; i++) {
            trim_chain_add(cx, cy, &head, cap, xs[i], ys[i], gap);
        }
        if (left > tol) {
            trim_chain_add(cx, cy, &head, cap, px0, py0, gap);
        }
        if (right < 1.0 - tol) {
            trim_chain_add(dxs, dys, &tail, cap, px1, py1, gap);
        }
        for (int i = which + 1; i < n; i++) {
            trim_chain_add(dxs, dys, &tail, cap, xs[i], ys[i], gap);
        }
        if ((head >= 2 && !trim_emit_poly(drawing, &saved, cx, cy, head)) ||
            (tail >= 2 && !trim_emit_poly(drawing, &saved, dxs, dys, tail))) {
            failed = 1;
        }
    }
    free(xs);
    free(ys);
    free(cx);
    free(cy);
    free(dxs);
    free(dys);
    if (failed) {
        trim_rollback(drawing, ent0, vert0);
        return -1;
    }
    drawing->entities[index].kind = UCAD_ENT_NONE;
    drawing->entities[index].selected = 0;
    drawing->modified = 1;
    return 1;
}

static double wrap_turn(double angle)
{
    const double turn = k_pi * 2.0;
    angle = fmod(angle, turn);
    if (angle < 0.0) {
        angle += turn;
    }
    if (!(angle < turn)) {
        angle = 0.0;
    }
    return angle;
}

static int trim_push_angle(double **ang, int *n, int *cap, double angle, double tol)
{
    const double turn = k_pi * 2.0;
    if (!isfinite(angle)) {
        return 1;
    }
    angle = wrap_turn(angle);
    for (int i = 0; i < *n; i++) {
        double gap = fabs((*ang)[i] - angle);
        if (gap > k_pi) {
            gap = turn - gap;
        }
        if (gap <= tol) {
            return 1;
        }
    }
    if (*n + 1 > *cap) {
        int next = *cap > 0 ? *cap * 2 : 8;
        double *grown = realloc(*ang, (size_t)next * sizeof(double));
        if (!grown) {
            return 0;
        }
        *ang = grown;
        *cap = next;
    }
    (*ang)[(*n)++] = angle;
    return 1;
}

static int trim_segment_angles(double x0, double y0, double x1, double y1, double umin, double umax, double cx,
                               double cy, double radius, double **ang, int *n, int *cap, double tol)
{
    double dx = x1 - x0;
    double dy = y1 - y0;
    double fx = x0 - cx;
    double fy = y0 - cy;
    double aa = dx * dx + dy * dy;
    if (!(aa > 0.0) || !(radius > 0.0)) {
        return 1;
    }
    double bb = 2.0 * (fx * dx + fy * dy);
    double cc = fx * fx + fy * fy - radius * radius;
    double disc = bb * bb - 4.0 * aa * cc;
    if (disc < -1.0e-8 * aa) {
        return 1;
    }
    if (disc < 0.0) {
        disc = 0.0;
    }
    double root = sqrt(disc);
    double hit[2];
    int count = 1;
    hit[0] = (-bb - root) / (2.0 * aa);
    hit[1] = (-bb + root) / (2.0 * aa);
    if (root > 1.0e-12) {
        count = 2;
    }
    for (int i = 0; i < count; i++) {
        if (hit[i] < umin - 1.0e-9 || hit[i] > umax + 1.0e-9) {
            continue;
        }
        double px = x0 + hit[i] * dx;
        double py = y0 + hit[i] * dy;
        if (!trim_push_angle(ang, n, cap, atan2(py - cy, px - cx), tol)) {
            return 0;
        }
    }
    return 1;
}

static int trim_two_circle_angles(double cx, double cy, double radius, double ox, double oy, double orad, int limit,
                                  double a0, double a1, double **ang, int *n, int *cap, double tol)
{
    double dx = ox - cx;
    double dy = oy - cy;
    double dist = hypot(dx, dy);
    if (!(dist > 1.0e-12) || dist > radius + orad || dist < fabs(radius - orad)) {
        return 1;
    }
    double along = (radius * radius - orad * orad + dist * dist) / (2.0 * dist);
    double rise2 = radius * radius - along * along;
    if (rise2 < -1.0e-8) {
        return 1;
    }
    if (rise2 < 0.0) {
        rise2 = 0.0;
    }
    double rise = sqrt(rise2);
    double ux = dx / dist;
    double uy = dy / dist;
    double px = cx + along * ux;
    double py = cy + along * uy;
    double vx = -uy * rise;
    double vy = ux * rise;
    double hit_x[2];
    double hit_y[2];
    int count = 1;
    hit_x[0] = px + vx;
    hit_y[0] = py + vy;
    hit_x[1] = px - vx;
    hit_y[1] = py - vy;
    if (rise > 1.0e-12) {
        count = 2;
    }
    for (int i = 0; i < count; i++) {
        if (limit && !sweep_contains(atan2(hit_y[i] - oy, hit_x[i] - ox), a0, a1)) {
            continue;
        }
        if (!trim_push_angle(ang, n, cap, atan2(hit_y[i] - cy, hit_x[i] - cx), tol)) {
            return 0;
        }
    }
    return 1;
}

static int world_to_ocs(const UcadEntity *entity, double wx, double wy, double *ox, double *oy)
{
    Xform ocs = entity_ocs(entity, entity->z);
    double det = ocs.m00 * ocs.m11 - ocs.m01 * ocs.m10;
    if (!(fabs(det) > 1.0e-18)) {
        return 0;
    }
    double dx = wx - ocs.tx;
    double dy = wy - ocs.ty;
    *ox = (ocs.m11 * dx - ocs.m01 * dy) / det;
    *oy = (-ocs.m10 * dx + ocs.m00 * dy) / det;
    return isfinite(*ox) && isfinite(*oy);
}

static int trim_cutter_angles(const UcadDrawing *drawing, const UcadEntity *cutter, double cx, double cy, double radius,
                              double **ang, int *n, int *cap, double tol)
{
    if (cutter->kind == UCAD_ENT_LINE) {
        double x0 = 0.0;
        double y0 = 0.0;
        double x1 = 0.0;
        double y1 = 0.0;
        if (!line_world(cutter, &x0, &y0, &x1, &y1)) {
            return 1;
        }
        return trim_segment_angles(x0, y0, x1, y1, 0.0, 1.0, cx, cy, radius, ang, n, cap, tol);
    }
    if (cutter->kind == UCAD_ENT_XLINE || cutter->kind == UCAD_ENT_RAY) {
        double x0 = 0.0;
        double y0 = 0.0;
        double x1 = 0.0;
        double y1 = 0.0;
        map_ocs(cutter, cutter->x, cutter->y, cutter->z, &x0, &y0);
        map_ocs(cutter, cutter->x + cutter->x2, cutter->y + cutter->y2, cutter->z, &x1, &y1);
        double umin = cutter->kind == UCAD_ENT_RAY ? 0.0 : -1.0e300;
        return trim_segment_angles(x0, y0, x1, y1, umin, 1.0e300, cx, cy, radius, ang, n, cap, tol);
    }
    if (cutter->kind == UCAD_ENT_CIRCLE || cutter->kind == UCAD_ENT_ARC) {
        if (!(cutter->u0 > 0.0)) {
            return 1;
        }
        double ox = 0.0;
        double oy = 0.0;
        double sx = 0.0;
        double sy = 0.0;
        world_xy(cutter, cutter->x, cutter->y, cutter->z, &ox, &oy);
        world_xy(cutter, cutter->x + cutter->u0, cutter->y, cutter->z, &sx, &sy);
        double orad = hypot(sx - ox, sy - oy);
        double a0 = 0.0;
        double a1 = 0.0;
        int arc = cutter->kind == UCAD_ENT_ARC;
        if (arc) {
            double ra0 = cutter->u1 * (k_pi / 180.0);
            double ra1 = cutter->u2 * (k_pi / 180.0);
            if (ra1 <= ra0) {
                ra1 += k_pi * 2.0;
            }
            world_arc_sweep(cutter, cutter->x, cutter->y, ra0, ra1, &a0, &a1);
        }
        return trim_two_circle_angles(cx, cy, radius, ox, oy, orad, arc, a0, a1, ang, n, cap, tol);
    }
    if (cutter->kind == UCAD_ENT_POLY && poly_span_ok(drawing, cutter) && cutter->nvert >= 2) {
        int which = 0;
        int arc = 0;
        double x0 = 0.0;
        double y0 = 0.0;
        double x1 = 0.0;
        double y1 = 0.0;
        double ox = 0.0;
        double oy = 0.0;
        double orad = 0.0;
        double a0 = 0.0;
        double a1 = 0.0;
        while (poly_segment_at(drawing, cutter, which, &arc, &x0, &y0, &x1, &y1, &ox, &oy, &orad, &a0, &a1)) {
            int ok = arc ? trim_two_circle_angles(cx, cy, radius, ox, oy, orad, 1, a0, a1, ang, n, cap, tol)
                         : trim_segment_angles(x0, y0, x1, y1, 0.0, 1.0, cx, cy, radius, ang, n, cap, tol);
            if (!ok) {
                return 0;
            }
            which++;
        }
    }
    return 1;
}

static double norm_deg(double radians);

/* Kept arc is the complement of the gap that holds the pick, stored CCW in OCS degrees. */
static int trim_arc_degrees(const UcadEntity *entity, double cx, double cy, double radius, double w0, double w1,
                            double *u1, double *u2)
{
    double sweep = w1 - w0;
    double mid = w0 + sweep * 0.5;
    double wx0 = cx + radius * cos(w0);
    double wy0 = cy + radius * sin(w0);
    double wx1 = cx + radius * cos(w1);
    double wy1 = cy + radius * sin(w1);
    double wxm = cx + radius * cos(mid);
    double wym = cy + radius * sin(mid);
    double ox0 = 0.0;
    double oy0 = 0.0;
    double ox1 = 0.0;
    double oy1 = 0.0;
    double oxm = 0.0;
    double oym = 0.0;
    if (!world_to_ocs(entity, wx0, wy0, &ox0, &oy0) || !world_to_ocs(entity, wx1, wy1, &ox1, &oy1) ||
        !world_to_ocs(entity, wxm, wym, &oxm, &oym)) {
        return 0;
    }
    double d0 = norm_deg(atan2(oy0 - entity->y, ox0 - entity->x));
    double d1 = norm_deg(atan2(oy1 - entity->y, ox1 - entity->x));
    double dm = norm_deg(atan2(oym - entity->y, oxm - entity->x));
    double ccw = d1 - d0;
    if (ccw < 0.0) {
        ccw += 360.0;
    }
    double rel = dm - d0;
    if (rel < 0.0) {
        rel += 360.0;
    }
    if (rel <= ccw + 1.0e-4) {
        *u1 = d0;
        *u2 = d1;
    } else {
        *u1 = d1;
        *u2 = d0;
    }
    return 1;
}

static int trim_circle(UcadDrawing *drawing, int index, double x, double y, int all_edges)
{
    UcadEntity saved = drawing->entities[index];
    double cx = 0.0;
    double cy = 0.0;
    double radius = 0.0;
    if (!entity_pickable(drawing, &saved) || saved.kind != UCAD_ENT_CIRCLE ||
        !ucad_circle_world(&saved, &cx, &cy, &radius)) {
        return 2;
    }
    if (!(hypot(x - cx, y - cy) > 0.0)) {
        return 0;
    }
    double scale = coord_scale(cx, cy, radius);
    double tol = line_tol(scale) / radius;
    double *ang = NULL;
    int n = 0;
    int cap = 0;
    int failed = 0;
    for (int i = 0; i < drawing->ent_count; i++) {
        const UcadEntity *cutter = &drawing->entities[i];
        if (i == index || cutter->kind == UCAD_ENT_NONE || cutter->block_owned ||
            layer_hidden(drawing, cutter->layer)) {
            continue;
        }
        if (!all_edges && !cutter->selected) {
            continue;
        }
        if (!trim_cutter_angles(drawing, cutter, cx, cy, radius, &ang, &n, &cap, tol)) {
            failed = 1;
            break;
        }
    }
    if (failed) {
        free(ang);
        return -1;
    }
    if (n < 2) {
        free(ang);
        return 0;
    }
    for (int i = 1; i < n; i++) {
        double value = ang[i];
        int j = i;
        while (j > 0 && ang[j - 1] > value) {
            ang[j] = ang[j - 1];
            j--;
        }
        ang[j] = value;
    }
    double pick = wrap_turn(atan2(y - cy, x - cx));
    int found = 0;
    double lo = 0.0;
    double hi = 0.0;
    for (int i = 0; i < n; i++) {
        double a = ang[i];
        double b = i + 1 < n ? ang[i + 1] : ang[0] + k_pi * 2.0;
        double p = pick < a ? pick + k_pi * 2.0 : pick;
        if (p > a + tol && p < b - tol) {
            lo = a;
            hi = b;
            found = 1;
            break;
        }
    }
    free(ang);
    if (!found) {
        return 0;
    }
    double w0 = hi;
    double w1 = lo + k_pi * 2.0;
    if (!(w1 - w0 > tol)) {
        return 0;
    }
    double u1 = 0.0;
    double u2 = 0.0;
    if (!trim_arc_degrees(&saved, cx, cy, radius, w0, w1, &u1, &u2)) {
        return 0;
    }
    UcadEntity *entity = &drawing->entities[index];
    clear_label_fields(entity);
    entity->kind = UCAD_ENT_ARC;
    entity->selected = 0;
    entity->u1 = u1;
    entity->u2 = u2;
    drawing->modified = 1;
    return 1;
}

static int sweep_t(double ang, double a0, double a1, double *t)
{
    double sweep = a1 - a0;
    double rel = ang - a0;
    const double turn = k_pi * 2.0;
    if (!(fabs(sweep) > 1.0e-12)) {
        return 0;
    }
    if (sweep > 0.0) {
        while (rel < -1.0e-9) {
            rel += turn;
        }
        while (rel >= turn) {
            rel -= turn;
        }
        if (rel > sweep + 1.0e-6) {
            return 0;
        }
        if (rel < 0.0) {
            rel = 0.0;
        }
        if (rel > sweep) {
            rel = sweep;
        }
        *t = rel / sweep;
        return 1;
    }
    while (rel > 1.0e-9) {
        rel -= turn;
    }
    while (rel <= -turn) {
        rel += turn;
    }
    if (rel < sweep - 1.0e-6) {
        return 0;
    }
    if (rel > 0.0) {
        rel = 0.0;
    }
    if (rel < sweep) {
        rel = sweep;
    }
    *t = rel / sweep;
    return 1;
}

/* An arc has ends, so one cutting edge shortens it and two edges around the pick split it. */
static int trim_arc(UcadDrawing *drawing, int index, double x, double y, int all_edges)
{
    UcadEntity saved = drawing->entities[index];
    double cx = 0.0;
    double cy = 0.0;
    double radius = 0.0;
    double a0 = 0.0;
    double a1 = 0.0;
    if (!entity_pickable(drawing, &saved) || saved.kind != UCAD_ENT_ARC ||
        !ucad_arc_world(&saved, &cx, &cy, &radius, &a0, &a1)) {
        return 2;
    }
    if (!(hypot(x - cx, y - cy) > 0.0)) {
        return 0;
    }
    double pick = 0.0;
    if (!sweep_t(atan2(y - cy, x - cx), a0, a1, &pick)) {
        double sx = cx + radius * cos(a0);
        double sy = cy + radius * sin(a0);
        double ex = cx + radius * cos(a1);
        double ey = cy + radius * sin(a1);
        pick = hypot(x - sx, y - sy) <= hypot(x - ex, y - ey) ? 0.0 : 1.0;
    }
    double scale = coord_scale(cx, cy, radius);
    double length = radius * fabs(a1 - a0);
    if (!(length > line_tol(scale))) {
        return 0;
    }
    double tol = line_tol(scale) / length;
    double ang_tol = line_tol(scale) / radius;
    double *angs = NULL;
    int n = 0;
    int cap = 0;
    int failed = 0;
    for (int i = 0; i < drawing->ent_count; i++) {
        const UcadEntity *cutter = &drawing->entities[i];
        if (i == index || cutter->kind == UCAD_ENT_NONE || cutter->block_owned ||
            layer_hidden(drawing, cutter->layer)) {
            continue;
        }
        if (!all_edges && !cutter->selected) {
            continue;
        }
        if (!trim_cutter_angles(drawing, cutter, cx, cy, radius, &angs, &n, &cap, ang_tol)) {
            failed = 1;
            break;
        }
    }
    if (failed) {
        free(angs);
        return -1;
    }
    double *ts = NULL;
    int nt = 0;
    int tcap = 0;
    for (int i = 0; i < n; i++) {
        double t = 0.0;
        if (!sweep_t(angs[i], a0, a1, &t)) {
            continue;
        }
        if (!trim_push(&ts, &nt, &tcap, t, tol)) {
            free(angs);
            free(ts);
            return -1;
        }
    }
    free(angs);
    double left = 0.0;
    double right = 1.0;
    int spanned = trim_span(ts, nt, pick, tol, &left, &right);
    free(ts);
    if (!spanned) {
        return 0;
    }
    int have_a = left > tol;
    int have_b = right < 1.0 - tol;
    double u1a = 0.0;
    double u2a = 0.0;
    double u1b = 0.0;
    double u2b = 0.0;
    if (have_a) {
        double w0 = a0;
        double w1 = a0 + left * (a1 - a0);
        if (!(fabs(w1 - w0) > ang_tol) || !trim_arc_degrees(&saved, cx, cy, radius, w0, w1, &u1a, &u2a)) {
            have_a = 0;
        }
    }
    if (have_b) {
        double w0 = a0 + right * (a1 - a0);
        double w1 = a1;
        if (!(fabs(w1 - w0) > ang_tol) || !trim_arc_degrees(&saved, cx, cy, radius, w0, w1, &u1b, &u2b)) {
            have_b = 0;
        }
    }
    if (!have_a && !have_b) {
        return 0;
    }
    if (have_a && have_b) {
        UcadEntity *created = new_model_entity(drawing);
        if (!created) {
            return -1;
        }
        *created = saved;
        created->selected = 0;
        clear_label_fields(created);
        created->u1 = u1b;
        created->u2 = u2b;
    }
    UcadEntity *entity = &drawing->entities[index];
    clear_label_fields(entity);
    entity->kind = UCAD_ENT_ARC;
    entity->selected = 0;
    if (have_a) {
        entity->u1 = u1a;
        entity->u2 = u2a;
    } else {
        entity->u1 = u1b;
        entity->u2 = u2b;
    }
    drawing->modified = 1;
    return 1;
}

static double trim_stroke_gap(const UcadDrawing *drawing, const UcadEntity *entity, double x, double y)
{
    if (entity->kind == UCAD_ENT_LINE) {
        double x0 = 0.0;
        double y0 = 0.0;
        double x1 = 0.0;
        double y1 = 0.0;
        if (!line_world(entity, &x0, &y0, &x1, &y1)) {
            return -1.0;
        }
        return sqrt(dist2_segment(x, y, x0, y0, x1, y1));
    }
    if (entity->kind == UCAD_ENT_CIRCLE) {
        double cx = 0.0;
        double cy = 0.0;
        double radius = 0.0;
        if (!ucad_circle_world(entity, &cx, &cy, &radius)) {
            return -1.0;
        }
        return fabs(hypot(x - cx, y - cy) - radius);
    }
    if (entity->kind == UCAD_ENT_ARC) {
        double cx = 0.0;
        double cy = 0.0;
        double radius = 0.0;
        double a0 = 0.0;
        double a1 = 0.0;
        if (!ucad_arc_world(entity, &cx, &cy, &radius, &a0, &a1)) {
            return -1.0;
        }
        double best = -1.0;
        if (angle_on_travel(atan2(y - cy, x - cx), a0, a1)) {
            best = fabs(hypot(x - cx, y - cy) - radius);
        }
        double ex = cx + radius * cos(a0);
        double ey = cy + radius * sin(a0);
        double gap = hypot(x - ex, y - ey);
        if (best < 0.0 || gap < best) {
            best = gap;
        }
        ex = cx + radius * cos(a1);
        ey = cy + radius * sin(a1);
        gap = hypot(x - ex, y - ey);
        if (gap < best) {
            best = gap;
        }
        return best;
    }
    if (entity->kind == UCAD_ENT_POLY) {
        int which = 0;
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
        double best = -1.0;
        while (poly_segment_at(drawing, entity, which, &arc, &x0, &y0, &x1, &y1, &cx, &cy, &radius, &a0, &a1)) {
            double dist2 = arc ? dist2_bulge(x, y, x0, y0, x1, y1, cx, cy, radius, a0, a1)
                               : dist2_segment(x, y, x0, y0, x1, y1);
            double gap = sqrt(dist2);
            if (best < 0.0 || gap < best) {
                best = gap;
            }
            which++;
        }
        return best;
    }
    return -1.0;
}

int ucad_trim_target_at(const UcadDrawing *drawing, double x, double y, double pad)
{
    if (!drawing || !isfinite(x) || !isfinite(y)) {
        return -1;
    }
    if (!isfinite(pad) || pad < 0.0) {
        pad = 0.0;
    }
    int found = -1;
    double best = 0.0;
    int best_selected = 0;
    double tie = line_tol(coord_scale(x, y, 1.0));
    for (int i = 0; i < drawing->ent_count; i++) {
        const UcadEntity *entity = &drawing->entities[i];
        if (!entity_pickable(drawing, entity)) {
            continue;
        }
        double gap = trim_stroke_gap(drawing, entity, x, y);
        if (gap < 0.0 || gap > pad) {
            continue;
        }
        int selected = entity->selected != 0;
        int take = found < 0 || gap < best - tie;
        if (!take && gap <= best + tie && !selected && best_selected) {
            take = 1;
        }
        if (!take) {
            continue;
        }
        found = i;
        best = gap;
        best_selected = selected;
    }
    return found;
}

int ucad_entity_trim(UcadDrawing *drawing, int index, double x, double y, int all_edges)
{
    if (!drawing || index < 0 || index >= drawing->ent_count || !isfinite(x) || !isfinite(y)) {
        return 0;
    }
    const UcadEntity *entity = &drawing->entities[index];
    if (entity->kind == UCAD_ENT_NONE || entity->block_owned || layer_hidden(drawing, entity->layer)) {
        return 0;
    }
    if (entity->kind == UCAD_ENT_LINE) {
        return trim_line(drawing, index, x, y, all_edges);
    }
    if (entity->kind == UCAD_ENT_POLY) {
        return trim_poly(drawing, index, x, y, all_edges);
    }
    if (entity->kind == UCAD_ENT_CIRCLE) {
        return trim_circle(drawing, index, x, y, all_edges);
    }
    if (entity->kind == UCAD_ENT_ARC) {
        return trim_arc(drawing, index, x, y, all_edges);
    }
    return 2;
}

static double norm_deg(double radians)
{
    double deg = radians * (180.0 / k_pi);
    if (!isfinite(deg)) {
        return 0.0;
    }
    deg = fmod(deg, 360.0);
    if (deg < 0.0) {
        deg += 360.0;
    }
    if (!(deg < 360.0)) {
        deg = 0.0;
    }
    return deg;
}

static void drop_new_entities(UcadDrawing *drawing, int begin)
{
    for (int i = begin; i < drawing->ent_count; i++) {
        drawing->entities[i].kind = UCAD_ENT_NONE;
        drawing->entities[i].selected = 0;
    }
}

static int explode_poly(UcadDrawing *drawing, int index)
{
    UcadEntity source = drawing->entities[index];
    if (source.kind != UCAD_ENT_POLY || !poly_span_ok(drawing, &source) || source.nvert < 2) {
        return 0;
    }
    int begin = drawing->ent_count;
    int made = 0;
    int which = 0;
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
    while (poly_segment_at(drawing, &source, which, &arc, &x0, &y0, &x1, &y1, &cx, &cy, &radius, &a0, &a1)) {
        which++;
        if (!arc) {
            double scale = coord_scale(x0, y0, 1.0);
            scale = coord_scale(x1, y1, scale);
            if (!(hypot(x1 - x0, y1 - y0) > line_tol(scale))) {
                continue;
            }
        }
        UcadEntity *created = new_model_entity(drawing);
        if (!created) {
            drop_new_entities(drawing, begin);
            return -1;
        }
        if (arc) {
            double start_rad = a0;
            double end_rad = a1;
            if (a1 < a0) {
                start_rad = a1;
                end_rad = a0;
            }
            created->kind = UCAD_ENT_ARC;
            created->x = cx;
            created->y = cy;
            created->u0 = radius;
            created->u1 = norm_deg(start_rad);
            created->u2 = norm_deg(end_rad);
            created->nz = 1.0;
        } else {
            set_world_line(created, x0, y0, x1, y1);
        }
        copy_line_look(created, &source);
        created->flags = 0;
        created->selected = 0;
        made++;
    }
    if (made <= 0) {
        return 0;
    }
    drawing->entities[index].kind = UCAD_ENT_NONE;
    drawing->entities[index].selected = 0;
    return made;
}

/* World displacement, expressed in this entity's plane. N=(0,0,1) stays (dx,dy).
   N=(0,0,-1) becomes (-dx,dy), which is a move to the right in world space. */
static int move_delta(const UcadEntity *entity, double dx, double dy, double *ox, double *oy)
{
    Xform ocs = entity_ocs(entity, 0.0);
    double det = ocs.m00 * ocs.m11 - ocs.m01 * ocs.m10;
    if (!(fabs(det) > 1.0e-18)) {
        return 0;
    }
    *ox = (ocs.m11 * dx - ocs.m01 * dy) / det;
    *oy = (-ocs.m10 * dx + ocs.m00 * dy) / det;
    return 1;
}

static void move_point(double *x, double *y, double ox, double oy)
{
    *x += ox;
    *y += oy;
}

static int move_verts(UcadDrawing *drawing, const UcadEntity *entity, double ox, double oy)
{
    if (entity->nvert <= 0 || !drawing->verts || entity->vert0 < 0 ||
        entity->vert0 + entity->nvert > drawing->vert_count) {
        return 0;
    }
    for (int i = 0; i < entity->nvert; i++) {
        drawing->verts[entity->vert0 + i].x += ox;
        drawing->verts[entity->vert0 + i].y += oy;
    }
    return 1;
}

static int move_capable(const UcadEntity *entity)
{
    switch (entity->kind) {
    case UCAD_ENT_LINE:
    case UCAD_ENT_POINT:
    case UCAD_ENT_CIRCLE:
    case UCAD_ENT_ARC:
    case UCAD_ENT_ELLIPSE:
    case UCAD_ENT_TEXT:
    case UCAD_ENT_INSERT:
    case UCAD_ENT_XLINE:
    case UCAD_ENT_RAY:
    case UCAD_ENT_TOLERANCE:
    case UCAD_ENT_MLEADER:
    case UCAD_ENT_DIM:
        return 1;
    case UCAD_ENT_POLY:
    case UCAD_ENT_SPLINE:
    case UCAD_ENT_HATCH:
    case UCAD_ENT_SOLID:
    case UCAD_ENT_TRACE:
    case UCAD_ENT_MLINE:
    case UCAD_ENT_WIPEOUT:
        return entity->nvert > 0;
    default:
        return 0;
    }
}

static int move_entity(UcadDrawing *drawing, UcadEntity *entity, double dx, double dy)
{
    double ox = 0.0;
    double oy = 0.0;
    if (!move_delta(entity, dx, dy, &ox, &oy)) {
        return 0;
    }
    switch (entity->kind) {
    case UCAD_ENT_LINE:
        move_point(&entity->x, &entity->y, ox, oy);
        move_point(&entity->x2, &entity->y2, ox, oy);
        return 1;
    case UCAD_ENT_POINT:
    case UCAD_ENT_CIRCLE:
    case UCAD_ENT_ARC:
    case UCAD_ENT_ELLIPSE:
    case UCAD_ENT_INSERT:
    case UCAD_ENT_XLINE:
    case UCAD_ENT_RAY:
    case UCAD_ENT_TOLERANCE:
        move_point(&entity->x, &entity->y, ox, oy);
        return 1;
    case UCAD_ENT_TEXT:
        move_point(&entity->x, &entity->y, ox, oy);
        move_point(&entity->x2, &entity->y2, ox, oy);
        return 1;
    case UCAD_ENT_DIM:
        move_point(&entity->x, &entity->y, ox, oy);
        move_point(&entity->x2, &entity->y2, ox, oy);
        move_point(&entity->u0, &entity->u1, ox, oy);
        return 1;
    case UCAD_ENT_MLEADER:
        if (entity->nvert > 0 && !move_verts(drawing, entity, ox, oy)) {
            return 0;
        }
        move_point(&entity->x, &entity->y, ox, oy);
        return 1;
    case UCAD_ENT_POLY:
    case UCAD_ENT_SPLINE:
    case UCAD_ENT_HATCH:
    case UCAD_ENT_SOLID:
    case UCAD_ENT_TRACE:
    case UCAD_ENT_MLINE:
    case UCAD_ENT_WIPEOUT:
        return move_verts(drawing, entity, ox, oy);
    default:
        return 0;
    }
}

int ucad_entities_move(UcadDrawing *drawing, double dx, double dy)
{
    if (!drawing || !isfinite(dx) || !isfinite(dy)) {
        return 0;
    }
    int zero = dx == 0.0 && dy == 0.0;
    int count = 0;
    for (int i = 0; i < drawing->ent_count; i++) {
        UcadEntity *entity = &drawing->entities[i];
        if (!entity->selected || entity->block_owned || !move_capable(entity)) {
            continue;
        }
        if (zero) {
            count++;
            continue;
        }
        if (move_entity(drawing, entity, dx, dy)) {
            count++;
        }
    }
    if (count > 0 && !zero) {
        drawing->modified = 1;
    }
    return count > 0;
}

static int reflect_world(double x, double y, double ax, double ay, double bx, double by, double *ox, double *oy)
{
    double dx = bx - ax;
    double dy = by - ay;
    double len2 = dx * dx + dy * dy;
    if (!(len2 > 1.0e-18)) {
        return 0;
    }
    double t = ((x - ax) * dx + (y - ay) * dy) / len2;
    *ox = 2.0 * (ax + t * dx) - x;
    *oy = 2.0 * (ay + t * dy) - y;
    return isfinite(*ox) && isfinite(*oy);
}

static int world_on_plane(const UcadEntity *entity, double wx, double wy, double z, double *ox, double *oy)
{
    Xform ocs = entity_ocs(entity, z);
    double det = ocs.m00 * ocs.m11 - ocs.m01 * ocs.m10;
    if (!(fabs(det) > 1.0e-18)) {
        return 0;
    }
    double dx = wx - ocs.tx;
    double dy = wy - ocs.ty;
    *ox = (ocs.m11 * dx - ocs.m01 * dy) / det;
    *oy = (-ocs.m10 * dx + ocs.m00 * dy) / det;
    return isfinite(*ox) && isfinite(*oy);
}

/* Stored plane point, reflected across the world line. */
static int reflect_stored(const UcadEntity *entity, double x, double y, double z, double ax, double ay, double bx,
                          double by, double *ox, double *oy)
{
    double wx = 0.0;
    double wy = 0.0;
    world_xy(entity, x, y, z, &wx, &wy);
    double rx = 0.0;
    double ry = 0.0;
    if (!reflect_world(wx, wy, ax, ay, bx, by, &rx, &ry)) {
        return 0;
    }
    return world_on_plane(entity, rx, ry, z, ox, oy);
}

static double wrap_deg(double deg)
{
    if (!isfinite(deg)) {
        return 0.0;
    }
    deg = deg - floor(deg / 360.0) * 360.0;
    if (deg < 0.0) {
        deg += 360.0;
    }
    if (deg >= 360.0) {
        deg -= 360.0;
    }
    return deg;
}

/* MIRRTEXT 0: a reflected baseline that would read backwards is turned upright. */
static double readable_deg(double deg)
{
    deg = wrap_deg(deg);
    if (deg > 90.0 && deg < 270.0) {
        deg = wrap_deg(deg + 180.0);
    }
    return deg;
}

static int length_prec(int prec)
{
    if (prec < 0) {
        return 0;
    }
    if (prec > 8) {
        return 8;
    }
    return prec;
}

static void format_fixed(char *out, size_t out_n, long long scaled, int prec)
{
    if (prec <= 0) {
        snprintf(out, out_n, "%lld", scaled);
        return;
    }
    long long scale = 1;
    for (int i = 0; i < prec; i++) {
        scale *= 10;
    }
    long long whole = scaled / scale;
    long long frac = scaled % scale;
    if (frac < 0) {
        frac = -frac;
    }
    snprintf(out, out_n, "%lld.%0*lld", whole, prec, frac);
}

static int gcd_positive(int a, int b)
{
    if (a < 0) {
        a = -a;
    }
    if (b < 0) {
        b = -b;
    }
    while (b) {
        int t = a % b;
        a = b;
        b = t;
    }
    return a > 0 ? a : 1;
}

/* Architectural and engineering treat one drawing unit as one inch.
   Zero feet and a precisely zero inch are left off. A blank result becomes 0". */
static void format_feet_decimal(int prec, double inches, char *out, size_t out_n)
{
    prec = length_prec(prec);
    double mag = fabs(inches);
    double scale = 1.0;
    for (int i = 0; i < prec; i++) {
        scale *= 10.0;
    }
    double scaled_d = floor(mag * scale + 0.5);
    if (!(scaled_d < 9.0e15)) {
        snprintf(out, out_n, "%.*f\"", prec, mag);
        return;
    }
    long long scaled = (long long)scaled_d;
    long long per_foot = 12;
    for (int i = 0; i < prec; i++) {
        per_foot *= 10;
    }
    long long feet = scaled / per_foot;
    long long inch_s = scaled % per_foot;
    if (feet == 0 && inch_s == 0) {
        snprintf(out, out_n, "0\"");
        return;
    }
    if (feet == 0) {
        char inches_text[40];
        format_fixed(inches_text, sizeof inches_text, inch_s, prec);
        snprintf(out, out_n, "%s\"", inches_text);
        return;
    }
    if (inch_s == 0) {
        snprintf(out, out_n, "%lld'", feet);
        return;
    }
    char inches_text[40];
    format_fixed(inches_text, sizeof inches_text, inch_s, prec);
    snprintf(out, out_n, "%lld'-%s\"", feet, inches_text);
}

static void format_fraction_parts(long long whole, int numer, int denom, int feet, int inch_mark, char *out,
                                  size_t out_n)
{
    if (numer > 0 && denom > 0) {
        int g = gcd_positive(numer, denom);
        numer /= g;
        denom /= g;
    }
    int zero_inches = whole == 0 && numer == 0;
    const char *mark = inch_mark ? "\"" : "";
    if (feet == 0 && zero_inches) {
        snprintf(out, out_n, inch_mark ? "0\"" : "0");
        return;
    }
    if (feet == 0) {
        if (numer == 0) {
            snprintf(out, out_n, "%lld%s", whole, mark);
        } else if (whole == 0) {
            snprintf(out, out_n, "%d/%d%s", numer, denom, mark);
        } else {
            snprintf(out, out_n, "%lld %d/%d%s", whole, numer, denom, mark);
        }
        return;
    }
    if (zero_inches) {
        snprintf(out, out_n, "%d'", feet);
        return;
    }
    if (numer == 0) {
        snprintf(out, out_n, "%d'-%lld\"", feet, whole);
    } else if (whole == 0) {
        snprintf(out, out_n, "%d'-0 %d/%d\"", feet, numer, denom);
    } else {
        snprintf(out, out_n, "%d'-%lld %d/%d\"", feet, whole, numer, denom);
    }
}

static void format_architectural(int prec, double inches, char *out, size_t out_n)
{
    prec = length_prec(prec);
    int den = prec <= 0 ? 1 : (1 << prec);
    double mag = fabs(inches);
    double quanta_d = floor(mag * (double)den + 0.5);
    if (!(quanta_d < 9.0e15)) {
        snprintf(out, out_n, "%.0f\"", mag);
        return;
    }
    long long quanta = (long long)quanta_d;
    long long per_foot = 12LL * (long long)den;
    long long feet = quanta / per_foot;
    long long inch_q = quanta % per_foot;
    long long whole = inch_q / den;
    int numer = (int)(inch_q % den);
    if (feet > 2147483647LL) {
        snprintf(out, out_n, "%.0f\"", mag);
        return;
    }
    format_fraction_parts(whole, numer, den, (int)feet, 1, out, out_n);
}

static void format_fractional(int prec, double value, char *out, size_t out_n)
{
    prec = length_prec(prec);
    int den = prec <= 0 ? 1 : (1 << prec);
    double mag = fabs(value);
    double quanta_d = floor(mag * (double)den + 0.5);
    if (!(quanta_d < 9.0e15)) {
        snprintf(out, out_n, "%.0f", mag);
        return;
    }
    long long quanta = (long long)quanta_d;
    long long whole = quanta / den;
    int numer = (int)(quanta % den);
    format_fraction_parts(whole, numer, den, 0, 0, out, out_n);
}

static void format_length(int lunits, int prec, double value, char *out, size_t out_n)
{
    prec = length_prec(prec);
    if (!isfinite(value)) {
        snprintf(out, out_n, "%s", "0");
        return;
    }
    if (lunits == 1) {
        snprintf(out, out_n, "%.*E", prec, value);
        return;
    }
    if (lunits == 3) {
        format_feet_decimal(prec, value, out, out_n);
        return;
    }
    if (lunits == 4) {
        format_architectural(prec, value, out, out_n);
        return;
    }
    if (lunits == 5) {
        format_fractional(prec, value, out, out_n);
        return;
    }
    snprintf(out, out_n, "%.*f", prec, value);
}

void ucad_format_length(const UcadDrawing *drawing, double value, char *out, size_t out_n)
{
    if (!out || out_n == 0) {
        return;
    }
    int lunits = 2;
    int prec = 4;
    if (drawing) {
        if (drawing->lunits >= 1 && drawing->lunits <= 5) {
            lunits = drawing->lunits;
        }
        if (drawing->luprec >= 0 && drawing->luprec <= 8) {
            prec = drawing->luprec;
        }
    }
    format_length(lunits, prec, value, out, out_n);
}

static void format_dms_value(int prec, double degrees, char *out, size_t out_n)
{
    if (prec < 0) {
        prec = 0;
    }
    if (prec > 8) {
        prec = 8;
    }
    double mag = fabs(degrees);
    int deg = (int)floor(mag);
    double mins = (mag - (double)deg) * 60.0;
    int minute = (int)floor(mins);
    double sec = (mins - (double)minute) * 60.0;
    if (minute >= 60) {
        minute = 0;
        deg++;
    }
    if (prec <= 0) {
        snprintf(out, out_n, "%dd", deg);
        return;
    }
    if (prec == 1) {
        snprintf(out, out_n, "%dd%02d'", deg, minute);
        return;
    }
    int sec_prec = prec - 2;
    if (sec_prec < 0) {
        sec_prec = 0;
    }
    snprintf(out, out_n, "%dd%02d'%0*.*f\"", deg, minute, sec_prec + 3, sec_prec, sec);
}

void ucad_format_angle(const UcadDrawing *drawing, double degrees, char *out, size_t out_n)
{
    if (!out || out_n == 0) {
        return;
    }
    int aunits = 0;
    int prec = 0;
    if (drawing) {
        if (drawing->aunits >= 0 && drawing->aunits <= 4) {
            aunits = drawing->aunits;
        }
        if (drawing->auprec >= 0 && drawing->auprec <= 8) {
            prec = drawing->auprec;
        }
    }
    double deg = fmod(degrees, 360.0);
    if (deg < 0.0) {
        deg += 360.0;
    }
    if (deg >= 360.0) {
        deg = 0.0;
    }
    if (aunits == 1) {
        format_dms_value(prec, deg, out, out_n);
        return;
    }
    if (aunits == 2) {
        snprintf(out, out_n, "%.*fg", prec, deg * (10.0 / 9.0));
        return;
    }
    if (aunits == 3) {
        snprintf(out, out_n, "%.*fr", prec, deg * (k_pi / 180.0));
        return;
    }
    if (aunits == 4) {
        double bearing = fmod(90.0 - deg, 360.0);
        if (bearing < 0.0) {
            bearing += 360.0;
        }
        char ns = 'N';
        char ew = 'E';
        double show = bearing;
        if (bearing > 90.0 && bearing <= 180.0) {
            ns = 'S';
            show = 180.0 - bearing;
            ew = 'E';
        } else if (bearing > 180.0 && bearing <= 270.0) {
            ns = 'S';
            show = bearing - 180.0;
            ew = 'W';
        } else if (bearing > 270.0) {
            ns = 'N';
            show = 360.0 - bearing;
            ew = 'W';
        }
        if (show < 1e-9) {
            snprintf(out, out_n, "%c", ns);
            return;
        }
        char dms[64];
        format_dms_value(prec, show, dms, sizeof dms);
        snprintf(out, out_n, "%c %s %c", ns, dms, ew);
        return;
    }
    snprintf(out, out_n, "%.*f", prec, deg);
}

/* Picometers have no $INSUNITS code. This value is a typed suffix only. */
enum { k_suffix_picometer = 100 };

/* Meters in one unit of that $INSUNITS code. 0 is unitless. */
static double meters_per_unit(int code)
{
    switch (code) {
    case 1:
        return 0.0254;
    case 2:
        return 0.3048;
    case 3:
        return 1609.344;
    case 4:
        return 0.001;
    case 5:
        return 0.01;
    case 6:
        return 1.0;
    case 7:
        return 1000.0;
    case 8:
        return 2.54e-8;
    case 9:
        return 2.54e-5;
    case 10:
        return 0.9144;
    case 11:
        return 1.0e-10;
    case 12:
        return 1.0e-9;
    case 13:
        return 1.0e-6;
    case 14:
        return 0.1;
    case 15:
        return 10.0;
    case 16:
        return 100.0;
    case 17:
        return 1.0e9;
    case 18:
        return 149597870700.0;
    case 19:
        return 9.4607304725808e15;
    case 20:
        return 3.0856775814913673e16;
    case 21:
        return 1200.0 / 3937.0;
    default:
        return 0.0;
    }
}

static int convert_length(int insunits, int from_code, double amount, double *out, char *error, size_t error_n)
{
    if (!out) {
        return 0;
    }
    if (from_code == 0) {
        *out = amount;
        return 1;
    }
    int feet_or_inch = from_code == 1 || from_code == 2;
    if (insunits == 0) {
        if (!feet_or_inch) {
            if (error && error_n > 0) {
                snprintf(error, error_n, "Drawing unit is unitless");
            }
            return -1;
        }
        *out = from_code == 2 ? amount * 12.0 : amount;
        return 1;
    }
    double from_m = from_code == k_suffix_picometer ? 1.0e-12 : meters_per_unit(from_code);
    double to_m = meters_per_unit(insunits);
    if (!(from_m > 0.0) || !(to_m > 0.0) || !isfinite(amount)) {
        if (error && error_n > 0) {
            snprintf(error, error_n, "Drawing unit is unitless");
        }
        return -1;
    }
    *out = amount * from_m / to_m;
    return isfinite(*out) ? 1 : 0;
}

static int match_suffix(const char *p, const char *word, const char **end)
{
    const char *s = p;
    while (*word) {
        if (tolower((unsigned char)*s) != (unsigned char)*word) {
            return 0;
        }
        s++;
        word++;
    }
    *end = s;
    return 1;
}

/* Longest name first, so mil wins over mi, mm wins over m, and pm wins over m.
   A is an angstrom only when the next character is not a letter. */
static int read_suffix(const char *p, int *code, const char **end)
{
    const char *next = p;
    if (match_suffix(p, "mil", &next)) {
        *code = 9;
        *end = next;
        return 1;
    }
    if (match_suffix(p, "pm", &next)) {
        *code = k_suffix_picometer;
        *end = next;
        return 1;
    }
    if (match_suffix(p, "mm", &next) || match_suffix(p, "cm", &next) || match_suffix(p, "km", &next) ||
        match_suffix(p, "nm", &next) || match_suffix(p, "um", &next) || match_suffix(p, "mi", &next) ||
        match_suffix(p, "in", &next) || match_suffix(p, "ft", &next) || match_suffix(p, "yd", &next) ||
        match_suffix(p, "dm", &next) || match_suffix(p, "m", &next)) {
        if (tolower((unsigned char)p[0]) == 'm' && tolower((unsigned char)p[1]) == 'm') {
            *code = 4;
        } else if (tolower((unsigned char)p[0]) == 'c') {
            *code = 5;
        } else if (tolower((unsigned char)p[0]) == 'k') {
            *code = 7;
        } else if (tolower((unsigned char)p[0]) == 'n') {
            *code = 12;
        } else if (tolower((unsigned char)p[0]) == 'u') {
            *code = 13;
        } else if (tolower((unsigned char)p[0]) == 'm' && tolower((unsigned char)p[1]) == 'i') {
            *code = 3;
        } else if (tolower((unsigned char)p[0]) == 'i') {
            *code = 1;
        } else if (tolower((unsigned char)p[0]) == 'f') {
            *code = 2;
        } else if (tolower((unsigned char)p[0]) == 'y') {
            *code = 10;
        } else if (tolower((unsigned char)p[0]) == 'd') {
            *code = 14;
        } else {
            *code = 6;
        }
        *end = next;
        return 1;
    }
    if (*p == '\'') {
        *code = 2;
        *end = p + 1;
        return 1;
    }
    if (*p == '"') {
        *code = 1;
        *end = p + 1;
        return 1;
    }
    if (match_suffix(p, "a", &next) && !isalpha((unsigned char)*next)) {
        *code = 11;
        *end = next;
        return 1;
    }
    return 0;
}

int ucad_parse_measure(const UcadDrawing *drawing, const char *text, double *out, const char **end, char *error,
                       size_t error_n)
{
    if (end) {
        *end = text ? text : "";
    }
    if (!text || !out) {
        return 0;
    }
    const char *p = text;
    int sign = 1;
    if (*p == '+') {
        p++;
    } else if (*p == '-') {
        sign = -1;
        p++;
    }
    char *stop = NULL;
    double lead = strtod(p, &stop);
    if (stop == p || !isfinite(lead)) {
        return 0;
    }
    p = stop;
    int ins = drawing ? drawing->insunits : 0;
    if (*p == '/') {
        p++;
        double den = strtod(p, &stop);
        if (stop == p || !(den > 0.0) || !isfinite(den)) {
            return 0;
        }
        p = stop;
        if (*p != '"') {
            return 0;
        }
        p++;
        double drawn = 0.0;
        int conv = convert_length(ins, 1, lead / den, &drawn, error, error_n);
        if (conv < 0) {
            if (end) {
                *end = p;
            }
            return -1;
        }
        if (conv == 0) {
            return 0;
        }
        *out = sign * drawn;
        if (end) {
            *end = p;
        }
        return 1;
    }
    if (*p == '\'') {
        p++;
        double inches = lead * 12.0;
        if (*p == '-') {
            p++;
        }
        if (*p == '.' || (*p >= '0' && *p <= '9')) {
            double inch = strtod(p, &stop);
            if (stop == p || !isfinite(inch)) {
                return 0;
            }
            p = stop;
            if (*p == '/') {
                p++;
                double den = strtod(p, &stop);
                if (stop == p || !(den > 0.0)) {
                    return 0;
                }
                p = stop;
                inches += inch / den;
            } else {
                inches += inch;
                if (*p == '-') {
                    p++;
                    double numer = strtod(p, &stop);
                    if (stop == p || !isfinite(numer)) {
                        return 0;
                    }
                    p = stop;
                    if (*p != '/') {
                        return 0;
                    }
                    p++;
                    double den = strtod(p, &stop);
                    if (stop == p || !(den > 0.0)) {
                        return 0;
                    }
                    p = stop;
                    inches += numer / den;
                }
            }
        }
        if (*p == '"') {
            p++;
        }
        double drawn = 0.0;
        int conv = convert_length(ins, 1, inches, &drawn, error, error_n);
        if (conv < 0) {
            if (end) {
                *end = p;
            }
            return -1;
        }
        if (conv == 0) {
            return 0;
        }
        *out = sign * drawn;
        if (end) {
            *end = p;
        }
        return 1;
    }
    int code = 0;
    const char *suffix_end = p;
    if (*p && (isalpha((unsigned char)*p) || *p == '"')) {
        if (!read_suffix(p, &code, &suffix_end)) {
            return 0;
        }
        p = suffix_end;
    }
    double drawn = 0.0;
    int conv = convert_length(ins, code, lead, &drawn, error, error_n);
    if (conv < 0) {
        if (end) {
            *end = p;
        }
        return -1;
    }
    if (conv == 0) {
        return 0;
    }
    *out = sign * drawn;
    if (end) {
        *end = p;
    }
    return 1;
}

static void dim_format(const UcadDrawing *drawing, const UcadEntity *entity, double measure, char *out, size_t out_n)
{
    if (!out || out_n == 0) {
        return;
    }
    const char *over = entity ? entity_string(drawing, entity->text0) : "";
    if (over[0]) {
        snprintf(out, out_n, "%s", over);
        return;
    }
    ucad_format_length(drawing, measure, out, out_n);
}

static void dim_arrow(double tip_x, double tip_y, double dir_x, double dir_y, double length, double *out)
{
    double half = 0.18 * length;
    double px = -dir_y;
    double py = dir_x;
    double bx = tip_x + dir_x * length;
    double by = tip_y + dir_y * length;
    out[0] = tip_x;
    out[1] = tip_y;
    out[2] = bx + px * half;
    out[3] = by + py * half;
    out[4] = bx - px * half;
    out[5] = by - py * half;
}

static void dim_extension(double px, double py, double fx, double fy, double nx, double ny, double off, double gap,
                          double height, double *out)
{
    double sign = off < 0.0 ? -1.0 : 1.0;
    double inset = gap;
    if (!isfinite(inset) || inset < 0.0) {
        inset = 0.35 * height;
    }
    double half = fabs(off) * 0.5;
    if (inset > half) {
        inset = half;
    }
    out[0] = px + nx * sign * inset;
    out[1] = py + ny * sign * inset;
    out[2] = fx + nx * sign * (0.5 * height);
    out[3] = fy + ny * sign * (0.5 * height);
}

double ucad_dim_linear_angle(int lock, double rotated, double x1, double y1, double x2, double y2, double qx,
                             double qy)
{
    if (lock == 0) {
        return 0.0;
    }
    if (lock == 1) {
        return 90.0;
    }
    if (lock == 2) {
        return rotated;
    }
    double mx = (x1 + x2) * 0.5;
    double my = (y1 + y2) * 0.5;
    if (fabs(qx - mx) > fabs(qy - my)) {
        return 90.0;
    }
    return 0.0;
}

static void dim_prefixed_text(const UcadDrawing *drawing, const UcadEntity *entity, const char *prefix,
                              double measure, char *out, size_t out_n)
{
    char body[64];
    if (!out || out_n == 0) {
        return;
    }
    dim_format(drawing, entity, measure, body, sizeof body);
    if (entity && entity_string(drawing, entity->text0)[0]) {
        snprintf(out, out_n, "%s", body);
        return;
    }
    snprintf(out, out_n, "%s%s", prefix ? prefix : "", body);
}

static double wrap_pos(double angle)
{
    const double turn = k_pi * 2.0;
    if (!isfinite(angle)) {
        return 0.0;
    }
    angle = fmod(angle, turn);
    if (angle < 0.0) {
        angle += turn;
    }
    if (!(angle < turn)) {
        angle = 0.0;
    }
    return angle;
}

static int dim_geom_radius(const UcadDrawing *drawing, const UcadEntity *entity, UcadDimGeom *out)
{
    memset(out, 0, sizeof *out);
    double cx = 0.0;
    double cy = 0.0;
    double ax = 0.0;
    double ay = 0.0;
    double px = 0.0;
    double py = 0.0;
    world_xy(entity, entity->x, entity->y, entity->z, &cx, &cy);
    world_xy(entity, entity->x2, entity->y2, entity->z2, &ax, &ay);
    world_xy(entity, entity->u0, entity->u1, entity->z, &px, &py);
    if (!isfinite(cx) || !isfinite(cy) || !isfinite(ax) || !isfinite(ay) || !isfinite(px) || !isfinite(py)) {
        return 0;
    }
    double dx = ax - cx;
    double dy = ay - cy;
    double radius = hypot(dx, dy);
    if (!(radius > 1.0e-12)) {
        return 0;
    }
    dx /= radius;
    dy /= radius;
    double along = (px - cx) * dx + (py - cy) * dy;
    int outside = along > radius;
    double height = entity->u3 > 0.0 && isfinite(entity->u3) ? entity->u3 : 1.0;
    double arrow = entity->u4 > 0.0 && isfinite(entity->u4) ? entity->u4 : height;
    out->radial = 1;
    out->one_arrow = 1;
    out->measure = radius;
    out->dim[0] = cx;
    out->dim[1] = cy;
    if (outside) {
        out->dim[2] = px;
        out->dim[3] = py;
    } else {
        out->dim[2] = ax;
        out->dim[3] = ay;
    }
    dim_arrow(ax, ay, outside ? dx : -dx, outside ? dy : -dy, arrow, out->arrow0);
    out->ext0[0] = ax;
    out->ext0[1] = ay;
    out->ext0[2] = ax;
    out->ext0[3] = ay;
    out->ext1[0] = ax;
    out->ext1[1] = ay;
    out->ext1[2] = ax;
    out->ext1[3] = ay;
    double lift = height * 0.75;
    double tx = outside ? px : (cx + ax) * 0.5;
    double ty = outside ? py : (cy + ay) * 0.5;
    out->text_x = tx - dy * lift;
    out->text_y = ty + dx * lift;
    out->text_h = height;
    dim_prefixed_text(drawing, entity, "R", radius, out->text, sizeof out->text);
    return 1;
}

static int dim_geom_diameter(const UcadDrawing *drawing, const UcadEntity *entity, UcadDimGeom *out)
{
    memset(out, 0, sizeof *out);
    double cx = 0.0;
    double cy = 0.0;
    double ax = 0.0;
    double ay = 0.0;
    double px = 0.0;
    double py = 0.0;
    world_xy(entity, entity->x, entity->y, entity->z, &cx, &cy);
    world_xy(entity, entity->x2, entity->y2, entity->z2, &ax, &ay);
    world_xy(entity, entity->u0, entity->u1, entity->z, &px, &py);
    if (!isfinite(cx) || !isfinite(cy) || !isfinite(ax) || !isfinite(ay) || !isfinite(px) || !isfinite(py)) {
        return 0;
    }
    double dx = ax - cx;
    double dy = ay - cy;
    double radius = hypot(dx, dy);
    if (!(radius > 1.0e-12)) {
        return 0;
    }
    dx /= radius;
    dy /= radius;
    double along = (px - cx) * dx + (py - cy) * dy;
    int outside = along > radius;
    double height = entity->u3 > 0.0 && isfinite(entity->u3) ? entity->u3 : 1.0;
    double arrow = entity->u4 > 0.0 && isfinite(entity->u4) ? entity->u4 : height;
    double near_x = cx + dx * radius;
    double near_y = cy + dy * radius;
    double far_x = cx - dx * radius;
    double far_y = cy - dy * radius;
    int inward = !outside && 2.0 * radius >= 2.5 * arrow;
    double sense = inward ? 1.0 : -1.0;
    out->radial = 1;
    out->measure = radius * 2.0;
    out->dim[0] = far_x;
    out->dim[1] = far_y;
    if (outside) {
        out->dim[2] = px;
        out->dim[3] = py;
    } else {
        out->dim[2] = near_x;
        out->dim[3] = near_y;
    }
    dim_arrow(near_x, near_y, sense * dx, sense * dy, arrow, out->arrow0);
    dim_arrow(far_x, far_y, -sense * dx, -sense * dy, arrow, out->arrow1);
    out->ext0[0] = near_x;
    out->ext0[1] = near_y;
    out->ext0[2] = near_x;
    out->ext0[3] = near_y;
    out->ext1[0] = near_x;
    out->ext1[1] = near_y;
    out->ext1[2] = near_x;
    out->ext1[3] = near_y;
    double lift = height * 0.75;
    double tx = outside ? px : cx;
    double ty = outside ? py : cy;
    out->text_x = tx - dy * lift;
    out->text_y = ty + dx * lift;
    out->text_h = height;
    dim_prefixed_text(drawing, entity, "D", out->measure, out->text, sizeof out->text);
    return 1;
}

static void dim_angle_text(const UcadDrawing *drawing, const UcadEntity *entity, double degrees, char *out,
                           size_t out_n)
{
    if (!out || out_n == 0) {
        return;
    }
    if (entity && entity_string(drawing, entity->text0)[0]) {
        snprintf(out, out_n, "%s", entity_string(drawing, entity->text0));
        return;
    }
    ucad_format_angle(drawing, degrees, out, out_n);
}

static void dim_ray_extension(double vx, double vy, double dx, double dy, double dist, double radius, double gap,
                              double overrun, double *out)
{
    double span = fabs(dist - radius);
    double arc_x = vx + dx * radius;
    double arc_y = vy + dy * radius;
    if (!(span > gap + 1.0e-9)) {
        out[0] = arc_x;
        out[1] = arc_y;
        out[2] = arc_x;
        out[3] = arc_y;
        return;
    }
    double toward = dist < radius ? 1.0 : -1.0;
    out[0] = vx + dx * (dist + toward * gap);
    out[1] = vy + dy * (dist + toward * gap);
    out[2] = vx + dx * (radius + toward * overrun);
    out[3] = vy + dy * (radius + toward * overrun);
}

static int dim_geom_angular(const UcadDrawing *drawing, const UcadEntity *entity, UcadDimGeom *out)
{
    memset(out, 0, sizeof *out);
    double vx = 0.0;
    double vy = 0.0;
    double x1 = 0.0;
    double y1 = 0.0;
    double x2 = 0.0;
    double y2 = 0.0;
    world_xy(entity, entity->x, entity->y, entity->z, &vx, &vy);
    world_xy(entity, entity->x2, entity->y2, entity->z2, &x1, &y1);
    world_xy(entity, entity->u0, entity->u1, entity->z, &x2, &y2);
    double radius = entity->u2;
    if (!isfinite(vx) || !isfinite(vy) || !isfinite(x1) || !isfinite(y1) || !isfinite(x2) || !isfinite(y2) ||
        !isfinite(radius) || !(radius > 1.0e-12)) {
        return 0;
    }
    double d1 = hypot(x1 - vx, y1 - vy);
    double d2 = hypot(x2 - vx, y2 - vy);
    if (!(d1 > 1.0e-12) || !(d2 > 1.0e-12)) {
        return 0;
    }
    double a1 = atan2(y1 - vy, x1 - vx);
    double a2 = atan2(y2 - vy, x2 - vx);
    double ccw = wrap_pos(a2 - a1);
    double a0 = a1;
    double sweep = ccw;
    if (entity->extra0) {
        a0 = a2;
        sweep = wrap_pos(a1 - a2);
    }
    if (!(sweep > 1.0e-6)) {
        return 0;
    }
    double height = entity->u3 > 0.0 && isfinite(entity->u3) ? entity->u3 : 1.0;
    double arrow = entity->u4 > 0.0 && isfinite(entity->u4) ? entity->u4 : height;
    double gap = entity->u5;
    if (!isfinite(gap) || gap < 0.0) {
        gap = 0.35 * height;
    }
    double a_end = a0 + sweep;
    double sense = sweep * radius < 2.5 * arrow ? -1.0 : 1.0;
    double sx = vx + radius * cos(a0);
    double sy = vy + radius * sin(a0);
    double ex = vx + radius * cos(a_end);
    double ey = vy + radius * sin(a_end);
    dim_arrow(sx, sy, sense * sin(a0), sense * (-cos(a0)), arrow, out->arrow0);
    dim_arrow(ex, ey, sense * (-sin(a_end)), sense * cos(a_end), arrow, out->arrow1);
    dim_ray_extension(vx, vy, (x1 - vx) / d1, (y1 - vy) / d1, d1, radius, gap, 0.5 * height, out->ext0);
    dim_ray_extension(vx, vy, (x2 - vx) / d2, (y2 - vy) / d2, d2, radius, gap, 0.5 * height, out->ext1);
    out->dim[0] = sx;
    out->dim[1] = sy;
    out->dim[2] = sx;
    out->dim[3] = sy;
    out->arc_dim = 1;
    out->arc_cx = vx;
    out->arc_cy = vy;
    out->arc_r = radius;
    out->arc_a0 = a0;
    out->arc_a1 = a_end;
    out->measure = sweep * (180.0 / k_pi);
    double mid = a0 + sweep * 0.5;
    double lift = height * 0.75;
    out->text_x = vx + (radius + lift) * cos(mid);
    out->text_y = vy + (radius + lift) * sin(mid);
    out->text_h = height;
    dim_angle_text(drawing, entity, out->measure, out->text, sizeof out->text);
    return 1;
}

int ucad_dim_angular_wedge(double vx, double vy, double x1, double y1, double x2, double y2, double qx, double qy)
{
    double a1 = atan2(y1 - vy, x1 - vx);
    double a2 = atan2(y2 - vy, x2 - vx);
    double ap = atan2(qy - vy, qx - vx);
    double to_leg = wrap_pos(a2 - a1);
    double to_pick = wrap_pos(ap - a1);
    if (!(to_leg > 1.0e-9)) {
        return 0;
    }
    return to_pick <= to_leg + 1.0e-9 ? 0 : 1;
}

int ucad_dim_geom(const UcadDrawing *drawing, const UcadEntity *entity, UcadDimGeom *out)
{
    if (!entity || entity->kind != UCAD_ENT_DIM || !out) {
        return 0;
    }
    if (entity->flags == UCAD_DIM_RADIUS) {
        return dim_geom_radius(drawing, entity, out);
    }
    if (entity->flags == UCAD_DIM_DIAMETER) {
        return dim_geom_diameter(drawing, entity, out);
    }
    if (entity->flags == UCAD_DIM_ANGULAR) {
        return dim_geom_angular(drawing, entity, out);
    }
    memset(out, 0, sizeof *out);
    double p1x = 0.0;
    double p1y = 0.0;
    double p2x = 0.0;
    double p2y = 0.0;
    double qx = 0.0;
    double qy = 0.0;
    world_xy(entity, entity->x, entity->y, entity->z, &p1x, &p1y);
    world_xy(entity, entity->x2, entity->y2, entity->z2, &p2x, &p2y);
    world_xy(entity, entity->u0, entity->u1, entity->z, &qx, &qy);
    if (!isfinite(p1x) || !isfinite(p1y) || !isfinite(p2x) || !isfinite(p2y) || !isfinite(qx) || !isfinite(qy)) {
        return 0;
    }
    double rad = entity->u2 * (k_pi / 180.0);
    double ox = 0.0;
    double oy = 0.0;
    double tx = 0.0;
    double ty = 0.0;
    world_xy(entity, 0.0, 0.0, entity->z, &ox, &oy);
    world_xy(entity, cos(rad), sin(rad), entity->z, &tx, &ty);
    double dx = tx - ox;
    double dy = ty - oy;
    double dlen = hypot(dx, dy);
    if (!(dlen > 1.0e-18)) {
        dx = 1.0;
        dy = 0.0;
    } else {
        dx /= dlen;
        dy /= dlen;
    }
    double nx = -dy;
    double ny = dx;
    double nq = qx * nx + qy * ny;
    double n1 = p1x * nx + p1y * ny;
    double n2 = p2x * nx + p2y * ny;
    double f1x = p1x + nx * (nq - n1);
    double f1y = p1y + ny * (nq - n1);
    double f2x = p2x + nx * (nq - n2);
    double f2y = p2y + ny * (nq - n2);
    out->measure = fabs((p2x - p1x) * dx + (p2y - p1y) * dy);
    double height = entity->u3 > 0.0 && isfinite(entity->u3) ? entity->u3 : 1.0;
    double arrow = entity->u4 > 0.0 && isfinite(entity->u4) ? entity->u4 : height;
    double gap = entity->u5;
    if (!isfinite(gap) || gap < 0.0) {
        gap = 0.35 * height;
    }
    dim_extension(p1x, p1y, f1x, f1y, nx, ny, nq - n1, gap, height, out->ext0);
    dim_extension(p2x, p2y, f2x, f2y, nx, ny, nq - n2, gap, height, out->ext1);
    out->dim[0] = f1x;
    out->dim[1] = f1y;
    out->dim[2] = f2x;
    out->dim[3] = f2y;
    double ux = f2x - f1x;
    double uy = f2y - f1y;
    double span = hypot(ux, uy);
    if (span > 1.0e-12) {
        ux /= span;
        uy /= span;
    } else {
        ux = dx;
        uy = dy;
    }
    double sense = span < 2.5 * arrow ? -1.0 : 1.0;
    dim_arrow(f1x, f1y, sense * ux, sense * uy, arrow, out->arrow0);
    dim_arrow(f2x, f2y, -sense * ux, -sense * uy, arrow, out->arrow1);
    double side = (nq - (n1 + n2) * 0.5) >= 0.0 ? 1.0 : -1.0;
    double lift = height * 0.75;
    out->text_x = (f1x + f2x) * 0.5 + nx * side * lift;
    out->text_y = (f1y + f2y) * 0.5 + ny * side * lift;
    out->text_h = height;
    dim_format(drawing, entity, out->measure, out->text, sizeof out->text);
    return 1;
}

int ucad_drawing_add_dim_linear(UcadDrawing *drawing, double x1, double y1, double x2, double y2, double qx,
                                double qy, double angle_deg, const char *text_override)
{
    if (!drawing || !isfinite(x1) || !isfinite(y1) || !isfinite(x2) || !isfinite(y2) || !isfinite(qx) ||
        !isfinite(qy) || !isfinite(angle_deg)) {
        return 0;
    }
    UcadEntity *entity = new_model_entity(drawing);
    if (!entity) {
        return 0;
    }
    int at = -1;
    if (text_override && text_override[0]) {
        at = intern_text(drawing, text_override);
        if (at < 0) {
            drawing->ent_count--;
            return 0;
        }
    }
    double height = 1.0;
    if (isfinite(drawing->dim_height) && drawing->dim_height > 0.0) {
        height = drawing->dim_height;
    }
    double arrow = height;
    if (isfinite(drawing->dim_arrow) && drawing->dim_arrow > 0.0) {
        arrow = drawing->dim_arrow;
    }
    double gap = 0.35;
    if (isfinite(drawing->dim_exo) && drawing->dim_exo >= 0.0) {
        gap = drawing->dim_exo;
    }
    entity->kind = UCAD_ENT_DIM;
    entity->x = x1;
    entity->y = y1;
    entity->x2 = x2;
    entity->y2 = y2;
    entity->u0 = qx;
    entity->u1 = qy;
    entity->u2 = wrap_deg(angle_deg);
    entity->u3 = height;
    entity->u4 = arrow;
    entity->u5 = gap;
    entity->text0 = at;
    stamp_line_style(drawing, entity);
    if (drawing->dimlayer[0] && !(drawing->dimlayer[0] == '.' && drawing->dimlayer[1] == 0)) {
        int layer = find_layer(drawing, drawing->dimlayer);
        if (layer >= 0) {
            entity->layer = layer;
        }
    }
    drawing->modified = 1;
    return 1;
}

int ucad_drawing_add_dim_radius(UcadDrawing *drawing, double cx, double cy, double radius, double qx, double qy,
                                const char *text_override)
{
    if (!drawing || !isfinite(cx) || !isfinite(cy) || !isfinite(radius) || !(radius > 0.0) || !isfinite(qx) ||
        !isfinite(qy)) {
        return 0;
    }
    double dx = qx - cx;
    double dy = qy - cy;
    if (!(dx * dx + dy * dy > 1.0e-18)) {
        return 0;
    }
    double len = hypot(dx, dy);
    dx /= len;
    dy /= len;
    UcadEntity *entity = new_model_entity(drawing);
    if (!entity) {
        return 0;
    }
    int at = -1;
    if (text_override && text_override[0]) {
        at = intern_text(drawing, text_override);
        if (at < 0) {
            drawing->ent_count--;
            return 0;
        }
    }
    double height = 1.0;
    if (isfinite(drawing->dim_height) && drawing->dim_height > 0.0) {
        height = drawing->dim_height;
    }
    double arrow = height;
    if (isfinite(drawing->dim_arrow) && drawing->dim_arrow > 0.0) {
        arrow = drawing->dim_arrow;
    }
    double gap = 0.35;
    if (isfinite(drawing->dim_exo) && drawing->dim_exo >= 0.0) {
        gap = drawing->dim_exo;
    }
    entity->kind = UCAD_ENT_DIM;
    entity->flags = UCAD_DIM_RADIUS;
    entity->x = cx;
    entity->y = cy;
    entity->x2 = cx + dx * radius;
    entity->y2 = cy + dy * radius;
    entity->u0 = qx;
    entity->u1 = qy;
    entity->u2 = 0.0;
    entity->u3 = height;
    entity->u4 = arrow;
    entity->u5 = gap;
    entity->text0 = at;
    stamp_line_style(drawing, entity);
    if (drawing->dimlayer[0] && !(drawing->dimlayer[0] == '.' && drawing->dimlayer[1] == 0)) {
        int layer = find_layer(drawing, drawing->dimlayer);
        if (layer >= 0) {
            entity->layer = layer;
        }
    }
    drawing->modified = 1;
    return 1;
}

static void dim_finish_style(UcadDrawing *drawing, UcadEntity *entity, const char *text_override)
{
    int at = -1;
    if (text_override && text_override[0]) {
        at = intern_text(drawing, text_override);
        if (at < 0) {
            drawing->ent_count--;
            return;
        }
    }
    double height = 1.0;
    if (isfinite(drawing->dim_height) && drawing->dim_height > 0.0) {
        height = drawing->dim_height;
    }
    double arrow = height;
    if (isfinite(drawing->dim_arrow) && drawing->dim_arrow > 0.0) {
        arrow = drawing->dim_arrow;
    }
    double gap = 0.35;
    if (isfinite(drawing->dim_exo) && drawing->dim_exo >= 0.0) {
        gap = drawing->dim_exo;
    }
    entity->u3 = height;
    entity->u4 = arrow;
    entity->u5 = gap;
    entity->text0 = at;
    stamp_line_style(drawing, entity);
    if (drawing->dimlayer[0] && !(drawing->dimlayer[0] == '.' && drawing->dimlayer[1] == 0)) {
        int layer = find_layer(drawing, drawing->dimlayer);
        if (layer >= 0) {
            entity->layer = layer;
        }
    }
    drawing->modified = 1;
}

int ucad_drawing_add_dim_diameter(UcadDrawing *drawing, double cx, double cy, double radius, double qx, double qy,
                                  const char *text_override)
{
    if (!drawing || !isfinite(cx) || !isfinite(cy) || !isfinite(radius) || !(radius > 0.0) || !isfinite(qx) ||
        !isfinite(qy)) {
        return 0;
    }
    double dx = qx - cx;
    double dy = qy - cy;
    if (!(dx * dx + dy * dy > 1.0e-18)) {
        return 0;
    }
    double len = hypot(dx, dy);
    dx /= len;
    dy /= len;
    UcadEntity *entity = new_model_entity(drawing);
    if (!entity) {
        return 0;
    }
    int before = drawing->ent_count;
    entity->kind = UCAD_ENT_DIM;
    entity->flags = UCAD_DIM_DIAMETER;
    entity->x = cx;
    entity->y = cy;
    entity->x2 = cx + dx * radius;
    entity->y2 = cy + dy * radius;
    entity->u0 = qx;
    entity->u1 = qy;
    entity->u2 = 0.0;
    dim_finish_style(drawing, entity, text_override);
    if (drawing->ent_count < before) {
        return 0;
    }
    return 1;
}

int ucad_drawing_add_dim_angular(UcadDrawing *drawing, double vx, double vy, double x1, double y1, double x2,
                                 double y2, double radius, int wedge, const char *text_override)
{
    if (!drawing || !isfinite(vx) || !isfinite(vy) || !isfinite(x1) || !isfinite(y1) || !isfinite(x2) ||
        !isfinite(y2) || !isfinite(radius) || !(radius > 0.0)) {
        return 0;
    }
    if (!(hypot(x1 - vx, y1 - vy) > 1.0e-12) || !(hypot(x2 - vx, y2 - vy) > 1.0e-12)) {
        return 0;
    }
    UcadEntity *entity = new_model_entity(drawing);
    if (!entity) {
        return 0;
    }
    int before = drawing->ent_count;
    entity->kind = UCAD_ENT_DIM;
    entity->flags = UCAD_DIM_ANGULAR;
    entity->x = vx;
    entity->y = vy;
    entity->x2 = x1;
    entity->y2 = y1;
    entity->u0 = x2;
    entity->u1 = y2;
    entity->u2 = radius;
    entity->extra0 = wedge ? 1 : 0;
    dim_finish_style(drawing, entity, text_override);
    if (drawing->ent_count < before) {
        return 0;
    }
    return 1;
}

static int dim_text_hit(const UcadDimGeom *geom, double wx, double wy, double pad)
{
    double width = (double)ucad_text_width(geom->text, 1.0f) * geom->text_h / 8.0;
    if (!(width > 0.0)) {
        width = geom->text[0] ? 0.6 * geom->text_h * (double)strlen(geom->text) : 0.0;
    }
    double left = geom->text_x - 0.5 * width;
    double bottom = geom->text_y - 0.5 * geom->text_h;
    return wx >= left - pad && wx <= left + width + pad && wy >= bottom - pad && wy <= bottom + geom->text_h + pad;
}

static int dim_arc_near(const UcadDimGeom *geom, double wx, double wy, double pad)
{
    if (!geom->arc_dim || !(geom->arc_r > 0.0)) {
        return 0;
    }
    double sweep = geom->arc_a1 - geom->arc_a0;
    if (!(sweep > 1.0e-9)) {
        return 0;
    }
    int steps = 32;
    double px = geom->arc_cx + geom->arc_r * cos(geom->arc_a0);
    double py = geom->arc_cy + geom->arc_r * sin(geom->arc_a0);
    double pad2 = pad * pad;
    for (int i = 1; i <= steps; i++) {
        double t = geom->arc_a0 + sweep * ((double)i / (double)steps);
        double qx = geom->arc_cx + geom->arc_r * cos(t);
        double qy = geom->arc_cy + geom->arc_r * sin(t);
        if (dist2_segment(wx, wy, px, py, qx, qy) <= pad2) {
            return 1;
        }
        px = qx;
        py = qy;
    }
    return 0;
}

static int dim_arc_hits_box(const UcadDimGeom *geom, double min_x, double min_y, double max_x, double max_y)
{
    if (!geom->arc_dim || !(geom->arc_r > 0.0)) {
        return 0;
    }
    double sweep = geom->arc_a1 - geom->arc_a0;
    if (!(sweep > 1.0e-9)) {
        return 0;
    }
    int steps = 16;
    double px = geom->arc_cx + geom->arc_r * cos(geom->arc_a0);
    double py = geom->arc_cy + geom->arc_r * sin(geom->arc_a0);
    for (int i = 1; i <= steps; i++) {
        double t = geom->arc_a0 + sweep * ((double)i / (double)steps);
        double qx = geom->arc_cx + geom->arc_r * cos(t);
        double qy = geom->arc_cy + geom->arc_r * sin(t);
        if (segment_hits_box(px, py, qx, qy, min_x, min_y, max_x, max_y)) {
            return 1;
        }
        px = qx;
        py = qy;
    }
    return 0;
}

static int dim_arc_in_box(const UcadDimGeom *geom, double min_x, double min_y, double max_x, double max_y)
{
    if (!geom->arc_dim || !(geom->arc_r > 0.0)) {
        return 1;
    }
    double sweep = geom->arc_a1 - geom->arc_a0;
    if (!(sweep > 1.0e-9)) {
        return 0;
    }
    int steps = 8;
    for (int i = 0; i <= steps; i++) {
        double t = geom->arc_a0 + sweep * ((double)i / (double)steps);
        double qx = geom->arc_cx + geom->arc_r * cos(t);
        double qy = geom->arc_cy + geom->arc_r * sin(t);
        if (!point_in_box(qx, qy, min_x, min_y, max_x, max_y)) {
            return 0;
        }
    }
    return 1;
}

static int dim_hits_point(const UcadDrawing *drawing, const UcadEntity *entity, double wx, double wy, double pad)
{
    UcadDimGeom geom;
    if (!ucad_dim_geom(drawing, entity, &geom)) {
        return 0;
    }
    if (!isfinite(pad) || pad < 0.0) {
        pad = 0.0;
    }
    double pad2 = pad * pad;
    if (dist2_segment(wx, wy, geom.ext0[0], geom.ext0[1], geom.ext0[2], geom.ext0[3]) <= pad2 ||
        dist2_segment(wx, wy, geom.ext1[0], geom.ext1[1], geom.ext1[2], geom.ext1[3]) <= pad2 ||
        dist2_segment(wx, wy, geom.dim[0], geom.dim[1], geom.dim[2], geom.dim[3]) <= pad2 ||
        dim_arc_near(&geom, wx, wy, pad)) {
        return 1;
    }
    return dim_text_hit(&geom, wx, wy, pad);
}

static int dim_in_box(const UcadDrawing *drawing, const UcadEntity *entity, double min_x, double min_y, double max_x,
                      double max_y, int crossing)
{
    UcadDimGeom geom;
    if (!ucad_dim_geom(drawing, entity, &geom)) {
        return 0;
    }
    double x1 = 0.0;
    double y1 = 0.0;
    double x2 = 0.0;
    double y2 = 0.0;
    world_xy(entity, entity->x, entity->y, entity->z, &x1, &y1);
    world_xy(entity, entity->x2, entity->y2, entity->z2, &x2, &y2);
    if (!crossing) {
        double lx = 0.0;
        double ly = 0.0;
        world_xy(entity, entity->u0, entity->u1, entity->z, &lx, &ly);
        int legs = !geom.arc_dim || point_in_box(lx, ly, min_x, min_y, max_x, max_y);
        return point_in_box(x1, y1, min_x, min_y, max_x, max_y) &&
               point_in_box(x2, y2, min_x, min_y, max_x, max_y) && legs &&
               point_in_box(geom.dim[0], geom.dim[1], min_x, min_y, max_x, max_y) &&
               point_in_box(geom.dim[2], geom.dim[3], min_x, min_y, max_x, max_y) &&
               point_in_box(geom.text_x, geom.text_y, min_x, min_y, max_x, max_y) &&
               dim_arc_in_box(&geom, min_x, min_y, max_x, max_y);
    }
    if (point_in_box(geom.text_x, geom.text_y, min_x, min_y, max_x, max_y)) {
        return 1;
    }
    if (segment_hits_box(geom.ext0[0], geom.ext0[1], geom.ext0[2], geom.ext0[3], min_x, min_y, max_x, max_y) ||
        segment_hits_box(geom.ext1[0], geom.ext1[1], geom.ext1[2], geom.ext1[3], min_x, min_y, max_x, max_y) ||
        segment_hits_box(geom.dim[0], geom.dim[1], geom.dim[2], geom.dim[3], min_x, min_y, max_x, max_y) ||
        dim_arc_hits_box(&geom, min_x, min_y, max_x, max_y)) {
        return 1;
    }
    return 0;
}

int ucad_dim_segment_at(const UcadDrawing *drawing, double x, double y, double pad, double *x0, double *y0,
                        double *x1, double *y1)
{
    if (!drawing || !isfinite(x) || !isfinite(y)) {
        return 0;
    }
    if (!isfinite(pad) || pad < 0.0) {
        pad = 0.0;
    }
    double pad2 = pad * pad;
    int found = 0;
    double best = 0.0;
    double bx0 = 0.0;
    double by0 = 0.0;
    double bx1 = 0.0;
    double by1 = 0.0;
    for (int i = 0; i < drawing->ent_count; i++) {
        const UcadEntity *entity = &drawing->entities[i];
        if (!entity_pickable(drawing, entity)) {
            continue;
        }
        if (entity->kind == UCAD_ENT_LINE) {
            double ax = 0.0;
            double ay = 0.0;
            double bx = 0.0;
            double by = 0.0;
            if (!line_world(entity, &ax, &ay, &bx, &by)) {
                continue;
            }
            double dist2 = dist2_segment(x, y, ax, ay, bx, by);
            if (dist2 <= pad2 && (!found || dist2 <= best)) {
                found = 1;
                best = dist2;
                bx0 = ax;
                by0 = ay;
                bx1 = bx;
                by1 = by;
            }
            continue;
        }
        if (entity->kind != UCAD_ENT_POLY) {
            continue;
        }
        int which = 0;
        int arc = 0;
        double ax = 0.0;
        double ay = 0.0;
        double bx = 0.0;
        double by = 0.0;
        double cx = 0.0;
        double cy = 0.0;
        double radius = 0.0;
        double a0 = 0.0;
        double a1 = 0.0;
        while (poly_segment_at(drawing, entity, which, &arc, &ax, &ay, &bx, &by, &cx, &cy, &radius, &a0, &a1)) {
            which++;
            if (arc) {
                continue;
            }
            double dist2 = dist2_segment(x, y, ax, ay, bx, by);
            if (dist2 <= pad2 && (!found || dist2 <= best)) {
                found = 1;
                best = dist2;
                bx0 = ax;
                by0 = ay;
                bx1 = bx;
                by1 = by;
            }
        }
    }
    if (!found) {
        return 0;
    }
    if (x0) {
        *x0 = bx0;
    }
    if (y0) {
        *y0 = by0;
    }
    if (x1) {
        *x1 = bx1;
    }
    if (y1) {
        *y1 = by1;
    }
    return 1;
}

void ucad_dim_preview(UcadFrame *frame, const UcadView *view, UcadViewport viewport, const UcadDrawing *drawing,
                      double x1, double y1, double x2, double y2, double qx, double qy, int lock, double rotated,
                      const char *text_override)
{
    if (!frame || !view) {
        return;
    }
    double angle = ucad_dim_linear_angle(lock, rotated, x1, y1, x2, y2, qx, qy);
    UcadDrawing temp;
    ucad_drawing_init(&temp);
    if (drawing) {
        temp.lunits = drawing->lunits;
        temp.luprec = drawing->luprec;
        if (isfinite(drawing->dim_height)) {
            temp.dim_height = drawing->dim_height;
        }
        if (isfinite(drawing->dim_arrow)) {
            temp.dim_arrow = drawing->dim_arrow;
        }
        if (isfinite(drawing->dim_exo)) {
            temp.dim_exo = drawing->dim_exo;
        }
    }
    if (!ucad_drawing_add_dim_linear(&temp, x1, y1, x2, y2, qx, qy, angle, text_override)) {
        ucad_drawing_free(&temp);
        return;
    }
    if (temp.ent_count > 0) {
        temp.entities[temp.ent_count - 1].truecolor = 0xFFFFFF;
    }
    ucad_drawing_draw(frame, view, viewport, &temp);
    ucad_drawing_free(&temp);
}

void ucad_dim_radius_preview(UcadFrame *frame, const UcadView *view, UcadViewport viewport,
                             const UcadDrawing *drawing, double cx, double cy, double radius, double qx, double qy,
                             const char *text_override)
{
    if (!frame || !view) {
        return;
    }
    UcadDrawing temp;
    ucad_drawing_init(&temp);
    if (drawing) {
        temp.lunits = drawing->lunits;
        temp.luprec = drawing->luprec;
        if (isfinite(drawing->dim_height)) {
            temp.dim_height = drawing->dim_height;
        }
        if (isfinite(drawing->dim_arrow)) {
            temp.dim_arrow = drawing->dim_arrow;
        }
        if (isfinite(drawing->dim_exo)) {
            temp.dim_exo = drawing->dim_exo;
        }
    }
    if (!ucad_drawing_add_dim_radius(&temp, cx, cy, radius, qx, qy, text_override)) {
        ucad_drawing_free(&temp);
        return;
    }
    if (temp.ent_count > 0) {
        temp.entities[temp.ent_count - 1].truecolor = 0xFFFFFF;
    }
    ucad_drawing_draw(frame, view, viewport, &temp);
    ucad_drawing_free(&temp);
}

static void dim_preview_drawing(UcadDrawing *temp, const UcadDrawing *drawing)
{
    ucad_drawing_init(temp);
    if (!drawing) {
        return;
    }
    temp->lunits = drawing->lunits;
    temp->luprec = drawing->luprec;
    temp->aunits = drawing->aunits;
    temp->auprec = drawing->auprec;
    if (isfinite(drawing->dim_height)) {
        temp->dim_height = drawing->dim_height;
    }
    if (isfinite(drawing->dim_arrow)) {
        temp->dim_arrow = drawing->dim_arrow;
    }
    if (isfinite(drawing->dim_exo)) {
        temp->dim_exo = drawing->dim_exo;
    }
}

void ucad_dim_diameter_preview(UcadFrame *frame, const UcadView *view, UcadViewport viewport,
                               const UcadDrawing *drawing, double cx, double cy, double radius, double qx, double qy,
                               const char *text_override)
{
    if (!frame || !view) {
        return;
    }
    UcadDrawing temp;
    dim_preview_drawing(&temp, drawing);
    if (!ucad_drawing_add_dim_diameter(&temp, cx, cy, radius, qx, qy, text_override)) {
        ucad_drawing_free(&temp);
        return;
    }
    if (temp.ent_count > 0) {
        temp.entities[temp.ent_count - 1].truecolor = 0xFFFFFF;
    }
    ucad_drawing_draw(frame, view, viewport, &temp);
    ucad_drawing_free(&temp);
}

void ucad_dim_angular_preview(UcadFrame *frame, const UcadView *view, UcadViewport viewport,
                              const UcadDrawing *drawing, double vx, double vy, double x1, double y1, double x2,
                              double y2, double qx, double qy, int fixed, const char *text_override)
{
    if (!frame || !view) {
        return;
    }
    double radius = hypot(qx - vx, qy - vy);
    int wedge = fixed ? 0 : ucad_dim_angular_wedge(vx, vy, x1, y1, x2, y2, qx, qy);
    UcadDrawing temp;
    dim_preview_drawing(&temp, drawing);
    if (!ucad_drawing_add_dim_angular(&temp, vx, vy, x1, y1, x2, y2, radius, wedge, text_override)) {
        ucad_drawing_free(&temp);
        return;
    }
    if (temp.ent_count > 0) {
        temp.entities[temp.ent_count - 1].truecolor = 0xFFFFFF;
    }
    ucad_drawing_draw(frame, view, viewport, &temp);
    ucad_drawing_free(&temp);
}

int ucad_dim_curve_at(const UcadDrawing *drawing, double x, double y, double pad, double *cx, double *cy,
                      double *radius, double *a0, double *a1, int *is_arc)
{
    if (!drawing || !isfinite(x) || !isfinite(y)) {
        return 0;
    }
    if (!isfinite(pad) || pad < 0.0) {
        pad = 0.0;
    }
    int found = 0;
    double best = 0.0;
    double bcx = 0.0;
    double bcy = 0.0;
    double br = 0.0;
    double ba0 = 0.0;
    double ba1 = 0.0;
    int barc = 0;
    for (int i = 0; i < drawing->ent_count; i++) {
        const UcadEntity *entity = &drawing->entities[i];
        double ocx = 0.0;
        double ocy = 0.0;
        double orad = 0.0;
        double gap = 0.0;
        double oa0 = 0.0;
        double oa1 = 0.0;
        int oarc = 0;
        if (!entity_pickable(drawing, entity)) {
            continue;
        }
        if (entity->kind == UCAD_ENT_CIRCLE) {
            if (!ucad_circle_world(entity, &ocx, &ocy, &orad)) {
                continue;
            }
            gap = fabs(hypot(x - ocx, y - ocy) - orad);
        } else if (entity->kind == UCAD_ENT_ARC) {
            if (!ucad_arc_world(entity, &ocx, &ocy, &orad, &oa0, &oa1)) {
                continue;
            }
            oarc = 1;
            if (angle_on_travel(atan2(y - ocy, x - ocx), oa0, oa1)) {
                gap = fabs(hypot(x - ocx, y - ocy) - orad);
            } else {
                double ex = ocx + orad * cos(oa0);
                double ey = ocy + orad * sin(oa0);
                double d0 = hypot(x - ex, y - ey);
                ex = ocx + orad * cos(oa1);
                ey = ocy + orad * sin(oa1);
                double d1 = hypot(x - ex, y - ey);
                gap = d0 < d1 ? d0 : d1;
            }
        } else {
            continue;
        }
        if (gap <= pad && (!found || gap < best)) {
            found = 1;
            best = gap;
            bcx = ocx;
            bcy = ocy;
            br = orad;
            ba0 = oa0;
            ba1 = oa1;
            barc = oarc;
        }
    }
    if (!found) {
        return 0;
    }
    if (cx) {
        *cx = bcx;
    }
    if (cy) {
        *cy = bcy;
    }
    if (radius) {
        *radius = br;
    }
    if (a0) {
        *a0 = ba0;
    }
    if (a1) {
        *a1 = ba1;
    }
    if (is_arc) {
        *is_arc = barc;
    }
    return 1;
}

int ucad_dim_radius_at(const UcadDrawing *drawing, double x, double y, double pad, double *cx, double *cy,
                       double *radius)
{
    return ucad_dim_curve_at(drawing, x, y, pad, cx, cy, radius, NULL, NULL, NULL);
}

int ucad_dim_angular_at(const UcadDrawing *drawing, double x, double y, double pad, UcadAngularHit *hit)
{
    if (!drawing || !hit || !isfinite(x) || !isfinite(y)) {
        return 0;
    }
    if (!isfinite(pad) || pad < 0.0) {
        pad = 0.0;
    }
    int found = 0;
    double best = 0.0;
    UcadAngularHit best_hit;
    memset(&best_hit, 0, sizeof best_hit);
    for (int i = 0; i < drawing->ent_count; i++) {
        const UcadEntity *entity = &drawing->entities[i];
        if (!entity_pickable(drawing, entity)) {
            continue;
        }
        if (entity->kind == UCAD_ENT_LINE) {
            double ax = 0.0;
            double ay = 0.0;
            double bx = 0.0;
            double by = 0.0;
            if (!line_world(entity, &ax, &ay, &bx, &by)) {
                continue;
            }
            if (!(hypot(bx - ax, by - ay) > 1.0e-12)) {
                continue;
            }
            double gap = sqrt(dist2_segment(x, y, ax, ay, bx, by));
            if (gap <= pad && (!found || gap < best)) {
                found = 1;
                best = gap;
                memset(&best_hit, 0, sizeof best_hit);
                best_hit.kind = UCAD_ANG_LINE;
                best_hit.x0 = ax;
                best_hit.y0 = ay;
                best_hit.x1 = bx;
                best_hit.y1 = by;
            }
            continue;
        }
        double ocx = 0.0;
        double ocy = 0.0;
        double orad = 0.0;
        double oa0 = 0.0;
        double oa1 = 0.0;
        double gap = 0.0;
        int kind = 0;
        if (entity->kind == UCAD_ENT_CIRCLE) {
            if (!ucad_circle_world(entity, &ocx, &ocy, &orad)) {
                continue;
            }
            kind = UCAD_ANG_CIRCLE;
            gap = fabs(hypot(x - ocx, y - ocy) - orad);
        } else if (entity->kind == UCAD_ENT_ARC) {
            if (!ucad_arc_world(entity, &ocx, &ocy, &orad, &oa0, &oa1)) {
                continue;
            }
            kind = UCAD_ANG_ARC;
            if (angle_on_travel(atan2(y - ocy, x - ocx), oa0, oa1)) {
                gap = fabs(hypot(x - ocx, y - ocy) - orad);
            } else {
                double ex = ocx + orad * cos(oa0);
                double ey = ocy + orad * sin(oa0);
                double d0 = hypot(x - ex, y - ey);
                ex = ocx + orad * cos(oa1);
                ey = ocy + orad * sin(oa1);
                double d1 = hypot(x - ex, y - ey);
                gap = d0 < d1 ? d0 : d1;
            }
        } else {
            continue;
        }
        if (gap <= pad && (!found || gap < best)) {
            found = 1;
            best = gap;
            memset(&best_hit, 0, sizeof best_hit);
            best_hit.kind = kind;
            best_hit.cx = ocx;
            best_hit.cy = ocy;
            best_hit.radius = orad;
            best_hit.a0 = oa0;
            best_hit.a1 = oa1;
        }
    }
    if (!found) {
        return 0;
    }
    *hit = best_hit;
    return 1;
}

static int reflect_dir(const UcadEntity *entity, double x, double y, double ax, double ay, double bx, double by,
                       double *ox, double *oy)
{
    double px = 0.0;
    double py = 0.0;
    double zx = 0.0;
    double zy = 0.0;
    if (!reflect_stored(entity, x, y, entity->z, ax, ay, bx, by, &px, &py) ||
        !reflect_stored(entity, 0.0, 0.0, entity->z, ax, ay, bx, by, &zx, &zy)) {
        return 0;
    }
    *ox = px - zx;
    *oy = py - zy;
    return isfinite(*ox) && isfinite(*oy);
}

static int reflect_degrees(const UcadEntity *entity, double deg, double ax, double ay, double bx, double by,
                           double *out)
{
    double rad = deg * (k_pi / 180.0);
    double dx = 0.0;
    double dy = 0.0;
    if (!reflect_dir(entity, cos(rad), sin(rad), ax, ay, bx, by, &dx, &dy)) {
        return 0;
    }
    *out = atan2(dy, dx) * (180.0 / k_pi);
    return 1;
}

static int push_vert_copy(UcadDrawing *drawing, const UcadVertex *src)
{
    if (!grow_to((void **)&drawing->verts, &drawing->vert_cap, drawing->vert_count + 1, DXF_MAX_VERTS,
                 sizeof(UcadVertex))) {
        return 0;
    }
    drawing->verts[drawing->vert_count++] = *src;
    return 1;
}

static int clone_verts(UcadDrawing *drawing, UcadEntity *entity)
{
    int n = entity->nvert;
    if (n <= 0) {
        entity->vert0 = 0;
        entity->nvert = 0;
        return 1;
    }
    if (!drawing->verts || entity->vert0 < 0 || entity->vert0 + n > drawing->vert_count) {
        return 0;
    }
    UcadVertex *saved = malloc((size_t)n * sizeof(UcadVertex));
    if (!saved) {
        return 0;
    }
    memcpy(saved, drawing->verts + entity->vert0, (size_t)n * sizeof(UcadVertex));
    int at = drawing->vert_count;
    int ok = 1;
    for (int i = 0; ok && i < n; i++) {
        ok = push_vert_copy(drawing, &saved[i]);
    }
    free(saved);
    entity->vert0 = at;
    entity->nvert = n;
    return ok;
}

static int clone_scalars(UcadDrawing *drawing, int src, int n, int *out)
{
    if (n <= 0) {
        *out = src;
        return 1;
    }
    if (!drawing->scalars || src < 0 || src + n > drawing->scalar_count) {
        return 0;
    }
    double *saved = malloc((size_t)n * sizeof(double));
    if (!saved) {
        return 0;
    }
    memcpy(saved, drawing->scalars + src, (size_t)n * sizeof(double));
    int at = drawing->scalar_count;
    int ok = 1;
    for (int i = 0; ok && i < n; i++) {
        ok = push_hatch_scalar(drawing, saved[i]);
    }
    free(saved);
    *out = at;
    return ok;
}

static int clone_patterns(UcadDrawing *drawing, UcadEntity *entity)
{
    int n = entity->extra1;
    if (n <= 0) {
        return 1;
    }
    if (!drawing->patterns || entity->extra0 < 0 || entity->extra0 + n > drawing->pattern_count) {
        return 0;
    }
    UcadPattern *saved = malloc((size_t)n * sizeof(UcadPattern));
    if (!saved) {
        return 0;
    }
    memcpy(saved, drawing->patterns + entity->extra0, (size_t)n * sizeof(UcadPattern));
    int at = drawing->pattern_count;
    int ok = 1;
    for (int i = 0; ok && i < n; i++) {
        UcadPattern pat = saved[i];
        int dashes = pat.ndash;
        int dash_at = 0;
        if (!clone_scalars(drawing, pat.dash0, dashes, &dash_at)) {
            ok = 0;
            break;
        }
        pat.dash0 = dash_at;
        pat.ndash = dashes;
        if (!push_hatch_pattern(drawing, pat)) {
            ok = 0;
        }
    }
    free(saved);
    entity->extra0 = at;
    entity->extra1 = n;
    return ok;
}

static int clone_entity_at(UcadDrawing *drawing, int index)
{
    UcadEntity src = drawing->entities[index];
    UcadEntity *dst = new_model_entity(drawing);
    if (!dst) {
        return 0;
    }
    *dst = src;
    dst->selected = 0;
    dst->block_owned = 0;
    if (!clone_verts(drawing, dst)) {
        return 0;
    }
    if (src.kind == UCAD_ENT_HATCH && !clone_patterns(drawing, dst)) {
        return 0;
    }
    if (src.kind == UCAD_ENT_SPLINE && src.extra1 > 0) {
        int knots = 0;
        if (!clone_scalars(drawing, src.text0, src.extra1, &knots)) {
            return 0;
        }
        dst->text0 = knots;
    }
    return 1;
}

static int mirror_verts(UcadDrawing *drawing, UcadEntity *entity, double ax, double ay, double bx, double by)
{
    if (entity->nvert <= 0) {
        return 1;
    }
    if (!drawing->verts || entity->vert0 < 0 || entity->vert0 + entity->nvert > drawing->vert_count) {
        return 0;
    }
    for (int i = 0; i < entity->nvert; i++) {
        UcadVertex *vert = &drawing->verts[entity->vert0 + i];
        double x = 0.0;
        double y = 0.0;
        if (!reflect_stored(entity, vert->x, vert->y, vert->z, ax, ay, bx, by, &x, &y)) {
            return 0;
        }
        vert->x = x;
        vert->y = y;
        vert->bulge = -vert->bulge;
    }
    return 1;
}

static int mirror_patterns(UcadDrawing *drawing, UcadEntity *entity, double ax, double ay, double bx, double by)
{
    if (entity->extra1 <= 0) {
        return 1;
    }
    if (!drawing->patterns || entity->extra0 < 0 || entity->extra0 + entity->extra1 > drawing->pattern_count) {
        return 0;
    }
    for (int i = 0; i < entity->extra1; i++) {
        UcadPattern *pat = &drawing->patterns[entity->extra0 + i];
        double base_x = 0.0;
        double base_y = 0.0;
        double step_x = 0.0;
        double step_y = 0.0;
        double dir_x = 0.0;
        double dir_y = 0.0;
        if (!reflect_stored(entity, pat->bx, pat->by, entity->z, ax, ay, bx, by, &base_x, &base_y) ||
            !reflect_stored(entity, pat->bx + pat->ox, pat->by + pat->oy, entity->z, ax, ay, bx, by, &step_x,
                            &step_y) ||
            !reflect_dir(entity, cos(pat->angle), sin(pat->angle), ax, ay, bx, by, &dir_x, &dir_y)) {
            return 0;
        }
        pat->bx = base_x;
        pat->by = base_y;
        pat->ox = step_x - base_x;
        pat->oy = step_y - base_y;
        pat->angle = atan2(dir_y, dir_x);
    }
    return 1;
}

static int mirror_entity(UcadDrawing *drawing, UcadEntity *entity, double ax, double ay, double bx, double by)
{
    if (!move_capable(entity)) {
        return 0;
    }
    switch (entity->kind) {
    case UCAD_ENT_LINE: {
        double x = 0.0;
        double y = 0.0;
        double x2 = 0.0;
        double y2 = 0.0;
        if (!reflect_stored(entity, entity->x, entity->y, entity->z, ax, ay, bx, by, &x, &y) ||
            !reflect_stored(entity, entity->x2, entity->y2, entity->z2, ax, ay, bx, by, &x2, &y2)) {
            return 0;
        }
        entity->x = x;
        entity->y = y;
        entity->x2 = x2;
        entity->y2 = y2;
        entity->u4 = -entity->u4;
        return 1;
    }
    case UCAD_ENT_POINT:
    case UCAD_ENT_CIRCLE:
    case UCAD_ENT_INSERT:
    case UCAD_ENT_TOLERANCE: {
        double x = 0.0;
        double y = 0.0;
        if (!reflect_stored(entity, entity->x, entity->y, entity->z, ax, ay, bx, by, &x, &y)) {
            return 0;
        }
        entity->x = x;
        entity->y = y;
        if (entity->kind == UCAD_ENT_INSERT) {
            double rot = 0.0;
            if (!reflect_degrees(entity, entity->u2, ax, ay, bx, by, &rot)) {
                return 0;
            }
            entity->u2 = wrap_deg(rot);
            entity->u0 = -entity->u0;
        }
        if (entity->kind == UCAD_ENT_TOLERANCE) {
            double rot = 0.0;
            if (!reflect_degrees(entity, entity->u1, ax, ay, bx, by, &rot)) {
                return 0;
            }
            entity->u1 = readable_deg(rot);
        }
        return 1;
    }
    case UCAD_ENT_ARC: {
        double x = 0.0;
        double y = 0.0;
        double start = 0.0;
        double end = 0.0;
        if (!reflect_stored(entity, entity->x, entity->y, entity->z, ax, ay, bx, by, &x, &y) ||
            !reflect_degrees(entity, entity->u1, ax, ay, bx, by, &start) ||
            !reflect_degrees(entity, entity->u2, ax, ay, bx, by, &end)) {
            return 0;
        }
        entity->x = x;
        entity->y = y;
        entity->u1 = wrap_deg(end);
        entity->u2 = wrap_deg(start);
        return 1;
    }
    case UCAD_ENT_ELLIPSE: {
        double x = 0.0;
        double y = 0.0;
        double mx = 0.0;
        double my = 0.0;
        if (!reflect_stored(entity, entity->x, entity->y, entity->z, ax, ay, bx, by, &x, &y) ||
            !reflect_stored(entity, entity->x + entity->x2, entity->y + entity->y2, entity->z, ax, ay, bx, by, &mx,
                            &my)) {
            return 0;
        }
        double t0 = entity->u1;
        double t1 = entity->u2;
        entity->x = x;
        entity->y = y;
        entity->x2 = mx - x;
        entity->y2 = my - y;
        entity->u1 = -t1;
        entity->u2 = -t0;
        return 1;
    }
    case UCAD_ENT_TEXT: {
        double x = 0.0;
        double y = 0.0;
        double x2 = 0.0;
        double y2 = 0.0;
        double rot = 0.0;
        if (!reflect_stored(entity, entity->x, entity->y, entity->z, ax, ay, bx, by, &x, &y) ||
            !reflect_stored(entity, entity->x2, entity->y2, entity->z, ax, ay, bx, by, &x2, &y2) ||
            !reflect_degrees(entity, entity->u1, ax, ay, bx, by, &rot)) {
            return 0;
        }
        entity->x = x;
        entity->y = y;
        entity->x2 = x2;
        entity->y2 = y2;
        entity->u1 = readable_deg(rot);
        return 1;
    }
    case UCAD_ENT_XLINE:
    case UCAD_ENT_RAY: {
        double x = 0.0;
        double y = 0.0;
        double x2 = 0.0;
        double y2 = 0.0;
        if (!reflect_stored(entity, entity->x, entity->y, entity->z, ax, ay, bx, by, &x, &y) ||
            !reflect_stored(entity, entity->x + entity->x2, entity->y + entity->y2, entity->z, ax, ay, bx, by, &x2,
                            &y2)) {
            return 0;
        }
        entity->x = x;
        entity->y = y;
        entity->x2 = x2 - x;
        entity->y2 = y2 - y;
        return 1;
    }
    case UCAD_ENT_MLEADER: {
        double x = 0.0;
        double y = 0.0;
        double rot = 0.0;
        if (!mirror_verts(drawing, entity, ax, ay, bx, by) ||
            !reflect_stored(entity, entity->x, entity->y, entity->z, ax, ay, bx, by, &x, &y) ||
            !reflect_degrees(entity, entity->u1, ax, ay, bx, by, &rot)) {
            return 0;
        }
        entity->x = x;
        entity->y = y;
        entity->u1 = readable_deg(rot);
        return 1;
    }
    case UCAD_ENT_DIM: {
        double x = 0.0;
        double y = 0.0;
        double x2 = 0.0;
        double y2 = 0.0;
        double qx = 0.0;
        double qy = 0.0;
        double rot = 0.0;
        int angular = entity->flags == UCAD_DIM_ANGULAR;
        if (!reflect_stored(entity, entity->x, entity->y, entity->z, ax, ay, bx, by, &x, &y) ||
            !reflect_stored(entity, entity->x2, entity->y2, entity->z2, ax, ay, bx, by, &x2, &y2) ||
            !reflect_stored(entity, entity->u0, entity->u1, entity->z, ax, ay, bx, by, &qx, &qy) ||
            (!angular && !reflect_degrees(entity, entity->u2, ax, ay, bx, by, &rot))) {
            return 0;
        }
        entity->x = x;
        entity->y = y;
        entity->x2 = x2;
        entity->y2 = y2;
        entity->u0 = qx;
        entity->u1 = qy;
        if (angular) {
            entity->extra0 = entity->extra0 ? 0 : 1;
        } else {
            entity->u2 = wrap_deg(rot);
        }
        return 1;
    }
    case UCAD_ENT_POLY:
    case UCAD_ENT_SPLINE:
    case UCAD_ENT_SOLID:
    case UCAD_ENT_TRACE:
    case UCAD_ENT_MLINE:
    case UCAD_ENT_WIPEOUT:
        return mirror_verts(drawing, entity, ax, ay, bx, by);
    case UCAD_ENT_HATCH:
        if (!mirror_verts(drawing, entity, ax, ay, bx, by)) {
            return 0;
        }
        return mirror_patterns(drawing, entity, ax, ay, bx, by);
    default:
        return 0;
    }
}

int ucad_entities_copy(UcadDrawing *drawing, double dx, double dy, int *out_first, int *out_count)
{
    if (out_first) {
        *out_first = -1;
    }
    if (out_count) {
        *out_count = 0;
    }
    if (!drawing || !isfinite(dx) || !isfinite(dy)) {
        return 0;
    }
    int before = drawing->ent_count;
    int vert0 = drawing->vert_count;
    int pat0 = drawing->pattern_count;
    int scalar0 = drawing->scalar_count;
    int made = 0;
    for (int i = 0; i < before; i++) {
        UcadEntity *entity = &drawing->entities[i];
        if (!entity->selected || entity->block_owned || !move_capable(entity)) {
            continue;
        }
        if (!clone_entity_at(drawing, i)) {
            drawing->ent_count = before;
            drawing->vert_count = vert0;
            drawing->pattern_count = pat0;
            drawing->scalar_count = scalar0;
            return -1;
        }
        if ((dx != 0.0 || dy != 0.0) && !move_entity(drawing, &drawing->entities[drawing->ent_count - 1], dx, dy)) {
            drawing->ent_count = before;
            drawing->vert_count = vert0;
            drawing->pattern_count = pat0;
            drawing->scalar_count = scalar0;
            return -1;
        }
        made++;
    }
    if (made > 0) {
        drawing->modified = 1;
    }
    if (out_first) {
        *out_first = made > 0 ? before : -1;
    }
    if (out_count) {
        *out_count = made;
    }
    return made;
}

int ucad_entities_mirror(UcadDrawing *drawing, double ax, double ay, double bx, double by, int keep_source)
{
    if (!drawing || !isfinite(ax) || !isfinite(ay) || !isfinite(bx) || !isfinite(by)) {
        return 0;
    }
    double dx = bx - ax;
    double dy = by - ay;
    if (!(dx * dx + dy * dy > 1.0e-18)) {
        return 0;
    }
    if (keep_source) {
        int before = drawing->ent_count;
        int made = ucad_entities_copy(drawing, 0.0, 0.0, NULL, NULL);
        if (made <= 0) {
            return made;
        }
        for (int i = before; i < drawing->ent_count; i++) {
            UcadEntity *entity = &drawing->entities[i];
            if (entity->kind == UCAD_ENT_NONE) {
                continue;
            }
            if (!mirror_entity(drawing, entity, ax, ay, bx, by)) {
                for (int j = before; j < drawing->ent_count; j++) {
                    drawing->entities[j].kind = UCAD_ENT_NONE;
                    drawing->entities[j].selected = 0;
                }
                return -1;
            }
        }
        return made;
    }
    int made = 0;
    int limit = drawing->ent_count;
    for (int i = 0; i < limit; i++) {
        UcadEntity *entity = &drawing->entities[i];
        if (!entity->selected || entity->block_owned || !move_capable(entity)) {
            continue;
        }
        if (!mirror_entity(drawing, entity, ax, ay, bx, by)) {
            return -1;
        }
        made++;
    }
    if (made > 0) {
        drawing->modified = 1;
    }
    return made > 0 ? made : 0;
}

/* World point, rotated counterclockwise about (bx, by). */
static int rotate_world(double x, double y, double bx, double by, double c, double s, double *ox, double *oy)
{
    double dx = x - bx;
    double dy = y - by;
    *ox = bx + c * dx - s * dy;
    *oy = by + s * dx + c * dy;
    return isfinite(*ox) && isfinite(*oy);
}

/* Stored plane point, rotated about the world base. */
static int rotate_stored(const UcadEntity *entity, double x, double y, double z, double bx, double by, double c,
                         double s, double *ox, double *oy)
{
    double wx = 0.0;
    double wy = 0.0;
    world_xy(entity, x, y, z, &wx, &wy);
    double rx = 0.0;
    double ry = 0.0;
    if (!rotate_world(wx, wy, bx, by, c, s, &rx, &ry)) {
        return 0;
    }
    return world_on_plane(entity, rx, ry, z, ox, oy);
}

/* A direction. Rotating the point and the origin about the same base cancels that base. */
static int rotate_dir(const UcadEntity *entity, double x, double y, double c, double s, double *ox, double *oy)
{
    double px = 0.0;
    double py = 0.0;
    double zx = 0.0;
    double zy = 0.0;
    if (!rotate_stored(entity, x, y, entity->z, 0.0, 0.0, c, s, &px, &py) ||
        !rotate_stored(entity, 0.0, 0.0, entity->z, 0.0, 0.0, c, s, &zx, &zy)) {
        return 0;
    }
    *ox = px - zx;
    *oy = py - zy;
    return isfinite(*ox) && isfinite(*oy);
}

static int rotate_degrees(const UcadEntity *entity, double deg, double c, double s, double *out)
{
    double rad = deg * (k_pi / 180.0);
    double dx = 0.0;
    double dy = 0.0;
    if (!rotate_dir(entity, cos(rad), sin(rad), c, s, &dx, &dy)) {
        return 0;
    }
    *out = atan2(dy, dx) * (180.0 / k_pi);
    return 1;
}

/* Bulge stays. A world rotation keeps the plane orientation, including through a mirrored extrusion. */
static int rotate_verts(UcadDrawing *drawing, UcadEntity *entity, double bx, double by, double c, double s)
{
    if (entity->nvert <= 0) {
        return 1;
    }
    if (!drawing->verts || entity->vert0 < 0 || entity->vert0 + entity->nvert > drawing->vert_count) {
        return 0;
    }
    for (int i = 0; i < entity->nvert; i++) {
        UcadVertex *vert = &drawing->verts[entity->vert0 + i];
        double x = 0.0;
        double y = 0.0;
        if (!rotate_stored(entity, vert->x, vert->y, vert->z, bx, by, c, s, &x, &y)) {
            return 0;
        }
        vert->x = x;
        vert->y = y;
    }
    return 1;
}

static int rotate_patterns(UcadDrawing *drawing, UcadEntity *entity, double bx, double by, double c, double s)
{
    if (entity->extra1 <= 0) {
        return 1;
    }
    if (!drawing->patterns || entity->extra0 < 0 || entity->extra0 + entity->extra1 > drawing->pattern_count) {
        return 0;
    }
    for (int i = 0; i < entity->extra1; i++) {
        UcadPattern *pat = &drawing->patterns[entity->extra0 + i];
        double base_x = 0.0;
        double base_y = 0.0;
        double step_x = 0.0;
        double step_y = 0.0;
        double dir_x = 0.0;
        double dir_y = 0.0;
        if (!rotate_stored(entity, pat->bx, pat->by, entity->z, bx, by, c, s, &base_x, &base_y) ||
            !rotate_stored(entity, pat->bx + pat->ox, pat->by + pat->oy, entity->z, bx, by, c, s, &step_x,
                           &step_y) ||
            !rotate_dir(entity, cos(pat->angle), sin(pat->angle), c, s, &dir_x, &dir_y)) {
            return 0;
        }
        pat->bx = base_x;
        pat->by = base_y;
        pat->ox = step_x - base_x;
        pat->oy = step_y - base_y;
        pat->angle = atan2(dir_y, dir_x);
    }
    return 1;
}

static int rotate_entity(UcadDrawing *drawing, UcadEntity *entity, double bx, double by, double c, double s)
{
    if (!move_capable(entity)) {
        return 0;
    }
    switch (entity->kind) {
    case UCAD_ENT_LINE: {
        double x = 0.0;
        double y = 0.0;
        double x2 = 0.0;
        double y2 = 0.0;
        if (!rotate_stored(entity, entity->x, entity->y, entity->z, bx, by, c, s, &x, &y) ||
            !rotate_stored(entity, entity->x2, entity->y2, entity->z2, bx, by, c, s, &x2, &y2)) {
            return 0;
        }
        entity->x = x;
        entity->y = y;
        entity->x2 = x2;
        entity->y2 = y2;
        return 1;
    }
    case UCAD_ENT_POINT:
    case UCAD_ENT_CIRCLE:
    case UCAD_ENT_INSERT:
    case UCAD_ENT_TOLERANCE: {
        double x = 0.0;
        double y = 0.0;
        if (!rotate_stored(entity, entity->x, entity->y, entity->z, bx, by, c, s, &x, &y)) {
            return 0;
        }
        entity->x = x;
        entity->y = y;
        if (entity->kind == UCAD_ENT_INSERT) {
            double rot = 0.0;
            if (!rotate_degrees(entity, entity->u2, c, s, &rot)) {
                return 0;
            }
            entity->u2 = wrap_deg(rot);
        }
        if (entity->kind == UCAD_ENT_TOLERANCE) {
            double rot = 0.0;
            if (!rotate_degrees(entity, entity->u1, c, s, &rot)) {
                return 0;
            }
            entity->u1 = wrap_deg(rot);
        }
        return 1;
    }
    case UCAD_ENT_ARC: {
        double x = 0.0;
        double y = 0.0;
        double start = 0.0;
        double end = 0.0;
        if (!rotate_stored(entity, entity->x, entity->y, entity->z, bx, by, c, s, &x, &y) ||
            !rotate_degrees(entity, entity->u1, c, s, &start) ||
            !rotate_degrees(entity, entity->u2, c, s, &end)) {
            return 0;
        }
        entity->x = x;
        entity->y = y;
        entity->u1 = wrap_deg(start);
        entity->u2 = wrap_deg(end);
        return 1;
    }
    case UCAD_ENT_ELLIPSE: {
        double x = 0.0;
        double y = 0.0;
        double mx = 0.0;
        double my = 0.0;
        if (!rotate_stored(entity, entity->x, entity->y, entity->z, bx, by, c, s, &x, &y) ||
            !rotate_stored(entity, entity->x + entity->x2, entity->y + entity->y2, entity->z, bx, by, c, s, &mx,
                           &my)) {
            return 0;
        }
        entity->x = x;
        entity->y = y;
        entity->x2 = mx - x;
        entity->y2 = my - y;
        return 1;
    }
    case UCAD_ENT_TEXT: {
        double x = 0.0;
        double y = 0.0;
        double x2 = 0.0;
        double y2 = 0.0;
        double rot = 0.0;
        if (!rotate_stored(entity, entity->x, entity->y, entity->z, bx, by, c, s, &x, &y) ||
            !rotate_stored(entity, entity->x2, entity->y2, entity->z, bx, by, c, s, &x2, &y2) ||
            !rotate_degrees(entity, entity->u1, c, s, &rot)) {
            return 0;
        }
        entity->x = x;
        entity->y = y;
        entity->x2 = x2;
        entity->y2 = y2;
        entity->u1 = wrap_deg(rot);
        return 1;
    }
    case UCAD_ENT_DIM: {
        double x = 0.0;
        double y = 0.0;
        double x2 = 0.0;
        double y2 = 0.0;
        double qx = 0.0;
        double qy = 0.0;
        double rot = 0.0;
        int angular = entity->flags == UCAD_DIM_ANGULAR;
        if (!rotate_stored(entity, entity->x, entity->y, entity->z, bx, by, c, s, &x, &y) ||
            !rotate_stored(entity, entity->x2, entity->y2, entity->z2, bx, by, c, s, &x2, &y2) ||
            !rotate_stored(entity, entity->u0, entity->u1, entity->z, bx, by, c, s, &qx, &qy) ||
            (!angular && !rotate_degrees(entity, entity->u2, c, s, &rot))) {
            return 0;
        }
        entity->x = x;
        entity->y = y;
        entity->x2 = x2;
        entity->y2 = y2;
        entity->u0 = qx;
        entity->u1 = qy;
        if (!angular) {
            entity->u2 = wrap_deg(rot);
        }
        return 1;
    }
    case UCAD_ENT_XLINE:
    case UCAD_ENT_RAY: {
        double x = 0.0;
        double y = 0.0;
        double x2 = 0.0;
        double y2 = 0.0;
        if (!rotate_stored(entity, entity->x, entity->y, entity->z, bx, by, c, s, &x, &y) ||
            !rotate_dir(entity, entity->x2, entity->y2, c, s, &x2, &y2)) {
            return 0;
        }
        entity->x = x;
        entity->y = y;
        entity->x2 = x2;
        entity->y2 = y2;
        return 1;
    }
    case UCAD_ENT_MLEADER: {
        double x = 0.0;
        double y = 0.0;
        double rot = 0.0;
        if (!rotate_verts(drawing, entity, bx, by, c, s) ||
            !rotate_stored(entity, entity->x, entity->y, entity->z, bx, by, c, s, &x, &y) ||
            !rotate_degrees(entity, entity->u1, c, s, &rot)) {
            return 0;
        }
        entity->x = x;
        entity->y = y;
        entity->u1 = wrap_deg(rot);
        return 1;
    }
    case UCAD_ENT_POLY:
    case UCAD_ENT_SPLINE:
    case UCAD_ENT_SOLID:
    case UCAD_ENT_TRACE:
    case UCAD_ENT_MLINE:
    case UCAD_ENT_WIPEOUT:
        return rotate_verts(drawing, entity, bx, by, c, s);
    case UCAD_ENT_HATCH:
        if (!rotate_verts(drawing, entity, bx, by, c, s)) {
            return 0;
        }
        return rotate_patterns(drawing, entity, bx, by, c, s);
    default:
        return 0;
    }
}

int ucad_entities_rotate(UcadDrawing *drawing, double bx, double by, double degrees, int keep_source)
{
    if (!drawing || !isfinite(bx) || !isfinite(by) || !isfinite(degrees)) {
        return 0;
    }
    double rad = degrees * (k_pi / 180.0);
    double c = cos(rad);
    double s = sin(rad);
    if (!isfinite(c) || !isfinite(s)) {
        return 0;
    }
    /* 0, 360, and -360. A turn that lands on the same place is not a change. */
    int identity = fabs(s) <= 1.0e-12 && c > 0.0;
    if (keep_source) {
        int before = drawing->ent_count;
        int made = ucad_entities_copy(drawing, 0.0, 0.0, NULL, NULL);
        if (made <= 0 || identity) {
            return made;
        }
        for (int i = before; i < drawing->ent_count; i++) {
            UcadEntity *entity = &drawing->entities[i];
            if (entity->kind == UCAD_ENT_NONE) {
                continue;
            }
            if (!rotate_entity(drawing, entity, bx, by, c, s)) {
                for (int j = before; j < drawing->ent_count; j++) {
                    drawing->entities[j].kind = UCAD_ENT_NONE;
                    drawing->entities[j].selected = 0;
                }
                return -1;
            }
        }
        return made;
    }
    int made = 0;
    int limit = drawing->ent_count;
    for (int i = 0; i < limit; i++) {
        UcadEntity *entity = &drawing->entities[i];
        if (!entity->selected || entity->block_owned || !move_capable(entity)) {
            continue;
        }
        if (identity) {
            made++;
            continue;
        }
        if (!rotate_entity(drawing, entity, bx, by, c, s)) {
            return -1;
        }
        made++;
    }
    if (made > 0 && !identity) {
        drawing->modified = 1;
    }
    return made > 0 ? made : 0;
}

int ucad_entities_erase(UcadDrawing *drawing)
{
    if (!drawing) {
        return 0;
    }
    int count = 0;
    for (int i = 0; i < drawing->ent_count; i++) {
        UcadEntity *entity = &drawing->entities[i];
        if (!entity->selected || entity->block_owned || entity->kind == UCAD_ENT_NONE) {
            continue;
        }
        entity->kind = UCAD_ENT_NONE;
        entity->selected = 0;
        count++;
    }
    if (count > 0) {
        drawing->modified = 1;
    }
    return count > 0;
}

int ucad_entities_explode(UcadDrawing *drawing)
{
    if (!drawing) {
        return 0;
    }
    int limit = drawing->ent_count;
    int exploded = 0;
    for (int i = 0; i < limit; i++) {
        UcadEntity *entity = &drawing->entities[i];
        if (!entity->selected || !entity_pickable(drawing, entity) || entity->kind != UCAD_ENT_POLY) {
            continue;
        }
        int made = explode_poly(drawing, i);
        if (made < 0) {
            return -1;
        }
        if (made > 0) {
            exploded++;
        }
    }
    if (exploded > 0) {
        drawing->modified = 1;
        return 1;
    }
    return 0;
}

static int same_segment(double x0, double y0, double x1, double y1, double ax, double ay, double bx, double by)
{
    double scale = coord_scale(x0, y0, 1.0);
    scale = coord_scale(x1, y1, scale);
    scale = coord_scale(ax, ay, scale);
    scale = coord_scale(bx, by, scale);
    double tol = line_tol(scale);
    int forward = hypot(x0 - ax, y0 - ay) <= tol && hypot(x1 - bx, y1 - by) <= tol;
    int back = hypot(x0 - bx, y0 - by) <= tol && hypot(x1 - ax, y1 - ay) <= tol;
    return forward || back;
}

static int unit2(double x, double y, double *ux, double *uy)
{
    double len = hypot(x, y);
    if (!(len > 1.0e-12) || !isfinite(len)) {
        return 0;
    }
    *ux = x / len;
    *uy = y / len;
    return 1;
}

static int lines_meet(double ax, double ay, double bx, double by, double cx, double cy, double dx, double dy,
                      double *ix, double *iy)
{
    double d1x = bx - ax;
    double d1y = by - ay;
    double d2x = dx - cx;
    double d2y = dy - cy;
    double n1 = hypot(d1x, d1y);
    double n2 = hypot(d2x, d2y);
    double cross = d1x * d2y - d1y * d2x;
    if (!(n1 > 1.0e-12) || !(n2 > 1.0e-12) || !isfinite(cross)) {
        return 0;
    }
    if (fabs(cross) / (n1 * n2) < 1.0e-10) {
        return 0;
    }
    double t = ((cx - ax) * d2y - (cy - ay) * d2x) / cross;
    *ix = ax + t * d1x;
    *iy = ay + t * d1y;
    return isfinite(*ix) && isfinite(*iy);
}

/* u points from the intersection toward the pick. A pick on the intersection uses the farther end. */
static int kept_dir(double ix, double iy, double x0, double y0, double x1, double y1, double px, double py,
                    double *ux, double *uy)
{
    double dx = x1 - x0;
    double dy = y1 - y0;
    double len2 = dx * dx + dy * dy;
    if (!(len2 > 0.0) || !isfinite(px) || !isfinite(py)) {
        return 0;
    }
    double t = ((px - x0) * dx + (py - y0) * dy) / len2;
    double qx = x0 + t * dx;
    double qy = y0 + t * dy;
    if (hypot(qx - ix, qy - iy) > 1.0e-9) {
        return unit2(qx - ix, qy - iy, ux, uy);
    }
    double d0 = hypot(x0 - ix, y0 - iy);
    double d1 = hypot(x1 - ix, y1 - iy);
    if (d0 >= d1) {
        return unit2(x0 - ix, y0 - iy, ux, uy);
    }
    return unit2(x1 - ix, y1 - iy, ux, uy);
}

static void farther_end(double ix, double iy, double ux, double uy, double x0, double y0, double x1, double y1,
                        double *kx, double *ky)
{
    double t0 = (x0 - ix) * ux + (y0 - iy) * uy;
    double t1 = (x1 - ix) * ux + (y1 - iy) * uy;
    if (t0 >= t1) {
        *kx = x0;
        *ky = y0;
    } else {
        *kx = x1;
        *ky = y1;
    }
}

static void remap_line_label(UcadDrawing *drawing, UcadEntity *entity, const UcadEntity *saved, double ox0,
                             double oy0, double ox1, double oy1, double nx0, double ny0, double nx1, double ny1)
{
    if (!entity_string(drawing, saved->text0)[0]) {
        clear_label_fields(entity);
        return;
    }
    double along = saved->u3;
    if (!isfinite(along)) {
        along = 0.5;
    }
    if (along < 0.0) {
        along = 0.0;
    }
    if (along > 1.0) {
        along = 1.0;
    }
    double lx = ox0 + along * (ox1 - ox0);
    double ly = oy0 + along * (oy1 - oy0);
    double ndx = nx1 - nx0;
    double ndy = ny1 - ny0;
    double nlen2 = ndx * ndx + ndy * ndy;
    double scale = coord_scale(nx0, ny0, 1.0);
    scale = coord_scale(nx1, ny1, scale);
    if (!(nlen2 > line_tol(scale) * line_tol(scale))) {
        clear_label_fields(entity);
        return;
    }
    double t = ((lx - nx0) * ndx + (ly - ny0) * ndy) / nlen2;
    if (t < -1.0e-8 || t > 1.0 + 1.0e-8) {
        clear_label_fields(entity);
        return;
    }
    if (t < 0.0) {
        t = 0.0;
    }
    if (t > 1.0) {
        t = 1.0;
    }
    double side = saved->u4;
    if ((ox1 - ox0) * ndx + (oy1 - oy0) * ndy < 0.0) {
        side = -side;
    }
    entity->text0 = saved->text0;
    entity->u2 = saved->u2;
    entity->u3 = t;
    entity->u4 = side;
}

static void place_fillet_line(UcadDrawing *drawing, UcadEntity *entity, const UcadEntity *saved, double ox0,
                              double oy0, double ox1, double oy1, double nx0, double ny0, double nx1, double ny1)
{
    set_world_line(entity, nx0, ny0, nx1, ny1);
    copy_line_look(entity, saved);
    remap_line_label(drawing, entity, saved, ox0, oy0, ox1, oy1, nx0, ny0, nx1, ny1);
    entity->selected = 0;
}

/* Radius direction from the center to the tangent. The normal points the other way.
   An exact axis skips atan2: atan2 of a negative value and -0 is a half turn. */
static double fillet_end_angle(double nx, double ny)
{
    double x = -nx;
    double y = -ny;
    if (x == 0.0 && y == 0.0) {
        return 0.0;
    }
    if (x == 0.0) {
        return y > 0.0 ? k_pi * 0.5 : -k_pi * 0.5;
    }
    if (y == 0.0) {
        return x > 0.0 ? 0.0 : k_pi;
    }
    return atan2(y, x);
}

int ucad_lines_fillet(UcadDrawing *drawing, int first, int second, double px, double py, double qx, double qy,
                      double radius, int trim)
{
    if (!drawing || first < 0 || second < 0 || first >= drawing->ent_count || second >= drawing->ent_count) {
        return 0;
    }
    if (first == second || !isfinite(radius) || radius < 0.0) {
        return 0;
    }
    UcadEntity saved0 = drawing->entities[first];
    UcadEntity saved1 = drawing->entities[second];
    if (!line_pickable(drawing, &saved0) || !line_pickable(drawing, &saved1)) {
        return 0;
    }
    double ax = 0.0;
    double ay = 0.0;
    double bx = 0.0;
    double by = 0.0;
    double cx = 0.0;
    double cy = 0.0;
    double dx = 0.0;
    double dy = 0.0;
    if (!line_world(&saved0, &ax, &ay, &bx, &by) || !line_world(&saved1, &cx, &cy, &dx, &dy)) {
        return 0;
    }
    double ix = 0.0;
    double iy = 0.0;
    if (!lines_meet(ax, ay, bx, by, cx, cy, dx, dy, &ix, &iy)) {
        return -2;
    }
    double u1x = 0.0;
    double u1y = 0.0;
    double u2x = 0.0;
    double u2y = 0.0;
    if (!kept_dir(ix, iy, ax, ay, bx, by, px, py, &u1x, &u1y) ||
        !kept_dir(ix, iy, cx, cy, dx, dy, qx, qy, &u2x, &u2y)) {
        return 0;
    }
    double dot = u1x * u2x + u1y * u2y;
    if (dot > 1.0) {
        dot = 1.0;
    }
    if (dot < -1.0) {
        dot = -1.0;
    }
    double theta = acos(dot);
    if (!(theta > 1.0e-10) || !(k_pi - theta > 1.0e-10)) {
        return -2;
    }
    double dist = 0.0;
    if (radius > 0.0) {
        double half = tan(theta * 0.5);
        if (!(half > 1.0e-15) || !isfinite(half)) {
            return 0;
        }
        dist = radius / half;
    }
    double t1x = ix + u1x * dist;
    double t1y = iy + u1y * dist;
    double t2x = ix + u2x * dist;
    double t2y = iy + u2y * dist;
    double k1x = ax;
    double k1y = ay;
    double k2x = cx;
    double k2y = cy;
    farther_end(ix, iy, u1x, u1y, ax, ay, bx, by, &k1x, &k1y);
    farther_end(ix, iy, u2x, u2y, cx, cy, dx, dy, &k2x, &k2y);
    int change0 = trim && !same_segment(ax, ay, bx, by, k1x, k1y, t1x, t1y);
    int change1 = trim && !same_segment(cx, cy, dx, dy, k2x, k2y, t2x, t2y);
    if (!change0 && !change1 && !(radius > 0.0)) {
        return 2;
    }
    double sx = u1x + u2x;
    double sy = u1y + u2y;
    double slen = hypot(sx, sy);
    if (radius > 0.0 && !(slen > 1.0e-15)) {
        return 0;
    }
    int arc_index = -1;
    if (radius > 0.0) {
        if (!new_model_entity(drawing)) {
            return -1;
        }
        arc_index = drawing->ent_count - 1;
    }
    if (change0) {
        place_fillet_line(drawing, &drawing->entities[first], &saved0, ax, ay, bx, by, k1x, k1y, t1x, t1y);
    }
    if (change1) {
        place_fillet_line(drawing, &drawing->entities[second], &saved1, cx, cy, dx, dy, k2x, k2y, t2x, t2y);
    }
    if (arc_index >= 0) {
        double center = radius / sin(theta * 0.5);
        double ccx = ix + sx / slen * center;
        double ccy = iy + sy / slen * center;
        /* The tangent sits on the line, so its angle is the normal of that line.
           atan2(T - C) flips when the point is nearly on an axis. */
        double n1x = -u1y;
        double n1y = u1x;
        if (n1x * u2x + n1y * u2y < 0.0) {
            n1x = -n1x;
            n1y = -n1y;
        }
        double n2x = -u2y;
        double n2y = u2x;
        if (n2x * u1x + n2y * u1y < 0.0) {
            n2x = -n2x;
            n2y = -n2y;
        }
        double a1 = fillet_end_angle(n1x, n1y);
        double a2 = fillet_end_angle(n2x, n2y);
        double sweep = k_pi - theta;
        double ccw = a2 - a1;
        const double turn = k_pi * 2.0;
        ccw = fmod(ccw, turn);
        if (ccw < 0.0) {
            ccw += turn;
        }
        double start = a1;
        double end = a2;
        if (fabs(ccw - sweep) > 1.0e-4) {
            start = a2;
            end = a1;
        }
        UcadEntity *arc = &drawing->entities[arc_index];
        copy_line_look(arc, &saved0);
        arc->flags = 0;
        arc->selected = 0;
        clear_label_fields(arc);
        arc->kind = UCAD_ENT_ARC;
        arc->x = ccx;
        arc->y = ccy;
        arc->u0 = radius;
        arc->u1 = norm_deg(start);
        arc->u2 = norm_deg(end);
        arc->z = 0.0;
        arc->z2 = 0.0;
        arc->nx = 0.0;
        arc->ny = 0.0;
        arc->nz = 1.0;
    }
    drawing->modified = 1;
    return 1;
}

typedef struct FilletCorner {
    double x, y;
    double uix, uiy, uox, uoy;
    double theta;
    double reach;
    int live;
} FilletCorner;

typedef struct FilletVert {
    double x, y, bulge;
} FilletVert;

static void emit_fillet_corner(FilletVert *out, int *count, const FilletCorner *corner, double radius)
{
    if (!corner->live) {
        out[*count].x = corner->x;
        out[*count].y = corner->y;
        out[*count].bulge = 0.0;
        (*count)++;
        return;
    }
    double tinx = corner->x + corner->uix * corner->reach;
    double tiny = corner->y + corner->uiy * corner->reach;
    double toutx = corner->x + corner->uox * corner->reach;
    double touty = corner->y + corner->uoy * corner->reach;
    double sx = corner->uix + corner->uox;
    double sy = corner->uiy + corner->uoy;
    double slen = hypot(sx, sy);
    double sweep = k_pi - corner->theta;
    double bulge = 0.0;
    if (slen > 1.0e-15 && radius > 0.0) {
        double center = radius / sin(corner->theta * 0.5);
        double ccx = corner->x + sx / slen * center;
        double ccy = corner->y + sy / slen * center;
        double cross = (toutx - tinx) * (ccy - tiny) - (touty - tiny) * (ccx - tinx);
        bulge = tan(sweep * 0.25);
        if (cross < 0.0) {
            bulge = -bulge;
        }
    }
    out[*count].x = tinx;
    out[*count].y = tiny;
    out[*count].bulge = bulge;
    (*count)++;
    out[*count].x = toutx;
    out[*count].y = touty;
    out[*count].bulge = 0.0;
    (*count)++;
}

int ucad_poly_fillet(UcadDrawing *drawing, int index, double radius)
{
    if (!drawing || index < 0 || index >= drawing->ent_count || !isfinite(radius) || radius < 0.0) {
        return 0;
    }
    UcadEntity saved = drawing->entities[index];
    if (saved.kind != UCAD_ENT_POLY || saved.block_owned || !poly_span_ok(drawing, &saved) || saved.nvert < 2) {
        return 0;
    }
    if (layer_hidden(drawing, saved.layer)) {
        return 0;
    }
    int mirror = poly_mirrored(&saved);
    int count = 0;
    for (int i = 0; i < saved.nvert; i++) {
        const UcadVertex *vert = &drawing->verts[saved.vert0 + i];
        if (!poly_kept(&saved, vert)) {
            continue;
        }
        double bulge = mirror ? -vert->bulge : vert->bulge;
        if (fabs(bulge) > 1.0e-8) {
            return 0;
        }
        count++;
    }
    int closed = (saved.flags & UCAD_POLY_CLOSED) != 0;
    if (count < 3) {
        return 2;
    }
    FilletCorner *corners = calloc((size_t)count, sizeof(FilletCorner));
    if (!corners) {
        return -1;
    }
    int n = 0;
    for (int i = 0; i < saved.nvert; i++) {
        const UcadVertex *vert = &drawing->verts[saved.vert0 + i];
        if (!poly_kept(&saved, vert)) {
            continue;
        }
        map_ocs(&saved, vert->x, vert->y, vert->z, &corners[n].x, &corners[n].y);
        n++;
    }
    int had = 0;
    for (int c = 0; c < n; c++) {
        int interior = closed || (c > 0 && c + 1 < n);
        if (!interior) {
            continue;
        }
        int prev = (c + n - 1) % n;
        int next = (c + 1) % n;
        if (!unit2(corners[prev].x - corners[c].x, corners[prev].y - corners[c].y, &corners[c].uix,
                   &corners[c].uiy) ||
            !unit2(corners[next].x - corners[c].x, corners[next].y - corners[c].y, &corners[c].uox,
                   &corners[c].uoy)) {
            continue;
        }
        double dot = corners[c].uix * corners[c].uox + corners[c].uiy * corners[c].uoy;
        if (dot > 1.0) {
            dot = 1.0;
        }
        if (dot < -1.0) {
            dot = -1.0;
        }
        double theta = acos(dot);
        if (!(theta > 1.0e-8) || !(k_pi - theta > 1.0e-8)) {
            continue;
        }
        corners[c].theta = theta;
        corners[c].live = 1;
        had = 1;
        if (radius > 0.0) {
            double half = tan(theta * 0.5);
            if (!(half > 1.0e-15)) {
                corners[c].live = 0;
                continue;
            }
            corners[c].reach = radius / half;
        }
    }
    if (!had || !(radius > 0.0)) {
        free(corners);
        return 2;
    }
    int guard = n + 2;
    while (guard-- > 0) {
        int changed = 0;
        int edges = closed ? n : n - 1;
        for (int e = 0; e < edges; e++) {
            int a = e;
            int b = (e + 1) % n;
            double len = hypot(corners[b].x - corners[a].x, corners[b].y - corners[a].y);
            double limit = len + 1.0e-8 * (len > 1.0 ? len : 1.0);
            if (corners[a].reach + corners[b].reach > limit) {
                if (corners[a].reach > corners[b].reach) {
                    corners[a].reach = 0.0;
                    corners[a].live = 0;
                } else {
                    corners[b].reach = 0.0;
                    corners[b].live = 0;
                }
                changed = 1;
            }
        }
        if (!changed) {
            break;
        }
    }
    int live = 0;
    for (int c = 0; c < n; c++) {
        if (corners[c].live) {
            live++;
        }
    }
    if (live <= 0) {
        free(corners);
        return -3;
    }
    FilletVert *out = calloc((size_t)n * 2, sizeof(FilletVert));
    if (!out) {
        free(corners);
        return -1;
    }
    int out_n = 0;
    if (closed) {
        for (int e = 0; e < n; e++) {
            emit_fillet_corner(out, &out_n, &corners[(e + 1) % n], radius);
        }
    } else {
        emit_fillet_corner(out, &out_n, &corners[0], radius);
        for (int c = 1; c + 1 < n; c++) {
            emit_fillet_corner(out, &out_n, &corners[c], radius);
        }
        emit_fillet_corner(out, &out_n, &corners[n - 1], radius);
    }
    free(corners);
    if (out_n < 2) {
        free(out);
        return 0;
    }
    int base = drawing->vert_count;
    for (int i = 0; i < out_n; i++) {
        if (!push_vert(drawing, out[i].x, out[i].y)) {
            drawing->vert_count = base;
            free(out);
            return -1;
        }
        drawing->verts[drawing->vert_count - 1].bulge = out[i].bulge;
    }
    free(out);
    UcadEntity *entity = &drawing->entities[index];
    entity->vert0 = base;
    entity->nvert = out_n;
    entity->flags &= ~UCAD_POLY_SPLINE;
    entity->nx = 0.0;
    entity->ny = 0.0;
    entity->nz = 1.0;
    entity->z = 0.0;
    entity->z2 = 0.0;
    entity->selected = 0;
    drawing->modified = 1;
    return 1;
}

static void resolve_color(const Walk *walk, const UcadEntity *entity, int layer, int *aci, int *truecolor)
{
    if (entity->truecolor >= 0) {
        *truecolor = entity->truecolor & 0xFFFFFF;
        *aci = 7;
        return;
    }
    int color = entity->color;
    if (color == 0) {
        *aci = walk->in_color > 0 ? walk->in_color : 7;
        *truecolor = walk->in_true;
        return;
    }
    *truecolor = -1;
    if (color == 256 || color < 0) {
        int layer_color = 7;
        if (walk->drawing && layer >= 0 && layer < walk->drawing->layer_count) {
            layer_color = walk->drawing->layers[layer].color;
        }
        if (layer_color <= 0 || layer_color == 256) {
            layer_color = 7;
        }
        *aci = layer_color;
        return;
    }
    *aci = color;
}

static UcadColor paint(int aci, int truecolor)
{
    int red = 255;
    int green = 255;
    int blue = 255;
    if (truecolor >= 0) {
        red = (truecolor >> 16) & 255;
        green = (truecolor >> 8) & 255;
        blue = truecolor & 255;
    } else {
        ucad_aci_rgb(aci, &red, &green, &blue);
    }
    return rgb_color(red, green, blue);
}

static void emit_entity(Walk *walk, const UcadEntity *entity);

static void resolve_stroke(const Walk *walk, const UcadEntity *entity, int layer, int *ltype, int *weight,
                           double *scale)
{
    const UcadDrawing *drawing = walk->drawing;
    int lt = entity->ltype;
    if (lt == -2) {
        lt = walk->in_ltype;
    } else if (lt == -3) {
        lt = -1;
    } else if (lt < 0) {
        lt = -1;
        if (drawing && layer >= 0 && layer < drawing->layer_count) {
            lt = drawing->layers[layer].ltype;
        }
    }
    if (!drawing || lt < 0 || lt >= drawing->ltype_count) {
        lt = -1;
    } else if (drawing->ltypes[lt].ndash <= 0 || same_text(drawing->ltypes[lt].name, "CONTINUOUS")) {
        lt = -1;
    }
    int w = entity->weight;
    if (w == -2) {
        w = walk->in_weight;
    } else if (w == -1) {
        w = -3;
        if (drawing && layer >= 0 && layer < drawing->layer_count) {
            w = drawing->layers[layer].lineweight;
        }
    }
    double global = drawing && drawing->ltscale > 0.0 ? drawing->ltscale : 0.0;
    double local = entity->ltscale > 0.0 ? entity->ltscale : 0.0;
    *ltype = lt;
    *weight = w;
    *scale = global > 0.0 && local > 0.0 ? global * local : 0.0;
}

static float weight_pixels(const UcadDrawing *drawing, int weight)
{
    if (!drawing || !drawing->lwdisplay || weight <= 0) {
        return 0.0f;
    }
    /* 0.20 mm is about 0.76 px at 96 dpi. Thinner stored widths stay a hairline.
     * A negative weight is ByLayer's default and stays a hairline too. */
    double pixels = ((double)weight / 100.0) * 96.0 / 25.4;
    if (pixels < 0.75) {
        return 0.0f;
    }
    return (float)pixels;
}

static void begin_stroke(Walk *walk, const UcadEntity *entity, int layer)
{
    int ltype = -1;
    int weight = -3;
    double scale = 0.0;
    resolve_stroke(walk, entity, layer, &ltype, &weight, &scale);
    walk->dash = NULL;
    walk->ndash = 0;
    walk->dash_scale = 0.0;
    walk->dash_i = 0;
    walk->dash_into = 0.0;
    walk->weight_px = weight_pixels(walk->drawing, weight);
    if (ltype >= 0 && walk->drawing && scale > 0.0) {
        const UcadLtype *entry = &walk->drawing->ltypes[ltype];
        if (entry->ndash > 0 && entry->dash0 >= 0 &&
            entry->dash0 + entry->ndash <= walk->drawing->scalar_count && walk->drawing->scalars) {
            walk->dash = walk->drawing->scalars + entry->dash0;
            walk->ndash = entry->ndash;
            walk->dash_scale = scale;
        }
    }
}

static void expand_insert(Walk *walk, const UcadEntity *entity, int layer, int aci, int truecolor)
{
    if (walk->depth >= DXF_INSERT_DEPTH) {
        return;
    }
    const UcadDrawing *drawing = walk->drawing;
    if (!drawing || entity->block < 0 || entity->block >= drawing->block_count) {
        return;
    }
    const UcadBlock *block = &drawing->blocks[entity->block];
    if (block->ent0 < 0 || block->nent < 0 || block->ent0 > drawing->ent_count ||
        block->nent > drawing->ent_count - block->ent0) {
        return;
    }
    int cols = entity->extra0 <= 0 ? 1 : entity->extra0;
    int rows = entity->extra1 <= 0 ? 1 : entity->extra1;
    if (cols > DXF_ARRAY_CAP) {
        cols = DXF_ARRAY_CAP;
    }
    if (rows > DXF_ARRAY_CAP) {
        rows = DXF_ARRAY_CAP;
    }
    double sx = entity->u0 == 0.0 ? 1.0 : entity->u0;
    double sy = entity->u1 == 0.0 ? 1.0 : entity->u1;
    double radians = entity->u2 * (k_pi / 180.0);
    double c = cos(radians);
    double s = sin(radians);
    Xform saved = walk->xf;
    int saved_layer = walk->in_layer;
    int saved_color = walk->in_color;
    int saved_true = walk->in_true;
    int saved_ltype = walk->in_ltype;
    int saved_weight = walk->in_weight;
    int child_ltype = -1;
    int child_weight = -3;
    double ignored_scale = 0.0;
    resolve_stroke(walk, entity, layer, &child_ltype, &child_weight, &ignored_scale);
    walk->in_layer = layer;
    walk->in_color = aci > 0 ? aci : 7;
    walk->in_true = truecolor;
    walk->in_ltype = child_ltype;
    walk->in_weight = child_weight;
    walk->depth++;
    for (int row = 0; row < rows; row++) {
        for (int col = 0; col < cols; col++) {
            double ox = (double)col * entity->u3;
            double oy = (double)row * entity->u4;
            double ix = entity->x + c * ox - s * oy;
            double iy = entity->y + s * ox + c * oy;
            Xform local;
            local.m00 = c * sx;
            local.m01 = -s * sy;
            local.m10 = s * sx;
            local.m11 = c * sy;
            local.tx = ix - (local.m00 * block->base_x + local.m01 * block->base_y);
            local.ty = iy - (local.m10 * block->base_x + local.m11 * block->base_y);
            Xform ocs = entity_ocs(entity, entity->z);
            int ocs_identity = ocs.m00 == 1.0 && ocs.m01 == 0.0 && ocs.m10 == 0.0 && ocs.m11 == 1.0 &&
                               ocs.tx == 0.0 && ocs.ty == 0.0;
            walk->xf = xform_mul(saved, ocs_identity ? local : xform_mul(ocs, local));
            for (int i = 0; i < block->nent; i++) {
                emit_entity(walk, &drawing->entities[block->ent0 + i]);
            }
        }
    }
    walk->xf = saved;
    walk->in_layer = saved_layer;
    walk->in_color = saved_color;
    walk->in_true = saved_true;
    walk->in_ltype = saved_ltype;
    walk->in_weight = saved_weight;
    walk->depth--;
}

static int poly_span_ok(const UcadDrawing *drawing, const UcadEntity *entity)
{
    return drawing && entity->vert0 >= 0 && entity->nvert >= 0 && entity->vert0 <= drawing->vert_count &&
           entity->nvert <= drawing->vert_count - entity->vert0;
}

static void emit_wide(Walk *walk, double x0, double y0, double x1, double y1, double bulge, double sw, double ew,
                      UcadColor color)
{
    if (hypot(x1 - x0, y1 - y0) < 1.0e-12 && fabs(bulge) < 1.0e-8) {
        stroke(walk, x0, y0, x0, y0, color);
        return;
    }
    double sx[258];
    double sy[258];
    double hw[258];
    int count = 0;
    double cx = 0.0;
    double cy = 0.0;
    double radius = 0.0;
    double a0 = 0.0;
    double a1 = 0.0;
    if (!bulge_info(x0, y0, x1, y1, bulge, &cx, &cy, &radius, &a0, &a1)) {
        sx[0] = x0;
        sy[0] = y0;
        hw[0] = sw * 0.5;
        sx[1] = x1;
        sy[1] = y1;
        hw[1] = ew * 0.5;
        count = 2;
    } else {
        double alpha = fabs(a0 - a1);
        int steps = steps_for(walk, radius, alpha);
        if (steps > 256) {
            steps = 256;
        }
        for (int i = 0; i <= steps; i++) {
            double u = (double)i / (double)steps;
            double t = a0 + (a1 - a0) * u;
            sx[i] = i == 0 ? x0 : i == steps ? x1 : cx + radius * cos(t);
            sy[i] = i == 0 ? y0 : i == steps ? y1 : cy + radius * sin(t);
            hw[i] = (sw + (ew - sw) * u) * 0.5;
        }
        count = steps + 1;
    }
    double lx[258];
    double ly[258];
    double rx[258];
    double ry[258];
    for (int i = 0; i < count; i++) {
        double tx = 0.0;
        double ty = 0.0;
        if (i == 0) {
            tx = sx[1] - sx[0];
            ty = sy[1] - sy[0];
        } else if (i == count - 1) {
            tx = sx[i] - sx[i - 1];
            ty = sy[i] - sy[i - 1];
        } else {
            tx = sx[i + 1] - sx[i - 1];
            ty = sy[i + 1] - sy[i - 1];
        }
        double len = hypot(tx, ty);
        if (len < 1.0e-12) {
            tx = 1.0;
            ty = 0.0;
            len = 1.0;
        }
        double nx = -ty / len;
        double ny = tx / len;
        lx[i] = sx[i] + nx * hw[i];
        ly[i] = sy[i] + ny * hw[i];
        rx[i] = sx[i] - nx * hw[i];
        ry[i] = sy[i] - ny * hw[i];
    }
    for (int i = 1; i < count; i++) {
        stroke(walk, lx[i - 1], ly[i - 1], lx[i], ly[i], color);
        stroke(walk, rx[i - 1], ry[i - 1], rx[i], ry[i], color);
    }
    stroke(walk, lx[0], ly[0], rx[0], ry[0], color);
    stroke(walk, lx[count - 1], ly[count - 1], rx[count - 1], ry[count - 1], color);
}

static void emit_segment(Walk *walk, double x0, double y0, double x1, double y1, double bulge, double sw, double ew,
                         UcadColor color)
{
    if (sw > 1.0e-9 || ew > 1.0e-9) {
        emit_wide(walk, x0, y0, x1, y1, bulge, sw, ew, color);
    } else {
        bulge_arc(walk, x0, y0, x1, y1, bulge, color);
    }
}

static void emit_poly(Walk *walk, const UcadEntity *entity, UcadColor color)
{
    const UcadDrawing *drawing = walk->drawing;
    if (!poly_span_ok(drawing, entity) || entity->nvert < 1) {
        return;
    }
    int first = -1;
    int prev = -1;
    int kept = 0;
    for (int i = 0; i < entity->nvert; i++) {
        const UcadVertex *vert = &drawing->verts[entity->vert0 + i];
        if (!poly_kept(entity, vert)) {
            continue;
        }
        if (first < 0) {
            first = i;
        }
        if (prev >= 0) {
            const UcadVertex *a = &drawing->verts[entity->vert0 + prev];
            emit_segment(walk, a->x, a->y, vert->x, vert->y, a->bulge, a->sw, a->ew, color);
        }
        prev = i;
        kept++;
    }
    if (kept == 1 && prev >= 0) {
        const UcadVertex *vert = &drawing->verts[entity->vert0 + prev];
        stroke(walk, vert->x, vert->y, vert->x, vert->y, color);
        return;
    }
    if ((entity->flags & UCAD_POLY_CLOSED) && kept >= 2 && first >= 0 && prev >= 0 && prev != first) {
        const UcadVertex *a = &drawing->verts[entity->vert0 + prev];
        const UcadVertex *b = &drawing->verts[entity->vert0 + first];
        emit_segment(walk, a->x, a->y, b->x, b->y, a->bulge, a->sw, a->ew, color);
    }
}

static void emit_poly_mixed(Walk *walk, const UcadEntity *entity, UcadColor color)
{
    const UcadDrawing *drawing = walk->drawing;
    if (!poly_span_ok(drawing, entity)) {
        return;
    }
    double det = 0.0;
    {
        Xform ocs = entity_ocs(entity, 0.0);
        det = ocs.m00 * ocs.m11 - ocs.m01 * ocs.m10;
    }
    int first = -1;
    int prev = -1;
    int kept = 0;
    for (int i = 0; i < entity->nvert; i++) {
        const UcadVertex *vert = &drawing->verts[entity->vert0 + i];
        if (!poly_kept(entity, vert)) {
            continue;
        }
        if (first < 0) {
            first = i;
        }
        if (prev >= 0) {
            const UcadVertex *a = &drawing->verts[entity->vert0 + prev];
            double bulge = det < 0.0 ? -a->bulge : a->bulge;
            double ax = 0.0;
            double ay = 0.0;
            double bx = 0.0;
            double by = 0.0;
            map_ocs(entity, a->x, a->y, a->z, &ax, &ay);
            map_ocs(entity, vert->x, vert->y, vert->z, &bx, &by);
            emit_segment(walk, ax, ay, bx, by, bulge, a->sw, a->ew, color);
        }
        prev = i;
        kept++;
    }
    if (kept == 1 && prev >= 0) {
        const UcadVertex *vert = &drawing->verts[entity->vert0 + prev];
        double x = 0.0;
        double y = 0.0;
        map_ocs(entity, vert->x, vert->y, vert->z, &x, &y);
        stroke(walk, x, y, x, y, color);
        return;
    }
    if ((entity->flags & UCAD_POLY_CLOSED) && kept >= 2 && first >= 0 && prev != first) {
        const UcadVertex *a = &drawing->verts[entity->vert0 + prev];
        const UcadVertex *b = &drawing->verts[entity->vert0 + first];
        double bulge = det < 0.0 ? -a->bulge : a->bulge;
        double ax = 0.0;
        double ay = 0.0;
        double bx = 0.0;
        double by = 0.0;
        map_ocs(entity, a->x, a->y, a->z, &ax, &ay);
        map_ocs(entity, b->x, b->y, b->z, &bx, &by);
        emit_segment(walk, ax, ay, bx, by, bulge, a->sw, a->ew, color);
    }
}

enum { MTEXT_LINE_CAP = 128 };

typedef struct MtextRun {
    const char *text;
    int len;
    double width;
    double x;
    double y;
} MtextRun;

static double mtext_span(const char *text, int len, double height, double factor)
{
    double natural = (double)ucad_text_width_span(text, len, 1.0f) * height / 8.0;
    if (!(natural > 0.0)) {
        int chars = 0;
        for (int i = 0; i < len; i++) {
            unsigned char ch = (unsigned char)text[i];
            if (ch != '\n' && ch != '\r') {
                chars++;
            }
        }
        if (chars > 0) {
            natural = 0.6 * height * (double)chars;
        }
    }
    double width = natural * factor;
    if (!isfinite(width) || width < 0.0) {
        width = 0.0;
    }
    return width;
}

static int mtext_wrap(const char *text, int len, double limit, double height, double factor, MtextRun *runs,
                      int count, int cap)
{
    if (count >= cap) {
        return count;
    }
    if (len <= 0) {
        runs[count].text = text;
        runs[count].len = 0;
        runs[count].width = 0.0;
        return count + 1;
    }
    if (!(limit > 0.0)) {
        runs[count].text = text;
        runs[count].len = len;
        runs[count].width = mtext_span(text, len, height, factor);
        return count + 1;
    }
    int i = 0;
    while (i < len && count < cap) {
        if (count == cap - 1) {
            runs[count].text = text + i;
            runs[count].len = len - i;
            runs[count].width = mtext_span(text + i, len - i, height, factor);
            return count + 1;
        }
        int j = i;
        int last_break = -1;
        while (j < len) {
            if (text[j] == ' ') {
                last_break = j;
            }
            double width = mtext_span(text + i, j - i + 1, height, factor);
            if (width > limit && j > i) {
                break;
            }
            j++;
        }
        if (j >= len) {
            runs[count].text = text + i;
            runs[count].len = len - i;
            runs[count].width = mtext_span(text + i, len - i, height, factor);
            return count + 1;
        }
        if (last_break > i) {
            runs[count].text = text + i;
            runs[count].len = last_break - i;
            runs[count].width = mtext_span(text + i, last_break - i, height, factor);
            count++;
            i = last_break + 1;
            continue;
        }
        if (j <= i) {
            j = i + 1;
        }
        runs[count].text = text + i;
        runs[count].len = j - i;
        runs[count].width = mtext_span(text + i, j - i, height, factor);
        count++;
        i = j;
    }
    return count;
}

static void emit_mtext(Walk *walk, const UcadEntity *entity, UcadColor color)
{
    const char *text = entity_string(walk->drawing, entity->text0);
    const UcadStyle *style = NULL;
    if (walk->drawing && entity->style >= 0 && entity->style < walk->drawing->style_count) {
        style = &walk->drawing->styles[entity->style];
    }
    double height = entity->u0 > 0.0 ? entity->u0 : 1.0;
    double width_factor = 1.0;
    double oblique = 0.0;
    if (style) {
        if (style->height > 0.0) {
            height = style->height;
        }
        if (style->width > 0.0) {
            width_factor = style->width;
        }
        oblique = style->oblique;
    }
    double limit = entity->u2 > 0.0 ? entity->u2 : 0.0;
    MtextRun runs[MTEXT_LINE_CAP];
    memset(runs, 0, sizeof runs);
    int count = 0;
    int start = 0;
    int text_len = (int)strlen(text);
    for (int i = 0; i <= text_len && count < MTEXT_LINE_CAP; i++) {
        if (i != text_len && text[i] != '\n') {
            continue;
        }
        if (count >= MTEXT_LINE_CAP - 1 && i != text_len) {
            count = mtext_wrap(text + start, text_len - start, 0.0, height, width_factor, runs, count,
                               MTEXT_LINE_CAP);
            break;
        }
        int len = i - start;
        if (len > 0 && text[start + len - 1] == '\r') {
            len--;
        }
        count = mtext_wrap(text + start, len, limit, height, width_factor, runs, count, MTEXT_LINE_CAP);
        start = i + 1;
    }
    if (count < 1) {
        runs[0].text = text;
        runs[0].len = 0;
        runs[0].width = 0.0;
        count = 1;
    }
    int align_h = entity->align_h;
    if (align_h < 0 || align_h > 2) {
        align_h = 0;
    }
    int align_v = entity->align_v;
    double spacing = height * 5.0 / 3.0;
    double first_base = 0.0;
    if (align_v == 3) {
        first_base = -height;
    } else if (align_v == 2) {
        first_base = -0.5 * height + (double)(count - 1) * spacing * 0.5;
    } else if (align_v == 1) {
        first_base = 0.2 * height + (double)(count - 1) * spacing;
    }
    double box_w = limit;
    if (!(box_w > 0.0)) {
        box_w = 0.0;
        for (int i = 0; i < count; i++) {
            if (runs[i].width > box_w) {
                box_w = runs[i].width;
            }
        }
    }
    double box_left = 0.0;
    if (align_h == 1) {
        box_left = -0.5 * box_w;
    } else if (align_h == 2) {
        box_left = -box_w;
    }
    for (int i = 0; i < count; i++) {
        double line_w = runs[i].width;
        double lx = box_left;
        if (align_h == 1) {
            lx = box_left + (box_w - line_w) * 0.5;
        } else if (align_h == 2) {
            lx = box_left + (box_w - line_w);
        }
        runs[i].x = lx;
        runs[i].y = first_base - (double)i * spacing;
    }
    double rot = entity->u1;
    double radians = rot * (k_pi / 180.0);
    double c = cos(radians);
    double s = sin(radians);
    double shear = tan(oblique * (k_pi / 180.0));
    if (!isfinite(shear)) {
        shear = 0.0;
    }
    double lean = shear * height;
    double att_x = entity->x;
    double att_y = entity->y;
    for (int i = 0; i < count; i++) {
        double box[4][2] = {{runs[i].x, runs[i].y},
                            {runs[i].x + runs[i].width, runs[i].y},
                            {runs[i].x + runs[i].width + lean, runs[i].y + height},
                            {runs[i].x + lean, runs[i].y + height}};
        for (int k = 0; k < 4; k++) {
            double px = att_x + c * box[k][0] - s * box[k][1];
            double py = att_y + s * box[k][0] + c * box[k][1];
            double wx = 0.0;
            double wy = 0.0;
            xform_apply(walk->xf, px, py, &wx, &wy);
            note(walk, wx, wy);
        }
    }
    if (!walk->frame || !walk->view) {
        return;
    }
    double x_axis_x = walk->xf.m00 * c + walk->xf.m01 * s;
    double x_axis_y = walk->xf.m10 * c + walk->xf.m11 * s;
    double y_axis_x = walk->xf.m00 * (-s) + walk->xf.m01 * c;
    double y_axis_y = walk->xf.m10 * (-s) + walk->xf.m11 * c;
    double x_scale = hypot(x_axis_x, x_axis_y);
    double y_scale = hypot(y_axis_x, y_axis_y);
    double pixel_h = height * walk->view->pixels_per_unit * y_scale;
    if (!(pixel_h >= 2.0)) {
        return;
    }
    double angle = atan2(x_axis_y, x_axis_x);
    double x_factor = 1.0;
    if (y_scale > 1.0e-12) {
        x_factor = x_scale / y_scale;
    }
    x_factor *= width_factor;
    for (int i = 0; i < count; i++) {
        if (runs[i].len <= 0) {
            continue;
        }
        double left_x = att_x + c * runs[i].x - s * runs[i].y;
        double left_y = att_y + s * runs[i].x + c * runs[i].y;
        double wx = 0.0;
        double wy = 0.0;
        xform_apply(walk->xf, left_x, left_y, &wx, &wy);
        double sx = 0.0;
        double sy = 0.0;
        ucad_view_world_to_screen(walk->view, walk->viewport, wx, wy, &sx, &sy);
        if (sx < walk->viewport.x || sy < walk->viewport.y || sx > walk->viewport.x + walk->viewport.w ||
            sy > walk->viewport.y + walk->viewport.h) {
            continue;
        }
        char drawn[1024];
        int ncopy = 0;
        for (int k = 0; k < runs[i].len && ncopy < 1023; k++) {
            char ch = runs[i].text[k];
            if (ch == '\n' || ch == '\r') {
                continue;
            }
            drawn[ncopy++] = ch;
        }
        drawn[ncopy] = 0;
        if (!drawn[0]) {
            continue;
        }
        ucad_frame_text_rotated(walk->frame, (float)sx, (float)(sy - pixel_h), (float)(pixel_h / 8.0),
                                (float)angle, (float)x_factor, (float)shear, color, drawn);
    }
}

static void emit_text_run(Walk *walk, const UcadEntity *entity, const char *text, UcadColor color)
{
    if (!text) {
        text = "";
    }
    const UcadStyle *style = NULL;
    if (walk->drawing && entity->style >= 0 && entity->style < walk->drawing->style_count) {
        style = &walk->drawing->styles[entity->style];
    }
    double height = entity->u0 > 0.0 ? entity->u0 : 1.0;
    double width_factor = 1.0;
    double oblique = 0.0;
    if (style) {
        if (style->height > 0.0) {
            height = style->height;
        }
        if (style->width > 0.0) {
            width_factor = style->width;
        }
        oblique = style->oblique;
    }
    double natural = (double)ucad_text_width(text, 1.0f) * height / 8.0;
    if (!(natural > 0.0)) {
        natural = text[0] ? 0.6 * height * (double)strlen(text) : 0.0;
    }
    int mtext = (entity->flags & UCAD_TEXT_MTEXT) != 0;
    int align_h = entity->align_h;
    int align_v = entity->align_v;
    double width = natural;
    double rot = entity->u1;
    int fitted = !mtext && (align_h == 3 || align_h == 5);
    if (fitted) {
        double dx = entity->x2 - entity->x;
        double dy = entity->y2 - entity->y;
        double span = hypot(dx, dy);
        if (span > 1.0e-9) {
            rot = atan2(dy, dx) * (180.0 / k_pi);
            if (align_h == 3 && natural > 1.0e-9) {
                height *= span / natural;
                width = span;
                natural = span;
            } else if (align_h == 5) {
                width = span;
            }
        }
    } else {
        width = natural * width_factor;
    }
    if (!mtext && align_h == 4) {
        align_h = 1;
        align_v = 2;
    }
    double hx = 0.0;
    double hy = 0.0;
    if (!fitted) {
        if (align_h == 1) {
            hx = 0.5 * width;
        } else if (align_h == 2) {
            hx = width;
        }
        if (align_v == 1) {
            hy = -0.2 * height;
        } else if (align_v == 2) {
            hy = 0.5 * height;
        } else if (align_v == 3) {
            hy = height;
        }
    }
    int use_second = !mtext && !fitted && (entity->align_h != 0 || entity->align_v != 0);
    double att_x = use_second ? entity->x2 : entity->x;
    double att_y = use_second ? entity->y2 : entity->y;
    double radians = rot * (k_pi / 180.0);
    double c = cos(radians);
    double s = sin(radians);
    double left_x = att_x - (c * hx - s * hy);
    double left_y = att_y - (s * hx + c * hy);
    double shear = tan(oblique * (k_pi / 180.0));
    if (!isfinite(shear)) {
        shear = 0.0;
    }
    double lean = shear * height;
    double box[4][2] = {{0.0, 0.0}, {width, 0.0}, {width + lean, height}, {lean, height}};
    for (int i = 0; i < 4; i++) {
        double px = left_x + c * box[i][0] - s * box[i][1];
        double py = left_y + s * box[i][0] + c * box[i][1];
        double wx = 0.0;
        double wy = 0.0;
        xform_apply(walk->xf, px, py, &wx, &wy);
        note(walk, wx, wy);
    }
    if (!walk->frame || !walk->view || !text[0]) {
        return;
    }
    double x_axis_x = walk->xf.m00 * c + walk->xf.m01 * s;
    double x_axis_y = walk->xf.m10 * c + walk->xf.m11 * s;
    double y_axis_x = walk->xf.m00 * (-s) + walk->xf.m01 * c;
    double y_axis_y = walk->xf.m10 * (-s) + walk->xf.m11 * c;
    double x_scale = hypot(x_axis_x, x_axis_y);
    double y_scale = hypot(y_axis_x, y_axis_y);
    double pixel_h = height * walk->view->pixels_per_unit * y_scale;
    if (!(pixel_h >= 2.0)) {
        return;
    }
    double wx = 0.0;
    double wy = 0.0;
    xform_apply(walk->xf, left_x, left_y, &wx, &wy);
    double sx = 0.0;
    double sy = 0.0;
    ucad_view_world_to_screen(walk->view, walk->viewport, wx, wy, &sx, &sy);
    if (sx < walk->viewport.x || sy < walk->viewport.y || sx > walk->viewport.x + walk->viewport.w ||
        sy > walk->viewport.y + walk->viewport.h) {
        return;
    }
    double angle = atan2(x_axis_y, x_axis_x);
    double x_factor = 1.0;
    if (y_scale > 1.0e-12) {
        x_factor = x_scale / y_scale;
    }
    if (!fitted) {
        x_factor *= width_factor;
    } else if (entity->align_h == 5 && natural > 1.0e-9 && width > 0.0) {
        x_factor *= width / natural;
    }
    ucad_frame_text_rotated(walk->frame, (float)sx, (float)(sy - pixel_h), (float)(pixel_h / 8.0),
                            (float)angle, (float)x_factor, (float)shear, color, text);
}

static void emit_text(Walk *walk, const UcadEntity *entity, UcadColor color)
{
    if ((entity->flags & UCAD_TEXT_MTEXT) != 0) {
        emit_mtext(walk, entity, color);
        return;
    }
    emit_text_run(walk, entity, entity_string(walk->drawing, entity->text0), color);
}

/* Corners match the boxes emit_text and emit_mtext note, measured in the text plane. */
typedef struct TextBox {
    double c;
    double s;
    double ox;
    double oy;
    double min_x;
    double min_y;
    double max_x;
    double max_y;
    double att_x;
    double att_y;
} TextBox;

static void text_cover(double *min_x, double *min_y, double *max_x, double *max_y, int *any, double x, double y,
                       double width, double height, double lean)
{
    double xs[4] = {x, x + width, x + width + lean, x + lean};
    double ys[4] = {y, y, y + height, y + height};
    for (int i = 0; i < 4; i++) {
        if (!isfinite(xs[i]) || !isfinite(ys[i])) {
            continue;
        }
        if (!*any) {
            *min_x = xs[i];
            *max_x = xs[i];
            *min_y = ys[i];
            *max_y = ys[i];
            *any = 1;
            continue;
        }
        if (xs[i] < *min_x) {
            *min_x = xs[i];
        }
        if (xs[i] > *max_x) {
            *max_x = xs[i];
        }
        if (ys[i] < *min_y) {
            *min_y = ys[i];
        }
        if (ys[i] > *max_y) {
            *max_y = ys[i];
        }
    }
}

static int text_box(const UcadDrawing *drawing, const UcadEntity *entity, TextBox *box)
{
    if (!entity || entity->kind != UCAD_ENT_TEXT || !box) {
        return 0;
    }
    memset(box, 0, sizeof *box);
    const char *text = "";
    if (drawing) {
        text = entity_string(drawing, entity->text0);
    }
    const UcadStyle *style = NULL;
    if (drawing && entity->style >= 0 && entity->style < drawing->style_count) {
        style = &drawing->styles[entity->style];
    }
    double height = entity->u0 > 0.0 ? entity->u0 : 1.0;
    double width_factor = 1.0;
    double oblique = 0.0;
    if (style) {
        if (style->height > 0.0) {
            height = style->height;
        }
        if (style->width > 0.0) {
            width_factor = style->width;
        }
        oblique = style->oblique;
    }
    int mtext = (entity->flags & UCAD_TEXT_MTEXT) != 0;
    double rot = entity->u1;
    double att_x = entity->x;
    double att_y = entity->y;
    double ox = entity->x;
    double oy = entity->y;
    int any = 0;
    double min_x = 0.0;
    double min_y = 0.0;
    double max_x = 0.0;
    double max_y = 0.0;
    double lean = 0.0;
    if (mtext) {
        double limit = entity->u2 > 0.0 ? entity->u2 : 0.0;
        MtextRun runs[MTEXT_LINE_CAP];
        memset(runs, 0, sizeof runs);
        int count = 0;
        int start = 0;
        int text_len = (int)strlen(text);
        for (int i = 0; i <= text_len && count < MTEXT_LINE_CAP; i++) {
            if (i != text_len && text[i] != '\n') {
                continue;
            }
            if (count >= MTEXT_LINE_CAP - 1 && i != text_len) {
                count = mtext_wrap(text + start, text_len - start, 0.0, height, width_factor, runs, count,
                                   MTEXT_LINE_CAP);
                break;
            }
            int len = i - start;
            if (len > 0 && text[start + len - 1] == '\r') {
                len--;
            }
            count = mtext_wrap(text + start, len, limit, height, width_factor, runs, count, MTEXT_LINE_CAP);
            start = i + 1;
        }
        if (count < 1) {
            runs[0].text = text;
            runs[0].len = 0;
            runs[0].width = 0.0;
            count = 1;
        }
        int align_h = entity->align_h;
        if (align_h < 0 || align_h > 2) {
            align_h = 0;
        }
        int align_v = entity->align_v;
        double spacing = height * 5.0 / 3.0;
        double first_base = 0.0;
        if (align_v == 3) {
            first_base = -height;
        } else if (align_v == 2) {
            first_base = -0.5 * height + (double)(count - 1) * spacing * 0.5;
        } else if (align_v == 1) {
            first_base = 0.2 * height + (double)(count - 1) * spacing;
        }
        double box_w = limit;
        if (!(box_w > 0.0)) {
            box_w = 0.0;
            for (int i = 0; i < count; i++) {
                if (runs[i].width > box_w) {
                    box_w = runs[i].width;
                }
            }
        }
        double box_left = 0.0;
        if (align_h == 1) {
            box_left = -0.5 * box_w;
        } else if (align_h == 2) {
            box_left = -box_w;
        }
        double shear = tan(oblique * (k_pi / 180.0));
        if (!isfinite(shear)) {
            shear = 0.0;
        }
        lean = shear * height;
        for (int i = 0; i < count; i++) {
            double line_w = runs[i].width;
            double lx = box_left;
            if (align_h == 1) {
                lx = box_left + (box_w - line_w) * 0.5;
            } else if (align_h == 2) {
                lx = box_left + (box_w - line_w);
            }
            double ly = first_base - (double)i * spacing;
            text_cover(&min_x, &min_y, &max_x, &max_y, &any, lx, ly, line_w, height, lean);
        }
    } else {
        double natural = (double)ucad_text_width(text, 1.0f) * height / 8.0;
        if (!(natural > 0.0)) {
            natural = text[0] ? 0.6 * height * (double)strlen(text) : 0.0;
        }
        int align_h = entity->align_h;
        int align_v = entity->align_v;
        double width = natural;
        int fitted = align_h == 3 || align_h == 5;
        if (fitted) {
            double dx = entity->x2 - entity->x;
            double dy = entity->y2 - entity->y;
            double span = hypot(dx, dy);
            if (span > 1.0e-9) {
                rot = atan2(dy, dx) * (180.0 / k_pi);
                if (align_h == 3 && natural > 1.0e-9) {
                    height *= span / natural;
                    width = span;
                } else if (align_h == 5) {
                    width = span;
                }
            }
        } else {
            width = natural * width_factor;
        }
        if (align_h == 4) {
            align_h = 1;
            align_v = 2;
        }
        double hx = 0.0;
        double hy = 0.0;
        if (!fitted) {
            if (align_h == 1) {
                hx = 0.5 * width;
            } else if (align_h == 2) {
                hx = width;
            }
            if (align_v == 1) {
                hy = -0.2 * height;
            } else if (align_v == 2) {
                hy = 0.5 * height;
            } else if (align_v == 3) {
                hy = height;
            }
        }
        int use_second = !fitted && (entity->align_h != 0 || entity->align_v != 0);
        att_x = use_second ? entity->x2 : entity->x;
        att_y = use_second ? entity->y2 : entity->y;
        if (!isfinite(rot) || !isfinite(height) || !isfinite(width)) {
            return 0;
        }
        double radians = rot * (k_pi / 180.0);
        double c = cos(radians);
        double s = sin(radians);
        ox = att_x - (c * hx - s * hy);
        oy = att_y - (s * hx + c * hy);
        double shear = tan(oblique * (k_pi / 180.0));
        if (!isfinite(shear)) {
            shear = 0.0;
        }
        lean = shear * height;
        text_cover(&min_x, &min_y, &max_x, &max_y, &any, 0.0, 0.0, width, height, lean);
        box->c = c;
        box->s = s;
    }
    if (!any || !isfinite(rot) || !isfinite(att_x) || !isfinite(att_y) || !isfinite(ox) || !isfinite(oy)) {
        return 0;
    }
    if (mtext) {
        if (!isfinite(rot)) {
            return 0;
        }
        double radians = rot * (k_pi / 180.0);
        box->c = cos(radians);
        box->s = sin(radians);
    }
    if (!isfinite(box->c) || !isfinite(box->s)) {
        return 0;
    }
    box->ox = ox;
    box->oy = oy;
    box->min_x = min_x;
    box->min_y = min_y;
    box->max_x = max_x;
    box->max_y = max_y;
    box->att_x = att_x;
    box->att_y = att_y;
    return 1;
}

static int text_corner_world(const UcadEntity *entity, const TextBox *box, double lx, double ly, double *wx,
                             double *wy)
{
    double px = box->ox + box->c * lx - box->s * ly;
    double py = box->oy + box->s * lx + box->c * ly;
    world_xy(entity, px, py, entity->z, wx, wy);
    return isfinite(*wx) && isfinite(*wy);
}

static int text_hits_point(const UcadDrawing *drawing, const UcadEntity *entity, double wx, double wy, double pad)
{
    TextBox box;
    if (!text_box(drawing, entity, &box)) {
        return 0;
    }
    if (!isfinite(pad) || pad < 0.0) {
        pad = 0.0;
    }
    double px = 0.0;
    double py = 0.0;
    if (!world_on_plane(entity, wx, wy, entity->z, &px, &py)) {
        return 0;
    }
    double dx = px - box.ox;
    double dy = py - box.oy;
    double lx = box.c * dx + box.s * dy;
    double ly = -box.s * dx + box.c * dy;
    return lx >= box.min_x - pad && lx <= box.max_x + pad && ly >= box.min_y - pad && ly <= box.max_y + pad;
}

static int text_in_box(const UcadDrawing *drawing, const UcadEntity *entity, double min_x, double min_y, double max_x,
                       double max_y, int crossing)
{
    TextBox box;
    if (!text_box(drawing, entity, &box)) {
        return 0;
    }
    double lx[4] = {box.min_x, box.max_x, box.max_x, box.min_x};
    double ly[4] = {box.min_y, box.min_y, box.max_y, box.max_y};
    double wx[4];
    double wy[4];
    int inside = 1;
    int touched = 0;
    for (int i = 0; i < 4; i++) {
        if (!text_corner_world(entity, &box, lx[i], ly[i], &wx[i], &wy[i])) {
            return 0;
        }
        if (point_in_box(wx[i], wy[i], min_x, min_y, max_x, max_y)) {
            touched = 1;
        } else {
            inside = 0;
        }
    }
    if (!crossing) {
        return inside;
    }
    if (touched) {
        return 1;
    }
    for (int i = 0; i < 4; i++) {
        int next = (i + 1) % 4;
        if (segment_hits_box(wx[i], wy[i], wx[next], wy[next], min_x, min_y, max_x, max_y)) {
            return 1;
        }
    }
    double cx = (min_x + max_x) * 0.5;
    double cy = (min_y + max_y) * 0.5;
    double px = 0.0;
    double py = 0.0;
    if (!world_on_plane(entity, cx, cy, entity->z, &px, &py)) {
        return 0;
    }
    double dx = px - box.ox;
    double dy = py - box.oy;
    double local_x = box.c * dx + box.s * dy;
    double local_y = -box.s * dx + box.c * dy;
    return local_x >= box.min_x && local_x <= box.max_x && local_y >= box.min_y && local_y <= box.max_y;
}

int ucad_text_anchor(const UcadDrawing *drawing, const UcadEntity *entity, double *x, double *y)
{
    TextBox box;
    if (!drawing || !x || !y || !text_box(drawing, entity, &box)) {
        return 0;
    }
    world_xy(entity, box.att_x, box.att_y, entity->z, x, y);
    return isfinite(*x) && isfinite(*y);
}

static void emit_screen_line(Walk *walk, float x0, float y0, float x1, float y1, UcadColor color)
{
    if (!walk->frame) {
        return;
    }
    if (!ucad_clip_line(&x0, &y0, &x1, &y1, walk->viewport.x, walk->viewport.y,
                        walk->viewport.x + walk->viewport.w, walk->viewport.y + walk->viewport.h)) {
        return;
    }
    UcadLine line;
    line.x0 = x0;
    line.y0 = y0;
    line.x1 = x1;
    line.y1 = y1;
    line.color = color;
    ucad_frame_line(walk->frame, line);
}

static void point_style(const UcadDrawing *drawing, int *shape, int *frame)
{
    int mode = drawing ? drawing->pdmode : 0;
    if (mode < 0) {
        mode = 0;
    }
    int kind = mode % 32;
    if (kind > 4) {
        kind = 0;
    }
    *shape = kind;
    *frame = mode - kind;
    if (*frame != 32 && *frame != 64 && *frame != 96) {
        *frame = 0;
    }
}

static void emit_point(Walk *walk, double wx, double wy, UcadColor color)
{
    note(walk, wx, wy);
    int shape = 0;
    int frame = 0;
    point_style(walk->drawing, &shape, &frame);
    double pd = walk->drawing ? walk->drawing->pdsize : 0.0;
    int sized = shape == 2 || shape == 3 || shape == 4 || frame != 0;
    if (walk->collect && pd > 0.0 && sized) {
        double half = pd * 0.5;
        note(walk, wx - half, wy - half);
        note(walk, wx + half, wy + half);
    }
    if (!walk->frame || !walk->view || !sized) {
        if (walk->frame && walk->view && shape == 0) {
            double sx = 0.0;
            double sy = 0.0;
            ucad_view_world_to_screen(walk->view, walk->viewport, wx, wy, &sx, &sy);
            UcadRect dot;
            dot.x = floorf((float)sx);
            dot.y = floorf((float)sy);
            dot.w = 2.0f;
            dot.h = 2.0f;
            dot.color = color;
            ucad_frame_rect(walk->frame, dot);
        }
        return;
    }
    int world_size = pd > 0.0;
    double half_world = pd > 0.0 ? pd * 0.5 : 0.0;
    double half_px = 2.0;
    if (pd > 0.0) {
        half_px = half_world * walk->view->pixels_per_unit;
    } else if (pd < 0.0) {
        double vmin = walk->viewport.w < walk->viewport.h ? walk->viewport.w : walk->viewport.h;
        half_px = fabs(pd) / 100.0 * vmin * 0.5;
    } else {
        half_px = 0.05 * walk->viewport.h * 0.5;
    }
    if (!(half_px > 0.25)) {
        half_px = 0.25;
    }
    double sx = 0.0;
    double sy = 0.0;
    ucad_view_world_to_screen(walk->view, walk->viewport, wx, wy, &sx, &sy);
    float cx = floorf((float)sx) + 0.5f;
    float cy = floorf((float)sy) + 0.5f;
    float arm = (float)half_px;
    if (shape == 2 || shape == 4) {
        if (world_size) {
            screen_segment(walk, wx, wy - half_world, wx, wy + half_world, color);
        } else {
            emit_screen_line(walk, cx, cy - arm, cx, cy + arm, color);
        }
    }
    if (shape == 2) {
        if (world_size) {
            screen_segment(walk, wx - half_world, wy, wx + half_world, wy, color);
        } else {
            emit_screen_line(walk, cx - arm, cy, cx + arm, cy, color);
        }
    }
    if (shape == 3) {
        if (world_size) {
            screen_segment(walk, wx - half_world, wy - half_world, wx + half_world, wy + half_world, color);
            screen_segment(walk, wx - half_world, wy + half_world, wx + half_world, wy - half_world, color);
        } else {
            emit_screen_line(walk, cx - arm, cy - arm, cx + arm, cy + arm, color);
            emit_screen_line(walk, cx - arm, cy + arm, cx + arm, cy - arm, color);
        }
    }
    if (frame == 64 || frame == 96) {
        if (world_size) {
            screen_segment(walk, wx - half_world, wy - half_world, wx + half_world, wy - half_world, color);
            screen_segment(walk, wx + half_world, wy - half_world, wx + half_world, wy + half_world, color);
            screen_segment(walk, wx + half_world, wy + half_world, wx - half_world, wy + half_world, color);
            screen_segment(walk, wx - half_world, wy + half_world, wx - half_world, wy - half_world, color);
        } else {
            emit_screen_line(walk, cx - arm, cy - arm, cx + arm, cy - arm, color);
            emit_screen_line(walk, cx + arm, cy - arm, cx + arm, cy + arm, color);
            emit_screen_line(walk, cx + arm, cy + arm, cx - arm, cy + arm, color);
            emit_screen_line(walk, cx - arm, cy + arm, cx - arm, cy - arm, color);
        }
    }
    if (frame == 32 || frame == 96) {
        int steps = 16;
        for (int i = 0; i < steps; i++) {
            double a0 = (k_pi * 2.0) * ((double)i / (double)steps);
            double a1 = (k_pi * 2.0) * ((double)(i + 1) / (double)steps);
            if (world_size) {
                screen_segment(walk, wx + half_world * cos(a0), wy + half_world * sin(a0),
                               wx + half_world * cos(a1), wy + half_world * sin(a1), color);
            } else {
                emit_screen_line(walk, cx + arm * (float)cos(a0), cy - arm * (float)sin(a0),
                                 cx + arm * (float)cos(a1), cy - arm * (float)sin(a1), color);
            }
        }
    }
}

/* xy holds x,y pairs. cap is the maximum number of points. Degree <= 1 copies
 * the vertices. Otherwise the curve is a clamped NURBS sampled on the same
 * pixel budget as an arc. view == NULL (bounds and snap) uses 48 steps. */
static int spline_points(const Walk *walk, const UcadDrawing *drawing, const UcadEntity *entity, double *xy,
                         int cap)
{
    if (!walk || !drawing || !entity || !xy || cap < 2 || !poly_span_ok(drawing, entity) || entity->nvert < 2) {
        return 0;
    }
    const UcadVertex *ctrl = &drawing->verts[entity->vert0];
    int n = entity->nvert;
    int degree = entity->extra0;
    if (degree < 1) {
        degree = 1;
    }
    if (degree > n - 1) {
        degree = n - 1;
    }
    if (degree <= 1) {
        int count = n < cap ? n : cap;
        for (int i = 0; i < count; i++) {
            xy[i * 2] = ctrl[i].x;
            xy[i * 2 + 1] = ctrl[i].y;
        }
        return count;
    }
    if (degree > 16) {
        degree = 16;
    }
    int nk = n + degree + 1;
    double stack_knots[128];
    double *knots = NULL;
    int owned = 0;
    int stored = entity->text0 >= 0 && entity->extra1 == n + entity->extra0 + 1 && drawing->scalars &&
                 entity->extra0 >= 1 && entity->extra0 <= 16 &&
                 entity->text0 + entity->extra1 <= drawing->scalar_count;
    if (stored) {
        knots = drawing->scalars + entity->text0;
        nk = entity->extra1;
        degree = entity->extra0;
    } else {
        if (nk <= 128) {
            knots = stack_knots;
        } else {
            knots = malloc((size_t)nk * sizeof(double));
            if (!knots) {
                int count = n < cap ? n : cap;
                for (int i = 0; i < count; i++) {
                    xy[i * 2] = ctrl[i].x;
                    xy[i * 2 + 1] = ctrl[i].y;
                }
                return count;
            }
            owned = 1;
        }
        for (int i = 0; i < nk; i++) {
            if (i <= degree) {
                knots[i] = 0.0;
            } else if (i >= n) {
                knots[i] = (double)(n - degree);
            } else {
                knots[i] = (double)(i - degree);
            }
        }
    }
    double length = 0.0;
    for (int i = 1; i < n; i++) {
        length += hypot(ctrl[i].x - ctrl[i - 1].x, ctrl[i].y - ctrl[i - 1].y);
    }
    int steps = steps_for(walk, length, 1.0);
    if (steps + 1 > cap) {
        steps = cap - 1;
    }
    double u0 = knots[degree];
    double u1 = knots[n];
    if (u1 < u0) {
        double swap = u0;
        u0 = u1;
        u1 = swap;
    }
    for (int i = 0; i <= steps; i++) {
        double u = i == 0 ? u0 : i == steps ? u1 : u0 + (u1 - u0) * ((double)i / (double)steps);
        double x = ctrl[0].x;
        double y = ctrl[0].y;
        if (degree > 1) {
            de_boor(knots, nk, ctrl, n, degree, u, &x, &y);
        }
        xy[i * 2] = x;
        xy[i * 2 + 1] = y;
    }
    xy[0] = ctrl[0].x;
    xy[1] = ctrl[0].y;
    xy[steps * 2] = ctrl[n - 1].x;
    xy[steps * 2 + 1] = ctrl[n - 1].y;
    if (owned) {
        free(knots);
    }
    return steps + 1;
}

static void emit_spline(Walk *walk, const UcadEntity *entity, UcadColor color)
{
    double xy[514];
    int count = spline_points(walk, walk->drawing, entity, xy, 257);
    if (count < 1) {
        return;
    }
    if (count == 1) {
        stroke(walk, xy[0], xy[1], xy[0], xy[1], color);
        return;
    }
    for (int i = 1; i < count; i++) {
        stroke(walk, xy[(i - 1) * 2], xy[(i - 1) * 2 + 1], xy[i * 2], xy[i * 2 + 1], color);
    }
    if ((entity->flags & 1) != 0) {
        double x0 = xy[0];
        double y0 = xy[1];
        double x1 = xy[(count - 1) * 2];
        double y1 = xy[(count - 1) * 2 + 1];
        if (hypot(x1 - x0, y1 - y0) > 1.0e-9) {
            stroke(walk, x1, y1, x0, y0, color);
        }
    }
}

/* Screen-space Liang-Barsky. t is world distance along a unit direction. */
static int clip_infinite(double x, double y, double dx, double dy, double t0, double t1, double xmin, double ymin,
                         double xmax, double ymax, double *ox0, double *oy0, double *ox1, double *oy1)
{
    double p[4] = {-dx, dx, -dy, dy};
    double q[4] = {x - xmin, xmax - x, y - ymin, ymax - y};
    for (int i = 0; i < 4; i++) {
        if (fabs(p[i]) < 1.0e-12) {
            if (q[i] < 0.0) {
                return 0;
            }
        } else {
            double r = q[i] / p[i];
            if (p[i] < 0.0) {
                if (r > t1) {
                    return 0;
                }
                if (r > t0) {
                    t0 = r;
                }
            } else {
                if (r < t0) {
                    return 0;
                }
                if (r < t1) {
                    t1 = r;
                }
            }
        }
    }
    if (t0 > t1) {
        return 0;
    }
    *ox0 = x + t0 * dx;
    *oy0 = y + t0 * dy;
    *ox1 = x + t1 * dx;
    *oy1 = y + t1 * dy;
    return 1;
}

static void emit_infinite(Walk *walk, const UcadEntity *entity, int ray, UcadColor color)
{
    double lx = 0.0;
    double ly = 0.0;
    double gx = 0.0;
    double gy = 0.0;
    map_ocs(entity, entity->x, entity->y, entity->z, &lx, &ly);
    map_ocs(entity, entity->x + entity->x2, entity->y + entity->y2, entity->z, &gx, &gy);
    double wx = 0.0;
    double wy = 0.0;
    double vx = 0.0;
    double vy = 0.0;
    xform_apply(walk->xf, lx, ly, &wx, &wy);
    xform_apply(walk->xf, gx, gy, &vx, &vy);
    note(walk, wx, wy);
    double dirx = vx - wx;
    double diry = vy - wy;
    double len = hypot(dirx, diry);
    if (len < 1.0e-12 || !walk->frame || !walk->view || !(walk->view->pixels_per_unit > 0.0)) {
        return;
    }
    dirx /= len;
    diry /= len;
    double sx = 0.0;
    double sy = 0.0;
    ucad_view_world_to_screen(walk->view, walk->viewport, wx, wy, &sx, &sy);
    double ppu = walk->view->pixels_per_unit;
    double sdx = dirx * ppu;
    double sdy = -diry * ppu;
    double xmin = walk->viewport.x;
    double ymin = walk->viewport.y;
    double xmax = (double)walk->viewport.x + (double)walk->viewport.w;
    double ymax = (double)walk->viewport.y + (double)walk->viewport.h;
    double t0 = ray ? 0.0 : -1.0e9;
    double x0 = 0.0;
    double y0 = 0.0;
    double x1 = 0.0;
    double y1 = 0.0;
    if (!clip_infinite(sx, sy, sdx, sdy, t0, 1.0e9, xmin, ymin, xmax, ymax, &x0, &y0, &x1, &y1)) {
        return;
    }
    double wx0 = 0.0;
    double wy0 = 0.0;
    double wx1 = 0.0;
    double wy1 = 0.0;
    ucad_view_screen_to_world(walk->view, walk->viewport, x0, y0, &wx0, &wy0);
    ucad_view_screen_to_world(walk->view, walk->viewport, x1, y1, &wx1, &wy1);
    double along = (wx0 - wx) * dirx + (wy0 - wy) * diry;
    dash_skip(walk, along);
    styled_run(walk, wx0, wy0, wx1, wy1, color);
}

static void paint_world_tri(Walk *walk, double x0, double y0, double x1, double y1, double x2, double y2,
                            UcadColor color)
{
    note(walk, x0, y0);
    note(walk, x1, y1);
    note(walk, x2, y2);
    if (!walk->frame || !walk->view) {
        return;
    }
    double s0x = 0.0;
    double s0y = 0.0;
    double s1x = 0.0;
    double s1y = 0.0;
    double s2x = 0.0;
    double s2y = 0.0;
    ucad_view_world_to_screen(walk->view, walk->viewport, x0, y0, &s0x, &s0y);
    ucad_view_world_to_screen(walk->view, walk->viewport, x1, y1, &s1x, &s1y);
    ucad_view_world_to_screen(walk->view, walk->viewport, x2, y2, &s2x, &s2y);
    UcadTri tri;
    tri.x0 = (float)s0x;
    tri.y0 = (float)s0y;
    tri.x1 = (float)s1x;
    tri.y1 = (float)s1y;
    tri.x2 = (float)s2x;
    tri.y2 = (float)s2y;
    tri.color = color;
    if (walk->masking) {
        ucad_frame_mask(walk->frame, tri, walk->frame->line_count);
    } else {
        ucad_frame_tri(walk->frame, tri);
    }
}

static void paint_local_tri(Walk *walk, double x0, double y0, double x1, double y1, double x2, double y2,
                            UcadColor color)
{
    double ax = 0.0;
    double ay = 0.0;
    double bx = 0.0;
    double by = 0.0;
    double cx = 0.0;
    double cy = 0.0;
    xform_apply(walk->xf, x0, y0, &ax, &ay);
    xform_apply(walk->xf, x1, y1, &bx, &by);
    xform_apply(walk->xf, x2, y2, &cx, &cy);
    paint_world_tri(walk, ax, ay, bx, by, cx, cy, color);
}

static void emit_face(Walk *walk, const UcadEntity *entity, UcadColor color)
{
    const UcadDrawing *drawing = walk->drawing;
    if (!poly_span_ok(drawing, entity) || entity->nvert < 3) {
        return;
    }
    int n = entity->nvert > 4 ? 4 : entity->nvert;
    const UcadVertex *vert = &drawing->verts[entity->vert0];
    double wx[4];
    double wy[4];
    for (int i = 0; i < n; i++) {
        double lx = 0.0;
        double ly = 0.0;
        map_ocs(entity, vert[i].x, vert[i].y, vert[i].z, &lx, &ly);
        xform_apply(walk->xf, lx, ly, &wx[i], &wy[i]);
    }
    if (n == 3) {
        paint_world_tri(walk, wx[0], wy[0], wx[1], wy[1], wx[2], wy[2], color);
        return;
    }
    /* SOLID stores p1, p2, p4, p3. TRACE stores sequential corners. */
    if (entity->kind == UCAD_ENT_SOLID) {
        paint_world_tri(walk, wx[0], wy[0], wx[1], wy[1], wx[3], wy[3], color);
        paint_world_tri(walk, wx[0], wy[0], wx[3], wy[3], wx[2], wy[2], color);
    } else {
        paint_world_tri(walk, wx[0], wy[0], wx[1], wy[1], wx[2], wy[2], color);
        paint_world_tri(walk, wx[0], wy[0], wx[2], wy[2], wx[3], wy[3], color);
    }
}

typedef struct HatchLoop {
    double *x;
    double *y;
    int n;
    int cap;
    int closed;
} HatchLoop;

static int loop_push(HatchLoop *loop, double x, double y)
{
    if (loop->n > 0 && hypot(loop->x[loop->n - 1] - x, loop->y[loop->n - 1] - y) < 1.0e-9) {
        return 1;
    }
    if (loop->n + 1 > loop->cap) {
        int next = loop->cap > 0 ? loop->cap * 2 : 16;
        if (next > 8192) {
            next = 8192;
        }
        if (loop->n + 1 > next) {
            return 0;
        }
        double *nx = realloc(loop->x, (size_t)next * sizeof(double));
        if (!nx) {
            return 0;
        }
        loop->x = nx;
        double *ny = realloc(loop->y, (size_t)next * sizeof(double));
        if (!ny) {
            return 0;
        }
        loop->y = ny;
        loop->cap = next;
    }
    loop->x[loop->n] = x;
    loop->y[loop->n] = y;
    loop->n++;
    return 1;
}

static void loop_compact(HatchLoop *loop)
{
    if (!loop || loop->n < 2) {
        return;
    }
    int w = 1;
    for (int i = 1; i < loop->n; i++) {
        if (hypot(loop->x[i] - loop->x[w - 1], loop->y[i] - loop->y[w - 1]) > 1.0e-8) {
            loop->x[w] = loop->x[i];
            loop->y[w] = loop->y[i];
            w++;
        }
    }
    if (w > 1 && hypot(loop->x[0] - loop->x[w - 1], loop->y[0] - loop->y[w - 1]) <= 1.0e-8) {
        w--;
    }
    loop->n = w;
}

static int append_bulge(Walk *walk, HatchLoop *loop, double x0, double y0, double x1, double y1, double bulge,
                        int include_end)
{
    double cx = 0.0;
    double cy = 0.0;
    double radius = 0.0;
    double a0 = 0.0;
    double a1 = 0.0;
    if (!bulge_info(x0, y0, x1, y1, bulge, &cx, &cy, &radius, &a0, &a1)) {
        if (!loop_push(loop, x0, y0)) {
            return 0;
        }
        if (include_end && !loop_push(loop, x1, y1)) {
            return 0;
        }
        return 1;
    }
    int steps = steps_for(walk, radius, fabs(a0 - a1));
    for (int i = 0; i < steps; i++) {
        double u = (double)i / (double)steps;
        double t = a0 + (a1 - a0) * u;
        double px = i == 0 ? x0 : cx + radius * cos(t);
        double py = i == 0 ? y0 : cy + radius * sin(t);
        if (!loop_push(loop, px, py)) {
            return 0;
        }
    }
    if (include_end && !loop_push(loop, x1, y1)) {
        return 0;
    }
    return 1;
}

static double loop_area(const double *x, const double *y, int n)
{
    double area = 0.0;
    for (int i = 0; i < n; i++) {
        int j = (i + 1) % n;
        area += x[i] * y[j] - x[j] * y[i];
    }
    return area * 0.5;
}

static double orient2(double ax, double ay, double bx, double by, double cx, double cy)
{
    return (bx - ax) * (cy - ay) - (by - ay) * (cx - ax);
}

static int strictly_inside_tri(double px, double py, double ax, double ay, double bx, double by, double cx,
                               double cy)
{
    if (hypot(px - ax, py - ay) < 1.0e-8 || hypot(px - bx, py - by) < 1.0e-8 || hypot(px - cx, py - cy) < 1.0e-8) {
        return 0;
    }
    double o = orient2(ax, ay, bx, by, cx, cy);
    double o1 = orient2(ax, ay, bx, by, px, py);
    double o2 = orient2(bx, by, cx, cy, px, py);
    double o3 = orient2(cx, cy, ax, ay, px, py);
    if (o > 0.0) {
        return o1 > 1.0e-10 && o2 > 1.0e-10 && o3 > 1.0e-10;
    }
    if (o < 0.0) {
        return o1 < -1.0e-10 && o2 < -1.0e-10 && o3 < -1.0e-10;
    }
    return 0;
}

static int inside_loop(double x, double y, const double *px, const double *py, int n)
{
    int inside = 0;
    for (int i = 0; i < n; i++) {
        double x0 = px[i];
        double y0 = py[i];
        double x1 = px[(i + 1) % n];
        double y1 = py[(i + 1) % n];
        if ((y0 > y) == (y1 > y)) {
            continue;
        }
        double den = y1 - y0;
        if (fabs(den) < 1.0e-18) {
            continue;
        }
        double xhit = x0 + (y - y0) / den * (x1 - x0);
        if (xhit > x) {
            inside ^= 1;
        }
    }
    return inside;
}

static void loop_reverse(HatchLoop *loop)
{
    for (int i = 0; i < loop->n / 2; i++) {
        int j = loop->n - 1 - i;
        double tx = loop->x[i];
        double ty = loop->y[i];
        loop->x[i] = loop->x[j];
        loop->y[i] = loop->y[j];
        loop->x[j] = tx;
        loop->y[j] = ty;
    }
}

static int loop_copy(const HatchLoop *src, HatchLoop *dst)
{
    memset(dst, 0, sizeof *dst);
    dst->closed = src->closed;
    if (src->n <= 0) {
        return 1;
    }
    dst->x = malloc((size_t)src->n * sizeof(double));
    dst->y = malloc((size_t)src->n * sizeof(double));
    if (!dst->x || !dst->y) {
        free(dst->x);
        free(dst->y);
        dst->x = NULL;
        dst->y = NULL;
        return 0;
    }
    memcpy(dst->x, src->x, (size_t)src->n * sizeof(double));
    memcpy(dst->y, src->y, (size_t)src->n * sizeof(double));
    dst->n = src->n;
    dst->cap = src->n;
    return 1;
}

/* Splice the hole into the parent across the closest +X hit from the hole's
 * rightmost vertex. The bridge vertex is repeated so the result is one loop. */
static int bridge_hole(HatchLoop *parent, const HatchLoop *hole_src)
{
    if (!parent || !hole_src || parent->n < 3 || hole_src->n < 3) {
        return 0;
    }
    HatchLoop hole;
    if (!loop_copy(hole_src, &hole)) {
        return 0;
    }
    double area_p = loop_area(parent->x, parent->y, parent->n);
    double area_h = loop_area(hole.x, hole.y, hole.n);
    if (area_p * area_h > 0.0) {
        loop_reverse(&hole);
    }
    int hi = 0;
    for (int i = 1; i < hole.n; i++) {
        if (hole.x[i] > hole.x[hi] + 1.0e-12 ||
            (fabs(hole.x[i] - hole.x[hi]) <= 1.0e-12 && hole.y[i] > hole.y[hi])) {
            hi = i;
        }
    }
    double hx = hole.x[hi];
    double hy = hole.y[hi];
    double best = 1.0e300;
    int ei = -1;
    double hitx = 0.0;
    for (int i = 0; i < parent->n; i++) {
        double x0 = parent->x[i];
        double y0 = parent->y[i];
        int j = (i + 1) % parent->n;
        double x1 = parent->x[j];
        double y1 = parent->y[j];
        if ((y0 > hy) == (y1 > hy)) {
            continue;
        }
        double den = y1 - y0;
        if (fabs(den) < 1.0e-18) {
            continue;
        }
        double t = (hy - y0) / den;
        if (t < -1.0e-9 || t > 1.0 + 1.0e-9) {
            continue;
        }
        double x = x0 + t * (x1 - x0);
        if (x <= hx + 1.0e-9 || x >= best) {
            continue;
        }
        best = x;
        ei = i;
        hitx = x;
    }
    if (ei < 0) {
        free(hole.x);
        free(hole.y);
        return 0;
    }
    int a = ei;
    int b = (ei + 1) % parent->n;
    int pi = a;
    double da = hypot(parent->x[a] - hitx, parent->y[a] - hy);
    double db = hypot(parent->x[b] - hitx, parent->y[b] - hy);
    if (da <= 1.0e-8) {
        pi = a;
    } else if (db <= 1.0e-8) {
        pi = b;
    } else if (parent->x[b] > parent->x[a] + 1.0e-12) {
        pi = b;
    } else if (parent->x[a] > parent->x[b] + 1.0e-12) {
        pi = a;
    } else {
        pi = da <= db ? a : b;
    }
    int n = parent->n;
    int hn = hole.n;
    int total = n + hn + 2;
    double *nx = malloc((size_t)total * sizeof(double));
    double *ny = malloc((size_t)total * sizeof(double));
    if (!nx || !ny) {
        free(nx);
        free(ny);
        free(hole.x);
        free(hole.y);
        return 0;
    }
    int w = 0;
    for (int i = 0; i <= pi; i++) {
        nx[w] = parent->x[i];
        ny[w] = parent->y[i];
        w++;
    }
    for (int k = 0; k <= hn; k++) {
        int j = (hi + k) % hn;
        nx[w] = hole.x[j];
        ny[w] = hole.y[j];
        w++;
    }
    for (int i = pi; i < n; i++) {
        nx[w] = parent->x[i];
        ny[w] = parent->y[i];
        w++;
    }
    free(parent->x);
    free(parent->y);
    parent->x = nx;
    parent->y = ny;
    parent->n = w;
    parent->cap = total;
    free(hole.x);
    free(hole.y);
    loop_compact(parent);
    return parent->n >= 3;
}

static void ear_clip(Walk *walk, HatchLoop *loop, UcadColor color)
{
    if (!loop || loop->n < 3) {
        return;
    }
    loop_compact(loop);
    if (loop->n < 3) {
        return;
    }
    if (loop_area(loop->x, loop->y, loop->n) < 0.0) {
        loop_reverse(loop);
    }
    int m = loop->n;
    int *idx = malloc((size_t)m * sizeof(int));
    if (!idx) {
        return;
    }
    for (int i = 0; i < m; i++) {
        idx[i] = i;
    }
    int guard = m * m + 8;
    while (m > 3 && guard-- > 0) {
        int clipped = 0;
        for (int i = 0; i < m; i++) {
            int ip = idx[(i + m - 1) % m];
            int ic = idx[i];
            int inxt = idx[(i + 1) % m];
            double cr = orient2(loop->x[ip], loop->y[ip], loop->x[ic], loop->y[ic], loop->x[inxt], loop->y[inxt]);
            if (cr <= 1.0e-12) {
                continue;
            }
            int blocked = 0;
            for (int j = 0; j < m; j++) {
                int prev = (i + m - 1) % m;
                int next = (i + 1) % m;
                if (j == prev || j == i || j == next) {
                    continue;
                }
                int jp = idx[j];
                if (strictly_inside_tri(loop->x[jp], loop->y[jp], loop->x[ip], loop->y[ip], loop->x[ic], loop->y[ic],
                                        loop->x[inxt], loop->y[inxt])) {
                    blocked = 1;
                    break;
                }
            }
            if (blocked) {
                continue;
            }
            paint_local_tri(walk, loop->x[ip], loop->y[ip], loop->x[ic], loop->y[ic], loop->x[inxt], loop->y[inxt],
                            color);
            for (int k = i; k < m - 1; k++) {
                idx[k] = idx[k + 1];
            }
            m--;
            clipped = 1;
            break;
        }
        if (!clipped) {
            break;
        }
    }
    if (m == 3) {
        paint_local_tri(walk, loop->x[idx[0]], loop->y[idx[0]], loop->x[idx[1]], loop->y[idx[1]], loop->x[idx[2]],
                        loop->y[idx[2]], color);
    }
    free(idx);
}

static void fill_loops(Walk *walk, HatchLoop *loops, int nloops, UcadColor color)
{
    if (nloops <= 0) {
        return;
    }
    int *parent = malloc((size_t)nloops * sizeof(int));
    int *hole = malloc((size_t)nloops * sizeof(int));
    int *order = malloc((size_t)nloops * sizeof(int));
    double *area = malloc((size_t)nloops * sizeof(double));
    HatchLoop *work = calloc((size_t)nloops, sizeof(HatchLoop));
    if (!parent || !hole || !order || !area || !work) {
        free(parent);
        free(hole);
        free(order);
        free(area);
        free(work);
        return;
    }
    for (int i = 0; i < nloops; i++) {
        parent[i] = -1;
        hole[i] = 0;
        area[i] = loops[i].closed ? fabs(loop_area(loops[i].x, loops[i].y, loops[i].n)) : 0.0;
        order[i] = i;
        if (!loops[i].closed || loops[i].n < 3 || !loop_copy(&loops[i], &work[i])) {
            work[i].n = 0;
        }
    }
    for (int i = 0; i < nloops; i++) {
        if (work[i].n < 3) {
            continue;
        }
        double px = loops[i].x[0];
        double py = loops[i].y[0];
        double best = 1.0e300;
        int found = -1;
        for (int j = 0; j < nloops; j++) {
            if (i == j || work[j].n < 3 || area[j] <= area[i] + 1.0e-8) {
                continue;
            }
            if (!inside_loop(px, py, loops[j].x, loops[j].y, loops[j].n)) {
                continue;
            }
            if (area[j] < best) {
                best = area[j];
                found = j;
            }
        }
        if (found >= 0) {
            hole[i] = 1;
            parent[i] = found;
        }
    }
    for (int a = 0; a < nloops; a++) {
        for (int b = a + 1; b < nloops; b++) {
            if (area[order[b]] < area[order[a]]) {
                int swap = order[a];
                order[a] = order[b];
                order[b] = swap;
            }
        }
    }
    int *owner = malloc((size_t)nloops * sizeof(int));
    if (!owner) {
        for (int i = 0; i < nloops; i++) {
            free(work[i].x);
            free(work[i].y);
        }
        free(parent);
        free(hole);
        free(order);
        free(area);
        free(work);
        return;
    }
    for (int i = 0; i < nloops; i++) {
        owner[i] = i;
    }
    for (int s = 0; s < nloops; s++) {
        int i = order[s];
        if (!hole[i] || parent[i] < 0) {
            continue;
        }
        int dest = parent[i];
        int guard = nloops;
        while (owner[dest] != dest && guard-- > 0) {
            dest = owner[dest];
        }
        if (dest == i || work[dest].n < 3 || work[i].n < 3) {
            continue;
        }
        if (bridge_hole(&work[dest], &work[i])) {
            owner[i] = dest;
            free(work[i].x);
            free(work[i].y);
            work[i].x = NULL;
            work[i].y = NULL;
            work[i].n = 0;
        }
    }
    for (int i = 0; i < nloops; i++) {
        if (hole[i] || work[i].n < 3) {
            continue;
        }
        ear_clip(walk, &work[i], color);
    }
    for (int i = 0; i < nloops; i++) {
        free(work[i].x);
        free(work[i].y);
    }
    free(work);
    free(owner);
    free(parent);
    free(hole);
    free(order);
    free(area);
}

static int cmp_double(const void *a, const void *b)
{
    double da = *(const double *)a;
    double db = *(const double *)b;
    if (da < db) {
        return -1;
    }
    if (da > db) {
        return 1;
    }
    return 0;
}

static void dash_span(Walk *walk, double ox, double oy, double dx, double dy, double t0, double t1,
                      const double *dashes, int ndash, UcadColor color)
{
    if (t1 < t0) {
        double swap = t0;
        t0 = t1;
        t1 = swap;
    }
    if (t1 - t0 < 1.0e-12) {
        return;
    }
    if (!dashes || ndash <= 0) {
        stroke(walk, ox + dx * t0, oy + dy * t0, ox + dx * t1, oy + dy * t1, color);
        return;
    }
    double period = 0.0;
    int any = 0;
    for (int i = 0; i < ndash; i++) {
        period += fabs(dashes[i]);
        if (fabs(dashes[i]) > 1.0e-15) {
            any = 1;
        }
    }
    if (!any || period < 1.0e-12) {
        stroke(walk, ox + dx * t0, oy + dy * t0, ox + dx * t1, oy + dy * t1, color);
        return;
    }
    double phase = fmod(t0, period);
    if (phase < 0.0) {
        phase += period;
    }
    int di = 0;
    double acc = 0.0;
    for (; di < ndash; di++) {
        double len = fabs(dashes[di]);
        if (phase < acc + len || di == ndash - 1) {
            break;
        }
        acc += len;
    }
    double into = phase - acc;
    if (into < 0.0) {
        into = 0.0;
    }
    double t = t0;
    int guard = 0;
    while (t < t1 - 1.0e-9 && guard++ < 100000) {
        double len = fabs(dashes[di]);
        if (len <= 1.0e-15) {
            stroke(walk, ox + dx * t, oy + dy * t, ox + dx * t, oy + dy * t, color);
            di = (di + 1) % ndash;
            into = 0.0;
            continue;
        }
        double remain = len - into;
        if (remain < 1.0e-12) {
            di = (di + 1) % ndash;
            into = 0.0;
            continue;
        }
        double next = t + remain;
        if (next > t1) {
            next = t1;
        }
        if (dashes[di] > 0.0) {
            stroke(walk, ox + dx * t, oy + dy * t, ox + dx * next, oy + dy * next, color);
        }
        double traveled = next - t;
        t = next;
        if (t >= t1 - 1.0e-9) {
            break;
        }
        if (into + traveled >= len - 1.0e-9) {
            di = (di + 1) % ndash;
            into = 0.0;
        } else {
            into += traveled;
        }
    }
}

static void clip_family(Walk *walk, const HatchLoop *loops, int nloops, double ox, double oy, double dirx,
                        double diry, double nx, double ny, const double *dashes, int ndash, UcadColor color)
{
    enum { HIT_CAP = 512 };
    double hits[HIT_CAP];
    int nhit = 0;
    for (int L = 0; L < nloops; L++) {
        if (!loops[L].closed || loops[L].n < 3) {
            continue;
        }
        int n = loops[L].n;
        for (int i = 0; i < n; i++) {
            double ax = loops[L].x[i];
            double ay = loops[L].y[i];
            double bx = loops[L].x[(i + 1) % n];
            double by = loops[L].y[(i + 1) % n];
            double sa = (ax - ox) * nx + (ay - oy) * ny;
            double sb = (bx - ox) * nx + (by - oy) * ny;
            if ((sa > 0.0) == (sb > 0.0)) {
                continue;
            }
            double den = sa - sb;
            if (fabs(den) < 1.0e-18) {
                continue;
            }
            double te = sa / den;
            if (te < -1.0e-8 || te > 1.0 + 1.0e-8) {
                continue;
            }
            double px = ax + te * (bx - ax);
            double py = ay + te * (by - ay);
            if (nhit < HIT_CAP) {
                hits[nhit++] = (px - ox) * dirx + (py - oy) * diry;
            }
        }
    }
    if (nhit < 2) {
        return;
    }
    qsort(hits, (size_t)nhit, sizeof(double), cmp_double);
    int w = 1;
    for (int i = 1; i < nhit; i++) {
        if (hits[i] - hits[w - 1] > 1.0e-7) {
            hits[w++] = hits[i];
        }
    }
    nhit = w;
    if (nhit % 2 != 0) {
        nhit--;
    }
    for (int i = 0; i + 1 < nhit; i += 2) {
        dash_span(walk, ox, oy, dirx, diry, hits[i], hits[i + 1], dashes, ndash, color);
    }
}

static void pattern_loops(Walk *walk, const UcadDrawing *drawing, const UcadEntity *entity, const HatchLoop *loops,
                          int nloops, UcadColor color)
{
    if (!drawing || entity->extra1 <= 0 || entity->extra0 < 0 || !drawing->patterns) {
        return;
    }
    if (entity->extra0 > drawing->pattern_count || entity->extra1 > drawing->pattern_count - entity->extra0) {
        return;
    }
    double minx = 0.0;
    double miny = 0.0;
    double maxx = 0.0;
    double maxy = 0.0;
    int have = 0;
    for (int L = 0; L < nloops; L++) {
        for (int i = 0; i < loops[L].n; i++) {
            double x = loops[L].x[i];
            double y = loops[L].y[i];
            if (!have) {
                minx = maxx = x;
                miny = maxy = y;
                have = 1;
            }
            if (x < minx) {
                minx = x;
            }
            if (y < miny) {
                miny = y;
            }
            if (x > maxx) {
                maxx = x;
            }
            if (y > maxy) {
                maxy = y;
            }
        }
    }
    if (!have) {
        return;
    }
    for (int p = 0; p < entity->extra1; p++) {
        const UcadPattern *pat = &drawing->patterns[entity->extra0 + p];
        double dirx = cos(pat->angle);
        double diry = sin(pat->angle);
        double nx = -diry;
        double ny = dirx;
        double spacing = pat->ox * nx + pat->oy * ny;
        const double *dashes = NULL;
        int ndash = 0;
        if (pat->ndash > 0 && drawing->scalars && pat->dash0 >= 0 &&
            pat->dash0 + pat->ndash <= drawing->scalar_count) {
            dashes = drawing->scalars + pat->dash0;
            ndash = pat->ndash;
        }
        if (fabs(spacing) < 1.0e-9) {
            clip_family(walk, loops, nloops, pat->bx, pat->by, dirx, diry, nx, ny, dashes, ndash, color);
            continue;
        }
        double base_n = pat->bx * nx + pat->by * ny;
        double corners[4] = {minx * nx + miny * ny, maxx * nx + miny * ny, maxx * nx + maxy * ny,
                             minx * nx + maxy * ny};
        double n0 = corners[0];
        double n1 = corners[0];
        for (int i = 1; i < 4; i++) {
            if (corners[i] < n0) {
                n0 = corners[i];
            }
            if (corners[i] > n1) {
                n1 = corners[i];
            }
        }
        double s0 = (n0 - base_n) / spacing;
        double s1 = (n1 - base_n) / spacing;
        if (s1 < s0) {
            double swap = s0;
            s0 = s1;
            s1 = swap;
        }
        int i0 = (int)floor(s0) - 1;
        int i1 = (int)ceil(s1) + 1;
        if (i1 - i0 > 4096) {
            int mid = (i0 + i1) / 2;
            i0 = mid - 2048;
            i1 = mid + 2048;
        }
        for (int i = i0; i <= i1; i++) {
            double ox = pat->bx + (double)i * pat->ox;
            double oy = pat->by + (double)i * pat->oy;
            clip_family(walk, loops, nloops, ox, oy, dirx, diry, nx, ny, dashes, ndash, color);
        }
    }
}

static void emit_hatch(Walk *walk, const UcadEntity *entity, UcadColor color)
{
    const UcadDrawing *drawing = walk->drawing;
    if (!poly_span_ok(drawing, entity) || entity->nvert < 3) {
        return;
    }
    const UcadVertex *verts = &drawing->verts[entity->vert0];
    int nvert = entity->nvert;
    HatchLoop *loops = NULL;
    int nloops = 0;
    int loop_cap = 0;
    int cursor = 0;
    while (cursor < nvert && nloops < 256) {
        int start = cursor;
        int end = cursor + 1;
        while (end < nvert && (verts[end].flags & UCAD_VERT_LOOP) == 0) {
            end++;
        }
        cursor = end;
        if (nloops >= loop_cap) {
            int next = loop_cap > 0 ? loop_cap * 2 : 4;
            HatchLoop *grown = realloc(loops, (size_t)next * sizeof(HatchLoop));
            if (!grown) {
                break;
            }
            loops = grown;
            loop_cap = next;
        }
        HatchLoop *loop = &loops[nloops];
        memset(loop, 0, sizeof *loop);
        int count = end - start;
        int closed = (verts[start].flags & UCAD_VERT_CLOSED) != 0;
        int segs = closed ? count : count - 1;
        if (segs < 1 && count > 0) {
            loop_push(loop, verts[start].x, verts[start].y);
        }
        for (int s = 0; s < segs; s++) {
            const UcadVertex *a = &verts[start + s];
            const UcadVertex *b = &verts[start + ((s + 1) % count)];
            int include_end = !closed && s == segs - 1;
            if (!append_bulge(walk, loop, a->x, a->y, b->x, b->y, a->bulge, include_end)) {
                break;
            }
        }
        loop_compact(loop);
        loop->closed = closed;
        if (loop->n >= 2) {
            nloops++;
        } else {
            free(loop->x);
            free(loop->y);
        }
    }
    for (int i = 0; i < nloops; i++) {
        for (int p = 0; p < loops[i].n; p++) {
            double wx = 0.0;
            double wy = 0.0;
            xform_apply(walk->xf, loops[i].x[p], loops[i].y[p], &wx, &wy);
            note(walk, wx, wy);
        }
    }
    if ((entity->flags & UCAD_HATCH_SOLID) != 0) {
        fill_loops(walk, loops, nloops, color);
    }
    pattern_loops(walk, drawing, entity, loops, nloops, color);
    for (int i = 0; i < nloops; i++) {
        free(loops[i].x);
        free(loops[i].y);
    }
    free(loops);
}

static void snap_geometry(Walk *walk, const UcadEntity *entity);
static void snap_consider(struct SnapIn *in, double x, double y, int mode);
static void snap_local_segment(struct SnapIn *in, Xform xf, double x0, double y0, double x1, double y1);
static void snap_mark_dir(struct SnapIn *in, int on);

static const UcadMlineStyle *find_mstyle(const UcadDrawing *drawing, const char *name)
{
    if (!drawing || !name || !name[0] || !drawing->mstyles) {
        return NULL;
    }
    for (int i = 0; i < drawing->mstyle_count; i++) {
        if (same_text(drawing->mstyles[i].name, name)) {
            return &drawing->mstyles[i];
        }
    }
    return NULL;
}

static int mline_elements(const UcadDrawing *drawing, const UcadEntity *entity, const UcadMlineElem **elems,
                          int *nelem, int *style_flags, UcadMlineElem *fallback)
{
    const UcadMlineStyle *style = find_mstyle(drawing, entity_string(drawing, entity->text0));
    if (style && style->nelem > 0 && style->elem0 >= 0 && style->elem0 + style->nelem <= drawing->melem_count) {
        *elems = drawing->melems + style->elem0;
        *nelem = style->nelem;
        *style_flags = style->flags;
        return 1;
    }
    memset(fallback, 0, sizeof(UcadMlineElem) * 2);
    fallback[0].offset = 0.5;
    fallback[1].offset = -0.5;
    fallback[0].color = 256;
    fallback[1].color = 256;
    *elems = fallback;
    *nelem = 2;
    *style_flags = 0;
    return 1;
}

static int unit_delta(double ax, double ay, double bx, double by, double *dx, double *dy)
{
    double vx = bx - ax;
    double vy = by - ay;
    double len = hypot(vx, vy);
    if (len < 1.0e-12) {
        return 0;
    }
    *dx = vx / len;
    *dy = vy / len;
    return 1;
}

/* Offset polylines in the path plane. xy holds nelem * nvert pairs. */
static int mline_offsets(const UcadDrawing *drawing, const UcadEntity *entity, const UcadMlineElem *elems, int nelem,
                         double **out_xy)
{
    if (!drawing || !entity || !elems || nelem < 1 || !poly_span_ok(drawing, entity) || entity->nvert < 2 ||
        !out_xy) {
        return 0;
    }
    int n = entity->nvert;
    int closed = (entity->flags & 2) != 0;
    double scale = entity->u0 == 0.0 ? 1.0 : entity->u0;
    double lo = elems[0].offset;
    double hi = lo;
    for (int i = 1; i < nelem; i++) {
        if (elems[i].offset < lo) {
            lo = elems[i].offset;
        }
        if (elems[i].offset > hi) {
            hi = elems[i].offset;
        }
    }
    double shift = 0.0;
    if (entity->extra1 == 0) {
        shift = -hi;
    } else if (entity->extra1 == 2) {
        shift = -lo;
    }
    const UcadVertex *verts = drawing->verts + entity->vert0;
    double *xy = calloc((size_t)nelem * (size_t)n * 2, sizeof(double));
    if (!xy) {
        return 0;
    }
    for (int v = 0; v < n; v++) {
        int prev = closed ? (v + n - 1) % n : v - 1;
        int next = closed ? (v + 1) % n : v + 1;
        int have_in = prev >= 0 && prev < n;
        int have_out = next >= 0 && next < n;
        double inx = 1.0;
        double iny = 0.0;
        double outx = 1.0;
        double outy = 0.0;
        if (have_in && !unit_delta(verts[prev].x, verts[prev].y, verts[v].x, verts[v].y, &inx, &iny)) {
            have_in = 0;
        }
        if (have_out && !unit_delta(verts[v].x, verts[v].y, verts[next].x, verts[next].y, &outx, &outy)) {
            have_out = 0;
        }
        double innx = -iny;
        double inny = inx;
        double outnx = -outy;
        double outny = outx;
        for (int e = 0; e < nelem; e++) {
            double off = (elems[e].offset + shift) * scale;
            double px = verts[v].x;
            double py = verts[v].y;
            if (have_in && have_out) {
                double ax = px + innx * off;
                double ay = py + inny * off;
                double bx = px + outnx * off;
                double by = py + outny * off;
                double den = inx * outy - iny * outx;
                if (fabs(den) > 1.0e-9) {
                    double t = ((bx - ax) * outy - (by - ay) * outx) / den;
                    double mx = ax + inx * t;
                    double my = ay + iny * t;
                    double limit = 4.0 * fabs(off);
                    if (limit < 1.0) {
                        limit = 1.0;
                    }
                    if (hypot(mx - px, my - py) <= limit) {
                        px = mx;
                        py = my;
                    } else {
                        px = ax;
                        py = ay;
                    }
                } else {
                    px = ax;
                    py = ay;
                }
            } else if (have_out) {
                px += outnx * off;
                py += outny * off;
            } else if (have_in) {
                px += innx * off;
                py += inny * off;
            }
            xy[(e * n + v) * 2] = px;
            xy[(e * n + v) * 2 + 1] = py;
        }
    }
    *out_xy = xy;
    return 1;
}

static void use_elem_ltype(Walk *walk, const UcadMlineElem *elem)
{
    walk->dash_i = 0;
    walk->dash_into = 0.0;
    if (!elem || !elem->ltype[0] || same_text(elem->ltype, "BYLAYER") || same_text(elem->ltype, "BYBLOCK")) {
        return;
    }
    if (same_text(elem->ltype, "CONTINUOUS")) {
        walk->dash = NULL;
        walk->ndash = 0;
        return;
    }
    int index = find_ltype(walk->drawing, elem->ltype);
    if (index < 0 || !walk->drawing->ltypes) {
        return;
    }
    const UcadLtype *ltype = &walk->drawing->ltypes[index];
    if (ltype->ndash <= 0 || !walk->drawing->scalars || ltype->dash0 < 0 ||
        ltype->dash0 + ltype->ndash > walk->drawing->scalar_count) {
        walk->dash = NULL;
        walk->ndash = 0;
        return;
    }
    walk->dash = walk->drawing->scalars + ltype->dash0;
    walk->ndash = ltype->ndash;
}

static void emit_mline(Walk *walk, const UcadEntity *entity, UcadColor color)
{
    UcadMlineElem fallback[2];
    const UcadMlineElem *elems = NULL;
    int nelem = 0;
    int style_flags = 0;
    if (!mline_elements(walk->drawing, entity, &elems, &nelem, &style_flags, fallback)) {
        return;
    }
    double *xy = NULL;
    if (!mline_offsets(walk->drawing, entity, elems, nelem, &xy)) {
        return;
    }
    int n = entity->nvert;
    int closed = (entity->flags & 2) != 0;
    const double *saved_dash = walk->dash;
    int saved_n = walk->ndash;
    int imin = 0;
    int imax = 0;
    for (int e = 1; e < nelem; e++) {
        if (elems[e].offset < elems[imin].offset) {
            imin = e;
        }
        if (elems[e].offset > elems[imax].offset) {
            imax = e;
        }
    }
    for (int e = 0; e < nelem; e++) {
        walk->dash = saved_dash;
        walk->ndash = saved_n;
        use_elem_ltype(walk, &elems[e]);
        UcadColor elem_color = color;
        if (elems[e].color > 0 && elems[e].color < 256) {
            elem_color = paint(elems[e].color, -1);
        }
        int segs = closed ? n : n - 1;
        for (int v = 0; v < segs; v++) {
            int a = e * n + v;
            int b = e * n + ((v + 1) % n);
            double ax = 0.0;
            double ay = 0.0;
            double bx = 0.0;
            double by = 0.0;
            map_ocs(entity, xy[a * 2], xy[a * 2 + 1], 0.0, &ax, &ay);
            map_ocs(entity, xy[b * 2], xy[b * 2 + 1], 0.0, &bx, &by);
            stroke(walk, ax, ay, bx, by, elem_color);
        }
    }
    walk->dash = saved_dash;
    walk->ndash = saved_n;
    int cap_start = (style_flags & 16) != 0 && (entity->flags & 4) == 0 && !closed && nelem >= 2;
    int cap_end = (style_flags & 256) != 0 && (entity->flags & 8) == 0 && !closed && nelem >= 2;
    if (cap_start || cap_end) {
        int ends[2] = {0, n - 1};
        int which[2] = {cap_start, cap_end};
        for (int c = 0; c < 2; c++) {
            if (!which[c]) {
                continue;
            }
            int v = ends[c];
            double ax = 0.0;
            double ay = 0.0;
            double bx = 0.0;
            double by = 0.0;
            map_ocs(entity, xy[(imin * n + v) * 2], xy[(imin * n + v) * 2 + 1], 0.0, &ax, &ay);
            map_ocs(entity, xy[(imax * n + v) * 2], xy[(imax * n + v) * 2 + 1], 0.0, &bx, &by);
            stroke(walk, ax, ay, bx, by, color);
        }
    }
    free(xy);
}

static void emit_arrow(Walk *walk, const UcadEntity *entity, double x0, double y0, double x1, double y1, double size,
                       UcadColor color)
{
    if (!(size > 0.0)) {
        return;
    }
    double ax = 0.0;
    double ay = 0.0;
    double bx = 0.0;
    double by = 0.0;
    map_ocs(entity, x0, y0, 0.0, &ax, &ay);
    map_ocs(entity, x1, y1, 0.0, &bx, &by);
    double dx = bx - ax;
    double dy = by - ay;
    double len = hypot(dx, dy);
    if (len < 1.0e-12) {
        return;
    }
    dx /= len;
    dy /= len;
    double back = size;
    if (back > len * 0.8) {
        back = len * 0.8;
    }
    double wx = ax + dx * back;
    double wy = ay + dy * back;
    double half = back * 0.35;
    paint_world_tri(walk, ax, ay, wx - dy * half, wy + dx * half, wx + dy * half, wy - dx * half, color);
}

static void emit_mleader(Walk *walk, const UcadEntity *entity, UcadColor color)
{
    const UcadDrawing *drawing = walk->drawing;
    if (poly_span_ok(drawing, entity) && entity->nvert >= 2) {
        const UcadVertex *verts = drawing->verts + entity->vert0;
        int cursor = 0;
        while (cursor < entity->nvert) {
            int start = cursor;
            int end = cursor + 1;
            while (end < entity->nvert && (verts[end].flags & UCAD_VERT_LOOP) == 0) {
                end++;
            }
            cursor = end;
            for (int s = start; s + 1 < end; s++) {
                double ax = 0.0;
                double ay = 0.0;
                double bx = 0.0;
                double by = 0.0;
                map_ocs(entity, verts[s].x, verts[s].y, verts[s].z, &ax, &ay);
                map_ocs(entity, verts[s + 1].x, verts[s + 1].y, verts[s + 1].z, &bx, &by);
                stroke(walk, ax, ay, bx, by, color);
            }
            if (end - start >= 2 && entity->u2 > 0.0) {
                emit_arrow(walk, entity, verts[start].x, verts[start].y, verts[start + 1].x, verts[start + 1].y,
                           entity->u2, color);
            }
        }
    }
    if (entity->text0 >= 0 && entity_string(drawing, entity->text0)[0]) {
        UcadEntity text = *entity;
        text.kind = UCAD_ENT_TEXT;
        text.flags = 0;
        text.align_h = 0;
        text.align_v = 0;
        emit_text(walk, &text, color);
    }
}

static void emit_wipeout(Walk *walk, const UcadEntity *entity)
{
    const UcadDrawing *drawing = walk->drawing;
    if (!poly_span_ok(drawing, entity) || entity->nvert < 3) {
        return;
    }
    HatchLoop loop;
    memset(&loop, 0, sizeof loop);
    loop.closed = 1;
    const UcadVertex *verts = drawing->verts + entity->vert0;
    for (int i = 0; i < entity->nvert; i++) {
        if (!loop_push(&loop, verts[i].x, verts[i].y)) {
            free(loop.x);
            free(loop.y);
            return;
        }
    }
    walk->masking = 1;
    fill_loops(walk, &loop, 1, rgb_color(0x1E, 0x1E, 0x1E));
    walk->masking = 0;
    free(loop.x);
    free(loop.y);
}

static void emit_line_label(Walk *walk, const UcadEntity *entity, UcadColor color)
{
    if (!walk || walk->snap || !entity) {
        return;
    }
    double ax = 0.0;
    double ay = 0.0;
    double angle = 0.0;
    double width = 0.0;
    double height = 0.0;
    if (!label_geom(walk->drawing, entity, &ax, &ay, &angle, &width, &height)) {
        return;
    }
    (void)width;
    UcadEntity text = *entity;
    text.kind = UCAD_ENT_TEXT;
    text.flags = 0;
    text.style = -1;
    text.align_h = 1;
    text.align_v = 2;
    text.x = ax;
    text.y = ay;
    text.x2 = ax;
    text.y2 = ay;
    text.u0 = height;
    text.u1 = angle * (180.0 / k_pi);
    emit_text(walk, &text, color);
}

static void emit_dim(Walk *walk, const UcadEntity *entity, UcadColor color)
{
    UcadDimGeom geom;
    if (!ucad_dim_geom(walk->drawing, entity, &geom)) {
        return;
    }
    if (!geom.radial) {
        stroke(walk, geom.ext0[0], geom.ext0[1], geom.ext0[2], geom.ext0[3], color);
        stroke(walk, geom.ext1[0], geom.ext1[1], geom.ext1[2], geom.ext1[3], color);
    }
    if (geom.arc_dim) {
        double sweep = geom.arc_a1 - geom.arc_a0;
        if (sweep > 1.0e-9 && geom.arc_r > 0.0) {
            int steps = steps_for(walk, geom.arc_r, sweep);
            double px = geom.arc_cx + geom.arc_r * cos(geom.arc_a0);
            double py = geom.arc_cy + geom.arc_r * sin(geom.arc_a0);
            for (int i = 1; i <= steps; i++) {
                double t = geom.arc_a0 + sweep * ((double)i / (double)steps);
                double qx = geom.arc_cx + geom.arc_r * cos(t);
                double qy = geom.arc_cy + geom.arc_r * sin(t);
                stroke(walk, px, py, qx, qy, color);
                px = qx;
                py = qy;
            }
        }
    } else {
        stroke(walk, geom.dim[0], geom.dim[1], geom.dim[2], geom.dim[3], color);
    }
    paint_world_tri(walk, geom.arrow0[0], geom.arrow0[1], geom.arrow0[2], geom.arrow0[3], geom.arrow0[4],
                    geom.arrow0[5], color);
    if (!geom.one_arrow) {
        paint_world_tri(walk, geom.arrow1[0], geom.arrow1[1], geom.arrow1[2], geom.arrow1[3], geom.arrow1[4],
                        geom.arrow1[5], color);
    }
    UcadEntity text = *entity;
    text.kind = UCAD_ENT_TEXT;
    text.flags = 0;
    text.style = -1;
    text.text0 = -1;
    text.align_h = 1;
    text.align_v = 2;
    text.x = geom.text_x;
    text.y = geom.text_y;
    text.x2 = geom.text_x;
    text.y2 = geom.text_y;
    text.u0 = geom.text_h;
    text.u1 = 0.0;
    emit_text_run(walk, &text, geom.text, color);
}

static void emit_entity(Walk *walk, const UcadEntity *entity)
{
    if (!entity || entity->kind == UCAD_ENT_NONE) {
        return;
    }
    int layer = effective_layer(walk, entity);
    if (layer_hidden(walk->drawing, layer)) {
        return;
    }
    int aci = 7;
    int truecolor = -1;
    resolve_color(walk, entity, layer, &aci, &truecolor);
    if (entity->kind == UCAD_ENT_INSERT) {
        expand_insert(walk, entity, layer, aci, truecolor);
        return;
    }
    if (!walk->snap) {
        begin_stroke(walk, entity, layer);
    }
    UcadColor color = paint(aci, truecolor);
    UcadColor stroke_color = color;
    if (entity->selected &&
        (entity->kind == UCAD_ENT_LINE || entity->kind == UCAD_ENT_POLY || entity->kind == UCAD_ENT_XLINE ||
         entity->kind == UCAD_ENT_RAY || entity->kind == UCAD_ENT_CIRCLE || entity->kind == UCAD_ENT_ARC ||
         entity->kind == UCAD_ENT_ELLIPSE || entity->kind == UCAD_ENT_SPLINE || entity->kind == UCAD_ENT_DIM)) {
        stroke_color = rgb_color(0x00, 0x7A, 0xCC);
    }
    if (entity->kind == UCAD_ENT_DIM) {
        if (!walk->snap) {
            emit_dim(walk, entity, stroke_color);
        }
        return;
    }
    if (entity->kind == UCAD_ENT_LINE) {
        double ax = 0.0;
        double ay = 0.0;
        double bx = 0.0;
        double by = 0.0;
        map_ocs(entity, entity->x, entity->y, entity->z, &ax, &ay);
        map_ocs(entity, entity->x2, entity->y2, entity->z2, &bx, &by);
        if (walk->snap) {
            snap_mark_dir(walk->snap, 1);
            snap_local_segment(walk->snap, walk->xf, ax, ay, bx, by);
            snap_mark_dir(walk->snap, 0);
        } else {
            stroke(walk, ax, ay, bx, by, stroke_color);
            emit_line_label(walk, entity, color);
        }
        return;
    }
    if (entity->kind == UCAD_ENT_POINT) {
        double lx = 0.0;
        double ly = 0.0;
        double wx = 0.0;
        double wy = 0.0;
        map_ocs(entity, entity->x, entity->y, entity->z, &lx, &ly);
        xform_apply(walk->xf, lx, ly, &wx, &wy);
        if (walk->snap) {
            snap_consider(walk->snap, wx, wy, UCAD_OSNAP_NOD);
        } else {
            emit_point(walk, wx, wy, color);
        }
        return;
    }
    if (entity->kind == UCAD_ENT_POLY) {
        double poly_z = entity->z;
        if (!poly_uniform_z(walk->drawing, entity, &poly_z)) {
            if (walk->snap) {
                snap_geometry(walk, entity);
            } else {
                emit_poly_mixed(walk, entity, stroke_color);
            }
            return;
        }
        Xform saved_poly = push_ocs(walk, entity, poly_z);
        if (walk->snap) {
            snap_geometry(walk, entity);
        } else {
            emit_poly(walk, entity, stroke_color);
        }
        walk->xf = saved_poly;
        return;
    }
    if (entity->kind == UCAD_ENT_XLINE || entity->kind == UCAD_ENT_RAY) {
        if (walk->snap) {
            snap_geometry(walk, entity);
        } else {
            emit_infinite(walk, entity, entity->kind == UCAD_ENT_RAY, stroke_color);
        }
        return;
    }
    if (entity->kind == UCAD_ENT_SOLID || entity->kind == UCAD_ENT_TRACE) {
        if (walk->snap) {
            snap_geometry(walk, entity);
        } else {
            emit_face(walk, entity, color);
        }
        return;
    }
    if (entity->kind == UCAD_ENT_MLINE) {
        if (walk->snap) {
            snap_geometry(walk, entity);
        } else {
            emit_mline(walk, entity, color);
        }
        return;
    }
    if (entity->kind == UCAD_ENT_MLEADER) {
        if (walk->snap) {
            snap_geometry(walk, entity);
        } else {
            emit_mleader(walk, entity, color);
        }
        return;
    }
    if (entity->kind == UCAD_ENT_WIPEOUT) {
        if (walk->snap) {
            snap_geometry(walk, entity);
        } else {
            emit_wipeout(walk, entity);
        }
        return;
    }
    Xform saved_ocs = walk->xf;
    if (entity->kind == UCAD_ENT_CIRCLE || entity->kind == UCAD_ENT_ARC || entity->kind == UCAD_ENT_ELLIPSE ||
        entity->kind == UCAD_ENT_TEXT || entity->kind == UCAD_ENT_TOLERANCE || entity->kind == UCAD_ENT_SPLINE ||
        entity->kind == UCAD_ENT_HATCH) {
        saved_ocs = push_ocs(walk, entity, entity->z);
    }
    if (walk->snap) {
        snap_geometry(walk, entity);
        walk->xf = saved_ocs;
        return;
    }
    if (entity->kind == UCAD_ENT_CIRCLE) {
        double radius = entity->u0;
        if (!(radius > 0.0)) {
            stroke(walk, entity->x, entity->y, entity->x, entity->y, stroke_color);
            walk->xf = saved_ocs;
            return;
        }
        tess_curve(walk, entity->x, entity->y, radius, 0.0, 0.0, radius, 0.0, k_pi * 2.0, stroke_color);
    } else if (entity->kind == UCAD_ENT_ARC) {
        double radius = entity->u0;
        if (!(radius > 0.0)) {
            stroke(walk, entity->x, entity->y, entity->x, entity->y, stroke_color);
            walk->xf = saved_ocs;
            return;
        }
        double t0 = entity->u1 * (k_pi / 180.0);
        double t1 = entity->u2 * (k_pi / 180.0);
        if (t1 <= t0) {
            t1 += k_pi * 2.0;
        }
        tess_curve(walk, entity->x, entity->y, radius, 0.0, 0.0, radius, t0, t1, stroke_color);
    } else if (entity->kind == UCAD_ENT_ELLIPSE) {
        double mx = entity->x2;
        double my = entity->y2;
        if (hypot(mx, my) < 1.0e-12) {
            stroke(walk, entity->x, entity->y, entity->x, entity->y, stroke_color);
            walk->xf = saved_ocs;
            return;
        }
        double ratio = entity->u0 > 0.0 ? entity->u0 : 1.0;
        double t0 = entity->u1;
        double t1 = entity->u2;
        if (t0 == 0.0 && t1 == 0.0) {
            t1 = k_pi * 2.0;
        } else if (t1 < t0) {
            t1 += k_pi * 2.0;
        }
        tess_curve(walk, entity->x, entity->y, mx, my, -my * ratio, mx * ratio, t0, t1, stroke_color);
    } else if (entity->kind == UCAD_ENT_TEXT || entity->kind == UCAD_ENT_TOLERANCE) {
        UcadColor drawn = color;
        if (entity->kind == UCAD_ENT_TEXT && entity->selected) {
            drawn = rgb_color(0x00, 0x7A, 0xCC);
        }
        emit_text(walk, entity, drawn);
    } else if (entity->kind == UCAD_ENT_SPLINE) {
        emit_spline(walk, entity, stroke_color);
    } else if (entity->kind == UCAD_ENT_HATCH) {
        emit_hatch(walk, entity, color);
    }
    walk->xf = saved_ocs;
}

static void walk_model(Walk *walk)
{
    if (!walk->drawing) {
        return;
    }
    for (int i = 0; i < walk->drawing->ent_count; i++) {
        const UcadEntity *entity = &walk->drawing->entities[i];
        if (entity->block_owned) {
            continue;
        }
        emit_entity(walk, entity);
    }
}

static void walk_init(Walk *walk, const UcadDrawing *drawing)
{
    memset(walk, 0, sizeof *walk);
    walk->drawing = drawing;
    walk->xf = xform_identity();
    walk->in_layer = -1;
    walk->in_color = 7;
    walk->in_true = -1;
    walk->in_ltype = -1;
    walk->in_weight = -3;
}

enum { SNAP_SEGS = 64, SNAP_APERTURE_PX = 10 };

struct SnapIn {
    double x, y;
    double aper2;
    int modes;
    int have_from;
    double from_x, from_y;
    int best_mode;
    double best_d2;
    double best_x, best_y;
    double sx0[SNAP_SEGS], sy0[SNAP_SEGS], sx1[SNAP_SEGS], sy1[SNAP_SEGS], sd2[SNAP_SEGS];
    int nseg;
    /* Parallel acquisition. want_dir records the closest analytic segment.
       dir_ok limits that to lines, rays, xlines, and straight polyline edges. */
    int want_dir;
    int dir_ok;
    int got_dir;
    double dir_d2;
    double dir_x, dir_y;
};

static void snap_mark_dir(struct SnapIn *in, int on)
{
    if (!in) {
        return;
    }
    in->dir_ok = on ? in->want_dir : 0;
}

static int mode_rank(int mode)
{
    switch (mode) {
    case UCAD_OSNAP_END:
        return 0;
    case UCAD_OSNAP_MID:
        return 1;
    case UCAD_OSNAP_CEN:
        return 2;
    case UCAD_OSNAP_GCE:
        return 3;
    case UCAD_OSNAP_NOD:
        return 4;
    case UCAD_OSNAP_QUA:
        return 5;
    case UCAD_OSNAP_INT:
        return 6;
    case UCAD_OSNAP_PER:
        return 7;
    case UCAD_OSNAP_TAN:
        return 8;
    case UCAD_OSNAP_PAR:
        return 9;
    case UCAD_OSNAP_NEA:
        return 10;
    default:
        return 11;
    }
}

static void snap_consider(struct SnapIn *in, double x, double y, int mode)
{
    if (!in || !(in->modes & mode) || !isfinite(x) || !isfinite(y)) {
        return;
    }
    double dx = x - in->x;
    double dy = y - in->y;
    double d2 = dx * dx + dy * dy;
    if (d2 > in->aper2) {
        return;
    }
    if (in->best_mode) {
        double diff = d2 - in->best_d2;
        if (diff > 1.0e-12) {
            return;
        }
        if (diff >= -1.0e-12 && mode_rank(mode) >= mode_rank(in->best_mode)) {
            return;
        }
    }
    in->best_mode = mode;
    in->best_d2 = d2;
    in->best_x = x;
    in->best_y = y;
}

static int box_hits(const struct SnapIn *in, double x0, double y0, double x1, double y1)
{
    double minx = x0 < x1 ? x0 : x1;
    double maxx = x0 > x1 ? x0 : x1;
    double miny = y0 < y1 ? y0 : y1;
    double maxy = y0 > y1 ? y0 : y1;
    double dx = 0.0;
    double dy = 0.0;
    if (in->x < minx) {
        dx = minx - in->x;
    } else if (in->x > maxx) {
        dx = in->x - maxx;
    }
    if (in->y < miny) {
        dy = miny - in->y;
    } else if (in->y > maxy) {
        dy = in->y - maxy;
    }
    return dx * dx + dy * dy <= in->aper2;
}

static double seg_project(double px, double py, double x0, double y0, double x1, double y1, double *qx,
                          double *qy)
{
    double dx = x1 - x0;
    double dy = y1 - y0;
    double len2 = dx * dx + dy * dy;
    double t = 0.0;
    if (len2 > 1.0e-24) {
        t = ((px - x0) * dx + (py - y0) * dy) / len2;
        if (t < 0.0) {
            t = 0.0;
        }
        if (t > 1.0) {
            t = 1.0;
        }
    }
    double x = x0 + t * dx;
    double y = y0 + t * dy;
    if (qx) {
        *qx = x;
    }
    if (qy) {
        *qy = y;
    }
    double ex = px - x;
    double ey = py - y;
    return ex * ex + ey * ey;
}

static void snap_keep_seg(struct SnapIn *in, double x0, double y0, double x1, double y1, double d2)
{
    if (!(in->modes & UCAD_OSNAP_INT) || d2 > in->aper2) {
        return;
    }
    int slot = in->nseg;
    if (slot >= SNAP_SEGS) {
        int far = 0;
        for (int i = 1; i < SNAP_SEGS; i++) {
            if (in->sd2[i] > in->sd2[far]) {
                far = i;
            }
        }
        if (d2 >= in->sd2[far]) {
            return;
        }
        slot = far;
    } else {
        in->nseg++;
    }
    in->sx0[slot] = x0;
    in->sy0[slot] = y0;
    in->sx1[slot] = x1;
    in->sy1[slot] = y1;
    in->sd2[slot] = d2;
}

static void snap_keep_dir(struct SnapIn *in, double x0, double y0, double x1, double y1)
{
    if (!in || !in->want_dir || !in->dir_ok) {
        return;
    }
    double dx = x1 - x0;
    double dy = y1 - y0;
    double len = hypot(dx, dy);
    if (!(len > 1.0e-12)) {
        return;
    }
    double qx = 0.0;
    double qy = 0.0;
    double d2 = seg_project(in->x, in->y, x0, y0, x1, y1, &qx, &qy);
    if (d2 > in->aper2) {
        return;
    }
    if (in->got_dir && d2 >= in->dir_d2) {
        return;
    }
    in->got_dir = 1;
    in->dir_d2 = d2;
    in->dir_x = dx / len;
    in->dir_y = dy / len;
}

static void snap_keep_dir_ray(struct SnapIn *in, double ox, double oy, double dx, double dy, int ray)
{
    if (!in || !in->want_dir) {
        return;
    }
    double len = hypot(dx, dy);
    if (!(len > 1.0e-12)) {
        return;
    }
    dx /= len;
    dy /= len;
    double t = (in->x - ox) * dx + (in->y - oy) * dy;
    if (ray && t < 0.0) {
        t = 0.0;
    }
    double qx = ox + t * dx;
    double qy = oy + t * dy;
    double ex = in->x - qx;
    double ey = in->y - qy;
    double d2 = ex * ex + ey * ey;
    if (d2 > in->aper2) {
        return;
    }
    if (in->got_dir && d2 >= in->dir_d2) {
        return;
    }
    in->got_dir = 1;
    in->dir_d2 = d2;
    in->dir_x = dx;
    in->dir_y = dy;
}

static void snap_world_segment(struct SnapIn *in, double x0, double y0, double x1, double y1, int analytic)
{
    if (!box_hits(in, x0, y0, x1, y1)) {
        return;
    }
    if (analytic) {
        snap_keep_dir(in, x0, y0, x1, y1);
        snap_consider(in, x0, y0, UCAD_OSNAP_END);
        snap_consider(in, x1, y1, UCAD_OSNAP_END);
        snap_consider(in, (x0 + x1) * 0.5, (y0 + y1) * 0.5, UCAD_OSNAP_MID);
        double qx = 0.0;
        double qy = 0.0;
        seg_project(in->x, in->y, x0, y0, x1, y1, &qx, &qy);
        snap_consider(in, qx, qy, UCAD_OSNAP_NEA);
        if (in->have_from && (in->modes & UCAD_OSNAP_PER)) {
            double fx = 0.0;
            double fy = 0.0;
            seg_project(in->from_x, in->from_y, x0, y0, x1, y1, &fx, &fy);
            snap_consider(in, fx, fy, UCAD_OSNAP_PER);
        }
    }
    double qx = 0.0;
    double qy = 0.0;
    double d2 = seg_project(in->x, in->y, x0, y0, x1, y1, &qx, &qy);
    snap_keep_seg(in, x0, y0, x1, y1, d2);
}

static void snap_local_segment(struct SnapIn *in, Xform xf, double x0, double y0, double x1, double y1)
{
    double ax = 0.0;
    double ay = 0.0;
    double bx = 0.0;
    double by = 0.0;
    xform_apply(xf, x0, y0, &ax, &ay);
    xform_apply(xf, x1, y1, &bx, &by);
    snap_world_segment(in, ax, ay, bx, by, 1);
}

static int xform_invert(Xform xf, Xform *inv)
{
    double det = xf.m00 * xf.m11 - xf.m01 * xf.m10;
    if (fabs(det) < 1.0e-18) {
        return 0;
    }
    inv->m00 = xf.m11 / det;
    inv->m01 = -xf.m01 / det;
    inv->m10 = -xf.m10 / det;
    inv->m11 = xf.m00 / det;
    inv->tx = -(inv->m00 * xf.tx + inv->m01 * xf.ty);
    inv->ty = -(inv->m10 * xf.tx + inv->m11 * xf.ty);
    return 1;
}

static int xform_conformal(Xform xf)
{
    double c0 = hypot(xf.m00, xf.m10);
    double c1 = hypot(xf.m01, xf.m11);
    if (fabs(c0 - c1) > 1.0e-8 * (c0 + 1.0)) {
        return 0;
    }
    double dot = xf.m00 * xf.m01 + xf.m10 * xf.m11;
    return fabs(dot) <= 1.0e-8 * (c0 * c0 + 1.0);
}

static int angle_on_arc(double a0, double a1, double q)
{
    double sweep = a1 - a0;
    double two = k_pi * 2.0;
    if (fabs(sweep) < 1.0e-12) {
        return 0;
    }
    double rel = q - a0;
    if (sweep > 0.0) {
        while (rel < 0.0) {
            rel += two;
        }
        while (rel >= two) {
            rel -= two;
        }
        if (sweep > two) {
            sweep = two;
        }
        return rel <= sweep + 1.0e-8;
    }
    while (rel > 0.0) {
        rel -= two;
    }
    while (rel <= -two) {
        rel += two;
    }
    if (sweep < -two) {
        sweep = -two;
    }
    return rel >= sweep - 1.0e-8;
}

static void curve_point(double cx, double cy, double mx, double my, double nx, double ny, double t, double *x,
                        double *y)
{
    *x = cx + mx * cos(t) + nx * sin(t);
    *y = cy + my * cos(t) + ny * sin(t);
}

static int point_inside_ellipse(double cx, double cy, double mx, double my, double nx, double ny, double px,
                               double py)
{
    double det = mx * ny - nx * my;
    if (fabs(det) < 1.0e-18) {
        return 1;
    }
    double vx = px - cx;
    double vy = py - cy;
    double a = (vx * ny - nx * vy) / det;
    double b = (mx * vy - vx * my) / det;
    return a * a + b * b <= 1.0 + 1.0e-8;
}

static double tangent_cross(double cx, double cy, double mx, double my, double nx, double ny, double px, double py,
                            double t)
{
    double c = cos(t);
    double s = sin(t);
    double x = cx + mx * c + nx * s;
    double y = cy + my * c + ny * s;
    double tx = -mx * s + nx * c;
    double ty = -my * s + ny * c;
    return (x - px) * ty - (y - py) * tx;
}

static void snap_tangent_circle(struct SnapIn *in, Xform xf, Xform inv, double cx, double cy, double radius, double t0,
                                double t1, int full)
{
    double lx = 0.0;
    double ly = 0.0;
    xform_apply(inv, in->from_x, in->from_y, &lx, &ly);
    double vx = lx - cx;
    double vy = ly - cy;
    double d2 = vx * vx + vy * vy;
    double r2 = radius * radius;
    if (!(d2 > r2 + 1.0e-9)) {
        return;
    }
    double root = sqrt(d2 - r2);
    for (int sign = -1; sign <= 1; sign += 2) {
        double tx = cx + (r2 * vx + (double)sign * radius * root * (-vy)) / d2;
        double ty = cy + (r2 * vy + (double)sign * radius * root * vx) / d2;
        double ang = atan2(ty - cy, tx - cx);
        if (!full && !angle_on_arc(t0, t1, ang)) {
            continue;
        }
        double wx = 0.0;
        double wy = 0.0;
        xform_apply(xf, tx, ty, &wx, &wy);
        snap_consider(in, wx, wy, UCAD_OSNAP_TAN);
    }
}

static void snap_tangent_ellipse(struct SnapIn *in, Xform xf, Xform inv, double cx, double cy, double mx, double my,
                                 double nx, double ny, double t0, double t1)
{
    double px = 0.0;
    double py = 0.0;
    xform_apply(inv, in->from_x, in->from_y, &px, &py);
    if (point_inside_ellipse(cx, cy, mx, my, nx, ny, px, py)) {
        return;
    }
    int n = 48;
    double sweep = t1 - t0;
    double prev_t = t0;
    double prev_f = tangent_cross(cx, cy, mx, my, nx, ny, px, py, t0);
    for (int i = 1; i <= n; i++) {
        double t = t0 + sweep * ((double)i / (double)n);
        double f = tangent_cross(cx, cy, mx, my, nx, ny, px, py, t);
        if (prev_f * f <= 0.0) {
            double lo = prev_t;
            double hi = t;
            double flo = prev_f;
            for (int k = 0; k < 24; k++) {
                double mid = 0.5 * (lo + hi);
                double fm = tangent_cross(cx, cy, mx, my, nx, ny, px, py, mid);
                if (flo * fm <= 0.0) {
                    hi = mid;
                } else {
                    lo = mid;
                    flo = fm;
                }
            }
            double root = 0.5 * (lo + hi);
            double c = cos(root);
            double s = sin(root);
            double lx = cx + mx * c + nx * s;
            double ly = cy + my * c + ny * s;
            if (hypot(lx - px, ly - py) > 1.0e-8) {
                double wx = 0.0;
                double wy = 0.0;
                xform_apply(xf, lx, ly, &wx, &wy);
                snap_consider(in, wx, wy, UCAD_OSNAP_TAN);
            }
        }
        prev_t = t;
        prev_f = f;
    }
}

static void snap_curve(struct SnapIn *in, Xform xf, double cx, double cy, double mx, double my, double nx, double ny,
                       double t0, double t1)
{
    double sweep = t1 - t0;
    int full = fabs(sweep) >= k_pi * 2.0 - 1.0e-8;
    double wx = 0.0;
    double wy = 0.0;
    xform_apply(xf, cx, cy, &wx, &wy);
    snap_consider(in, wx, wy, UCAD_OSNAP_CEN);
    if (!full) {
        double lx = 0.0;
        double ly = 0.0;
        curve_point(cx, cy, mx, my, nx, ny, t0, &lx, &ly);
        xform_apply(xf, lx, ly, &wx, &wy);
        snap_consider(in, wx, wy, UCAD_OSNAP_END);
        curve_point(cx, cy, mx, my, nx, ny, t1, &lx, &ly);
        xform_apply(xf, lx, ly, &wx, &wy);
        snap_consider(in, wx, wy, UCAD_OSNAP_END);
        curve_point(cx, cy, mx, my, nx, ny, t0 + sweep * 0.5, &lx, &ly);
        xform_apply(xf, lx, ly, &wx, &wy);
        snap_consider(in, wx, wy, UCAD_OSNAP_MID);
    }
    if (in->modes & UCAD_OSNAP_QUA) {
        double quads[4] = {0.0, k_pi * 0.5, k_pi, -k_pi * 0.5};
        for (int i = 0; i < 4; i++) {
            if (!full && !angle_on_arc(t0, t1, quads[i])) {
                continue;
            }
            double lx = 0.0;
            double ly = 0.0;
            curve_point(cx, cy, mx, my, nx, ny, quads[i], &lx, &ly);
            xform_apply(xf, lx, ly, &wx, &wy);
            snap_consider(in, wx, wy, UCAD_OSNAP_QUA);
        }
    }
    double radius = hypot(mx, my);
    double minor = hypot(nx, ny);
    int circle = fabs(radius - minor) <= 1.0e-8 * (radius + 1.0) && fabs(mx * nx + my * ny) <= 1.0e-8 * radius * radius;
    int conformal = xform_conformal(xf);
    Xform inv;
    int inverted = xform_invert(xf, &inv);
    if (circle && conformal && inverted && radius > 1.0e-12 && (in->modes & (UCAD_OSNAP_NEA | UCAD_OSNAP_PER))) {
        if (in->modes & UCAD_OSNAP_NEA) {
            double lx = 0.0;
            double ly = 0.0;
            xform_apply(inv, in->x, in->y, &lx, &ly);
            double dx = lx - cx;
            double dy = ly - cy;
            double len = hypot(dx, dy);
            double ang = len < 1.0e-12 ? t0 : atan2(dy, dx);
            int on = full || angle_on_arc(t0, t1, ang);
            if (!on) {
                double e0x = 0.0;
                double e0y = 0.0;
                double e1x = 0.0;
                double e1y = 0.0;
                curve_point(cx, cy, mx, my, nx, ny, t0, &e0x, &e0y);
                curve_point(cx, cy, mx, my, nx, ny, t1, &e1x, &e1y);
                double d0 = (lx - e0x) * (lx - e0x) + (ly - e0y) * (ly - e0y);
                double d1 = (lx - e1x) * (lx - e1x) + (ly - e1y) * (ly - e1y);
                ang = d0 <= d1 ? t0 : t1;
            }
            double px = 0.0;
            double py = 0.0;
            curve_point(cx, cy, mx, my, nx, ny, ang, &px, &py);
            xform_apply(xf, px, py, &wx, &wy);
            snap_consider(in, wx, wy, UCAD_OSNAP_NEA);
        }
        if (in->have_from && (in->modes & UCAD_OSNAP_PER)) {
            double lx = 0.0;
            double ly = 0.0;
            xform_apply(inv, in->from_x, in->from_y, &lx, &ly);
            double dx = lx - cx;
            double dy = ly - cy;
            double len = hypot(dx, dy);
            if (len > 1.0e-12) {
                double ux = dx / len;
                double uy = dy / len;
                for (int sign = -1; sign <= 1; sign += 2) {
                    double px = cx + (double)sign * ux * radius;
                    double py = cy + (double)sign * uy * radius;
                    double ang = atan2(py - cy, px - cx);
                    if (!full && !angle_on_arc(t0, t1, ang)) {
                        continue;
                    }
                    xform_apply(xf, px, py, &wx, &wy);
                    snap_consider(in, wx, wy, UCAD_OSNAP_PER);
                }
            }
        }
    } else if (in->modes & UCAD_OSNAP_NEA) {
        double lo = t0;
        double hi = t1;
        double best_t = t0;
        for (int iter = 0; iter < 8; iter++) {
            double span = hi - lo;
            if (fabs(span) < 1.0e-9) {
                break;
            }
            double local_best = lo;
            double local_d = 1.0e300;
            for (int i = 0; i <= 16; i++) {
                double t = lo + span * ((double)i / 16.0);
                double lx = 0.0;
                double ly = 0.0;
                curve_point(cx, cy, mx, my, nx, ny, t, &lx, &ly);
                double px = 0.0;
                double py = 0.0;
                xform_apply(xf, lx, ly, &px, &py);
                double dx = px - in->x;
                double dy = py - in->y;
                double d2 = dx * dx + dy * dy;
                if (d2 < local_d) {
                    local_d = d2;
                    local_best = t;
                }
            }
            best_t = local_best;
            double step = span / 16.0;
            lo = best_t - step;
            hi = best_t + step;
            if ((t1 >= t0 && lo < t0) || (t1 < t0 && lo > t0)) {
                lo = t0;
            }
            if ((t1 >= t0 && hi > t1) || (t1 < t0 && hi < t1)) {
                hi = t1;
            }
        }
        double lx = 0.0;
        double ly = 0.0;
        curve_point(cx, cy, mx, my, nx, ny, best_t, &lx, &ly);
        xform_apply(xf, lx, ly, &wx, &wy);
        snap_consider(in, wx, wy, UCAD_OSNAP_NEA);
    }
    if (in->have_from && (in->modes & UCAD_OSNAP_TAN) && inverted) {
        if (circle && conformal && radius > 1.0e-12) {
            snap_tangent_circle(in, xf, inv, cx, cy, radius, t0, t1, full);
        } else if (radius > 1.0e-12 || minor > 1.0e-12) {
            snap_tangent_ellipse(in, xf, inv, cx, cy, mx, my, nx, ny, t0, t1);
        }
    }
    if (in->modes & UCAD_OSNAP_INT) {
        int n = 24;
        double prev_x = 0.0;
        double prev_y = 0.0;
        double lx = 0.0;
        double ly = 0.0;
        curve_point(cx, cy, mx, my, nx, ny, t0, &lx, &ly);
        xform_apply(xf, lx, ly, &prev_x, &prev_y);
        for (int i = 1; i <= n; i++) {
            double t = t0 + sweep * ((double)i / (double)n);
            curve_point(cx, cy, mx, my, nx, ny, t, &lx, &ly);
            double px = 0.0;
            double py = 0.0;
            xform_apply(xf, lx, ly, &px, &py);
            snap_world_segment(in, prev_x, prev_y, px, py, 0);
            prev_x = px;
            prev_y = py;
        }
    }
}

struct GceAcc {
    int started;
    double x0, y0, px, py;
    double area2, cx, cy;
};

static void gce_emit(struct GceAcc *acc, double x, double y)
{
    if (!acc || !isfinite(x) || !isfinite(y)) {
        return;
    }
    if (!acc->started) {
        acc->started = 1;
        acc->x0 = x;
        acc->y0 = y;
        acc->px = x;
        acc->py = y;
        return;
    }
    double cross = acc->px * y - x * acc->py;
    acc->area2 += cross;
    acc->cx += (acc->px + x) * cross;
    acc->cy += (acc->py + y) * cross;
    acc->px = x;
    acc->py = y;
}

static void gce_edge(struct GceAcc *acc, Xform xf, double ax, double ay, double bx, double by, double bulge)
{
    double ccx = 0.0;
    double ccy = 0.0;
    double radius = 0.0;
    double a0 = 0.0;
    double a1 = 0.0;
    if (bulge_info(ax, ay, bx, by, bulge, &ccx, &ccy, &radius, &a0, &a1)) {
        int n = 24;
        double sweep = a1 - a0;
        for (int i = 1; i <= n; i++) {
            double t = a0 + sweep * ((double)i / (double)n);
            double lx = ccx + radius * cos(t);
            double ly = ccy + radius * sin(t);
            double wx = 0.0;
            double wy = 0.0;
            xform_apply(xf, lx, ly, &wx, &wy);
            gce_emit(acc, wx, wy);
        }
        return;
    }
    double wx = 0.0;
    double wy = 0.0;
    xform_apply(xf, bx, by, &wx, &wy);
    gce_emit(acc, wx, wy);
}

static void snap_poly_gce(struct SnapIn *in, const UcadDrawing *drawing, const UcadEntity *entity, Xform xf,
                          int uniform, double det)
{
    if (!in || !drawing || !entity || !(in->modes & UCAD_OSNAP_GCE)) {
        return;
    }
    if ((entity->flags & UCAD_POLY_CLOSED) == 0 || entity->nvert < 3 || !poly_span_ok(drawing, entity)) {
        return;
    }
    struct GceAcc acc;
    memset(&acc, 0, sizeof acc);
    int kept = 0;
    int first = -1;
    int prev = -1;
    for (int i = 0; i < entity->nvert; i++) {
        const UcadVertex *vert = &drawing->verts[entity->vert0 + i];
        if (!poly_kept(entity, vert)) {
            continue;
        }
        double x = vert->x;
        double y = vert->y;
        if (!uniform) {
            map_ocs(entity, vert->x, vert->y, vert->z, &x, &y);
        }
        if (first < 0) {
            double wx = 0.0;
            double wy = 0.0;
            xform_apply(xf, x, y, &wx, &wy);
            gce_emit(&acc, wx, wy);
            first = i;
        }
        if (prev >= 0) {
            const UcadVertex *a = &drawing->verts[entity->vert0 + prev];
            double ax = a->x;
            double ay = a->y;
            double bulge = a->bulge;
            if (!uniform) {
                map_ocs(entity, a->x, a->y, a->z, &ax, &ay);
                if (det < 0.0) {
                    bulge = -bulge;
                }
            }
            gce_edge(&acc, xf, ax, ay, x, y, bulge);
        }
        prev = i;
        kept++;
    }
    if (kept < 3 || first < 0 || prev == first) {
        return;
    }
    {
        const UcadVertex *a = &drawing->verts[entity->vert0 + prev];
        const UcadVertex *b = &drawing->verts[entity->vert0 + first];
        double ax = a->x;
        double ay = a->y;
        double bx = b->x;
        double by = b->y;
        double bulge = a->bulge;
        if (!uniform) {
            map_ocs(entity, a->x, a->y, a->z, &ax, &ay);
            map_ocs(entity, b->x, b->y, b->z, &bx, &by);
            if (det < 0.0) {
                bulge = -bulge;
            }
        }
        gce_edge(&acc, xf, ax, ay, bx, by, bulge);
    }
    if (fabs(acc.area2) < 1.0e-12) {
        return;
    }
    snap_consider(in, acc.cx / (3.0 * acc.area2), acc.cy / (3.0 * acc.area2), UCAD_OSNAP_GCE);
}

static void snap_geometry(Walk *walk, const UcadEntity *entity)
{
    struct SnapIn *in = walk->snap;
    Xform xf = walk->xf;
    if (!in || !entity) {
        return;
    }
    if (entity->kind == UCAD_ENT_LINE) {
        snap_local_segment(in, xf, entity->x, entity->y, entity->x2, entity->y2);
        return;
    }
    if (entity->kind == UCAD_ENT_POINT) {
        double wx = 0.0;
        double wy = 0.0;
        xform_apply(xf, entity->x, entity->y, &wx, &wy);
        snap_consider(in, wx, wy, UCAD_OSNAP_NOD);
        return;
    }
    if (entity->kind == UCAD_ENT_CIRCLE) {
        double radius = entity->u0;
        if (!(radius > 0.0)) {
            double wx = 0.0;
            double wy = 0.0;
            xform_apply(xf, entity->x, entity->y, &wx, &wy);
            snap_consider(in, wx, wy, UCAD_OSNAP_NOD);
            return;
        }
        snap_curve(in, xf, entity->x, entity->y, radius, 0.0, 0.0, radius, 0.0, k_pi * 2.0);
        return;
    }
    if (entity->kind == UCAD_ENT_ARC) {
        double radius = entity->u0;
        if (!(radius > 0.0)) {
            double wx = 0.0;
            double wy = 0.0;
            xform_apply(xf, entity->x, entity->y, &wx, &wy);
            snap_consider(in, wx, wy, UCAD_OSNAP_NOD);
            return;
        }
        double t0 = entity->u1 * (k_pi / 180.0);
        double t1 = entity->u2 * (k_pi / 180.0);
        if (t1 <= t0) {
            t1 += k_pi * 2.0;
        }
        snap_curve(in, xf, entity->x, entity->y, radius, 0.0, 0.0, radius, t0, t1);
        return;
    }
    if (entity->kind == UCAD_ENT_ELLIPSE) {
        double mx = entity->x2;
        double my = entity->y2;
        if (hypot(mx, my) < 1.0e-12) {
            double wx = 0.0;
            double wy = 0.0;
            xform_apply(xf, entity->x, entity->y, &wx, &wy);
            snap_consider(in, wx, wy, UCAD_OSNAP_NOD);
            return;
        }
        double ratio = entity->u0 > 0.0 ? entity->u0 : 1.0;
        double t0 = entity->u1;
        double t1 = entity->u2;
        if (t0 == 0.0 && t1 == 0.0) {
            t1 = k_pi * 2.0;
        } else if (t1 < t0) {
            t1 += k_pi * 2.0;
        }
        snap_curve(in, xf, entity->x, entity->y, mx, my, -my * ratio, mx * ratio, t0, t1);
        return;
    }
    if (entity->kind == UCAD_ENT_POLY) {
        const UcadDrawing *drawing = walk->drawing;
        if (!poly_span_ok(drawing, entity) || entity->nvert < 2) {
            return;
        }
        double ignored = 0.0;
        int uniform = poly_uniform_z(drawing, entity, &ignored);
        double det = 1.0;
        if (!uniform) {
            Xform ocs = entity_ocs(entity, 0.0);
            det = ocs.m00 * ocs.m11 - ocs.m01 * ocs.m10;
        }
        int first = -1;
        int prev = -1;
        int kept = 0;
        int closed = (entity->flags & UCAD_POLY_CLOSED) != 0;
        for (int i = 0; i < entity->nvert; i++) {
            const UcadVertex *vert = &drawing->verts[entity->vert0 + i];
            if (!poly_kept(entity, vert)) {
                continue;
            }
            if (first < 0) {
                first = i;
            }
            if (prev >= 0) {
                const UcadVertex *a = &drawing->verts[entity->vert0 + prev];
                double ax = a->x;
                double ay = a->y;
                double bx = vert->x;
                double by = vert->y;
                double bulge = a->bulge;
                if (!uniform) {
                    map_ocs(entity, a->x, a->y, a->z, &ax, &ay);
                    map_ocs(entity, vert->x, vert->y, vert->z, &bx, &by);
                    if (det < 0.0) {
                        bulge = -bulge;
                    }
                }
                double ccx = 0.0;
                double ccy = 0.0;
                double radius = 0.0;
                double a0 = 0.0;
                double a1 = 0.0;
                if (bulge_info(ax, ay, bx, by, bulge, &ccx, &ccy, &radius, &a0, &a1)) {
                    snap_curve(in, xf, ccx, ccy, radius, 0.0, 0.0, radius, a0, a1);
                } else {
                    in->dir_ok = in->want_dir;
                    snap_local_segment(in, xf, ax, ay, bx, by);
                    in->dir_ok = 0;
                }
            }
            prev = i;
            kept++;
        }
        if (closed && kept >= 2 && first >= 0 && prev != first) {
            const UcadVertex *a = &drawing->verts[entity->vert0 + prev];
            const UcadVertex *b = &drawing->verts[entity->vert0 + first];
            double ax = a->x;
            double ay = a->y;
            double bx = b->x;
            double by = b->y;
            double bulge = a->bulge;
            if (!uniform) {
                map_ocs(entity, a->x, a->y, a->z, &ax, &ay);
                map_ocs(entity, b->x, b->y, b->z, &bx, &by);
                if (det < 0.0) {
                    bulge = -bulge;
                }
            }
            double ccx = 0.0;
            double ccy = 0.0;
            double radius = 0.0;
            double a0 = 0.0;
            double a1 = 0.0;
            if (bulge_info(ax, ay, bx, by, bulge, &ccx, &ccy, &radius, &a0, &a1)) {
                snap_curve(in, xf, ccx, ccy, radius, 0.0, 0.0, radius, a0, a1);
            } else {
                in->dir_ok = in->want_dir;
                snap_local_segment(in, xf, ax, ay, bx, by);
                in->dir_ok = 0;
            }
        }
        snap_poly_gce(in, drawing, entity, xf, uniform, det);
        return;
    }
    if (entity->kind == UCAD_ENT_TEXT) {
        if ((entity->flags & UCAD_TEXT_ATTRIB) != 0) {
            double wx = 0.0;
            double wy = 0.0;
            xform_apply(xf, entity->x, entity->y, &wx, &wy);
            snap_consider(in, wx, wy, UCAD_OSNAP_NOD);
        }
        return;
    }
    if (entity->kind == UCAD_ENT_SPLINE) {
        double xy[514];
        int count = spline_points(walk, walk->drawing, entity, xy, 257);
        if (count < 1) {
            return;
        }
        double ex = 0.0;
        double ey = 0.0;
        xform_apply(xf, xy[0], xy[1], &ex, &ey);
        snap_consider(in, ex, ey, UCAD_OSNAP_END);
        double lx = ex;
        double ly = ey;
        if (count >= 2) {
            xform_apply(xf, xy[(count - 1) * 2], xy[(count - 1) * 2 + 1], &lx, &ly);
            snap_consider(in, lx, ly, UCAD_OSNAP_END);
        }
        for (int i = 1; i < count; i++) {
            double x0 = 0.0;
            double y0 = 0.0;
            double x1 = 0.0;
            double y1 = 0.0;
            xform_apply(xf, xy[(i - 1) * 2], xy[(i - 1) * 2 + 1], &x0, &y0);
            xform_apply(xf, xy[i * 2], xy[i * 2 + 1], &x1, &y1);
            snap_world_segment(in, x0, y0, x1, y1, 0);
            if (box_hits(in, x0, y0, x1, y1)) {
                double qx = 0.0;
                double qy = 0.0;
                seg_project(in->x, in->y, x0, y0, x1, y1, &qx, &qy);
                snap_consider(in, qx, qy, UCAD_OSNAP_NEA);
            }
        }
        if ((entity->flags & 1) != 0 && count >= 2 && hypot(lx - ex, ly - ey) > 1.0e-9) {
            snap_world_segment(in, lx, ly, ex, ey, 0);
            if (box_hits(in, lx, ly, ex, ey)) {
                double qx = 0.0;
                double qy = 0.0;
                seg_project(in->x, in->y, lx, ly, ex, ey, &qx, &qy);
                snap_consider(in, qx, qy, UCAD_OSNAP_NEA);
            }
        }
        return;
    }
    if (entity->kind == UCAD_ENT_HATCH) {
        const UcadDrawing *drawing = walk->drawing;
        if (!poly_span_ok(drawing, entity) || entity->nvert < 2) {
            return;
        }
        const UcadVertex *verts = &drawing->verts[entity->vert0];
        int cursor = 0;
        while (cursor < entity->nvert) {
            int start = cursor;
            int end = cursor + 1;
            while (end < entity->nvert && (verts[end].flags & UCAD_VERT_LOOP) == 0) {
                end++;
            }
            cursor = end;
            int count = end - start;
            int closed = (verts[start].flags & UCAD_VERT_CLOSED) != 0;
            int segs = closed ? count : count - 1;
            for (int s = 0; s < segs; s++) {
                const UcadVertex *a = &verts[start + s];
                const UcadVertex *b = &verts[start + ((s + 1) % count)];
                double ccx = 0.0;
                double ccy = 0.0;
                double radius = 0.0;
                double a0 = 0.0;
                double a1 = 0.0;
                if (bulge_info(a->x, a->y, b->x, b->y, a->bulge, &ccx, &ccy, &radius, &a0, &a1)) {
                    snap_curve(in, xf, ccx, ccy, radius, 0.0, 0.0, radius, a0, a1);
                } else {
                    snap_local_segment(in, xf, a->x, a->y, b->x, b->y);
                }
            }
        }
        return;
    }
    if (entity->kind == UCAD_ENT_SOLID || entity->kind == UCAD_ENT_TRACE) {
        const UcadDrawing *drawing = walk->drawing;
        if (!poly_span_ok(drawing, entity) || entity->nvert < 3) {
            return;
        }
        int n = entity->nvert > 4 ? 4 : entity->nvert;
        const UcadVertex *vert = &drawing->verts[entity->vert0];
        double lx[4];
        double ly[4];
        for (int i = 0; i < n; i++) {
            map_ocs(entity, vert[i].x, vert[i].y, vert[i].z, &lx[i], &ly[i]);
        }
        int edge_a[4];
        int edge_b[4];
        int nedge = 0;
        if (entity->kind == UCAD_ENT_SOLID && n == 4) {
            edge_a[0] = 0;
            edge_b[0] = 1;
            edge_a[1] = 1;
            edge_b[1] = 3;
            edge_a[2] = 3;
            edge_b[2] = 2;
            edge_a[3] = 2;
            edge_b[3] = 0;
            nedge = 4;
        } else {
            edge_a[0] = 0;
            edge_b[0] = 1;
            edge_a[1] = 1;
            edge_b[1] = 2;
            edge_a[2] = 2;
            edge_b[2] = n == 4 ? 3 : 0;
            nedge = 3;
            if (n == 4) {
                edge_a[3] = 3;
                edge_b[3] = 0;
                nedge = 4;
            }
        }
        for (int i = 0; i < nedge; i++) {
            snap_local_segment(in, xf, lx[edge_a[i]], ly[edge_a[i]], lx[edge_b[i]], ly[edge_b[i]]);
        }
        return;
    }
    if (entity->kind == UCAD_ENT_MLINE) {
        UcadMlineElem fallback[2];
        const UcadMlineElem *elems = NULL;
        int nelem = 0;
        int style_flags = 0;
        if (!mline_elements(walk->drawing, entity, &elems, &nelem, &style_flags, fallback)) {
            return;
        }
        double *xy = NULL;
        if (!mline_offsets(walk->drawing, entity, elems, nelem, &xy)) {
            return;
        }
        int n = entity->nvert;
        int closed = (entity->flags & 2) != 0;
        int segs = closed ? n : n - 1;
        for (int e = 0; e < nelem; e++) {
            for (int v = 0; v < segs; v++) {
                int a = e * n + v;
                int b = e * n + ((v + 1) % n);
                double ax = 0.0;
                double ay = 0.0;
                double bx = 0.0;
                double by = 0.0;
                map_ocs(entity, xy[a * 2], xy[a * 2 + 1], 0.0, &ax, &ay);
                map_ocs(entity, xy[b * 2], xy[b * 2 + 1], 0.0, &bx, &by);
                snap_local_segment(in, xf, ax, ay, bx, by);
            }
        }
        int cap_start = (style_flags & 16) != 0 && (entity->flags & 4) == 0 && !closed && nelem >= 2;
        int cap_end = (style_flags & 256) != 0 && (entity->flags & 8) == 0 && !closed && nelem >= 2;
        if (cap_start || cap_end) {
            int imin = 0;
            int imax = 0;
            for (int e = 1; e < nelem; e++) {
                if (elems[e].offset < elems[imin].offset) {
                    imin = e;
                }
                if (elems[e].offset > elems[imax].offset) {
                    imax = e;
                }
            }
            int ends[2] = {0, n - 1};
            int which[2] = {cap_start, cap_end};
            for (int c = 0; c < 2; c++) {
                if (!which[c]) {
                    continue;
                }
                int v = ends[c];
                double ax = 0.0;
                double ay = 0.0;
                double bx = 0.0;
                double by = 0.0;
                map_ocs(entity, xy[(imin * n + v) * 2], xy[(imin * n + v) * 2 + 1], 0.0, &ax, &ay);
                map_ocs(entity, xy[(imax * n + v) * 2], xy[(imax * n + v) * 2 + 1], 0.0, &bx, &by);
                snap_local_segment(in, xf, ax, ay, bx, by);
            }
        }
        free(xy);
        return;
    }
    if (entity->kind == UCAD_ENT_MLEADER) {
        const UcadDrawing *drawing = walk->drawing;
        if (poly_span_ok(drawing, entity) && entity->nvert >= 2) {
            const UcadVertex *verts = drawing->verts + entity->vert0;
            int cursor = 0;
            while (cursor < entity->nvert) {
                int start = cursor;
                int end = cursor + 1;
                while (end < entity->nvert && (verts[end].flags & UCAD_VERT_LOOP) == 0) {
                    end++;
                }
                cursor = end;
                for (int s = start; s + 1 < end; s++) {
                    double ax = 0.0;
                    double ay = 0.0;
                    double bx = 0.0;
                    double by = 0.0;
                    map_ocs(entity, verts[s].x, verts[s].y, verts[s].z, &ax, &ay);
                    map_ocs(entity, verts[s + 1].x, verts[s + 1].y, verts[s + 1].z, &bx, &by);
                    snap_local_segment(in, xf, ax, ay, bx, by);
                }
            }
        }
        if (entity->text0 >= 0 && entity_string(drawing, entity->text0)[0]) {
            double wx = 0.0;
            double wy = 0.0;
            xform_apply(xf, entity->x, entity->y, &wx, &wy);
            snap_consider(in, wx, wy, UCAD_OSNAP_NOD);
        }
        return;
    }
    if (entity->kind == UCAD_ENT_WIPEOUT) {
        const UcadDrawing *drawing = walk->drawing;
        if (!poly_span_ok(drawing, entity) || entity->nvert < 2) {
            return;
        }
        const UcadVertex *verts = drawing->verts + entity->vert0;
        int n = entity->nvert;
        int segs = n >= 3 ? n : n - 1;
        for (int s = 0; s < segs; s++) {
            const UcadVertex *a = &verts[s];
            const UcadVertex *b = &verts[(s + 1) % n];
            snap_local_segment(in, xf, a->x, a->y, b->x, b->y);
        }
        return;
    }
    if (entity->kind == UCAD_ENT_TOLERANCE) {
        double wx = 0.0;
        double wy = 0.0;
        xform_apply(xf, entity->x, entity->y, &wx, &wy);
        snap_consider(in, wx, wy, UCAD_OSNAP_NOD);
        return;
    }
    if (entity->kind == UCAD_ENT_XLINE || entity->kind == UCAD_ENT_RAY) {
        double px = 0.0;
        double py = 0.0;
        double qx = 0.0;
        double qy = 0.0;
        map_ocs(entity, entity->x, entity->y, entity->z, &px, &py);
        map_ocs(entity, entity->x + entity->x2, entity->y + entity->y2, entity->z, &qx, &qy);
        double wx = 0.0;
        double wy = 0.0;
        double vx = 0.0;
        double vy = 0.0;
        xform_apply(xf, px, py, &wx, &wy);
        xform_apply(xf, qx, qy, &vx, &vy);
        int ray = entity->kind == UCAD_ENT_RAY;
        double dirx = vx - wx;
        double diry = vy - wy;
        double len = hypot(dirx, diry);
        if (ray) {
            snap_consider(in, wx, wy, UCAD_OSNAP_END);
        }
        if (len < 1.0e-12) {
            snap_consider(in, wx, wy, UCAD_OSNAP_NEA);
            return;
        }
        dirx /= len;
        diry /= len;
        snap_keep_dir_ray(in, wx, wy, dirx, diry, ray);
        double t = (in->x - wx) * dirx + (in->y - wy) * diry;
        if (ray && t < 0.0) {
            t = 0.0;
        }
        snap_consider(in, wx + t * dirx, wy + t * diry, UCAD_OSNAP_NEA);
        if (in->have_from && (in->modes & UCAD_OSNAP_PER)) {
            double ft = (in->from_x - wx) * dirx + (in->from_y - wy) * diry;
            if (!ray || ft >= 0.0) {
                snap_consider(in, wx + ft * dirx, wy + ft * diry, UCAD_OSNAP_PER);
            }
        }
        double reach = 1.0e6;
        double t0 = ray ? 0.0 : -reach;
        snap_world_segment(in, wx + t0 * dirx, wy + t0 * diry, wx + reach * dirx, wy + reach * diry, 0);
        return;
    }
}

static void snap_intersections(struct SnapIn *in)
{
    if (!(in->modes & UCAD_OSNAP_INT)) {
        return;
    }
    for (int i = 0; i < in->nseg; i++) {
        for (int j = i + 1; j < in->nseg; j++) {
            double x0 = in->sx0[i];
            double y0 = in->sy0[i];
            double x1 = in->sx1[i];
            double y1 = in->sy1[i];
            double x2 = in->sx0[j];
            double y2 = in->sy0[j];
            double x3 = in->sx1[j];
            double y3 = in->sy1[j];
            double den = (x1 - x0) * (y3 - y2) - (y1 - y0) * (x3 - x2);
            if (fabs(den) < 1.0e-12) {
                continue;
            }
            double t = ((x2 - x0) * (y3 - y2) - (y2 - y0) * (x3 - x2)) / den;
            double u = ((x2 - x0) * (y1 - y0) - (y2 - y0) * (x1 - x0)) / den;
            if (t < -1.0e-8 || t > 1.0 + 1.0e-8 || u < -1.0e-8 || u > 1.0 + 1.0e-8) {
                continue;
            }
            snap_consider(in, x0 + t * (x1 - x0), y0 + t * (y1 - y0), UCAD_OSNAP_INT);
        }
    }
}

static void snap_grid(const UcadShell *shell, double x, double y, UcadSnap *out)
{
    double step = shell->grid_spacing;
    if (!shell->grid_on || !(step > 0.0) || !isfinite(step)) {
        out->use = 1;
        out->x = x;
        out->y = y;
        return;
    }
    out->use = 1;
    out->grid = 1;
    out->x = round(x / step) * step;
    out->y = round(y / step) * step;
}

void ucad_snap_resolve(const UcadDrawing *drawing, const UcadShell *shell, double pixels_per_unit,
                       double from_x, double from_y, int have_from, double x, double y, UcadSnap *out)
{
    if (!out) {
        return;
    }
    memset(out, 0, sizeof *out);
    out->x = x;
    out->y = y;
    out->use = 1;
    if (!shell || !isfinite(x) || !isfinite(y)) {
        return;
    }
    if (shell->osnap_override == UCAD_OSNAP_NONE) {
        return;
    }
    int modes = 0;
    int forced = shell->osnap_override > 0;
    if (forced) {
        modes = shell->osnap_override;
    } else if (shell->osnap_on) {
        modes = shell->osnap_modes;
    }
    if (modes && drawing && pixels_per_unit > 0.0) {
        struct SnapIn in;
        memset(&in, 0, sizeof in);
        in.x = x;
        in.y = y;
        double aper = (double)SNAP_APERTURE_PX / pixels_per_unit;
        in.aper2 = aper * aper;
        in.modes = modes;
        in.have_from = have_from;
        in.from_x = from_x;
        in.from_y = from_y;
        Walk walk;
        walk_init(&walk, drawing);
        walk.snap = &in;
        walk_model(&walk);
        snap_intersections(&in);
        if ((modes & UCAD_OSNAP_PAR) && shell->osnap_par && have_from) {
            double dx = shell->osnap_par_x;
            double dy = shell->osnap_par_y;
            double len = hypot(dx, dy);
            if (len > 1.0e-12) {
                dx /= len;
                dy /= len;
                double t = (x - from_x) * dx + (y - from_y) * dy;
                snap_consider(&in, from_x + t * dx, from_y + t * dy, UCAD_OSNAP_PAR);
            }
        }
        if (in.best_mode) {
            out->use = 1;
            out->marker = in.best_mode;
            out->x = in.best_x;
            out->y = in.best_y;
            return;
        }
    }
    if (forced) {
        out->use = 0;
        return;
    }
    snap_grid(shell, x, y, out);
}

static int osnap_active_modes(const UcadShell *shell)
{
    if (!shell) {
        return 0;
    }
    if (shell->osnap_override == UCAD_OSNAP_NONE) {
        return 0;
    }
    if (shell->osnap_override > 0) {
        return shell->osnap_override;
    }
    if (shell->osnap_on) {
        return shell->osnap_modes;
    }
    return 0;
}

void ucad_osnap_track(UcadShell *shell, const UcadDrawing *drawing, double pixels_per_unit, double from_x,
                      double from_y, int have_from, double x, double y)
{
    (void)from_x;
    (void)from_y;
    (void)have_from;
    if (!shell) {
        return;
    }
    int modes = osnap_active_modes(shell);
    if (!(modes & UCAD_OSNAP_PAR) || !drawing || !(pixels_per_unit > 0.0) || !isfinite(x) || !isfinite(y)) {
        if (!(modes & UCAD_OSNAP_PAR)) {
            shell->osnap_par = 0;
        }
        return;
    }
    struct SnapIn in;
    memset(&in, 0, sizeof in);
    in.x = x;
    in.y = y;
    double aper = (double)SNAP_APERTURE_PX / pixels_per_unit;
    in.aper2 = aper * aper;
    in.modes = UCAD_OSNAP_PAR;
    in.want_dir = 1;
    in.dir_d2 = 1.0e300;
    Walk walk;
    walk_init(&walk, drawing);
    walk.snap = &in;
    walk_model(&walk);
    if (in.got_dir) {
        shell->osnap_par = 1;
        shell->osnap_par_x = in.dir_x;
        shell->osnap_par_y = in.dir_y;
    }
}

int ucad_drawing_bounds(const UcadDrawing *drawing, double *min_x, double *min_y, double *max_x,
                        double *max_y)
{
    if (!drawing) {
        return 0;
    }
    Walk walk;
    walk_init(&walk, drawing);
    walk.collect = 1;
    walk_model(&walk);
    if (!walk.have) {
        return 0;
    }
    if (min_x) {
        *min_x = walk.min_x;
    }
    if (min_y) {
        *min_y = walk.min_y;
    }
    if (max_x) {
        *max_x = walk.max_x;
    }
    if (max_y) {
        *max_y = walk.max_y;
    }
    return 1;
}

void ucad_drawing_draw(UcadFrame *frame, const UcadView *view, UcadViewport viewport,
                       const UcadDrawing *drawing)
{
    if (!frame || !view || !drawing) {
        return;
    }
    Walk walk;
    walk_init(&walk, drawing);
    walk.frame = frame;
    walk.view = view;
    walk.viewport = viewport;
    walk_model(&walk);
}

void ucad_drawing_fit_view(UcadView *view, const UcadTuning *tune, const UcadDrawing *drawing,
                           float width_px, float height_px)
{
    double min_x = 0.0;
    double min_y = 0.0;
    double max_x = 10.0;
    double max_y = 6.0;
    double x0 = 0.0;
    double y0 = 0.0;
    double x1 = 0.0;
    double y1 = 0.0;
    if (drawing && ucad_drawing_bounds(drawing, &x0, &y0, &x1, &y1)) {
        min_x = x0;
        min_y = y0;
        max_x = x1;
        max_y = y1;
    }
    ucad_view_fit(view, min_x, min_y, max_x, max_y, width_px, height_px, tune);
}
