/* SPDX-License-Identifier: MIT */
#include <gst/app/gstappsink.h>
#include <gst/video/video.h>
#include <locale.h>
#include <stdio.h>
#include <string.h>

#include "exposure.h"

/* Print coarse statistics only. No images are written or returned. */
static gboolean summarize(GstSample *sample)
{
	GstVideoInfo info;
	GstVideoFrame frame;
	gboolean first = TRUE;

	if (!gst_video_info_from_caps(&info, gst_sample_get_caps(sample)) ||
	    GST_VIDEO_INFO_FORMAT(&info) != GST_VIDEO_FORMAT_BGRx ||
	    !gst_video_frame_map(&frame, &info, gst_sample_get_buffer(sample), GST_MAP_READ))
		return FALSE;

	printf("{\"width\":%u,\"height\":%u,\"tiles\":[", info.width, info.height);
	for (guint row = 0; row < 8; row++) {
		for (guint col = 0; col < 12; col++) {
			guint64 sum[3] = { 0 }, clean[3] = { 0 };
			guint count = 0, clipped = 0;
			guint x0 = col * info.width / 12, x1 = (col + 1) * info.width / 12;
			guint y0 = row * info.height / 8, y1 = (row + 1) * info.height / 8;

			for (guint y = y0; y < y1; y += 4) {
				const guint8 *line = (const guint8 *)GST_VIDEO_FRAME_PLANE_DATA(&frame, 0) +
					(gsize)y * GST_VIDEO_FRAME_PLANE_STRIDE(&frame, 0);
				for (guint x = x0; x < x1; x += 4) {
					const guint8 *p = line + x * 4;
					gboolean clip = p[0] >= 250 || p[1] >= 250 || p[2] >= 250;

					for (guint c = 0; c < 3; c++) {
						sum[c] += p[2 - c];
						if (!clip)
							clean[c] += p[2 - c];
					}
					count++;
					clipped += clip;
				}
			}
			printf("%s{\"row\":%u,\"col\":%u,\"count\":%u,\"rgb\":[%.3f,%.3f,%.3f],"
			       "\"clipped_fraction\":%.5f,\"unclipped_rgb\":", first ? "" : ",",
			       row, col, count, (double)sum[0] / count, (double)sum[1] / count,
			       (double)sum[2] / count, (double)clipped / count);
			if (clipped == count)
				printf("null}");
			else
				printf("[%.3f,%.3f,%.3f]}", (double)clean[0] / (count - clipped),
				       (double)clean[1] / (count - clipped), (double)clean[2] / (count - clipped));
			first = FALSE;
		}
	}
	printf("]}\n");
	gst_video_frame_unmap(&frame);
	return fflush(stdout) == 0 && !ferror(stdout);
}

int main(int argc, char **argv)
{
	GError *error = NULL;
	GstElement *pipeline, *source, *sink;
	GstSample *last = NULL;
	const char *node;
	guint64 target = 0;
	struct exposure measured = { 0 };
	gboolean ok = FALSE;

	gst_init(&argc, &argv);
	/* Keep decimal points in both JSON records regardless of user locale. */
	setlocale(LC_NUMERIC, "C");
	if (argc == 2 && argv[1][0] != '-') {
		node = argv[1];
	} else if (argc == 3 && !strcmp(argv[1], "--exposure") &&
		   g_ascii_string_to_unsigned(argv[2], 10, 1, G_MAXUINT64, &target, NULL)) {
		node = argv[2];
	} else {
		fprintf(stderr, "Usage: %s [--exposure] PIPEWIRE_CAMERA_NODE\n", argv[0]);
		return 2;
	}
	pipeline = gst_parse_launch("pipewiresrc name=camera ! "
		"video/x-raw,format=BGRx,width=3992,height=3000 ! "
		"appsink name=statistics sync=false max-buffers=1 drop=true enable-last-sample=false", &error);
	if (!pipeline || error) {
		fprintf(stderr, "Pipeline: %s\n", error ? error->message : "unavailable");
		g_clear_error(&error);
		if (pipeline)
			gst_object_unref(pipeline);
		return 1;
	}
	source = gst_bin_get_by_name(GST_BIN(pipeline), "camera");
	sink = gst_bin_get_by_name(GST_BIN(pipeline), "statistics");
	if (target) {
		GParamSpec *spec = g_object_class_find_property(G_OBJECT_GET_CLASS(source), "camera-state");
		if (!spec || !(spec->flags & G_PARAM_READABLE) ||
		    G_PARAM_SPEC_VALUE_TYPE(spec) != GST_TYPE_STRUCTURE) {
			fprintf(stderr, "Exposure requires pipewiresrc with camera-state\n");
			goto out;
		}
	}
	g_object_set(source, "target-object", node, NULL);
	if (gst_element_set_state(pipeline, GST_STATE_PLAYING) == GST_STATE_CHANGE_FAILURE)
		goto out;

	/* Allow exposure and white balance to settle before measuring one frame. */
	for (guint n = 0; n < 120; n++) {
		GstSample *sample = gst_app_sink_try_pull_sample(GST_APP_SINK(sink), 2 * GST_SECOND);
		if (!sample)
			goto out;
		if (last)
			gst_sample_unref(last);
		last = sample;
	}
	if (target) {
		/* The result may follow its buffer on the PipeWire main loop. */
		gboolean found = FALSE;
		for (guint i = 0; i < 16 && !found; i++) {
			if (i)
				g_usleep(2000);
			g_autoptr(GstStructure) state = NULL;
			g_object_get(source, "camera-state", &state, NULL);
			found = read_exposure(gst_sample_get_buffer(last), state, target, &measured);
		}
		if (!found) {
			fprintf(stderr, "No matching exposure for the measured frame\n");
			goto out;
		}
	}
	ok = summarize(last) && (!target || print_exposure(&measured));
out:
	if (last)
		gst_sample_unref(last);
	gst_element_set_state(pipeline, GST_STATE_NULL);
	gst_object_unref(sink);
	gst_object_unref(source);
	gst_object_unref(pipeline);
	return ok ? 0 : 1;
}
