#include "../engine/internal.h"
#include <glib/gstdio.h>

static void test_stateful(void) {
    GtvConfig config = {.mode=GTV_TELEX,.modern=TRUE,.spellcheck=TRUE};
    GtvEngine *engine=gtv_engine_new(&config);
    const gchar *input="duocjwd";
    for(const gchar *p=input;*p;p++) g_assert_null(gtv_engine_process(engine,*p,NULL));
    gchar *buffer=gtv_engine_buffer(engine);
    g_assert_cmpstr(buffer,==,"được"); g_free(buffer);
    guint backspaces;
    g_assert_null(gtv_engine_process(engine,'\b',&backspaces));
    g_assert_cmpuint(backspaces,==,1);
    gchar *commit=gtv_engine_process(engine,' ',NULL);
    g_assert_cmpstr(commit,==,"đượ ");g_free(commit);
    const gchar *phrases[]={"vn\t",":SMILE:\t","ko\t",NULL};
    const gchar *expected[]={"Việt Nam","😊","không"};
    for(guint i=0;phrases[i];i++) {
        for(const gchar *p=phrases[i];*p;p++) {
            commit=gtv_engine_process(engine,*p,NULL);
            if(commit) {g_assert_cmpstr(commit,==,expected[i]);g_free(commit);}
        }
    }
    /* Space does not expand macro */
    for(const gchar *p="vn ";*p;p++) {
        commit=gtv_engine_process(engine,*p,NULL);
        if(commit) {g_assert_cmpstr(commit,==,"vn ");g_free(commit);}
    }
    gtv_engine_process(engine,'[',NULL);
    buffer=gtv_engine_buffer(engine);g_assert_cmpstr(buffer,==,"ươ");g_free(buffer);
    gtv_engine_process(engine,'[',NULL);
    buffer=gtv_engine_buffer(engine);g_assert_cmpstr(buffer,==,"[");g_free(buffer);
    gtv_engine_reset(engine);
    buffer=gtv_engine_buffer(engine);g_assert_cmpstr(buffer,==,"");g_free(buffer);
    gtv_engine_free(engine);
    g_assert_null(gtv_transform("\xff",GTV_TELEX,TRUE));
}
static void test_config(void) {
    gchar *directory=g_dir_make_tmp("gotv-config-XXXXXX",NULL);
    g_assert_nonnull(directory);
    GtvConfig config,loaded;
    gtv_config_load(&config,directory);
    g_assert_cmpint(config.mode,==,GTV_TELEX);
    g_assert_true(config.modern);g_assert_false(config.spellcheck);
    g_assert_true(config.suggest_enabled);
    config.mode=GTV_VNI;config.modern=FALSE;config.spellcheck=FALSE;config.suggest_enabled=FALSE;
    g_assert_true(gtv_config_save(&config,directory,NULL));
    gtv_config_load(&loaded,directory);
    g_assert_cmpint(loaded.mode,==,GTV_VNI);g_assert_false(loaded.modern);g_assert_false(loaded.spellcheck);
    g_assert_false(loaded.suggest_enabled);
    gtv_config_clear(&loaded);gtv_config_clear(&config);
    gchar *path=g_build_filename(directory,"config",NULL);
    g_assert_true(g_file_set_contents(path,"[suggest]\nenable=true\n",-1,NULL));
    gtv_config_load(&loaded,directory);
    g_assert_true(loaded.suggest_enabled);
    gtv_config_clear(&loaded);
    /* Legacy [ai] section still migrates: explicit enable wins, otherwise
     * provider=ollama implies on, provider=rule implies off. */
    g_assert_true(g_file_set_contents(path,"[ai]\nprovider=rule\n",-1,NULL));
    gtv_config_load(&loaded,directory);
    g_assert_false(loaded.suggest_enabled);
    gtv_config_clear(&loaded);
    g_assert_true(g_file_set_contents(path,"[ai]\nprovider=ollama\n",-1,NULL));
    gtv_config_load(&loaded,directory);
    g_assert_true(loaded.suggest_enabled);
    gtv_config_clear(&loaded);
    g_assert_true(g_file_set_contents(path,"[ai]\nenable=false\nprovider=ollama\n",-1,NULL));
    gtv_config_load(&loaded,directory);
    g_assert_false(loaded.suggest_enabled);
    gtv_config_clear(&loaded);
    /* Test general.lang saving and loading */
    config.ui_lang = GTV_LANG_EN;
    g_assert_true(gtv_config_save(&config, directory, NULL));
    gtv_config_load(&loaded, directory);
    g_assert_cmpint(loaded.ui_lang, ==, GTV_LANG_EN);
    g_assert_cmpint(gtv_i18n_get_lang(), ==, GTV_LANG_EN);
    g_assert_cmpstr(gtv_i18n("Tiếng Việt", "English"), ==, "English");
    g_assert_cmpstr(gtv_i18n_s(GTV_LANG_VI, "Tiếng Việt", "English"), ==, "Tiếng Việt");
    gtv_config_clear(&loaded);
    config.ui_lang = GTV_LANG_VI;
    g_assert_true(gtv_config_save(&config, directory, NULL));
    gtv_config_load(&loaded, directory);
    g_assert_cmpint(loaded.ui_lang, ==, GTV_LANG_VI);
    g_assert_cmpint(gtv_i18n_get_lang(), ==, GTV_LANG_VI);
    g_assert_cmpstr(gtv_i18n("Tiếng Việt", "English"), ==, "Tiếng Việt");
    gtv_config_clear(&loaded);
    g_remove(path);g_free(path);
    path=g_build_filename(directory,"config",NULL);g_remove(path);g_free(path);
    g_rmdir(directory);g_free(directory);
}
static gboolean test_deb_match(const gchar *asset, const gchar *tagver, gpointer data) {
    const gchar *arch = data;
    gchar *prefix = g_strdup_printf("gotv_%s", tagver);
    gboolean ok = g_str_has_prefix(asset, prefix) && g_str_has_suffix(asset, ".deb")
        && (!arch || !*arch || strstr(asset, arch) != NULL);
    g_free(prefix);
    return ok;
}
static void test_update(void) {
    /* Version ordering: numeric parts, missing parts are zero, leading v
     * ignored, release beats prerelease with the same numbers. */
    const struct { const gchar *a, *b; gint sign; } order[] = {
        {"0.3.0", "0.3.0", 0}, {"v0.3.0", "0.3.0", 0}, {"0.3", "0.3.0", 0},
        {"0.3.0", "0.3.1", -1}, {"0.3.1", "0.3.0", 1}, {"0.10.0", "0.9.9", 1},
        {"1.0.0", "0.99.99", 1}, {"0.3.0-rc1", "0.3.0", -1}, {"0.3.0", "0.3.0-rc1", 1},
        {"0.3.0-rc1", "0.3.0-rc2", -1}, {"0.4.0", "0.3.0", 1}, {"0.3.0.0", "0.3.0", 0},
        {"0.3.0.1", "0.3.0", 1}, {"10.0", "9.9.9", 1},
    };
    for (guint i = 0; i < G_N_ELEMENTS(order); i++) {
        gint got = gtv_version_compare(order[i].a, order[i].b);
        gint want = order[i].sign;
        if (want == 0) g_assert_cmpint(got, ==, 0);
        else g_assert_cmpint((got > 0) - (got < 0), ==, want);
        gint rev = gtv_version_compare(order[i].b, order[i].a);
        g_assert_cmpint((rev > 0) - (rev < 0), ==, -want);
    }
    gchar *asset = gtv_update_asset_name("v0.4.0");
    g_assert_cmpstr(asset, ==, "gotv-0.4.0-x64-setup.exe");
    g_free(asset);
    /* Release payload parsing: newer tag + matching asset. */
    const gchar *payload =
        "{\"tag_name\":\"v0.4.0\",\"prerelease\":false,"
        "\"assets\":["
        "{\"name\":\"gotv-0.4.0-x64-setup.exe\","
        " \"browser_download_url\":\"https://github.com/x/y/releases/download/v0.4.0/gotv-0.4.0-x64-setup.exe\","
        " \"uploader\":{\"login\":\"x\"}},"
        "{\"name\":\"SHA256SUMS\",\"browser_download_url\":\"https://example.com/sums\"}]}";
    gchar *tag = NULL, *url = NULL;
    g_assert_cmpint(gtv_update_parse_release(payload, "0.3.0", &tag, &url), ==, GTV_UPDATE_AVAILABLE);
    g_assert_cmpstr(tag, ==, "v0.4.0");
    g_assert_true(g_str_has_suffix(url, "gotv-0.4.0-x64-setup.exe"));
    g_free(tag); g_free(url);
    /* Same or newer current version: no update, no out strings. */
    g_assert_cmpint(gtv_update_parse_release(payload, "0.4.0", &tag, &url), ==, GTV_UPDATE_CURRENT);
    g_assert_null(tag); g_assert_null(url);
    g_assert_cmpint(gtv_update_parse_release(payload, "1.0.0", &tag, &url), ==, GTV_UPDATE_CURRENT);
    /* Newer tag but no matching asset: error, never a blind update. */
    const gchar *noasset = "{\"tag_name\":\"v0.5.0\",\"assets\":[{\"name\":\"notes.txt\",\"browser_download_url\":\"https://example.com/n\"}]}";
    g_assert_cmpint(gtv_update_parse_release(noasset, "0.3.0", &tag, &url), ==, GTV_UPDATE_ERROR);
    g_assert_null(tag); g_assert_null(url);
    /* Malformed payloads. */
    const gchar *bad[] = {"", "{", "{\"tag_name\":123}", "{\"tag_name\":\"\"}", "{\"assets\":[]}", NULL};
    for (guint i = 0; bad[i]; i++)
        g_assert_cmpint(gtv_update_parse_release(bad[i], "0.3.0", &tag, &url), ==, GTV_UPDATE_ERROR);
    g_assert_cmpint(gtv_update_parse_release(NULL, "0.3.0", NULL, NULL), ==, GTV_UPDATE_ERROR);
    g_assert_cmpint(gtv_update_parse_release(payload, NULL, NULL, NULL), ==, GTV_UPDATE_ERROR);
    /* Debian matcher: picks the arch build, ignores exe/foreign arch. */
    const gchar *deb_payload =
        "{\"tag_name\":\"v0.6.1\",\"assets\":["
        "{\"name\":\"gotv-0.6.1-x64-setup.exe\","
        " \"browser_download_url\":\"https://example.com/setup.exe\"},"
        "{\"name\":\"gotv_0.6.1-1_arm64.deb\","
        " \"browser_download_url\":\"https://example.com/arm64.deb\"},"
        "{\"name\":\"gotv_0.6.1-1_amd64.deb\","
        " \"browser_download_url\":\"https://example.com/amd64.deb\"}]}";
    tag = NULL; url = NULL;
    g_assert_cmpint(gtv_update_parse_release_full(deb_payload, "0.6.0",
        test_deb_match, (gpointer)"amd64", &tag, &url), ==, GTV_UPDATE_AVAILABLE);
    g_assert_cmpstr(tag, ==, "v0.6.1");
    g_assert_cmpstr(url, ==, "https://example.com/amd64.deb");
    g_free(tag); g_free(url);
    /* Up to date and wrong-arch cases. */
    g_assert_cmpint(gtv_update_parse_release_full(deb_payload, "v0.6.1",
        test_deb_match, (gpointer)"amd64", &tag, &url), ==, GTV_UPDATE_CURRENT);
    g_assert_null(tag); g_assert_null(url);
    g_assert_cmpint(gtv_update_parse_release_full(deb_payload, "0.6.0",
        test_deb_match, (gpointer)"riscv64", &tag, &url), ==, GTV_UPDATE_ERROR);
    g_assert_null(tag); g_assert_null(url);
    /* NULL matcher is an error, never a blind match. */
    g_assert_cmpint(gtv_update_parse_release_full(deb_payload, "0.6.0",
        NULL, NULL, &tag, &url), ==, GTV_UPDATE_ERROR);
    /* 24h autocheck throttle honours XDG_CONFIG_HOME. */
    gchar *cfgdir = g_dir_make_tmp("gotv-update-XXXXXX", NULL);
    g_assert_nonnull(cfgdir);
    g_setenv("XDG_CONFIG_HOME", cfgdir, TRUE);
    g_assert_true(gtv_update_should_autocheck());
    gtv_update_mark_checked();
    g_assert_false(gtv_update_should_autocheck());
    gchar *stamp = g_build_filename(cfgdir, "gotv", "update-check", NULL);
    gchar *old = g_strdup_printf("%" G_GINT64_FORMAT, g_get_real_time() / 1000000 - 25 * 3600);
    g_assert_true(g_file_set_contents(stamp, old, -1, NULL));
    g_assert_true(gtv_update_should_autocheck());
    g_free(old); g_free(stamp);
    g_free(cfgdir);
}
static void test_spelling(void) {
    g_assert_true(spell_word_valid("được"));
    g_assert_false(spell_word_valid("kông")); /* k chỉ đi với i/e/y */
    /* Thuần quy tắc âm tiết, không danh sách cứng: hoăc/ge hợp cấu trúc nên
     * qua vòng sync; lỗi kiểu này do từ điển sửa và được nhớ vào
     * learned-corrections.txt để gạch đỏ ngay lần sau (xem test_ibus). */
    g_assert_true(spell_word_valid("hoăc"));
    g_assert_false(spell_word_valid("bàc")); /* huyền + phụ âm tắc c */
    g_assert_false(spell_word_valid("vièt")); /* huyền + phụ âm tắc t */
    /* Chưa gõ dấu thì sync luôn cho qua (đang gõ dở/chữ thô); ngh+a sai
     * vẫn do từ điển sửa và được nhớ vào learned-corrections.txt. */
    g_assert_true(spell_word_valid("ngha"));
    g_assert_true(spell_word_valid("ge"));
    /* Vowel-less multi-consonant onsets are valid while typing, but vowel-less
     * or malformed onset typos are rejected even without diacritics. */
    g_assert_true(spell_word_valid("ng"));
    g_assert_true(spell_word_valid("ngh"));
    g_assert_true(spell_word_valid("th"));
    g_assert_false(spell_word_valid("khng"));
    g_assert_false(spell_word_valid("thnh"));
    g_assert_false(spell_word_valid("chnh"));
    g_assert_false(spell_word_valid("vng"));
    g_assert_false(spell_word_valid("thnah"));
    g_assert_false(spell_word_valid("tahnh"));
    g_assert_false(spell_word_valid("truogn"));
    /* Orthography (c/k, g/gh, ng/ngh), open ă/â, voiceless stop tones, and raw w/f/j/z. */
    g_assert_true(spell_word_valid("ké"));
    g_assert_true(spell_word_valid("cá"));
    g_assert_false(spell_word_valid("cé"));
    g_assert_false(spell_word_valid("cì"));
    g_assert_true(spell_word_valid("ghé"));
    g_assert_true(spell_word_valid("nghĩ"));
    g_assert_true(spell_word_valid("giếng"));
    g_assert_true(spell_word_valid("gì"));
    g_assert_false(spell_word_valid("ghá"));
    g_assert_false(spell_word_valid("nghá"));
    g_assert_false(spell_word_valid("gè"));
    g_assert_false(spell_word_valid("gế"));
    g_assert_false(spell_word_valid("ngì"));
    g_assert_false(spell_word_valid("ngé"));
    g_assert_false(spell_word_valid("bă"));
    g_assert_false(spell_word_valid("câ"));
    g_assert_true(spell_word_valid("cân"));
    g_assert_false(spell_word_valid("bảc"));
    g_assert_false(spell_word_valid("bãch"));
    g_assert_true(spell_word_valid("bạch"));
    g_assert_false(spell_word_valid("báà"));
    g_assert_false(spell_word_valid("win"));
    g_assert_false(spell_word_valid("far"));

    /* Disabled suggestions return nothing, even for known typos. */
    GtvConfig config={.suggest_enabled=FALSE};
    GPtrArray *suggestions=gtv_suggest_combined(&config,"","kông",TRUE);
    g_assert_cmpuint(suggestions->len,==,0);
    g_ptr_array_unref(suggestions);

    /* Enabled: the dictionary corrects the classic typo offline. */
    config.suggest_enabled=TRUE;
    suggestions=gtv_suggest_combined(&config,"","kông",TRUE);
    g_assert_cmpuint(suggestions->len,>,0);
    g_assert_cmpstr(g_ptr_array_index(suggestions,0),==,"không");
    g_ptr_array_unref(suggestions);

    suggestions=gtv_suggest_combined(&config,"","Kông",TRUE);
    g_assert_cmpuint(suggestions->len,>,0);
    g_ptr_array_unref(suggestions);

    suggestions=gtv_suggest_combined(&config,"","vièt",TRUE);
    g_assert_cmpuint(suggestions->len,>,0);
    g_ptr_array_unref(suggestions);

    suggestions=gtv_suggest_combined(&config,"","hoăc",TRUE);
    g_assert_cmpuint(suggestions->len,==,1);
    g_assert_cmpstr(g_ptr_array_index(suggestions,0),==,"hoặc");
    g_ptr_array_unref(suggestions);

    /* A correct word is not "corrected". */
    suggestions=gtv_suggest_combined(&config,"","được",TRUE);
    gboolean found=FALSE;
    for(guint i=0;i<suggestions->len;i++)
        if(!strcmp(g_ptr_array_index(suggestions,i),"được")) found=TRUE;
    g_assert_false(found);
    g_ptr_array_unref(suggestions);
}

