#include "glib.h"

#include "string.h"

#define WASM_PAGE_SIZE 65536u

static uintptr_t heap_next;
static uintptr_t heap_limit;

typedef struct {
    gpointer key;
    gpointer value;
    guint hash;
    gboolean occupied;
} HashEntry;

struct GHashTable {
    HashEntry *entries;
    guint len;
    guint capacity;
    GHashFunc hash;
    GEqualFunc equal;
    GDestroyNotify key_destroy;
    GDestroyNotify value_destroy;
};

static uintptr_t
align8(uintptr_t value)
{
    return (value + 7u) & ~(uintptr_t)7u;
}

void *
g_malloc(gsize size)
{
    extern unsigned char __heap_base;
    if (!heap_next)
        heap_next = align8((uintptr_t)&__heap_base);
    if (!size)
        size = 1;
    uintptr_t start = align8(heap_next);
    if (size > UINTPTR_MAX - start)
        return NULL;
    uintptr_t end = align8(start + size);
    size_t pages = __builtin_wasm_memory_size(0);
    uintptr_t current_limit = pages * WASM_PAGE_SIZE;
    if (end > current_limit) {
        size_t extra = (size_t)((end - current_limit + WASM_PAGE_SIZE - 1) /
                                WASM_PAGE_SIZE);
        size_t result = __builtin_wasm_memory_grow(0, extra);
        if (result == (size_t)-1)
            return NULL;
        current_limit = (result + extra) * WASM_PAGE_SIZE;
    }
    heap_next = end;
    heap_limit = current_limit;
    (void)heap_limit;
    return (void *)start;
}

void *
g_malloc0(gsize size)
{
    void *result = g_malloc(size);
    if (result)
        memset(result, 0, size);
    return result;
}

void
g_free(gpointer ptr)
{
    (void)ptr;
}

void *
memcpy(void *destination, const void *source, size_t length)
{
    unsigned char *out = destination;
    const unsigned char *in = source;
    for (size_t i = 0; i < length; ++i)
        out[i] = in[i];
    return destination;
}

void *
memmove(void *destination, const void *source, size_t length)
{
    unsigned char *out = destination;
    const unsigned char *in = source;
    if (out < in) {
        for (size_t i = 0; i < length; ++i)
            out[i] = in[i];
    } else {
        while (length)
            out[length - 1] = in[length - 1], --length;
    }
    return destination;
}

void *
memset(void *destination, int value, size_t length)
{
    unsigned char *out = destination;
    for (size_t i = 0; i < length; ++i)
        out[i] = (unsigned char)value;
    return destination;
}

int
memcmp(const void *a, const void *b, size_t length)
{
    const unsigned char *left = a;
    const unsigned char *right = b;
    for (size_t i = 0; i < length; ++i)
        if (left[i] != right[i])
            return left[i] < right[i] ? -1 : 1;
    return 0;
}

size_t
strlen(const char *string)
{
    size_t length = 0;
    while (string && string[length])
        ++length;
    return length;
}

int
strcmp(const char *a, const char *b)
{
    while (*a && *a == *b)
        ++a, ++b;
    return (unsigned char)*a - (unsigned char)*b;
}

int
strncmp(const char *a, const char *b, size_t length)
{
    for (size_t i = 0; i < length; ++i) {
        if ((unsigned char)a[i] != (unsigned char)b[i])
            return (unsigned char)a[i] - (unsigned char)b[i];
        if (!a[i])
            return 0;
    }
    return 0;
}

char *
strchr(const char *string, int value)
{
    for (; *string; ++string)
        if (*string == value)
            return (char *)string;
    return value == 0 ? (char *)string : NULL;
}

char *
strrchr(const char *string, int value)
{
    const char *found = NULL;
    for (; *string; ++string)
        if (*string == value)
            found = string;
    if (value == 0)
        return (char *)string;
    return (char *)found;
}

static void
append_number(GString *out, uint64_t value, gboolean negative,
              guint base, guint width, gchar pad, gboolean uppercase)
{
    gchar digits[32];
    guint count = 0;
    do {
        guint digit = (guint)(value % base);
        digits[count++] = digit < 10 ? (gchar)('0' + digit) :
            (gchar)((uppercase ? 'A' : 'a') + digit - 10);
        value /= base;
    } while (value && count < G_N_ELEMENTS(digits));
    guint total = count + (negative ? 1u : 0u);
    while (total < width) {
        g_string_append_c(out, pad);
        ++total;
    }
    if (negative)
        g_string_append_c(out, '-');
    while (count)
        g_string_append_c(out, digits[--count]);
}

