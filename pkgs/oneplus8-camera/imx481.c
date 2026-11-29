// SPDX-License-Identifier: GPL-2.0-only
/* OnePlus 8 Ofilm ultrawide, one native four-lane D-PHY readout. */
#include <linux/clk.h>
#include <linux/delay.h>
#include <linux/gpio/consumer.h>
#include <linux/i2c.h>
#include <linux/module.h>
#include <linux/pm_runtime.h>
#include <linux/regulator/consumer.h>
#include <media/v4l2-cci.h>
#include <media/v4l2-ctrls.h>
#include <media/v4l2-fwnode.h>
#include <media/v4l2-subdev.h>

#define WIDTH	4656
#define HEIGHT	3496
#define LLP	5120
#define FLL	3566
#define PIXEL_RATE	550400000
#define MODE_SELECT	CCI_REG8(0x0100)

static const s64 link_freq[] = { 659200000 };
static const struct cci_reg_sequence full_mode[] = {
#include "imx481-mode.inc"
};

enum { BOB, VDIG, VIO, NUM_SUPPLIES };

struct imx481 {
	struct v4l2_subdev sd;
	struct media_pad pad;
	struct v4l2_ctrl_handler ctrls;
	struct regmap *regs;
	struct clk *mclk;
	struct gpio_desc *reset, *vana, *vaf;
	struct regulator_bulk_data supplies[NUM_SUPPLIES];
	bool voted[NUM_SUPPLIES];
};

static struct imx481 *to_imx481(struct v4l2_subdev *sd)
{
	return container_of(sd, struct imx481, sd);
}

static void release_supplies(struct imx481 *s)
{
	int i, ret;

	gpiod_set_value_cansleep(s->vaf, 0);
	for (i = NUM_SUPPLIES - 1; i >= 0; i--) {
		if (!s->voted[i])
			continue;
		ret = regulator_disable(s->supplies[i].consumer);
		if (ret)
			dev_err(s->sd.dev, "Cannot release %s: %d\n",
				s->supplies[i].supply, ret);
		else
			s->voted[i] = false;
	}
	gpiod_set_value_cansleep(s->vana, 0);
}

static int imx481_resume(struct device *dev)
{
	struct imx481 *s = to_imx481(dev_get_drvdata(dev));
	unsigned int i;
	int ret;

	for (i = 0; i < NUM_SUPPLIES; i++) {
		/* A failed disable can leave a shared rail vote outstanding. */
		if (!s->voted[i]) {
			ret = regulator_enable(s->supplies[i].consumer);
			if (ret)
				goto unwind;
			s->voted[i] = true;
		}
		if (i == BOB) {
			gpiod_set_value_cansleep(s->vana, 1);
			usleep_range(1000, 1500);
			gpiod_set_value_cansleep(s->vaf, 1);
		}
		usleep_range(1000, 1500);
	}
	ret = clk_prepare_enable(s->mclk);
	if (ret)
		goto unwind;
	usleep_range(1000, 1500);
	gpiod_set_value_cansleep(s->reset, 0);
	usleep_range(1000, 1500);
	return 0;
unwind:
	release_supplies(s);
	return ret;
}

static int imx481_suspend(struct device *dev)
{
	struct imx481 *s = to_imx481(dev_get_drvdata(dev));

	gpiod_set_value_cansleep(s->reset, 1);
	usleep_range(1000, 1500);
	clk_disable_unprepare(s->mclk);
	usleep_range(1000, 1500);
	release_supplies(s);
	return 0;
}

static int imx481_set_ctrl(struct v4l2_ctrl *ctrl)
{
	struct imx481 *s = container_of(ctrl->handler, struct imx481, ctrls);
	u32 reg;
	int ret;

	switch (ctrl->id) {
	case V4L2_CID_EXPOSURE:
		reg = CCI_REG16(0x0202);
		break;
	case V4L2_CID_ANALOGUE_GAIN:
		reg = CCI_REG16(0x0204);
		break;
	default:
		return -EINVAL;
	}
	ret = pm_runtime_get_if_in_use(s->sd.dev);
	if (ret <= 0)
		return ret;
	ret = cci_write(s->regs, CCI_REG8(0x0104), 1, NULL);
	if (!ret) {
		int release;

		ret = cci_write(s->regs, reg, ctrl->val, NULL);
		release = cci_write(s->regs, CCI_REG8(0x0104), 0, NULL);
		if (!ret)
			ret = release;
	}
	pm_runtime_put(s->sd.dev);
	return ret;
}

