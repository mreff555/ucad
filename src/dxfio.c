#include "ucad.h"

#include <errno.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Binary DXF sentinel, 22 bytes, including the final NUL. */
static const unsigned char k_sentinel[22] = {
    'A', 'u', 't', 'o', 'C', 'A', 'D', ' ', 'B', 'i', 'n', 'a', 'r', 'y', ' ', 'D', 'X', 'F', '\r', '\n', 0x1A, 0x00};

enum { DXF_VALUE_CAP = 1024 * 1024 };

static const uint64_t k_fnv_offset = 14695981039346656037ull;
static const uint64_t k_fnv_prime = 1099511628211ull;

static void set_msg(char *error, size_t error_n, const char *text)
{
    if (!error || error_n == 0) {
        return;
    }
    snprintf(error, error_n, "%s", text ? text : "");
}

static void set_path_msg(char *error, size_t error_n, const char *prefix, const char *path)
{
    if (!error || error_n == 0) {
        return;
    }
    snprintf(error, error_n, "%s %s", prefix, path ? path : "");
}

static void store_u16_le(unsigned char *p, unsigned value)
{
    p[0] = (unsigned char)value;
    p[1] = (unsigned char)(value >> 8);
}

static void store_u32_le(unsigned char *p, uint32_t value)
{
    p[0] = (unsigned char)value;
    p[1] = (unsigned char)(value >> 8);
    p[2] = (unsigned char)(value >> 16);
    p[3] = (unsigned char)(value >> 24);
}

static void store_u64_le(unsigned char *p, uint64_t value)
{
    for (int i = 0; i < 8; i++) {
        p[i] = (unsigned char)(value >> (8 * i));
    }
}

static void store_f64_le(unsigned char *p, double value)
{
    uint64_t bits = 0;
    memcpy(&bits, &value, sizeof bits);
    store_u64_le(p, bits);
}

static unsigned load_u16_le(const unsigned char *p)
{
    return (unsigned)p[0] | ((unsigned)p[1] << 8);
}

