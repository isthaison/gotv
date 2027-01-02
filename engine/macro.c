#include "internal.h"
#include <glib/gstdio.h>

/* Macros and emojis live in data files, not C arrays (resolved with
 * gtv_data_path: $GTV_DATA_DIR → user config → /usr/share → ./data).
 * Format: key=value per line (split on first '='), '#' comments, blank
 * lines skipped, UTF-8, first entry wins on duplicates. Order is kept for
 * emoji prefix suggestions. Loaded once per process; gtv_tables_reload()
 * forces a reload (tests). */
#define MACRO_FILE "macros.txt"
#define EMOJI_FILE "emojis.txt"
#define GIF_FILE   "gifs.txt"
#define TABLE_CAP 2000

typedef struct { gchar *key; gchar *fold; gchar *value; } TableEntry;

static GPtrArray *macro_entries = NULL;
static GPtrArray *emoji_entries = NULL;
static GHashTable *macro_exact = NULL;
static GHashTable *macro_fold = NULL;
static GHashTable *emoji_exact = NULL;
static GHashTable *emoji_fold = NULL;
static gboolean tables_loaded = FALSE;

static GMutex gif_mutex;
static GPtrArray *gif_entries = NULL;
static GHashTable *gif_exact = NULL;
static GHashTable *gif_fold = NULL;
static gboolean gif_loaded = FALSE;
static gint64 gif_file_mtime = -1;
static gint64 gif_dir_mtime = -1;

static void entry_free(gpointer p){
    TableEntry *e = p;
    g_free(e->key); g_free(e->fold); g_free(e->value); g_free(e);
}

static void table_add(GPtrArray *entries, GHashTable *exact, GHashTable *fold,
                      const gchar *key, const gchar *value){
    if(!key || !*key || !value || !*value || entries->len >= TABLE_CAP) return;
    if(g_hash_table_contains(exact, key)) return;
    TableEntry *e = g_new(TableEntry, 1);
    e->key = g_strdup(key);
    e->fold = g_utf8_strdown(key, -1);
    e->value = g_strdup(value);
    g_ptr_array_add(entries, e);
    g_hash_table_insert(exact, e->key, e->value);
    if(!g_hash_table_contains(fold, e->fold))
        g_hash_table_insert(fold, e->fold, e->value);
}

static void table_load_file(GPtrArray *entries, GHashTable *exact, GHashTable *fold,
                            const gchar *path){
    gchar *contents = NULL;
    if(!path || !g_file_get_contents(path, &contents, NULL, NULL)) return;
    gchar **lines = g_strsplit_set(contents, "\r\n", -1);
    for(guint i = 0; lines[i]; i++){
        gchar *line = g_strstrip(lines[i]);
        if(!*line || *line == '#') continue;
        gchar *sep = strchr(line, '=');
        if(!sep) continue;
        *sep = '\0';
        table_add(entries, exact, fold, g_strstrip(line), g_strstrip(sep + 1));
    }
    g_strfreev(lines); g_free(contents);
}

static void tables_init(void){
    macro_entries = g_ptr_array_new_with_free_func(entry_free);
    emoji_entries = g_ptr_array_new_with_free_func(entry_free);
    macro_exact = g_hash_table_new(g_str_hash, g_str_equal);
    macro_fold = g_hash_table_new(g_str_hash, g_str_equal);
    emoji_exact = g_hash_table_new(g_str_hash, g_str_equal);
    emoji_fold = g_hash_table_new(g_str_hash, g_str_equal);
}

static void tables_load(void){
    if(tables_loaded) return;
    tables_loaded = TRUE;
    tables_init();
    gchar *macros = gtv_data_path(MACRO_FILE);
    gchar *emojis = gtv_data_path(EMOJI_FILE);
    table_load_file(macro_entries, macro_exact, macro_fold, macros);
    table_load_file(emoji_entries, emoji_exact, emoji_fold, emojis);
    g_free(macros); g_free(emojis);
}