static gchar *
format_v(const gchar *format, va_list args)
{
    GString *out = g_string_sized_new(64);
    for (const gchar *p = format; *p; ++p) {
        if (*p != '%' || !p[1]) {
            g_string_append_c(out, *p);
            continue;
        }
        ++p;
        if (*p == '%') {
            g_string_append_c(out, '%');
            continue;
        }
        gchar pad = ' ';
        if (*p == '0')
            pad = '0', ++p;
        guint width = 0;
        while (*p >= '0' && *p <= '9')
            width = width * 10 + (guint)(*p++ - '0');
        gboolean long_value = FALSE, size_value = FALSE;
        if (*p == 'l')
            long_value = TRUE, ++p;
        else if (*p == 'z')
            size_value = TRUE, ++p;
        switch (*p) {
        case 's': {
            const gchar *text = va_arg(args, const gchar *);
            g_string_append(out, text ? text : "(null)");
            break;
        }
        case 'u':
        case 'd':
        case 'i':
        case 'x':
        case 'X': {
            int negative = 0;
            uint64_t number;
            if (*p == 'd' || *p == 'i') {
                int64_t signed_number = long_value ? va_arg(args, long) :
                    (int64_t)va_arg(args, int);
                negative = signed_number < 0;
                number = negative ? (uint64_t)(-signed_number) :
                                    (uint64_t)signed_number;
            } else if (size_value) {
                number = va_arg(args, size_t);
            } else if (long_value) {
                number = va_arg(args, unsigned long);
            } else {
                number = va_arg(args, unsigned int);
            }
            guint base = (*p == 'x' || *p == 'X') ? 16 : 10;
            append_number(out, number, negative, base, width, pad, *p == 'X');
            break;
        }
        default:
            g_string_append_c(out, '%');
            g_string_append_c(out, *p);
            break;
        }
    }
    return g_string_free(out, FALSE);
}

gchar *
g_strdup(const gchar *string)
{
    if (!string)
        return NULL;
    gsize length = strlen(string);
    gchar *copy = g_new(gchar, length + 1);
    if (!copy)
        return NULL;
    memcpy(copy, string, length + 1);
    return copy;
}

gchar *
g_strdup_printf(const gchar *format, ...)
{
    va_list args;
    va_start(args, format);
    gchar *result = format_v(format, args);
    va_end(args);
    return result;
}

GQuark
g_quark_from_static_string(const gchar *string)
{
    return g_str_hash(string);
}

void
g_set_error(GError **error, GQuark domain, gint code,
            const gchar *format, ...)
{
    if (!error)
        return;
    va_list args;
    va_start(args, format);
    gchar *message = format_v(format, args);
    va_end(args);
    GError *created = g_new0(GError, 1);
    if (!created)
        return;
    created->domain = domain;
    created->code = code;
    created->message = message;
    *error = created;
}

void
g_clear_error(GError **error)
{
    if (error)
        *error = NULL;
}

void
g_propagate_prefixed_error(GError **dest, GError *source,
                           const gchar *format, ...)
{
    if (!dest || !source)
        return;
    va_list args;
    va_start(args, format);
    gchar *prefix = format_v(format, args);
    va_end(args);
    *dest = g_new0(GError, 1);
    if (*dest) {
        (*dest)->domain = source->domain;
        (*dest)->code = source->code;
        (*dest)->message = g_strdup_printf("%s%s", prefix ? prefix : "",
                                            source->message ? source->message : "");
    }
}

GBytes *
g_bytes_new(gconstpointer data, gsize size)
{
    GBytes *bytes = g_new(GBytes, 1);
    guint8 *copy = g_new(guint8, size ? size : 1);
    if (!bytes || !copy)
        return NULL;
    if (size)
        memcpy(copy, data, size);
    bytes->data = copy;
    bytes->length = size;
    return bytes;
}

GBytes *
g_bytes_new_take(gpointer data, gsize size)
{
    GBytes *bytes = g_new(GBytes, 1);
    if (!bytes)
        return NULL;
    bytes->data = data;
    bytes->length = size;
    return bytes;
}

GBytes *
g_bytes_ref(GBytes *bytes)
{
    return bytes;
}

void
g_bytes_unref(GBytes *bytes)
{
    (void)bytes;
}

