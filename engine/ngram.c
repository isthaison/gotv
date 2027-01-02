/* Lightweight offline Vietnamese next-word predictor (bigram + trigram).
 *
 * - Runs in <1ms with zero network calls and zero external dependencies.
 * - Ships a compact built-in table covering high-frequency Vietnamese phrases
 *   (daily chat, office/email, common function words).
 * - Optionally overlays user/external data from gtv_data_path("ngrams.txt"):
 *     context words<TAB>cand1 cand2 cand3 ...
 *   (UTF-8, '#' comments, blank lines ignored).
 */
#include "internal.h"
#include <glib/gstdio.h>
#include <string.h>

typedef struct {
    const gchar *ctx;
    const gchar *next[5];
} BuiltinNgram;

/* Curated high-frequency Vietnamese trigrams & bigrams.
 * Trigrams (two context words) are checked before bigrams (one word). */
static const BuiltinNgram kBuiltinNgrams[] = {
    /* --- Trigrams (2-word context) --- */
    {"cảm ơn", {"bạn", "nhiều", "anh", "chị", "em"}},
    {"xin chào", {"bạn", "mọi", "anh", "chị", "em"}},
    {"xin lỗi", {"bạn", "anh", "chị", "vì", "đã"}},
    {"rất vui", {"được", "khi", "vì", "nếu", "quá"}},
    {"hôm nay", {"mình", "em", "anh", "tôi", "trời"}},
    {"ngày mai", {"mình", "em", "anh", "sẽ", "đi"}},
    {"tuần sau", {"mình", "em", "anh", "sẽ", "có"}},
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
    {"hỗ", {"trợ", "trợ thêm", "tốt", "đầy", "nhanh"}},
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
    {NULL, {NULL, NULL, NULL, NULL, NULL}}
};

static GHashTable *user_ngrams = NULL;
static gboolean user_ngrams_loaded = FALSE;
static GMutex ngram_mutex;

static void free_str_array(gpointer p) {
    g_ptr_array_unref((GPtrArray *)p);
}

static void load_user_ngrams_locked(void) {
    if (user_ngrams_loaded) return;
    user_ngrams_loaded = TRUE;
    user_ngrams = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, free_str_array);

    gchar *path = gtv_data_path("ngrams.txt");
    gchar *contents = NULL;
    if (!path || !g_file_get_contents(path, &contents, NULL, NULL)) {
        g_free(path);
        return;
    }
    g_free(path);

    gchar **lines = g_strsplit_set(contents, "\r\n", -1);
    for (guint i = 0; lines && lines[i]; i++) {
        gchar *line = g_strstrip(lines[i]);
        if (!*line || *line == '#') continue;
        gchar *tab = strchr(line, '\t');
        if (!tab) continue;
        *tab = '\0';
        gchar *ctx_raw = g_strstrip(line);
        gchar *cands_raw = g_strstrip(tab + 1);
        if (!*ctx_raw || !*cands_raw) continue;

        gchar *ctx = g_utf8_strdown(ctx_raw, -1);
        GPtrArray *list = g_hash_table_lookup(user_ngrams, ctx);
        if (!list) {
            list = g_ptr_array_new_with_free_func(g_free);
            g_hash_table_insert(user_ngrams, g_strdup(ctx), list);
        }
        gchar **parts = g_strsplit_set(cands_raw, ",;", -1);
        if (!parts || !parts[0] || !parts[1]) {
            g_strfreev(parts);
            parts = g_strsplit_set(cands_raw, " ", -1);
        }
        for (guint j = 0; parts && parts[j] && list->len < 8; j++) {
            gchar *w = g_strstrip(parts[j]);
            if (*w) g_ptr_array_add(list, g_strdup(w));
        }
        g_strfreev(parts);
        g_free(ctx);
    }
    g_strfreev(lines);
    g_free(contents);
}

void gtv_ngram_reload(void) {
    g_mutex_lock(&ngram_mutex);
    if (user_ngrams) {
        g_hash_table_destroy(user_ngrams);
        user_ngrams = NULL;
    }
    user_ngrams_loaded = FALSE;
    load_user_ngrams_locked();
    g_mutex_unlock(&ngram_mutex);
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

static void collect_for_key(const gchar *key, const gchar *prefix_lower, const gchar *prefix_folded,
                            GPtrArray *out, guint max) {
    if (!key || !*key || out->len >= max) return;

    /* 1. User/external overlay wins */
    g_mutex_lock(&ngram_mutex);
    load_user_ngrams_locked();
    GPtrArray *ulist = user_ngrams ? g_hash_table_lookup(user_ngrams, key) : NULL;
    if (ulist) {
        for (guint i = 0; i < ulist->len && out->len < max; i++) {
            const gchar *w = g_ptr_array_index(ulist, i);
            if (w && candidate_matches_prefix(w, prefix_lower, prefix_folded)) {
                add_candidate_unique(out, w);
            }
        }
    }
    g_mutex_unlock(&ngram_mutex);

    if (out->len >= max) return;

    /* 2. Built-in Vietnamese table */
    for (size_t i = 0; kBuiltinNgrams[i].ctx != NULL; i++) {
        if (strcmp(kBuiltinNgrams[i].ctx, key) == 0) {
            for (size_t j = 0; j < 5 && kBuiltinNgrams[i].next[j] && out->len < max; j++) {
                const gchar *w = kBuiltinNgrams[i].next[j];
                if (candidate_matches_prefix(w, prefix_lower, prefix_folded)) {
                    add_candidate_unique(out, w);
                }
            }
            break;
        }
    }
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
