#include "internal.h"

/* Global maps */
static GHashTable *char_info_map = NULL; // gunichar (as gpointer) -> CharInfo*
static GHashTable *reverse_map = NULL;   // key string "bare:dia:tone:upper" -> gunichar
typedef struct {
    gchar *encoded;
    gchar *decoded;
} CharsetDecodeToken;
static GPtrArray *decode_tokens[4] = { NULL, NULL, NULL, NULL };
static GHashTable *decode_token_buckets[4] = { NULL, NULL, NULL, NULL };

static void charset_decode_token_free(gpointer data) {
    CharsetDecodeToken *token = data;
    g_free(token->encoded);
    g_free(token->decoded);
    g_free(token);
}

static gint charset_decode_token_cmp(gconstpointer a, gconstpointer b) {
    const CharsetDecodeToken *ta = *(const CharsetDecodeToken * const *)a;
    const CharsetDecodeToken *tb = *(const CharsetDecodeToken * const *)b;
    gsize la = strlen(ta->encoded), lb = strlen(tb->encoded);
    if (la != lb) return la > lb ? -1 : 1;
    gint encoded_cmp = strcmp(ta->encoded, tb->encoded);
    if (encoded_cmp) return encoded_cmp;
    gboolean upper_a = g_unichar_isupper(g_utf8_get_char(ta->decoded));
    gboolean upper_b = g_unichar_isupper(g_utf8_get_char(tb->decoded));
    if (upper_a != upper_b) return upper_a ? 1 : -1;
    return strcmp(ta->decoded, tb->decoded);
}

gchar* reverse_key(gunichar bare, int dia, int tone, gboolean upper){
    return g_strdup_printf("%u:%d:%d:%d", (guint)bare, dia, tone, upper?1:0);
}

void register_char(gunichar ch, gunichar bare, int dia, int tone, gboolean upper){
    CharInfo *info = g_new(CharInfo,1);
    info->bare=bare; info->diacritic=dia; info->tone=tone; info->is_upper=upper;
    g_hash_table_insert(char_info_map, GUINT_TO_POINTER((guint)ch), info);
    gchar *k = reverse_key(bare,dia,tone,upper);
    g_hash_table_insert(reverse_map, k, GUINT_TO_POINTER((guint)ch));
}

