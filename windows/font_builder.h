#ifndef GTV_FONT_BUILDER_H
#define GTV_FONT_BUILDER_H

#include <glib.h>

G_BEGIN_DECLS

typedef struct {
    gchar *path;
    gchar *family;
    gchar *style;
} GtvFontVariant;

typedef struct {
    gchar *path;
    gchar *family;
    gchar *style;
    gint charset;
} GtvGeneratedFont;

/* Charset values are GTV_CHARSET_TCVN3 (1), VNI (2), and VIQR (3). */
/* Returned arrays own their elements and must be released with g_ptr_array_unref. */
GPtrArray *gtv_font_builder_discover_family(const gchar *source_path,
                                            GError **error);
/* Generates exactly these files. Paths must be TTF/OTF members of one family. */
GPtrArray *gtv_font_builder_generate_variants(const gchar *const *source_paths,
                                              gsize source_count,
                                              const gchar *output_dir,
                                              gint charset,
                                              GError **error);
GPtrArray *gtv_font_builder_generate_family(const gchar *source_path,
                                            const gchar *output_dir,
                                            gint charset,
                                            GError **error);
GtvGeneratedFont *gtv_font_builder_inspect(const gchar *font_path,
                                           GError **error);
GtvGeneratedFont *gtv_font_builder_rename(const gchar *font_path,
                                          const gchar *new_base_name,
                                          GError **error);
gboolean gtv_font_builder_remove_license_files(const gchar *font_path,
                                               GError **error);

void gtv_font_variant_free(GtvFontVariant *variant);
void gtv_generated_font_free(GtvGeneratedFont *font);

G_END_DECLS

#endif
