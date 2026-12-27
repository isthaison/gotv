#include "font_builder.h"

#include "engine.h"

#include <errno.h>
#include <string.h>

#ifdef G_OS_WIN32
#include <windows.h>
#endif

#define FONT_ERROR (gtv_font_builder_error_quark())
#define FONT_FAIL(code, ...) g_set_error(error, FONT_ERROR, code, __VA_ARGS__)
#define MAX_FONT_SIZE (128u * 1024u * 1024u)

enum {
    FONT_ERR_INVALID = 1,
    FONT_ERR_IO,
    FONT_ERR_UNSUPPORTED,
    FONT_ERR_CONVERSION,
    FONT_ERR_CONFLICT
};

typedef struct {
    guint32 tag;
    guint32 checksum;
    guint32 offset;
    guint32 length;
    GBytes *replacement;
} FontTable;

typedef struct {
    GBytes *bytes;
    GPtrArray *tables;
    guint32 scaler;
} Sfnt;

typedef struct {
    guint32 codepoint;
    guint16 glyph;
} CmapPair;

typedef struct {
    guint16 platform;
    guint16 encoding;
    guint32 data_offset;
} CmapVariation;

typedef struct {
    GPtrArray *features;
    gint required;
} LangSysData;

typedef struct {
    guint32 tag;
    LangSysData *default_lang;
    GPtrArray *languages;
} ScriptData;

typedef struct {
    guint32 tag;
    GBytes *table;
} FeatureData;

typedef struct {
    GBytes *table;
} LookupData;

typedef struct {
    guint32 tag;
    LangSysData *lang;
} LangEntry;

typedef struct {
    GArray *glyphs;
    guint16 replacement;
} LigatureRule;

static GQuark
gtv_font_builder_error_quark(void)
{
    return g_quark_from_static_string("gtv-font-builder-error");
}

static guint16
u16(const guint8 *p)
{
    return ((guint16)p[0] << 8) | p[1];
}

static guint32
u32(const guint8 *p)
{
    return ((guint32)p[0] << 24) | ((guint32)p[1] << 16) |
           ((guint32)p[2] << 8) | p[3];
}

static void
put16(guint8 *p, guint16 value)
{
    p[0] = (guint8)(value >> 8);
    p[1] = (guint8)value;
}

static void
put32(guint8 *p, guint32 value)
{
    p[0] = (guint8)(value >> 24);
    p[1] = (guint8)(value >> 16);
    p[2] = (guint8)(value >> 8);
    p[3] = (guint8)value;
}

static gboolean
range_ok(gsize size, guint64 offset, guint64 length)
{
    return offset <= size && length <= size - (gsize)offset;
}

static guint32
tag4(const gchar text[4])
{
    return ((guint32)(guint8)text[0] << 24) |
           ((guint32)(guint8)text[1] << 16) |
           ((guint32)(guint8)text[2] << 8) | (guint8)text[3];
}

static guint32
checksum(const guint8 *bytes, gsize length)
{
    guint32 sum = 0;
    for (gsize i = 0; i < length; i += 4) {
        guint32 word = 0;
        for (guint j = 0; j < 4 && i + j < length; ++j)
            word |= (guint32)bytes[i + j] << (24 - 8 * j);
        sum += word;
    }
    return sum;
}

static void
font_table_free(gpointer data)
{
    FontTable *table = data;
    if (table->replacement)
        g_bytes_unref(table->replacement);
    g_free(table);
}

static void
sfnt_clear(Sfnt *font)
{
    if (font->tables)
        g_ptr_array_unref(font->tables);
    if (font->bytes)
        g_bytes_unref(font->bytes);
    memset(font, 0, sizeof(*font));
}

static FontTable *
sfnt_table(const Sfnt *font, guint32 tag)
{
    for (guint i = 0; i < font->tables->len; ++i) {
        FontTable *table = g_ptr_array_index(font->tables, i);
        if (table->tag == tag)
            return table;
    }
    return NULL;
}

static const guint8 *
table_data(const Sfnt *font, FontTable *table, gsize *length)
{
    gsize size;
    const guint8 *data = g_bytes_get_data(font->bytes, &size);
    if (!table || !range_ok(size, table->offset, table->length))
        return NULL;
    if (length)
        *length = table->length;
    return data + table->offset;
}

static gboolean
sfnt_parse(GBytes *bytes, Sfnt *font, GError **error)
{
    gsize size;
    const guint8 *data = g_bytes_get_data(bytes, &size);
    memset(font, 0, sizeof(*font));
    if (size < 12 || size > MAX_FONT_SIZE) {
        FONT_FAIL(FONT_ERR_INVALID, "OpenType font has an invalid size.");
        return FALSE;
    }
    guint16 count = u16(data + 4);
    if (!count || count > 4096 || !range_ok(size, 12, (guint64)count * 16)) {
        FONT_FAIL(FONT_ERR_INVALID, "OpenType table directory is invalid.");
        return FALSE;
    }
    font->bytes = g_bytes_ref(bytes);
    font->scaler = u32(data);
    if (font->scaler != 0x00010000 && font->scaler != tag4("OTTO") &&
        font->scaler != tag4("true") && font->scaler != tag4("typ1")) {
        sfnt_clear(font);
        FONT_FAIL(FONT_ERR_INVALID, "File signature is not a supported OpenType font.");
        return FALSE;
    }
    font->tables = g_ptr_array_new_with_free_func(font_table_free);
    for (guint i = 0; i < count; ++i) {
        const guint8 *record = data + 12 + i * 16;
        FontTable *table = g_new0(FontTable, 1);
        table->tag = u32(record);
        table->checksum = u32(record + 4);
        table->offset = u32(record + 8);
        table->length = u32(record + 12);
        if (!range_ok(size, table->offset, table->length)) {
            g_free(table);
            sfnt_clear(font);
            FONT_FAIL(FONT_ERR_INVALID, "OpenType table is outside the file.");
            return FALSE;
        }
        for (guint j = 0; j < font->tables->len; ++j) {
            FontTable *prior = g_ptr_array_index(font->tables, j);
            if (prior->tag == table->tag) {
                g_free(table);
                sfnt_clear(font);
                FONT_FAIL(FONT_ERR_INVALID, "OpenType font has duplicate tables.");
                return FALSE;
            }
        }
        g_ptr_array_add(font->tables, table);
    }
    return TRUE;
}

static gint
table_compare(gconstpointer a, gconstpointer b)
{
    const FontTable *ta = *(FontTable * const *)a;
    const FontTable *tb = *(FontTable * const *)b;
    return ta->tag < tb->tag ? -1 : ta->tag > tb->tag;
}

static GBytes *
sfnt_build(Sfnt *font, GError **error)
{
    if (font->tables->len > G_MAXUINT16) {
        FONT_FAIL(FONT_ERR_INVALID, "Too many OpenType tables.");
        return NULL;
    }
    g_ptr_array_sort(font->tables, table_compare);
    guint16 count = (guint16)font->tables->len;
    guint32 offset = 12u + (guint32)count * 16u;
    GPtrArray *payloads = g_ptr_array_new_with_free_func((GDestroyNotify)g_bytes_unref);
    guint8 *header = g_malloc0(12u + (gsize)count * 16u);
    put32(header, font->scaler);
    put16(header + 4, count);
    guint max_pow = 1, selector = 0;
    while ((max_pow << 1) <= count) {
        max_pow <<= 1;
        ++selector;
    }
    put16(header + 6, (guint16)(max_pow * 16));
    put16(header + 8, (guint16)selector);
    put16(header + 10, (guint16)(count * 16 - max_pow * 16));

    for (guint i = 0; i < count; ++i) {
        FontTable *table = g_ptr_array_index(font->tables, i);
        GBytes *source = table->replacement;
        if (!source) {
            gsize full_size;
            const guint8 *full = g_bytes_get_data(font->bytes, &full_size);
            if (!range_ok(full_size, table->offset, table->length)) {
                g_ptr_array_unref(payloads);
                g_free(header);
                FONT_FAIL(FONT_ERR_INVALID, "OpenType source table became invalid.");
                return NULL;
            }
            source = g_bytes_new(full + table->offset, table->length);
        } else {
            g_bytes_ref(source);
        }
        gsize length;
        const guint8 *payload = g_bytes_get_data(source, &length);
        if (table->tag == tag4("head") && length >= 12) {
            GByteArray *head_copy = g_byte_array_sized_new((guint)length);
            g_byte_array_append(head_copy, payload, (guint)length);
            put32(head_copy->data + 8, 0);
            g_bytes_unref(source);
            source = g_byte_array_free_to_bytes(head_copy);
            payload = g_bytes_get_data(source, &length);
        }
        if (length > G_MAXUINT32 || offset > G_MAXUINT32 - length) {
            g_bytes_unref(source);
            g_ptr_array_unref(payloads);
            g_free(header);
            FONT_FAIL(FONT_ERR_INVALID, "OpenType font exceeds the format size limit.");
            return NULL;
        }
        guint8 *record = header + 12 + i * 16;
        put32(record, table->tag);
        put32(record + 4, checksum(payload, length));
        put32(record + 8, offset);
        put32(record + 12, (guint32)length);
        table->offset = offset;
        table->length = (guint32)length;
        offset += (guint32)((length + 3u) & ~3u);
        g_ptr_array_add(payloads, source);
    }
    if (offset > MAX_FONT_SIZE) {
        g_ptr_array_unref(payloads);
        g_free(header);
        FONT_FAIL(FONT_ERR_INVALID, "Built font exceeds the supported size limit.");
        return NULL;
    }
    GByteArray *output = g_byte_array_sized_new(offset);
    g_byte_array_append(output, header, 12u + (guint)count * 16u);
    g_free(header);
    for (guint i = 0; i < count; ++i) {
        GBytes *payload_bytes = g_ptr_array_index(payloads, i);
        gsize length;
        const guint8 *payload = g_bytes_get_data(payload_bytes, &length);
        g_byte_array_append(output, payload, (guint)length);
        guint pad = (4u - (guint)(length & 3u)) & 3u;
        static const guint8 zero[3] = {0, 0, 0};
        if (pad)
            g_byte_array_append(output, zero, pad);
    }
    g_ptr_array_unref(payloads);

    FontTable *head = sfnt_table(font, tag4("head"));
    if (head) {
        gsize file_size;
        guint8 *built = output->data;
        guint16 built_count = u16(built + 4);
        for (guint i = 0; i < built_count; ++i) {
            guint8 *record = built + 12 + i * 16;
            if (u32(record) == tag4("head")) {
                guint32 head_offset = u32(record + 8);
                if (u32(record + 12) >= 12) {
                    put32(built + head_offset + 8, 0);
                    file_size = output->len;
                    put32(built + head_offset + 8,
                          0xB1B0AFBAu - checksum(built, file_size));
                }
                break;
            }
        }
    }
    return g_byte_array_free_to_bytes(output);
}

static void
sfnt_set_table(Sfnt *font, guint32 tag, GBytes *bytes)
{
    FontTable *table = sfnt_table(font, tag);
    if (!table) {
        table = g_new0(FontTable, 1);
        table->tag = tag;
        g_ptr_array_add(font->tables, table);
    }
    if (table->replacement)
        g_bytes_unref(table->replacement);
    table->replacement = g_bytes_ref(bytes);
}

static GBytes *
read_file_bytes(const gchar *path, GError **error)
{
    gchar *contents = NULL;
    gsize length = 0;
    if (!path || !g_file_get_contents(path, &contents, &length, error))
        return NULL;
    if (length > MAX_FONT_SIZE) {
        g_free(contents);
        FONT_FAIL(FONT_ERR_INVALID, "Font file exceeds the supported size limit.");
        return NULL;
    }
    return g_bytes_new_take(contents, length);
}

static gboolean
decode_name(const guint8 *bytes, guint length, gchar **out)
{
    if (length & 1)
        return FALSE;
    gunichar2 *wide = g_new(gunichar2, length / 2 + 1);
    for (guint i = 0; i < length / 2; ++i)
        wide[i] = u16(bytes + i * 2);
    wide[length / 2] = 0;
    *out = g_utf16_to_utf8(wide, (glong)(length / 2), NULL, NULL, NULL);
    g_free(wide);
    return *out != NULL;
}

static gchar *
name_value(const Sfnt *font, guint16 wanted_id, GError **error)
{
    FontTable *table = sfnt_table(font, tag4("name"));
    gsize length;
    const guint8 *data = table_data(font, table, &length);
    if (!data || length < 6) {
        FONT_FAIL(FONT_ERR_INVALID, "Font has no valid name table.");
        return NULL;
    }
    guint16 count = u16(data + 2), storage = u16(data + 4);
    if (!range_ok(length, 6, (guint64)count * 12) || storage > length) {
        FONT_FAIL(FONT_ERR_INVALID, "Font name records are invalid.");
        return NULL;
    }
    gint best_priority = G_MAXINT;
    gchar *best = NULL;
    for (guint i = 0; i < count; ++i) {
        const guint8 *r = data + 6 + i * 12;
        if (u16(r + 6) != wanted_id)
            continue;
        guint16 platform = u16(r), lang = u16(r + 4);
        guint16 n = u16(r + 8), off = u16(r + 10);
        if (platform != 0 && platform != 3)
            continue;
        if (!range_ok(length, (guint64)storage + off, n))
            continue;
        gchar *decoded = NULL;
        if (!decode_name(data + storage + off, n, &decoded) ||
            !g_utf8_validate(decoded, -1, NULL)) {
            g_free(decoded);
            continue;
        }
        gint priority = ((platform == 0 || platform == 3) ? 0 : 1) * 2 +
                        (lang == 0x0409 ? 0 : 1);
        if (!best || priority < best_priority) {
            g_free(best);
            best = decoded;
            best_priority = priority;
        } else {
            g_free(decoded);
        }
    }
    if (!best || !*g_strstrip(best)) {
        g_free(best);
        FONT_FAIL(FONT_ERR_INVALID, "Font is missing a Unicode family name.");
        return NULL;
    }
    return best;
}