static const struct v4l2_ctrl_ops ctrl_ops = {
	.s_ctrl = imx481_set_ctrl,
};

static int imx481_start(struct v4l2_subdev *sd, struct v4l2_subdev_state *state,
			u32 pad, u64 streams_mask)
{
	struct imx481 *s = to_imx481(sd);
	int ret;

	ret = pm_runtime_resume_and_get(sd->dev);
	if (ret < 0)
		return ret;
	ret = cci_multi_reg_write(s->regs, full_mode, ARRAY_SIZE(full_mode), NULL);
	if (!ret)
		ret = v4l2_ctrl_handler_setup(&s->ctrls);
	if (!ret)
		ret = cci_write(s->regs, MODE_SELECT, 1, NULL);
	if (ret)
		pm_runtime_put_sync_suspend(sd->dev);
	return ret;
}

static int imx481_stop(struct v4l2_subdev *sd, struct v4l2_subdev_state *state,
		       u32 pad, u64 streams_mask)
{
	int ret = cci_write(to_imx481(sd)->regs, MODE_SELECT, 0, NULL);

	/* Reset and power down even if the standby transaction failed. */
	pm_runtime_put_sync_suspend(sd->dev);
	if (ret)
		dev_warn(sd->dev, "Standby write failed before reset: %d\n", ret);
	return 0;
}

static const struct v4l2_mbus_framefmt format = {
	.code = MEDIA_BUS_FMT_SRGGB10_1X10,
	.width = WIDTH,
	.height = HEIGHT,
	.field = V4L2_FIELD_NONE,
	.colorspace = V4L2_COLORSPACE_RAW,
	.quantization = V4L2_QUANTIZATION_FULL_RANGE,
	.xfer_func = V4L2_XFER_FUNC_NONE,
};

static int imx481_init_state(struct v4l2_subdev *sd, struct v4l2_subdev_state *state)
{
	struct v4l2_fract *interval = v4l2_subdev_state_get_interval(state, 0);

	*v4l2_subdev_state_get_format(state, 0) = format;
	interval->numerator = LLP * FLL;
	interval->denominator = PIXEL_RATE;
	return 0;
}

static int imx481_set_fmt(struct v4l2_subdev *sd, struct v4l2_subdev_state *state,
			  struct v4l2_subdev_format *fmt)
{
	fmt->format = format;
	return 0;
}

static int imx481_enum_code(struct v4l2_subdev *sd, struct v4l2_subdev_state *state,
			    struct v4l2_subdev_mbus_code_enum *code)
{
	if (code->index)
		return -EINVAL;
	code->code = format.code;
	return 0;
}

static int imx481_enum_size(struct v4l2_subdev *sd, struct v4l2_subdev_state *state,
			    struct v4l2_subdev_frame_size_enum *size)
{
	if (size->index || size->code != format.code)
		return -EINVAL;
	size->min_width = size->max_width = WIDTH;
	size->min_height = size->max_height = HEIGHT;
	return 0;
}

static int imx481_get_selection(struct v4l2_subdev *sd, struct v4l2_subdev_state *state,
				struct v4l2_subdev_selection *sel)
{
	switch (sel->target) {
	case V4L2_SEL_TGT_NATIVE_SIZE:
	case V4L2_SEL_TGT_CROP:
	case V4L2_SEL_TGT_CROP_DEFAULT:
	case V4L2_SEL_TGT_CROP_BOUNDS:
		sel->r = (struct v4l2_rect){ 0, 0, WIDTH, HEIGHT };
		return 0;
	default:
		return -EINVAL;
	}
}