gconstpointer
g_bytes_get_data(GBytes *bytes, gsize *size)
{
    if (size)
        *size = bytes ? bytes->length : 0;
    return bytes ? bytes->data : NULL;
}

static gboolean
reserve_bytes(guint8 **data, guint *capacity, guint needed)
{
    if (needed <= *capacity)
        return TRUE;
    guint next = *capacity ? *capacity : 16;
    while (next < needed) {
        if (next > UINT32_MAX / 2) {
            next = needed;
            break;
        }
        next *= 2;
    }
    guint8 *new_data = g_new(guint8, next);
    if (!new_data)
        return FALSE;
    if (*data && *capacity)
        memcpy(new_data, *data, *capacity);
    *data = new_data;
    *capacity = next;
    return TRUE;
}

GByteArray *
g_byte_array_new(void)
{
    return g_byte_array_sized_new(16);
}

GByteArray *
g_byte_array_sized_new(guint reserved_size)
{
    GByteArray *array = g_new0(GByteArray, 1);
    if (!array)
        return NULL;
    array->capacity = reserved_size;
    if (reserved_size)
        array->data = g_new(guint8, reserved_size);
    return array;
}

void
g_byte_array_append(GByteArray *array, const guint8 *data, guint length)
{
    if (!array || length > UINT32_MAX - array->len ||
        !reserve_bytes(&array->data, &array->capacity, array->len + length))
        return;
    if (length)
        memcpy(array->data + array->len, data, length);
    array->len += length;
}

void
g_byte_array_set_size(GByteArray *array, guint length)
{
    if (!array || !reserve_bytes(&array->data, &array->capacity, length))
        return;
    if (length > array->len)
        memset(array->data + array->len, 0, length - array->len);
    array->len = length;
}

void
g_byte_array_unref(GByteArray *array)
{
    (void)array;
}

GBytes *
g_byte_array_free_to_bytes(GByteArray *array)
{
    if (!array)
        return NULL;
    return g_bytes_new_take(array->data, array->len);
}

static void
sort_generic(guint8 *data, guint count, guint size, GCompareFunc compare,
             gboolean pointer_elements)
{
    if (!data || count < 2 || !size || !compare)
        return;
    guint8 *temporary = g_new(guint8, size);
    if (!temporary)
        return;
    for (guint gap = count / 2; gap; gap /= 2) {
        for (guint i = gap; i < count; ++i) {
            guint j = i;
            while (j >= gap) {
                guint8 *current = data + j * size;
                guint8 *previous = data + (j - gap) * size;
                gint order = pointer_elements
                    ? compare((gconstpointer)current, (gconstpointer)previous)
                    : compare((gconstpointer)previous, (gconstpointer)current);
                if (pointer_elements ? order >= 0 : order <= 0)
                    break;
                memcpy(temporary, current, size);
                memcpy(current, previous, size);
                memcpy(previous, temporary, size);
                j -= gap;
            }
        }
    }
}

static gboolean
reserve_ptrs(GPtrArray *array, guint needed)
{
    if (needed <= array->capacity)
        return TRUE;
    guint capacity = array->capacity ? array->capacity * 2 : 8;
    while (capacity < needed)
        capacity *= 2;
    gpointer *data = g_new(gpointer, capacity);
    if (!data)
        return FALSE;
    if (array->len)
        memcpy(data, array->pdata, array->len * sizeof(gpointer));
    array->pdata = data;
    array->capacity = capacity;
    return TRUE;
}

GPtrArray *
g_ptr_array_new(void)
{
    return g_ptr_array_new_with_free_func(NULL);
}

GPtrArray *
g_ptr_array_new_with_free_func(GDestroyNotify free_func)
{
    GPtrArray *array = g_new0(GPtrArray, 1);
    if (array)
        array->free_func = free_func;
    return array;
}

void
g_ptr_array_add(GPtrArray *array, gpointer value)
{
    if (array && reserve_ptrs(array, array->len + 1))
        array->pdata[array->len++] = value;
}

void
g_ptr_array_insert(GPtrArray *array, guint index, gpointer value)
{
    if (!array || index > array->len ||
        !reserve_ptrs(array, array->len + 1))
        return;
    memmove(array->pdata + index + 1, array->pdata + index,
            (array->len - index) * sizeof(gpointer));
    array->pdata[index] = value;
    ++array->len;
}