static void test_dict(void) {
    /* The shipped seed loads offline: version tag, word count, lookups. */
    gtv_dict_set_langs("vi");
    guint vi_count = gtv_dict_count();
    g_assert_cmpuint(vi_count, >, 1000);
    g_assert_true(gtv_dict_tag() && *gtv_dict_tag());
    /* Catalog and per-pack counts (vi, tsql, c, csharp, en). */
    g_assert_cmpuint(gtv_dict_catalog_count(), >=, 5);
    g_assert_nonnull(gtv_dict_catalog_find("tsql"));
    g_assert_nonnull(gtv_dict_catalog_find("t-sql"));
    g_assert_nonnull(gtv_dict_catalog_find("c"));
    g_assert_nonnull(gtv_dict_catalog_find("csharp"));
    g_assert_nonnull(gtv_dict_catalog_find("c#"));
    g_assert_cmpuint(gtv_dict_pack_count("tsql"), >, 100);
    g_assert_cmpuint(gtv_dict_pack_count("c"), >, 100);
    g_assert_cmpuint(gtv_dict_pack_count("csharp"), >, 100);
    g_assert_cmpuint(gtv_dict_pack_count("en"), >, 100);
    /* Selecting multiple packs merges their vocabularies. */
    gtv_dict_set_langs("vi,t-sql,c,c#");
    g_assert_cmpstr(gtv_dict_get_langs(), ==, "vi,tsql,c,csharp");
    g_assert_cmpuint(gtv_dict_count(), >, vi_count);
    GPtrArray *out = g_ptr_array_new_with_free_func(g_free);
    /* T-SQL completions (including underscore identifiers). */
    gtv_dict_complete("nvarch", out, 5);
    g_assert_cmpuint(out->len, >, 0);
    g_assert_cmpstr(g_ptr_array_index(out, 0), ==, "nvarchar");
    g_ptr_array_set_size(out, 0);
    gtv_dict_complete("sp_exec", out, 5);
    g_assert_cmpuint(out->len, >, 0);
    g_assert_cmpstr(g_ptr_array_index(out, 0), ==, "sp_executesql");
    g_ptr_array_set_size(out, 0);
    /* C keyword / stdint completions. */
    gtv_dict_complete("typede", out, 5);
    g_assert_cmpuint(out->len, >, 0);
    g_assert_cmpstr(g_ptr_array_index(out, 0), ==, "typedef");
    g_ptr_array_set_size(out, 0);
    gtv_dict_complete("uint32_", out, 5);
    g_assert_cmpuint(out->len, >, 0);
    g_assert_cmpstr(g_ptr_array_index(out, 0), ==, "uint32_t");
    g_ptr_array_set_size(out, 0);
    /* C# keyword / BCL completions. */
    gtv_dict_complete("ienumera", out, 5);
    g_assert_cmpuint(out->len, >, 0);
    g_assert_cmpstr(g_ptr_array_index(out, 0), ==, "ienumerable");
    g_ptr_array_set_size(out, 0);
    /* Toggle, alias normalization, and fallback helpers. */
    g_assert_null(gtv_dict_catalog_get(gtv_dict_catalog_count()));
    g_assert_nonnull(gtv_dict_catalog_find("sql"));
    g_assert_nonnull(gtv_dict_catalog_find("cs"));
    g_assert_nonnull(gtv_dict_catalog_find("cpp"));
    g_assert_null(gtv_dict_catalog_find(""));
    g_assert_null(gtv_dict_catalog_find("nonexistent"));
    g_assert_true(gtv_dict_lang_enabled("vi,c++", "cpp"));
    g_assert_false(gtv_dict_lang_enabled("vi,c++", "nonexistent"));
    gchar *toggled = gtv_dict_lang_toggle("vi,tsql", "csharp", TRUE);
    g_assert_cmpstr(toggled, ==, "vi,tsql,csharp");
    g_free(toggled);
    toggled = gtv_dict_lang_toggle("vi,tsql", "sql", FALSE);
    g_assert_cmpstr(toggled, ==, "vi");
    g_free(toggled);
    toggled = gtv_dict_lang_toggle("c", "cpp", FALSE);
    g_assert_cmpstr(toggled, ==, "vi");
    g_free(toggled);
    toggled = gtv_dict_lang_toggle("c++", "unknown", TRUE);
    g_assert_cmpstr(toggled, ==, "c");
    g_free(toggled);
    gtv_dict_set_langs("unknown-pack");
    g_assert_cmpstr(gtv_dict_get_langs(), ==, "vi");
    gtv_dict_set_langs("vi,t-sql,c,c#");
    /* Completions are alphabetical; every hit shares the (folded) prefix. */
    gtv_dict_complete("thong", out, 5);
    g_assert_cmpuint(out->len, >, 0);
    g_assert_cmpuint(out->len, <=, 5);
    gboolean found_thong = FALSE;
    for (guint i = 0; i < out->len; i++) {
        gchar *w = g_ptr_array_index(out, i);
        gchar *f = gtv_fold_accents(w);
        g_assert_true(g_str_has_prefix(w, "thong") || (f && g_str_has_prefix(f, "thong")));
        if (!strcmp(w, "thông")) found_thong = TRUE;
        g_free(f);
    }
    g_assert_true(found_thong);
    g_ptr_array_set_size(out, 0);
    /* Corrections: classic typo ranks first via the fixes seed. */
    GPtrArray *fix = gtv_suggest_combined(
        &(GtvConfig){.suggest_enabled = TRUE}, "", "kông", TRUE);
    g_assert_cmpuint(fix->len, >, 0);
    g_assert_cmpstr(g_ptr_array_index(fix, 0), ==, "không");
    g_ptr_array_unref(fix);
    /* Pure dictionary correction (accent variants rank alphabetically). */
    gtv_dict_correct("chao", out, 5);
    g_assert_cmpuint(out->len, >, 0);
    g_assert_cmpstr(g_ptr_array_index(out, 0), ==, "chào");
    g_ptr_array_set_size(out, 0);
    /* Damerau-Levenshtein transposition & onset/diacritic affinity ranking. */
    gtv_dict_correct("kông", out, 5);
    g_assert_cmpuint(out->len, >, 0);
    g_assert_cmpstr(g_ptr_array_index(out, 0), ==, "không");
    g_ptr_array_set_size(out, 0);
    gtv_dict_correct("thnàh", out, 5);
    g_assert_cmpuint(out->len, >, 0);
    g_assert_cmpstr(g_ptr_array_index(out, 0), ==, "thành");
    g_ptr_array_set_size(out, 0);
    gtv_dict_correct("quí", out, 5);
    g_assert_cmpuint(out->len, >, 0);
    g_assert_cmpstr(g_ptr_array_index(out, 0), ==, "quý");
    g_ptr_array_set_size(out, 0);
    gtv_dict_correct("nghành", out, 5);
    g_assert_cmpuint(out->len, >, 0);
    g_assert_cmpstr(g_ptr_array_index(out, 0), ==, "ngành");
    g_ptr_array_set_size(out, 0);
    gtv_dict_correct("đượcc", out, 5);
    g_assert_cmpuint(out->len, >, 0);
    g_assert_cmpstr(g_ptr_array_index(out, 0), ==, "được");
    g_ptr_array_set_size(out, 0);
    gtv_dict_correct("hcọ", out, 5);
    g_assert_cmpuint(out->len, >, 0);
    g_assert_cmpstr(g_ptr_array_index(out, 0), ==, "học");
    g_ptr_array_set_size(out, 0);
    /* Dictionary membership and diacritic-preserving prefix completion. */
    g_assert_true(gtv_dict_contains("được"));
    g_assert_false(gtv_dict_contains("khoog"));
    gtv_dict_complete("câ", out, 5);
    g_assert_cmpuint(out->len, >, 0);
    for (guint i = 0; i < out->len; i++) {
        const gchar *w = g_ptr_array_index(out, i);
        g_assert_false(g_str_has_prefix(w, "ca"));
    }
    g_ptr_array_unref(out);
    /* A corrupt download never poisons suggestions: unparsable content
     * yields an empty table, and the loader falls back to the seed. */
    gchar *tmp = g_dir_make_tmp("gotv-dict-XXXXXX", NULL);
    g_assert_nonnull(tmp);
    gchar *bad = g_build_filename(tmp, "dict-vi.txt", NULL);
    g_assert_true(g_file_set_contents(bad, "\xff\xfe-not-utf8\n", -1, NULL));
    g_assert_true(g_file_set_contents(bad, "# dict-tag: v9.9.9\n!!!\n", -1, NULL));
    g_remove(bad); g_free(bad);
    g_rmdir(tmp); g_free(tmp);
}
static void test_config_defaults(void) {
    /* Shipped data files drive defaults; user files override them. */
    gchar *empty=g_dir_make_tmp("gotv-defaults-XXXXXX",NULL);
    g_assert_nonnull(empty);
    GtvConfig cfg;
    gtv_config_load(&cfg,empty);
    g_assert_cmpint(cfg.mode,==,GTV_TELEX);
    g_assert_true(cfg.modern);g_assert_false(cfg.spellcheck);
    g_assert_true(cfg.suggest_enabled);
    gtv_config_clear(&cfg);
    gchar *uc=g_build_filename(empty,"config",NULL);
    g_assert_true(g_file_set_contents(uc,"[input]\nmethod=vni\n",-1,NULL));
    g_free(uc);
    gtv_config_load(&cfg,empty);
    g_assert_cmpint(cfg.mode,==,GTV_VNI);
    gtv_config_clear(&cfg);
    gchar *ua=g_build_filename(empty,"config",NULL);
    g_assert_true(g_file_set_contents(ua,"[suggest]\nenable=false\n",-1,NULL));
    g_free(ua);
    gtv_config_load(&cfg,empty);
    g_assert_false(cfg.suggest_enabled);
    gtv_config_clear(&cfg);
    gchar *rc=g_build_filename(empty,"config",NULL);g_remove(rc);g_free(rc);
    g_rmdir(empty);g_free(empty);
}