static gchar *
font_style(const Sfnt *font)
{
    GError *error = NULL;
    gchar *style = name_value(font, 17, &error);
    g_clear_error(&error);
    if (style)
        return style;
    style = name_value(font, 2, &error);
    g_clear_error(&error);
    return style ? style : g_strdup("Regular");
}

static gchar *
font_family(const Sfnt *font, GError **error)
{
    GError *local = NULL;
    gchar *family = name_value(font, 16, &local);
    g_clear_error(&local);
    if (family)
        return family;
    return name_value(font, 1, error);
}

static gint
charset_for_family(const gchar *family)
{
    static const gchar *suffixes[] = {"-TCVN3", "-VNI", "-VIQR"};
    for (gint i = 0; i < 3; ++i)
        if (g_str_has_suffix(family, suffixes[i]))
            return i + 1;
    return 0;
}

static const gchar *const VIETNAMESE_GROUPS[] = {
    "aáàảãạ", "ăắằẳẵặ", "âấầẩẫậ", "eéèẻẽẹ", "êếềểễệ",
    "iíìỉĩị", "oóòỏõọ", "ôốồổỗộ", "ơớờởỡợ", "uúùủũụ",
    "ưứừửữự", "yýỳỷỹỵ", "AÁÀẢÃẠ", "ĂẮẰẲẴẶ", "ÂẤẦẨẪẬ",
    "EÉÈẺẼẸ", "ÊẾỀỂỄỆ", "IÍÌỈĨỊ", "OÓÒỎÕỌ", "ÔỐỒỔỖỘ",
    "ƠỚỜỞỠỢ", "UÚÙỦŨỤ", "ƯỨỪỬỮỰ", "YÝỲỶỸỴ", "dđDĐ"
};

static gboolean
is_vietnamese_candidate(guint32 cp)
{
    static gsize initialized;
    static GHashTable *candidates;
    if (g_once_init_enter(&initialized)) {
        GHashTable *set = g_hash_table_new(g_direct_hash, g_direct_equal);
        for (guint i = 0; i < G_N_ELEMENTS(VIETNAMESE_GROUPS); ++i) {
            for (const gchar *p = VIETNAMESE_GROUPS[i]; *p; p = g_utf8_next_char(p))
                g_hash_table_add(set, GUINT_TO_POINTER(g_utf8_get_char(p)));
        }
        candidates = set;
        g_once_init_leave(&initialized, 1);
    }
    return g_hash_table_contains(candidates, GUINT_TO_POINTER(cp));
}

static gboolean
pair_set(GArray *pairs, guint32 cp, guint16 glyph)
{
    for (guint i = 0; i < pairs->len; ++i) {
        CmapPair *pair = &g_array_index(pairs, CmapPair, i);
        if (pair->codepoint == cp) {
            pair->glyph = glyph;
            return TRUE;
        }
    }
    CmapPair pair = {cp, glyph};
    g_array_append_val(pairs, pair);
    return TRUE;
}

static gint
pair_compare(gconstpointer a, gconstpointer b)
{
    const CmapPair *pa = a, *pb = b;
    return pa->codepoint < pb->codepoint ? -1 : pa->codepoint > pb->codepoint;
}

static gboolean
cmap_read(const Sfnt *font, GArray *pairs, GError **error)
{
    FontTable *table = sfnt_table(font, tag4("cmap"));
    gsize length;
    const guint8 *data = table_data(font, table, &length);
    if (!data || length < 4) {
        FONT_FAIL(FONT_ERR_INVALID, "Font has no valid cmap table.");
        return FALSE;
    }
    guint16 count = u16(data + 2);
    if (!range_ok(length, 4, (guint64)count * 8)) {
        FONT_FAIL(FONT_ERR_INVALID, "Font cmap records are invalid.");
        return FALSE;
    }
    gint best_rank = G_MAXINT;
    guint32 best_offset = 0;
    for (guint i = 0; i < count; ++i) {
        const guint8 *r = data + 4 + i * 8;
        guint16 platform = u16(r), encoding = u16(r + 2);
        guint32 offset = u32(r + 4);
        if (!range_ok(length, offset, 2))
            continue;
        guint16 format = u16(data + offset);
        gint rank = G_MAXINT;
        if (platform == 3 && encoding == 10 && (format == 12 || format == 13)) rank = 0;
        else if (platform == 0 && encoding == 4 && (format == 12 || format == 13)) rank = 1;
        else if (platform == 3 && encoding == 1 && format == 4) rank = 2;
        else if (platform == 0 && (encoding == 3 || encoding == 4) && format == 4) rank = 3;
        if (rank < best_rank) {
            best_rank = rank;
            best_offset = offset;
        }
    }
    if (best_rank == G_MAXINT) {
        FONT_FAIL(FONT_ERR_UNSUPPORTED, "Source font has no supported Unicode cmap.");
        return FALSE;
    }
    const guint8 *sub = data + best_offset;
    if (u16(sub) == 12 || u16(sub) == 13) {
        if (!range_ok(length, best_offset, 16)) {
            FONT_FAIL(FONT_ERR_INVALID, "Unicode cmap format 12 is truncated.");
            return FALSE;
        }
        guint32 sub_length = u32(sub + 4), groups = u32(sub + 12);
        if (sub_length < 16 || !range_ok(length, best_offset, sub_length) ||
            groups > (sub_length - 16) / 12) {
            FONT_FAIL(FONT_ERR_INVALID, "Unicode cmap format 12 is invalid.");
            return FALSE;
        }
        guint32 previous_end = 0;
        for (guint32 i = 0; i < groups; ++i) {
            const guint8 *g = sub + 16 + i * 12;
            guint32 first = u32(g), last = u32(g + 4), glyph = u32(g + 8);
            if (last < first || last > 0x10FFFF || (i && first <= previous_end)) {
                FONT_FAIL(FONT_ERR_INVALID, "Unicode cmap format 12 groups are invalid.");
                return FALSE;
            }
            for (guint32 cp = first; cp <= last; ++cp) {
                guint64 gid = u16(sub) == 13 ? glyph : (guint64)glyph + cp - first;
                if (gid > G_MAXUINT16) {
                    FONT_FAIL(FONT_ERR_UNSUPPORTED,
                              "Source font uses a glyph ID above the GSUB/OpenType limit.");
                    return FALSE;
                }
                if (gid)
                    pair_set(pairs, cp, (guint16)gid);
                if (cp == 0x10FFFF) break;
            }
            previous_end = last;
        }
    } else {
        if (!range_ok(length, best_offset, 16)) {
            FONT_FAIL(FONT_ERR_INVALID, "Unicode cmap format 4 is truncated.");
            return FALSE;
        }
        guint16 sub_length = u16(sub + 2);
        if (sub_length < 16 || !range_ok(length, best_offset, sub_length)) {
            FONT_FAIL(FONT_ERR_INVALID, "Unicode cmap format 4 is invalid.");
            return FALSE;
        }
        guint16 seg_count_x2 = u16(sub + 6);
        if (!seg_count_x2 || (seg_count_x2 & 1)) {
            FONT_FAIL(FONT_ERR_INVALID, "Unicode cmap format 4 segments are invalid.");
            return FALSE;
        }
        guint seg_count = seg_count_x2 / 2;
        guint64 end_pos = 14, start_pos = end_pos + 2u * seg_count + 2;
        guint64 delta_pos = start_pos + 2u * seg_count;
        guint64 range_pos = delta_pos + 2u * seg_count;
        if (!range_ok(sub_length, end_pos, 2u * seg_count) ||
            !range_ok(sub_length, range_pos, 2u * seg_count)) {
            FONT_FAIL(FONT_ERR_INVALID, "Unicode cmap format 4 arrays are truncated.");
            return FALSE;
        }
        for (guint i = 0; i < seg_count; ++i) {
            guint16 first = u16(sub + start_pos + 2u * i);
            guint16 last = u16(sub + end_pos + 2u * i);
            gint16 delta = (gint16)u16(sub + delta_pos + 2u * i);
            guint16 ro = u16(sub + range_pos + 2u * i);
            if (last < first)
                continue;
            for (guint32 cp = first; cp <= last && cp != 0xFFFF; ++cp) {
                guint16 gid;
                if (!ro) {
                    gid = (guint16)(cp + delta);
                } else {
                    guint64 address = range_pos + 2u * i + ro + 2u * (cp - first);
                    if (!range_ok(sub_length, address, 2)) {
                        FONT_FAIL(FONT_ERR_INVALID, "Unicode cmap format 4 glyph offset is invalid.");
                        return FALSE;
                    }
                    gid = u16(sub + address);
                    if (gid)
                        gid = (guint16)(gid + delta);
                }
                if (gid)
                    pair_set(pairs, cp, gid);
            }
        }
    }
    g_array_sort(pairs, pair_compare);
    return TRUE;
}

static GBytes *
cmap_build(GArray *pairs, GBytes *source_cmap, GError **error)
{
    g_array_sort(pairs, pair_compare);
    GByteArray *bmp = g_byte_array_new();
    GByteArray *groups = g_byte_array_new();
    gboolean in_bmp = FALSE;
    guint32 bmp_start = 0, bmp_end = 0, bmp_glyph = 0;
    gboolean in_group = FALSE;
    guint32 group_start = 0, group_end = 0, group_glyph = 0;
    for (guint i = 0; i < pairs->len; ++i) {
        CmapPair p = g_array_index(pairs, CmapPair, i);
        if (p.codepoint <= 0xFFFE) {
            if (!in_bmp) {
                bmp_start = bmp_end = p.codepoint;
                bmp_glyph = p.glyph;
                in_bmp = TRUE;
            } else if (p.codepoint == bmp_end + 1 &&
                       p.glyph == bmp_glyph + p.codepoint - bmp_start) {
                bmp_end = p.codepoint;
            } else {
                guint8 row[6];
                put16(row, (guint16)bmp_start);
                put16(row + 2, (guint16)bmp_end);
                put16(row + 4, (guint16)(bmp_glyph - bmp_start));
                g_byte_array_append(bmp, row, 6);
                bmp_start = bmp_end = p.codepoint;
                bmp_glyph = p.glyph;
            }
        }
        if (!in_group) {
            group_start = group_end = p.codepoint;
            group_glyph = p.glyph;
            in_group = TRUE;
        } else if (p.codepoint == group_end + 1 && p.glyph == group_glyph + p.codepoint - group_start) {
            group_end = p.codepoint;
        } else {
            guint8 row[12];
            put32(row, group_start);
            put32(row + 4, group_end);
            put32(row + 8, group_glyph);
            g_byte_array_append(groups, row, 12);
            group_start = group_end = p.codepoint;
            group_glyph = p.glyph;
        }
    }
    if (in_bmp) {
        guint8 row[6];
        put16(row, (guint16)bmp_start);
        put16(row + 2, (guint16)bmp_end);
        put16(row + 4, (guint16)(bmp_glyph - bmp_start));
        g_byte_array_append(bmp, row, 6);
    }
    if (in_group) {
        guint8 row[12];
        put32(row, group_start);
        put32(row + 4, group_end);
        put32(row + 8, group_glyph);
        g_byte_array_append(groups, row, 12);
    }
    guint bmp_segs = bmp->len / 6;
    guint segs = bmp_segs + 1;
    guint64 format4_len = 16u + (guint64)segs * 8u;
    if (format4_len > G_MAXUINT16 || groups->len / 12 > G_MAXUINT32) {
        g_byte_array_unref(bmp);
        g_byte_array_unref(groups);
        FONT_FAIL(FONT_ERR_UNSUPPORTED, "Generated cmap exceeds the OpenType format limits.");
        return NULL;
    }
    GByteArray *format4 = g_byte_array_sized_new((guint)format4_len);
    g_byte_array_set_size(format4, (guint)format4_len);
    memset(format4->data, 0, format4->len);
    put16(format4->data, 4);
    put16(format4->data + 2, (guint16)format4_len);
    put16(format4->data + 4, 0);
    put16(format4->data + 6, (guint16)(segs * 2));
    guint max_pow = 1, selector = 0;
    while ((max_pow << 1) <= segs) { max_pow <<= 1; ++selector; }
    put16(format4->data + 8, (guint16)(max_pow * 2));
    put16(format4->data + 10, (guint16)selector);
    put16(format4->data + 12, (guint16)(segs * 2 - max_pow * 2));
    guint end_at = 14, reserved_at = end_at + 2 * segs;
    guint start_at = reserved_at + 2, delta_at = start_at + 2 * segs;
    guint range_at = delta_at + 2 * segs;
    for (guint i = 0; i < bmp_segs; ++i) {
        guint16 first = u16(bmp->data + i * 6);
        guint16 last = u16(bmp->data + i * 6 + 2);
        guint16 delta = u16(bmp->data + i * 6 + 4);
        put16(format4->data + end_at + 2 * i, last);
        put16(format4->data + start_at + 2 * i, first);
        put16(format4->data + delta_at + 2 * i, delta);
        put16(format4->data + range_at + 2 * i, 0);
    }
    guint sentinel = segs - 1;
    put16(format4->data + end_at + 2 * sentinel, 0xFFFF);
    put16(format4->data + start_at + 2 * sentinel, 0xFFFF);
    put16(format4->data + delta_at + 2 * sentinel, 1);
    put16(format4->data + range_at + 2 * sentinel, 0);
    g_byte_array_unref(bmp);

    GByteArray *format12 = g_byte_array_sized_new(16 + groups->len);
    guint8 header[16] = {0};
    put16(header, 12);
    put32(header + 4, 16 + groups->len);
    put32(header + 12, groups->len / 12);
    g_byte_array_append(format12, header, sizeof(header));
    g_byte_array_append(format12, groups->data, groups->len);
    g_byte_array_unref(groups);

    GByteArray *variation_data = g_byte_array_new();
    GArray *variations = g_array_new(FALSE, FALSE, sizeof(CmapVariation));
    if (source_cmap) {
        gsize src_len;
        const guint8 *src = g_bytes_get_data(source_cmap, &src_len);
        if (src_len >= 4) {
            guint16 count = u16(src + 2);
            if (range_ok(src_len, 4, (guint64)count * 8)) {
                for (guint i = 0; i < count; ++i) {
                    const guint8 *r = src + 4 + 8 * i;
                    if (u16(r) != 0 || u16(r + 2) != 5)
                        continue;
                    guint32 off = u32(r + 4);
                    if (!range_ok(src_len, off, 2))
                        continue;
                    guint16 format = u16(src + off);
                    if ((format != 14 && format != 15) ||
                        !range_ok(src_len, off, 6))
                        continue;
                    guint32 sublen = format == 14 ? u32(src + off + 2) : u32(src + off + 2);
                    if (sublen >= 6 && range_ok(src_len, off, sublen)) {
                        CmapVariation variation = {0, 5, variation_data->len};
                        g_array_append_val(variations, variation);
                        g_byte_array_append(variation_data, src + off, sublen);
                    }
                }
            }
        }
    }
    if (variations->len > G_MAXUINT16 - 4) {
        g_byte_array_unref(format4);
        g_byte_array_unref(format12);
        g_byte_array_unref(variation_data);
        g_array_unref(variations);
        FONT_FAIL(FONT_ERR_INVALID, "Too many Unicode variation cmap records.");
        return NULL;
    }
    guint16 record_count = (guint16)(4 + variations->len);
    GByteArray *out = g_byte_array_new();
    guint8 cmap_header[4] = {0};
    put16(cmap_header + 2, record_count);
    g_byte_array_append(out, cmap_header, 4);
    guint32 base = 4 + record_count * 8;
    guint8 *records = g_malloc0((gsize)record_count * 8);
    guint8 *record = records;
    put16(record, 0); put16(record + 2, 3);
    put32(record + 4, base + format12->len); record += 8;
    put16(record, 0); put16(record + 2, 4);
    put32(record + 4, base); record += 8;
    for (guint i = 0; i < variations->len; ++i) {
        CmapVariation variation = g_array_index(variations, CmapVariation, i);
        put16(record, variation.platform);
        put16(record + 2, variation.encoding);
        put32(record + 4, base + format12->len + format4->len +
                            variation.data_offset);
        record += 8;
    }
    put16(record, 3); put16(record + 2, 1);
    put32(record + 4, base + format12->len); record += 8;
    put16(record, 3); put16(record + 2, 10); put32(record + 4, base); record += 8;
    g_byte_array_append(out, records, (guint)(record - records));
    g_free(records);
    g_byte_array_append(out, format12->data, format12->len);
    g_byte_array_append(out, format4->data, format4->len);
    g_byte_array_append(out, variation_data->data, variation_data->len);
    g_byte_array_unref(format4);
    g_byte_array_unref(format12);
    g_byte_array_unref(variation_data);
    g_array_unref(variations);
    return g_byte_array_free_to_bytes(out);
}

