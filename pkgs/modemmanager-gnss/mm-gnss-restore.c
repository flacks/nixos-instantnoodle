/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <libqrtr-glib.h>
#include <libqmi-glib.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "mm-loc-policy-restore.h"

/* A restore-only reconciler. It never starts GPS or unlocks a permission.
 * Main-process exit and lease ownership do NOT prove that a former client's
 * GPS session or an in-flight proxy request has ended. A fresh readback proves
 * observed AFW restoration only. Use direct QRTR; never attach to or kill the
 * shared qmi-proxy in ExecStopPost. */
typedef struct {
    GMainLoop        *loop;
    QrtrBus          *bus;
    QmiDevice        *device;
    QmiClient        *dms;
    QmiClient        *loc;
    MMLocPolicyLease *lease;
    gchar           *machine_id;
    gboolean         failed;
} RestoreRun;

/* Count unresolved records without following the state directory symlink.
 * Lease contents and lock ownership are validated by the shared journal API.
 * Unknown/malformed *.lease files remain unresolved; never delete them. */
static gint
pending_records (void)
{
    struct stat st;
    struct dirent *entry;
    DIR *directory;
    int fd;
    gint count = 0;

    fd = open ("/var/lib/ModemManager/gnss", O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if (fd < 0)
        return errno == ENOENT ? 0 : -1;
    if (fstat (fd, &st) < 0 || st.st_uid != geteuid () || st.st_gid != getegid () ||
        (st.st_mode & 07777) != 0700) {
        close (fd);
        return -1;
    }
    directory = fdopendir (fd);
    if (!directory) {
        close (fd);
        return -1;
    }
    errno = 0;
    while ((entry = readdir (directory))) {
        if (g_str_has_suffix (entry->d_name, ".lease"))
            count++;
    }
    if (errno)
        count = -1;
    closedir (directory);
    return count;
}

static void
failed (RestoreRun *run, const gchar *step)
{
    run->failed = TRUE;
    /* Fixed operation names only: no equipment identifiers or coordinates. */
    g_print ("GNSS permission cleanup: %s failed\n", step);
}

static void release_next (RestoreRun *run);

static void
closed (QmiDevice *device, GAsyncResult *res, RestoreRun *run)
{
    GError *error = NULL;

    if (!qmi_device_close_finish (device, res, &error))
        failed (run, "closing direct QRTR connection");
    g_clear_error (&error);
    g_main_loop_quit (run->loop);
}

static void
released (QmiDevice *device, GAsyncResult *res, RestoreRun *run)
{
    GError *error = NULL;

    if (!qmi_device_release_client_finish (device, res, &error))
        failed (run, "releasing cleanup client");
    g_clear_error (&error);
    if (run->loc)
        g_clear_object (&run->loc);
    else
        g_clear_object (&run->dms);
    release_next (run);
}

static void
release_next (RestoreRun *run)
{
    QmiClient *client = run->loc ? run->loc : run->dms;

    if (client)
        qmi_device_release_client (run->device, client,
                                    QMI_DEVICE_RELEASE_CLIENT_FLAGS_RELEASE_CID,
                                    5, NULL, (GAsyncReadyCallback) released, run);
    else if (run->device)
        qmi_device_close_async (run->device, 5, NULL, (GAsyncReadyCallback) closed, run);
    else
        g_main_loop_quit (run->loop);
}

static void
restored (QmiClientLoc *client, GAsyncResult *res, RestoreRun *run)
{
    GError *error = NULL;

    if (!loc_policy_restore_finish (client, res, NULL, &error))
        failed (run, "restoring and verifying owned AFW permission");
    else
        g_print ("GNSS permission cleanup: AFW lock confirmed; pending record retired\n");
    g_clear_error (&error);
    release_next (run);
}

static void
loc_allocated (QmiDevice *device, GAsyncResult *res, RestoreRun *run)
{
    GError *error = NULL;

    run->loc = qmi_device_allocate_client_finish (device, res, &error);
    if (!run->loc) {
        failed (run, "allocating direct LOC client");
        release_next (run);
    } else
        loc_policy_restore (QMI_CLIENT_LOC (run->loc), run->lease,
                             (GAsyncReadyCallback) restored, run);
    g_clear_error (&error);
}

/* Match mm-broadband-modem-qmi.c's equipment-identifier preference exactly.
 * Validate only AFTER selection: a malformed nonempty IMEI cannot fall back
 * to a valid ESN and silently change the journal binding. */
static gchar *
equipment_identifier (QmiMessageDmsGetIdsOutput *output)
{
    const gchar *value;

    if (qmi_message_dms_get_ids_output_get_imei (output, &value, NULL) && value[0])
        return g_strdup (value);
    if (qmi_message_dms_get_ids_output_get_esn (output, &value, NULL) && value[0]) {
        if (strlen (value) == 7)
            return g_strconcat ("0", value, NULL);
        if (strlen (value) == 8)
            return g_strdup (value);
    }
    if (qmi_message_dms_get_ids_output_get_meid (output, &value, NULL) && strlen (value) == 14)
        return g_strdup (value);
    return NULL;
}

static void
ids_ready (QmiClientDms *client, GAsyncResult *res, RestoreRun *run)
{
    QmiMessageDmsGetIdsOutput *output;
    GError *error = NULL;
    g_autofree gchar *equipment = NULL;
    g_autofree gchar *key = NULL;

    output = qmi_client_dms_get_ids_finish (client, res, &error);
    if (output && qmi_message_dms_get_ids_output_get_result (output, &error)) {
        equipment = equipment_identifier (output);
        key = mm_loc_policy_device_key (run->machine_id, equipment, &error);
        if (key)
            run->lease = mm_loc_policy_lease_open ("/var/lib/ModemManager/gnss", key, &error);
    }
    if (output)
        qmi_message_dms_get_ids_output_unref (output);
    g_clear_error (&error);
    if (!run->lease) {
        failed (run, "binding pending cleanup to exclusive modem ownership");
        release_next (run);
    } else if (!mm_loc_policy_lease_get_nonce (run->lease)) {
        /* A different modem cannot inherit another device's permission lease. */
        release_next (run);
    } else
        qmi_device_allocate_client (run->device, QMI_SERVICE_LOC, QMI_CID_NONE,
                                     5, NULL, (GAsyncReadyCallback) loc_allocated, run);
}

static void
dms_allocated (QmiDevice *device, GAsyncResult *res, RestoreRun *run)
{
    GError *error = NULL;

    run->dms = qmi_device_allocate_client_finish (device, res, &error);
    if (!run->dms) {
        failed (run, "allocating direct DMS client");
        release_next (run);
    } else
        qmi_client_dms_get_ids (QMI_CLIENT_DMS (run->dms), NULL, 5, NULL,
                                (GAsyncReadyCallback) ids_ready, run);
    g_clear_error (&error);
}

static void
opened (QmiDevice *device, GAsyncResult *res, RestoreRun *run)
{
    GError *error = NULL;

    if (!qmi_device_open_finish (device, res, &error)) {
        failed (run, "opening direct QRTR connection");
        release_next (run);
    } else
        qmi_device_allocate_client (device, QMI_SERVICE_DMS, QMI_CID_NONE,
                                     5, NULL, (GAsyncReadyCallback) dms_allocated, run);
    g_clear_error (&error);
}

static void
device_ready (GObject *source, GAsyncResult *res, RestoreRun *run)
{
    GError *error = NULL;

    run->device = qmi_device_new_from_node_finish (res, &error);
    if (!run->device) {
        failed (run, "creating direct QRTR connection");
        release_next (run);
    } else
        qmi_device_open (run->device, QMI_DEVICE_OPEN_FLAGS_NONE, 5, NULL,
                          (GAsyncReadyCallback) opened, run);
    g_clear_error (&error);
}

static void
bus_ready (GObject *source, GAsyncResult *res, RestoreRun *run)
{
    GError *error = NULL;
    GList *nodes = NULL, *item;
    QrtrNode *candidate = NULL;
    guint candidates = 0;

    run->bus = qrtr_bus_new_finish (res, &error);
    g_clear_error (&error);
    if (run->bus)
        nodes = qrtr_bus_get_nodes (run->bus);
    for (item = nodes; item; item = item->next) {
        QrtrNode *node = item->data;

        if (qrtr_node_lookup_port (node, QMI_SERVICE_DMS) >= 0 &&
            qrtr_node_lookup_port (node, QMI_SERVICE_LOC) >= 0) {
            candidate = node;
            candidates++;
        }
    }
    /* Multiple suitable nodes need explicit disambiguation before any write.
     * Do not make a node-number assumption or use the first discovery result. */
    if (candidates != 1) {
        failed (run, "discovering one unambiguous DMS and LOC modem");
        release_next (run);
    } else
        qmi_device_new_from_node (candidate, NULL, (GAsyncReadyCallback) device_ready, run);
    g_list_free_full (nodes, g_object_unref);
}

static gboolean
deadline (gpointer unused)
{
    /* No main-loop callback runs after this. Kernel exit closes only our own
     * sockets and flock; unresolved intent remains durable for a later start. */
    g_print ("GNSS permission cleanup: deadline reached; remaining intent retained\n");
    fflush (stdout);
    _exit (EXIT_FAILURE);
}

int
main (int argc, char **argv)
{
    RestoreRun run = { 0 };
    gint pending;
    guint deadline_id;

    if (argc != 1)
        return EXIT_FAILURE;
    pending = pending_records ();
    if (!pending)
        return EXIT_SUCCESS;
    if (pending < 0) {
        g_print ("GNSS permission cleanup: state directory inspection failed\n");
        return EXIT_FAILURE;
    }
    if (!g_file_get_contents ("/etc/machine-id", &run.machine_id, NULL, NULL)) {
        g_print ("GNSS permission cleanup: host identity unavailable\n");
        return EXIT_FAILURE;
    }
    g_strstrip (run.machine_id);
    run.loop = g_main_loop_new (NULL, FALSE);
    deadline_id = g_timeout_add_seconds (60, deadline, NULL);
    qrtr_bus_new (1000, NULL, (GAsyncReadyCallback) bus_ready, &run);
    g_main_loop_run (run.loop);
    g_source_remove (deadline_id);
    pending = pending_records ();
    if (pending != 0)
        failed (&run, "clearing all pending permission records");
    mm_loc_policy_lease_free (run.lease);
    g_clear_object (&run.loc);
    g_clear_object (&run.dms);
    g_clear_object (&run.device);
    g_clear_object (&run.bus);
    g_main_loop_unref (run.loop);
    g_free (run.machine_id);
    return run.failed ? EXIT_FAILURE : EXIT_SUCCESS;
}