static const struct v4l2_subdev_internal_ops internal_ops = {
	.init_state = imx481_init_state,
};
static const struct v4l2_subdev_video_ops video_ops = {
	.s_stream = v4l2_subdev_s_stream_helper,
};
static const struct v4l2_subdev_pad_ops pad_ops = {
	.enum_mbus_code = imx481_enum_code,
	.enum_frame_size = imx481_enum_size,
	.get_fmt = v4l2_subdev_get_fmt,
	.set_fmt = imx481_set_fmt,
	.get_selection = imx481_get_selection,
	.get_frame_interval = v4l2_subdev_get_frame_interval,
	.enable_streams = imx481_start,
	.disable_streams = imx481_stop,
};
static const struct v4l2_subdev_ops subdev_ops = {
	.video = &video_ops,
	.pad = &pad_ops,
};

static int imx481_controls(struct imx481 *s)
{
	struct v4l2_fwnode_device_properties props;
	struct v4l2_ctrl_handler *h = &s->ctrls;
	struct v4l2_ctrl *link, *hblank, *vblank;
	int ret;

	ret = v4l2_fwnode_device_parse(s->sd.dev, &props);
	if (ret)
		return ret;
	v4l2_ctrl_handler_init(h, 8);
	link = v4l2_ctrl_new_int_menu(h, NULL, V4L2_CID_LINK_FREQ, 0, 0, link_freq);
	if (link)
		link->flags |= V4L2_CTRL_FLAG_READ_ONLY;
	v4l2_ctrl_new_std(h, NULL, V4L2_CID_PIXEL_RATE, PIXEL_RATE, PIXEL_RATE, 1, PIXEL_RATE);
	hblank = v4l2_ctrl_new_std(h, NULL, V4L2_CID_HBLANK, LLP - WIDTH, LLP - WIDTH, 1, LLP - WIDTH);
	vblank = v4l2_ctrl_new_std(h, NULL, V4L2_CID_VBLANK, FLL - HEIGHT, FLL - HEIGHT, 1, FLL - HEIGHT);
	if (hblank)
		hblank->flags |= V4L2_CTRL_FLAG_READ_ONLY;
	if (vblank)
		vblank->flags |= V4L2_CTRL_FLAG_READ_ONLY;
	v4l2_ctrl_new_std(h, &ctrl_ops, V4L2_CID_EXPOSURE, 4, FLL - 18, 1, FLL - 18);
	v4l2_ctrl_new_std(h, &ctrl_ops, V4L2_CID_ANALOGUE_GAIN, 0, 960, 1, 0);
	ret = v4l2_ctrl_new_fwnode_properties(h, NULL, &props);
	return ret ?: h->error;
}

static int imx481_resources(struct imx481 *s)
{
	struct device *dev = s->sd.dev;
	struct v4l2_fwnode_endpoint ep = { .bus_type = V4L2_MBUS_CSI2_DPHY };
	struct fwnode_handle *node;
	int ret;

	node = fwnode_graph_get_next_endpoint(dev_fwnode(dev), NULL);
	if (!node)
		return -EINVAL;
	ret = v4l2_fwnode_endpoint_alloc_parse(node, &ep);
	fwnode_handle_put(node);
	if (ret)
		return ret;
	if (ep.bus.mipi_csi2.num_data_lanes != 4 || ep.nr_of_link_frequencies != 1 ||
	    ep.link_frequencies[0] != link_freq[0])
		ret = -EINVAL;
	v4l2_fwnode_endpoint_free(&ep);
	if (ret)
		return ret;

	s->mclk = devm_clk_get(dev, NULL);
	if (IS_ERR(s->mclk))
		return PTR_ERR(s->mclk);
	if (clk_get_rate(s->mclk) != 19200000)
		return -EINVAL;
	s->reset = devm_gpiod_get(dev, "reset", GPIOD_OUT_HIGH);
	if (IS_ERR(s->reset))
		return PTR_ERR(s->reset);
	s->vana = devm_gpiod_get(dev, "vana", GPIOD_OUT_LOW);
	if (IS_ERR(s->vana))
		return PTR_ERR(s->vana);
	s->vaf = devm_gpiod_get(dev, "vaf", GPIOD_OUT_LOW);
	if (IS_ERR(s->vaf))
		return PTR_ERR(s->vaf);
	s->supplies[BOB] = (struct regulator_bulk_data){ .supply = "bob", .init_load_uA = 250000 };
	s->supplies[VDIG] = (struct regulator_bulk_data){ .supply = "vdig", .init_load_uA = 600000 };
	s->supplies[VIO].supply = "vio";
	return devm_regulator_bulk_get(dev, NUM_SUPPLIES, s->supplies);
}