void init_charset(void){
    if (char_info_map) return;
    char_info_map = g_hash_table_new(g_direct_hash, g_direct_equal);
    reverse_map = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
    // lower groups - strings UTF-8
    struct { gunichar bare; int dia; const char *utf8; } lower[] = {
        {'a', DIAC_NONE, "aáàảãạ"},
        {'a', DIAC_BREVE, "ăắằẳẵặ"},
        {'a', DIAC_CIRCUMFLEX, "âấầẩẫậ"},
        {'e', DIAC_NONE, "eéèẻẽẹ"},
        {'e', DIAC_CIRCUMFLEX, "êếềểễệ"},
        {'i', DIAC_NONE, "iíìỉĩị"},
        {'o', DIAC_NONE, "oóòỏõọ"},
        {'o', DIAC_CIRCUMFLEX, "ôốồổỗộ"},
        {'o', DIAC_HORN, "ơớờởỡợ"},
        {'u', DIAC_NONE, "uúùủũụ"},
        {'u', DIAC_HORN, "ưứừửữự"},
        {'y', DIAC_NONE, "yýỳỷỹỵ"},
        {0,0,NULL}
    };
    for(int i=0; lower[i].utf8; i++){
        glong len;
        gunichar *ucs = g_utf8_to_ucs4(lower[i].utf8, -1, NULL, &len, NULL);
        for(int t=0; t<len; t++){
            register_char(ucs[t], lower[i].bare, lower[i].dia, t, FALSE);
        }
        g_free(ucs);
    }
    struct { gunichar bare; int dia; const char *utf8; } upper[] = {
        {'a', DIAC_NONE, "AÁÀẢÃẠ"},
        {'a', DIAC_BREVE, "ĂẮẰẲẴẶ"},
        {'a', DIAC_CIRCUMFLEX, "ÂẤẦẨẪẬ"},
        {'e', DIAC_NONE, "EÉÈẺẼẸ"},
        {'e', DIAC_CIRCUMFLEX, "ÊẾỀỂỄỆ"},
        {'i', DIAC_NONE, "IÍÌỈĨỊ"},
        {'o', DIAC_NONE, "OÓÒỎÕỌ"},
        {'o', DIAC_CIRCUMFLEX, "ÔỐỒỔỖỘ"},
        {'o', DIAC_HORN, "ƠỚỜỞỠỢ"},
        {'u', DIAC_NONE, "UÚÙỦŨỤ"},
        {'u', DIAC_HORN, "ƯỨỪỬỮỰ"},
        {'y', DIAC_NONE, "YÝỲỶỸỴ"},
        {0,0,NULL}
    };
    for(int i=0; upper[i].utf8; i++){
        glong len;
        gunichar *ucs = g_utf8_to_ucs4(upper[i].utf8, -1, NULL, &len, NULL);
        for(int t=0; t<len; t++){
            register_char(ucs[t], upper[i].bare, upper[i].dia, t, TRUE);
        }
        g_free(ucs);
    }
    register_char('d', 'd', DIAC_NONE, TONE_NONE, FALSE);
    register_char(0x0111, 'd', DIAC_STROKE, TONE_NONE, FALSE); // đ
    register_char('D', 'd', DIAC_NONE, TONE_NONE, TRUE);
    register_char(0x0110, 'd', DIAC_STROKE, TONE_NONE, TRUE); // Đ

    for (guint cs = GTV_CHARSET_TCVN3; cs <= GTV_CHARSET_VIQR; cs++) {
        GHashTableIter iter;
        gpointer key;
        decode_tokens[cs] = g_ptr_array_new_with_free_func(charset_decode_token_free);
        g_hash_table_iter_init(&iter, char_info_map);
        while (g_hash_table_iter_next(&iter, &key, NULL)) {
            gunichar ch = (gunichar)GPOINTER_TO_UINT(key);
            gchar decoded[7] = {0};
            g_unichar_to_utf8(ch, decoded);
            gchar *encoded = gtv_charset_convert_utf8(decoded, (GtvCharset)cs);
            if (g_strcmp0(encoded, decoded) != 0 || (ch >= 0x80 && encoded)) {
                CharsetDecodeToken *token = g_new0(CharsetDecodeToken, 1);
                token->encoded = encoded;
                token->decoded = g_strdup(decoded);
                g_ptr_array_add(decode_tokens[cs], token);
            } else {
                g_free(encoded);
            }
        }
        g_ptr_array_sort(decode_tokens[cs], charset_decode_token_cmp);
        decode_token_buckets[cs] = g_hash_table_new_full(g_direct_hash, g_direct_equal,
                                                          NULL, (GDestroyNotify)g_ptr_array_unref);
        for (guint i = 0; i < decode_tokens[cs]->len; i++) {
            CharsetDecodeToken *token = g_ptr_array_index(decode_tokens[cs], i);
            gunichar first = g_utf8_get_char(token->encoded);
            GPtrArray *bucket = g_hash_table_lookup(decode_token_buckets[cs], GUINT_TO_POINTER(first));
            if (!bucket) {
                bucket = g_ptr_array_new();
                g_hash_table_insert(decode_token_buckets[cs], GUINT_TO_POINTER(first), bucket);
            }
            g_ptr_array_add(bucket, token);
        }
    }
}

CharInfo* get_info(gunichar c){
    return (CharInfo*)g_hash_table_lookup(char_info_map, GUINT_TO_POINTER((guint)c));
}
gboolean lookup_char(gunichar bare, int dia, int tone, gboolean upper, gunichar *out){
    gchar *k = reverse_key(bare,dia,tone,upper);
    gpointer v = g_hash_table_lookup(reverse_map, k);
    g_free(k);
    if (!v) return FALSE;
    *out = (gunichar)GPOINTER_TO_UINT(v);
    return TRUE;
}
gboolean is_vowel(gunichar c){
    CharInfo *info = get_info(c);
    if (!info) return FALSE;
    if (info->bare == 'd') return FALSE;
    return TRUE;
}
gunichar to_lower_g(gunichar c){ return g_unichar_tolower(c); }
gint get_tone(gunichar c){ CharInfo *i=get_info(c); return i?i->tone:TONE_NONE; }
gint get_diac(gunichar c){ CharInfo *i=get_info(c); return i?i->diacritic:DIAC_NONE; }
gunichar bare_lower(gunichar c){ CharInfo *i=get_info(c); if(i) return i->bare; return to_lower_g(c); }

static int charset_group_idx(gunichar bare, int dia) {
    switch (bare) {
        case 'a':
            if (dia == DIAC_NONE) return 0;
            if (dia == DIAC_BREVE) return 1;
            if (dia == DIAC_CIRCUMFLEX) return 2;
            break;
        case 'e':
            if (dia == DIAC_NONE) return 3;
            if (dia == DIAC_CIRCUMFLEX) return 4;
            break;
        case 'i':
            if (dia == DIAC_NONE) return 5;
            break;
        case 'o':
            if (dia == DIAC_NONE) return 6;
            if (dia == DIAC_CIRCUMFLEX) return 7;
            if (dia == DIAC_HORN) return 8;
            break;
        case 'u':
            if (dia == DIAC_NONE) return 9;
            if (dia == DIAC_HORN) return 10;
            break;
        case 'y':
            if (dia == DIAC_NONE) return 11;
            break;
        default:
            break;
    }
    return -1;
}

