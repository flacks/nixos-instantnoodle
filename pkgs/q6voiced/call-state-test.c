/* Exercise the real q6voiced D-Bus handler without opening any audio hardware. */
#include <assert.h>
#include <stdint.h>
#define clock_gettime mock_clock_gettime
#define snd_pcm_open mock_pcm_open
#define snd_pcm_set_params mock_pcm_set_params
#define snd_pcm_prepare mock_pcm_prepare
#define snd_pcm_close mock_pcm_close
#define dbus_connection_send_with_reply_and_block mock_get_state
#define main q6voiced_main
#include "q6voiced.c"
#undef main

static int64_t now_ms;
int mock_clock_gettime(clockid_t clock, struct timespec *now)
{
	assert(clock == CLOCK_MONOTONIC);
	now->tv_sec = now_ms / 1000;
	now->tv_nsec = (now_ms % 1000) * 1000000;
	return 0;
}

static unsigned opens, closes, queries;
static const char *call_path = "/org/freedesktop/ModemManager1/Call/1";
static const char *call_owner = ":1.42";
static dbus_int32_t initial_state;
static int reply_mode;
static unsigned fail_open, fail_prepare;

DBusMessage *mock_get_state(DBusConnection *conn, DBusMessage *request,
			   int timeout, DBusError *err)
{
	const char *interface, *property;
	DBusMessage *reply;
	DBusMessageIter iter, value;
	dbus_uint32_t wrong_type = 3;

	queries++;
	assert(timeout == 1000);
	assert(!strcmp(dbus_message_get_destination(request),
		       call_owner));
	assert(!strcmp(dbus_message_get_path(request),
		       call_path));
	assert(dbus_message_is_method_call(request,
		"org.freedesktop.DBus.Properties", "Get"));
	assert(dbus_message_get_args(request, err, DBUS_TYPE_STRING, &interface,
		DBUS_TYPE_STRING, &property, DBUS_TYPE_INVALID));
	assert(!strcmp(interface, "org.freedesktop.ModemManager1.Call"));
	assert(!strcmp(property, "State"));
	if (reply_mode == 1) {
		dbus_set_error_const(err, DBUS_ERROR_UNKNOWN_OBJECT, "Call removed");
		return NULL;
	}
	if (reply_mode == 2) {
		dbus_set_error_const(err, DBUS_ERROR_NO_REPLY, "Timed out");
		return NULL;
	}
	dbus_message_set_serial(request, 1);
	reply = dbus_message_new_method_return(request);
	assert(reply);
	assert(dbus_message_set_sender(reply, call_owner));
	if (reply_mode == 3)
		return reply; /* Missing variant. */
	dbus_message_iter_init_append(reply, &iter);
	assert(dbus_message_iter_open_container(&iter, DBUS_TYPE_VARIANT,
		reply_mode == 4 ? "u" : "i", &value));
	assert(dbus_message_iter_append_basic(&value,
		reply_mode == 4 ? DBUS_TYPE_UINT32 : DBUS_TYPE_INT32,
		reply_mode == 4 ? (void *)&wrong_type : (void *)&initial_state));
	assert(dbus_message_iter_close_container(&iter, &value));
	return reply;
}

static void added(struct q6voiced *v, int state, int mode)
{
	DBusError err;
	const char *path = call_path;
	DBusMessage *msg = dbus_message_new_signal(
		"/org/freedesktop/ModemManager1/Modem/0",
		"org.freedesktop.ModemManager1.Modem.Voice", "CallAdded");

	initial_state = state;
	reply_mode = mode;
	assert(msg);
	assert(dbus_message_set_sender(msg, call_owner));
	assert(dbus_message_append_args(msg, DBUS_TYPE_OBJECT_PATH, &path,
		DBUS_TYPE_INVALID));
	dbus_error_init(&err);
	handle_signal(v, msg, &err);
	if (mode == 1 || mode == 2) {
		assert(dbus_error_is_set(&err));
		dbus_error_free(&err);
	} else {
		assert(!dbus_error_is_set(&err));
	}
	dbus_message_unref(msg);
}
int mock_pcm_open(snd_pcm_t **pcm, const char *name, snd_pcm_stream_t stream, int mode)
{
	if (fail_open) {
		fail_open--;
		return -EINVAL;
	}
	*pcm = (snd_pcm_t *)(uintptr_t)(stream + 1);
	opens++;
	return 0;
}
int mock_pcm_set_params(snd_pcm_t *pcm, snd_pcm_format_t format,
		       snd_pcm_access_t access, unsigned channels, unsigned rate,
		       int resample, unsigned latency) { return 0; }