void
g_ptr_array_remove_index(GPtrArray *array, guint index)
{
    if (!array || index >= array->len)
        return;
    if (array->free_func)
        array->free_func(array->pdata[index]);
    memmove(array->pdata + index, array->pdata + index + 1,
            (array->len - index - 1) * sizeof(gpointer));
    --array->len;
}

void
g_ptr_array_sort(GPtrArray *array, GCompareFunc compare)
{
    if (array)
        sort_generic((guint8 *)array->pdata, array->len, sizeof(gpointer),
                     compare, TRUE);
}

void
g_ptr_array_unref(GPtrArray *array)
{
    if (!array)
        return;
    if (array->free_func)
        for (guint i = 0; i < array->len; ++i)
            array->free_func(array->pdata[i]);
}

static gboolean
reserve_array(GArray *array, guint needed)
{
    if (needed <= array->capacity)
        return TRUE;
    guint capacity = array->capacity ? array->capacity * 2 : 16;
    while (capacity < needed)
        capacity *= 2;
    guint8 *data = g_new(guint8, (gsize)capacity * array->element_size);
    if (!data)
        return FALSE;
    if (array->len)
        memcpy(data, array->data, (gsize)array->len * array->element_size);
    array->data = data;
    array->capacity = capacity;
    return TRUE;
}

GArray *
g_array_new(gboolean zero_terminated, gboolean clear_, guint element_size)
{
    return g_array_sized_new(zero_terminated, clear_, element_size, 16);
}

GArray *
g_array_sized_new(gboolean zero_terminated, gboolean clear_,
                  guint element_size, guint reserved_size)
{
    (void)zero_terminated;
    (void)clear_;
    GArray *array = g_new0(GArray, 1);
    if (!array)
        return NULL;
    array->element_size = element_size;
    array->capacity = reserved_size;
    if (reserved_size && element_size)
        array->data = g_new(guint8, (gsize)reserved_size * element_size);
    return array;
}

void
g_array_append_vals(GArray *array, gconstpointer data, guint length)
{
    if (!array || length > UINT32_MAX - array->len ||
        !reserve_array(array, array->len + length))
        return;
    if (length)
        memcpy(array->data + (gsize)array->len * array->element_size, data,
               (gsize)length * array->element_size);
    array->len += length;
}

void
g_array_set_size(GArray *array, guint length)
{
    if (!array || !reserve_array(array, length))
        return;
    if (length > array->len)
        memset(array->data + (gsize)array->len * array->element_size, 0,
               (gsize)(length - array->len) * array->element_size);
    array->len = length;
}

void
g_array_sort(GArray *array, GCompareFunc compare)
{
    if (array)
        sort_generic(array->data, array->len, array->element_size, compare, FALSE);
}

void
g_array_unref(GArray *array)
{
    (void)array;
}

static gboolean
reserve_hash(GHashTable *table, guint needed)
{
    if (needed <= table->capacity)
        return TRUE;
    guint capacity = table->capacity ? table->capacity * 2 : 32;
    while (capacity < needed)
        capacity *= 2;
    HashEntry *entries = g_new0(HashEntry, capacity);
    if (!entries)
        return FALSE;
    if (table->len)
        memcpy(entries, table->entries, table->len * sizeof(HashEntry));
    table->entries = entries;
    table->capacity = capacity;
    return TRUE;
}

GHashTable *
g_hash_table_new_full(GHashFunc hash, GEqualFunc equal,
                      GDestroyNotify key_destroy, GDestroyNotify value_destroy)
{
    GHashTable *table = g_new0(GHashTable, 1);
    if (!table)
        return NULL;
    table->hash = hash;
    table->equal = equal;
    table->key_destroy = key_destroy;
    table->value_destroy = value_destroy;
    return table;
}

GHashTable *
g_hash_table_new(GHashFunc hash, GEqualFunc equal)
{
    return g_hash_table_new_full(hash, equal, NULL, NULL);
}

static gint
hash_find(GHashTable *table, gconstpointer key, guint hash)
{
    for (guint i = 0; i < table->len; ++i)
        if (table->entries[i].occupied && table->entries[i].hash == hash &&
            table->equal(table->entries[i].key, key))
            return (gint)i;
    return -1;
}

