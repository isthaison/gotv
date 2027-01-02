/* Lightweight offline Vietnamese next-word predictor (bigram + trigram)
 * with online personal learning and frequency ranking.
 *
 * - Runs in <1ms with zero network calls and zero external dependencies.
 * - Priority order (trigram backoff before bigram backoff):
 *     1. Personal learned n-grams (learned-ngrams.txt, sorted by count desc)
 *     2. External overlay n-grams (ngrams.txt, sorted by count desc)
 *     3. Built-in curated Vietnamese phrase table
 * - Supported text formats for ngrams.txt and learned-ngrams.txt:
 *     context words<TAB>candidate<TAB>count
 *     context words<TAB>cand1 cand2 cand3 ...
 *   (UTF-8, '#' comments, blank lines ignored).
 */
#include "internal.h"
#include <glib/gstdio.h>
#include <stdlib.h>
#include <string.h>

#define GTV_NGRAM_MAX_CONTEXTS 5000
#define GTV_NGRAM_MAX_CANDS_PER_CTX 12

typedef struct {
    const gchar *ctx;
    const gchar *next[5];
} BuiltinNgram;

typedef struct {
    gchar *word;
    guint count;
} NgramCand;

static void ngram_cand_free(gpointer p) {
    NgramCand *c = p;
    g_free(c->word);
    g_free(c);
}

static gint compare_cand_desc(gconstpointer a, gconstpointer b) {
    const NgramCand *ca = *(const NgramCand **)a;
    const NgramCand *cb = *(const NgramCand **)b;
    if (ca->count != cb->count) return (ca->count > cb->count) ? -1 : 1;
    return strcmp(ca->word, cb->word);
}

/* Curated high-frequency Vietnamese trigrams & bigrams.
 * Trigrams (two context words) are checked before bigrams (one word). */