/* Tone order in engine: 0=none, 1=sac, 2=huyen, 3=hoi, 4=nga, 5=nang */
static void append_vni(GString *out, gunichar ch) {
    CharInfo *info = get_info(ch);
    if (!info) { g_string_append_unichar(out, ch); return; }
    if (info->bare == 'd') {
        if (info->diacritic == DIAC_STROKE)
            g_string_append_unichar(out, info->is_upper ? 0x00D1 : 0x00F1);
        else
            g_string_append_unichar(out, ch);
        return;
    }
    int t = info->tone;
    gboolean up = info->is_upper;
    if (info->bare == 'i' && info->diacritic == DIAC_NONE) {
        static const guint16 i_lo[6] = { 'i', 0x00ED, 0x00EC, 0x00E6, 0x00F3, 0x00F2 };
        static const guint16 i_up[6] = { 'I', 0x00CD, 0x00CC, 0x00C6, 0x00D3, 0x00D2 };
        g_string_append_unichar(out, up ? i_up[t] : i_lo[t]);
        return;
    }
    if (info->bare == 'y' && info->diacritic == DIAC_NONE && t == TONE_NANG) {
        g_string_append_unichar(out, up ? 0x00CE : 0x00EE);
        return;
    }
    static const guint16 tone_lo[6] = { 0, 0x00F9, 0x00F8, 0x00FB, 0x00F5, 0x00EF };
    static const guint16 tone_up[6] = { 0, 0x00D9, 0x00D8, 0x00DB, 0x00D5, 0x00CF };
    static const guint16 circ_lo[6] = { 0x00E2, 0x00E1, 0x00E0, 0x00E5, 0x00E3, 0x00E4 };
    static const guint16 circ_up[6] = { 0x00C2, 0x00C1, 0x00C0, 0x00C5, 0x00C3, 0x00C4 };
    static const guint16 brev_lo[6] = { 0x00EA, 0x00E9, 0x00E8, 0x00FA, 0x00FC, 0x00EB };
    static const guint16 brev_up[6] = { 0x00CA, 0x00C9, 0x00C8, 0x00DA, 0x00DC, 0x00CB };

    gunichar base = up ? (gunichar)g_ascii_toupper((gchar)info->bare) : info->bare;
    if (info->diacritic == DIAC_HORN) {
        base = (info->bare == 'o') ? (up ? 0x00D4 : 0x00F4) : (up ? 0x00D6 : 0x00F6);
        g_string_append_unichar(out, base);
        if (t > 0) g_string_append_unichar(out, up ? tone_up[t] : tone_lo[t]);
    } else if (info->diacritic == DIAC_CIRCUMFLEX) {
        g_string_append_unichar(out, base);
        g_string_append_unichar(out, up ? circ_up[t] : circ_lo[t]);
    } else if (info->diacritic == DIAC_BREVE) {
        g_string_append_unichar(out, base);
        g_string_append_unichar(out, up ? brev_up[t] : brev_lo[t]);
    } else {
        g_string_append_unichar(out, base);
        if (t > 0) g_string_append_unichar(out, up ? tone_up[t] : tone_lo[t]);
    }
}

static void append_tcvn3(GString *out, gunichar ch) {
    CharInfo *info = get_info(ch);
    if (!info) { g_string_append_unichar(out, ch); return; }
    if (info->bare == 'd') {
        if (info->diacritic == DIAC_STROKE)
            g_string_append_unichar(out, info->is_upper ? 0x00A7 : 0x00AE);
        else
            g_string_append_unichar(out, ch);
        return;
    }
    int gi = charset_group_idx(info->bare, info->diacritic);
    if (gi < 0) { g_string_append_unichar(out, ch); return; }
    if (info->is_upper && info->tone == TONE_NONE) {
        static const guint16 up_plain[12] = {
            'A', 0x00A1, 0x00A2, 'E', 0x00A3, 'I', 'O', 0x00A4, 0x00A5, 'U', 0x00A6, 'Y'
        };
        g_string_append_unichar(out, up_plain[gi]);
        return;
    }
    /* TCVN3 lowercase table: 12 vowel groups x 6 tones (none, sac, huyen, hoi, nga, nang) */
    static const guint16 lo_tbl[12][6] = {
        { 'a',    0x00B8, 0x00B5, 0x00B6, 0x00B7, 0x00B9 }, /* a */
        { 0x00A8, 0x00BE, 0x00BB, 0x00BC, 0x00BD, 0x00C6 }, /* ă */
        { 0x00A9, 0x00CA, 0x00C7, 0x00C8, 0x00C9, 0x00CB }, /* â */
        { 'e',    0x00D0, 0x00CC, 0x00CE, 0x00CF, 0x00D1 }, /* e */
        { 0x00AA, 0x00D5, 0x00D2, 0x00D3, 0x00D4, 0x00D6 }, /* ê */
        { 'i',    0x00DD, 0x00D7, 0x00D8, 0x00DC, 0x00DE }, /* i */
        { 'o',    0x00E3, 0x00DF, 0x00E1, 0x00E2, 0x00E4 }, /* o */
        { 0x00AB, 0x00E8, 0x00E5, 0x00E6, 0x00E7, 0x00E9 }, /* ô */
        { 0x00AC, 0x00ED, 0x00EA, 0x00EB, 0x00EC, 0x00EE }, /* ơ */
        { 'u',    0x00F3, 0x00EF, 0x00F1, 0x00F2, 0x00F4 }, /* u */
        { 0x00AD, 0x00F8, 0x00F5, 0x00F6, 0x00F7, 0x00F9 }, /* ư */
        { 'y',    0x00FD, 0x00FA, 0x00FB, 0x00FC, 0x00FE }  /* y */
    };
    g_string_append_unichar(out, lo_tbl[gi][info->tone]);
}

