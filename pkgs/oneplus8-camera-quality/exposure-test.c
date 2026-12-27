/* SPDX-License-Identifier: MIT */
#include <assert.h>
#include <math.h>

#include <string.h>
#include "field-stream.h"

enum scenario {
	SUCCESS, MISSED, STALE, TIMEOUT, CANCEL, REFUSED, RETRY, LOST, WRONG_STREAM
};
static struct {
	enum scenario scenario;
	volatile sig_atomic_t cancelled;
	guint frames, manual, restore;
	guint64 cookie;
} trial;

static GstSample *pull(const struct field_stream *s)
{
	assert(s->target == 82);
	trial.frames++;
	if (trial.manual && !trial.restore) {
		if (trial.scenario == TIMEOUT)
			return NULL;
		if (trial.scenario == CANCEL)
			trial.cancelled = 1;
	}
	return gst_sample_new(NULL, NULL, NULL, NULL);
}

static gboolean submit(GstElement *source, const struct exposure *initial,
		       guint64 cookie, gboolean automatic)
{
	assert(!source && initial->selection == 1 && initial->stream == 2 && cookie);
	if (!automatic) {
		assert(!trial.manual++ && !trial.restore && cookie != initial->cookie);
		trial.cookie = cookie;
		return trial.scenario != REFUSED;
	}
	assert(trial.manual == 1 && cookie == trial.cookie + 1);
	trial.restore++;
	return trial.scenario != RETRY || trial.restore > 1;
}

static gboolean read_sample(const struct field_stream *s, GstSample *sample, struct exposure *e)
{
	assert(s->target == 82 && sample);
	if (trial.scenario == STALE || (trial.scenario == MISSED && trial.frames == 120))
		return FALSE;
	*e = (struct exposure){ .selection = 1, .stream = 2, .time_us = 30000, .gain = 9.0f };
	if (trial.restore) {
		e->cookie = trial.cookie + 1;
		if (trial.scenario == WRONG_STREAM)
			e->stream++;
	} else if (trial.manual) {
		e->time_us = FIELD_TIME_US;
		e->gain = FIELD_GAIN;
		e->cookie = trial.cookie;
	}
	return trial.scenario != LOST || !trial.restore;
}

static void check_stream(enum scenario scenario)
{
	memset(&trial, 0, sizeof(trial));
	trial.scenario = scenario;
	const struct field_stream stream = {
		.target = 82, .cancelled = &trial.cancelled,
		.pull = pull, .read = read_sample, .submit = submit,
	};
	struct exposure actual;
	g_autoptr(GstSample) initial = settled_sample(&stream, &actual);
	if (scenario == STALE) {
		assert(!initial && trial.frames == 132 && !trial.manual && !trial.restore);
		return;
	}
	assert(initial && trial.frames == (scenario == MISSED ? 121u : 120u));
	g_autoptr(GstSample) measured = controlled_field(&stream, &actual);
	assert(trial.manual == 1);
	assert(trial.restore == (scenario == REFUSED ? 0u : scenario == RETRY ? 2u : 1u));
	if (scenario == SUCCESS || scenario == MISSED || scenario == RETRY)
		assert(measured && at_field_exposure(&actual));
	else
		assert(!measured);
}

/* Boxed structures are copied on assignment. Mirror a fresh property read. */
static gboolean snapshot(GstBuffer *buffer, GstStructure *state,
			 GstStructure *result, GstStructure *values, struct exposure *out)
{
	gst_structure_set(result, "metadata", GST_TYPE_STRUCTURE, values, NULL);
	gst_structure_set(state, "result", GST_TYPE_STRUCTURE, result, NULL);
	return read_exposure(buffer, state, 82, out);
}