void gtv_tables_reload(void){
    if(macro_exact) g_hash_table_destroy(macro_exact);
    if(macro_fold) g_hash_table_destroy(macro_fold);
    if(emoji_exact) g_hash_table_destroy(emoji_exact);
    if(emoji_fold) g_hash_table_destroy(emoji_fold);
    macro_exact = macro_fold = emoji_exact = emoji_fold = NULL;
    if(macro_entries) g_ptr_array_unref(macro_entries);
    if(emoji_entries) g_ptr_array_unref(emoji_entries);
    macro_entries = emoji_entries = NULL;
    tables_loaded = FALSE;
    tables_load();
    g_mutex_lock(&gif_mutex);
    if(gif_exact) g_hash_table_destroy(gif_exact);
    if(gif_fold) g_hash_table_destroy(gif_fold);
    gif_exact = gif_fold = NULL;
    if(gif_entries) g_ptr_array_unref(gif_entries);
    gif_entries = NULL;
    gif_loaded = FALSE;
    gif_file_mtime = -1;
    gif_dir_mtime = -1;
    g_mutex_unlock(&gif_mutex);
}

/* Expand dynamic template placeholders in macro values using local time.
 * Zero allocations when the value contains no "{{". */
static gchar* expand_macro_templates(const gchar *text){
    if(!text || !strstr(text, "{{")) return g_strdup(text);
    GDateTime *now = g_date_time_new_now_local();
    if(!now) return g_strdup(text);

    gchar *date_vn = g_date_time_format(now, "%d/%m/%Y");
    gchar *date_iso = g_date_time_format(now, "%Y-%m-%d");
    gchar *time_hm = g_date_time_format(now, "%H:%M");
    gchar *datetime = g_date_time_format(now, "%d/%m/%Y %H:%M");
    gchar *year = g_date_time_format(now, "%Y");
    gchar *month = g_date_time_format(now, "%m");
    gchar *day = g_date_time_format(now, "%d");

    GString *out = g_string_new(NULL);
    const gchar *p = text;
    while(*p){
        if(g_str_has_prefix(p, "{{date}}")){ g_string_append(out, date_vn); p += 8; }
        else if(g_str_has_prefix(p, "{{date_iso}}")){ g_string_append(out, date_iso); p += 12; }
        else if(g_str_has_prefix(p, "{{time}}")){ g_string_append(out, time_hm); p += 8; }
        else if(g_str_has_prefix(p, "{{datetime}}")){ g_string_append(out, datetime); p += 12; }
        else if(g_str_has_prefix(p, "{{year}}")){ g_string_append(out, year); p += 8; }
        else if(g_str_has_prefix(p, "{{month}}")){ g_string_append(out, month); p += 9; }
        else if(g_str_has_prefix(p, "{{day}}")){ g_string_append(out, day); p += 7; }
        else { g_string_append_c(out, *p++); }
    }

    g_free(date_vn); g_free(date_iso); g_free(time_hm); g_free(datetime);
    g_free(year); g_free(month); g_free(day);
    g_date_time_unref(now);
    return g_string_free(out, FALSE);
}

/* Trả về chuỗi mới (caller g_free) nếu là macro, hoặc NULL nếu không khớp */
gchar* expand_macro(const char *word){
    if(!word || !*word) return NULL;
    tables_load();
    gpointer v = g_hash_table_lookup(macro_exact, word);
    if(!v){
        gchar *lower = g_utf8_strdown(word, -1);
        v = g_hash_table_lookup(macro_fold, lower);
        g_free(lower);
    }
    return v ? expand_macro_templates((const gchar *)v) : NULL;
}

/* Trả về chuỗi mới (caller g_free) nếu là emoji, hoặc NULL nếu không khớp */
gchar* expand_emoji(const char *word){
    if(!word || !*word) return NULL;
    tables_load();
    gpointer v = g_hash_table_lookup(emoji_exact, word);
    if(!v){
        gchar *lower = g_utf8_strdown(word, -1);
        v = g_hash_table_lookup(emoji_fold, lower);
        g_free(lower);
    }
    return v ? g_strdup((const gchar *)v) : NULL;
}

/* Trả về chuỗi mới (caller g_free) — đã expand macro/emoji, hoặc bản sao nguyên văn */
gchar* expand_word(const char *word){
    if(!word) return g_strdup("");
    gchar *m = expand_macro(word);
    if(m) return m;
    gchar *e = expand_emoji(word);
    if(e) return e;
    return g_strdup(word);
}

