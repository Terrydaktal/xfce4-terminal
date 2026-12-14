#ifdef __linux__
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <link.h>
#endif
#include <errno.h>
#include <fcntl.h>
#include <glib/gstdio.h>
#include <string.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>

#include "terminal-build-id.h"

static guint64
read_integer (const guint8 *bytes,
              guint size,
              gboolean little_endian)
{
  guint64 value = 0;

  for (guint i = 0; i < size; i++)
    value = (value << 8) | bytes[little_endian ? size - i - 1 : i];
  return value;
}

static gboolean
read_at (gint fd,
         guint8 *bytes,
         gsize size,
         guint64 offset)
{
  while (size > 0)
    {
      ssize_t count = pread (fd, bytes, size, (off_t) offset);
      if (count < 0 && errno == EINTR)
        continue;
      if (count <= 0)
        return FALSE;
      bytes += count;
      size -= count;
      offset += count;
    }
  return TRUE;
}

static gchar *
note_id (const guint8 *bytes,
         guint64 size,
         gboolean little_endian)
{
  gchar *id = NULL;

  for (guint64 pos = 0; pos + 12 <= size;)
    {
      guint64 namesz = read_integer (bytes + pos, 4, little_endian);
      guint64 descsz = read_integer (bytes + pos + 4, 4, little_endian);
      guint64 type = read_integer (bytes + pos + 8, 4, little_endian);
      guint64 name_space = (namesz + 3) & ~G_GUINT64_CONSTANT (3);
      guint64 desc_space = (descsz + 3) & ~G_GUINT64_CONSTANT (3);

      pos += 12;
      if (name_space > size - pos || desc_space > size - pos - name_space)
        break;
      if (type == 3 && namesz == 4 && memcmp (bytes + pos, "GNU\0", 4) == 0
          && descsz > 0 && descsz <= 256)
        {
          id = g_malloc (descsz * 2 + 1);
          for (guint64 i = 0; i < descsz; i++)
            g_snprintf (id + i * 2, 3, "%02x", bytes[pos + name_space + i]);
          break;
        }
      pos += name_space + desc_space;
    }
  return id;
}

static gchar *
read_notes (gint fd, guint64 offset, guint64 size, gboolean little_endian)
{
  if (size < 12 || size > 65536)
    return NULL;
  g_autofree guint8 *bytes = g_malloc (size);
  return read_at (fd, bytes, size, offset) ? note_id (bytes, size, little_endian) : NULL;
}

#define VTE_SONAME "libvte-2.91.so.0"

typedef struct { guint64 address, offset, size; } LoadSegment;

static gboolean
private_library_dir (const gchar *directory)
{
  g_autofree gchar *name = g_path_get_basename (directory);
  if (g_str_equal (name, "xfce4-terminal"))
    return TRUE;
  if (!g_str_equal (name, "src"))
    return FALSE;
  g_autofree gchar *parent = g_path_get_dirname (directory);
  g_autofree gchar *project = g_path_get_basename (parent);
  g_autofree gchar *grandparent = g_path_get_dirname (parent);
  g_autofree gchar *container = g_path_get_basename (grandparent);
  return g_str_equal (container, "subprojects")
    && (g_str_has_prefix (project, "vte-") || g_str_has_prefix (project, "silkvte-"));
}

