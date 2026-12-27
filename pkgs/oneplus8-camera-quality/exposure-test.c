/* SPDX-License-Identifier: MIT */
#include <assert.h>
#include <math.h>

#include "exposure.h"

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
	return 0;
}