static void
append16(GByteArray *array, guint16 value)
{
    guint8 bytes[2];
    put16(bytes, value);
    g_byte_array_append(array, bytes, 2);
}

static GBytes *
utf8_to_utf16be(const gchar *text, GError **error)
{
    glong units = 0;
    gunichar2 *wide = g_utf8_to_utf16(text, -1, NULL, &units, error);
    if (!wide)
        return NULL;
    if (units > G_MAXUINT16 / 2) {
        g_free(wide);
        FONT_FAIL(FONT_ERR_INVALID, "Generated OpenType name is too long.");
        return NULL;
    }
    GByteArray *bytes = g_byte_array_sized_new((guint)units * 2);
    for (glong i = 0; i < units; ++i)
        append16(bytes, wide[i]);
    g_free(wide);
    return g_byte_array_free_to_bytes(bytes);
}

static gchar *
postscript_name(const gchar *family, const gchar *style)
{
    gchar *joined = g_strdup_printf("%s-%s", family, style);
    GString *result = g_string_sized_new(strlen(joined));
    for (const gchar *p = joined; *p; ++p) {
        if (g_ascii_isalnum(*p)) {
            g_string_append_c(result, *p);
        } else if (*p == '-' && result->len > 0 &&
                   result->str[result->len - 1] != '-') {
            g_string_append_c(result, '-');
        }
    }
    g_free(joined);
    if (result->len > 63)
        g_string_truncate(result, 63);
    while (result->len > 0 && result->str[result->len - 1] == '-')
        g_string_truncate(result, result->len - 1);
    return g_string_free(result, FALSE);
}

static GBytes *
utf8_to_macroman_if_ascii(const gchar *text)
{
    if (!text)
        return NULL;
    for (const guint8 *p = (const guint8 *)text; *p; ++p) {
        if (*p < 0x20 || *p > 0x7E)
            return NULL;
    }
    return g_bytes_new(text, strlen(text));
}

static GBytes *
name_build(const Sfnt *font, const gchar *family, const gchar *suffix,
           GError **error)
{
    FontTable *table = sfnt_table(font, tag4("name"));
    gsize length;
    const guint8 *data = table_data(font, table, &length);
    if (!data || length < 6) {
        FONT_FAIL(FONT_ERR_INVALID, "Font has no valid name table.");
        return NULL;
    }
    guint16 format = u16(data), count = u16(data + 2), storage = u16(data + 4);
    if (format > 1 || !range_ok(length, 6, (guint64)count * 12) ||
        storage > length) {
        FONT_FAIL(FONT_ERR_INVALID, "Font name records are invalid.");
        return NULL;
    }
    guint16 lang_tag_count = 0;
    GByteArray *lang_tag_records = g_byte_array_new();
    GByteArray *strings = g_byte_array_new();
    if (format == 1) {
        guint64 lang_count_pos = 6u + (guint64)count * 12u;
        if (!range_ok(length, lang_count_pos, 2)) {
            FONT_FAIL(FONT_ERR_INVALID, "Font language-tag records are invalid.");
            goto fail_early;
        }
        lang_tag_count = u16(data + lang_count_pos);
        guint64 tag_records_pos = lang_count_pos + 2;
        if (!range_ok(length, tag_records_pos, (guint64)lang_tag_count * 4) ||
            storage < tag_records_pos + (guint64)lang_tag_count * 4) {
            FONT_FAIL(FONT_ERR_INVALID, "Font language-tag records are invalid.");
            goto fail_early;
        }
        for (guint i = 0; i < lang_tag_count; ++i) {
            const guint8 *r = data + tag_records_pos + i * 4;
            guint16 tag_length = u16(r), tag_offset = u16(r + 2);
            if (!range_ok(length, (guint64)storage + tag_offset, tag_length) ||
                strings->len > (guint)(G_MAXUINT16 - tag_length)) {
                FONT_FAIL(FONT_ERR_INVALID, "Font language-tag string is invalid.");
                goto fail_early;
            }
            guint8 updated[4];
            put16(updated, tag_length);
            put16(updated + 2, (guint16)strings->len);
            g_byte_array_append(lang_tag_records, updated, 4);
            g_byte_array_append(strings, data + storage + tag_offset, tag_length);
        }
    }
    gchar *style = font_style(font);
    if (!style)
        style = g_strdup("Regular");
    gchar *full_name = g_strdup_printf("%s %s", family, style);
    gchar *ps_name = postscript_name(family, style);
    GByteArray *records = g_byte_array_sized_new(count * 12);
    for (guint i = 0; i < count; ++i) {
        const guint8 *r = data + 6 + i * 12;
        guint16 platform = u16(r), encoding = u16(r + 2), language = u16(r + 4);
        guint16 id = u16(r + 6), n = u16(r + 8), old_off = u16(r + 10);
        if (!range_ok(length, (guint64)storage + old_off, n)) {
            FONT_FAIL(FONT_ERR_INVALID, "Font name string is outside the table.");
            goto fail;
        }
        GBytes *value = NULL;
        const gchar *replacement = NULL;
        if (id == 1 || id == 16 || id == 21)
            replacement = family;
        else if (id == 4)
            replacement = full_name;
        else if (id == 6)
            replacement = ps_name;
        if (platform == 0 || platform == 3) {
            if (replacement) {
                value = utf8_to_utf16be(replacement, error);
                if (!value)
                    goto fail;
            } else if (id == 3) {
                gchar *current = NULL;
                if (decode_name(data + storage + old_off, n, &current)) {
                    gchar *with_suffix = g_strdup_printf("%s; generated %s", current, suffix);
                    value = utf8_to_utf16be(with_suffix, error);
                    g_free(current);
                    g_free(with_suffix);
                    if (!value)
                        goto fail;
                }
            }
        } else if (platform == 1 && encoding == 0) {
            if (replacement) {
                value = utf8_to_macroman_if_ascii(replacement);
            } else if (id == 3) {
                gchar *current = g_malloc((gsize)n + 1);
                if (current) {
                    if (n) memcpy(current, data + storage + old_off, n);
                    current[n] = '\0';
                    gchar *with_suffix = g_strdup_printf("%s; generated %s", current, suffix);
                    value = utf8_to_macroman_if_ascii(with_suffix);
                    g_free(with_suffix);
                    g_free(current);
                }
            }
        }
        if (!value)
            value = g_bytes_new(data + storage + old_off, n);
        gsize value_len;
        const guint8 *value_data = g_bytes_get_data(value, &value_len);
        if (value_len > G_MAXUINT16 || strings->len > G_MAXUINT16 - value_len) {
            g_bytes_unref(value);
            FONT_FAIL(FONT_ERR_INVALID, "Generated OpenType name table is too large.");
            goto fail;
        }
        guint8 record[12];
        put16(record, platform);
        put16(record + 2, encoding);
        put16(record + 4, language);
        put16(record + 6, id);
        put16(record + 8, (guint16)value_len);
        put16(record + 10, (guint16)strings->len);
        g_byte_array_append(records, record, 12);
        g_byte_array_append(strings, value_data, (guint)value_len);
        g_bytes_unref(value);
    }
    guint tag_section_len = format == 1 ? 2 + lang_tag_records->len : 0;
    guint storage_offset = 6 + records->len + tag_section_len;
    if (storage_offset > G_MAXUINT16 ||
        (guint64)storage_offset + strings->len > G_MAXUINT16) {
        FONT_FAIL(FONT_ERR_INVALID, "Generated OpenType name table is too large.");
        goto fail;
    }
    GByteArray *out = g_byte_array_sized_new(storage_offset + strings->len);
    append16(out, format);
    append16(out, count);
    append16(out, (guint16)storage_offset);
    g_byte_array_append(out, records->data, records->len);
    if (format == 1) {
        append16(out, lang_tag_count);
        g_byte_array_append(out, lang_tag_records->data, lang_tag_records->len);
    }
    g_byte_array_append(out, strings->data, strings->len);
    g_byte_array_unref(records);
    g_byte_array_unref(lang_tag_records);
    g_byte_array_unref(strings);
    g_free(style);
    g_free(full_name);
    g_free(ps_name);
    return g_byte_array_free_to_bytes(out);
fail:
    g_byte_array_unref(records);
    g_byte_array_unref(lang_tag_records);
    g_byte_array_unref(strings);
    g_free(style);
    g_free(full_name);
    g_free(ps_name);
    return NULL;
fail_early:
    g_byte_array_unref(lang_tag_records);
    g_byte_array_unref(strings);
    return NULL;
}

void
gtv_font_variant_free(GtvFontVariant *variant)
{
    if (!variant)
        return;
    g_free(variant->path);
    g_free(variant->family);
    g_free(variant->style);
    g_free(variant);
}

void
gtv_generated_font_free(GtvGeneratedFont *font)
{
    if (!font)
        return;
    g_free(font->path);
    g_free(font->family);
    g_free(font->style);
    g_free(font);
}

static gboolean
font_extension_supported(const gchar *path)
{
    gchar *extension = g_ascii_strdown(path ? strrchr(path, '.') ? strrchr(path, '.') + 1 : "" : "", -1);
    gboolean supported = g_str_equal(extension, "ttf") || g_str_equal(extension, "otf");
    g_free(extension);
    return supported;
}

GPtrArray *
gtv_font_builder_discover_family(const gchar *source_path, GError **error)
{
    if (!source_path || !font_extension_supported(source_path)) {
        FONT_FAIL(FONT_ERR_UNSUPPORTED, "Only TTF and OTF source fonts are supported.");
        return NULL;
    }
    GBytes *source = read_file_bytes(source_path, error);
    if (!source)
        return NULL;
    Sfnt sfnt;
    if (!sfnt_parse(source, &sfnt, error)) {
        g_bytes_unref(source);
        return NULL;
    }
    gchar *wanted_family = font_family(&sfnt, error);
    sfnt_clear(&sfnt);
    g_bytes_unref(source);
    if (!wanted_family)
        return NULL;

    gchar *directory = g_path_get_dirname(source_path);
    GDir *dir = g_dir_open(directory, 0, error);
    if (!dir) {
        g_free(directory);
        g_free(wanted_family);
        return NULL;
    }
    GPtrArray *variants = g_ptr_array_new_with_free_func((GDestroyNotify)gtv_font_variant_free);
    const gchar *entry;
    while ((entry = g_dir_read_name(dir))) {
        gchar *path = g_build_filename(directory, entry, NULL);
        if (!font_extension_supported(path) || !g_file_test(path, G_FILE_TEST_IS_REGULAR)) {
            g_free(path);
            continue;
        }
        GError *local = NULL;
        GBytes *bytes = read_file_bytes(path, &local);
        Sfnt candidate;
        gchar *family = NULL;
        gchar *style = NULL;
        if (bytes && sfnt_parse(bytes, &candidate, &local)) {
            family = font_family(&candidate, &local);
            if (family && g_ascii_strcasecmp(family, wanted_family) == 0)
                style = font_style(&candidate);
            sfnt_clear(&candidate);
        }
        if (bytes)
            g_bytes_unref(bytes);
        if (family && style) {
            GtvFontVariant *variant = g_new0(GtvFontVariant, 1);
            variant->path = path;
            variant->family = family;
            variant->style = style;
            g_ptr_array_add(variants, variant);
        } else {
            g_free(path);
            g_free(family);
            g_free(style);
        }
        g_clear_error(&local);
    }
    g_dir_close(dir);
    g_free(directory);
    g_free(wanted_family);
    if (variants->len == 0) {
        g_ptr_array_unref(variants);
        FONT_FAIL(FONT_ERR_INVALID, "No readable TTF/OTF family variants were found.");
        return NULL;
    }
    for (guint i = 0; i < variants->len; ++i) {
        for (guint j = i + 1; j < variants->len; ++j) {
            GtvFontVariant *a = g_ptr_array_index(variants, i);
            GtvFontVariant *b = g_ptr_array_index(variants, j);
            gint cmp = g_ascii_strcasecmp(a->style, b->style);
            if (cmp > 0 || (cmp == 0 && g_ascii_strcasecmp(a->path, b->path) > 0)) {
                g_ptr_array_index(variants, i) = b;
                g_ptr_array_index(variants, j) = a;
            }
        }
    }
    return variants;
}