static int imx481_probe(struct i2c_client *client)
{
	struct device *dev = &client->dev;
	struct imx481 *s;
	u64 id;
	int ret;

	s = devm_kzalloc(dev, sizeof(*s), GFP_KERNEL);
	if (!s)
		return -ENOMEM;
	v4l2_i2c_subdev_init(&s->sd, client, &subdev_ops);
	s->regs = devm_cci_regmap_init_i2c(client, 16);
	if (IS_ERR(s->regs))
		return PTR_ERR(s->regs);
	ret = imx481_resources(s);
	if (ret)
		return dev_err_probe(dev, ret, "Invalid IMX481 resources\n");
	pm_runtime_enable(dev);
	ret = pm_runtime_resume_and_get(dev);
	if (ret < 0)
		goto disable_pm;
	ret = cci_read(s->regs, CCI_REG16(0x0016), &id, NULL);
	pm_runtime_put_sync_suspend(dev);
	if (!ret && id != 0x0481)
		ret = -ENODEV;
	if (ret)
		goto disable_pm;

	s->sd.flags |= V4L2_SUBDEV_FL_HAS_DEVNODE;
	s->sd.entity.function = MEDIA_ENT_F_CAM_SENSOR;
	s->sd.internal_ops = &internal_ops;
	s->pad.flags = MEDIA_PAD_FL_SOURCE;
	ret = imx481_controls(s);
	if (ret)
		goto free_ctrls;
	s->sd.ctrl_handler = &s->ctrls;
	ret = media_entity_pads_init(&s->sd.entity, 1, &s->pad);
	if (ret)
		goto free_ctrls;
	ret = v4l2_subdev_init_finalize(&s->sd);
	if (ret)
		goto clean_entity;
	ret = v4l2_async_register_subdev_sensor(&s->sd);
	if (!ret)
		return 0;
	v4l2_subdev_cleanup(&s->sd);
clean_entity:
	media_entity_cleanup(&s->sd.entity);
free_ctrls:
	v4l2_ctrl_handler_free(&s->ctrls);
disable_pm:
	pm_runtime_disable(dev);
	release_supplies(s);
	return dev_err_probe(dev, ret, "Cannot register IMX481\n");
}

static void imx481_remove(struct i2c_client *client)
{
	struct v4l2_subdev *sd = i2c_get_clientdata(client);

	v4l2_async_unregister_subdev(sd);
	v4l2_subdev_cleanup(sd);
	media_entity_cleanup(&sd->entity);
	v4l2_ctrl_handler_free(sd->ctrl_handler);
	pm_runtime_disable(sd->dev);
	if (!pm_runtime_status_suspended(sd->dev))
		imx481_suspend(sd->dev);
	release_supplies(to_imx481(sd));
	pm_runtime_set_suspended(sd->dev);
}

static const struct dev_pm_ops pm_ops = {
	RUNTIME_PM_OPS(imx481_suspend, imx481_resume, NULL)
};
static const struct of_device_id of_ids[] = {
	{ .compatible = "oneplus,instantnoodle-imx481" },
	{ }
};
MODULE_DEVICE_TABLE(of, of_ids);
static struct i2c_driver imx481_driver = {
	.driver = { .name = "imx481", .of_match_table = of_ids, .pm = pm_ptr(&pm_ops) },
	.probe = imx481_probe,
	.remove = imx481_remove,
};
module_i2c_driver(imx481_driver);

MODULE_DESCRIPTION("OnePlus 8 Ofilm IMX481 native ultrawide sensor");
MODULE_LICENSE("GPL");