static gint compare_emoji_match(gconstpointer a, gconstpointer b, gpointer user_data) {
    const TableEntry *ea = *(const TableEntry **)a;
    const TableEntry *eb = *(const TableEntry **)b;
    const gchar *q = (const gchar *)user_data;
    gsize q_len = strlen(q);

    // Exact matches
    gboolean a_exact = !strcmp(ea->fold, q);
    gboolean b_exact = !strcmp(eb->fold, q);
    if (a_exact != b_exact) return a_exact ? -1 : 1;

    // Colon-normalized exact matches e.g. :smile: for :smile
    gboolean a_colon_exact = (q[0] == ':' && ea->fold[0] == ':' &&
                              !strncmp(ea->fold + 1, q + 1, q_len - 1) &&
                              ea->fold[q_len] == ':' && ea->fold[q_len + 1] == '\0');
    gboolean b_colon_exact = (q[0] == ':' && eb->fold[0] == ':' &&
                              !strncmp(eb->fold + 1, q + 1, q_len - 1) &&
                              eb->fold[q_len] == ':' && eb->fold[q_len + 1] == '\0');
    if (a_colon_exact != b_colon_exact) return a_colon_exact ? -1 : 1;

    // Shorter code lengths win (e.g. :dog: before :dislike:)
    gsize la = strlen(ea->fold);
    gsize lb = strlen(eb->fold);
    if (la != lb) return (la < lb) ? -1 : 1;

    return strcmp(ea->fold, eb->fold);
}

GPtrArray* get_emoji_suggestions(const char *prefix){
    GPtrArray *out = g_ptr_array_new_with_free_func(g_free);
    if(!prefix || !*prefix) return out;
    tables_load();
    gchar *lower = g_utf8_strdown(prefix, -1);

    GPtrArray *matches = g_ptr_array_new();
    for(guint i = 0; i < emoji_entries->len; i++){
        TableEntry *e = emoji_entries->pdata[i];
        if(!strcmp(e->fold, lower) || g_str_has_prefix(e->fold, lower)){
            g_ptr_array_add(matches, e);
        }
    }

    g_ptr_array_sort_with_data(matches, compare_emoji_match, lower);

    for(guint i = 0; i < matches->len && out->len < 5; i++){
        TableEntry *e = g_ptr_array_index(matches, i);
        add_candidate_unique(out, e->value);
    }
    g_ptr_array_free(matches, TRUE);
    g_free(lower);
    return out;
}

/* --- Runtime table management (Settings data UI on every platform). ---
 * Operates on the merged in-memory table; gtv_table_save() writes the whole
 * table back to the USER file (which then shadows the system file, exactly
 * like a hand edit). Callers must gtv_tables_reload() in their own process
 * to pick the file up; other processes (e.g. Windows TSF hosts) reload on
 * restart. Invalid keys (empty, '=', newline) are rejected. */
static void table_pick(gboolean emoji, GPtrArray **entries, GHashTable **exact,
                       GHashTable **fold, const gchar **filename){
    tables_load();
    if(emoji){
        if(entries) *entries = emoji_entries;
        if(exact) *exact = emoji_exact;
        if(fold) *fold = emoji_fold;
        if(filename) *filename = EMOJI_FILE;
    } else {
        if(entries) *entries = macro_entries;
        if(exact) *exact = macro_exact;
        if(fold) *fold = macro_fold;
        if(filename) *filename = MACRO_FILE;
    }
}

static gboolean key_valid(const gchar *key, const gchar *value){
    if(!key || !*key || !value || !*value) return FALSE;
    if(!g_utf8_validate(key, -1, NULL) || !g_utf8_validate(value, -1, NULL)) return FALSE;
    for(const gchar *p = key; *p; p = g_utf8_next_char(p)){
        gunichar c = g_utf8_get_char(p);
        if(c == '=' || c == '\n' || c == '\r' || g_unichar_isspace(c)) return FALSE;
    }
    for(const gchar *p = value; *p; p = g_utf8_next_char(p)){
        gunichar c = g_utf8_get_char(p);
        if(c == '\n' || c == '\r') return FALSE;
    }
    return TRUE;
}