static void
langsys_free(LangSysData *lang)
{
    if (!lang)
        return;
    g_ptr_array_unref(lang->features);
    g_free(lang);
}

static void
lang_entry_free(gpointer data)
{
    LangEntry *entry = data;
    langsys_free(entry->lang);
    g_free(entry);
}

static void
script_data_free(gpointer data)
{
    ScriptData *script = data;
    langsys_free(script->default_lang);
    g_ptr_array_unref(script->languages);
    g_free(script);
}

static void
feature_data_free(gpointer data)
{
    FeatureData *feature = data;
    g_bytes_unref(feature->table);
    g_free(feature);
}

static void
lookup_data_free(gpointer data)
{
    LookupData *lookup = data;
    g_bytes_unref(lookup->table);
    g_free(lookup);
}

static LangSysData *
parse_langsys(const guint8 *base, gsize length, guint offset, GError **error)
{
    if (!range_ok(length, offset, 6)) {
        FONT_FAIL(FONT_ERR_INVALID, "GSUB language system is truncated.");
        return NULL;
    }
    const guint8 *p = base + offset;
    guint16 count = u16(p + 4);
    if (!range_ok(length, (guint64)offset + 6, (guint64)count * 2)) {
        FONT_FAIL(FONT_ERR_INVALID, "GSUB language system feature list is truncated.");
        return NULL;
    }
    LangSysData *lang = g_new0(LangSysData, 1);
    lang->required = u16(p + 2) == 0xFFFF ? -1 : u16(p + 2);
    lang->features = g_ptr_array_new();
    for (guint i = 0; i < count; ++i)
        g_ptr_array_add(lang->features, GUINT_TO_POINTER(u16(p + 6 + 2 * i) + 1));
    return lang;
}

static GPtrArray *
parse_scripts(const guint8 *base, gsize length, guint offset, GError **error)
{
    if (!range_ok(length, offset, 2)) {
        FONT_FAIL(FONT_ERR_INVALID, "GSUB script list is truncated.");
        return NULL;
    }
    guint16 count = u16(base + offset);
    if (!range_ok(length, (guint64)offset + 2, (guint64)count * 6)) {
        FONT_FAIL(FONT_ERR_INVALID, "GSUB script records are truncated.");
        return NULL;
    }
    GPtrArray *scripts = g_ptr_array_new_with_free_func(script_data_free);
    for (guint i = 0; i < count; ++i) {
        const guint8 *record = base + offset + 2 + i * 6;
        guint32 tag = u32(record);
        guint script_offset = offset + u16(record + 4);
        if (!range_ok(length, script_offset, 4))
            goto invalid;
        guint16 default_offset = u16(base + script_offset);
        guint16 language_count = u16(base + script_offset + 2);
        if (!range_ok(length, (guint64)script_offset + 4, (guint64)language_count * 6))
            goto invalid;
        ScriptData *script = g_new0(ScriptData, 1);
        script->tag = tag;
        script->languages = g_ptr_array_new_with_free_func(lang_entry_free);
        if (default_offset) {
            script->default_lang = parse_langsys(base + script_offset,
                                                 length - script_offset,
                                                 default_offset, error);
            if (!script->default_lang) {
                script_data_free(script);
                goto fail;
            }
        }
        for (guint j = 0; j < language_count; ++j) {
            const guint8 *lr = base + script_offset + 4 + j * 6;
            LangEntry *entry = g_new0(LangEntry, 1);
            entry->tag = u32(lr);
            entry->lang = parse_langsys(base + script_offset,
                                        length - script_offset,
                                        u16(lr + 4), error);
            if (!entry->lang) {
                g_free(entry);
                script_data_free(script);
                goto fail;
            }
            g_ptr_array_add(script->languages, entry);
        }
        g_ptr_array_add(scripts, script);
    }
    return scripts;
invalid:
    FONT_FAIL(FONT_ERR_INVALID, "GSUB script table is invalid.");
fail:
    g_ptr_array_unref(scripts);
    return NULL;
}

static GPtrArray *
parse_features(const guint8 *base, gsize length, guint offset, GError **error)
{
    if (!range_ok(length, offset, 2)) {
        FONT_FAIL(FONT_ERR_INVALID, "GSUB feature list is truncated.");
        return NULL;
    }
    guint16 count = u16(base + offset);
    if (!range_ok(length, (guint64)offset + 2, (guint64)count * 6)) {
        FONT_FAIL(FONT_ERR_INVALID, "GSUB feature records are truncated.");
        return NULL;
    }
    GPtrArray *features = g_ptr_array_new_with_free_func(feature_data_free);
    for (guint i = 0; i < count; ++i) {
        const guint8 *r = base + offset + 2 + i * 6;
        guint table_offset = offset + u16(r + 4);
        if (!range_ok(length, table_offset, 4))
            goto invalid;
        guint16 lookups = u16(base + table_offset + 2);
        if (!range_ok(length, (guint64)table_offset + 4, (guint64)lookups * 2))
            goto invalid;
        FeatureData *feature = g_new0(FeatureData, 1);
        feature->tag = u32(r);
        feature->table = g_bytes_new(base + table_offset, 4 + lookups * 2);
        g_ptr_array_add(features, feature);
    }
    return features;
invalid:
    FONT_FAIL(FONT_ERR_INVALID, "GSUB feature table is invalid.");
    g_ptr_array_unref(features);
    return NULL;
}

static GPtrArray *
parse_lookups(const guint8 *base, gsize length, guint offset, GError **error)
{
    if (!range_ok(length, offset, 2)) {
        FONT_FAIL(FONT_ERR_INVALID, "GSUB lookup list is truncated.");
        return NULL;
    }
    guint16 count = u16(base + offset);
    if (!range_ok(length, (guint64)offset + 2, (guint64)count * 2)) {
        FONT_FAIL(FONT_ERR_INVALID, "GSUB lookup offsets are truncated.");
        return NULL;
    }
    GPtrArray *lookups = g_ptr_array_new_with_free_func(lookup_data_free);
    for (guint i = 0; i < count; ++i) {
        guint lookup_offset = offset + u16(base + offset + 2 + i * 2);
        if (!range_ok(length, lookup_offset, 6))
            goto invalid;
        guint16 sub_count = u16(base + lookup_offset + 4);
        if (!range_ok(length, (guint64)lookup_offset + 6, (guint64)sub_count * 2))
            goto invalid;
        guint end = (guint)length;
        for (guint j = 0; j < count; ++j) {
            guint candidate = offset + u16(base + offset + 2 + j * 2);
            if (candidate > lookup_offset && candidate < end)
                end = candidate;
        }
        if (end > length)
            goto invalid;
        LookupData *lookup = g_new0(LookupData, 1);
        lookup->table = g_bytes_new(base + lookup_offset, end - lookup_offset);
        g_ptr_array_add(lookups, lookup);
    }
    return lookups;
invalid:
    FONT_FAIL(FONT_ERR_INVALID, "GSUB lookup table is invalid.");
    g_ptr_array_unref(lookups);
    return NULL;
}

static gboolean
langsys_has(LangSysData *lang, guint16 index)
{
    if (lang->required == index)
        return TRUE;
    for (guint i = 0; i < lang->features->len; ++i)
        if (GPOINTER_TO_UINT(g_ptr_array_index(lang->features, i)) - 1 == index)
            return TRUE;
    return FALSE;
}

static void
langsys_add(LangSysData *lang, guint16 index)
{
    if (!langsys_has(lang, index))
        g_ptr_array_add(lang->features, GUINT_TO_POINTER((guint)index + 1));
}

static gboolean
langsys_shift(LangSysData *lang, guint16 insertion, GError **error)
{
    if (lang->required >= insertion)
        ++lang->required;
    for (guint i = 0; i < lang->features->len; ++i) {
        guint index = GPOINTER_TO_UINT(g_ptr_array_index(lang->features, i)) - 1;
        if (index >= insertion)
            g_ptr_array_index(lang->features, i) = GUINT_TO_POINTER(index + 2);
    }
    if (lang->required > G_MAXUINT16 || lang->features->len > G_MAXUINT16) {
        FONT_FAIL(FONT_ERR_INVALID, "GSUB feature index exceeds the OpenType limit.");
        return FALSE;
    }
    return TRUE;
}

static GBytes *
build_langsys(LangSysData *lang, GError **error)
{
    if (lang->features->len > G_MAXUINT16) {
        FONT_FAIL(FONT_ERR_INVALID, "Too many features in GSUB language system.");
        return NULL;
    }
    GByteArray *out = g_byte_array_new();
    append16(out, 0);
    append16(out, lang->required < 0 ? 0xFFFF : (guint16)lang->required);
    append16(out, (guint16)lang->features->len);
    for (guint i = 0; i < lang->features->len; ++i)
        append16(out, (guint16)(GPOINTER_TO_UINT(g_ptr_array_index(lang->features, i)) - 1));
    return g_byte_array_free_to_bytes(out);
}

static gint
script_compare(gconstpointer a, gconstpointer b)
{
    const ScriptData *sa = *(ScriptData * const *)a;
    const ScriptData *sb = *(ScriptData * const *)b;
    return sa->tag < sb->tag ? -1 : sa->tag > sb->tag;
}

static gint
lang_entry_compare(gconstpointer a, gconstpointer b)
{
    const LangEntry *la = *(LangEntry * const *)a;
    const LangEntry *lb = *(LangEntry * const *)b;
    return la->tag < lb->tag ? -1 : la->tag > lb->tag;
}

static GBytes *
build_scripts(GPtrArray *scripts, GError **error)
{
    if (scripts->len > G_MAXUINT16) {
        FONT_FAIL(FONT_ERR_INVALID, "Too many GSUB scripts.");
        return NULL;
    }
    g_ptr_array_sort(scripts, script_compare);
    GByteArray *records = g_byte_array_sized_new(scripts->len * 6);
    GByteArray *tables = g_byte_array_new();
    for (guint i = 0; i < scripts->len; ++i) {
        ScriptData *script = g_ptr_array_index(scripts, i);
        g_ptr_array_sort(script->languages, lang_entry_compare);
        GBytes *default_bytes = NULL;
        if (script->default_lang) {
            default_bytes = build_langsys(script->default_lang, error);
            if (!default_bytes) {
                return NULL;
            }
        }
        guint lang_count = script->languages->len;
        GByteArray *body = g_byte_array_sized_new(4 + lang_count * 6);
        g_byte_array_set_size(body, 4 + lang_count * 6);
        memset(body->data, 0, body->len);
        put16(body->data, default_bytes ? (guint16)(4 + lang_count * 6) : 0);
        put16(body->data + 2, (guint16)lang_count);
        if (default_bytes) {
            gsize n; const guint8 *p = g_bytes_get_data(default_bytes, &n);
            if (n > G_MAXUINT16 || body->len + n > G_MAXUINT16) {
                g_bytes_unref(default_bytes);
                g_byte_array_unref(body); g_byte_array_unref(records); g_byte_array_unref(tables);
                FONT_FAIL(FONT_ERR_INVALID, "GSUB default language system is too large.");
                return NULL;
            }
            g_byte_array_append(body, p, (guint)n);
            g_bytes_unref(default_bytes);
        }
        GByteArray *lang_tables = g_byte_array_new();
        for (guint j = 0; j < lang_count; ++j) {
            LangEntry *entry = g_ptr_array_index(script->languages, j);
            GBytes *lang = build_langsys(entry->lang, error);
            if (!lang) {
                g_byte_array_unref(body); g_byte_array_unref(lang_tables);
                g_byte_array_unref(records); g_byte_array_unref(tables);
                return NULL;
            }
            gsize n; const guint8 *p = g_bytes_get_data(lang, &n);
            if (body->len + lang_tables->len > G_MAXUINT16 ||
                n > G_MAXUINT16) {
                g_bytes_unref(lang); g_byte_array_unref(body); g_byte_array_unref(lang_tables);
                g_byte_array_unref(records); g_byte_array_unref(tables);
                FONT_FAIL(FONT_ERR_INVALID, "GSUB script table is too large.");
                return NULL;
            }
            guint8 *r = body->data + 4 + j * 6;
            put32(r, entry->tag);
            put16(r + 4, (guint16)(body->len + lang_tables->len));
            g_byte_array_append(lang_tables, p, (guint)n);
            g_bytes_unref(lang);
        }
        g_byte_array_append(body, lang_tables->data, lang_tables->len);
        g_byte_array_unref(lang_tables);
        if (tables->len + 2 + scripts->len * 6 > G_MAXUINT16 ||
            body->len > G_MAXUINT16) {
            g_byte_array_unref(body); g_byte_array_unref(records); g_byte_array_unref(tables);
            FONT_FAIL(FONT_ERR_INVALID, "GSUB script list is too large.");
            return NULL;
        }
        guint8 rec[6];
        put32(rec, script->tag);
        put16(rec + 4, (guint16)(2 + scripts->len * 6 + tables->len));
        g_byte_array_append(records, rec, sizeof(rec));
        g_byte_array_append(tables, body->data, body->len);
        g_byte_array_unref(body);
    }
    GByteArray *out = g_byte_array_new();
    append16(out, (guint16)scripts->len);
    g_byte_array_append(out, records->data, records->len);
    g_byte_array_append(out, tables->data, tables->len);
    g_byte_array_unref(records);
    g_byte_array_unref(tables);
    return g_byte_array_free_to_bytes(out);
}