static const BuiltinNgram kBuiltinNgrams[] = {
    /* --- Trigrams (2-word context): daily, office, email, dev --- */
    {"cảm ơn", {"bạn", "nhiều", "anh", "chị", "em"}},
    {"xin chào", {"bạn", "mọi", "anh", "chị", "em"}},
    {"xin lỗi", {"bạn", "anh", "chị", "vì", "đã"}},
    {"rất vui", {"được", "khi", "vì", "nếu", "quá"}},
    {"hôm nay", {"mình", "em", "anh", "tôi", "trời"}},
    {"ngày mai", {"mình", "em", "anh", "sẽ", "đi"}},
    {"tuần sau", {"mình", "em", "anh", "sẽ", "có"}},
    {"tuần này", {"mình", "em", "anh", "có", "cần"}},
    {"tháng này", {"mình", "em", "anh", "có", "đã"}},
    {"không thể", {"nào", "được", "thiếu", "tin", "chấp"}},
    {"không biết", {"có", "làm", "nên", "nói", "phải"}},
    {"không có", {"gì", "ai", "vấn", "thể", "thời"}},
    {"có thể", {"sẽ", "làm", "giúp", "nói", "dùng"}},
    {"cần phải", {"làm", "có", "kiểm", "cập", "xem"}},
    {"vui lòng", {"kiểm", "gửi", "cho", "liên", "thử"}},
    {"trân trọng", {"kính", "cảm", "thông", "gửi", "báo"}},
    {"chúc mừng", {"năm", "sinh", "bạn", "anh", "chị"}},
    {"mọi người", {"ơi", "đã", "có", "cùng", "đều"}},
    {"vì vậy", {"mình", "tôi", "chúng", "nên", "hãy"}},
    {"tuy nhiên", {"mình", "vẫn", "cũng", "có", "chúng"}},
    {"người dùng", {"có", "có thể", "sẽ", "đã", "không"}},
    {"hệ thống", {"sẽ", "đã", "đang", "không", "tự"}},
    {"phiên bản", {"mới", "cũ", "hiện", "tiếp", "ổn"}},
    {"cập nhật", {"mới", "thêm", "lại", "phần", "bản"}},
    {"bộ gõ", {"tiếng", "Việt", "mã", "mới", "này"}},
    {"tiếng việt", {"và", "có", "trên", "cho", "mã"}},
    {"mã nguồn", {"mở", "của", "trên", "và", "sạch"}},
    {"kiểm tra", {"lại", "xem", "bản", "phần", "kỹ"}},
    {"gửi lại", {"cho", "giúp", "bản", "file", "thông"}},
    {"xử lý", {"lỗi", "xong", "phần", "lại", "nhanh"}},
    {"lỗi khi", {"chạy", "cài", "mở", "tải", "biên"}},
    {"hướng dẫn", {"cài", "sử", "chi", "cách", "nhanh"}},
    {"phần mềm", {"này", "mã", "mới", "miễn", "tốt"}},
    {"ứng dụng", {"này", "trên", "của", "đã", "đang"}},
    {"tính năng", {"mới", "này", "đã", "hỗ", "chính"}},
    {"dự án", {"này", "của", "đang", "đã", "mới"}},
    {"báo cáo", {"tiến", "công", "kết", "hôm", "tuần"}},
    {"tài liệu", {"hướng", "kỹ", "này", "của", "chi"}},
    {"đăng nhập", {"vào", "bằng", "lại", "tài", "không"}},
    {"tài khoản", {"của", "này", "google", "github", "mới"}},
    {"máy tính", {"của", "bảng", "mới", "này", "cá"}},
    {"điện thoại", {"của", "này", "thông", "đang", "mới"}},
    {"giao diện", {"mới", "đẹp", "này", "người", "tối"}},
    {"tối ưu", {"hóa", "hiệu", "tốc", "bộ", "lại"}},
    {"hiệu năng", {"tốt", "cao", "tối", "của", "nhanh"}},
    {"bảo mật", {"tốt", "cao", "thông", "dữ", "hơn"}},
    {"dữ liệu", {"của", "người", "lớn", "đã", "mới"}},
    {"pull request", {"mới", "này", "đã", "vào", "cho"}},
    {"cho mình", {"hỏi", "xin", "biết", "xem", "gửi"}},
    {"giúp mình", {"kiểm", "xem", "sửa", "xử", "tìm"}},
    {"em gửi", {"anh", "chị", "file", "bản", "thông"}},
    {"anh ơi", {"cho", "em", "giúp", "xem", "check"}},
    {"chị ơi", {"cho", "em", "giúp", "xem", "check"}},

    /* --- Bigrams (1-word context) --- */
    {"chào", {"bạn", "anh", "chị", "em", "mọi"}},
    {"cảm", {"ơn", "thấy", "giác", "xúc", "nghĩ"}},
    {"xin", {"chào", "lỗi", "phép", "cảm", "gửi"}},
    {"hôm", {"nay", "qua", "kia", "sau", "trước"}},
    {"ngày", {"mai", "hôm", "nay", "mới", "nghỉ"}},
    {"tuần", {"sau", "này", "trước", "mới", "tới"}},
    {"tháng", {"này", "sau", "trước", "tới", "mới"}},
    {"năm", {"nay", "sau", "mới", "trước", "ngoái"}},
    {"không", {"có", "thể", "biết", "được", "phải"}},
    {"chưa", {"có", "biết", "được", "xong", "thấy"}},
    {"đang", {"làm", "chạy", "dùng", "xử", "tải"}},
    {"đã", {"có", "làm", "xong", "được", "gửi"}},
    {"sẽ", {"có", "làm", "cập", "gửi", "tiếp"}},
    {"cũng", {"có", "được", "không", "rất", "nên"}},
    {"nhưng", {"mà", "vẫn", "không", "có", "chưa"}},
    {"hoặc", {"là", "có", "không", "dùng", "chọn"}},
    {"trong", {"khi", "lúc", "bản", "thư", "máy"}},
    {"trên", {"máy", "điện", "hệ", "mạng", "giao"}},
    {"dưới", {"đây", "nền", "dạng", "góc", "máy"}},
    {"giữa", {"các", "hai", "công", "người", "nền"}},
    {"những", {"người", "tính", "phần", "điều", "thay"}},
    {"chúng", {"ta", "tôi", "mình", "đã", "có"}},
    {"mình", {"đã", "sẽ", "đang", "có", "muốn"}},
    {"bạn", {"có", "đã", "thử", "xem", "muốn"}},
    {"làm", {"việc", "gì", "sao", "được", "lại"}},
    {"thêm", {"phần", "tính", "mới", "vào", "cho"}},
    {"phát", {"triển", "hành", "hiện", "sinh", "động"}},
    {"hỗ", {"trợ", "tốt", "đầy", "nhanh", "thêm"}},
    {"tự", {"động", "học", "cập", "kiểm", "tạo"}},
    {"máy", {"tính", "chủ", "này", "ảo", "khách"}},
    {"cài", {"đặt", "lại", "bản", "thêm", "xong"}},
    {"giao", {"diện", "tiếp", "dịch", "việc", "thông"}},
    {"công", {"việc", "ty", "cụ", "nghệ", "bố"}},
    {"thời", {"gian", "điểm", "tiết", "hạn", "kỳ"}},
    {"vấn", {"đề", "đáp", "gì", "lớn", "này"}},
    {"tuy", {"nhiên", "vậy", "rằng", "là", "có"}},
    {"vì", {"vậy", "sao", "thế", "không", "chưa"}},
    {"nên", {"làm", "dùng", "cập", "thử", "kiểm"}},
    {"cần", {"thiết", "làm", "phải", "có", "xem"}},
    {"giúp", {"mình", "em", "anh", "chị", "bạn"}},
    {"rất", {"tốt", "nhiều", "nhanh", "vui", "đẹp"}},
    {"quá", {"trình", "tốt", "nhanh", "nhiều", "hay"}},
    {"nhiều", {"người", "tính", "hơn", "lỗi", "lần"}},
    {"tốt", {"hơn", "nhất", "lắm", "rồi", "và"}},
    {"mới", {"nhất", "đây", "là", "có", "hơn"}},
    {"sau", {"khi", "đó", "này", "một", "lúc"}},
    {"trước", {"khi", "đó", "đây", "tiên", "mắt"}},
    {"nếu", {"có", "bạn", "không", "cần", "muốn"}},
    {"để", {"xem", "có", "làm", "dùng", "tránh"}},
    {"cho", {"mình", "bạn", "em", "anh", "chị"}},
    {"của", {"bạn", "mình", "hệ", "dự", "ứng"}},
    {"với", {"các", "bản", "nhau", "mọi", "người"}},
    {"về", {"phần", "việc", "bản", "mặt", "sau"}},
    {"tại", {"sao", "đây", "máy", "chỗ", "nhà"}},
    {"được", {"không", "rồi", "chưa", "cập", "dùng"}},
    {"thì", {"sẽ", "có", "không", "cũng", "phải"}},
    {"mà", {"không", "chỉ", "vẫn", "có", "đã"}},
    {"là", {"một", "gì", "sao", "do", "phần"}},
    {"có", {"thể", "không", "phải", "gì", "nhiều"}},
    {"lập", {"trình", "tức", "kế", "bảng", "lại"}},
    {"sửa", {"lỗi", "lại", "phần", "cho", "nhanh"}},
    {"hoàn", {"thiện", "tất", "thành", "chỉnh", "toàn"}},
    {"tích", {"hợp", "cực", "lũy", "điểm", "chọn"}},
    {"kiến", {"trúc", "thức", "nghị", "tạo", "được"}},
    {"đồng", {"bộ", "ý", "thời", "nghiệp", "nhất"}},
    {"quản", {"lý", "trị", "chế", "đốc", "nhà"}},
    {"phản", {"hồi", "ánh", "ứng", "đối", "biện"}},
    {"ngôn", {"ngữ", "từ", "luận", "học", "ngữ học"}},
    {"từ", {"điển", "khóa", "vựng", "này", "đó"}},
    {"mật", {"khẩu", "mã", "độ", "thư", "lệnh"}},
    {"bảng", {"gợi", "điều", "tính", "giá", "xếp"}},
    {NULL, {NULL, NULL, NULL, NULL, NULL}}
};