guint gtv_table_count(gboolean emoji){
    GPtrArray *entries = NULL;
    table_pick(emoji, &entries, NULL, NULL, NULL);
    return entries ? entries->len : 0;
}

gboolean gtv_table_get(gboolean emoji, guint i, const gchar **key, const gchar **value){
    GPtrArray *entries = NULL;
    table_pick(emoji, &entries, NULL, NULL, NULL);
    if(!entries || i >= entries->len) return FALSE;
    TableEntry *e = entries->pdata[i];
    if(key) *key = e->key;
    if(value) *value = e->value;
    return TRUE;
}

gboolean gtv_table_set(gboolean emoji, const gchar *key, const gchar *value){
    GPtrArray *entries = NULL;
    GHashTable *exact = NULL, *fold = NULL;
    table_pick(emoji, &entries, &exact, &fold, NULL);
    if(!entries || !key_valid(key, value)) return FALSE;
    TableEntry *found = NULL;
    for(guint i = 0; i < entries->len; i++){
        TableEntry *e = entries->pdata[i];
        if(!strcmp(e->key, key)){ found = e; break; }
    }
    if(found){
        g_hash_table_remove(exact, found->key);
        g_hash_table_remove(fold, found->fold);
        g_free(found->fold);
        g_free(found->value);
        found->fold = g_utf8_strdown(key, -1);
        found->value = g_strdup(value);
        g_hash_table_insert(exact, found->key, found->value);
        if(!g_hash_table_contains(fold, found->fold))
            g_hash_table_insert(fold, found->fold, found->value);
        return TRUE;
    }
    if(entries->len >= TABLE_CAP) return FALSE;
    table_add(entries, exact, fold, key, value);
    return TRUE;
}

gboolean gtv_table_remove(gboolean emoji, const gchar *key){
    GPtrArray *entries = NULL;
    GHashTable *exact = NULL, *fold = NULL;
    table_pick(emoji, &entries, &exact, &fold, NULL);
    if(!entries || !key || !*key) return FALSE;
    for(guint i = 0; i < entries->len; i++){
        TableEntry *e = entries->pdata[i];
        if(!strcmp(e->key, key)){
            g_hash_table_remove(exact, e->key);
            g_hash_table_remove(fold, e->fold);
            g_ptr_array_remove_index(entries, i);
            return TRUE;
        }
    }
    return FALSE;
}

gchar *gtv_table_user_path(gboolean emoji){
    const gchar *filename = NULL;
    table_pick(emoji, NULL, NULL, NULL, &filename);
    return gtv_user_path(g_get_user_config_dir(), filename);
}

gboolean gtv_table_save(gboolean emoji, GError **error){
    GPtrArray *entries = NULL;
    table_pick(emoji, &entries, NULL, NULL, NULL);
    if(!entries) return FALSE;
    gchar *path = gtv_table_user_path(emoji);
    gchar *dir = g_path_get_dirname(path);
    g_mkdir_with_parents(dir, 0755);
    g_free(dir);
    GString *out = g_string_new("# GoTV user table (managed in Settings; edits here win)\n");
    for(guint i = 0; i < entries->len; i++){
        TableEntry *e = entries->pdata[i];
        g_string_append_printf(out, "%s=%s\n", e->key, e->value);
    }
    gboolean ok = g_file_set_contents(path, out->str, out->len, error);
    g_string_free(out, TRUE);
    g_free(path);
    return ok;
}

/* --- Offline GIF library & prefix suggestions (gifs.txt + gifs folder) --- */

gchar *gtv_gif_dir(void){
    return gtv_user_path(g_get_user_config_dir(), "gifs");
}

gchar *gtv_gif_resolve_path(const gchar *value){
    if(!value || !*value) return NULL;
    if(g_path_is_absolute(value)) return g_strdup(value);
    gchar *dir = gtv_gif_dir();
    gchar *full = g_build_filename(dir, value, NULL);
    g_free(dir);
    if(g_file_test(full, G_FILE_TEST_IS_REGULAR)) return full;
    g_free(full);
    gchar *rel = g_build_filename("gifs", value, NULL);
    gchar *bundled = gtv_data_path(rel);
    g_free(rel);
    return bundled;
}

