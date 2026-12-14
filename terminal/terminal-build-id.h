/* Local executable identity; never executes a candidate binary. */
#ifndef TERMINAL_BUILD_ID_H
#define TERMINAL_BUILD_ID_H

#include <glib.h>

gchar *
terminal_build_id_read (const gchar *path);

/* Resolve only VTE in the executable's private $ORIGIN-relative ELF runpath. */
gchar *
terminal_build_id_read_with_vte (const gchar *path,
                                 gchar **vte_path);

/* Read the note from the loaded image, even after its file has been replaced. */
gchar *
terminal_build_id_loaded_vte (void);

gchar *
terminal_build_title_format (const gchar *title,
                             const gchar *label,
                             gboolean stale);

#endif