static GHashTable *user_ngrams = NULL;
static GHashTable *user_ngrams_folded = NULL;
static gboolean user_ngrams_loaded = FALSE;
static GHashTable *learned_ngrams = NULL;
static GHashTable *learned_ngrams_folded = NULL;
static gboolean learned_ngrams_loaded = FALSE;
static gchar *learned_ngrams_path = NULL;
static GMutex ngram_mutex;

static void free_cand_array(gpointer p) {
    g_ptr_array_unref((GPtrArray *)p);
}

static void add_cand_unique_ci(GPtrArray *out, const gchar *word, guint max) {
    if (!out || !word || !*word || out->len >= max) return;
    gchar *low = g_utf8_strdown(word, -1);
    for (guint i = 0; i < out->len; i++) {
        const gchar *existing = g_ptr_array_index(out, i);
        gchar *el = g_utf8_strdown(existing, -1);
        gboolean same = (strcmp(el, low) == 0);
        g_free(el);
        if (same) {
            g_free(low);
            return;
        }
    }
    g_free(low);
    g_ptr_array_add(out, g_strdup(word));
}

/* Filter out noise (URLs, code identifiers, numbers, symbols, overly long strings)
 * so learned-ngrams.txt stays clean and high-signal. */
static gboolean is_valid_ngram_word(const gchar *word) {
    if (!word || !*word || !g_utf8_validate(word, -1, NULL)) return FALSE;
    glong len = g_utf8_strlen(word, -1);
    if (len < 1 || len > 24) return FALSE;
    if (strstr(word, "://") || strstr(word, "www.")) return FALSE;

    gboolean has_alpha = FALSE;
    for (const gchar *p = word; *p; p = g_utf8_next_char(p)) {
        gunichar c = g_utf8_get_char(p);
        if (g_unichar_isalpha(c)) {
            has_alpha = TRUE;
        } else if (c == ' ' || c == '-' || c == '\'') {
            continue;
        } else {
            return FALSE;
        }
    }
    return has_alpha;
}