static gboolean
feature_add_lookup(FeatureData *feature, guint16 lookup, GError **error)
{
    gsize length;
    const guint8 *data = g_bytes_get_data(feature->table, &length);
    if (length < 4 || !range_ok(length, 4, (guint64)u16(data + 2) * 2)) {
        FONT_FAIL(FONT_ERR_INVALID, "Existing GSUB liga feature is invalid.");
        return FALSE;
    }
    guint16 count = u16(data + 2);
    for (guint i = 0; i < count; ++i)
        if (u16(data + 4 + i * 2) == lookup)
            return TRUE;
    if (count == G_MAXUINT16) {
        FONT_FAIL(FONT_ERR_INVALID, "GSUB liga feature has too many lookups.");
        return FALSE;
    }
    GByteArray *out = g_byte_array_sized_new(length + 2);
    g_byte_array_append(out, data, length);
    put16(out->data + 2, count + 1);
    append16(out, lookup);
    g_bytes_unref(feature->table);
    feature->table = g_byte_array_free_to_bytes(out);
    return TRUE;
}

static GBytes *
build_features(GPtrArray *features, GError **error)
{
    if (features->len > G_MAXUINT16) {
        FONT_FAIL(FONT_ERR_INVALID, "Too many GSUB features.");
        return NULL;
    }
    GByteArray *records = g_byte_array_sized_new(features->len * 6);
    GByteArray *tables = g_byte_array_new();
    for (guint i = 0; i < features->len; ++i) {
        FeatureData *feature = g_ptr_array_index(features, i);
        gsize length; const guint8 *data = g_bytes_get_data(feature->table, &length);
        if (length > G_MAXUINT16 || 2 + features->len * 6 + tables->len > G_MAXUINT16) {
            g_byte_array_unref(records); g_byte_array_unref(tables);
            FONT_FAIL(FONT_ERR_INVALID, "GSUB feature list is too large.");
            return NULL;
        }
        guint8 r[6];
        put32(r, feature->tag);
        put16(r + 4, (guint16)(2 + features->len * 6 + tables->len));
        g_byte_array_append(records, r, sizeof(r));
        g_byte_array_append(tables, data, (guint)length);
    }
    GByteArray *out = g_byte_array_new();
    append16(out, (guint16)features->len);
    g_byte_array_append(out, records->data, records->len);
    g_byte_array_append(out, tables->data, tables->len);
    g_byte_array_unref(records);
    g_byte_array_unref(tables);
    return g_byte_array_free_to_bytes(out);
}

typedef struct {
    guint16 first;
    GPtrArray *rules;
} LigatureSet;

static void
ligature_rule_free(gpointer data)
{
    LigatureRule *rule = data;
    g_array_unref(rule->glyphs);
    g_free(rule);
}

static void
ligature_set_free(gpointer data)
{
    LigatureSet *set = data;
    g_ptr_array_unref(set->rules);
    g_free(set);
}

static gint
rule_compare(gconstpointer a, gconstpointer b)
{
    const LigatureRule *ra = *(LigatureRule * const *)a;
    const LigatureRule *rb = *(LigatureRule * const *)b;
    guint n = MIN(ra->glyphs->len, rb->glyphs->len);
    for (guint i = 0; i < n; ++i) {
        guint16 ga = g_array_index(ra->glyphs, guint16, i);
        guint16 gb = g_array_index(rb->glyphs, guint16, i);
        if (ga != gb)
            return ga < gb ? -1 : 1;
    }
    return ra->glyphs->len < rb->glyphs->len ? -1 :
           ra->glyphs->len > rb->glyphs->len;
}

static GBytes *
build_ligature_lookup(GPtrArray *rules, GError **error)
{
    GPtrArray *sets = g_ptr_array_new_with_free_func(ligature_set_free);
    g_ptr_array_sort(rules, rule_compare);
    for (guint i = 0; i < rules->len; ++i) {
        LigatureRule *rule = g_ptr_array_index(rules, i);
        if (rule->glyphs->len < 2) {
            g_ptr_array_unref(sets);
            FONT_FAIL(FONT_ERR_INVALID, "A GSUB ligature requires at least two glyphs.");
            return NULL;
        }
        guint16 first = g_array_index(rule->glyphs, guint16, 0);
        LigatureSet *set = sets->len ? g_ptr_array_index(sets, sets->len - 1) : NULL;
        if (!set || set->first != first) {
            set = g_new0(LigatureSet, 1);
            set->first = first;
            set->rules = g_ptr_array_new();
            g_ptr_array_add(sets, set);
        }
        if (set->rules->len) {
            LigatureRule *last = g_ptr_array_index(set->rules, set->rules->len - 1);
            if (rule_compare(&last, &rule) == 0) {
                if (last->replacement != rule->replacement) {
                    g_ptr_array_unref(sets);
                    FONT_FAIL(FONT_ERR_CONFLICT, "Charset conversion creates conflicting ligatures.");
                    return NULL;
                }
                continue;
            }
        }
        g_ptr_array_add(set->rules, rule);
    }
    if (sets->len > G_MAXUINT16) {
        g_ptr_array_unref(sets);
        FONT_FAIL(FONT_ERR_INVALID, "Too many ligature substitutions.");
        return NULL;
    }
    GByteArray *sub = g_byte_array_sized_new(6 + sets->len * 2);
    g_byte_array_set_size(sub, 6 + sets->len * 2);
    memset(sub->data, 0, sub->len);
    put16(sub->data, 1);
    put16(sub->data + 4, (guint16)sets->len);
    GByteArray *set_data = g_byte_array_new();
    for (guint i = 0; i < sets->len; ++i) {
        LigatureSet *set = g_ptr_array_index(sets, i);
        if (set->rules->len > G_MAXUINT16 ||
            sub->len + set_data->len > G_MAXUINT16) {
            g_byte_array_unref(sub); g_byte_array_unref(set_data);
            g_ptr_array_unref(sets);
            FONT_FAIL(FONT_ERR_INVALID, "Ligature substitution table is too large.");
            return NULL;
        }
        put16(sub->data + 6 + i * 2, (guint16)(sub->len + set_data->len));
        GByteArray *one_set = g_byte_array_new();
        guint set_header = 2 + set->rules->len * 2;
        guint start = set_data->len;
        g_byte_array_set_size(set_data, set_data->len + set_header);
        memset(set_data->data + start, 0, set_header);
        put16(set_data->data + start, (guint16)set->rules->len);
        guint local = set_header;
        for (guint j = 0; j < set->rules->len; ++j) {
            LigatureRule *rule = g_ptr_array_index(set->rules, j);
            if (rule->glyphs->len > G_MAXUINT16 ||
                local > G_MAXUINT16 || sub->len + set_data->len > G_MAXUINT16) {
                g_byte_array_unref(one_set); g_byte_array_unref(sub);
                g_byte_array_unref(set_data); g_ptr_array_unref(sets);
                FONT_FAIL(FONT_ERR_INVALID, "Ligature substitution table is too large.");
                return NULL;
            }
            put16(set_data->data + start + 2 + j * 2, (guint16)local);
            append16(one_set, rule->replacement);
            append16(one_set, (guint16)rule->glyphs->len);
            for (guint k = 1; k < rule->glyphs->len; ++k)
                append16(one_set, g_array_index(rule->glyphs, guint16, k));
            g_byte_array_append(set_data, one_set->data, one_set->len);
            local += one_set->len;
            g_byte_array_set_size(one_set, 0);
        }
        g_byte_array_unref(one_set);
    }
    g_byte_array_append(sub, set_data->data, set_data->len);
    g_byte_array_unref(set_data);
    GByteArray *coverage = g_byte_array_new();
    append16(coverage, 1);
    append16(coverage, (guint16)sets->len);
    for (guint i = 0; i < sets->len; ++i)
        append16(coverage, ((LigatureSet *)g_ptr_array_index(sets, i))->first);
    if (sub->len > G_MAXUINT16 || coverage->len > G_MAXUINT16 ||
        sub->len + coverage->len > G_MAXUINT16) {
        g_byte_array_unref(sub); g_byte_array_unref(coverage);
        g_ptr_array_unref(sets);
        FONT_FAIL(FONT_ERR_INVALID, "Ligature coverage table is too large.");
        return NULL;
    }
    put16(sub->data + 2, (guint16)sub->len);
    g_byte_array_append(sub, coverage->data, coverage->len);
    g_byte_array_unref(coverage);
    g_ptr_array_unref(sets);
    GByteArray *lookup = g_byte_array_new();
    append16(lookup, 4);
    append16(lookup, 0);
    append16(lookup, 1);
    append16(lookup, 8);
    g_byte_array_append(lookup, sub->data, sub->len);
    g_byte_array_unref(sub);
    return g_byte_array_free_to_bytes(lookup);
}

static GBytes *
build_lookup_list(const guint8 *source, gsize source_length,
                  guint source_offset, guint lookup_count,
                  GBytes *new_lookup, GError **error)
{
    if (lookup_count >= G_MAXUINT16 ||
        2 + (lookup_count + 1) * 2 > G_MAXUINT16) {
        FONT_FAIL(FONT_ERR_INVALID, "Too many GSUB lookups.");
        return NULL;
    }
    gsize tail_length = 0;
    guint old_header_size = 0;
    if (source) {
        if (!range_ok(source_length, source_offset, 2) ||
            u16(source + source_offset) != lookup_count) {
            FONT_FAIL(FONT_ERR_INVALID, "Existing GSUB lookup list is invalid.");
            return NULL;
        }
        old_header_size = 2 + lookup_count * 2;
        if (!range_ok(source_length, source_offset, old_header_size)) {
            FONT_FAIL(FONT_ERR_INVALID, "Existing GSUB lookup offsets are truncated.");
            return NULL;
        }
        tail_length = source_length - source_offset - old_header_size;
        for (guint i = 0; i < lookup_count; ++i) {
            guint old_offset = u16(source + source_offset + 2 + i * 2);
            if (old_offset < old_header_size ||
                old_offset > G_MAXUINT16 - 2 ||
                !range_ok(source_length - source_offset, old_offset, 6)) {
                FONT_FAIL(FONT_ERR_INVALID, "Existing GSUB lookup offset is invalid.");
                return NULL;
            }
        }
    }

    gsize new_offset = 2 + (lookup_count + 1) * 2 + tail_length;
    gsize new_lookup_length;
    g_bytes_get_data(new_lookup, &new_lookup_length);
    if (new_offset > G_MAXUINT16 ||
        new_lookup_length > G_MAXUINT16 ||
        new_offset + new_lookup_length > G_MAXUINT16) {
        FONT_FAIL(FONT_ERR_INVALID, "GSUB lookup list is too large.");
        return NULL;
    }
    GByteArray *out = g_byte_array_new();
    append16(out, (guint16)(lookup_count + 1));
    for (guint i = 0; i < lookup_count; ++i) {
        guint old_offset = u16(source + source_offset + 2 + i * 2);
        append16(out, (guint16)(old_offset + 2));
    }
    append16(out, (guint16)new_offset);
    if (source)
        g_byte_array_append(out, source + source_offset + old_header_size,
                            (guint)tail_length);
    gsize length;
    const guint8 *data = g_bytes_get_data(new_lookup, &length);
    g_byte_array_append(out, data, (guint)length);
    return g_byte_array_free_to_bytes(out);
}

static ScriptData *
find_script(GPtrArray *scripts, guint32 tag)
{
    for (guint i = 0; i < scripts->len; ++i) {
        ScriptData *script = g_ptr_array_index(scripts, i);
        if (script->tag == tag)
            return script;
    }
    return NULL;
}