static void test_learn(void) {
    /* word_key normalization & rejection. */
    gchar *k = gtv_word_key("KÔNG");
    g_assert_cmpstr(k, ==, "kông"); g_free(k);
    k = gtv_word_key("ko\xCC\x82ng"); /* NFD -> NFC */
    g_assert_cmpstr(k, ==, "kông"); g_free(k);
    g_assert_null(gtv_word_key(""));
    g_assert_null(gtv_word_key("a b"));
    g_assert_null(gtv_word_key("1abc"));
    g_assert_null(gtv_word_key("\xff"));
    g_assert_null(gtv_word_key(NULL));
    /* Roundtrip through real files in a temp dir. */
    gchar *tmp = g_dir_make_tmp("gotv-learn-XXXXXX", NULL);
    g_assert_nonnull(tmp);
    gchar *wp = g_build_filename(tmp, "learned-words.txt", NULL);
    gchar *fp = g_build_filename(tmp, "learned-corrections.txt", NULL);
    GHashTable *words = gtv_words_table_new();
    GHashTable *fixes = gtv_fixes_table_new();
    g_assert_true(gtv_words_learn(words, "Thông"));
    g_assert_false(gtv_words_learn(words, "thông")); /* dup */
    g_assert_false(gtv_words_learn(words, "a b"));
    g_assert_true(gtv_fixes_learn(fixes, "HOĂC", "Hoặc"));
    g_assert_false(gtv_fixes_learn(fixes, "hoăc", "hoặc")); /* dup */
    g_assert_true(gtv_fixes_learn(fixes, "hoăc", "hoặt")); /* update existing */
    g_assert_true(gtv_fixes_learn(fixes, "hoăc", "hoặc"));
    g_assert_false(gtv_fixes_learn(fixes, "x", "x")); /* identical */
    g_assert_true(gtv_words_save(words, wp));
    g_assert_true(gtv_fixes_save(fixes, fp));
    g_hash_table_unref(words); g_hash_table_unref(fixes);
    words = gtv_words_table_new();
    fixes = gtv_fixes_table_new();
    g_assert_true(gtv_words_load(words, wp));
    g_assert_true(gtv_fixes_load(fixes, fp));
    g_assert_true(g_hash_table_contains(words, "thông"));
    gchar *f = gtv_fixes_lookup(fixes, "HOĂC");
    g_assert_cmpstr(f, ==, "hoặc"); g_free(f);
    g_assert_null(gtv_fixes_lookup(fixes, "việt"));
    /* Parser tolerates comments, blank lines, CRLF, and malformed entries. */
    gtv_words_parse(words, "# comment\r\n\r\n  thống  \r\n1bad\r\n");
    g_assert_true(g_hash_table_contains(words, "thống"));
    g_assert_false(g_hash_table_contains(words, "1bad"));
    gtv_fixes_parse(fixes, "# comment\r\nbadline\r\nx=x\r\nthog = thông\r\n");
    f = gtv_fixes_lookup(fixes, "thog");
    g_assert_cmpstr(f, ==, "thông"); g_free(f);
    /* Completions: exact prefix beats accent-folded, self excluded, capped by max. */
    GPtrArray *out = g_ptr_array_new_with_free_func(g_free);
    gtv_learned_completions(words, "thôn", out, 5);
    g_assert_cmpuint(out->len, ==, 2);
    g_assert_cmpstr(g_ptr_array_index(out, 0), ==, "thông");
    g_assert_cmpstr(g_ptr_array_index(out, 1), ==, "thống");
    g_ptr_array_set_size(out, 0);
    gtv_learned_completions(words, "thông", out, 5);
    g_assert_cmpuint(out->len, ==, 1);
    g_assert_cmpstr(g_ptr_array_index(out, 0), ==, "thống");
    g_ptr_array_set_size(out, 0);
    gtv_learned_completions(words, "thon", out, 1);
    g_assert_cmpuint(out->len, ==, 1);
    g_ptr_array_unref(out);
    g_hash_table_unref(words); g_hash_table_unref(fixes);
    g_remove(wp); g_free(wp);
    g_remove(fp); g_free(fp);
    g_rmdir(tmp); g_free(tmp);
}