static gchar *
private_vte_path (gint fd, const gchar *path, LoadSegment dynamic, const LoadSegment *loads,
                  guint count, guint width, gboolean little_endian)
{
  guint64 address = 0, size = 0, rpath = G_MAXUINT64, runpath = G_MAXUINT64;
  g_autoptr (GArray) needed = g_array_new (FALSE, FALSE, sizeof (guint64));
  if (dynamic.size == 0 || dynamic.size > 65536)
    return NULL;
  g_autofree guint8 *entries = g_malloc (dynamic.size);
  if (!read_at (fd, entries, dynamic.size, dynamic.offset))
    return NULL;
  for (guint64 pos = 0; pos + 2 * width <= dynamic.size; pos += 2 * width)
    {
      guint64 tag = read_integer (entries + pos, width, little_endian);
      guint64 value = read_integer (entries + pos + width, width, little_endian);
      if (tag == 0)
        break;
      switch (tag)
        {
        case 1: g_array_append_val (needed, value); break;
        case 5: address = value; break;
        case 10: size = value; break;
        case 15: rpath = value; break;
        case 29: runpath = value; break;
        default: break;
        }
    }
  guint64 index = runpath != G_MAXUINT64 ? runpath : rpath;
  if (size == 0 || size > 1024 * 1024 || index >= size)
    return NULL;
  g_autofree gchar *strings = g_malloc (size + 1);
  gboolean found = FALSE;
  for (guint i = 0; i < count; i++)
    {
      LoadSegment entry = loads[i];
      if (address >= entry.address && address - entry.address <= entry.size
          && size <= entry.size - (address - entry.address))
        {
          found = read_at (fd, (guint8 *) strings, size, entry.offset + (address - entry.address));
          break;
        }
    }
  if (!found || strings[size - 1] != '\0')
    return NULL;
  found = FALSE;
  for (guint i = 0; i < needed->len; i++)
    {
      guint64 offset = g_array_index (needed, guint64, i);
      if (offset < size && g_str_equal (strings + offset, VTE_SONAME))
        found = TRUE;
    }
  if (!found)
    return NULL;
  g_autofree gchar *resolved = realpath (path, NULL);
  if (resolved == NULL)
    return NULL;
  g_autofree gchar *origin = g_path_get_dirname (resolved);
  g_auto (GStrv) directories = g_strsplit (strings + index, ":", -1);
  for (guint i = 0; directories[i] != NULL; i++)
    {
      const gchar *relative = NULL;
      if (g_str_has_prefix (directories[i], "$ORIGIN/"))
        relative = directories[i] + strlen ("$ORIGIN/");
      else if (g_str_has_prefix (directories[i], "${ORIGIN}/"))
        relative = directories[i] + strlen ("${ORIGIN}/");
      if (relative == NULL || strchr (relative, '$') != NULL || g_path_is_absolute (relative))
        continue;
      g_autofree gchar *directory = g_canonicalize_filename (relative, origin);
      if (private_library_dir (directory))
        return g_build_filename (directory, VTE_SONAME, NULL);
    }
  return NULL;
}

gchar *
terminal_build_id_read_with_vte (const gchar *path, gchar **vte_path)
{
  guint8 header[64], program[56];
  struct stat info, after;
  guint64 phoff, phsize, phnum;
  gboolean is64, little_endian;
  gchar *id = NULL;
  LoadSegment loads[256], dynamic = { 0 };
  guint count = 0;
  gint fd = g_open (path, O_RDONLY | O_CLOEXEC | O_NONBLOCK, 0);

  if (vte_path != NULL)
    *vte_path = NULL;
  if (fd < 0)
    return NULL;
  if (fstat (fd, &info) != 0 || !S_ISREG (info.st_mode)
      || info.st_size < 64 || !read_at (fd, header, sizeof header, 0)
      || memcmp (header, "\177ELF", 4) != 0
      || (header[4] != 1 && header[4] != 2)
      || (header[5] != 1 && header[5] != 2) || header[6] != 1)
    goto out;
  is64 = header[4] == 2;
  little_endian = header[5] == 1;
  if (read_integer (header + 20, 4, little_endian) != 1
      || read_integer (header + (is64 ? 52 : 40), 2, little_endian) != (is64 ? 64 : 52))
    goto out;
  if (read_integer (header + 16, 2, little_endian) != 2
      && read_integer (header + 16, 2, little_endian) != 3)
    goto out;
  phoff = read_integer (header + (is64 ? 32 : 28), is64 ? 8 : 4, little_endian);
  phsize = read_integer (header + (is64 ? 54 : 42), 2, little_endian);
  phnum = read_integer (header + (is64 ? 56 : 44), 2, little_endian);
  if (phoff < (is64 ? 64 : 52) || phsize != (is64 ? 56 : 32) || phnum == 0 || phnum > 256
      || phoff > (guint64) info.st_size || phnum * phsize > (guint64) info.st_size - phoff)
    goto out;

  for (guint i = 0; i < phnum; i++)
    {
      guint64 type, offset, size;

      if (!read_at (fd, program, phsize, phoff + i * phsize))
        goto invalid;
      type = read_integer (program, 4, little_endian);
      offset = read_integer (program + (is64 ? 8 : 4), is64 ? 8 : 4, little_endian);
      size = read_integer (program + (is64 ? 32 : 16), is64 ? 8 : 4, little_endian);
      if (offset > (guint64) info.st_size || size > (guint64) info.st_size - offset)
        goto invalid;
      if (type == 4 && id == NULL)
        id = read_notes (fd, offset, size, little_endian);
      if (vte_path != NULL && (type == 1 || type == 2))
        {
          LoadSegment entry = { read_integer (program + (is64 ? 16 : 8), is64 ? 8 : 4,
                                               little_endian), offset, size };
          if (type == 1)
            loads[count++] = entry;
          else
            dynamic = entry;
        }
    }
  if (vte_path != NULL && id != NULL)
    *vte_path = private_vte_path (fd, path, dynamic, loads, count, is64 ? 8 : 4, little_endian);
  if (fstat (fd, &after) != 0 || info.st_size != after.st_size
      || info.st_mtime != after.st_mtime || info.st_ctime != after.st_ctime)
    goto invalid;
#ifdef __linux__
  if (info.st_mtim.tv_nsec != after.st_mtim.tv_nsec
      || info.st_ctim.tv_nsec != after.st_ctim.tv_nsec)
    goto invalid;
#endif
  goto out;
invalid:
  g_clear_pointer (&id, g_free);
  if (vte_path != NULL)
    g_clear_pointer (vte_path, g_free);
out:
  close (fd);
  return id;
}

