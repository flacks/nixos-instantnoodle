/* SPDX-License-Identifier: MIT */
#define _POSIX_C_SOURCE 200809L
#include <gst/app/gstappsink.h>
#include <gst/video/video.h>
#include <signal.h>
#include <stdio.h>

#include "flash.h"

static volatile sig_atomic_t cancelled;

static void cancel(int signal)
{
	(void)signal;
	cancelled = 1;
}

/* Coarse processed-pixel statistics only; no image pixels leave this process. */
static gboolean summarize(GstSample *sample, gint64 elapsed)
{
	GstVideoInfo info;
	GstVideoFrame frame;
	GstBuffer *buffer = gst_sample_get_buffer(sample);
	guint64 total[3] = { 0 };
	guint count = 0;

	if (!gst_video_info_from_caps(&info, gst_sample_get_caps(sample)) ||
	    GST_VIDEO_INFO_FORMAT(&info) != GST_VIDEO_FORMAT_BGRx ||
	    !gst_video_frame_map(&frame, &info, buffer, GST_MAP_READ))
		return FALSE;
	for (gint y = 0; y < info.height; y += 32) {
		const guint8 *line = (const guint8 *)GST_VIDEO_FRAME_PLANE_DATA(&frame, 0) +
			(gsize)y * GST_VIDEO_FRAME_PLANE_STRIDE(&frame, 0);
		for (gint x = 0; x < info.width; x += 32) {
			const guint8 *pixel = line + x * 4;

			for (guint c = 0; c < 3; c++)
				total[c] += pixel[2 - c];
			count++;
		}
	}
	printf("{\"elapsed_us\":%" G_GINT64_FORMAT ",\"pts_ns\":%" G_GUINT64_FORMAT
	       ",\"frame\":%" G_GUINT64_FORMAT ",\"rgb\":[%.3f,%.3f,%.3f]}\n",
	       elapsed, GST_BUFFER_PTS(buffer), GST_BUFFER_OFFSET(buffer),
	       (double)total[0] / count, (double)total[1] / count, (double)total[2] / count);
	gst_video_frame_unmap(&frame);
	return TRUE;
}

int main(int argc, char **argv)
{
	GError *error = NULL;
	GstElement *pipeline = NULL, *source = NULL, *sink = NULL;
	struct camera_flash flash = { .fd = -1 };
	gint64 deadline, began = 0;
	guint baseline = 0, measured = 0;
	int result = 1;
	struct sigaction action = { .sa_handler = cancel };

	gst_init(&argc, &argv);
	if (argc != 3) {
		fprintf(stderr, "Usage: %s PIPEWIRE_CAMERA_NODE V4L2_FLASH_SUBDEVICE\n", argv[0]);
		return 2;
	}
	sigemptyset(&action.sa_mask);
	sigaction(SIGINT, &action, NULL);
	sigaction(SIGTERM, &action, NULL);
	setvbuf(stdout, NULL, _IOLBF, 0);
	if (camera_flash_open(&flash, argv[2]) < 0 ||
	    camera_flash_prepare(&flash, 100000, 500000) < 0) {
		perror("Acquire and prepare flash");
		goto out;
	}
	pipeline = gst_parse_launch("pipewiresrc name=camera ! "
		"video/x-raw,format=BGRx,width=3992,height=3000 ! "
		"appsink name=statistics sync=false max-buffers=1 drop=true enable-last-sample=false", &error);
	if (!pipeline || error) {
		fprintf(stderr, "Pipeline: %s\n", error ? error->message : "unavailable");
		g_clear_error(&error);
		goto out;
	}
	source = gst_bin_get_by_name(GST_BIN(pipeline), "camera");
	sink = gst_bin_get_by_name(GST_BIN(pipeline), "statistics");
	g_object_set(source, "target-object", argv[1], NULL);
	if (gst_element_set_state(pipeline, GST_STATE_PLAYING) == GST_STATE_CHANGE_FAILURE)
		goto out;
	deadline = g_get_monotonic_time() + 10 * G_USEC_PER_SEC;
	while (!cancelled && g_get_monotonic_time() < deadline) {
		GstSample *sample = gst_app_sink_try_pull_sample(GST_APP_SINK(sink), 100 * GST_MSECOND);

		if (!sample)
			continue;
		if (!began && ++baseline == 60) {
			/* This sample predates illumination; never count it as a lit frame. */
			if (!summarize(sample, -1)) {
				gst_sample_unref(sample);
				goto out;
			}
			began = g_get_monotonic_time();
			deadline = began + 2500000;
			if (camera_flash_start(&flash) < 0) {
				perror("Start software strobe");
				gst_sample_unref(sample);
				goto out;
			}
			puts("{\"event\":\"strobe\",\"current_ua\":100000,\"timeout_us\":500000}");
			gst_sample_unref(sample);
			continue;
		}
		if (baseline >= 45) {
			gint64 elapsed = began ? g_get_monotonic_time() - began : -1;

			if (!summarize(sample, elapsed)) {
				gst_sample_unref(sample);
				goto out;
			}
			if (began)
				measured++;
		}
		gst_sample_unref(sample);
	}
	/* The timed light must have ended before this explicit software cleanup.
	 * Cached V4L2 strobe_status is not evidence of the physical cutoff. */
	result = began && measured >= 20 && !cancelled ? 0 : 1;
out:
	if (camera_flash_close(&flash) < 0) {
		perror("Flash OFF and limit restoration");
		result = 1;
	}
	if (pipeline) {
		gst_element_set_state(pipeline, GST_STATE_NULL);
		if (gst_element_get_state(pipeline, NULL, NULL, 5 * GST_SECOND) != GST_STATE_CHANGE_SUCCESS)
			result = 1;
	}
	g_clear_object(&sink);
	g_clear_object(&source);
	g_clear_object(&pipeline);
	printf("{\"event\":\"cleanup\",\"success\":%s,\"measured_frames\":%u}\n",
	       result == 0 ? "true" : "false", measured);
	return result;
}