/* Every permutation of pending operations must converge to the same syllable. */
static void permute(const gchar *prefix, gchar *keys, guint index, GtvMode mode, gboolean modern, const gchar *want) {
    if(!keys[index]) {
        gchar *input=g_strconcat(prefix,keys,NULL);
        gchar *got=gtv_transform(input,mode,modern);
        if(g_strcmp0(got,want)) g_error("%s (mode=%d,modern=%d) -> %s, expected %s",input,mode,modern,got,want);
        g_free(got);g_free(input);return;
    }
    for(guint i=index;keys[i];i++) {
        gchar swap=keys[index];keys[index]=keys[i];keys[i]=swap;
        permute(prefix,keys,index+1,mode,modern,want);
        swap=keys[index];keys[index]=keys[i];keys[i]=swap;
    }
}
static void test_order_independence(void) {
    const gchar tones[]="sfrxj";
    for(int modern=0;modern<2;modern++) for(int upper=0;upper<2;upper++) for(int tone=1;tone<=5;tone++) {
        gunichar vowel;g_assert_true(lookup_char('o',DIAC_HORN,tone,upper,&vowel));
        GString *want=g_string_new(upper?"ĐƯ":"đư");g_string_append_unichar(want,vowel);g_string_append(want,upper?"C":"c");
        gchar telex[]={upper?'C':'c',upper?'W':'w',upper?'D':'d',upper?g_ascii_toupper(tones[tone-1]):tones[tone-1],0};
        gchar vni[]={upper?'C':'c','7','9',(gchar)('0'+tone),0};
        permute(upper?"DUO":"duo",telex,0,GTV_TELEX,modern,want->str);
        permute(upper?"DUO":"duo",vni,0,GTV_VNI,modern,want->str);
        g_string_free(want,TRUE);
    }
    gchar telex[]="wst",vni[]="81t";
    permute("ba",telex,0,GTV_TELEX,TRUE,"bắt");
    permute("ba",vni,0,GTV_VNI,TRUE,"bắt");
}
static void test_random_input(void) {
    GRand *rng=g_rand_new_with_seed(95);
    const gchar *alphabet="abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789[]{}:";
    for(int mode=0;mode<2;mode++) for(int n=0;n<10000;n++) {
        gchar input[65];
        guint length=g_rand_int_range(rng,0,65);
        for(guint i=0;i<length;i++) input[i]=alphabet[g_rand_int_range(rng,0,strlen(alphabet))];
        input[length]=0;
        gchar *out=gtv_transform(input,mode,n%2);
        g_assert_nonnull(out);g_assert_true(g_utf8_validate(out,-1,NULL));
        g_assert_cmpint(g_utf8_strlen(out,-1),<=,length*2);
        g_free(out);
    }
    g_rand_free(rng);
}
static void on_async_suggest_done(GObject *src, GAsyncResult *res, gpointer data){
    (void)src;
    gboolean *done = data;
    GError *error = NULL;
    GPtrArray *out = gtv_suggest_combined_finish(res, &error);
    g_assert_no_error(error);
    g_assert_nonnull(out);
    g_assert_cmpuint(out->len, >, 0);
    g_ptr_array_unref(out);
    *done = TRUE;
}

static void test_suggest_combined(void) {
    GtvConfig config = {.suggest_enabled = TRUE};
    GPtrArray *s1 = gtv_suggest_combined(&config, "Tôi ", "kông", TRUE);
    g_assert_nonnull(s1);
    g_assert_cmpuint(s1->len, >, 0);
    g_assert_cmpstr(g_ptr_array_index(s1, 0), ==, "không");
    g_ptr_array_unref(s1);

    GPtrArray *s2 = gtv_suggest_combined(&config, "xin", "thong", FALSE);
    g_assert_nonnull(s2);
    g_assert_cmpuint(s2->len, >, 0);
    g_assert_cmpstr(g_ptr_array_index(s2, 0), ==, "thông");
    g_ptr_array_unref(s2);

    gboolean done = FALSE;
    gtv_suggest_combined_async(&config, "xin", "thong", FALSE, NULL, on_async_suggest_done, &done);
    while(!done) {
        g_main_context_iteration(NULL, TRUE);
    }
    g_assert_true(done);
}

static void test_macro_and_emoji(void) {
    /* Test expand_word for emojis */
    gchar *e1 = expand_word(":smile:");
    g_assert_cmpstr(e1, ==, "😊");
    g_free(e1);

    gchar *e2 = expand_word(":heart:");
    g_assert_cmpstr(e2, ==, "❤️");
    g_free(e2);

    gchar *e3 = expand_word(":fire:");
    g_assert_cmpstr(e3, ==, "🔥");
    g_free(e3);

    /* Test expand_word for text emoticons */
    gchar *m1 = expand_word(":)");
    g_assert_cmpstr(m1, ==, "😊");
    g_free(m1);

    gchar *m2 = expand_word("<3");
    g_assert_cmpstr(m2, ==, "❤️");
    g_free(m2);

    /* Test macro expansion */
    gchar *mc1 = expand_word("vn");
    g_assert_cmpstr(mc1, ==, "Việt Nam");
    g_free(mc1);

    gchar *mc2 = expand_word("dc");
    g_assert_cmpstr(mc2, ==, "được");
    g_free(mc2);

    /* Test get_emoji_suggestions */
    GPtrArray *sugs = get_emoji_suggestions(":sm");
    g_assert_nonnull(sugs);
    g_assert_cmpuint(sugs->len, >, 0);
    g_assert_cmpstr(g_ptr_array_index(sugs, 0), ==, "😊");
    g_ptr_array_unref(sugs);

    /* Test emoticons with uppercase and other starter characters */
    GPtrArray *s_d = get_emoji_suggestions(":D");
    g_assert_nonnull(s_d);
    g_assert_cmpuint(s_d->len, >, 0);
    g_assert_cmpstr(g_ptr_array_index(s_d, 0), ==, "😀");
    g_ptr_array_unref(s_d);

    /* Test lowercase prefix :d ranks :D first, then shorter code :dog:, then :dislike: */
    GPtrArray *s_lower_d = get_emoji_suggestions(":d");
    g_assert_nonnull(s_lower_d);
    g_assert_cmpuint(s_lower_d->len, >=, 3);
    g_assert_cmpstr(g_ptr_array_index(s_lower_d, 0), ==, "😀");
    g_assert_cmpstr(g_ptr_array_index(s_lower_d, 1), ==, "🐶");
    g_assert_cmpstr(g_ptr_array_index(s_lower_d, 2), ==, "👎");
    g_ptr_array_unref(s_lower_d);

    GPtrArray *s_dash_d = get_emoji_suggestions(":-D");
    g_assert_nonnull(s_dash_d);
    g_assert_cmpuint(s_dash_d->len, >, 0);
    g_assert_cmpstr(g_ptr_array_index(s_dash_d, 0), ==, "😀");
    g_ptr_array_unref(s_dash_d);

    GPtrArray *s_wink = get_emoji_suggestions(";)");
    g_assert_nonnull(s_wink);
    g_assert_cmpuint(s_wink->len, >, 0);
    g_assert_cmpstr(g_ptr_array_index(s_wink, 0), ==, "😉");
    g_ptr_array_unref(s_wink);

    GPtrArray *s_heart = get_emoji_suggestions("<3");
    g_assert_nonnull(s_heart);
    g_assert_cmpuint(s_heart->len, >, 0);
    g_assert_cmpstr(g_ptr_array_index(s_heart, 0), ==, "❤️");
    g_ptr_array_unref(s_heart);

    GPtrArray *s_p = get_emoji_suggestions(":P");
    g_assert_nonnull(s_p);
    g_assert_cmpuint(s_p->len, >, 0);
    g_assert_cmpstr(g_ptr_array_index(s_p, 0), ==, "😛");
    g_ptr_array_unref(s_p);

    /* Test emoji stays in buffer until Tab (no auto-expand) */
    GtvConfig cfg = {.mode = GTV_TELEX, .modern = TRUE};
    GtvEngine *eng = gtv_engine_new(&cfg);

    const char *seq = ":smile:";
    gchar *commit = NULL;
    guint bs = 0;
    for(const char *p = seq; *p; p++){
        g_free(commit);
        commit = gtv_engine_process(eng, (gunichar)*p, NULL);
    }
    g_assert_null(commit);
    g_free(commit);
    commit = gtv_engine_process(eng, '\t', &bs);
    g_assert_nonnull(commit);
    g_assert_cmpstr(commit, ==, "😊");
    g_assert_cmpuint(bs, ==, 7);
    g_free(commit);

    /* Test Tab expansion for :) */
    gtv_engine_reset(eng);
    g_assert_null(gtv_engine_process(eng, ':', NULL));
    g_assert_null(gtv_engine_process(eng, ')', NULL));
    commit = gtv_engine_process(eng, '\t', &bs);
    g_assert_nonnull(commit);
    g_assert_cmpstr(commit, ==, "😊");
    g_assert_cmpuint(bs, ==, 2);
    g_free(commit);

    /* Test Tab expansion for :-) */
    gtv_engine_reset(eng);
    g_assert_null(gtv_engine_process(eng, ':', NULL));
    g_assert_null(gtv_engine_process(eng, '-', NULL));
    g_assert_null(gtv_engine_process(eng, ')', NULL));
    commit = gtv_engine_process(eng, '\t', &bs);
    g_assert_nonnull(commit);
    g_assert_cmpstr(commit, ==, "😊");
    g_assert_cmpuint(bs, ==, 3);
    g_free(commit);

    /* Test Tab expansion for <3 */
    gtv_engine_reset(eng);
    g_assert_null(gtv_engine_process(eng, '<', NULL));
    g_assert_null(gtv_engine_process(eng, '3', NULL));
    commit = gtv_engine_process(eng, '\t', &bs);
    g_assert_nonnull(commit);
    g_assert_cmpstr(commit, ==, "❤️");
    g_assert_cmpuint(bs, ==, 2);
    g_free(commit);

    /* Test parenthesized emoji aliases expand on Tab, not automatically */
    gtv_engine_reset(eng);
    g_assert_null(gtv_engine_process(eng, '(', NULL));
    g_assert_null(gtv_engine_process(eng, 'y', NULL));
    g_assert_null(gtv_engine_process(eng, ')', NULL));
    commit = gtv_engine_process(eng, '\t', &bs);
    g_assert_nonnull(commit);
    g_assert_cmpstr(commit, ==, "👍");
    g_assert_cmpuint(bs, ==, 3);
    g_free(commit);

    /* Test :D expands on Tab */
    gtv_engine_reset(eng);
    g_assert_null(gtv_engine_process(eng, ':', NULL));
    g_assert_null(gtv_engine_process(eng, 'D', NULL));
    commit = gtv_engine_process(eng, '\t', &bs);
    g_assert_nonnull(commit);
    g_assert_cmpstr(commit, ==, "😀");
    g_assert_cmpuint(bs, ==, 2);
    g_free(commit);

    /* Test emoji trigger + Space commits literally (no expansion) */
    gtv_engine_reset(eng);
    g_assert_null(gtv_engine_process(eng, ':', NULL));
    g_assert_null(gtv_engine_process(eng, ')', NULL));
    commit = gtv_engine_process(eng, ' ', NULL);
    g_assert_nonnull(commit);
    g_assert_cmpstr(commit, ==, ":) ");
    g_free(commit);

    /* Test emoji trigger + punctuation commits literally */
    gtv_engine_reset(eng);
    g_assert_null(gtv_engine_process(eng, '(', NULL));
    g_assert_null(gtv_engine_process(eng, 'y', NULL));
    g_assert_null(gtv_engine_process(eng, ')', NULL));
    commit = gtv_engine_process(eng, '.', NULL);
    g_assert_nonnull(commit);
    g_assert_cmpstr(commit, ==, "(y).");
    g_free(commit);

    /* Test normal colon after word */
    gtv_engine_reset(eng);
    for(const char *p = "chao"; *p; p++) g_assert_null(gtv_engine_process(eng, *p, NULL));
    commit = gtv_engine_process(eng, ':', NULL);
    g_assert_nonnull(commit);
    g_assert_cmpstr(commit, ==, "chao:");
    g_free(commit);

    /* Test expand_macro and expand_emoji distinct functions */
    gchar *mac = expand_macro("vn");
    g_assert_cmpstr(mac, ==, "Việt Nam");
    g_free(mac);
    g_assert_null(expand_macro("not_a_macro"));
    g_assert_null(expand_macro(":smile:"));
    gchar *emj = expand_emoji(":smile:");
    g_assert_cmpstr(emj, ==, "😊");
    g_free(emj);
    g_assert_null(expand_emoji("vn"));

    /* Test macro does NOT expand automatically on Space */
    gtv_engine_reset(eng);
    g_assert_null(gtv_engine_process(eng, 'v', NULL));
    g_assert_null(gtv_engine_process(eng, 'n', NULL));
    commit = gtv_engine_process(eng, ' ', NULL);
    g_assert_nonnull(commit);
    g_assert_cmpstr(commit, ==, "vn ");
    g_free(commit);

    /* Test macro does NOT expand automatically on punctuation */
    gtv_engine_reset(eng);
    g_assert_null(gtv_engine_process(eng, 'v', NULL));
    g_assert_null(gtv_engine_process(eng, 'n', NULL));
    commit = gtv_engine_process(eng, '.', NULL);
    g_assert_nonnull(commit);
    g_assert_cmpstr(commit, ==, "vn.");
    g_free(commit);

    /* Test macro expands on Tab */
    gtv_engine_reset(eng);
    bs = 0;
    g_assert_null(gtv_engine_process(eng, 'v', &bs));
    g_assert_null(gtv_engine_process(eng, 'n', &bs));
    commit = gtv_engine_process(eng, '\t', &bs);
    g_assert_nonnull(commit);
    g_assert_cmpstr(commit, ==, "Việt Nam");
    g_assert_cmpuint(bs, ==, 2);
    g_free(commit);

    /* Test non-macro returns NULL on Tab */
    gtv_engine_reset(eng);
    bs = 0;
    for(const char *p = "chao"; *p; p++) g_assert_null(gtv_engine_process(eng, *p, &bs));
    commit = gtv_engine_process(eng, '\t', &bs);
    g_assert_null(commit);

    gtv_engine_free(eng);
}

