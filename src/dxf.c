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
    drawing->modified = 1;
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
            if (next == 'P' || next == 'p' || next == '~') {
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
    return !in->oom;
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

static int open_ascii(FILE *fp, char *error, size_t error_n)
{
    unsigned char head[24];
    size_t got = fread(head, 1, 22, fp);
    size_t start = 0;
    if (got >= 3 && head[0] == 0xEF && head[1] == 0xBB && head[2] == 0xBF) {
        start = 3;
    }
    if (got >= start + 18 && memcmp(head + start, "AutoCAD Binary DXF", 18) == 0) {
        if (error && error_n) {
            snprintf(error, error_n, "Binary DXF is not supported");
        }
        return 0;
    }
    if (fseek(fp, (long)start, SEEK_SET) != 0) {
        if (error && error_n) {
            snprintf(error, error_n, "Not a DXF file");
        }
        return 0;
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
    if (!open_ascii(fp, error, error_n)) {
        fclose(fp);
        return 0;
    }
    UcadDrawing next;
    ucad_drawing_init(&next);
    DxfIn in;
    memset(&in, 0, sizeof in);
    in.fp = fp;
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
    float ax = floorf((float)sx0) + 0.5f;
    float ay = floorf((float)sy0) + 0.5f;
    float bx = floorf((float)sx1) + 0.5f;
    float by = floorf((float)sy1) + 0.5f;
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
    paint_thick(walk, ax, ay, bx, by, walk->weight_px, color);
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
    if (!drawing || !drawing->lwdisplay) {
        return 0.0f;
    }
    if (weight == 0) {
        return 0.0f;
    }
    int value = weight;
    if (value < 0) {
        value = 25;
    }
    double pixels = ((double)value / 100.0) * 96.0 / 25.4;
    if (pixels < 1.25) {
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

static void emit_text(Walk *walk, const UcadEntity *entity, UcadColor color)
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
    if (entity->kind == UCAD_ENT_LINE) {
        double ax = 0.0;
        double ay = 0.0;
        double bx = 0.0;
        double by = 0.0;
        map_ocs(entity, entity->x, entity->y, entity->z, &ax, &ay);
        map_ocs(entity, entity->x2, entity->y2, entity->z2, &bx, &by);
        if (walk->snap) {
            snap_local_segment(walk->snap, walk->xf, ax, ay, bx, by);
        } else {
            stroke(walk, ax, ay, bx, by, color);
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
                emit_poly_mixed(walk, entity, color);
            }
            return;
        }
        Xform saved_poly = push_ocs(walk, entity, poly_z);
        if (walk->snap) {
            snap_geometry(walk, entity);
        } else {
            emit_poly(walk, entity, color);
        }
        walk->xf = saved_poly;
        return;
    }
    if (entity->kind == UCAD_ENT_XLINE || entity->kind == UCAD_ENT_RAY) {
        if (walk->snap) {
            snap_geometry(walk, entity);
        } else {
            emit_infinite(walk, entity, entity->kind == UCAD_ENT_RAY, color);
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
            stroke(walk, entity->x, entity->y, entity->x, entity->y, color);
            walk->xf = saved_ocs;
            return;
        }
        tess_curve(walk, entity->x, entity->y, radius, 0.0, 0.0, radius, 0.0, k_pi * 2.0, color);
    } else if (entity->kind == UCAD_ENT_ARC) {
        double radius = entity->u0;
        if (!(radius > 0.0)) {
            stroke(walk, entity->x, entity->y, entity->x, entity->y, color);
            walk->xf = saved_ocs;
            return;
        }
        double t0 = entity->u1 * (k_pi / 180.0);
        double t1 = entity->u2 * (k_pi / 180.0);
        if (t1 <= t0) {
            t1 += k_pi * 2.0;
        }
        tess_curve(walk, entity->x, entity->y, radius, 0.0, 0.0, radius, t0, t1, color);
    } else if (entity->kind == UCAD_ENT_ELLIPSE) {
        double mx = entity->x2;
        double my = entity->y2;
        if (hypot(mx, my) < 1.0e-12) {
            stroke(walk, entity->x, entity->y, entity->x, entity->y, color);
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
        tess_curve(walk, entity->x, entity->y, mx, my, -my * ratio, mx * ratio, t0, t1, color);
    } else if (entity->kind == UCAD_ENT_TEXT || entity->kind == UCAD_ENT_TOLERANCE) {
        emit_text(walk, entity, color);
    } else if (entity->kind == UCAD_ENT_SPLINE) {
        emit_spline(walk, entity, color);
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
};

static int mode_rank(int mode)
{
    switch (mode) {
    case UCAD_OSNAP_END:
        return 0;
    case UCAD_OSNAP_MID:
        return 1;
    case UCAD_OSNAP_CEN:
        return 2;
    case UCAD_OSNAP_NOD:
        return 3;
    case UCAD_OSNAP_QUA:
        return 4;
    case UCAD_OSNAP_INT:
        return 5;
    case UCAD_OSNAP_PER:
        return 6;
    case UCAD_OSNAP_NEA:
        return 7;
    default:
        return 8;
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

static void snap_world_segment(struct SnapIn *in, double x0, double y0, double x1, double y1, int analytic)
{
    if (!box_hits(in, x0, y0, x1, y1)) {
        return;
    }
    if (analytic) {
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
                    snap_local_segment(in, xf, ax, ay, bx, by);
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
                snap_local_segment(in, xf, ax, ay, bx, by);
            }
        }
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
