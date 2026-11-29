/* SPDX-License-Identifier: GPL-2.0-only */
/* Fixed-size contracts used by the private camera relays. A zero maximum
 * disables that resolution. Keep the ordinary 30 Hz interval in 60 Hz modes. */
struct phone_format {
	unsigned int width, height, max_fps;
};
static const struct phone_format phone_formats[] = {
	{1280, 960, 15},
	{1920, 1080, PHONE_FHD_FPS},
	{3840, 2160, PHONE_UHD_FPS},
#if PHONE_REAR_STILL
	{3992, 3000, 15},
#endif
};

static const struct phone_format front_formats[] = {
	{640, 480, 15},
	{1280, 960, 15},
	{1920, 1080, 30},
	{2320, 1748, 30},
};

static const struct phone_format *phone_format_index(int front, unsigned int index)
{
	unsigned int i;
	if (front)
		return index < sizeof(front_formats) / sizeof(front_formats[0]) ? &front_formats[index] : 0;
	for (i = 0; i < sizeof(phone_formats) / sizeof(phone_formats[0]); ++i)
		if (phone_formats[i].max_fps && index-- == 0)
			return &phone_formats[i];
	return 0;
}

static const struct phone_format *phone_format_size(int front, unsigned int width, unsigned int height)
{
	unsigned int i;
	const struct phone_format *mode;
	for (i = 0; (mode = phone_format_index(front, i)); ++i)
		if (mode->width == width && mode->height == height)
			return mode;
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