/* Match the pipewiresrc camera-state property and the SPA header sequence. */
int main(void)
{
	gst_init(NULL, NULL);
	GstBuffer *buffer = gst_buffer_new();
	GstStructure *state = gst_structure_new("pipewire-camera-state",
		"target-serial", G_TYPE_UINT64, (guint64)82,
		"selection-generation", G_TYPE_UINT64, (guint64)1, NULL);
	GstStructure *result = gst_structure_new("camera-metadata",
		"active", G_TYPE_BOOLEAN, TRUE, "valid", G_TYPE_BOOLEAN, TRUE,
		"stream-generation", G_TYPE_UINT64, (guint64)2, "frame", G_TYPE_UINT, 120u, NULL);
	GstStructure *values = gst_structure_new("metadata", "ExposureTime", G_TYPE_INT, 20000,
		"SensorTimestamp", G_TYPE_INT64, (gint64)987654321, NULL);
	struct exposure measured;

	GST_BUFFER_OFFSET(buffer) = 120;
	assert(!read_exposure(buffer, NULL, 82, &measured));
	assert(!read_exposure(buffer, state, 82, &measured));
	gst_structure_set(state, "result", G_TYPE_STRING, "wrong", NULL);
	assert(!read_exposure(buffer, state, 82, &measured));
	gst_structure_set(state, "result", GST_TYPE_STRUCTURE, result, NULL);
	assert(!read_exposure(buffer, state, 82, &measured));

#define READ() snapshot(buffer, state, result, values, &measured)
	assert(!READ());
	gst_structure_set(values, "AnalogueGain", G_TYPE_DOUBLE, 2.5, NULL);
	assert(!READ());
	const gfloat invalid[] = { 0.0f, -1.0f, NAN, INFINITY };
	for (guint i = 0; i < G_N_ELEMENTS(invalid); i++) {
		gst_structure_set(values, "AnalogueGain", G_TYPE_FLOAT, invalid[i], NULL);
		assert(!READ());
	}
	gst_structure_set(values, "AnalogueGain", G_TYPE_FLOAT, 2.5, NULL);
	assert(READ());
	assert(measured.time_us == 20000 && measured.gain == 2.5f);
	assert(print_exposure(&measured));
	assert(!at_field_exposure(&measured));
	assert(!same_request(&measured, &measured, 0));
	struct exposure before = measured;
	gst_structure_set(result, "cookie", G_TYPE_UINT64, (guint64)17, NULL);
	gst_structure_set(values, "ExposureTime", G_TYPE_INT, 16664, "AnalogueGain",
			  G_TYPE_FLOAT, 4.98, NULL);
	assert(READ() && at_field_exposure(&measured));
	assert(same_request(&measured, &before, 17));
	assert(!same_request(&measured, &before, 19));
	measured.stream++;
	assert(!same_request(&measured, &before, 17));
	measured = before;
	measured.selection++;
	measured.cookie = 17;
	assert(!same_request(&measured, &before, 17));
	g_autoptr(GstStructure) locked = field_controls(FALSE);
	g_autoptr(GstStructure) automatic = field_controls(TRUE);
	gboolean ae;
	gint time;
	gfloat gain;
	assert(gst_structure_n_fields(locked) == 3 &&
	       gst_structure_get(locked, "AeEnable", G_TYPE_BOOLEAN, &ae,
			         "ExposureTime", G_TYPE_INT, &time,
			         "AnalogueGain", G_TYPE_FLOAT, &gain, NULL));
	assert(!ae && time == 16667 && gain == 5.0f);
	assert(gst_structure_n_fields(automatic) == 1 &&
	       gst_structure_get_boolean(automatic, "AeEnable", &ae) && ae);
	assert(!read_exposure(buffer, state, 83, &measured));
	GST_BUFFER_OFFSET(buffer) = 119;
	assert(!READ());
	GST_BUFFER_OFFSET(buffer) = 121;
	assert(!READ());
	GST_BUFFER_OFFSET(buffer) = ((guint64)1 << 32) + 120;
	assert(!READ());
	GST_BUFFER_OFFSET(buffer) = 120;
	gst_structure_set(values, "ExposureTime", G_TYPE_UINT, 20000u, NULL);
	assert(!READ());
	gst_structure_set(values, "ExposureTime", G_TYPE_INT, 0, NULL);
	assert(!READ());
	gst_structure_set(values, "ExposureTime", G_TYPE_INT, 20000, NULL);
	gst_structure_set(result, "active", G_TYPE_BOOLEAN, FALSE, NULL);
	assert(!READ());
	gst_structure_set(result, "active", G_TYPE_BOOLEAN, TRUE, "valid", G_TYPE_BOOLEAN, FALSE, NULL);
	assert(!READ());
	gst_structure_set(result, "valid", G_TYPE_BOOLEAN, TRUE, "stream-generation",
			  G_TYPE_UINT64, (guint64)0, NULL);
	assert(!READ());
	gst_structure_set(result, "stream-generation", G_TYPE_UINT64, (guint64)2, NULL);
	gst_structure_set(state, "selection-generation", G_TYPE_UINT64, (guint64)0, NULL);
	assert(!READ());
#undef READ
	gst_structure_free(values);
	gst_structure_free(result);
	gst_structure_free(state);
	gst_buffer_unref(buffer);
	for (enum scenario scenario = SUCCESS; scenario <= WRONG_STREAM; scenario++)
		check_stream(scenario);
	return 0;
}