static GBytes *
gsub_build(const Sfnt *font, GPtrArray *rules, GError **error)
{
    if (!rules->len)
        return NULL;
    GPtrArray *scripts = NULL, *features = NULL, *lookups = NULL;
    FontTable *table = sfnt_table(font, tag4("GSUB"));
    const guint8 *source_data = NULL;
    gsize source_length = 0;
    guint source_lookup_offset = 0;
    if (table) {
        source_data = table_data(font, table, &source_length);
        if (!source_data || source_length < 10 ||
            u16(source_data) != 1 || u16(source_data + 2) != 0) {
            FONT_FAIL(FONT_ERR_UNSUPPORTED,
                      "GSUB 1.1+ feature variations are not supported safely.");
            return NULL;
        }
        guint16 script_offset = u16(source_data + 4);
        guint16 feature_offset = u16(source_data + 6);
        source_lookup_offset = u16(source_data + 8);
        scripts = parse_scripts(source_data, source_length, script_offset, error);
        features = scripts ? parse_features(source_data, source_length, feature_offset, error) : NULL;
        lookups = features ? parse_lookups(source_data, source_length,
                                           source_lookup_offset, error) : NULL;
        if (!scripts || !features || !lookups) {
            if (scripts) g_ptr_array_unref(scripts);
            if (features) g_ptr_array_unref(features);
            if (lookups) g_ptr_array_unref(lookups);
            return NULL;
        }
    } else {
        scripts = g_ptr_array_new_with_free_func(script_data_free);
        features = g_ptr_array_new_with_free_func(feature_data_free);
        lookups = g_ptr_array_new_with_free_func(lookup_data_free);
    }
    if (lookups->len >= G_MAXUINT16 || features->len >= G_MAXUINT16) {
        FONT_FAIL(FONT_ERR_INVALID, "GSUB tables have too many records.");
        goto failed;
    }
    GBytes *lookup = build_ligature_lookup(rules, error);
    if (!lookup)
        goto failed;
    guint16 lookup_index = (guint16)lookups->len;
    guint32 liga = tag4("liga");
    gint liga_index = -1;
    guint insertion = features->len;
    for (guint i = 0; i < features->len; ++i) {
        FeatureData *feature = g_ptr_array_index(features, i);
        if (feature->tag == liga) {
            if (liga_index < 0)
                liga_index = (gint)i;
            if (!feature_add_lookup(feature, lookup_index, error)) {
                g_bytes_unref(lookup);
                goto failed;
            }
        }
        if (insertion == features->len && feature->tag > liga)
            insertion = i;
    }
    guint feature_index;
    if (liga_index >= 0) {
        feature_index = (guint)liga_index;
    } else {
        for (guint i = 0; i < scripts->len; ++i) {
            ScriptData *script = g_ptr_array_index(scripts, i);
            if (script->default_lang &&
                !langsys_shift(script->default_lang, (guint16)insertion, error)) {
                g_bytes_unref(lookup);
                goto failed;
            }
            for (guint j = 0; j < script->languages->len; ++j) {
                LangEntry *entry = g_ptr_array_index(script->languages, j);
                if (!langsys_shift(entry->lang, (guint16)insertion, error)) {
                    g_bytes_unref(lookup);
                    goto failed;
                }
            }
        }
        GByteArray *new_feature = g_byte_array_new();
        append16(new_feature, 0);
        append16(new_feature, 1);
        append16(new_feature, lookup_index);
        FeatureData *feature = g_new0(FeatureData, 1);
        feature->tag = liga;
        feature->table = g_byte_array_free_to_bytes(new_feature);
        g_ptr_array_insert(features, insertion, feature);
        feature_index = insertion;
    }
    static const guint32 common[] = {0x44464C54, 0x6C61746E};
    for (guint c = 0; c < G_N_ELEMENTS(common); ++c) {
        ScriptData *script = find_script(scripts, common[c]);
        if (!script) {
            script = g_new0(ScriptData, 1);
            script->tag = common[c];
            script->languages = g_ptr_array_new_with_free_func(lang_entry_free);
            script->default_lang = g_new0(LangSysData, 1);
            script->default_lang->required = -1;
            script->default_lang->features = g_ptr_array_new();
            g_ptr_array_add(scripts, script);
        } else if (!script->default_lang) {
            script->default_lang = g_new0(LangSysData, 1);
            script->default_lang->required = -1;
            script->default_lang->features = g_ptr_array_new();
        }
        langsys_add(script->default_lang, (guint16)feature_index);
        for (guint i = 0; i < script->languages->len; ++i)
            langsys_add(((LangEntry *)g_ptr_array_index(script->languages, i))->lang,
                        (guint16)feature_index);
    }
    GBytes *script_bytes = build_scripts(scripts, error);
    GBytes *feature_bytes = script_bytes ? build_features(features, error) : NULL;
    GBytes *lookup_bytes = feature_bytes ? build_lookup_list(
        source_data, source_length, source_lookup_offset, lookups->len,
        lookup, error) : NULL;
    if (!script_bytes || !feature_bytes || !lookup_bytes) {
        if (script_bytes) g_bytes_unref(script_bytes);
        if (feature_bytes) g_bytes_unref(feature_bytes);
        if (lookup_bytes) g_bytes_unref(lookup_bytes);
        g_bytes_unref(lookup);
        goto failed;
    }
    gsize sl, fl, ll;
    const guint8 *sp = g_bytes_get_data(script_bytes, &sl);
    const guint8 *fp = g_bytes_get_data(feature_bytes, &fl);
    const guint8 *lp = g_bytes_get_data(lookup_bytes, &ll);
    if (10 + sl > G_MAXUINT16 || 10 + sl + fl > G_MAXUINT16 ||
        10 + sl + fl + ll > MAX_FONT_SIZE) {
        g_bytes_unref(script_bytes); g_bytes_unref(feature_bytes);
        g_bytes_unref(lookup_bytes); g_bytes_unref(lookup);
        FONT_FAIL(FONT_ERR_INVALID, "GSUB table exceeds OpenType offset limits.");
        goto failed;
    }
    GByteArray *output = g_byte_array_new();
    append16(output, 1); append16(output, 0);
    append16(output, 10);
    append16(output, (guint16)(10 + sl));
    append16(output, (guint16)(10 + sl + fl));
    g_byte_array_append(output, sp, (guint)sl);
    g_byte_array_append(output, fp, (guint)fl);
    g_byte_array_append(output, lp, (guint)ll);
    g_bytes_unref(script_bytes); g_bytes_unref(feature_bytes);
    g_bytes_unref(lookup_bytes); g_bytes_unref(lookup);
    g_ptr_array_unref(scripts); g_ptr_array_unref(features); g_ptr_array_unref(lookups);
    return g_byte_array_free_to_bytes(output);
failed:
    g_ptr_array_unref(scripts);
    g_ptr_array_unref(features);
    g_ptr_array_unref(lookups);
    return NULL;
}