static gchar *gif_normalize_key(const gchar *raw){
    if(!raw) return NULL;
    const gchar *p = raw;
    while(*p == ':') p++;
    if(!*p) return NULL;
    return g_strdup_printf("::%s", p);
}

static const gchar *gif_bare_key(const gchar *key){
    if(!key) return "";
    while(*key == ':') key++;
    return key;
}

static gint64 path_mtime(const gchar *path){
    GStatBuf st;
    if(path && g_stat(path, &st) == 0) return (gint64)st.st_mtime;
    return 0;
}

static void gif_reload_locked(void){
    if(gif_exact) g_hash_table_destroy(gif_exact);
    if(gif_fold) g_hash_table_destroy(gif_fold);
    if(gif_entries) g_ptr_array_unref(gif_entries);
    gif_entries = g_ptr_array_new_with_free_func(entry_free);
    gif_exact = g_hash_table_new(g_str_hash, g_str_equal);
    gif_fold = g_hash_table_new(g_str_hash, g_str_equal);

    gchar *file_path = gtv_user_path(g_get_user_config_dir(), GIF_FILE);
    gchar *dir_path = gtv_gif_dir();
    gif_file_mtime = path_mtime(file_path);
    gif_dir_mtime = path_mtime(dir_path);

    /* 1. Explicit mappings: user gifs.txt wins when present (preserves user edits
     *    and deletions even under GTV_DATA_DIR); otherwise load shipped data/gifs.txt. */
    gchar *active_path = (file_path && g_file_test(file_path, G_FILE_TEST_IS_REGULAR))
        ? g_strdup(file_path) : gtv_data_path(GIF_FILE);
    gchar *contents = NULL;
    if(active_path && g_file_get_contents(active_path, &contents, NULL, NULL)){
        gchar **lines = g_strsplit_set(contents, "\r\n", -1);
        for(guint i = 0; lines[i]; i++){
            gchar *line = g_strstrip(lines[i]);
            if(!*line || *line == '#') continue;
            gchar *sep = strchr(line, '=');
            if(!sep) continue;
            *sep = '\0';
            gchar *norm = gif_normalize_key(g_strstrip(line));
            const gchar *val = g_strstrip(sep + 1);
            if(norm && *val)
                table_add(gif_entries, gif_exact, gif_fold, norm, val);
            g_free(norm);
        }
        g_strfreev(lines);
        g_free(contents);
    }
    g_free(active_path);

    /* 2. Auto-discover any .gif files dropped directly into the user's gifs/ folder */
    GDir *dir = dir_path ? g_dir_open(dir_path, 0, NULL) : NULL;
    if(dir){
        GPtrArray *names = g_ptr_array_new_with_free_func(g_free);
        const gchar *name = NULL;
        while((name = g_dir_read_name(dir)) != NULL){
            gchar *low = g_ascii_strdown(name, -1);
            gboolean is_gif = g_str_has_suffix(low, ".gif") && strlen(name) > 4;
            g_free(low);
            if(is_gif) g_ptr_array_add(names, g_strdup(name));
        }
        g_dir_close(dir);
        g_ptr_array_sort(names, (GCompareFunc)g_strcmp0);
        for(guint i = 0; i < names->len; i++){
            const gchar *fname = g_ptr_array_index(names, i);
            gsize stem_len = strlen(fname) - 4;
            gchar *stem = g_strndup(fname, stem_len);
            /* Sanitize spaces/= in stem so shortcut stays typeable */
            for(gchar *c = stem; *c; c++){
                if(g_ascii_isspace((guchar)*c) || *c == '=') *c = '_';
            }
            gchar *norm = gif_normalize_key(stem);
            if(norm && !g_hash_table_contains(gif_fold, norm)){
                gchar *norm_low = g_utf8_strdown(norm, -1);
                if(!g_hash_table_contains(gif_fold, norm_low))
                    table_add(gif_entries, gif_exact, gif_fold, norm, fname);
                g_free(norm_low);
            }
            g_free(norm);
            g_free(stem);
        }
        g_ptr_array_unref(names);
    }

    g_free(file_path);
    g_free(dir_path);
    gif_loaded = TRUE;
}