static void add_or_bump_cand(GHashTable *table, GHashTable *folded_table,
                             const gchar *ctx_key, const gchar *word, guint add_count) {
    if (!table || !ctx_key || !*ctx_key || !word || !*word || add_count == 0) return;

    GPtrArray *list = g_hash_table_lookup(table, ctx_key);
    if (!list) {
        if (g_hash_table_size(table) >= GTV_NGRAM_MAX_CONTEXTS) return;
        list = g_ptr_array_new_with_free_func(ngram_cand_free);
        gchar *key_dup = g_strdup(ctx_key);
        g_hash_table_insert(table, key_dup, list);
        if (folded_table) {
            gchar *fkey = gtv_fold_accents(ctx_key);
            if (fkey && *fkey && !g_hash_table_contains(folded_table, fkey)) {
                g_hash_table_insert(folded_table, fkey, list);
            } else {
                g_free(fkey);
            }
        }
    }

    for (guint i = 0; i < list->len; i++) {
        NgramCand *c = g_ptr_array_index(list, i);
        if (strcmp(c->word, word) == 0) {
            if (G_MAXUINT - c->count >= add_count) c->count += add_count;
            else c->count = G_MAXUINT;
            g_ptr_array_sort(list, compare_cand_desc);
            return;
        }
    }

    if (list->len >= GTV_NGRAM_MAX_CANDS_PER_CTX) {
        NgramCand *last = g_ptr_array_index(list, list->len - 1);
        if (add_count <= last->count) return;
        g_ptr_array_remove_index(list, list->len - 1);
    }

    NgramCand *nc = g_new0(NgramCand, 1);
    nc->word = g_strdup(word);
    nc->count = add_count;
    g_ptr_array_add(list, nc);
    g_ptr_array_sort(list, compare_cand_desc);
}