static guint16
        pair_lookup(GArray *pairs, guint32 cp)
        {
            for (guint i = 0; i < pairs->len; ++i) {
                CmapPair pair = g_array_index(pairs, CmapPair, i);
                if (pair.codepoint == cp)
                    return pair.glyph;
            }
            return 0;
        }

        static guint
        utf8_codepoints(const gchar *text, gunichar *out, guint capacity)
        {
            guint count = 0;
            for (const gchar *p = text; *p; p = g_utf8_next_char(p)) {
                if (count == capacity)
                    return capacity + 1;
                out[count++] = g_utf8_get_char(p);
            }
            return count;
        }

        static gboolean
        remove_table(Sfnt *font, guint32 tag)
        {
            for (guint i = 0; i < font->tables->len; ++i) {
                FontTable *table = g_ptr_array_index(font->tables, i);
                if (table->tag == tag) {
                    g_ptr_array_remove_index(font->tables, i);
                    return TRUE;
                }
            }
            return FALSE;
        }

        static gboolean
        validate_output(GBytes *bytes, const gchar *family, GArray *expected,
                        gboolean require_gsub, GError **error)
        {
            Sfnt output;
            if (!sfnt_parse(bytes, &output, error))
                return FALSE;
            gchar *actual_family = font_family(&output, error);
            if (!actual_family) {
                sfnt_clear(&output);
                return FALSE;
            }
            if (g_strcmp0(actual_family, family) != 0) {
                g_free(actual_family);
                sfnt_clear(&output);
                FONT_FAIL(FONT_ERR_INVALID, "Generated font family name did not validate.");
                return FALSE;
            }
            g_free(actual_family);
            GArray *mappings = g_array_new(FALSE, FALSE, sizeof(CmapPair));
            if (!cmap_read(&output, mappings, error)) {
                g_array_unref(mappings);
                sfnt_clear(&output);
                return FALSE;
            }
            for (guint i = 0; i < expected->len; ++i) {
                CmapPair want = g_array_index(expected, CmapPair, i);
                if (pair_lookup(mappings, want.codepoint) != want.glyph) {
                    g_array_unref(mappings);
                    sfnt_clear(&output);
                    FONT_FAIL(FONT_ERR_INVALID,
                              "Generated font is missing cmap mapping U+%04X.", want.codepoint);
                    return FALSE;
                }
            }
            g_array_unref(mappings);
            FontTable *gsub = sfnt_table(&output, tag4("GSUB"));
            if (require_gsub && !gsub) {
                sfnt_clear(&output);
                FONT_FAIL(FONT_ERR_INVALID, "Generated font is missing its GSUB table.");
                return FALSE;
            }
            if (gsub) {
                gsize length;
                const guint8 *data = table_data(&output, gsub, &length);
                GPtrArray *scripts = NULL, *features = NULL, *lookups = NULL;
                if (data && length >= 10 && u16(data) == 1 &&
                    u16(data + 2) <= 1 && (u16(data + 2) == 0 || length >= 14)) {
                    scripts = parse_scripts(data, length, u16(data + 4), error);
                    features = scripts ? parse_features(data, length, u16(data + 6), error) : NULL;
                    lookups = features ? parse_lookups(data, length, u16(data + 8), error) : NULL;
                }
                if (!scripts || !features || !lookups) {
                    if (scripts) g_ptr_array_unref(scripts);
                    if (features) g_ptr_array_unref(features);
                    if (lookups) g_ptr_array_unref(lookups);
                    sfnt_clear(&output);
                    if (!error || !*error)
                        FONT_FAIL(FONT_ERR_INVALID, "Generated font has an invalid GSUB table.");
                    return FALSE;
                }
                g_ptr_array_unref(scripts);
                g_ptr_array_unref(features);
                g_ptr_array_unref(lookups);
            }
            sfnt_clear(&output);
            return TRUE;
        }

        static gboolean
        write_exclusive(const gchar *path, const guint8 *data, gsize length,
                        gboolean *already_exists, GError **error)
        {
            *already_exists = FALSE;
        #ifdef G_OS_WIN32
            gunichar2 *wide = g_utf8_to_utf16(path, -1, NULL, NULL, error);
            if (!wide)
                return FALSE;
            HANDLE file = CreateFileW((LPCWSTR)wide, GENERIC_WRITE, 0, NULL,
                                      CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL);
            if (file == INVALID_HANDLE_VALUE) {
                DWORD code = GetLastError();
                g_free(wide);
                if (code == ERROR_FILE_EXISTS || code == ERROR_ALREADY_EXISTS) {
                    *already_exists = TRUE;
                    return TRUE;
                }
                FONT_FAIL(FONT_ERR_IO, "Cannot create %s (Windows error %lu).",
                          path, (gulong)code);
                return FALSE;
            }
            gsize written = 0;
            while (written < length) {
                DWORD chunk = (DWORD)MIN(length - written, (gsize)G_MAXUINT32);
                DWORD n = 0;
                if (!WriteFile(file, data + written, chunk, &n, NULL) || !n) {
                    DWORD code = GetLastError();
                    CloseHandle(file);
                    DeleteFileW((LPCWSTR)wide);
                    g_free(wide);
                    FONT_FAIL(FONT_ERR_IO, "Cannot write %s (Windows error %lu).",
                              path, (gulong)code);
                    return FALSE;
                }
                written += n;
            }
            if (!FlushFileBuffers(file)) {
                DWORD code = GetLastError();
                CloseHandle(file);
                DeleteFileW((LPCWSTR)wide);
                g_free(wide);
                FONT_FAIL(FONT_ERR_IO, "Cannot flush %s (Windows error %lu).",
                          path, (gulong)code);
                return FALSE;
            }
            CloseHandle(file);
            g_free(wide);
            return TRUE;
        #else
            gsize previous_size = 0;
            gchar *previous = NULL;
            if (g_file_get_contents(path, &previous, &previous_size, NULL)) {
                g_free(previous);
                *already_exists = TRUE;
                return TRUE;
            }
            if (!g_file_set_contents(path, (const gchar *)data, (gssize)length, error))
                return FALSE;
            return TRUE;
        #endif
        }

        static gboolean
        remove_file_path(const gchar *path)
        {
        #ifdef G_OS_WIN32
            gunichar2 *wide = g_utf8_to_utf16(path, -1, NULL, NULL, NULL);
            if (!wide)
                return FALSE;
            gboolean result = DeleteFileW((LPCWSTR)wide) != 0 ||
                              GetLastError() == ERROR_FILE_NOT_FOUND;
            g_free(wide);
            return result;
        #else
            return g_unlink(path) == 0 || errno == ENOENT;
        #endif
        }

        static gboolean
        remove_existing_file(const gchar *path, GError **error)
        {
        #ifdef G_OS_WIN32
            gunichar2 *wide = g_utf8_to_utf16(path, -1, NULL, NULL, error);
            if (!wide)
                return FALSE;
            if (!DeleteFileW((LPCWSTR)wide)) {
                DWORD code = GetLastError();
                g_free(wide);
                if (code == ERROR_FILE_NOT_FOUND || code == ERROR_PATH_NOT_FOUND)
                    return TRUE;
                FONT_FAIL(FONT_ERR_IO, "Cannot remove %s (Windows error %lu).",
                          path, (gulong)code);
                return FALSE;
            }
            g_free(wide);
            return TRUE;
        #else
            if (g_unlink(path) != 0 && errno != ENOENT) {
                FONT_FAIL(FONT_ERR_IO, "Cannot remove %s: %s.",
                          path, g_strerror(errno));
                return FALSE;
            }
            return TRUE;
        #endif
        }

        static gchar *
        write_unique_font(const gchar *directory, const gchar *stem,
                          const gchar *extension, GBytes *bytes,
                          GPtrArray *created, GError **error)
        {
            gsize length;
            const guint8 *data = g_bytes_get_data(bytes, &length);
            for (guint i = 1; i <= 999; ++i) {
                gchar *filename = i == 1 ? g_strdup_printf("%s.%s", stem, extension) :
                                  g_strdup_printf("%s-%u.%s", stem, i, extension);
                gchar *path = g_build_filename(directory, filename, NULL);
                g_free(filename);
                gboolean exists = FALSE;
                if (!write_exclusive(path, data, length, &exists, error)) {
                    g_free(path);
                    return NULL;
                }
                if (!exists) {
                    g_ptr_array_add(created, g_strdup(path));
                    return path;
                }
                g_free(path);
            }
            FONT_FAIL(FONT_ERR_IO, "Too many fonts with the same output name.");
            return NULL;
        }

        static gchar *
        license_file_stem(const gchar *family)
        {
            gchar *stem = g_strdup(family);
            for (gchar *p = stem; *p; ++p) {
                if (g_ascii_isspace((guchar)*p) || strchr("\\/:*?\"<>|", *p))
                    *p = '-';
            }
            return stem;
        }

        static gboolean
        copy_license_file(const gchar *source, const gchar *destination_directory,
                          const gchar *target_family, GPtrArray *created, GError **error)
        {
            static const gchar *names[] = {
                "OFL.txt", "LICENSE", "LICENSE.txt", "LICENSE.md", "COPYING"
            };
            gchar *parent = g_path_get_dirname(source);
            gchar *stem = license_file_stem(target_family);
            for (guint i = 0; i < G_N_ELEMENTS(names); ++i) {
                gchar *license = g_build_filename(parent, names[i], NULL);
                if (!g_file_test(license, G_FILE_TEST_IS_REGULAR)) {
                    g_free(license);
                    continue;
                }
                gchar *contents = NULL;
                gsize length = 0;
                if (!g_file_get_contents(license, &contents, &length, error)) {
                    g_free(license); g_free(parent); g_free(stem);
                    return FALSE;
                }
                gchar *name = g_strdup_printf("%s-%s", stem, names[i]);
                gchar *destination = g_build_filename(destination_directory, name, NULL);
                g_free(name);
                gboolean exists = FALSE;
                if (!write_exclusive(destination, (const guint8 *)contents, length,
                                     &exists, error)) {
                    g_free(contents); g_free(license); g_free(destination);
                    g_free(parent); g_free(stem);
                    return FALSE;
                }
                if (exists) {
                    gchar *existing = NULL;
                    gsize existing_len = 0;
                    gboolean same = g_file_get_contents(destination, &existing,
                                                         &existing_len, NULL) &&
                                    existing_len == length &&
                                    memcmp(existing, contents, length) == 0;
                    g_free(existing);
                    if (!same) {
                        FONT_FAIL(FONT_ERR_IO, "Cannot replace existing family license %s.",
                                  destination);
                        g_free(contents); g_free(license); g_free(destination);
                        g_free(parent); g_free(stem);
                        return FALSE;
                    }
                } else {
                    g_ptr_array_add(created, g_strdup(destination));
                }
                g_free(contents);
                g_free(license);
                g_free(destination);
                break;
            }
            g_free(parent);
            g_free(stem);
            return TRUE;
        }

        static void
        rollback_created(GPtrArray *created)
        {
            for (guint i = created->len; i > 0; --i)
                remove_file_path(g_ptr_array_index(created, i - 1));
        }

        static GtvGeneratedFont *
        generate_one(const gchar *source_path, const gchar *output_dir, gint charset,
                     GPtrArray *created, GError **error)
        {
            static const gchar *suffixes[] = {"TCVN3", "VNI", "VIQR"};
            if (charset < 1 || charset > 3) {
                FONT_FAIL(FONT_ERR_UNSUPPORTED,
                          "Only TCVN3, VNI Windows, and VIQR font generation are supported.");
                return NULL;
            }
            if (!font_extension_supported(source_path)) {
                FONT_FAIL(FONT_ERR_UNSUPPORTED, "Only TTF and OTF source fonts are supported.");
                return NULL;
            }
            GBytes *source = read_file_bytes(source_path, error);
            if (!source)
                return NULL;
            Sfnt font;
            if (!sfnt_parse(source, &font, error)) {
                g_bytes_unref(source);
                return NULL;
            }

            GArray *pairs = g_array_new(FALSE, FALSE, sizeof(CmapPair));
            if (!cmap_read(&font, pairs, error))
                goto failed;
            gchar *family = font_family(&font, error);
            gchar *style = family ? font_style(&font) : NULL;
            if (!family || !style)
                goto failed;
            gchar *target_family = g_strdup_printf("%s-%s", family, suffixes[charset - 1]);
            for (guint gi = 0; gi < G_N_ELEMENTS(VIETNAMESE_GROUPS); ++gi) {
                for (const gchar *p = VIETNAMESE_GROUPS[gi]; *p; p = g_utf8_next_char(p)) {
                    guint32 cp = g_utf8_get_char(p);
                    if (!pair_lookup(pairs, cp)) {
                        FONT_FAIL(FONT_ERR_INVALID,
                                  "Source font is missing required Vietnamese glyph U+%04X.", cp);
                        g_free(target_family);
                        g_free(family);
                        g_free(style);
                        goto failed;
                    }
                }
            }
            GHashTable *single_seen = g_hash_table_new(g_direct_hash, g_direct_equal);
            GArray *original_pairs = g_array_sized_new(FALSE, FALSE, sizeof(CmapPair), pairs->len);
            g_array_append_vals(original_pairs, pairs->data, pairs->len);
            GPtrArray *rules = g_ptr_array_new_with_free_func(ligature_rule_free);
            for (guint i = 0; i < original_pairs->len; ++i) {
                CmapPair original = g_array_index(original_pairs, CmapPair, i);
                if (!is_vietnamese_candidate(original.codepoint))
                    continue;
                gchar utf8[8] = {0};
                gint bytes = g_unichar_to_utf8(original.codepoint, utf8);
                utf8[bytes] = 0;
                gchar *converted = gtv_charset_convert_between_utf8(utf8, GTV_CHARSET_UNICODE,
                                                                    (GtvCharset)charset);
                if (!converted) {
                    FONT_FAIL(FONT_ERR_CONVERSION,
                              "Could not convert Unicode character U+%04X.", original.codepoint);
                    g_hash_table_unref(single_seen);
                    g_array_unref(original_pairs);
                    g_ptr_array_unref(rules);
                    g_free(target_family); g_free(family); g_free(style);
                    goto failed;
                }
                gunichar codepoints[8];
                guint n = utf8_codepoints(converted, codepoints, G_N_ELEMENTS(codepoints));
                g_free(converted);
                if (!n || n > G_N_ELEMENTS(codepoints)) {
                    FONT_FAIL(FONT_ERR_CONVERSION,
                              "Charset conversion returned an invalid character sequence.");
                    g_hash_table_unref(single_seen);
                    g_array_unref(original_pairs);
                    g_ptr_array_unref(rules);
                    g_free(target_family); g_free(family); g_free(style);
                    goto failed;
                }
                if (n == 1) {
                    gpointer previous = g_hash_table_lookup(single_seen,
                                                            GUINT_TO_POINTER(codepoints[0] + 1));
                    if (previous && GPOINTER_TO_UINT(previous) != original.glyph + 1u) {
                        FONT_FAIL(FONT_ERR_CONFLICT,
                                  "Charset maps multiple Unicode letters to U+%04X with different glyphs (%u, %u).",
                                  codepoints[0], GPOINTER_TO_UINT(previous) - 1,
                                  original.glyph);
                        g_hash_table_unref(single_seen);
                        g_array_unref(original_pairs);
                        g_ptr_array_unref(rules);
                        g_free(target_family); g_free(family); g_free(style);
                        goto failed;
                    }
                    g_hash_table_insert(single_seen, GUINT_TO_POINTER(codepoints[0] + 1),
                                        GUINT_TO_POINTER((guint)original.glyph + 1));
                    pair_set(pairs, codepoints[0], original.glyph);
                } else {
                    LigatureRule *rule = g_new0(LigatureRule, 1);
                    rule->glyphs = g_array_new(FALSE, FALSE, sizeof(guint16));
                    rule->replacement = original.glyph;
                    for (guint j = 0; j < n; ++j) {
                        guint16 glyph = pair_lookup(pairs, codepoints[j]);
                        if (!glyph) {
                            glyph = original.glyph;
                            pair_set(pairs, codepoints[j], glyph);
                        }
                        g_array_append_val(rule->glyphs, glyph);
                    }
                    g_ptr_array_add(rules, rule);
                }
            }
            g_hash_table_unref(single_seen);
            g_array_unref(original_pairs);
            FontTable *cmap_table = sfnt_table(&font, tag4("cmap"));
            gsize cmap_length;
            const guint8 *cmap_data = table_data(&font, cmap_table, &cmap_length);
            GBytes *source_cmap = cmap_data ? g_bytes_new(cmap_data, cmap_length) : NULL;
            GBytes *new_cmap = cmap_build(pairs, source_cmap, error);
            if (source_cmap)
                g_bytes_unref(source_cmap);
            if (!new_cmap) {
                g_ptr_array_unref(rules);
                g_free(target_family); g_free(family); g_free(style);
                goto failed;
            }
            GBytes *new_name = name_build(&font, target_family, suffixes[charset - 1], error);
            if (!new_name) {
                g_bytes_unref(new_cmap);
                g_ptr_array_unref(rules);
                g_free(target_family); g_free(family); g_free(style);
                goto failed;
            }
            sfnt_set_table(&font, tag4("cmap"), new_cmap);
            sfnt_set_table(&font, tag4("name"), new_name);
            g_bytes_unref(new_cmap);
            g_bytes_unref(new_name);
            GBytes *new_gsub = NULL;
            if (rules->len) {
                new_gsub = gsub_build(&font, rules, error);
                if (!new_gsub) {
                    g_ptr_array_unref(rules);
                    g_free(target_family); g_free(family); g_free(style);
                    goto failed;
                }
                sfnt_set_table(&font, tag4("GSUB"), new_gsub);
                g_bytes_unref(new_gsub);
            }
            g_ptr_array_unref(rules);
            remove_table(&font, tag4("DSIG"));
            GBytes *built = sfnt_build(&font, error);
            if (!built || !validate_output(built, target_family, pairs, new_gsub != NULL, error)) {
                if (built) g_bytes_unref(built);
                g_free(target_family); g_free(family); g_free(style);
                goto failed;
            }
            if (g_mkdir_with_parents(output_dir, 0755) != 0) {
                FONT_FAIL(FONT_ERR_IO, "Cannot create output directory %s: %s.",
                          output_dir, g_strerror(errno));
                g_bytes_unref(built);
                g_free(target_family); g_free(family); g_free(style);
                goto failed;
            }
            gchar *base = g_path_get_basename(source_path);
            gchar *extension = strrchr(base, '.');
            if (extension)
                *extension++ = 0;
            else
                extension = "ttf";
            gchar *output_stem = g_strdup_printf("%s-%s", base, suffixes[charset - 1]);
            gchar *path = write_unique_font(output_dir, output_stem, extension, built,
                                            created, error);
            g_bytes_unref(built);
            if (!path || !copy_license_file(source_path, output_dir, target_family,
                                            created, error)) {
                g_free(path); g_free(base); g_free(output_stem);
                g_free(target_family); g_free(family); g_free(style);
                goto failed;
            }
            GtvGeneratedFont *result = g_new0(GtvGeneratedFont, 1);
            result->path = path;
            result->family = target_family;
            result->style = style;
            result->charset = charset;
            g_free(base); g_free(output_stem);
            g_free(family);
            g_array_unref(pairs);
            sfnt_clear(&font);
            g_bytes_unref(source);
            return result;
        failed:
            g_array_unref(pairs);
            sfnt_clear(&font);
            g_bytes_unref(source);
            return NULL;
        }


GPtrArray *
gtv_font_builder_generate_variants(const gchar *const *source_paths,
                                   gsize source_count,
                                   const gchar *output_dir,
                                   gint charset,
                                   GError **error)
{
    if (!source_paths || !source_count || !output_dir || !*output_dir) {
        FONT_FAIL(FONT_ERR_INVALID, "A nonempty font selection and output directory are required.");
        return NULL;
    }
    if (source_count > G_MAXUINT) {
        FONT_FAIL(FONT_ERR_INVALID, "Too many selected font variants.");
        return NULL;
    }
    if (charset < 1 || charset > 3) {
        FONT_FAIL(FONT_ERR_UNSUPPORTED,
                  "Only TCVN3, VNI Windows, and VIQR font generation are supported.");
        return NULL;
    }

    gchar *family = NULL;
    GHashTable *seen_paths = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
    for (gsize i = 0; i < source_count; ++i) {
        const gchar *path = source_paths[i];
        if (!path || !font_extension_supported(path)) {
            FONT_FAIL(FONT_ERR_UNSUPPORTED, "Every selected source must be a TTF or OTF font.");
            g_hash_table_unref(seen_paths);
            g_free(family);
            return NULL;
        }
        gchar *canonical = g_canonicalize_filename(path, NULL);
        gchar *key = g_ascii_strdown(canonical, -1);
        g_free(canonical);
        if (g_hash_table_contains(seen_paths, key)) {
            FONT_FAIL(FONT_ERR_INVALID, "The selected font list contains a duplicate path.");
            g_free(key);
            g_hash_table_unref(seen_paths);
            g_free(family);
            return NULL;
        }
        g_hash_table_add(seen_paths, key);

        GBytes *bytes = read_file_bytes(path, error);
        if (!bytes) {
            g_hash_table_unref(seen_paths);
            g_free(family);
            return NULL;
        }
        Sfnt font;
        if (!sfnt_parse(bytes, &font, error)) {
            g_bytes_unref(bytes);
            g_hash_table_unref(seen_paths);
            g_free(family);
            return NULL;
        }
        gchar *selected_family = font_family(&font, error);
        sfnt_clear(&font);
        g_bytes_unref(bytes);
        if (!selected_family) {
            g_hash_table_unref(seen_paths);
            g_free(family);
            return NULL;
        }
        if (family && g_ascii_strcasecmp(family, selected_family) != 0) {
            FONT_FAIL(FONT_ERR_INVALID,
                      "All selected font variants must have the same OpenType family name.");
            g_free(selected_family);
            g_hash_table_unref(seen_paths);
            g_free(family);
            return NULL;
        }
        if (!family)
            family = selected_family;
        else
            g_free(selected_family);
    }
    g_hash_table_unref(seen_paths);
    g_free(family);

    GPtrArray *created = g_ptr_array_new_with_free_func(g_free);
    GPtrArray *generated =
        g_ptr_array_new_with_free_func((GDestroyNotify)gtv_generated_font_free);
    for (gsize i = 0; i < source_count; ++i) {
        GtvGeneratedFont *font = generate_one(source_paths[i], output_dir,
                                              charset, created, error);
        if (!font) {
            rollback_created(created);
            g_ptr_array_unref(generated);
            g_ptr_array_unref(created);
            return NULL;
        }
        g_ptr_array_add(generated, font);
    }
    g_ptr_array_unref(created);
    return generated;
}