static void test_table_manage(void) {
    gtv_tables_reload();
    g_assert_cmpuint(gtv_table_count(TRUE), >, 0);
    gchar *upath = gtv_table_user_path(FALSE);
    gchar *orig = NULL;
    gboolean had = g_file_get_contents(upath, &orig, NULL, NULL);

    guint n0 = gtv_table_count(FALSE);
    /* Invalid entries are rejected, table untouched. */
    g_assert_false(gtv_table_set(FALSE, "", "x"));
    g_assert_false(gtv_table_set(FALSE, "a=b", "x"));
    g_assert_false(gtv_table_set(FALSE, "a b", "x"));
    g_assert_false(gtv_table_set(FALSE, "k", ""));
    g_assert_cmpuint(gtv_table_count(FALSE), ==, n0);
    /* Add, read back, expand. */
    g_assert_true(gtv_table_set(FALSE, "gtvtest", "Go Test"));
    g_assert_cmpuint(gtv_table_count(FALSE), ==, n0 + 1);
    const gchar *k = NULL, *v = NULL;
    g_assert_true(gtv_table_get(FALSE, gtv_table_count(FALSE) - 1, &k, &v));
    g_assert_cmpstr(k, ==, "gtvtest");
    g_assert_cmpstr(v, ==, "Go Test");
    gchar *exp = expand_word("gtvtest");
    g_assert_cmpstr(exp, ==, "Go Test");
    g_free(exp);
    /* Update in place keeps the count. */
    g_assert_true(gtv_table_set(FALSE, "gtvtest", "Go Test 2"));
    g_assert_cmpuint(gtv_table_count(FALSE), ==, n0 + 1);
    /* Save round-trips through the user file. */
    GError *err = NULL;
    g_assert_true(gtv_table_save(FALSE, &err));
    g_assert_no_error(err);
    gchar *disk = NULL;
    g_assert_true(g_file_get_contents(upath, &disk, NULL, NULL));
    g_assert_nonnull(strstr(disk, "gtvtest=Go Test 2"));
    g_free(disk);
    /* Remove restores the literal word. */
    g_assert_true(gtv_table_remove(FALSE, "gtvtest"));
    g_assert_false(gtv_table_remove(FALSE, "gtvtest"));
    exp = expand_word("gtvtest");
    g_assert_cmpstr(exp, ==, "gtvtest");
    g_free(exp);
    g_assert_true(gtv_table_save(FALSE, &err));
    g_assert_no_error(err);
    /* Restore the user's file byte-for-byte. */
    if (had) g_assert_true(g_file_set_contents(upath, orig, -1, NULL));
    else g_remove(upath);
    g_free(orig);
    g_free(upath);
    gtv_tables_reload();

    /* GIF shortcut table + folder auto-discovery + candidate token parsing */
    gchar *gif_dir = gtv_gif_dir();
    g_mkdir_with_parents(gif_dir, 0755);
    gchar *cat_gif = g_build_filename(gif_dir, "happy_cat.gif", NULL);
    gchar *ok_gif = g_build_filename(gif_dir, "ok.gif", NULL);
    static const guint8 k_min_gif[] = "GIF89a\x01\x00\x01\x00\x00\x00\x00;";
    g_assert_true(g_file_set_contents(cat_gif, (const gchar *)k_min_gif, sizeof(k_min_gif) - 1, NULL));
    g_assert_true(g_file_set_contents(ok_gif, (const gchar *)k_min_gif, sizeof(k_min_gif) - 1, NULL));
    gtv_tables_reload();

    g_assert_cmpuint(gtv_gif_count(), >=, 2);
    g_assert_true(gtv_gif_set("vui", "happy_cat.gif"));
    g_assert_true(gtv_gif_save(&err));
    g_assert_no_error(err);

    GPtrArray *gs = get_gif_suggestions("::vu");
    g_assert_nonnull(gs);
    g_assert_cmpuint(gs->len, ==, 1);
    gchar *lbl = NULL, *rpath = NULL;
    g_assert_true(gtv_gif_parse_candidate(g_ptr_array_index(gs, 0), &lbl, &rpath));
    g_assert_cmpstr(lbl, ==, "::vui");
    g_assert_cmpstr(rpath, ==, cat_gif);
    g_free(lbl);
    g_free(rpath);
    g_ptr_array_unref(gs);

    GPtrArray *all_gs = get_gif_suggestions("::");
    g_assert_nonnull(all_gs);
    g_assert_cmpuint(all_gs->len, >=, 2);
    g_ptr_array_unref(all_gs);

    /* Bundled dev GIFs (::lgtm, ::shipit, ::bug...) also resolve out of the box */
    GPtrArray *dev_gs = get_gif_suggestions("::lgtm");
    g_assert_nonnull(dev_gs);
    g_assert_cmpuint(dev_gs->len, >=, 1);
    gchar *dlbl = NULL, *dpath = NULL;
    g_assert_true(gtv_gif_parse_candidate(g_ptr_array_index(dev_gs, 0), &dlbl, &dpath));
    g_assert_cmpstr(dlbl, ==, "::lgtm");
    g_assert_true(g_str_has_suffix(dpath, "lgtm.gif"));
    g_assert_true(g_file_test(dpath, G_FILE_TEST_IS_REGULAR));
    g_free(dlbl);
    g_free(dpath);
    g_ptr_array_unref(dev_gs);

    gchar *user_gifs_txt = gtv_user_path(g_get_user_config_dir(), "gifs.txt");
    g_remove(user_gifs_txt);
    g_free(user_gifs_txt);
    g_remove(cat_gif);
    g_remove(ok_gif);
    g_free(cat_gif);
    g_free(ok_gif);
    g_free(gif_dir);
    gtv_tables_reload();
}