gchar *
terminal_build_id_read (const gchar *path)
{
  return terminal_build_id_read_with_vte (path, NULL);
}

#ifdef __linux__
static int
loaded_vte_id (struct dl_phdr_info *info, size_t size, void *data)
{
  const gchar *name = strrchr (info->dlpi_name, '/');
  if (name == NULL || !g_str_has_prefix (name + 1, VTE_SONAME)
      || (name[1 + strlen (VTE_SONAME)] != '\0' && name[1 + strlen (VTE_SONAME)] != '.'))
    return 0;
  for (guint i = 0; i < info->dlpi_phnum; i++)
    {
      const ElfW(Phdr) *note = &info->dlpi_phdr[i];
      if (note->p_type != PT_NOTE || note->p_filesz < 12 || note->p_filesz > 65536)
        continue;
      for (guint j = 0; j < info->dlpi_phnum; j++)
        {
          const ElfW(Phdr) *load = &info->dlpi_phdr[j];
          if (load->p_type == PT_LOAD && (load->p_flags & PF_R)
              && note->p_vaddr >= load->p_vaddr && note->p_vaddr - load->p_vaddr <= load->p_filesz
              && note->p_filesz <= load->p_filesz - (note->p_vaddr - load->p_vaddr))
            {
              gchar *id = note_id ((const guint8 *) (info->dlpi_addr + note->p_vaddr), note->p_filesz,
                                   G_BYTE_ORDER == G_LITTLE_ENDIAN);
              if (id != NULL)
                {
                  *(gchar **) data = id;
                  return 1;
                }
            }
        }
    }
  return 0;
}
#endif

gchar *
terminal_build_id_loaded_vte (void)
{
  gchar *id = NULL;
#ifdef __linux__
  dl_iterate_phdr (loaded_vte_id, &id);
#endif
  return id;
}

static const gchar *
find_title_label (const gchar *title,
                  const gchar *label)
{
  gsize title_length = strlen (title), label_length = strlen (label);
  const gchar *suffix;

  if (title_length >= label_length && g_str_has_suffix (title, label))
    {
      suffix = title + title_length - label_length;
      if ((suffix - title >= 3 && strncmp (suffix - 3, " - ", 3) == 0)
          || (suffix - title == 5 && strncmp (title, "Xfce ", 5) == 0))
        return suffix;
    }
  if (g_str_has_prefix (title, label)
      && (title_length == label_length || g_str_has_prefix (title + label_length, " - ")))
    return title;
  return NULL;
}

gchar *
terminal_build_title_format (const gchar *title,
                             const gchar *label,
                             gboolean stale)
{
  GString *struck;
  gchar *formatted;
  const gchar *position;

  if (!stale)
    return g_strdup (title);
  struck = g_string_new (NULL);
  for (const gchar *p = label; *p != '\0'; p = g_utf8_next_char (p))
    {
      g_string_append_unichar (struck, g_utf8_get_char (p));
      g_string_append (struck, "\314\266"); /* U+0336, plain-title strikethrough. */
    }
  position = find_title_label (title, label);
  if (find_title_label (title, struck->str) != NULL)
    formatted = g_strdup (title);
  else if (position != NULL)
    {
      GString *result = g_string_new_len (title, position - title);
      g_string_append (result, struck->str);
      g_string_append (result, position + strlen (label));
      formatted = g_string_free (result, FALSE);
    }
  else
    formatted = g_strconcat (title, " - ", struck->str, NULL);
  g_string_free (struck, TRUE);
  return formatted;
}