GPtrArray *
gtv_font_builder_generate_family(const gchar *source_path,
                                 const gchar *output_dir,
                                 gint charset,
                                 GError **error)
{
    GPtrArray *variants = gtv_font_builder_discover_family(source_path, error);
    if (!variants)
        return NULL;
    const gchar **paths = g_new(const gchar *, variants->len);
    for (guint i = 0; i < variants->len; ++i)
        paths[i] = ((GtvFontVariant *)g_ptr_array_index(variants, i))->path;
    GPtrArray *generated = gtv_font_builder_generate_variants(paths, variants->len,
                                                               output_dir, charset, error);
    g_free(paths);
    g_ptr_array_unref(variants);
    return generated;
}


            GtvGeneratedFont *
            gtv_font_builder_inspect(const gchar *font_path, GError **error)
            {
                GBytes *bytes = read_file_bytes(font_path, error);
                if (!bytes)
                    return NULL;
                Sfnt font;
                if (!sfnt_parse(bytes, &font, error)) {
                    g_bytes_unref(bytes);
                    return NULL;
                }
                gchar *family = font_family(&font, error);
                if (!family) {
                    sfnt_clear(&font);
                    g_bytes_unref(bytes);
                    return NULL;
                }
                gchar *style = font_style(&font);
                GArray *pairs = g_array_new(FALSE, FALSE, sizeof(CmapPair));
                if (!cmap_read(&font, pairs, error)) {
                    g_array_unref(pairs);
                    g_free(family); g_free(style);
                    sfnt_clear(&font); g_bytes_unref(bytes);
                    return NULL;
                }
                FontTable *gsub = sfnt_table(&font, tag4("GSUB"));
                if (gsub) {
                    gsize length;
                    const guint8 *data = table_data(&font, gsub, &length);
                    GPtrArray *scripts = NULL, *features = NULL, *lookups = NULL;
                    if (data && length >= 10 && u16(data) == 1 &&
                        u16(data + 2) <= 1 && (u16(data + 2) == 0 || length >= 14)) {
                        scripts = parse_scripts(data, length, u16(data + 4), error);
                        features = scripts ? parse_features(data, length, u16(data + 6), error) : NULL;
                        lookups = features ? parse_lookups(data, length, u16(data + 8), error) : NULL;
                    }
                    if (!scripts || !features || !lookups) {
                        if (scripts) g_ptr_array_unref(scripts);
                        if (features) g_ptr_array_unref(features);
                        if (lookups) g_ptr_array_unref(lookups);
                        g_array_unref(pairs);
                        g_free(family); g_free(style);
                        sfnt_clear(&font); g_bytes_unref(bytes);
                        if (!error || !*error)
                            FONT_FAIL(FONT_ERR_INVALID, "Font has an invalid GSUB table.");
                        return NULL;
                    }
                    g_ptr_array_unref(scripts); g_ptr_array_unref(features); g_ptr_array_unref(lookups);
                }
                GtvGeneratedFont *result = g_new0(GtvGeneratedFont, 1);
                result->path = g_strdup(font_path);
                result->family = family;
                result->style = style;
                result->charset = charset_for_family(family);
                g_array_unref(pairs);
                sfnt_clear(&font);
                g_bytes_unref(bytes);
                return result;
            }

            static gboolean
            copy_renamed_license(const gchar *source, const gchar *source_family,
                                 const gchar *destination_family,
                                 GPtrArray *created, GError **error)
            {
                static const gchar *names[] = {
                    "OFL.txt", "LICENSE", "LICENSE.txt", "LICENSE.md", "COPYING"
                };
                gchar *parent = g_path_get_dirname(source);
                gchar *source_base = g_path_get_basename(source);
                gchar *source_stem = g_strdup(source_base);
                gchar *source_extension = strrchr(source_stem, '.');
                if (source_extension) *source_extension = 0;
                gchar *old_family_stem = license_file_stem(source_family);
                gchar *new_family_stem = license_file_stem(destination_family);
                for (guint i = 0; i < G_N_ELEMENTS(names); ++i) {
                    gchar *old_name = g_strdup_printf("%s-%s", old_family_stem, names[i]);
                    gchar *old_path = g_build_filename(parent, old_name, NULL);
                    g_free(old_name);
                    if (!g_file_test(old_path, G_FILE_TEST_IS_REGULAR)) {
                        g_free(old_path);
                        old_name = g_strdup_printf("%s-%s", source_stem, names[i]);
                        old_path = g_build_filename(parent, old_name, NULL);
                        g_free(old_name);
                        if (!g_file_test(old_path, G_FILE_TEST_IS_REGULAR)) {
                            g_free(old_path);
                            continue;
                        }
                    }
                    gchar *contents = NULL;
                    gsize length = 0;
                    if (!g_file_get_contents(old_path, &contents, &length, error)) {
                        g_free(old_path); goto fail;
                    }
                    gchar *new_name = g_strdup_printf("%s-%s", new_family_stem, names[i]);
                    gchar *new_path = g_build_filename(parent, new_name, NULL);
                    g_free(new_name);
                    gboolean exists = FALSE;
                    if (!write_exclusive(new_path, (const guint8 *)contents, length,
                                         &exists, error)) {
                        g_free(contents); g_free(old_path); g_free(new_path); goto fail;
                    }
                    if (exists) {
                        gchar *existing = NULL;
                        gsize existing_len = 0;
                        gboolean same = g_file_get_contents(new_path, &existing, &existing_len, NULL) &&
                                        existing_len == length && memcmp(existing, contents, length) == 0;
                        g_free(existing);
                        if (!same) {
                            FONT_FAIL(FONT_ERR_IO, "Cannot replace existing font license %s.", new_path);
                            g_free(contents); g_free(old_path); g_free(new_path); goto fail;
                        }
                    } else {
                        g_ptr_array_add(created, g_strdup(new_path));
                    }
                    g_free(contents); g_free(old_path); g_free(new_path);
                    break;
                }
                g_free(parent); g_free(source_base);
                g_free(source_stem); g_free(old_family_stem); g_free(new_family_stem);
                return TRUE;
            fail:
                g_free(parent); g_free(source_base);
                g_free(source_stem); g_free(old_family_stem); g_free(new_family_stem);
                return FALSE;
            }

            GtvGeneratedFont *
            gtv_font_builder_rename(const gchar *font_path, const gchar *new_base_name,
                                    GError **error)
            {
                GtvGeneratedFont *info = gtv_font_builder_inspect(font_path, error);
                if (!info)
                    return NULL;
                if (!info->charset) {
                    FONT_FAIL(FONT_ERR_UNSUPPORTED,
                              "Only GoTV-generated fonts with a known charset can be renamed.");
                    gtv_generated_font_free(info);
                    return NULL;
                }
                gchar *base = g_strdup(new_base_name ? new_base_name : "");
                g_strstrip(base);
                gunichar2 *wide = g_utf8_to_utf16(base, -1, NULL, NULL, NULL);
                if (!*base || !wide) {
                    g_free(wide); g_free(base); gtv_generated_font_free(info);
                    FONT_FAIL(FONT_ERR_INVALID, "Font family name is invalid.");
                    return NULL;
                }
                guint units = 0;
                for (gunichar2 *p = wide; *p; ++p) {
                    ++units;
                    gunichar cp = *p;
                    if (cp < 32 || cp == '/' || cp == '\\' || cp == ':' || cp == '*' ||
                        cp == '?' || cp == '"' || cp == '<' || cp == '>' || cp == '|') {
                        g_free(wide); g_free(base); gtv_generated_font_free(info);
                        FONT_FAIL(FONT_ERR_INVALID, "Font family name contains invalid characters.");
                        return NULL;
                    }
                }
                g_free(wide);
                if (units > 128) {
                    g_free(base); gtv_generated_font_free(info);
                    FONT_FAIL(FONT_ERR_INVALID, "Font family name is too long (maximum 128 UTF-16 units).");
                    return NULL;
                }
                static const gchar *suffixes[] = {"TCVN3", "VNI", "VIQR"};
                const gchar *suffix = suffixes[info->charset - 1];
                gchar *expected_suffix = g_strdup_printf("-%s", suffix);
                if (g_str_has_suffix(base, expected_suffix))
                    base[strlen(base) - strlen(expected_suffix)] = 0;
                g_free(expected_suffix);
                if (!*base) {
                    g_free(base); gtv_generated_font_free(info);
                    FONT_FAIL(FONT_ERR_INVALID, "Font family name must contain a name before the charset.");
                    return NULL;
                }
                gchar *family = g_strdup_printf("%s-%s", base, suffix);
                if (g_strcmp0(family, info->family) == 0) {
                    g_free(base); g_free(family);
                    return info;
                }
                GBytes *source = read_file_bytes(font_path, error);
                if (!source) {
                    g_free(base); g_free(family); gtv_generated_font_free(info);
                    return NULL;
                }
                Sfnt font;
                if (!sfnt_parse(source, &font, error)) {
                    g_bytes_unref(source); g_free(base); g_free(family);
                    gtv_generated_font_free(info);
                    return NULL;
                }
                GBytes *names = name_build(&font, family, suffix, error);
                if (!names) {
                    sfnt_clear(&font); g_bytes_unref(source); g_free(base); g_free(family);
                    gtv_generated_font_free(info);
                    return NULL;
                }
                sfnt_set_table(&font, tag4("name"), names);
                g_bytes_unref(names);
                remove_table(&font, tag4("DSIG"));
                GBytes *built = sfnt_build(&font, error);
                GArray *no_expected = g_array_new(FALSE, FALSE, sizeof(CmapPair));
                if (!built || !validate_output(built, family, no_expected, FALSE, error)) {
                    if (built) g_bytes_unref(built);
                    g_array_unref(no_expected); sfnt_clear(&font); g_bytes_unref(source);
                    g_free(base); g_free(family); gtv_generated_font_free(info);
                    return NULL;
                }
                g_array_unref(no_expected);
                gchar *directory = g_path_get_dirname(font_path);
                gchar *output_stem = g_strdup(family);
                for (gchar *p = output_stem; *p; ++p)
                    if (*p == ' ') *p = '-';
                gchar *basename = g_path_get_basename(font_path);
                gchar *extension = strrchr(basename, '.');
                if (extension) *extension++ = 0;
                else extension = "ttf";
                GPtrArray *created = g_ptr_array_new_with_free_func(g_free);
                gchar *output = write_unique_font(directory, output_stem, extension,
                                                  built, created, error);
                g_bytes_unref(built);
                if (!output || !copy_renamed_license(font_path, info->family,
                                                      family, created, error)) {
                    rollback_created(created);
                    g_ptr_array_unref(created);
                    g_free(output); g_free(directory); g_free(output_stem); g_free(basename);
                    sfnt_clear(&font); g_bytes_unref(source); g_free(base); g_free(family);
                    gtv_generated_font_free(info);
                    return NULL;
                }
                GtvGeneratedFont *result = g_new0(GtvGeneratedFont, 1);
                result->path = output;
                result->family = family;
                result->style = g_strdup(info->style);
                result->charset = info->charset;
                g_ptr_array_unref(created);
                g_free(directory); g_free(output_stem); g_free(basename);
                sfnt_clear(&font); g_bytes_unref(source);
                g_free(base);
                gtv_generated_font_free(info);
                return result;
            }

            gboolean
            gtv_font_builder_remove_license_files(const gchar *font_path, GError **error)
            {
                static const gchar *names[] = {
                    "OFL.txt", "LICENSE", "LICENSE.txt", "LICENSE.md", "COPYING"
                };
                GtvGeneratedFont *font = gtv_font_builder_inspect(font_path, error);
                if (!font)
                    return FALSE;
                gchar *directory = g_path_get_dirname(font_path);
                gchar *basename = g_path_get_basename(font_path);
                gchar *extension = strrchr(basename, '.');
                if (extension)
                    *extension = 0;
                gchar *family_stem = license_file_stem(font->family);
                gchar *target_path = g_canonicalize_filename(font_path, NULL);
                GError *local = NULL;
                GDir *dir = g_dir_open(directory, 0, &local);
                if (!dir) {
                    g_propagate_prefixed_error(error, local,
                                               "Cannot inspect font family directory: ");
                    g_free(target_path); g_free(family_stem); g_free(basename);
                    g_free(directory); gtv_generated_font_free(font);
                    return FALSE;
                }
                gboolean family_has_other_fonts = FALSE;
                const gchar *entry;
                while ((entry = g_dir_read_name(dir))) {
                    gchar *lower = g_ascii_strdown(entry, -1);
                    gboolean supported = g_str_has_suffix(lower, ".ttf") ||
                                         g_str_has_suffix(lower, ".otf");
                    g_free(lower);
                    if (!supported)
                        continue;
                    gchar *path = g_build_filename(directory, entry, NULL);
                    gchar *canonical = g_canonicalize_filename(path, NULL);
                    if (g_strcmp0(canonical, target_path) != 0) {
                        GError *inspect_error = NULL;
                        GtvGeneratedFont *sibling =
                            gtv_font_builder_inspect(path, &inspect_error);
                        if (sibling && g_strcmp0(sibling->family, font->family) == 0)
                            family_has_other_fonts = TRUE;
                        gtv_generated_font_free(sibling);
                        g_clear_error(&inspect_error);
                    }
                    g_free(canonical);
                    g_free(path);
                    if (family_has_other_fonts)
                        break;
                }
                g_dir_close(dir);
                g_free(target_path);
                for (guint i = 0; i < G_N_ELEMENTS(names); ++i) {
                    gchar *name = g_strdup_printf("%s-%s", basename, names[i]);
                    gchar *path = g_build_filename(directory, name, NULL);
                    if (!remove_existing_file(path, error)) {
                        g_free(path); g_free(name);
                        g_free(family_stem); g_free(basename); g_free(directory);
                        gtv_generated_font_free(font);
                        return FALSE;
                    }
                    g_free(path); g_free(name);
                    if (family_has_other_fonts)
                        continue;
                    name = g_strdup_printf("%s-%s", family_stem, names[i]);
                    path = g_build_filename(directory, name, NULL);
                    if (!remove_existing_file(path, error)) {
                        g_free(path); g_free(name);
                        g_free(family_stem); g_free(basename); g_free(directory);
                        gtv_generated_font_free(font);
                        return FALSE;
                    }
                    g_free(path); g_free(name);
                }
                g_free(family_stem);
                g_free(basename);
                g_free(directory);
                gtv_generated_font_free(font);
                return TRUE;
            }