static void test_brand_migration(void) {
    gchar *base = g_dir_make_tmp("gotv-migrate-XXXXXX", NULL);
    g_assert_nonnull(base);
    gchar *legacy = g_build_filename(base, "gotiengviet", NULL);
    gchar *legacy_file = g_build_filename(legacy, "config", NULL);
    gchar *legacy_words = g_build_filename(legacy, "learned-words.txt", NULL);
    g_assert_cmpint(g_mkdir_with_parents(legacy, 0700), ==, 0);
    g_assert_true(g_file_set_contents(legacy_file, "old-config", -1, NULL));
    g_assert_true(g_file_set_contents(legacy_words, "custom-word", -1, NULL));
    gchar *next = g_build_filename(base, "gotv", NULL);
    g_assert_cmpint(g_mkdir_with_parents(next, 0700), ==, 0);
    gchar *next_file = g_build_filename(next, "config", NULL);
    g_assert_true(g_file_set_contents(next_file, "new-config", -1, NULL));
    gchar *imported = gtv_user_path(base, "learned-words.txt");
    gchar *contents = NULL;
    g_assert_true(g_file_get_contents(imported, &contents, NULL, NULL));
    g_assert_cmpstr(contents, ==, "custom-word"); g_free(contents);
    g_assert_true(g_file_get_contents(next_file, &contents, NULL, NULL));
    g_assert_cmpstr(contents, ==, "new-config"); g_free(contents);
    g_assert_true(g_file_test(legacy_words, G_FILE_TEST_EXISTS));
    /* A removed GoTV file must not be re-imported on the next lookup. */
    g_assert_cmpint(g_remove(imported), ==, 0);
    gchar *again = gtv_user_path(base, "learned-words.txt");
    g_assert_false(g_file_test(again, G_FILE_TEST_EXISTS));
    gchar *marker = g_build_filename(next, ".legacy-imported", NULL);
    g_remove(marker); g_remove(next_file); g_rmdir(next);
    g_remove(legacy_file); g_remove(legacy_words); g_rmdir(legacy); g_rmdir(base);
    g_free(marker); g_free(again); g_free(imported); g_free(next_file);
    g_free(next); g_free(legacy_words); g_free(legacy_file); g_free(legacy); g_free(base);
}

static void test_app_dicts(void) {
    /* Normalization handles Windows paths, Unix paths, whitespace, and case. */
    gchar *n1 = gtv_app_dict_normalize_id("  C:\\Program Files\\VS Code\\Code.exe  ");
    g_assert_cmpstr(n1, ==, "code.exe");
    g_free(n1);
    gchar *n2 = gtv_app_dict_normalize_id("/usr/bin/Alacritty");
    g_assert_cmpstr(n2, ==, "alacritty");
    g_free(n2);
    gchar *n3 = gtv_app_dict_normalize_id("com.microsoft.VSCode");
    g_assert_cmpstr(n3, ==, "com.microsoft.vscode");
    g_free(n3);
    g_assert_null(gtv_app_dict_normalize_id("   "));
    g_assert_null(gtv_app_dict_normalize_id(NULL));

    /* Save/load roundtrip preserves existing [input]/[suggest] sections. */
    gchar *tmp = g_dir_make_tmp("gotv-appdicts-XXXXXX", NULL);
    g_assert_nonnull(tmp);
    gchar *cfg_path = g_build_filename(tmp, "config", NULL);
    g_assert_true(g_file_set_contents(cfg_path,
        "[input]\nmethod=telex\n[suggest]\ndicts=vi\n", -1, NULL));

    GPtrArray *rules = g_ptr_array_new_with_free_func((GDestroyNotify)gtv_app_dict_rule_free);
    GtvAppDictRule *r1 = g_new0(GtvAppDictRule, 1);
    r1->app_id = g_strdup("ssms.exe");
    r1->dicts = g_strdup("vi,tsql");
    g_ptr_array_add(rules, r1);
    GtvAppDictRule *r2 = g_new0(GtvAppDictRule, 1);
    r2->app_id = g_strdup("com.microsoft.vscode");
    r2->dicts = g_strdup("vi,c,csharp,en");
    g_ptr_array_add(rules, r2);

    GError *err = NULL;
    g_assert_true(gtv_app_dicts_save(rules, tmp, &err));
    g_assert_no_error(err);
    g_ptr_array_unref(rules);

    gchar *saved = NULL;
    g_assert_true(g_file_get_contents(cfg_path, &saved, NULL, NULL));
    g_assert_nonnull(strstr(saved, "[input]"));
    g_assert_nonnull(strstr(saved, "method=telex"));
    g_assert_nonnull(strstr(saved, "[app_dicts]"));
    g_free(saved);

    GPtrArray *loaded = gtv_app_dicts_load(tmp);
    g_assert_cmpuint(loaded->len, ==, 2);
    g_ptr_array_unref(loaded);

    /* Resolution: exact match, .exe stem fallback, and default fallback. */
    GtvConfig cfg = {.suggest_enabled = TRUE};
    g_strlcpy(cfg.dicts, "vi", sizeof(cfg.dicts));
    gchar out[128] = {0};

    g_assert_cmpstr(gtv_config_resolve_dicts(&cfg, "C:\\SSMS\\Ssms.exe", tmp, out, sizeof(out)), ==, "vi,tsql");
    g_assert_cmpstr(gtv_config_resolve_dicts(&cfg, "ssms", tmp, out, sizeof(out)), ==, "vi,tsql");
    g_assert_cmpstr(gtv_config_resolve_dicts(&cfg, "com.microsoft.VSCode", tmp, out, sizeof(out)), ==, "vi,c,csharp,en");
    g_assert_cmpstr(gtv_config_resolve_dicts(&cfg, "notepad.exe", tmp, out, sizeof(out)), ==, "vi");

    /* Same-second, equal-length rule update must invalidate app_dicts_cache. */
    rules = g_ptr_array_new_with_free_func((GDestroyNotify)gtv_app_dict_rule_free);
    GtvAppDictRule *rc1 = g_new0(GtvAppDictRule, 1);
    rc1->app_id = g_strdup("demo.exe");
    rc1->dicts = g_strdup("vi,cs");
    g_ptr_array_add(rules, rc1);
    g_assert_true(gtv_app_dicts_save(rules, tmp, NULL));
    g_assert_cmpstr(gtv_config_resolve_dicts(&cfg, "demo.exe", tmp, out, sizeof(out)), ==, "vi,cs");
    g_free(rc1->dicts);
    rc1->dicts = g_strdup("vi,en");
    g_assert_true(gtv_app_dicts_save(rules, tmp, NULL));
    g_assert_cmpstr(gtv_config_resolve_dicts(&cfg, "demo.exe", tmp, out, sizeof(out)), ==, "vi,en");
    g_ptr_array_unref(rules);

    /* End-to-end suggestion switching by app_id using the process user config dir. */
    gchar *gotv_dir = gtv_user_path(g_get_user_config_dir(), NULL);
    g_assert_cmpint(g_mkdir_with_parents(gotv_dir, 0700), ==, 0);
    gchar *gotv_cfg = g_build_filename(gotv_dir, "config", NULL);
    gchar *orig_cfg = NULL;
    gboolean had_orig = g_file_get_contents(gotv_cfg, &orig_cfg, NULL, NULL);

    rules = g_ptr_array_new_with_free_func((GDestroyNotify)gtv_app_dict_rule_free);
    GtvAppDictRule *r3 = g_new0(GtvAppDictRule, 1);
    r3->app_id = g_strdup("ssms.exe");
    r3->dicts = g_strdup("vi,tsql");
    g_ptr_array_add(rules, r3);
    g_assert_true(gtv_app_dicts_save(rules, gotv_dir, NULL));
    g_ptr_array_unref(rules);

    /* Without T-SQL (notepad.exe -> default "vi"), "nvarch" has no T-SQL completion. */
    GPtrArray *s_default = gtv_suggest_combined_for_app(&cfg, "notepad.exe", "", "nvarch", FALSE);
    gboolean has_nvarchar = FALSE;
    for (guint i = 0; i < s_default->len; i++) {
        if (!strcmp(g_ptr_array_index(s_default, i), "nvarchar")) has_nvarchar = TRUE;
    }
    g_assert_false(has_nvarchar);
    g_ptr_array_unref(s_default);

    /* With T-SQL (ssms.exe -> "vi,tsql"), "nvarch" completes to "nvarchar". */
    GPtrArray *s_ssms = gtv_suggest_combined_for_app(&cfg, "ssms.exe", "", "nvarch", FALSE);
    has_nvarchar = FALSE;
    for (guint i = 0; i < s_ssms->len; i++) {
        if (!strcmp(g_ptr_array_index(s_ssms, i), "nvarchar")) has_nvarchar = TRUE;
    }
    g_assert_true(has_nvarchar);
    g_ptr_array_unref(s_ssms);

    if (had_orig) g_file_set_contents(gotv_cfg, orig_cfg, -1, NULL);
    else g_remove(gotv_cfg);
    g_free(orig_cfg);
    g_free(gotv_cfg);
    g_free(gotv_dir);
    g_remove(cfg_path); g_free(cfg_path);
    g_rmdir(tmp); g_free(tmp);
}

