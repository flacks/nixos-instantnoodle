/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include "mm-loc-policy-lease.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/file.h>
#include <sys/random.h>
#include <sys/stat.h>
#include <unistd.h>

struct _MMLocPolicyLease {
    int       directory_fd;
    int       lock_fd;
    dev_t     lock_device;
    ino_t     lock_inode;
    gchar    *device_key;
    gchar    *lock_name;
    gchar    *record_name;
    gchar    *nonce;
    gboolean retirement_pending;
};

static gboolean
io_error (GError **error, const gchar *operation)
{
    int saved_errno = errno;

    g_set_error (error, G_IO_ERROR, g_io_error_from_errno (saved_errno),
                 "GNSS lease %s failed: %s", operation, g_strerror (saved_errno));
    return FALSE;
}

static gboolean
invalid (GError **error, const gchar *reason)
{
    g_set_error (error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA, "GNSS lease %s", reason);
    return FALSE;
}

gchar *
mm_loc_policy_device_key (const gchar *machine_id, const gchar *equipment_id, GError **error)
{
    g_autofree gchar *host = NULL;
    g_autofree gchar *equipment = NULL;
    g_autofree gchar *binding = NULL;
    gsize i, length;
    gboolean host_nonzero = FALSE, equipment_nonzero = FALSE, equipment_not_ff = FALSE;

    if (!machine_id || strlen (machine_id) != 32 || !equipment_id)
        goto invalid_identity;
    for (i = 0; i < 32; i++) {
        if (!g_ascii_isxdigit (machine_id[i]))
            goto invalid_identity;
        host_nonzero |= machine_id[i] != '0';
    }
    length = strlen (equipment_id);
    if (length != 15 && length != 14 && length != 8)
        goto invalid_identity;
    for (i = 0; i < length; i++) {
        if (length == 15 ? !g_ascii_isdigit (equipment_id[i]) : !g_ascii_isxdigit (equipment_id[i]))
            goto invalid_identity;
        equipment_nonzero |= equipment_id[i] != '0';
        equipment_not_ff |= g_ascii_tolower (equipment_id[i]) != 'f';
    }
    if (!host_nonzero || !equipment_nonzero || !equipment_not_ff)
        goto invalid_identity;
    host = g_ascii_strdown (machine_id, -1);
    equipment = g_ascii_strdown (equipment_id, -1);
    binding = g_strconcat ("modemmanager-loc-afw-v1\n", host, "\n", equipment, NULL);
    return g_compute_checksum_for_string (G_CHECKSUM_SHA256, binding, -1);
invalid_identity:
    /* Do not put private equipment identifiers into errors or the journal. */
    invalid (error, "requires a valid stable host and equipment identity");
    return NULL;
}

static gchar *
new_nonce (GError **error)
{
    guint8 bytes[16];
    gsize used = 0;

    /* A userspace PRNG state can be cloned by fork. Independent owners must
     * not reuse an interrupted writer's nonce or temporary filename. */
    while (used < sizeof (bytes)) {
        ssize_t count = getrandom (bytes + used, sizeof (bytes) - used, 0);

        if (count < 0 && errno == EINTR)
            continue;
        if (count <= 0) {
            if (!count)
                errno = EIO;
            io_error (error, "nonce generation");
            return NULL;
        }
        used += count;
    }
    bytes[6] = (bytes[6] & 0x0f) | 0x40;
    bytes[8] = (bytes[8] & 0x3f) | 0x80;
    return g_strdup_printf ("%02x%02x%02x%02x-%02x%02x-%02x%02x-%02x%02x-%02x%02x%02x%02x%02x%02x",
                             bytes[0], bytes[1], bytes[2], bytes[3], bytes[4], bytes[5], bytes[6], bytes[7],
                             bytes[8], bytes[9], bytes[10], bytes[11], bytes[12], bytes[13], bytes[14], bytes[15]);
}

static gboolean
private_file (const struct stat *st, GError **error)
{
    if (!S_ISREG (st->st_mode) || st->st_uid != geteuid () || st->st_gid != getegid () ||
        (st->st_mode & 07777) != 0600 || st->st_nlink != 1)
        return invalid (error, "file ownership, mode or type is unexpected");
    return TRUE;
}