static void gif_ensure_loaded_locked(void){
    gchar *file_path = gtv_user_path(g_get_user_config_dir(), GIF_FILE);
    gchar *dir_path = gtv_gif_dir();
    gint64 fm = path_mtime(file_path);
    gint64 dm = path_mtime(dir_path);
    g_free(file_path);
    g_free(dir_path);
    if(!gif_loaded || fm != gif_file_mtime || dm != gif_dir_mtime)
        gif_reload_locked();
}

static gint compare_gif_match(gconstpointer a, gconstpointer b, gpointer user_data){
    const TableEntry *ea = *(const TableEntry * const *)a;
    const TableEntry *eb = *(const TableEntry * const *)b;
    const gchar *q = (const gchar *)user_data;
    const gchar *ba = gif_bare_key(ea->fold);
    const gchar *bb = gif_bare_key(eb->fold);
    if(q && *q){
        gboolean a_ex = (strcmp(ba, q) == 0);
        gboolean b_ex = (strcmp(bb, q) == 0);
        if(a_ex != b_ex) return a_ex ? -1 : 1;
        gboolean a_pre = g_str_has_prefix(ba, q);
        gboolean b_pre = g_str_has_prefix(bb, q);
        if(a_pre != b_pre) return a_pre ? -1 : 1;
    }
    gsize la = strlen(ba), lb = strlen(bb);
    if(la != lb) return (la < lb) ? -1 : 1;
    return strcmp(ba, bb);
}

GPtrArray *get_gif_suggestions(const char *prefix){
    GPtrArray *out = g_ptr_array_new_with_free_func(g_free);
    if(!prefix || prefix[0] != ':') return out;
    gboolean double_colon = (prefix[1] == ':');
    const char *raw_q = double_colon ? (prefix + 2) : (prefix + 1);
    while(*raw_q == ':') raw_q++;
    if(!double_colon && !*raw_q) return out;

    gchar *q = g_utf8_strdown(raw_q, -1);
    g_mutex_lock(&gif_mutex);
    gif_ensure_loaded_locked();

    GPtrArray *matches = g_ptr_array_new();
    for(guint i = 0; gif_entries && i < gif_entries->len; i++){
        TableEntry *e = g_ptr_array_index(gif_entries, i);
        const gchar *bare = gif_bare_key(e->fold);
        gboolean hit = FALSE;
        if(!*q){
            hit = TRUE; /* "::" lists top GIFs */
        } else if(g_str_has_prefix(bare, q)){
            hit = TRUE;
        } else if(double_colon && strstr(bare, q) != NULL){
            hit = TRUE;
        }
        if(!hit) continue;
        gchar *resolved = gtv_gif_resolve_path(e->value);
        gboolean exists = resolved && g_file_test(resolved, G_FILE_TEST_IS_REGULAR);
        g_free(resolved);
        if(exists) g_ptr_array_add(matches, e);
    }

    g_ptr_array_sort_with_data(matches, compare_gif_match, q);

    for(guint i = 0; i < matches->len && out->len < 5; i++){
        TableEntry *e = g_ptr_array_index(matches, i);
        gchar *token = g_strdup_printf("GIF\t%s\t%s", e->key, e->value);
        if(strlen(token) < 255)
            g_ptr_array_add(out, token);
        else
            g_free(token);
    }
    g_ptr_array_free(matches, TRUE);
    g_mutex_unlock(&gif_mutex);
    g_free(q);
    return out;
}

gboolean gtv_gif_parse_candidate(const gchar *cand, gchar **out_label, gchar **out_path){
    if(out_label) *out_label = NULL;
    if(out_path) *out_path = NULL;
    if(!cand || !g_str_has_prefix(cand, "GIF\t")) return FALSE;
    const gchar *p1 = cand + 4;
    const gchar *tab = strchr(p1, '\t');
    if(!tab || tab == p1 || !*(tab + 1)) return FALSE;
    if(out_label) *out_label = g_strndup(p1, (gsize)(tab - p1));
    if(out_path) *out_path = gtv_gif_resolve_path(tab + 1);
    return TRUE;
}