static void append_viqr(GString *out, gunichar ch) {
    CharInfo *info = get_info(ch);
    if (!info) { g_string_append_unichar(out, ch); return; }
    if (info->bare == 'd') {
        if (info->diacritic == DIAC_STROKE)
            g_string_append(out, info->is_upper ? "DD" : "dd");
        else
            g_string_append_unichar(out, ch);
        return;
    }
    g_string_append_c(out, info->is_upper ? g_ascii_toupper((gchar)info->bare) : (gchar)info->bare);
    if (info->diacritic == DIAC_CIRCUMFLEX) g_string_append_c(out, '^');
    else if (info->diacritic == DIAC_BREVE) g_string_append_c(out, '(');
    else if (info->diacritic == DIAC_HORN) g_string_append_c(out, '+');
    static const char tone_ch[6] = { 0, '\'', '`', '?', '~', '.' };
    if (info->tone > 0 && info->tone < 6) g_string_append_c(out, tone_ch[info->tone]);
}

gchar *gtv_charset_convert_utf8(const gchar *utf8, GtvCharset charset) {
    if (!utf8 || !g_utf8_validate(utf8, -1, NULL)) return NULL;
    if (charset == GTV_CHARSET_UNICODE) return g_strdup(utf8);
    init_charset();
    GString *out = g_string_sized_new(strlen(utf8) * 2 + 1);
    for (const gchar *p = utf8; *p; p = g_utf8_next_char(p)) {
        gunichar ch = g_utf8_get_char(p);
        if (charset == GTV_CHARSET_VNI) append_vni(out, ch);
        else if (charset == GTV_CHARSET_TCVN3) append_tcvn3(out, ch);
        else if (charset == GTV_CHARSET_VIQR) append_viqr(out, ch);
        else g_string_append_unichar(out, ch);
    }
    return g_string_free(out, FALSE);
}

static gchar *charset_decode_utf8(const gchar *encoded, GtvCharset charset) {
    if (charset == GTV_CHARSET_UNICODE) return g_strdup(encoded);
    init_charset();
    GHashTable *buckets = decode_token_buckets[charset];
    GString *out = g_string_sized_new(strlen(encoded) + 1);
    for (const gchar *p = encoded; *p;) {
        CharsetDecodeToken *match = NULL;
        GPtrArray *tokens = g_hash_table_lookup(buckets, GUINT_TO_POINTER(g_utf8_get_char(p)));
        for (guint i = 0; tokens && i < tokens->len; i++) {
            CharsetDecodeToken *token = g_ptr_array_index(tokens, i);
            if (g_str_has_prefix(p, token->encoded)) {
                match = token;
                break;
            }
        }
        if (match) {
            g_string_append(out, match->decoded);
            p += strlen(match->encoded);
        } else {
            const gchar *next = g_utf8_next_char(p);
            g_string_append_len(out, p, next - p);
            p = next;
        }
    }
    return g_string_free(out, FALSE);
}

gchar *gtv_charset_convert_between_utf8(const gchar *utf8, GtvCharset from, GtvCharset to) {
    if (!utf8 || from < GTV_CHARSET_UNICODE || from > GTV_CHARSET_VIQR ||
        to < GTV_CHARSET_UNICODE || to > GTV_CHARSET_VIQR ||
        !g_utf8_validate(utf8, -1, NULL))
        return NULL;
    if (from == to) return g_strdup(utf8);
    gchar *unicode = charset_decode_utf8(utf8, from);
    gchar *converted = gtv_charset_convert_utf8(unicode, to);
    g_free(unicode);
    return converted;
}

/* Phonology: find tone position */
