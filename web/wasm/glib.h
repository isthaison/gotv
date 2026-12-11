#ifndef GTV_FONT_WASM_GLIB_H
#define GTV_FONT_WASM_GLIB_H

#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>

typedef char gchar;
typedef unsigned char guchar;
typedef uint8_t guint8;
typedef uint16_t guint16;
typedef uint32_t guint32;
typedef int gint;
typedef unsigned int guint;
typedef unsigned long gulong;
typedef long glong;
typedef int64_t gint64;
typedef uint64_t guint64;
typedef int16_t gint16;
typedef int gboolean;
typedef uint16_t gunichar2;
typedef uint32_t gunichar;
typedef size_t gsize;
typedef ptrdiff_t gssize;
typedef void *gpointer;
typedef const void *gconstpointer;
typedef uint32_t GQuark;

#define TRUE 1
#define FALSE 0
#define G_BEGIN_DECLS
#define G_END_DECLS
#define G_N_ELEMENTS(a) (sizeof(a) / sizeof((a)[0]))
#define G_MAXUINT16 UINT16_MAX
#define G_MAXUINT32 UINT32_MAX
#define G_MAXUINT UINT32_MAX
#define G_MAXINT INT32_MAX
#define G_MAXSIZE SIZE_MAX
#define MIN(a, b) ((a) < (b) ? (a) : (b))
#define MAX(a, b) ((a) > (b) ? (a) : (b))
#define GUINT_TO_POINTER(v) ((gpointer)(uintptr_t)(v))
#define GPOINTER_TO_UINT(v) ((guint)(uintptr_t)(v))
#define g_new(type, n) ((type *)g_malloc(sizeof(type) * (n)))
#define g_new0(type, n) ((type *)g_malloc0(sizeof(type) * (n)))
#define g_array_index(a, type, i) (((type *)(a)->data)[i])
#define g_array_append_val(a, value) g_array_append_vals((a), &(value), 1)
#define g_ptr_array_index(a, i) ((a)->pdata[i])
#define g_once_init_enter(location) (*(location) == 0)
#define g_once_init_leave(location, value) (*(location) = (value))
#define g_ascii_isdigit(c) ((c) >= '0' && (c) <= '9')
#define g_ascii_isalnum(c) (((c) >= '0' && (c) <= '9') || \
                            ((c) >= 'a' && (c) <= 'z') || \
                            ((c) >= 'A' && (c) <= 'Z'))
#define g_ascii_isspace(c) ((c) == ' ' || (c) == '\t' || (c) == '\n' || \
                            (c) == '\r' || (c) == '\f' || (c) == '\v')

typedef struct {
    guint domain;
    gint code;
    gchar *message;
} GError;

typedef struct {
    guint8 *data;
    guint len;
    guint capacity;
} GByteArray;

typedef struct {
    guint8 *data;
    gsize length;
} GBytes;

typedef struct {
    gpointer *pdata;
    guint len;
    guint capacity;
    void (*free_func)(gpointer);
} GPtrArray;

typedef struct {
    guint8 *data;
    guint len;
    guint capacity;
    guint element_size;
} GArray;

typedef struct {
    gchar *str;
    gsize len;
    gsize allocated_len;
} GString;

typedef guint (*GHashFunc)(gconstpointer key);
typedef gboolean (*GEqualFunc)(gconstpointer a, gconstpointer b);
typedef void (*GDestroyNotify)(gpointer data);
typedef gint (*GCompareFunc)(gconstpointer a, gconstpointer b);

typedef struct GHashTable GHashTable;
typedef struct {
    GHashTable *table;
    guint index;
} GHashTableIter;

typedef struct _GDir GDir;
typedef enum {
    G_FILE_ERROR_FAILED = 0
} GFileError;

#define G_FILE_ERROR 1
#define G_FILE_TEST_EXISTS 1
#define G_FILE_TEST_IS_REGULAR 2
#define G_FILE_TEST_IS_DIR 4

void *g_malloc(gsize size);
void *g_malloc0(gsize size);
void g_free(gpointer ptr);
GQuark g_quark_from_static_string(const gchar *string);
void g_set_error(GError **error, GQuark domain, gint code,
                 const gchar *format, ...);
void g_clear_error(GError **error);
void g_propagate_prefixed_error(GError **dest, GError *source,
                                const gchar *format, ...);

GBytes *g_bytes_new(gconstpointer data, gsize size);
GBytes *g_bytes_new_take(gpointer data, gsize size);
GBytes *g_bytes_ref(GBytes *bytes);
void g_bytes_unref(GBytes *bytes);
gconstpointer g_bytes_get_data(GBytes *bytes, gsize *size);

GByteArray *g_byte_array_new(void);
GByteArray *g_byte_array_sized_new(guint reserved_size);
void g_byte_array_append(GByteArray *array, const guint8 *data, guint length);
void g_byte_array_set_size(GByteArray *array, guint length);
void g_byte_array_unref(GByteArray *array);
GBytes *g_byte_array_free_to_bytes(GByteArray *array);

