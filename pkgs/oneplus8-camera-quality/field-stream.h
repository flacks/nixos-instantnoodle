/* SPDX-License-Identifier: MIT */
#pragma once
#include <signal.h>
#include "exposure.h"

/* The caller owns each sample returned by pull. Only retain the measured
 * frame until we have seen the auto request in a later completed frame. */
struct field_stream {
	GstElement *source, *sink;
	guint64 target;
	volatile sig_atomic_t *cancelled;
	GstSample *(*pull)(const struct field_stream *);
	gboolean (*read)(const struct field_stream *, GstSample *, struct exposure *);
	gboolean (*submit)(GstElement *, const struct exposure *, guint64, gboolean);
};

/* A single asynchronous metadata snapshot can skip a frame. Always retry
 * with a fresh sample and its own metadata, never an adjacent result. */
static GstSample *settled_sample(const struct field_stream *s, struct exposure *e)
{
	for (guint n = 0; n < 132 && !*s->cancelled; n++) {
		GstSample *sample = s->pull(s);
		if (!sample)
			break;
		if (n >= 119 && (!s->target || s->read(s, sample, e)))
			return sample;
		gst_sample_unref(sample);
	}
	return NULL;
}

static gboolean restore_auto(const struct field_stream *s, const struct exposure *initial,
			     guint64 cookie)
{
	/* A transient invalid result can prevent submission. The PipeWire
	 * action checks the original selection and stream on every attempt. */
	for (guint i = 0; i < 4; i++) {
		if (s->submit(s->source, initial, cookie, TRUE)) {
			for (guint n = 0; n < 60; n++) {
				g_autoptr(GstSample) sample = s->pull(s);
				if (!sample)
					return FALSE;
				struct exposure restored;
				if (s->read(s, sample, &restored) &&
				    same_request(&restored, initial, cookie) &&
				    !at_field_exposure(&restored))
					return TRUE;
			}
			return FALSE;
		}
		if (i < 3)
			g_usleep(40000);
	}
	return FALSE;
}

static GstSample *controlled_field(const struct field_stream *s, struct exposure *measured)
{
	const struct exposure initial = *measured;
	guint64 cookie = (guint64)g_get_monotonic_time();
	if (cookie == initial.cookie)
		cookie++;
	if (*s->cancelled || !s->submit(s->source, &initial, cookie, FALSE))
		return NULL;

	GstSample *field = NULL;
	for (guint n = 0; n < 60 && !*s->cancelled; n++) {
		GstSample *sample = s->pull(s);
		if (!sample)
			break;
		if (n >= 30 && s->read(s, sample, measured) &&
		    same_request(measured, &initial, cookie) && at_field_exposure(measured)) {
			field = sample;
			break;
		}
		gst_sample_unref(sample);
	}
	/* No output, including diagnostics, until cleanup has run. */
	if (!restore_auto(s, &initial, cookie + 1)) {
		if (field)
			gst_sample_unref(field);
		fprintf(stderr, "Cannot confirm change back to automatic exposure\n");
		return NULL;
	}
	return field;
}