guint gtv_gif_count(void){
    g_mutex_lock(&gif_mutex);
    gif_ensure_loaded_locked();
    guint n = gif_entries ? gif_entries->len : 0;
    g_mutex_unlock(&gif_mutex);
    return n;
}

gboolean gtv_gif_get(guint i, const gchar **key, const gchar **value){
    g_mutex_lock(&gif_mutex);
    gif_ensure_loaded_locked();
    if(!gif_entries || i >= gif_entries->len){
        g_mutex_unlock(&gif_mutex);
        return FALSE;
    }
    TableEntry *e = g_ptr_array_index(gif_entries, i);
    if(key) *key = e->key;
    if(value) *value = e->value;
    g_mutex_unlock(&gif_mutex);
    return TRUE;
}

gboolean gtv_gif_set(const gchar *key, const gchar *value){
    gchar *norm = gif_normalize_key(key);
    if(!norm || !key_valid(norm, value)){
        g_free(norm);
        return FALSE;
    }
    g_mutex_lock(&gif_mutex);
    gif_ensure_loaded_locked();
    TableEntry *found = NULL;
    for(guint i = 0; i < gif_entries->len; i++){
        TableEntry *e = g_ptr_array_index(gif_entries, i);
        if(g_ascii_strcasecmp(e->key, norm) == 0 || strcmp(e->key, norm) == 0){
            found = e;
            break;
        }
    }
    if(found){
        g_hash_table_remove(gif_exact, found->key);
        g_hash_table_remove(gif_fold, found->fold);
        g_free(found->key);
        g_free(found->fold);
        g_free(found->value);
        found->key = norm;
        found->fold = g_utf8_strdown(norm, -1);
        found->value = g_strdup(value);
        g_hash_table_insert(gif_exact, found->key, found->value);
        if(!g_hash_table_contains(gif_fold, found->fold))
            g_hash_table_insert(gif_fold, found->fold, found->value);
        g_mutex_unlock(&gif_mutex);
        return TRUE;
    }
    if(gif_entries->len >= TABLE_CAP){
        g_mutex_unlock(&gif_mutex);
        g_free(norm);
        return FALSE;
    }
    table_add(gif_entries, gif_exact, gif_fold, norm, value);
    g_mutex_unlock(&gif_mutex);
    g_free(norm);
    return TRUE;
}

gboolean gtv_gif_remove(const gchar *key){
    gchar *norm = gif_normalize_key(key);
    if(!norm) return FALSE;
    g_mutex_lock(&gif_mutex);
    gif_ensure_loaded_locked();
    gboolean removed = FALSE;
    for(guint i = 0; i < gif_entries->len; i++){
        TableEntry *e = g_ptr_array_index(gif_entries, i);
        if(!strcmp(e->key, norm)){
            g_hash_table_remove(gif_exact, e->key);
            g_hash_table_remove(gif_fold, e->fold);
            g_ptr_array_remove_index(gif_entries, i);
            removed = TRUE;
            break;
        }
    }
    g_mutex_unlock(&gif_mutex);
    g_free(norm);
    return removed;
}

gboolean gtv_gif_save(GError **error){
    g_mutex_lock(&gif_mutex);
    if(!gif_loaded) gif_reload_locked();
    gchar *path = gtv_user_path(g_get_user_config_dir(), GIF_FILE);
    gchar *dir = g_path_get_dirname(path);
    g_mkdir_with_parents(dir, 0755);
    g_free(dir);
    GString *out = g_string_new("# GoTV user GIF shortcuts (managed in Settings; files live in gifs/)\n");
    for(guint i = 0; gif_entries && i < gif_entries->len; i++){
        TableEntry *e = g_ptr_array_index(gif_entries, i);
        g_string_append_printf(out, "%s=%s\n", e->key, e->value);
    }
    gboolean ok = g_file_set_contents(path, out->str, out->len, error);
    if(ok) gif_file_mtime = path_mtime(path);
    g_string_free(out, TRUE);
    g_free(path);
    g_mutex_unlock(&gif_mutex);
    return ok;
}
