/* SPDX-License-Identifier: MIT */
#pragma once
#include <gst/gst.h>
#include <math.h>
#include <stdio.h>

struct exposure {
	gint time_us;
	gfloat gain;
};

static const GstStructure *nested(const GstStructure *parent, const char *key)
{
	const GValue *v = parent ? gst_structure_get_value(parent, key) : NULL;
	return v && GST_VALUE_HOLDS_STRUCTURE(v) ? gst_value_get_structure(v) : NULL;
}

/* camera-state is an asynchronous snapshot. The patched libcamera source
 * uses the same sequence for result.frame and the SPA header that becomes
 * GST_BUFFER_OFFSET. Never associate the latest result by arrival time. */
static gboolean read_exposure(GstBuffer *buffer, const GstStructure *state,
			      guint64 target, struct exposure *out)
{
	const GstStructure *result = nested(state, "result");
	const GstStructure *values = nested(result, "metadata");
	guint64 serial, selection, stream;
	guint frame;
	gboolean active, valid;
	struct exposure e;

	if (!values || !gst_structure_get_uint64(state, "target-serial", &serial) ||
	    !serial || serial != target ||
	    !gst_structure_get_uint64(state, "selection-generation", &selection) || !selection ||
	    !gst_structure_get_uint64(result, "stream-generation", &stream) || !stream ||
	    !gst_structure_get_boolean(result, "active", &active) || !active ||
	    !gst_structure_get_boolean(result, "valid", &valid) || !valid ||
	    !gst_structure_get_uint(result, "frame", &frame) || frame != GST_BUFFER_OFFSET(buffer) ||
	    !gst_structure_get_int(values, "ExposureTime", &e.time_us) || e.time_us <= 0 ||
	    !gst_structure_get(values, "AnalogueGain", G_TYPE_FLOAT, &e.gain, NULL) ||
	    !isfinite(e.gain) || e.gain <= 0)
		return FALSE;
	*out = e;
	return TRUE;
}

static gboolean print_exposure(const struct exposure *e)
{
	return fprintf(stderr, "{\"exposure_us\":%d,\"analogue_gain\":%.9g}\n",
		       e->time_us, e->gain) > 0 && fflush(stderr) == 0 && !ferror(stderr);
}