static void parse_ngram_file(GHashTable *table, GHashTable *folded_table, const gchar *path) {
    gchar *contents = NULL;
    if (!path || !g_file_get_contents(path, &contents, NULL, NULL)) return;

    gchar **lines = g_strsplit_set(contents, "\r\n", -1);
    for (guint i = 0; lines && lines[i]; i++) {
        gchar *line = g_strstrip(lines[i]);
        if (!*line || *line == '#') continue;

        gchar *tab1 = strchr(line, '\t');
        if (!tab1) continue;
        *tab1 = '\0';
        gchar *ctx_raw = g_strstrip(line);
        gchar *rest = g_strstrip(tab1 + 1);
        if (!*ctx_raw || !*rest) continue;

        gchar *ctx = g_utf8_strdown(ctx_raw, -1);
        gchar *tab2 = strchr(rest, '\t');
        if (tab2) {
            /* Weighted format: context<TAB>candidate<TAB>count */
            *tab2 = '\0';
            gchar *cand = g_strstrip(rest);
            gchar *cnt_str = g_strstrip(tab2 + 1);
            unsigned long cnt = strtoul(cnt_str, NULL, 10);
            if (*cand) {
                add_or_bump_cand(table, folded_table, ctx, cand, (cnt > 0 && cnt < G_MAXUINT) ? (guint)cnt : 1);
            }
        } else {
            /* Simple list format: context<TAB>cand1 cand2 ... (or comma-separated) */
            gchar **parts = g_strsplit_set(rest, ",;", -1);
            if (!parts || !parts[0] || !parts[1]) {
                g_strfreev(parts);
                parts = g_strsplit_set(rest, " ", -1);
            }
            guint rank_weight = 10;
            for (guint j = 0; parts && parts[j]; j++) {
                gchar *w = g_strstrip(parts[j]);
                if (*w) {
                    add_or_bump_cand(table, folded_table, ctx, w, rank_weight > 1 ? rank_weight-- : 1);
                }
            }
            g_strfreev(parts);
        }
        g_free(ctx);
    }
    g_strfreev(lines);
    g_free(contents);
}

static void load_user_ngrams_locked(void) {
    if (user_ngrams_loaded) return;
    user_ngrams_loaded = TRUE;
    user_ngrams = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, free_cand_array);
    user_ngrams_folded = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);

    gchar *path = gtv_data_path("ngrams.txt");
    parse_ngram_file(user_ngrams, user_ngrams_folded, path);
    g_free(path);
}

static void load_learned_ngrams_locked(void) {
    if (learned_ngrams_loaded) return;
    learned_ngrams_loaded = TRUE;
    learned_ngrams = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, free_cand_array);
    learned_ngrams_folded = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);

    g_free(learned_ngrams_path);
    learned_ngrams_path = gtv_learned_path("learned-ngrams.txt");
    parse_ngram_file(learned_ngrams, learned_ngrams_folded, learned_ngrams_path);
}

static gboolean save_learned_ngrams_locked(void) {
    if (!learned_ngrams || !learned_ngrams_path) return FALSE;
    GString *buf = g_string_new("# GoTV learned n-grams: context<TAB>word<TAB>count\n");
    GHashTableIter iter;
    gpointer k, v;
    g_hash_table_iter_init(&iter, learned_ngrams);
    while (g_hash_table_iter_next(&iter, &k, &v)) {
        const gchar *ctx = k;
        const GPtrArray *list = v;
        for (guint i = 0; i < list->len; i++) {
            const NgramCand *c = g_ptr_array_index(list, i);
            g_string_append_printf(buf, "%s\t%s\t%u\n", ctx, c->word, c->count);
        }
    }
    gchar *dir = g_path_get_dirname(learned_ngrams_path);
    g_mkdir_with_parents(dir, 0700);
    g_free(dir);
    gboolean ok = g_file_set_contents(learned_ngrams_path, buf->str, buf->len, NULL);
    g_string_free(buf, TRUE);
    return ok;
}

void gtv_ngram_reload(void) {
    g_mutex_lock(&ngram_mutex);
    if (user_ngrams_folded) { g_hash_table_destroy(user_ngrams_folded); user_ngrams_folded = NULL; }
    if (user_ngrams) { g_hash_table_destroy(user_ngrams); user_ngrams = NULL; }
    user_ngrams_loaded = FALSE;
    if (learned_ngrams_folded) { g_hash_table_destroy(learned_ngrams_folded); learned_ngrams_folded = NULL; }
    if (learned_ngrams) { g_hash_table_destroy(learned_ngrams); learned_ngrams = NULL; }
    learned_ngrams_loaded = FALSE;
    load_user_ngrams_locked();
    load_learned_ngrams_locked();
    g_mutex_unlock(&ngram_mutex);
}