GPtrArray *g_ptr_array_new(void);
GPtrArray *g_ptr_array_new_with_free_func(GDestroyNotify free_func);
void g_ptr_array_add(GPtrArray *array, gpointer value);
void g_ptr_array_insert(GPtrArray *array, guint index, gpointer value);
void g_ptr_array_remove_index(GPtrArray *array, guint index);
void g_ptr_array_sort(GPtrArray *array, GCompareFunc compare);
void g_ptr_array_unref(GPtrArray *array);

GArray *g_array_new(gboolean zero_terminated, gboolean clear_,
                    guint element_size);
GArray *g_array_sized_new(gboolean zero_terminated, gboolean clear_,
                          guint element_size, guint reserved_size);
void g_array_append_vals(GArray *array, gconstpointer data, guint length);
void g_array_set_size(GArray *array, guint length);
void g_array_sort(GArray *array, GCompareFunc compare);
void g_array_unref(GArray *array);

GHashTable *g_hash_table_new(GHashFunc hash, GEqualFunc equal);
GHashTable *g_hash_table_new_full(GHashFunc hash, GEqualFunc equal,
                                  GDestroyNotify key_destroy,
                                  GDestroyNotify value_destroy);
void g_hash_table_insert(GHashTable *table, gpointer key, gpointer value);
gpointer g_hash_table_lookup(GHashTable *table, gconstpointer key);
gboolean g_hash_table_contains(GHashTable *table, gconstpointer key);
gboolean g_hash_table_add(GHashTable *table, gpointer key);
void g_hash_table_unref(GHashTable *table);
guint g_direct_hash(gconstpointer value);
gboolean g_direct_equal(gconstpointer a, gconstpointer b);
guint g_str_hash(gconstpointer value);
gboolean g_str_equal(gconstpointer a, gconstpointer b);
void g_hash_table_iter_init(GHashTableIter *iter, GHashTable *table);
gboolean g_hash_table_iter_next(GHashTableIter *iter, gpointer *key,
                                gpointer *value);

GString *g_string_sized_new(gsize default_size);
GString *g_string_append(GString *string, const gchar *value);
GString *g_string_append_len(GString *string, const gchar *value, gssize length);
GString *g_string_append_c(GString *string, gchar value);
GString *g_string_append_unichar(GString *string, gunichar value);
void g_string_truncate(GString *string, gsize length);
gchar *g_string_free(GString *string, gboolean free_segment);

gchar *g_strdup(const gchar *string);
gchar *g_strdup_printf(const gchar *format, ...);
gint g_strcmp0(const gchar *a, const gchar *b);
gint g_ascii_strcasecmp(const gchar *a, const gchar *b);
gchar *g_ascii_strdown(const gchar *string, gssize length);
gchar g_ascii_toupper(gchar value);
gchar *g_strstrip(gchar *string);
gboolean g_str_has_prefix(const gchar *string, const gchar *prefix);
gboolean g_str_has_suffix(const gchar *string, const gchar *suffix);
gchar *g_strerror(gint error);
gchar *g_build_filename(const gchar *first, ...);
gchar *g_path_get_basename(const gchar *path);
gchar *g_path_get_dirname(const gchar *path);
gchar *g_canonicalize_filename(const gchar *filename, const gchar *relative_to);
gboolean g_file_get_contents(const gchar *path, gchar **contents,
                             gsize *length, GError **error);
gboolean g_file_set_contents(const gchar *path, const gchar *contents,
                             gssize length, GError **error);
gboolean g_file_test(const gchar *path, gint test);
gboolean g_mkdir_with_parents(const gchar *path, gint mode);
gboolean g_unlink(const gchar *path);
GDir *g_dir_open(const gchar *path, guint flags, GError **error);
const gchar *g_dir_read_name(GDir *dir);
void g_dir_close(GDir *dir);

gunichar g_utf8_get_char(const gchar *text);
const gchar *g_utf8_next_char(const gchar *text);
gboolean g_utf8_validate(const gchar *text, gssize max_length,
                         const gchar **end);
guint g_unichar_to_utf8(gunichar value, gchar *out);
gunichar *g_utf8_to_ucs4(const gchar *text, glong length,
                         glong *items_read, glong *items_written,
                         GError **error);
gchar *g_ucs4_to_utf8(const gunichar *text, glong length,
                      glong *items_read, glong *items_written,
                      GError **error);
gunichar2 *g_utf8_to_utf16(const gchar *text, glong length,
                           glong *items_read, glong *items_written,
                           GError **error);
gchar *g_utf16_to_utf8(const gunichar2 *text, glong length,
                       glong *items_read, glong *items_written,
                       GError **error);
gunichar g_unichar_tolower(gunichar value);
gunichar g_unichar_toupper(gunichar value);
gboolean g_unichar_isupper(gunichar value);

#endif
