/* SPDX-License-Identifier: LGPL-2.1-or-later */
#pragma once
#include <fcntl.h>
#include <glib/gstdio.h>
#include <unistd.h>

#ifndef G5_PENDING_DIR
#define G5_PENDING_DIR "/var/lib/fprint/goodixtee-pending"
#endif

/* Journal only the new template identity, before authorizing its save. An
 * interrupted confirmation is removed before another enrollment may start.
 */
static int
pending_directory (GError **error)
{
  struct stat info;
  int fd, parent_fd;
  g_autofree char *parent = g_path_get_dirname (G5_PENDING_DIR);

  if (g_mkdir_with_parents (G5_PENDING_DIR, 0700))
    goto failed;
  fd = openat (AT_FDCWD, G5_PENDING_DIR, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
  if (fd < 0)
    goto failed;
  if (fstat (fd, &info) || info.st_uid != geteuid () || (info.st_mode & 077))
    {
      close (fd);
      goto failed;
    }
  /* The marker is useful after power loss only if the directory entry is
   * durable too. The service provides the existing state-directory parent.
   */
  parent_fd = openat (AT_FDCWD, parent, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
  if (parent_fd < 0 || fsync (parent_fd))
    {
      if (parent_fd >= 0)
        close (parent_fd);
      close (fd);
      goto failed;
    }
  close (parent_fd);
  return fd;
failed:
  g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_FAILED,
                       "Cannot access private provisional fingerprint state");
  return -1;
}

static gboolean
pending_read (guint group, guint *finger, GError **error)
{
  g_autofree char *name = g_strdup_printf ("%u", group);
  char data[64] = {};
  struct stat info;
  guint64 recorded_group, recorded_finger;
  g_auto (GStrv) fields = NULL;
  g_autofree char *canonical = NULL;
  int directory = pending_directory (error), fd;
  ssize_t size;

  *finger = 0;
  if (directory < 0)
    return FALSE;
  fd = openat (directory, name, O_RDONLY | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK);
  close (directory);
  if (fd < 0 && errno == ENOENT)
    return TRUE;
  if (fd < 0)
    goto failed;
  if (fstat (fd, &info) || !S_ISREG (info.st_mode) || info.st_uid != geteuid () ||
      (info.st_mode & 077) || info.st_nlink != 1)
    {
      close (fd);
      goto failed;
    }
  size = read (fd, data, sizeof (data) - 1);
  close (fd);
  /* A short write must never become a different deletion target. Require a
   * complete, canonical record; sscanf whitespace and integer conversions are
   * deliberately unsuitable here (optional newline and unchecked overflow).
   */
  if (size <= 0 || size >= (ssize_t) sizeof (data) - 1 || data[size - 1] != '\n' ||
      strlen (data) != (gsize) size)
    goto failed;
  data[size - 1] = '\0';
  fields = g_strsplit (data, " ", 2);
  if (!fields[0] || !fields[1] ||
      !g_ascii_string_to_unsigned (fields[0], 10, 1, G_MAXUINT - 1, &recorded_group, NULL) ||
      !g_ascii_string_to_unsigned (fields[1], 10, 1, G_MAXUINT - 1, &recorded_finger, NULL) ||
      recorded_group != group)
    goto failed;
  canonical = g_strdup_printf ("%u %u", (guint) recorded_group, (guint) recorded_finger);
  if (!g_str_equal (canonical, data))
    goto failed;
  *finger = recorded_finger;
  return TRUE;
failed:
  *finger = 0;
  g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_FAILED,
                       "Provisional fingerprint state needs recovery");
  return FALSE;
}

static gboolean
pending_write (guint group, guint finger, GError **error)
{
  g_autofree char *name = g_strdup_printf ("%u", group);
  g_autofree char *data = g_strdup_printf ("%u %u\n", group, finger);
  int directory = pending_directory (error), fd;
  gboolean ok;

  if (directory < 0)
    return FALSE;
  fd = openat (directory, name, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
  ok = fd >= 0 && write (fd, data, strlen (data)) == (ssize_t) strlen (data) &&
       fsync (fd) == 0;
  if (fd >= 0)
    close (fd);
  ok = ok && fsync (directory) == 0;
  close (directory);
  if (!ok)
    g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_FAILED,
                         "Cannot preserve provisional fingerprint state");
  return ok;
}

static gboolean
pending_clear (guint group, guint finger, GError **error)
{
  g_autofree char *name = g_strdup_printf ("%u", group);
  guint recorded;
  int directory;
  gboolean ok;

  if (!pending_read (group, &recorded, error))
    return FALSE;
  if (recorded != finger)
    {
      g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_FAILED,
                           "Provisional fingerprint identity changed");
      return FALSE;
    }
  directory = pending_directory (error);
  if (directory < 0)
    return FALSE;
  ok = unlinkat (directory, name, 0) == 0 && fsync (directory) == 0;
  close (directory);
  if (!ok)
    g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_FAILED,
                         "Cannot finish provisional fingerprint cleanup");
  return ok;
}
