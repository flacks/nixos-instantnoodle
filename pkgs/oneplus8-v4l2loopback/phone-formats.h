/* SPDX-License-Identifier: GPL-2.0-only */
/* Fixed-size contracts used by the qualified rear relay. A zero maximum
 * disables that resolution. Keep the ordinary 30 Hz interval in 60 Hz modes. */
struct phone_format {
	unsigned int width, height, max_fps;
};
static const struct phone_format phone_formats[] = {
	{1280, 960, 15},
	{1920, 1080, PHONE_FHD_FPS},
	{3840, 2160, PHONE_UHD_FPS},
};

static const struct phone_format *phone_format_index(unsigned int index)
{
	unsigned int i;
	for (i = 0; i < sizeof(phone_formats) / sizeof(phone_formats[0]); ++i)
		if (phone_formats[i].max_fps && index-- == 0)
			return &phone_formats[i];
	return 0;
}

static const struct phone_format *phone_format_size(unsigned int width, unsigned int height)
{
	unsigned int i;
	for (i = 0; i < sizeof(phone_formats) / sizeof(phone_formats[0]); ++i)
		if (phone_formats[i].max_fps && phone_formats[i].width == width &&
		    phone_formats[i].height == height)
			return &phone_formats[i];
	return 0;
}

static unsigned int phone_fps(const struct phone_format *mode, unsigned int index)
{
	if (!mode)
		return 0;
	if (!index)
		return mode->max_fps == 15 ? 15 : 30;
	return index == 1 && mode->max_fps == 60 ? 60 : 0;
}
