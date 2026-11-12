/* Exercise the real main loop and ModemManager client without a QRTR device. */
#include <stdio.h>
#define qvd_server_new test_server_new
#define qvd_server_stop test_server_stop
#define main daemon_main
#include "main.c"
#undef main

static gboolean stopped;
static QVDConnection *reconnect_connection;

static gboolean reconnect(gpointer data)
{
	if (!g_getenv("QVD_TEST_REUSE"))
		qvd_connection_disconnect(reconnect_connection);
	else
		qvd_connection_set_handles(reconnect_connection, 3, 27, 1);
	qvd_connection_connect(reconnect_connection);
	return G_SOURCE_CONTINUE;
}

static void address_changed(QVDModem *modem, QVDConnection *conn,
                            MMBearerIpFamily family, const gchar *address,
                            gpointer data)
{
	guint32 sub, connection;
	guint8 local;

	qvd_connection_get_handles(conn, &sub, &connection, &local);
	if (address != NULL)
		printf("ADDRESS %u %u %u %s\n", sub, connection, local, address);
}

QVDServer *test_server_new(QVDModem *modem, GError **error)
{
	QVDConnection *conn;

	if (g_getenv("QVD_TEST_REUSE"))
		g_signal_connect(modem, "qvd-connection-address-changed",
		                 G_CALLBACK(address_changed), NULL);

	/* The callback runs in the main loop after this function returns. */
	conn = qvd_modem_get_connection(modem, "ims", MM_BEARER_IP_FAMILY_IPV6,
					0xffff, NULL, NULL, NULL);
	qvd_connection_connect(conn);
	if (g_getenv("QVD_TEST_RECONNECT") || g_getenv("QVD_TEST_REUSE")) {
		reconnect_connection = g_object_ref(conn);
		g_unix_signal_add(SIGUSR1, reconnect, NULL);
	}
	g_object_unref(conn);
	puts("STARTED");
	return (QVDServer *)g_object_new(G_TYPE_OBJECT, NULL);
}

void test_server_stop(QVDServer *server)
{
	stopped = TRUE;
}

int main(void)
{
	int result;

	setvbuf(stdout, NULL, _IONBF, 0);
	result = daemon_main();
	g_clear_object(&reconnect_connection);
	return result;
}