void
g_hash_table_insert(GHashTable *table, gpointer key, gpointer value)
{
    if (!table)
        return;
    guint hash = table->hash(key);
    gint found = hash_find(table, key, hash);
    if (found >= 0) {
        HashEntry *entry = &table->entries[found];
        if (table->key_destroy && entry->key != key)
            table->key_destroy(entry->key);
        if (table->value_destroy && entry->value != value)
            table->value_destroy(entry->value);
        entry->key = key;
        entry->value = value;
        return;
    }
    if (!reserve_hash(table, table->len + 1))
        return;
    table->entries[table->len++] = (HashEntry){key, value, hash, TRUE};
}

gpointer
g_hash_table_lookup(GHashTable *table, gconstpointer key)
{
    if (!table)
        return NULL;
    gint index = hash_find(table, key, table->hash(key));
    return index >= 0 ? table->entries[index].value : NULL;
}

gboolean
g_hash_table_contains(GHashTable *table, gconstpointer key)
{
    return table && hash_find(table, key, table->hash(key)) >= 0;
}

gboolean
g_hash_table_add(GHashTable *table, gpointer key)
{
    if (!g_hash_table_contains(table, key))
        g_hash_table_insert(table, key, key);
    return TRUE;
}

void
g_hash_table_unref(GHashTable *table)
{
    if (!table)
        return;
    if (table->key_destroy || table->value_destroy) {
        for (guint i = 0; i < table->len; ++i) {
            if (!table->entries[i].occupied)
                continue;
            if (table->key_destroy)
                table->key_destroy(table->entries[i].key);
            if (table->value_destroy)
                table->value_destroy(table->entries[i].value);
        }
    }
}

guint
g_direct_hash(gconstpointer value)
{
    return (guint)(uintptr_t)value;
}

gboolean
g_direct_equal(gconstpointer a, gconstpointer b)
{
    return a == b;
}

guint
g_str_hash(gconstpointer value)
{
    const gchar *text = value;
    guint hash = 5381;
    while (text && *text)
        hash = ((hash << 5) + hash) ^ (guchar)*text++;
    return hash;
}

gboolean
g_str_equal(gconstpointer a, gconstpointer b)
{
    return a && b && strcmp(a, b) == 0;
}

void
g_hash_table_iter_init(GHashTableIter *iter, GHashTable *table)
{
    iter->table = table;
    iter->index = 0;
}

gboolean
g_hash_table_iter_next(GHashTableIter *iter, gpointer *key, gpointer *value)
{
    if (!iter || !iter->table)
        return FALSE;
    while (iter->index < iter->table->len) {
        HashEntry *entry = &iter->table->entries[iter->index++];
        if (!entry->occupied)
            continue;
        if (key)
            *key = entry->key;
        if (value)
            *value = entry->value;
        return TRUE;
    }
    return FALSE;
}

static gboolean
string_reserve(GString *string, gsize needed)
{
    if (needed <= string->allocated_len)
        return TRUE;
    gsize capacity = string->allocated_len ? string->allocated_len * 2 : 32;
    while (capacity < needed)
        capacity *= 2;
    gchar *data = g_new(gchar, capacity);
    if (!data)
        return FALSE;
    if (string->len)
        memcpy(data, string->str, string->len);
    string->str = data;
    string->allocated_len = capacity;
    return TRUE;
}

GString *
g_string_sized_new(gsize default_size)
{
    GString *string = g_new0(GString, 1);
    if (!string)
        return NULL;
    string->allocated_len = default_size + 1;
    string->str = g_new(gchar, string->allocated_len);
    if (string->str)
        string->str[0] = 0;
    return string;
}

GString *
g_string_append_len(GString *string, const gchar *value, gssize length)
{
    if (!string || !value)
        return string;
    gsize count = length < 0 ? strlen(value) : (gsize)length;
    if (!string_reserve(string, string->len + count + 1))
        return string;
    memcpy(string->str + string->len, value, count);
    string->len += count;
    string->str[string->len] = 0;
    return string;
}

GString *
g_string_append(GString *string, const gchar *value)
{
    return g_string_append_len(string, value, -1);
}

GString *
g_string_append_c(GString *string, gchar value)
{
    return g_string_append_len(string, &value, 1);
}

