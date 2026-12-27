/* SPDX-License-Identifier: MIT */
#pragma once
#include <gst/gst.h>
#include <math.h>
#include <stdio.h>

struct exposure {
	gint time_us;
	gfloat gain;
	guint64 selection, stream, cookie;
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
	struct exposure e = { 0 };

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
	e.selection = selection;
	e.stream = stream;
	gst_structure_get_uint64(result, "cookie", &e.cookie);
	*out = e;
	return TRUE;
}

static gboolean print_exposure(const struct exposure *e)
{
	return fprintf(stderr, "{\"exposure_us\":%d,\"analogue_gain\":%.9g}\n",
		       e->time_us, e->gain) > 0 && fflush(stderr) == 0 && !ferror(stderr);
}

/* Lower than the auto values observed on a clipped target. Account
 * for quantization to whole sensor lines and analogue gain steps. */
#define FIELD_TIME_US 16667
#define FIELD_GAIN 5.0f

static gboolean at_field_exposure(const struct exposure *e)
{
	return ABS(e->time_us - FIELD_TIME_US) <= 50 && fabsf(e->gain - FIELD_GAIN) <= 0.1f;
}

static gboolean same_request(const struct exposure *e, const struct exposure *initial,
			     guint64 cookie)
{
	return cookie && e->cookie == cookie && e->selection == initial->selection &&
	       e->stream == initial->stream;
}

static GstStructure *field_controls(gboolean automatic)
{
	GstStructure *controls = gst_structure_new("controls", "AeEnable", G_TYPE_BOOLEAN,
						  automatic, NULL);
	if (!automatic)
		gst_structure_set(controls, "ExposureTime", G_TYPE_INT, FIELD_TIME_US,
				  "AnalogueGain", G_TYPE_FLOAT, FIELD_GAIN, NULL);
	return controls;
}