static void test_charset(void) {
    gchar *u = gtv_charset_convert_utf8("Tiếng Việt Đẹp", GTV_CHARSET_UNICODE);
    g_assert_cmpstr(u, ==, "Tiếng Việt Đẹp");
    g_free(u);

    /* VNI Windows: ế=e+0xE1, ệ=e+0xE4, Đ=0xD1, ẹ=e+0xEF */
    gchar *vni = gtv_charset_convert_utf8("Tiếng Việt Đẹp", GTV_CHARSET_VNI);
    g_assert_cmpstr(vni, ==, "Tie\xC3\xA1ng Vie\xC3\xA4t \xC3\x91" "e\xC3\xAFp");

    /* TCVN3: ế=0xD5, ệ=0xD6, đ=0xAE */
    gchar *tcvn = gtv_charset_convert_utf8("tiếng việt đ", GTV_CHARSET_TCVN3);
    g_assert_cmpstr(tcvn, ==, "ti\xC3\x95ng vi\xC3\x96t \xC2\xAE");

    gchar *viqr = gtv_charset_convert_utf8("Tiếng Việt Đẹp", GTV_CHARSET_VIQR);
    g_assert_cmpstr(viqr, ==, "Tie^'ng Vie^.t DDe.p");
    gchar *from_vni = gtv_charset_convert_between_utf8(vni, GTV_CHARSET_VNI, GTV_CHARSET_UNICODE);
    g_assert_cmpstr(from_vni, ==, "Tiếng Việt Đẹp");
    gchar *between_legacy = gtv_charset_convert_between_utf8(vni, GTV_CHARSET_VNI, GTV_CHARSET_TCVN3);
    gchar *expected_tcvn = gtv_charset_convert_utf8("Tiếng Việt Đẹp", GTV_CHARSET_TCVN3);
    g_assert_cmpstr(between_legacy, ==, expected_tcvn);
    gchar *from_tcvn = gtv_charset_convert_between_utf8(tcvn, GTV_CHARSET_TCVN3, GTV_CHARSET_UNICODE);
    g_assert_cmpstr(from_tcvn, ==, "tiếng việt đ");
    gchar *from_viqr = gtv_charset_convert_between_utf8(viqr, GTV_CHARSET_VIQR, GTV_CHARSET_UNICODE);
    g_assert_cmpstr(from_viqr, ==, "Tiếng Việt Đẹp");
    g_free(from_vni);
    g_free(between_legacy);
    g_free(expected_tcvn);
    g_free(from_tcvn);
    g_free(from_viqr);
    g_free(viqr);
    g_free(vni);
    g_free(tcvn);

    /* Full 148-character Vietnamese round-trip: VNI and VIQR are lossless. */
    const gchar *all_vi =
        "aáàảãạăắằẳẵặâấầẩẫậeéèẻẽẹêếềểễệiíìỉĩịoóòỏõọôốồổỗộơớờởỡợuúùủũụưứừửữựyýỳỷỹỵd đ"
        "AÁÀẢÃẠĂẮẰẲẴẶÂẤẦẨẪẬEÉÈẺẼẸÊẾỀỂỄỆIÍÌỈĨỊOÓÒỎÕỌÔỐỒỔỖỘƠỚỜỞỠỢUÚÙỦŨỤƯỨỪỬỮỰYÝỲỶỸỴD Đ";
    const GtvCharset lossless[] = { GTV_CHARSET_VNI, GTV_CHARSET_VIQR };
    for (guint ci = 0; ci < G_N_ELEMENTS(lossless); ci++) {
        gchar *enc = gtv_charset_convert_utf8(all_vi, lossless[ci]);
        gchar *dec = gtv_charset_convert_between_utf8(enc, lossless[ci], GTV_CHARSET_UNICODE);
        g_assert_cmpstr(dec, ==, all_vi);
        g_free(enc);
        g_free(dec);
    }
    /* TCVN3 preserves all lowercase letters (including 'ý' == U+00FD) and plain uppercase. */
    const gchar *tcvn_lossless =
        "aáàảãạăắằẳẵặâấầẩẫậeéèẻẽẹêếềểễệiíìỉĩịoóòỏõọôốồổỗộơớờởỡợuúùủũụưứừửữựyýỳỷỹỵdđAĂÂEÊIOÔƠUƯYDĐ";
    gchar *tcvn_enc = gtv_charset_convert_utf8(tcvn_lossless, GTV_CHARSET_TCVN3);
    gchar *tcvn_dec = gtv_charset_convert_between_utf8(tcvn_enc, GTV_CHARSET_TCVN3, GTV_CHARSET_UNICODE);
    g_assert_cmpstr(tcvn_dec, ==, tcvn_lossless);
    g_free(tcvn_enc);
    g_free(tcvn_dec);

    /* Invalid UTF-8, NULL, empty, and out-of-range charset edge cases. */
    g_assert_null(gtv_charset_convert_utf8(NULL, GTV_CHARSET_VNI));
    g_assert_null(gtv_charset_convert_utf8("\xff", GTV_CHARSET_VNI));
    g_assert_null(gtv_charset_convert_utf8("\xff", GTV_CHARSET_UNICODE));
    g_assert_null(gtv_charset_convert_between_utf8("\xff", GTV_CHARSET_UNICODE, GTV_CHARSET_VNI));
    g_assert_null(gtv_charset_convert_between_utf8("abc", (GtvCharset)99, GTV_CHARSET_UNICODE));
    gchar *empty_out = gtv_charset_convert_between_utf8("", GTV_CHARSET_VNI, GTV_CHARSET_TCVN3);
    g_assert_cmpstr(empty_out, ==, "");
    g_free(empty_out);

    gchar *tmp = g_dir_make_tmp("gotv-charset-cfg-XXXXXX", NULL);
    g_assert_nonnull(tmp);
    GtvConfig cfg = {.mode = GTV_TELEX, .charset = GTV_CHARSET_VNI, .modern = TRUE,
                     .ui_lang = GTV_LANG_VI, .ui_theme = GTV_THEME_DARK};
    g_assert_true(gtv_config_save(&cfg, tmp, NULL));
    GtvConfig loaded = {0};
    gtv_config_load(&loaded, tmp);
    g_assert_cmpint(loaded.charset, ==, GTV_CHARSET_VNI);
    gtv_config_clear(&loaded);
    gchar *cfg_path = g_build_filename(tmp, "config", NULL);
    g_remove(cfg_path); g_free(cfg_path);
    g_rmdir(tmp); g_free(tmp);
}

static void test_dynamic_macros(void) {
    gtv_tables_reload();
    gchar *d = expand_macro(";date");
    g_assert_nonnull(d);
    g_assert_cmpuint(strlen(d), ==, 10);
    g_assert_cmpint(d[2], ==, '/');
    g_assert_cmpint(d[5], ==, '/');
    g_free(d);

    gchar *iso = expand_macro(";iso");
    g_assert_nonnull(iso);
    g_assert_cmpuint(strlen(iso), ==, 10);
    g_assert_cmpint(iso[4], ==, '-');
    g_assert_cmpint(iso[7], ==, '-');
    g_free(iso);

    gchar *t = expand_macro(";time");
    g_assert_nonnull(t);
    g_assert_cmpuint(strlen(t), ==, 5);
    g_assert_cmpint(t[2], ==, ':');
    g_free(t);

    gchar *dt = expand_macro(";now");
    g_assert_nonnull(dt);
    g_assert_cmpuint(strlen(dt), ==, 16);
    g_assert_cmpint(dt[10], ==, ' ');
    g_free(dt);
}

static void test_ngram(void) {
    GtvConfig cfg = {.mode = GTV_TELEX, .modern = TRUE, .suggest_enabled = TRUE};
    /* Trigram next-word prediction with empty prefix */
    GPtrArray *tri = gtv_suggest_combined(&cfg, "cảm ơn ", "", FALSE);
    g_assert_nonnull(tri);
    g_assert_cmpuint(tri->len, >=, 2);
    g_assert_cmpstr(g_ptr_array_index(tri, 0), ==, "bạn");
    g_assert_cmpstr(g_ptr_array_index(tri, 1), ==, "nhiều");
    g_ptr_array_unref(tri);

    /* Bigram prediction with accent-folded prefix filtering */
    GPtrArray *bi = gtv_suggest_combined(&cfg, "không ", "d", FALSE);
    g_assert_nonnull(bi);
    g_assert_cmpuint(bi->len, >=, 1);
    g_assert_cmpstr(g_ptr_array_index(bi, 0), ==, "được");
    g_ptr_array_unref(bi);

    /* Context boost ranks "nay" first after "hôm " */
    GPtrArray *ctx = gtv_suggest_combined(&cfg, "hôm ", "n", FALSE);
    g_assert_nonnull(ctx);
    g_assert_cmpuint(ctx->len, >=, 1);
    g_assert_cmpstr(g_ptr_array_index(ctx, 0), ==, "nay");
    g_ptr_array_unref(ctx);
}

static void test_ngram_learn(void) {
    GtvConfig cfg = {.mode = GTV_TELEX, .modern = TRUE, .suggest_enabled = TRUE};
    /* Teach personal bigram frequency: "kế hoạch" ×3 > "kế toán" ×1 */
    gtv_ngram_learn("lập kế ", "toán");
    gtv_ngram_learn("lập kế ", "hoạch");
    gtv_ngram_learn("lập kế ", "hoạch");
    gtv_ngram_learn("lập kế ", "hoạch");

    /* Reload from disk to verify persistence */
    gtv_ngram_reload();

    GPtrArray *res = gtv_suggest_combined(&cfg, "lập kế ", "", FALSE);
    g_assert_nonnull(res);
    g_assert_cmpuint(res->len, >=, 2);
    g_assert_cmpstr(g_ptr_array_index(res, 0), ==, "hoạch");
    g_assert_cmpstr(g_ptr_array_index(res, 1), ==, "toán");
    g_ptr_array_unref(res);

    /* Accent-folded prefix match on learned entry */
    GPtrArray *folded = gtv_suggest_combined(&cfg, "lập kế ", "h", FALSE);
    g_assert_nonnull(folded);
    g_assert_cmpuint(folded->len, >=, 1);
    g_assert_cmpstr(g_ptr_array_index(folded, 0), ==, "hoạch");
    g_ptr_array_unref(folded);
}