guint
g_unichar_to_utf8(gunichar value, gchar *out)
{
    if (value < 0x80) {
        out[0] = (gchar)value;
        return 1;
    }
    if (value < 0x800) {
        out[0] = (gchar)(0xC0 | (value >> 6));
        out[1] = (gchar)(0x80 | (value & 0x3F));
        return 2;
    }
    if (value < 0x10000) {
        out[0] = (gchar)(0xE0 | (value >> 12));
        out[1] = (gchar)(0x80 | ((value >> 6) & 0x3F));
        out[2] = (gchar)(0x80 | (value & 0x3F));
        return 3;
    }
    out[0] = (gchar)(0xF0 | (value >> 18));
    out[1] = (gchar)(0x80 | ((value >> 12) & 0x3F));
    out[2] = (gchar)(0x80 | ((value >> 6) & 0x3F));
    out[3] = (gchar)(0x80 | (value & 0x3F));
    return 4;
}

GString *
g_string_append_unichar(GString *string, gunichar value)
{
    gchar encoded[4];
    guint length = g_unichar_to_utf8(value, encoded);
    return g_string_append_len(string, encoded, length);
}

void
g_string_truncate(GString *string, gsize length)
{
    if (string && length < string->len) {
        string->len = length;
        string->str[length] = 0;
    }
}

gchar *
g_string_free(GString *string, gboolean free_segment)
{
    if (!string)
        return NULL;
    if (free_segment)
        return NULL;
    return string->str;
}

gint
g_strcmp0(const gchar *a, const gchar *b)
{
    if (!a || !b)
        return a == b ? 0 : (a ? 1 : -1);
    return strcmp(a, b);
}

static gchar
ascii_lower(gchar value)
{
    return value >= 'A' && value <= 'Z' ? (gchar)(value + ('a' - 'A')) : value;
}

gint
g_ascii_strcasecmp(const gchar *a, const gchar *b)
{
    while (*a && ascii_lower(*a) == ascii_lower(*b))
        ++a, ++b;
    return (guchar)ascii_lower(*a) - (guchar)ascii_lower(*b);
}

gchar
g_ascii_toupper(gchar value)
{
    return value >= 'a' && value <= 'z' ? (gchar)(value - ('a' - 'A')) : value;
}

gchar *
g_ascii_strdown(const gchar *string, gssize length)
{
    if (!string)
        return NULL;
    gsize count = length < 0 ? strlen(string) : (gsize)length;
    gchar *result = g_new(gchar, count + 1);
    for (gsize i = 0; i < count; ++i)
        result[i] = ascii_lower(string[i]);
    result[count] = 0;
    return result;
}

gchar *
g_strstrip(gchar *string)
{
    if (!string)
        return NULL;
    gchar *start = string;
    while (*start && g_ascii_isspace((guchar)*start))
        ++start;
    gsize length = strlen(start);
    while (length && g_ascii_isspace((guchar)start[length - 1]))
        --length;
    memmove(string, start, length);
    string[length] = 0;
    return string;
}

gboolean
g_str_has_prefix(const gchar *string, const gchar *prefix)
{
    gsize n = strlen(prefix);
    return string && prefix && strncmp(string, prefix, n) == 0;
}

gboolean
g_str_has_suffix(const gchar *string, const gchar *suffix)
{
    gsize n = strlen(string), m = strlen(suffix);
    return string && suffix && n >= m && strcmp(string + n - m, suffix) == 0;
}

gchar *
g_strerror(gint error)
{
    (void)error;
    return "I/O error";
}

gboolean
g_file_get_contents(const gchar *path, gchar **contents, gsize *length,
                    GError **error)
{
    (void)path;
    (void)contents;
    (void)length;
    (void)error;
    return FALSE;
}

gboolean
g_file_set_contents(const gchar *path, const gchar *contents, gssize length,
                    GError **error)
{
    (void)path;
    (void)contents;
    (void)length;
    (void)error;
    return FALSE;
}

gboolean
g_file_test(const gchar *path, gint test)
{
    (void)path;
    (void)test;
    return FALSE;
}

gboolean
g_mkdir_with_parents(const gchar *path, gint mode)
{
    (void)path;
    (void)mode;
    return FALSE;
}

gboolean
g_unlink(const gchar *path)
{
    (void)path;
    return FALSE;
}

GDir *
g_dir_open(const gchar *path, guint flags, GError **error)
{
    (void)path;
    (void)flags;
    (void)error;
    return NULL;
}

const gchar *
g_dir_read_name(GDir *dir)
{
    (void)dir;
    return NULL;
}

void
g_dir_close(GDir *dir)
{
    (void)dir;
}

gchar *
g_build_filename(const gchar *first, ...)
{
    (void)first;
    return NULL;
}