void gtv_ngram_stats(guint *out_contexts, guint *out_entries) {
    guint ctxs = 0, entries = 0;
    g_mutex_lock(&ngram_mutex);
    load_learned_ngrams_locked();
    if (learned_ngrams) {
        ctxs = g_hash_table_size(learned_ngrams);
        GHashTableIter iter;
        gpointer k, v;
        g_hash_table_iter_init(&iter, learned_ngrams);
        while (g_hash_table_iter_next(&iter, &k, &v)) {
            entries += ((const GPtrArray *)v)->len;
        }
    }
    g_mutex_unlock(&ngram_mutex);
    if (out_contexts) *out_contexts = ctxs;
    if (out_entries) *out_entries = entries;
}

gboolean gtv_ngram_save(void) {
    g_mutex_lock(&ngram_mutex);
    load_learned_ngrams_locked();
    gboolean ok = save_learned_ngrams_locked();
    g_mutex_unlock(&ngram_mutex);
    return ok;
}

static gboolean is_word_sep(gunichar c) {
    return g_unichar_isspace(c) || g_unichar_ispunct(c);
}

/* Extract up to the last two lowercase words from context.
 * Returns number of words extracted (0, 1, or 2). */
static int extract_tail_words(const gchar *context, gchar **w_prev, gchar **w_last) {
    *w_prev = NULL;
    *w_last = NULL;
    if (!context || !*context || !g_utf8_validate(context, -1, NULL)) return 0;

    GPtrArray *words = g_ptr_array_new_with_free_func(g_free);
    const gchar *p = context;
    while (*p) {
        while (*p && is_word_sep(g_utf8_get_char(p))) p = g_utf8_next_char(p);
        if (!*p) break;
        const gchar *start = p;
        while (*p && !is_word_sep(g_utf8_get_char(p))) p = g_utf8_next_char(p);
        if (p > start) {
            gchar *raw = g_strndup(start, (gsize)(p - start));
            g_ptr_array_add(words, g_utf8_strdown(raw, -1));
            g_free(raw);
        }
    }

    int count = 0;
    if (words->len >= 1) {
        *w_last = g_strdup(g_ptr_array_index(words, words->len - 1));
        count = 1;
    }
    if (words->len >= 2) {
        *w_prev = g_strdup(g_ptr_array_index(words, words->len - 2));
        count = 2;
    }
    g_ptr_array_unref(words);
    return count;
}

static gboolean candidate_matches_prefix(const gchar *cand, const gchar *prefix_lower, const gchar *prefix_folded) {
    if (!prefix_lower || !*prefix_lower) return TRUE;
    gchar *cand_lower = g_utf8_strdown(cand, -1);
    gboolean ok = g_str_has_prefix(cand_lower, prefix_lower);
    g_free(cand_lower);
    if (ok) return TRUE;
    if (prefix_folded && *prefix_folded) {
        gchar *cand_folded = gtv_fold_accents(cand);
        ok = g_str_has_prefix(cand_folded, prefix_folded);
        g_free(cand_folded);
    }
    return ok;
}

static void collect_from_table(GHashTable *table, const gchar *key,
                               const gchar *prefix_lower, const gchar *prefix_folded,
                               GPtrArray *out, guint max) {
    if (!table || !key || !*key || out->len >= max) return;
    GPtrArray *list = g_hash_table_lookup(table, key);
    if (!list) return;
    for (guint i = 0; i < list->len && out->len < max; i++) {
        const NgramCand *c = g_ptr_array_index(list, i);
        if (c->word && candidate_matches_prefix(c->word, prefix_lower, prefix_folded)) {
            add_cand_unique_ci(out, c->word, max);
        }
    }
}