static uint32_t load_u32_le(const unsigned char *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static uint64_t load_u64_le(const unsigned char *p)
{
    uint64_t value = 0;
    for (int i = 0; i < 8; i++) {
        value |= (uint64_t)p[i] << (8 * i);
    }
    return value;
}

static double load_f64_le(const unsigned char *p)
{
    uint64_t bits = load_u64_le(p);
    double value = 0.0;
    memcpy(&value, &bits, sizeof value);
    return value;
}

int ucad_dxf_value_kind(int code)
{
    if (code < 0 || code > 1071) {
        return UCAD_DXF_UNKNOWN;
    }
    if (code <= 9) {
        return UCAD_DXF_STRING;
    }
    if (code <= 59) {
        return UCAD_DXF_DOUBLE;
    }
    if (code <= 79) {
        return UCAD_DXF_INT16;
    }
    if (code <= 89) {
        return UCAD_DXF_STRING;
    }
    if (code <= 99) {
        return UCAD_DXF_INT32;
    }
    if (code <= 109) {
        return UCAD_DXF_STRING;
    }
    if (code <= 149) {
        return UCAD_DXF_DOUBLE;
    }
    if (code <= 159) {
        return UCAD_DXF_STRING;
    }
    if (code <= 169) {
        return UCAD_DXF_INT64;
    }
    if (code <= 179) {
        return UCAD_DXF_INT16;
    }
    if (code <= 209) {
        return UCAD_DXF_STRING;
    }
    if (code <= 239) {
        return UCAD_DXF_DOUBLE;
    }
    if (code <= 269) {
        return UCAD_DXF_STRING;
    }
    /* 270-289, including 280-289, are 16-bit. A one-byte 280 desynchronizes WIPEOUT. */
    if (code <= 289) {
        return UCAD_DXF_INT16;
    }
    if (code <= 299) {
        return UCAD_DXF_BYTE;
    }
    if (code <= 309) {
        return UCAD_DXF_STRING;
    }
    if (code <= 319) {
        return UCAD_DXF_CHUNK;
    }
    if (code <= 369) {
        return UCAD_DXF_STRING;
    }
    if (code <= 389) {
        return UCAD_DXF_INT16;
    }
    if (code <= 399) {
        return UCAD_DXF_STRING;
    }
    if (code <= 409) {
        return UCAD_DXF_INT16;
    }
    if (code <= 419) {
        return UCAD_DXF_STRING;
    }
    if (code <= 429) {
        return UCAD_DXF_INT32;
    }
    if (code <= 439) {
        return UCAD_DXF_STRING;
    }
    if (code <= 459) {
        return UCAD_DXF_INT32;
    }
    if (code <= 469) {
        return UCAD_DXF_DOUBLE;
    }
    if (code <= 481) {
        return UCAD_DXF_STRING;
    }
    if (code == 999) {
        return UCAD_DXF_STRING;
    }
    if (code < 1000) {
        return UCAD_DXF_UNKNOWN;
    }
    if (code == 1004) {
        return UCAD_DXF_CHUNK;
    }
    if (code <= 1009) {
        return UCAD_DXF_STRING;
    }
    if (code <= 1059) {
        return UCAD_DXF_DOUBLE;
    }
    if (code <= 1070) {
        return UCAD_DXF_INT16;
    }
    return UCAD_DXF_INT32;
}

int ucad_dxf_is_binary(const char *path, int *binary)
{
    if (binary) {
        *binary = 0;
    }
    if (!path || !path[0]) {
        return 0;
    }
    FILE *fp = fopen(path, "rb");
    if (!fp) {
        return 0;
    }
    unsigned char head[22];
    size_t got = fread(head, 1, sizeof head, fp);
    fclose(fp);
    if (binary) {
        *binary = got == sizeof head && memcmp(head, k_sentinel, sizeof head) == 0;
    }
    return 1;
}

int ucad_dxf_prepare(FILE *fp, int *binary, int *wide)
{
    if (binary) {
        *binary = 0;
    }
    if (wide) {
        *wide = 1;
    }
    if (!fp) {
        return 0;
    }
    unsigned char head[25];
    size_t got = fread(head, 1, sizeof head, fp);
    size_t data = 0;
    if (got >= 22 && memcmp(head, k_sentinel, 22) == 0) {
        data = 22;
    } else if (got >= 3 && head[0] == 0xEF && head[1] == 0xBB && head[2] == 0xBF) {
        if (got >= 25 && memcmp(head + 3, k_sentinel, 22) == 0) {
            data = 25;
        } else {
            return fseek(fp, 3, SEEK_SET) == 0;
        }
    } else {
        return fseek(fp, 0, SEEK_SET) == 0;
    }
    if (binary) {
        *binary = 1;
    }
    if (fseek(fp, (long)data, SEEK_SET) != 0) {
        return 0;
    }
    unsigned char peek[2];
    size_t n = fread(peek, 1, 2, fp);
    if (n == 2 && wide) {
        *wide = peek[1] == 0;
    }
    return fseek(fp, (long)data, SEEK_SET) == 0;
}

static int read_fully(FILE *fp, void *dst, size_t n)
{
    return fread(dst, 1, n, fp) == n;
}

static int write_fully(FILE *fp, const void *src, size_t n)
{
    return fwrite(src, 1, n, fp) == n;
}

static int read_code(FILE *fp, int wide, int *code)
{
    if (wide) {
        unsigned char b[2];
        size_t n = fread(b, 1, 2, fp);
        if (n == 0) {
            return 0;
        }
        if (n != 2) {
            return -1;
        }
        *code = (int)load_u16_le(b);
        return 1;
    }
    int b = fgetc(fp);
    if (b == EOF) {
        return 0;
    }
    if (b == 255) {
        unsigned char ext[2];
        if (!read_fully(fp, ext, 2)) {
            return -1;
        }
        *code = (int)load_u16_le(ext);
        return 1;
    }
    *code = b;
    return 1;
}

static int append_byte(unsigned char **buf, size_t *len, size_t *cap, int ch)
{
    if (*len >= DXF_VALUE_CAP) {
        return 0;
    }
    if (*len + 1 > *cap) {
        size_t next = *cap ? *cap * 2 : 64;
        if (next < *len + 1) {
            next = *len + 1;
        }
        if (next > DXF_VALUE_CAP) {
            next = DXF_VALUE_CAP;
        }
        if (next < *len + 1) {
            return 0;
        }
        unsigned char *grown = (unsigned char *)realloc(*buf, next);
        if (!grown) {
            return 0;
        }
        *buf = grown;
        *cap = next;
    }
    (*buf)[(*len)++] = (unsigned char)ch;
    return 1;
}

static int read_binary_payload(FILE *fp, int kind, unsigned char **payload, size_t *len, double *real, long long *ival)
{
    *payload = NULL;
    *len = 0;
    *real = 0.0;
    *ival = 0;
    if (kind == UCAD_DXF_STRING) {
        size_t cap = 0;
        for (;;) {
            int ch = fgetc(fp);
            if (ch == EOF) {
                free(*payload);
                *payload = NULL;
                return -1;
            }
            if (ch == 0) {
                return 1;
            }
            if (!append_byte(payload, len, &cap, ch)) {
                free(*payload);
                *payload = NULL;
                return -1;
            }
        }
    }
    if (kind == UCAD_DXF_CHUNK) {
        int n = fgetc(fp);
        if (n == EOF || n < 0) {
            return -1;
        }
        if (n == 0) {
            return 1;
        }
        unsigned char *buf = (unsigned char *)malloc((size_t)n);
        if (!buf || !read_fully(fp, buf, (size_t)n)) {
            free(buf);
            return -1;
        }
        *payload = buf;
        *len = (size_t)n;
        return 1;
    }
    if (kind == UCAD_DXF_DOUBLE) {
        unsigned char b[8];
        if (!read_fully(fp, b, 8)) {
            return -1;
        }
        *real = load_f64_le(b);
        if (!isfinite(*real)) {
            return -1;
        }
        return 1;
    }
    int width = kind == UCAD_DXF_INT16 ? 2 : kind == UCAD_DXF_INT32 ? 4 : kind == UCAD_DXF_INT64 ? 8 : 1;
    if (kind != UCAD_DXF_INT16 && kind != UCAD_DXF_INT32 && kind != UCAD_DXF_INT64 && kind != UCAD_DXF_BYTE) {
        return -1;
    }
    unsigned char b[8];
    if (!read_fully(fp, b, (size_t)width)) {
        return -1;
    }
    if (kind == UCAD_DXF_INT16) {
        unsigned raw = load_u16_le(b);
        *ival = (long long)(int16_t)raw;
    } else if (kind == UCAD_DXF_INT32) {
        uint32_t raw = load_u32_le(b);
        *ival = (long long)(int32_t)raw;
    } else if (kind == UCAD_DXF_INT64) {
        uint64_t raw = load_u64_le(b);
        int64_t signed_bits = 0;
        memcpy(&signed_bits, &raw, sizeof signed_bits);
        *ival = (long long)signed_bits;
    } else {
        *ival = b[0];
    }
    return 1;
}

static int format_binary_text(int kind, const unsigned char *payload, size_t len, double real, long long ival, char *value,
                              size_t value_n)
{
    if (!value || value_n == 0) {
        return 1;
    }
    value[0] = 0;
    if (kind == UCAD_DXF_STRING || kind == UCAD_DXF_CHUNK) {
        if (kind == UCAD_DXF_CHUNK) {
            size_t hex_n = len * 2;
            size_t keep = hex_n;
            if (keep >= value_n) {
                keep = value_n - 1;
            }
            if (keep % 2) {
                keep--;
            }
            static const char *hexd = "0123456789ABCDEF";
            for (size_t i = 0; i < keep; i++) {
                unsigned byte = payload ? payload[i / 2] : 0;
                value[i] = (i % 2 == 0) ? hexd[byte >> 4] : hexd[byte & 0x0F];
            }
            value[keep] = 0;
            return 1;
        }
        size_t keep = len;
        if (keep >= value_n) {
            keep = value_n - 1;
        }
        if (keep && payload) {
            memcpy(value, payload, keep);
        }
        value[keep] = 0;
        return 1;
    }
    int wrote = 0;
    if (kind == UCAD_DXF_DOUBLE) {
        wrote = snprintf(value, value_n, "%.17g", real);
    } else {
        wrote = snprintf(value, value_n, "%lld", ival);
    }
    return wrote >= 0;
}

int ucad_dxf_read_binary_text(FILE *fp, int wide, int *code, char *value, size_t value_n)
{
    int group = 0;
    int rc = read_code(fp, wide, &group);
    if (rc <= 0) {
        return rc;
    }
    int kind = ucad_dxf_value_kind(group);
    if (kind == UCAD_DXF_UNKNOWN) {
        return -1;
    }
    unsigned char *payload = NULL;
    size_t len = 0;
    double real = 0.0;
    long long ival = 0;
    if (read_binary_payload(fp, kind, &payload, &len, &real, &ival) != 1) {
        free(payload);
        return -1;
    }
    if (code) {
        *code = group;
    }
    format_binary_text(kind, payload, len, real, ival, value, value_n);
    free(payload);
    return 1;
}

static int write_code_bytes(FILE *fp, int code)
{
    if (!fp || code < 0 || code > 65535) {
        return 0;
    }
    unsigned char b[2];
    store_u16_le(b, (unsigned)code);
    return write_fully(fp, b, 2);
}

int ucad_dxf_write_code(FILE *fp, int code)
{
    return write_code_bytes(fp, code);
}

int ucad_dxf_write_string(FILE *fp, int code, const char *text)
{
    if (ucad_dxf_value_kind(code) != UCAD_DXF_STRING) {
        return 0;
    }
    if (!write_code_bytes(fp, code)) {
        return 0;
    }
    if (!text) {
        text = "";
    }
    for (const char *scan = text; *scan; scan++) {
        unsigned char ch = (*scan == '\n' || *scan == '\r') ? (unsigned char)' ' : (unsigned char)*scan;
        if (fputc(ch, fp) == EOF) {
            return 0;
        }
    }
    return fputc(0, fp) != EOF;
}

int ucad_dxf_write_int(FILE *fp, int code, long long value)
{
    int kind = ucad_dxf_value_kind(code);
    unsigned char b[8];
    int width = 0;
    if (kind == UCAD_DXF_INT16) {
        if (value < -32768 || value > 32767) {
            return 0;
        }
        store_u16_le(b, (unsigned)(uint16_t)(int16_t)value);
        width = 2;
    } else if (kind == UCAD_DXF_INT32) {
        if (value < (-2147483647LL - 1) || value > 2147483647LL) {
            return 0;
        }
        store_u32_le(b, (uint32_t)(int32_t)value);
        width = 4;
    } else if (kind == UCAD_DXF_INT64) {
        uint64_t bits = 0;
        memcpy(&bits, &value, sizeof bits);
        store_u64_le(b, bits);
        width = 8;
    } else if (kind == UCAD_DXF_BYTE) {
        if (value < 0 || value > 255) {
            return 0;
        }
        b[0] = (unsigned char)value;
        width = 1;
    } else {
        return 0;
    }
    if (!write_code_bytes(fp, code)) {
        return 0;
    }
    return write_fully(fp, b, (size_t)width);
}

int ucad_dxf_write_real(FILE *fp, int code, double value)
{
    if (ucad_dxf_value_kind(code) != UCAD_DXF_DOUBLE || !isfinite(value)) {
        return 0;
    }
    unsigned char b[8];
    store_f64_le(b, value);
    if (!write_code_bytes(fp, code)) {
        return 0;
    }
    return write_fully(fp, b, 8);
}

static int read_ascii_line(FILE *fp, unsigned char **buf, size_t *len)
{
    *buf = NULL;
    *len = 0;
    size_t cap = 0;
    int any = 0;
    for (;;) {
        int ch = fgetc(fp);
        if (ch == EOF) {
            if (!any) {
                free(*buf);
                *buf = NULL;
                *len = 0;
                return 0;
            }
            break;
        }
        any = 1;
        if (ch == '\n') {
            break;
        }
        if (!append_byte(buf, len, &cap, ch)) {
            free(*buf);
            *buf = NULL;
            return -1;
        }
    }
    if (*len > 0 && (*buf)[*len - 1] == '\r') {
        (*len)--;
    }
    return 1;
}

static int parse_i64(const unsigned char *text, size_t n, long long *out)
{
    if (!text || n >= 128) {
        return 0;
    }
    char tmp[128];
    memcpy(tmp, text, n);
    tmp[n] = 0;
    char *p = tmp;
    while (*p == ' ' || *p == '\t') {
        p++;
    }
    if (!*p) {
        return 0;
    }
    errno = 0;
    char *end = NULL;
    long long value = strtoll(p, &end, 10);
    if (end == p || errno == ERANGE) {
        return 0;
    }
    while (*end == ' ' || *end == '\t') {
        end++;
    }
    if (*end) {
        return 0;
    }
    *out = value;
    return 1;
}

static int parse_f64(const unsigned char *text, size_t n, double *out)
{
    if (!text || n >= 128) {
        return 0;
    }
    char tmp[128];
    memcpy(tmp, text, n);
    tmp[n] = 0;
    char *p = tmp;
    while (*p == ' ' || *p == '\t') {
        p++;
    }
    if (!*p) {
        return 0;
    }
    errno = 0;
    char *end = NULL;
    double value = strtod(p, &end);
    if (end == p || errno == ERANGE || !isfinite(value)) {
        return 0;
    }
    while (*end == ' ' || *end == '\t') {
        end++;
    }
    if (*end) {
        return 0;
    }
    *out = value;
    return 1;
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

static int parse_chunk(const unsigned char *text, size_t n, unsigned char **out, size_t *out_n)
{
    *out = NULL;
    *out_n = 0;
    if (n == 0) {
        return 1;
    }
    if (n % 2 || n / 2 > 255) {
        return 0;
    }
    unsigned char *buf = (unsigned char *)malloc(n / 2);
    if (!buf) {
        return 0;
    }
    for (size_t i = 0; i < n; i += 2) {
        int hi = hex_nibble(text[i]);
        int lo = hex_nibble(text[i + 1]);
        if (hi < 0 || lo < 0) {
            free(buf);
            return 0;
        }
        buf[i / 2] = (unsigned char)((hi << 4) | lo);
    }
    *out = buf;
    *out_n = n / 2;
    return 1;
}

static int range_ok(int kind, long long value)
{
    if (kind == UCAD_DXF_INT16) {
        return value >= -32768 && value <= 32767;
    }
    if (kind == UCAD_DXF_INT32) {
        return value >= (-2147483647LL - 1) && value <= 2147483647LL;
    }
    if (kind == UCAD_DXF_INT64) {
        return 1;
    }
    if (kind == UCAD_DXF_BYTE) {
        return value >= 0 && value <= 255;
    }
    return 0;
}

static int read_ascii_pair_full(FILE *fp, int *code, int *kind, unsigned char **payload, size_t *len, double *real,
                                long long *ival)
{
    unsigned char *cline = NULL;
    size_t clen = 0;
    int rc = read_ascii_line(fp, &cline, &clen);
    if (rc <= 0) {
        return rc;
    }
    while (clen > 0 && (cline[clen - 1] == ' ' || cline[clen - 1] == '\t')) {
        clen--;
    }
    long long group = 0;
    if (!parse_i64(cline, clen, &group) || group < 0 || group > 1071) {
        free(cline);
        return -1;
    }
    free(cline);
    int group_kind = ucad_dxf_value_kind((int)group);
    if (group_kind == UCAD_DXF_UNKNOWN) {
        return -1;
    }
    unsigned char *line = NULL;
    size_t line_n = 0;
    rc = read_ascii_line(fp, &line, &line_n);
    if (rc <= 0) {
        free(line);
        return -1;
    }
    *code = (int)group;
    *kind = group_kind;
    *payload = NULL;
    *len = 0;
    *real = 0.0;
    *ival = 0;
    if (group_kind == UCAD_DXF_STRING) {
        *payload = line;
        *len = line_n;
        return 1;
    }
    if (group_kind == UCAD_DXF_CHUNK) {
        int ok = parse_chunk(line, line_n, payload, len);
        free(line);
        return ok ? 1 : -1;
    }
    if (group_kind == UCAD_DXF_DOUBLE) {
        int ok = parse_f64(line, line_n, real);
        free(line);
        return ok ? 1 : -1;
    }
    long long value = 0;
    int ok = parse_i64(line, line_n, &value) && range_ok(group_kind, value);
    free(line);
    if (!ok) {
        return -1;
    }
    *ival = value;
    return 1;
}

static void fnv_bytes(uint64_t *hash, const unsigned char *bytes, size_t n)
{
    for (size_t i = 0; i < n; i++) {
        *hash ^= bytes[i];
        *hash *= k_fnv_prime;
    }
}

static void hash_pair(uint64_t *hash, int code, int kind, const unsigned char *payload, size_t len, double real, long long ival)
{
    unsigned char codeb[4];
    store_u32_le(codeb, (uint32_t)code);
    fnv_bytes(hash, codeb, 4);
    unsigned char tag = (unsigned char)kind;
    fnv_bytes(hash, &tag, 1);
    if (kind == UCAD_DXF_STRING || kind == UCAD_DXF_CHUNK) {
        if (len && payload) {
            fnv_bytes(hash, payload, len);
        }
        return;
    }
    unsigned char bits[8];
    int width = 0;
    if (kind == UCAD_DXF_DOUBLE) {
        store_f64_le(bits, real);
        width = 8;
    } else if (kind == UCAD_DXF_INT16) {
        store_u16_le(bits, (unsigned)(uint16_t)(int16_t)ival);
        width = 2;
    } else if (kind == UCAD_DXF_INT32) {
        store_u32_le(bits, (uint32_t)(int32_t)ival);
        width = 4;
    } else if (kind == UCAD_DXF_INT64) {
        int64_t signed_bits = (int64_t)ival;
        uint64_t raw = 0;
        memcpy(&raw, &signed_bits, sizeof raw);
        store_u64_le(bits, raw);
        width = 8;
    } else if (kind == UCAD_DXF_BYTE) {
        bits[0] = (unsigned char)ival;
        width = 1;
    }
    if (width) {
        fnv_bytes(hash, bits, (size_t)width);
    }
}

static int write_ascii_pair(FILE *fp, int code, int kind, const unsigned char *payload, size_t len, double real, long long ival)
{
    if (fprintf(fp, "%d\n", code) < 0) {
        return 0;
    }
    if (kind == UCAD_DXF_STRING) {
        for (size_t i = 0; i < len; i++) {
            unsigned char ch = payload ? payload[i] : 0;
            if (ch == '\n' || ch == '\r' || ch == 0) {
                return 0;
            }
        }
        if (len && !write_fully(fp, payload, len)) {
            return 0;
        }
        return fputc('\n', fp) != EOF;
    }
    if (kind == UCAD_DXF_CHUNK) {
        static const char *hexd = "0123456789ABCDEF";
        for (size_t i = 0; i < len; i++) {
            unsigned char ch = payload[i];
            if (fputc(hexd[ch >> 4], fp) == EOF || fputc(hexd[ch & 0x0F], fp) == EOF) {
                return 0;
            }
        }
        return fputc('\n', fp) != EOF;
    }
    if (kind == UCAD_DXF_DOUBLE) {
        return fprintf(fp, "%.17g\n", real) > 0;
    }
    return fprintf(fp, "%lld\n", ival) > 0;
}

static int write_binary_pair(FILE *fp, int code, int kind, const unsigned char *payload, size_t len, double real, long long ival)
{
    if (kind == UCAD_DXF_STRING) {
        for (size_t i = 0; i < len; i++) {
            if (payload && payload[i] == 0) {
                return 0;
            }
        }
        if (!write_code_bytes(fp, code)) {
            return 0;
        }
        if (len && !write_fully(fp, payload, len)) {
            return 0;
        }
        return fputc(0, fp) != EOF;
    }
    if (kind == UCAD_DXF_CHUNK) {
        if (len > 255 || !write_code_bytes(fp, code) || fputc((int)len, fp) == EOF) {
            return 0;
        }
        return len == 0 || write_fully(fp, payload, len);
    }
    if (kind == UCAD_DXF_DOUBLE) {
        return ucad_dxf_write_real(fp, code, real);
    }
    return ucad_dxf_write_int(fp, code, ival);
}

static int read_one(FILE *fp, int binary, int wide, int *code, int *kind, unsigned char **payload, size_t *len, double *real,
                    long long *ival)
{
    if (!binary) {
        return read_ascii_pair_full(fp, code, kind, payload, len, real, ival);
    }
    int group = 0;
    int rc = read_code(fp, wide, &group);
    if (rc <= 0) {
        return rc;
    }
    int group_kind = ucad_dxf_value_kind(group);
    if (group_kind == UCAD_DXF_UNKNOWN) {
        return -1;
    }
    unsigned char *bytes = NULL;
    size_t nbytes = 0;
    double number = 0.0;
    long long ivalue = 0;
    if (read_binary_payload(fp, group_kind, &bytes, &nbytes, &number, &ivalue) != 1) {
        free(bytes);
        return -1;
    }
    *code = group;
    *kind = group_kind;
    *payload = bytes;
    *len = nbytes;
    *real = number;
    *ival = ivalue;
    return 1;
}

static int transduce(FILE *in, FILE *out, int in_binary, int in_wide, int to_binary, uint64_t *hash, int *comments)
{
    *hash = k_fnv_offset;
    if (comments) {
        *comments = 0;
    }
    for (;;) {
        int code = 0;
        int kind = 0;
        unsigned char *payload = NULL;
        size_t len = 0;
        double real = 0.0;
        long long ival = 0;
        int rc = read_one(in, in_binary, in_wide, &code, &kind, &payload, &len, &real, &ival);
        if (rc == 0) {
            return 1;
        }
        if (rc < 0) {
            free(payload);
            return 0;
        }
        if (code == 999) {
            if (comments) {
                (*comments)++;
            }
            free(payload);
            continue;
        }
        hash_pair(hash, code, kind, payload, len, real, ival);
        int wrote = 1;
        if (out) {
            wrote = to_binary ? write_binary_pair(out, code, kind, payload, len, real, ival)
                              : write_ascii_pair(out, code, kind, payload, len, real, ival);
        }
        free(payload);
        if (!wrote) {
            return -1;
        }
    }
}

static int hash_path(const char *path, uint64_t *hash)
{
    FILE *fp = fopen(path, "rb");
    if (!fp) {
        return 0;
    }
    int binary = 0;
    int wide = 1;
    if (!ucad_dxf_prepare(fp, &binary, &wide)) {
        fclose(fp);
        return 0;
    }
    int ok = transduce(fp, NULL, binary, wide, 0, hash, NULL);
    fclose(fp);
    return ok;
}

int ucad_dxf_convert(const char *src, const char *dst, int to_binary, int check, int *comments, char *error, size_t error_n)
{
    if (comments) {
        *comments = 0;
    }
    if (!src || !src[0]) {
        set_path_msg(error, error_n, "Cannot open", src ? src : "");
        return 0;
    }
    if (!dst || !dst[0]) {
        set_path_msg(error, error_n, "Cannot write", dst ? dst : "");
        return 0;
    }
    size_t dst_n = strlen(dst);
    char *tmp = (char *)malloc(dst_n + 5);
    char *chk = (char *)malloc(dst_n + 5);
    if (!tmp || !chk) {
        free(tmp);
        free(chk);
        set_path_msg(error, error_n, "Cannot write", dst);
        return 0;
    }
    memcpy(tmp, dst, dst_n);
    memcpy(tmp + dst_n, ".tmp", 5);
    memcpy(chk, dst, dst_n);
    memcpy(chk + dst_n, ".chk", 5);

    FILE *in = fopen(src, "rb");
    if (!in) {
        free(tmp);
        free(chk);
        set_path_msg(error, error_n, "Cannot open", src);
        return 0;
    }
    int binary = 0;
    int wide = 1;
    if (!ucad_dxf_prepare(in, &binary, &wide)) {
        fclose(in);
        free(tmp);
        free(chk);
        set_msg(error, error_n, "Cannot read DXF");
        return 0;
    }
    FILE *out = fopen(tmp, "wb");
    if (!out) {
        fclose(in);
        free(tmp);
        free(chk);
        set_path_msg(error, error_n, "Cannot write", dst);
        return 0;
    }
    if (to_binary && !write_fully(out, k_sentinel, sizeof k_sentinel)) {
        fclose(in);
        fclose(out);
        remove(tmp);
        free(tmp);
        free(chk);
        set_path_msg(error, error_n, "Cannot write", dst);
        return 0;
    }
    uint64_t src_hash = 0;
    int omitted = 0;
    int flowed = transduce(in, out, binary, wide, to_binary ? 1 : 0, &src_hash, &omitted);
    int in_closed = fclose(in) == 0;
    int out_closed = fclose(out) == 0;
    if (flowed < 0 || !out_closed) {
        remove(tmp);
        free(tmp);
        free(chk);
        set_path_msg(error, error_n, "Cannot write", dst);
        return 0;
    }
    if (flowed == 0 || !in_closed) {
        remove(tmp);
        free(tmp);
        free(chk);
        set_msg(error, error_n, "Cannot read DXF");
        return 0;
    }
    uint64_t dst_hash = 0;
    if (!hash_path(tmp, &dst_hash)) {
        remove(tmp);
        free(tmp);
        free(chk);
        set_msg(error, error_n, "Cannot read DXF");
        return 0;
    }
    if (dst_hash != src_hash) {
        remove(tmp);
        free(tmp);
        free(chk);
        set_msg(error, error_n, "Checksum differs");
        return 0;
    }
    if (check) {
        char nested[512];
        int nested_ok = ucad_dxf_convert(tmp, chk, to_binary ? 0 : 1, 0, NULL, nested, sizeof nested);
        uint64_t back_hash = 0;
        if (!nested_ok || !hash_path(chk, &back_hash) || back_hash != src_hash) {
            remove(chk);
            remove(tmp);
            free(tmp);
            free(chk);
            if (nested_ok) {
                set_msg(error, error_n, "Checksum differs");
            } else if (nested[0]) {
                set_msg(error, error_n, nested);
            } else {
                set_msg(error, error_n, "Checksum differs");
            }
            return 0;
        }
        remove(chk);
    }
#if defined(_WIN32)
    remove(dst);
#endif
    if (rename(tmp, dst) != 0) {
        remove(tmp);
        free(tmp);
        free(chk);
        set_path_msg(error, error_n, "Cannot write", dst);
        return 0;
    }
    free(tmp);
    free(chk);
    if (comments) {
        *comments = omitted;
    }
    if (error && error_n) {
        error[0] = 0;
    }
    return 1;
}
