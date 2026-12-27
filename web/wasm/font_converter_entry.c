#include "../../windows/font_builder.c"

static guint32 font_output_length;
static const gchar *font_error_message;
static gchar *font_output_family;

static GBytes *
convert_font_memory(const guint8 *input, gsize input_length, gint charset,
                    GError **error)
{
    GBytes *source = NULL;
    GBytes *source_cmap = NULL;
    GBytes *new_cmap = NULL;
    GBytes *new_name = NULL;
    GBytes *new_gsub = NULL;
    GBytes *built = NULL;
    Sfnt font = {0};
    GArray *pairs = NULL;
    GArray *original_pairs = NULL;
    GHashTable *single_seen = NULL;
    GPtrArray *rules = NULL;
    gchar *family = NULL;
    gchar *style = NULL;
    gchar *target_family = NULL;

    if (charset < GTV_CHARSET_TCVN3 || charset > GTV_CHARSET_VIQR) {
        FONT_FAIL(FONT_ERR_UNSUPPORTED,
                  "Only TCVN3, VNI Windows, and VIQR font generation are supported.");
        goto cleanup;
    }
    if (!input || input_length > MAX_FONT_SIZE) {
        FONT_FAIL(FONT_ERR_INVALID, "OpenType font has an invalid size.");
        goto cleanup;
    }
    source = g_bytes_new(input, input_length);
    if (!source || !sfnt_parse(source, &font, error))
        goto cleanup;

    pairs = g_array_new(FALSE, FALSE, sizeof(CmapPair));
    if (!pairs || !cmap_read(&font, pairs, error))
        goto cleanup;
    family = font_family(&font, error);
    style = family ? font_style(&font) : NULL;
    if (!family || !style)
        goto cleanup;

    static const gchar *suffixes[] = {"TCVN3", "VNI", "VIQR"};
    target_family = g_strdup_printf("%s-%s", family, suffixes[charset - 1]);
    if (!target_family)
        goto cleanup;
    for (guint gi = 0; gi < G_N_ELEMENTS(VIETNAMESE_GROUPS); ++gi) {
        for (const gchar *p = VIETNAMESE_GROUPS[gi]; *p; p = g_utf8_next_char(p)) {
            guint32 cp = g_utf8_get_char(p);
            if (!pair_lookup(pairs, cp)) {
                FONT_FAIL(FONT_ERR_INVALID,
                          "Source font is missing required Vietnamese glyph U+%04X.", cp);
                goto cleanup;
            }
        }
    }

    single_seen = g_hash_table_new(g_direct_hash, g_direct_equal);
    original_pairs = g_array_sized_new(FALSE, FALSE, sizeof(CmapPair), pairs->len);
    rules = g_ptr_array_new_with_free_func(ligature_rule_free);
    if (!single_seen || !original_pairs || !rules)
        goto cleanup;
    g_array_append_vals(original_pairs, pairs->data, pairs->len);
    for (guint i = 0; i < original_pairs->len; ++i) {
        CmapPair original = g_array_index(original_pairs, CmapPair, i);
        if (!is_vietnamese_candidate(original.codepoint))
            continue;
        gchar utf8[8] = {0};
        gint bytes = g_unichar_to_utf8(original.codepoint, utf8);
        utf8[bytes] = 0;
        gchar *converted = gtv_charset_convert_between_utf8(
            utf8, GTV_CHARSET_UNICODE, (GtvCharset)charset);
        if (!converted) {
            FONT_FAIL(FONT_ERR_CONVERSION,
                      "Could not convert Unicode character U+%04X.", original.codepoint);
            goto cleanup;
        }
        gunichar codepoints[8];
        guint count = utf8_codepoints(converted, codepoints, G_N_ELEMENTS(codepoints));
        g_free(converted);
        if (!count || count > G_N_ELEMENTS(codepoints)) {
            FONT_FAIL(FONT_ERR_CONVERSION,
                      "Charset conversion returned an invalid character sequence.");
            goto cleanup;
        }
        if (count == 1) {
            gpointer previous = g_hash_table_lookup(
                single_seen, GUINT_TO_POINTER(codepoints[0] + 1));
            if (previous &&
                GPOINTER_TO_UINT(previous) != original.glyph + 1u) {
                FONT_FAIL(FONT_ERR_CONFLICT,
                          "Charset maps multiple Unicode letters to U+%04X with different glyphs.",
                          codepoints[0]);
                goto cleanup;
            }
            g_hash_table_insert(single_seen,
                                GUINT_TO_POINTER(codepoints[0] + 1),
                                GUINT_TO_POINTER((guint)original.glyph + 1));
            pair_set(pairs, codepoints[0], original.glyph);
        } else {
            LigatureRule *rule = g_new0(LigatureRule, 1);
            if (!rule)
                goto cleanup;
            rule->glyphs = g_array_new(FALSE, FALSE, sizeof(guint16));
            rule->replacement = original.glyph;
            if (!rule->glyphs) {
                g_free(rule);
                goto cleanup;
            }
            for (guint j = 0; j < count; ++j) {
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

    FontTable *cmap_table = sfnt_table(&font, tag4("cmap"));
    gsize cmap_length = 0;
    const guint8 *cmap_data = table_data(&font, cmap_table, &cmap_length);
    if (cmap_data)
        source_cmap = g_bytes_new(cmap_data, cmap_length);
    new_cmap = cmap_build(pairs, source_cmap, error);
    if (!new_cmap)
        goto cleanup;
    new_name = name_build(&font, target_family, suffixes[charset - 1], error);
    if (!new_name)
        goto cleanup;
    sfnt_set_table(&font, tag4("cmap"), new_cmap);
    sfnt_set_table(&font, tag4("name"), new_name);
    if (rules->len) {
        new_gsub = gsub_build(&font, rules, error);
        if (!new_gsub)
            goto cleanup;
        sfnt_set_table(&font, tag4("GSUB"), new_gsub);
    }
    remove_table(&font, tag4("DSIG"));
    built = sfnt_build(&font, error);
    if (!built || !validate_output(built, target_family, pairs,
                                   new_gsub != NULL, error)) {
        if (built)
            g_bytes_unref(built);
        built = NULL;
    } else {
        font_output_family = target_family;
        target_family = NULL;
    }

cleanup:
    if (rules)
        g_ptr_array_unref(rules);
    if (single_seen)
        g_hash_table_unref(single_seen);
    if (original_pairs)
        g_array_unref(original_pairs);
    if (pairs)
        g_array_unref(pairs);
    if (source_cmap)
        g_bytes_unref(source_cmap);
    if (new_cmap)
        g_bytes_unref(new_cmap);
    if (new_name)
        g_bytes_unref(new_name);
    if (new_gsub)
        g_bytes_unref(new_gsub);
    if (font.tables)
        sfnt_clear(&font);
    if (source)
        g_bytes_unref(source);
    g_free(target_family);
    g_free(style);
    g_free(family);
    return built;
}

__attribute__((export_name("font_wasm_alloc")))
guint32
font_wasm_alloc(guint32 size)
{
    return (guint32)(uintptr_t)g_malloc(size);
}

__attribute__((export_name("font_wasm_convert")))
guint32
font_wasm_convert(guint32 input_ptr, guint32 input_length, gint charset)
{
    font_output_length = 0;
    font_error_message = NULL;
    g_free(font_output_family);
    font_output_family = NULL;
    GError *error = NULL;
    GBytes *font = convert_font_memory((const guint8 *)(uintptr_t)input_ptr,
                                       input_length, charset, &error);
    if (!font) {
        font_error_message = error && error->message
            ? error->message : "Font conversion failed.";
        return 0;
    }
    gsize output_length = 0;
    gconstpointer output = g_bytes_get_data(font, &output_length);
    if (!output || output_length > G_MAXUINT32) {
        font_error_message = "Generated font exceeds the WebAssembly output limit.";
        return 0;
    }
    font_output_length = (guint32)output_length;
    return (guint32)(uintptr_t)output;
}

__attribute__((export_name("font_wasm_output_length")))
guint32
font_wasm_output_length(void)
{
    return font_output_length;
}

__attribute__((export_name("font_wasm_error")))
guint32
font_wasm_error(void)
{
    return (guint32)(uintptr_t)font_error_message;
}

__attribute__((export_name("font_wasm_family")))
guint32
font_wasm_family(void)
{
    return (guint32)(uintptr_t)font_output_family;
}