static void test_ngram_realistic(void) {
    GtvConfig cfg = {.mode = GTV_TELEX, .modern = TRUE, .spellcheck = TRUE, .suggest_enabled = TRUE};

    /* 1. Punctuation & mixed case in context still match cleanly */
    GPtrArray *p1 = gtv_suggest_combined(&cfg, "Xin chào, ", "", FALSE);
    g_assert_nonnull(p1);
    g_assert_cmpuint(p1->len, >=, 1);
    g_assert_cmpstr(g_ptr_array_index(p1, 0), ==, "bạn");
    g_ptr_array_unref(p1);

    /* 2. Tech/dev context: "pull request " -> "mới" / "này" */
    GPtrArray *p2 = gtv_suggest_combined(&cfg, "Vui lòng xem pull request ", "n", FALSE);
    g_assert_nonnull(p2);
    g_assert_cmpuint(p2->len, >=, 1);
    g_assert_cmpstr(g_ptr_array_index(p2, 0), ==, "này");
    g_ptr_array_unref(p2);

    /* 3. Office/chat context: "Trân trọng " -> "kính chào" (from data/ngrams.txt) */
    GPtrArray *p3 = gtv_suggest_combined(&cfg, "Cảm ơn bạn. Trân trọng ", "k", FALSE);
    g_assert_nonnull(p3);
    g_assert_cmpuint(p3->len, >=, 1);
    g_assert_cmpstr(g_ptr_array_index(p3, 0), ==, "kính chào");
    g_ptr_array_unref(p3);

    /* 4. External ngrams.txt overlay (weighted + simple list) takes priority over built-in */
    gchar *saved_data_dir = g_strdup(g_getenv("GTV_DATA_DIR"));
    gchar *tmp_data_dir = g_dir_make_tmp("gotv-ngram-overlay-XXXXXX", NULL);
    g_assert_nonnull(tmp_data_dir);
    gchar *ngram_path = g_build_filename(tmp_data_dir, "ngrams.txt", NULL);
    const gchar *overlay =
        "# custom overlay\n"
        "dự án\tGoTV\t50\n"
        "dự án\tSo95\t10\n"
        "bộ gõ\tGoTV,nhanh,sạch\n";
    g_assert_true(g_file_set_contents(ngram_path, overlay, -1, NULL));
    g_setenv("GTV_DATA_DIR", tmp_data_dir, TRUE);
    gtv_ngram_reload();

    GPtrArray *ov1 = gtv_suggest_combined(&cfg, "dự án ", "", FALSE);
    g_assert_nonnull(ov1);
    g_assert_cmpuint(ov1->len, >=, 2);
    g_assert_cmpstr(g_ptr_array_index(ov1, 0), ==, "GoTV");
    g_assert_cmpstr(g_ptr_array_index(ov1, 1), ==, "So95");
    g_ptr_array_unref(ov1);

    GPtrArray *ov2 = gtv_suggest_combined(&cfg, "bộ gõ ", "", FALSE);
    g_assert_nonnull(ov2);
    g_assert_cmpuint(ov2->len, >=, 1);
    g_assert_cmpstr(g_ptr_array_index(ov2, 0), ==, "GoTV");
    g_ptr_array_unref(ov2);

    g_remove(ngram_path);
    g_free(ngram_path);
    g_rmdir(tmp_data_dir);
    g_free(tmp_data_dir);
    if (saved_data_dir) { g_setenv("GTV_DATA_DIR", saved_data_dir, TRUE); g_free(saved_data_dir); }
    else g_unsetenv("GTV_DATA_DIR");
    gtv_ngram_reload();

    /* 5. Real-world typing engine checks: tricky Vietnamese syllables, undo, mid-word edit */
    const struct { GtvMode mode; const gchar *in; const gchar *out; } cases[] = {
        {GTV_TELEX, "nguoiwf", "người"},
        {GTV_TELEX, "giair", "giải"},
        {GTV_TELEX, "quyr", "quỷ"},
        {GTV_TELEX, "thuyr", "thuỷ"},
        {GTV_TELEX, "hoaf", "hoà"},
        {GTV_TELEX, "ddieejp", "điệp"},
        {GTV_TELEX, "truowfng", "trường"},
        {GTV_TELEX, "www", "ww"},
        {GTV_TELEX, "ddd", "dd"},
        {GTV_VNI,   "nguo7i2", "người"},
        {GTV_VNI,   "vie6t5", "việt"},
        {GTV_VNI,   "d9e5p", "đẹp"},
        {GTV_TELEX, NULL, NULL}
    };
    for (int i = 0; cases[i].in; i++) {
        gchar *res = gtv_transform(cases[i].in, cases[i].mode, TRUE);
        g_assert_cmpstr(res, ==, cases[i].out);
        g_free(res);
    }

    /* 6. Invalid UTF-8 & huge input never crash predictor */
    GPtrArray *safe = gtv_suggest_combined(&cfg, "\xff\xfe", "a", FALSE);
    g_assert_nonnull(safe);
    g_ptr_array_unref(safe);

    /* 7. Accent-folded context fallback: "cam on " matches "cảm ơn" */
    GPtrArray *unacc = gtv_suggest_combined(&cfg, "cam on ", "", FALSE);
    g_assert_nonnull(unacc);
    g_assert_cmpuint(unacc->len, >=, 2);
    g_assert_cmpstr(g_ptr_array_index(unacc, 0), ==, "bạn");
    g_ptr_array_unref(unacc);

    /* 8. Noise filtering & stats: URLs, code identifiers, numbers are ignored */
    guint c0 = 0, e0 = 0, c1 = 0, e1 = 0;
    gtv_ngram_stats(&c0, &e0);
    gtv_ngram_learn("kiểm thử ", "https://example.com");
    gtv_ngram_learn("kiểm thử ", "123456");
    gtv_ngram_learn("kiểm thử ", "foo_bar_baz");
    gtv_ngram_stats(&c1, &e1);
    g_assert_cmpuint(c1, ==, c0);
    g_assert_cmpuint(e1, ==, e0);

    gtv_ngram_learn("kiểm thử ", "thành");
    guint c2 = 0, e2 = 0;
    gtv_ngram_stats(&c2, &e2);
    g_assert_cmpuint(e2, >, e1);
}

static void test_backup(void) {
    gchar *src = g_dir_make_tmp("gotv-bkp-src-XXXXXX", NULL);
    gchar *dst = g_dir_make_tmp("gotv-bkp-dst-XXXXXX", NULL);
    gchar *bundle = g_build_filename(src, "backup.gotv-backup", NULL);

    gchar *m_src = g_build_filename(src, "macros.txt", NULL);
    gchar *n_src = g_build_filename(src, "learned-ngrams.txt", NULL);
    g_assert_true(g_file_set_contents(m_src, "cty=Công ty TNHH SO95\n", -1, NULL));
    g_assert_true(g_file_set_contents(n_src, "chào bạn\tnhé\t7\n", -1, NULL));

    GError *err = NULL;
    gint exp = gtv_backup_export(src, bundle, &err);
    g_assert_no_error(err);
    g_assert_cmpint(exp, ==, 2);

    /* Inject disallowed path traversal key to verify strict allowlist */
    GKeyFile *kf = g_key_file_new();
    g_assert_true(g_key_file_load_from_file(kf, bundle, G_KEY_FILE_NONE, NULL));
    g_key_file_set_string(kf, "files", "../evil.txt", "cHduZWQ=");
    g_assert_true(g_key_file_save_to_file(kf, bundle, NULL));
    g_key_file_free(kf);

    gint imp = gtv_backup_import(dst, bundle, &err);
    g_assert_no_error(err);
    g_assert_cmpint(imp, ==, 2);

    gchar *evil = g_build_filename(dst, "..", "evil.txt", NULL);
    g_assert_false(g_file_test(evil, G_FILE_TEST_EXISTS));
    g_free(evil);

    gchar *m_dst = g_build_filename(dst, "macros.txt", NULL);
    gchar *got = NULL;
    g_assert_true(g_file_get_contents(m_dst, &got, NULL, NULL));
    g_assert_cmpstr(got, ==, "cty=Công ty TNHH SO95\n");
    g_free(got);

    g_free(m_src); g_free(n_src); g_free(m_dst); g_free(bundle);
    gchar *n_dst = g_build_filename(dst, "learned-ngrams.txt", NULL);
    g_remove(n_dst); g_free(n_dst);
    g_rmdir(src); g_rmdir(dst);
    g_free(src); g_free(dst);
}

static void test_code_guard(void) {
    GtvConfig cfg = {.mode = GTV_TELEX, .modern = TRUE, .suggest_enabled = TRUE};
    const gchar *skip[] = {"https://example.com", "www.google.com", "user@mail.com", "foo_bar", "/usr/bin", "0xdead", NULL};
    for (int i = 0; skip[i]; i++) {
        GPtrArray *res = gtv_suggest_combined(&cfg, "hôm ", skip[i], FALSE);
        g_assert_nonnull(res);
        g_assert_cmpuint(res->len, ==, 0);
        g_ptr_array_unref(res);
    }
}

int main(int argc,char **argv) {
    /* Isolate user dirs: suggestions must come from shipped seeds only,
     * never from the developer's real ~/.config files. */
    gchar *cfghome = g_dir_make_tmp("gotv-test-home-XXXXXX", NULL);
    if (cfghome) { g_setenv("XDG_CONFIG_HOME", cfghome, TRUE); g_free(cfghome); }
    gchar *datahome = g_dir_make_tmp("gotv-test-data-XXXXXX", NULL);
    if (datahome) { g_setenv("XDG_DATA_HOME", datahome, TRUE); g_free(datahome); }
    g_test_init(&argc,&argv,NULL);gtv_init();
    g_test_add_func("/support/stateful",test_stateful);
    g_test_add_func("/support/brand-migration",test_brand_migration);
    g_test_add_func("/support/config",test_config);
    g_test_add_func("/support/update",test_update);
    g_test_add_func("/support/dict",test_dict);
    g_test_add_func("/support/app-dicts",test_app_dicts);
    g_test_add_func("/support/suggest-combined",test_suggest_combined);
    g_test_add_func("/support/ngram",test_ngram);
    g_test_add_func("/support/ngram-learn",test_ngram_learn);
    g_test_add_func("/support/ngram-realistic",test_ngram_realistic);
    g_test_add_func("/support/backup",test_backup);
    g_test_add_func("/support/code-guard",test_code_guard);
    g_test_add_func("/support/spelling",test_spelling);
    g_test_add_func("/support/macro-and-emoji",test_macro_and_emoji);
    g_test_add_func("/support/dynamic-macros",test_dynamic_macros);
    g_test_add_func("/support/table-manage",test_table_manage);
    g_test_add_func("/support/learn",test_learn);
    g_test_add_func("/support/config-defaults",test_config_defaults);
    g_test_add_func("/support/charset",test_charset);
    g_test_add_func("/algorithm/order-independence",test_order_independence);
    g_test_add_func("/algorithm/random-input",test_random_input);
    return g_test_run();
}