gchar *
g_path_get_basename(const gchar *path)
{
    return g_strdup(path);
}

gchar *
g_path_get_dirname(const gchar *path)
{
    return g_strdup(path);
}

gchar *
g_canonicalize_filename(const gchar *filename, const gchar *relative_to)
{
    (void)relative_to;
    return g_strdup(filename);
}

gboolean
g_utf8_validate(const gchar *text, gssize max_length, const gchar **end)
{
    if (!text)
        return FALSE;
    const guint8 *p = (const guint8 *)text;
    gsize remaining = max_length < 0 ? strlen(text) : (gsize)max_length;
    const guint8 *begin = p;
    while (remaining && *p) {
        guint length;
        gunichar value;
        if (p[0] < 0x80) {
            length = 1;
            value = p[0];
        } else if (p[0] >= 0xC2 && p[0] <= 0xDF) {
            length = 2;
            value = p[0] & 0x1F;
        } else if (p[0] >= 0xE0 && p[0] <= 0xEF) {
            length = 3;
            value = p[0] & 0x0F;
        } else if (p[0] >= 0xF0 && p[0] <= 0xF4) {
            length = 4;
            value = p[0] & 0x07;
        } else {
            if (end)
                *end = (const gchar *)p;
            return FALSE;
        }
        if (length > remaining) {
            if (end)
                *end = (const gchar *)p;
            return FALSE;
        }
        for (guint i = 1; i < length; ++i) {
            if ((p[i] & 0xC0) != 0x80) {
                if (end)
                    *end = (const gchar *)p;
                return FALSE;
            }
            value = (value << 6) | (p[i] & 0x3F);
        }
        if ((length == 3 && value < 0x800) ||
            (length == 4 && value < 0x10000) ||
            value > 0x10FFFF || (value >= 0xD800 && value <= 0xDFFF)) {
            if (end)
                *end = (const gchar *)p;
            return FALSE;
        }
        p += length;
        remaining -= length;
    }
    if (end)
        *end = (const gchar *)p;
    return max_length >= 0 || p >= begin;
}

gunichar
g_utf8_get_char(const gchar *text)
{
    const guint8 *p = (const guint8 *)text;
    if (p[0] < 0x80)
        return p[0];
    if ((p[0] & 0xE0) == 0xC0)
        return ((gunichar)(p[0] & 0x1F) << 6) | (p[1] & 0x3F);
    if ((p[0] & 0xF0) == 0xE0)
        return ((gunichar)(p[0] & 0x0F) << 12) |
               ((gunichar)(p[1] & 0x3F) << 6) | (p[2] & 0x3F);
    return ((gunichar)(p[0] & 7) << 18) |
           ((gunichar)(p[1] & 0x3F) << 12) |
           ((gunichar)(p[2] & 0x3F) << 6) | (p[3] & 0x3F);
}

const gchar *
g_utf8_next_char(const gchar *text)
{
    const guint8 *p = (const guint8 *)text;
    guint length = p[0] < 0x80 ? 1 : (p[0] & 0xE0) == 0xC0 ? 2 :
                   (p[0] & 0xF0) == 0xE0 ? 3 :
                   (p[0] & 0xF8) == 0xF0 ? 4 : 1;
    return text + length;
}

static guint
decode_utf8(const gchar *text, gunichar *out, glong max_bytes,
            glong *bytes_read)
{
    glong used = 0;
    guint count = 0;
    while (text[used] && (max_bytes < 0 || used < max_bytes)) {
        out[count++] = g_utf8_get_char(text + used);
        const gchar *next = g_utf8_next_char(text + used);
        used = next - text;
    }
    if (bytes_read)
        *bytes_read = used;
    return count;
}

gunichar *
g_utf8_to_ucs4(const gchar *text, glong length, glong *items_read,
               glong *items_written, GError **error)
{
    (void)error;
    if (!text)
        return NULL;
    guint count = 0;
    for (const gchar *p = text; *p && (length < 0 || p - text < length);
         p = g_utf8_next_char(p))
        ++count;
    gunichar *out = g_new(gunichar, count + 1);
    if (!out)
        return NULL;
    glong used = 0;
    for (guint i = 0; i < count; ++i) {
        out[i] = g_utf8_get_char(text + used);
        used = g_utf8_next_char(text + used) - text;
    }
    out[count] = 0;
    if (items_read)
        *items_read = used;
    if (items_written)
        *items_written = count;
    return out;
}