int mock_pcm_prepare(snd_pcm_t *pcm)
{
	if (fail_prepare && pcm == (snd_pcm_t *)(uintptr_t)1) {
		fail_prepare--;
		return -EIO;
	}
	return 0;
}
int mock_pcm_close(snd_pcm_t *pcm) { assert(pcm); closes++; return 0; }

static void transition(struct q6voiced *v, int old_state, int new_state)
{
	DBusError err;
	dbus_uint32_t reason = 0;
	DBusMessage *msg = dbus_message_new_signal(call_path,
		"org.freedesktop.ModemManager1.Call", "StateChanged");
	assert(msg);
	assert(dbus_message_set_sender(msg, call_owner));
	assert(dbus_message_append_args(msg, DBUS_TYPE_INT32, &old_state,
		DBUS_TYPE_INT32, &new_state, DBUS_TYPE_UINT32, &reason, DBUS_TYPE_INVALID));
	dbus_error_init(&err);
	handle_signal(v, msg, &err);
	assert(!dbus_error_is_set(&err));
	dbus_message_unref(msg);
}

static void removed(struct q6voiced *v)
{
	DBusError err;
	DBusMessage *msg = dbus_message_new_signal(
		"/org/freedesktop/ModemManager1/Modem/0",
		"org.freedesktop.ModemManager1.Modem.Voice", "CallDeleted");

	assert(msg && dbus_message_set_sender(msg, call_owner));
	assert(dbus_message_append_args(msg, DBUS_TYPE_OBJECT_PATH, &call_path,
		DBUS_TYPE_INVALID));
	dbus_error_init(&err);
	handle_signal(v, msg, &err);
	assert(!dbus_error_is_set(&err));
	dbus_message_unref(msg);
}

static void owner_changed(struct q6voiced *v, const char *sender,
			  const char *old_owner, const char *new_owner)
{
	const char *name = "org.freedesktop.ModemManager1";
	DBusError err;
	DBusMessage *msg = dbus_message_new_signal("/org/freedesktop/DBus",
		DBUS_INTERFACE_DBUS, "NameOwnerChanged");

	assert(msg && dbus_message_set_sender(msg, sender));
	assert(dbus_message_append_args(msg, DBUS_TYPE_STRING, &name,
		DBUS_TYPE_STRING, &old_owner, DBUS_TYPE_STRING, &new_owner,
		DBUS_TYPE_INVALID));
	dbus_error_init(&err);
	handle_signal(v, msg, &err);
	assert(!dbus_error_is_set(&err));
	dbus_message_unref(msg);
}