static gboolean
validate_lock (MMLocPolicyLease *lease, GError **error)
{
    struct stat st;

    if (fstatat (lease->directory_fd, lease->lock_name, &st, AT_SYMLINK_NOFOLLOW) < 0)
        return io_error (error, "lock inspection");
    if (!private_file (&st, error))
        return FALSE;
    if (st.st_dev != lease->lock_device || st.st_ino != lease->lock_inode)
        return invalid (error, "lock was replaced");
    return TRUE;
}

/* An absent record is distinct from unreadable, malformed or foreign state. */
static gboolean
read_record (MMLocPolicyLease *lease, gchar **nonce, GError **error)
{
    int fd;
    struct stat st;
    char data[256];
    ssize_t got;
    gsize used = 0;
    g_auto(GStrv) fields = NULL;
    gboolean success = FALSE;

    *nonce = NULL;
    fd = openat (lease->directory_fd, lease->record_name, O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
    if (fd < 0) {
        if (errno == ENOENT)
            return TRUE;
        return io_error (error, "record open");
    }
    if (fstat (fd, &st) < 0) {
        io_error (error, "record inspection");
        goto out;
    }
    if (!private_file (&st, error))
        goto out;
    if (st.st_size <= 0 || st.st_size >= (off_t) sizeof (data)) {
        invalid (error, "record size is invalid");
        goto out;
    }
    while (used < sizeof (data) - 1) {
        got = read (fd, data + used, sizeof (data) - 1 - used);
        if (got < 0) {
            if (errno == EINTR)
                continue;
            io_error (error, "record read");
            goto out;
        }
        if (!got)
            break;
        used += got;
    }
    data[used] = 0;
    if (used != (gsize) st.st_size || strlen (data) != used) {
        invalid (error, "record changed or contains invalid bytes");
        goto out;
    }
    fields = g_strsplit (data, "\n", -1);
    if (g_strv_length (fields) != 4 || strcmp (fields[0], "afw-restore-v1") ||
        strcmp (fields[1], lease->device_key) || !g_uuid_string_is_valid (fields[2]) || fields[3][0]) {
        invalid (error, "record schema or device binding is invalid");
        goto out;
    }
    *nonce = g_strdup (fields[2]);
    success = TRUE;
out:
    close (fd);
    return success;
}

MMLocPolicyLease *
mm_loc_policy_lease_open (const gchar *directory, const gchar *device_key, GError **error)
{
    MMLocPolicyLease *lease;
    struct stat st;
    guint i;

    if (!directory || !g_path_is_absolute (directory) || !device_key || strlen (device_key) != 64) {
        invalid (error, "requires an absolute directory and a device digest");
        return NULL;
    }
    for (i = 0; i < 64; i++) {
        if (!g_ascii_isdigit (device_key[i]) && (device_key[i] < 'a' || device_key[i] > 'f')) {
            invalid (error, "device digest is invalid");
            return NULL;
        }
    }
    lease = g_new0 (MMLocPolicyLease, 1);
    lease->directory_fd = lease->lock_fd = -1;
    lease->device_key = g_strdup (device_key);
    lease->lock_name = g_strconcat (device_key, ".lock", NULL);
    lease->record_name = g_strconcat (device_key, ".lease", NULL);
    lease->directory_fd = open (directory, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if (lease->directory_fd < 0) {
        io_error (error, "directory open");
        goto failed;
    }
    if (fstat (lease->directory_fd, &st) < 0) {
        io_error (error, "directory inspection");
        goto failed;
    }
    if (st.st_uid != geteuid () || st.st_gid != getegid () || (st.st_mode & 07777) != 0700) {
        invalid (error, "directory must be private and owned by the service");
        goto failed;
    }
    lease->lock_fd = openat (lease->directory_fd, lease->lock_name,
                              O_RDWR | O_CREAT | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK, 0600);
    if (lease->lock_fd < 0) {
        io_error (error, "lock open");
        goto failed;
    }
    if (fstat (lease->lock_fd, &st) < 0) {
        io_error (error, "lock inspection");
        goto failed;
    }
    if (!private_file (&st, error))
        goto failed;
    lease->lock_device = st.st_dev;
    lease->lock_inode = st.st_ino;
    if (flock (lease->lock_fd, LOCK_EX | LOCK_NB) < 0) {
        io_error (error, "exclusive lock");
        goto failed;
    }
    if (!validate_lock (lease, error) || !read_record (lease, &lease->nonce, error))
        goto failed;
    return lease;
failed:
    mm_loc_policy_lease_free (lease);
    return NULL;
}

void
mm_loc_policy_lease_free (MMLocPolicyLease *lease)
{
    if (!lease)
        return;
    /* Never erase intent on object loss. Do not explicitly LOCK_UN: a forked
     * child may share the parent's open-file description until exec/exit. */
    if (lease->lock_fd >= 0)
        close (lease->lock_fd);
    if (lease->directory_fd >= 0)
        close (lease->directory_fd);
    g_free (lease->device_key);
    g_free (lease->lock_name);
    g_free (lease->record_name);
    g_free (lease->nonce);
    g_free (lease);
}

const gchar *
mm_loc_policy_lease_get_nonce (MMLocPolicyLease *lease)
{
    return lease->nonce;
}

gboolean
mm_loc_policy_lease_begin (MMLocPolicyLease *lease, GError **error)
{
    g_autofree gchar *existing = NULL;
    g_autofree gchar *nonce = NULL;
    g_autofree gchar *temporary = NULL;
    g_autofree gchar *data = NULL;
    gsize length, written = 0;
    int fd;
    gboolean published = FALSE, success = FALSE;

    if (!validate_lock (lease, error))
        return FALSE;
    if (lease->nonce)
        return invalid (error, "restoration intent is already pending");
    if (!read_record (lease, &existing, error))
        return FALSE;
    if (existing)
        return invalid (error, "unexpected restoration intent is present");
    nonce = new_nonce (error);
    if (!nonce)
        return FALSE;
    temporary = g_strdup_printf (".%s.%s.new", lease->device_key, nonce);
    data = g_strdup_printf ("afw-restore-v1\n%s\n%s\n", lease->device_key, nonce);
    length = strlen (data);
    fd = openat (lease->directory_fd, temporary, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC | O_NOFOLLOW, 0600);
    if (fd < 0)
        return io_error (error, "temporary record creation");
    while (written < length) {
        ssize_t count = write (fd, data + written, length - written);

        if (count < 0 && errno == EINTR)
            continue;
        if (count <= 0) {
            if (!count)
                errno = EIO;
            io_error (error, "intent write");
            goto out;
        }
        written += count;
    }
    if (fsync (fd) < 0) {
        io_error (error, "intent sync");
        goto out;
    }
    /* Linux NOREPLACE also protects a record created outside our cooperating
     * lock protocol. Never overwrite any pending or unexpected intent. */
    if (renameat2 (lease->directory_fd, temporary, lease->directory_fd, lease->record_name, RENAME_NOREPLACE) < 0) {
        io_error (error, "intent publication");
        goto out;
    }
    published = TRUE;
    lease->nonce = g_steal_pointer (&nonce);
    if (fsync (lease->directory_fd) < 0) {
        io_error (error, "published intent directory sync");
        goto out;
    }
    success = TRUE;
out:
    close (fd);
    if (!published)
        unlinkat (lease->directory_fd, temporary, 0);
    return success;
}

gboolean
mm_loc_policy_lease_retire (MMLocPolicyLease *lease, const gchar *expected_nonce, GError **error)
{
    g_autofree gchar *current = NULL;

    if (!expected_nonce || !lease->nonce || strcmp (expected_nonce, lease->nonce))
        return invalid (error, "retirement nonce does not match this operation");
    if (!validate_lock (lease, error) || !read_record (lease, &current, error))
        return FALSE;
    if (current) {
        if (strcmp (current, expected_nonce))
            return invalid (error, "retirement would erase different intent");
        if (unlinkat (lease->directory_fd, lease->record_name, 0) < 0)
            return io_error (error, "intent retirement");
        lease->retirement_pending = TRUE;
    } else if (!lease->retirement_pending)
        return invalid (error, "intent disappeared before retirement");
    if (fsync (lease->directory_fd) < 0)
        return io_error (error, "retired intent directory sync");
    g_clear_pointer (&lease->nonce, g_free);
    lease->retirement_pending = FALSE;
    return TRUE;
}