gchar *
g_ucs4_to_utf8(const gunichar *text, glong length, glong *items_read,
               glong *items_written, GError **error)
{
    (void)error;
    if (!text)
        return NULL;
    if (length < 0) {
        length = 0;
        while (text[length])
            ++length;
    }
    gchar *out = g_new(gchar, (gsize)length * 4 + 1);
    if (!out)
        return NULL;
    guint offset = 0;
    for (glong i = 0; i < length; ++i)
        offset += g_unichar_to_utf8(text[i], out + offset);
    out[offset] = 0;
    if (items_read)
        *items_read = length;
    if (items_written)
        *items_written = offset;
    return out;
}

gunichar2 *
g_utf8_to_utf16(const gchar *text, glong length, glong *items_read,
                glong *items_written, GError **error)
{
    (void)error;
    if (!text)
        return NULL;
    guint capacity = 0;
    for (const gchar *p = text; *p && (length < 0 || p - text < length);
         p = g_utf8_next_char(p))
        capacity += g_utf8_get_char(p) > 0xFFFF ? 2 : 1;
    gunichar2 *out = g_new(gunichar2, capacity + 1);
    if (!out)
        return NULL;
    guint written = 0;
    glong bytes = 0;
    while (text[bytes] && (length < 0 || bytes < length)) {
        gunichar value = g_utf8_get_char(text + bytes);
        bytes = g_utf8_next_char(text + bytes) - text;
        if (value <= 0xFFFF) {
            out[written++] = (gunichar2)value;
        } else {
            value -= 0x10000;
            out[written++] = (gunichar2)(0xD800 | (value >> 10));
            out[written++] = (gunichar2)(0xDC00 | (value & 0x3FF));
        }
    }
    out[written] = 0;
    if (items_read)
        *items_read = bytes;
    if (items_written)
        *items_written = written;
    return out;
}

gchar *
g_utf16_to_utf8(const gunichar2 *text, glong length, glong *items_read,
                glong *items_written, GError **error)
{
    (void)error;
    if (!text)
        return NULL;
    if (length < 0) {
        length = 0;
        while (text[length])
            ++length;
    }
    gchar *out = g_new(gchar, (gsize)length * 4 + 1);
    if (!out)
        return NULL;
    guint written = 0;
    glong consumed = 0;
    while (consumed < length) {
        gunichar value = text[consumed++];
        if (value >= 0xD800 && value <= 0xDBFF && consumed < length &&
            text[consumed] >= 0xDC00 && text[consumed] <= 0xDFFF) {
            value = 0x10000 + ((value - 0xD800) << 10) +
                    (text[consumed++] - 0xDC00);
        }
        written += g_unichar_to_utf8(value, out + written);
    }
    out[written] = 0;
    if (items_read)
        *items_read = consumed;
    if (items_written)
        *items_written = written;
    return out;
}

gunichar
g_unichar_tolower(gunichar value)
{
    if (value >= 'A' && value <= 'Z')
        return value + ('a' - 'A');
    if (value == 0x0110)
        return 0x0111;
    if ((value >= 0x00C0 && value <= 0x00D6) ||
        (value >= 0x00D8 && value <= 0x00DE) ||
        (value >= 0x0100 && value <= 0x017E && !(value & 1)) ||
        (value >= 0x1EA0 && value <= 0x1EF8 && !(value & 1)))
        return value + 1;
    return value;
}

gunichar
g_unichar_toupper(gunichar value)
{
    if (value >= 'a' && value <= 'z')
        return value - ('a' - 'A');
    if (value == 0x0111)
        return 0x0110;
    if ((value >= 0x00E0 && value <= 0x00F6) ||
        (value >= 0x00F8 && value <= 0x00FE) ||
        (value >= 0x0101 && value <= 0x017F && (value & 1)) ||
        (value >= 0x1EA1 && value <= 0x1EF9 && (value & 1)))
        return value - 1;
    return value;
}

gboolean
g_unichar_isupper(gunichar value)
{
    if ((value >= 'A' && value <= 'Z') ||
        (value >= 0x00C0 && value <= 0x00D6) ||
        (value >= 0x00D8 && value <= 0x00DE) ||
        value == 0x0110 ||
        (value >= 0x0100 && value <= 0x017E && !(value & 1)) ||
        (value >= 0x1EA0 && value <= 0x1EF8 && !(value & 1)))
        return TRUE;
    return FALSE;
}