int main(void)
{
	struct q6voiced v = { .card = "hw:0,6" };
	owner_changed(&v, DBUS_SERVICE_DBUS, "", call_owner);
	for (unsigned cycle = 0; cycle < 100; cycle++) {
		unsigned start = opens;
		/* Real ModemManager exports an already-ringing incoming call. */
		added(&v, 3, 0);
		assert(queries > 0);
		assert(v.tx && v.rx && opens == start + 2);
		added(&v, 3, 0); /* Duplicate announcement must not reopen. */
		assert(v.tx && v.rx && opens == start + 2);
		transition(&v, 3, 4);
		transition(&v, 4, 4);
		assert(opens == start + 2);
		transition(&v, 4, 7);
		assert(!v.tx && !v.rx && opens == closes);
		added(&v, 3, 0);
		transition(&v, 3, 7); /* Missed/declined call also releases audio. */
		assert(!v.tx && !v.rx && opens == closes);
		start = opens;
		added(&v, 0, 0); /* A created outgoing call is not started yet. */
		added(&v, 7, 0); /* Ended before the state query. */
		for (int mode = 1; mode <= 4; mode++)
			added(&v, 3, mode);
		assert(!v.tx && !v.rx && opens == start);
		transition(&v, 0, 1);
		transition(&v, 1, 2);
		transition(&v, 2, 4);
		transition(&v, 4, 7);
		assert(!v.tx && !v.rx && opens == closes);
	}
	/* The desktop can publish its route after ringing has started. */
	fail_open = 2;
	added(&v, 3, 0);
	assert(!v.tx && !v.rx && q6voiced_needs_retry(&v));
	now_ms += PCM_RETRY_INTERVAL_MS;
	q6voiced_retry(&v);
	assert(!v.tx && !v.rx && q6voiced_needs_retry(&v));
	now_ms += PCM_RETRY_INTERVAL_MS;
	q6voiced_retry(&v);
	assert(v.tx && v.rx && !q6voiced_needs_retry(&v));
	transition(&v, 3, 7);
	assert(opens == closes && !v.want_audio);

	/* Busy D-Bus traffic cannot consume retries before their due time. */
	fail_open = 2;
	added(&v, 3, 0);
	for (unsigned i = 0; i < 1000; i++)
		q6voiced_retry(&v);
	assert(v.open_attempts == 1 && q6voiced_retry_timeout(&v) == 100);
	transition(&v, 3, 4); /* Answering must not reset the retry deadline. */
	assert(v.open_attempts == 1);
	now_ms += PCM_RETRY_WINDOW_MS;
	q6voiced_retry(&v);
	assert(v.open_attempts == 1 && q6voiced_retry_timeout(&v) == 1000);
	transition(&v, 4, 7);
	fail_open = 0;

	/* Both partially prepared handles close before another attempt. */
	fail_prepare = 1;
	added(&v, 3, 0);
	assert(!v.tx && !v.rx && opens == closes);
	assert(q6voiced_needs_retry(&v));
	now_ms += PCM_RETRY_INTERVAL_MS;
	q6voiced_retry(&v);
	assert(v.tx && v.rx);
	transition(&v, 3, 7);
	assert(opens == closes);

	/* A broken route has a finite retry budget; hangup cancels it. */
	fail_open = PCM_RETRY_LIMIT + 1;
	added(&v, 3, 0);
	while (q6voiced_needs_retry(&v)) {
		now_ms += PCM_RETRY_INTERVAL_MS;
		q6voiced_retry(&v);
	}
	assert(v.open_attempts == PCM_RETRY_LIMIT);
	assert(opens == closes);
	transition(&v, 3, 7);
	assert(!q6voiced_needs_retry(&v));
	fail_open = 1;
	added(&v, 3, 0);
	assert(q6voiced_needs_retry(&v));
	transition(&v, 3, 7);
	assert(!q6voiced_needs_retry(&v));
	assert(opens == closes);
	fail_open = 0;
	/* Ending one call must not silence another one on the same modem. */
	added(&v, 4, 0);
	call_path = "/org/freedesktop/ModemManager1/Call/2";
	added(&v, 3, 0);
	transition(&v, 3, 7);
	assert(v.tx && v.rx);
	removed(&v); /* Duplicate removal is harmless. */
	assert(v.tx && v.rx);
	call_path = "/org/freedesktop/ModemManager1/Call/1";
	transition(&v, 4, 5); /* Hold retains the shared voice resources. */
	assert(v.tx && v.rx);
	transition(&v, 5, 4);
	removed(&v); /* Removal without a terminal signal also closes audio. */
	assert(!v.tx && opens == closes);

	/* Only the actual bus daemon can replace an owner or clear calls. */
	added(&v, 4, 0);
	owner_changed(&v, ":1.99", call_owner, "");
	assert(v.tx && v.rx);
	owner_changed(&v, DBUS_SERVICE_DBUS, call_owner, ":1.43");
	assert(!v.tx && !v.want_audio && opens == closes);
	transition(&v, 0, 4); /* Stale signals from the old owner are ignored. */
	assert(!v.tx);
	call_owner = ":1.43";
	added(&v, 3, 0);
	assert(v.tx && v.rx);
	owner_changed(&v, DBUS_SERVICE_DBUS, call_owner, "");
	assert(!v.tx && !v.want_audio && opens == closes);
	puts("PASS: overlapping calls, hold, removal, daemon restart and stale owners");
	puts("PASS: delayed route, partial failure, bounded retries and cancellation");
	puts("PASS: 100 call creation, missed, outgoing, duplicate and failed-query cycles");
	return 0;
}