static void collect_for_key(const gchar *key, const gchar *prefix_lower, const gchar *prefix_folded,
                            GPtrArray *out, guint max) {
    if (!key || !*key || out->len >= max) return;
    gchar *folded_key = gtv_fold_accents(key);

    /* 1. Exact personal learned n-grams + 2. Exact external overlay */
    g_mutex_lock(&ngram_mutex);
    load_learned_ngrams_locked();
    load_user_ngrams_locked();
    collect_from_table(learned_ngrams, key, prefix_lower, prefix_folded, out, max);
    collect_from_table(user_ngrams, key, prefix_lower, prefix_folded, out, max);
    g_mutex_unlock(&ngram_mutex);

    if (out->len < max) {
        /* 3. Exact built-in curated Vietnamese table */
        for (size_t i = 0; kBuiltinNgrams[i].ctx != NULL; i++) {
            if (strcmp(kBuiltinNgrams[i].ctx, key) == 0) {
                for (size_t j = 0; j < 5 && kBuiltinNgrams[i].next[j] && out->len < max; j++) {
                    const gchar *w = kBuiltinNgrams[i].next[j];
                    if (candidate_matches_prefix(w, prefix_lower, prefix_folded)) {
                        add_cand_unique_ci(out, w, max);
                    }
                }
                break;
            }
        }
    }

    /* 4. Accent-folded context fallback (e.g., "cam on " matches "cảm ơn") */
    if (out->len < max && folded_key && *folded_key) {
        g_mutex_lock(&ngram_mutex);
        collect_from_table(learned_ngrams_folded, folded_key, prefix_lower, prefix_folded, out, max);
        collect_from_table(user_ngrams_folded, folded_key, prefix_lower, prefix_folded, out, max);
        g_mutex_unlock(&ngram_mutex);

        if (out->len < max) {
            for (size_t i = 0; kBuiltinNgrams[i].ctx != NULL && out->len < max; i++) {
                gchar *bf = gtv_fold_accents(kBuiltinNgrams[i].ctx);
                gboolean match = (bf && strcmp(bf, folded_key) == 0);
                g_free(bf);
                if (match) {
                    for (size_t j = 0; j < 5 && kBuiltinNgrams[i].next[j] && out->len < max; j++) {
                        const gchar *w = kBuiltinNgrams[i].next[j];
                        if (candidate_matches_prefix(w, prefix_lower, prefix_folded)) {
                            add_cand_unique_ci(out, w, max);
                        }
                    }
                }
            }
        }
    }

    g_free(folded_key);
}

void gtv_ngram_learn(const gchar *context, const gchar *word) {
    if (!context || !*context || !word || !*word) return;
    if (!g_utf8_validate(word, -1, NULL)) return;

    gchar *trimmed = g_strdup(word);
    g_strstrip(trimmed);
    if (!is_valid_ngram_word(trimmed)) {
        g_free(trimmed);
        return;
    }

    gchar *w_prev = NULL;
    gchar *w_last = NULL;
    int n = extract_tail_words(context, &w_prev, &w_last);
    if (n == 0 || !w_last || !is_valid_ngram_word(w_last)) {
        g_free(trimmed);
        g_free(w_prev);
        g_free(w_last);
        return;
    }

    g_mutex_lock(&ngram_mutex);
    load_learned_ngrams_locked();
    add_or_bump_cand(learned_ngrams, learned_ngrams_folded, w_last, trimmed, 1);
    if (n >= 2 && w_prev && is_valid_ngram_word(w_prev)) {
        gchar *tri_key = g_strdup_printf("%s %s", w_prev, w_last);
        add_or_bump_cand(learned_ngrams, learned_ngrams_folded, tri_key, trimmed, 1);
        g_free(tri_key);
    }
    save_learned_ngrams_locked();
    g_mutex_unlock(&ngram_mutex);

    g_free(trimmed);
    g_free(w_prev);
    g_free(w_last);
}

void gtv_ngram_predict(const gchar *context, const gchar *prefix, GPtrArray *out, guint max) {
    if (!out || max == 0 || !context || !*context) return;

    gchar *w_prev = NULL;
    gchar *w_last = NULL;
    int n = extract_tail_words(context, &w_prev, &w_last);
    if (n == 0) return;

    gchar *prefix_lower = (prefix && *prefix) ? g_utf8_strdown(prefix, -1) : NULL;
    gchar *prefix_folded = (prefix && *prefix) ? gtv_fold_accents(prefix) : NULL;

    /* Trigram backoff first (2-word context) */
    if (n >= 2 && w_prev && w_last) {
        gchar *tri_key = g_strdup_printf("%s %s", w_prev, w_last);
        collect_for_key(tri_key, prefix_lower, prefix_folded, out, max);
        g_free(tri_key);
    }
    /* Bigram backoff (1-word context) */
    if (out->len < max && w_last) {
        collect_for_key(w_last, prefix_lower, prefix_folded, out, max);
    }

    g_free(prefix_lower);
    g_free(prefix_folded);
    g_free(w_prev);
    g_free(w_last);
}
