// SPDX-License-Identifier: GPL-2.0
/*
 * Sony IMX398 (OPPO R11s rear main) - v4l2 subdev driver.
 *
 * Stage 2/3 of the camera port:
 *  - power sequencing from the vendor DT (MCLK0 24 MHz, TLMM gpio48 reset,
 *    gpio50 VANA enable, PM660L gpio4 VDIG enable)
 *  - register tables extracted from the vendor libmmcamera_imx398.so
 *  - v4l2 subdev so CAMSS (qcom-camss) can link csiphy0 -> csid0
 */
#include <linux/clk.h>
#include <linux/delay.h>
#include <linux/gpio/consumer.h>
#include <linux/i2c.h>
#include <linux/io.h>
#include <linux/regulator/consumer.h>
#include <linux/module.h>
#include <linux/of.h>

#include <media/v4l2-ctrls.h>
#include <media/v4l2-device.h>
#include <media/v4l2-subdev.h>

#include "imx398_tables.h"

#define MMCC_BASE	0x0c8c0000
#define MMCC_MCLK0_CBCR	0x3384
#define MMCC_MCLK0_CMD	0x3360
#define MMCC_MCLK0_CFG	0x3364

/* 4608x3456 @ 30fps: 5536 * 3552 * 30 = 589.9 MHz  ->  link freq 472 MHz
 * (CAMSS: pixel_rate = link_freq * bpp / (2 * lanes), RAW10, 4 lanes) */
#define IMX398_LINK_FREQ	472000000ULL
#define IMX398_PIXEL_RATE	(IMX398_LINK_FREQ * 10 / 8)
#define IMX398_WIDTH		4608
#define IMX398_HEIGHT		3456
#define IMX398_MBUS_CODE	MEDIA_BUS_FMT_SGRBG10_1X10

struct r11s_imx398 {
	struct i2c_client *client;
	struct v4l2_subdev sd;
	struct media_pad pad;
	struct v4l2_mbus_framefmt fmt;
	struct v4l2_ctrl_handler ctrl_handler;
	struct v4l2_ctrl *link_freq;
	struct mutex lock;
	struct gpio_desc *reset;
	struct gpio_desc *vana_en;
	struct gpio_desc *vdig_en;
	struct clk *mclk;
	struct regulator *vio;
	struct regulator *vana;
	struct regulator *vdig;
	bool powered;
	bool streaming;
};

static bool reset_invert;
module_param_named(reset_invert, reset_invert, bool, 0644);
MODULE_PARM_DESC(reset_invert, "release reset by driving the line LOW (phys)");

static int mclk_rate = 24000000;
module_param(mclk_rate, int, 0644);
MODULE_PARM_DESC(mclk_rate, "MCLK0 rate in Hz");

static int table_index = 1;
module_param(table_index, int, 0644);
MODULE_PARM_DESC(table_index, "index of the register table to use (0..13)");

static int init_table_index = 0;
module_param(init_table_index, int, 0644);
MODULE_PARM_DESC(init_table_index, "index of the init table applied before the mode table (-1 = none)");

static int extra_seq;
module_param(extra_seq, int, 0644);
MODULE_PARM_DESC(extra_seq, "write vendor small sequences before stream on (1=0x3004/05=1, 2=0x3004/05=0)");

static int mode_w = IMX398_WIDTH;
module_param(mode_w, int, 0644);
MODULE_PARM_DESC(mode_w, "mode width");

static int mode_h = IMX398_HEIGHT;
module_param(mode_h, int, 0644);
MODULE_PARM_DESC(mode_h, "mode height");

static int link_freq_hz = IMX398_LINK_FREQ;
module_param(link_freq_hz, int, 0644);
MODULE_PARM_DESC(link_freq_hz, "MIPI link frequency reported to CAMSS");

static struct tab_ent const *const tabs[] = {
	imx398_tab0,  imx398_tab1,  imx398_tab2,  imx398_tab3,
	imx398_tab4,  imx398_tab5,  imx398_tab6,  imx398_tab7,
	imx398_tab8,  imx398_tab9,  imx398_tab10, imx398_tab11,
	imx398_tab12, imx398_tab13,
};
static const unsigned int tab_sizes[] = {
	ARRAY_SIZE(imx398_tab0),  ARRAY_SIZE(imx398_tab1),
	ARRAY_SIZE(imx398_tab2),  ARRAY_SIZE(imx398_tab3),
	ARRAY_SIZE(imx398_tab4),  ARRAY_SIZE(imx398_tab5),
	ARRAY_SIZE(imx398_tab6),  ARRAY_SIZE(imx398_tab7),
	ARRAY_SIZE(imx398_tab8),  ARRAY_SIZE(imx398_tab9),
	ARRAY_SIZE(imx398_tab10), ARRAY_SIZE(imx398_tab11),
	ARRAY_SIZE(imx398_tab12), ARRAY_SIZE(imx398_tab13),
};

/* ------------------------------------------------------------------ I2C */

static int imx398_read(struct i2c_client *c, u16 reg, u8 *buf, int len)
{
	u8 addr[2] = { reg >> 8, reg & 0xff };
	struct i2c_msg msgs[2] = {
		{ .addr = c->addr, .flags = 0, .len = 2, .buf = addr },
		{ .addr = c->addr, .flags = I2C_M_RD, .len = len, .buf = buf },
	};

	return i2c_transfer(c->adapter, msgs, 2) == 2 ? 0 : -EIO;
}

static int imx398_write(struct i2c_client *c, u16 reg, u8 val)
{
	u8 buf[3] = { reg >> 8, reg & 0xff, val };
	struct i2c_msg msg = { .addr = c->addr, .flags = 0, .len = 3, .buf = buf };

	return i2c_transfer(c->adapter, &msg, 1) == 1 ? 0 : -EIO;
}

/* ----------------------------------------------------------- power/mclk */

static void *mmcc;

static int power_order = -1;
module_param(power_order, int, 0644);
MODULE_PARM_DESC(power_order, "power-up order variant to try (-1 = off, 0..3)");

static int power_retry = 1;
module_param(power_retry, int, 0644);
MODULE_PARM_DESC(power_retry, "power-cycle + bus scan this many times (like vendor's 3 retries)");

static int power_scan;
module_param(power_scan, int, 0644);
MODULE_PARM_DESC(power_scan, "scan the CCI bus for all combos of VANA/VDIG enable and RESET level");

static bool probe_mclk;
module_param(probe_mclk, bool, 0644);
MODULE_PARM_DESC(probe_mclk, "sample the MCLK pad level to check whether the clock toggles");

static bool dump_mclk;
module_param(dump_mclk, bool, 0644);
MODULE_PARM_DESC(dump_mclk, "dump MCLK0 RCG/CBCR registers on power up");

/* sdm660 TLMM: GPIO input level for pin n = readl(base + 0x4 + 0x1000*n), bit0 */
#define TLMM_BASE	0x3100000
#define TLMM_PIN32_IO	(0x4 + 0x1000 * 32)

static void mclk_pad_probe(void)
{
	void *tlmm;
	u32 ones = 0, samples = 2000, i;

	tlmm = ioremap(TLMM_BASE, 0x40000);
	if (!tlmm) {
		pr_err("r11s-imx398: cannot map TLMM\n");
		return;
	}
	for (i = 0; i < samples; i++)
		ones += readl_relaxed(tlmm + TLMM_PIN32_IO) & 1;

	pr_info("r11s-imx398: MCLK pad samples: %u/%u high (%s)\n",
		ones, samples,
		(ones > samples / 10 && ones < samples * 9 / 10) ?
		"TOGGLING -> clock is running" : "static -> NO clock");
	iounmap(tlmm);
}

static void mclk0_branch_enable(void)
{
	u32 v;

	if (!mmcc)
		mmcc = ioremap(MMCC_BASE, 0x40000);
	if (!mmcc)
		return;
	v = readl(mmcc + MMCC_MCLK0_CBCR);
	writel(v | BIT(0), mmcc + MMCC_MCLK0_CBCR);
	udelay(10);

	if (dump_mclk)
		pr_info("r11s-imx398: MCLK0 cmd=0x%08x cfg=0x%08x cbcr=0x%08x\n",
			readl(mmcc + MMCC_MCLK0_CMD),
			readl(mmcc + MMCC_MCLK0_CFG),
			readl(mmcc + MMCC_MCLK0_CBCR));
	if (probe_mclk)
		mclk_pad_probe();
}

static void imx398_power_off(struct r11s_imx398 *s)
{
	if (!s->powered)
		return;
	if (s->mclk)
		clk_disable_unprepare(s->mclk);
	s->powered = false;
}

static void imx398_power_on(struct r11s_imx398 *s)
{
	if (s->powered)
		return;

	/* vendor 电压：vio 1.8V / vana 3.3-3.6V / vdig 1.35V */
	if (s->vio) {
		int r = regulator_set_voltage(s->vio, 1800000, 1800000);

		pr_info("r11s-imx398: vio set 1.8V -> %d (%d uV)\n", r,
			regulator_get_voltage(s->vio));
		regulator_enable(s->vio);
	}
	if (s->vana) {
		int r = regulator_set_voltage(s->vana, 3300000, 3600000);

		pr_info("r11s-imx398: vana set 3.3-3.6V -> %d (%d uV)\n", r,
			regulator_get_voltage(s->vana));
		regulator_enable(s->vana);
	}
	if (s->vdig) {
		int r = regulator_set_voltage(s->vdig, 1340000, 1350000);

		pr_info("r11s-imx398: vdig set 1.34-1.35V -> %d (%d uV)\n", r,
			regulator_get_voltage(s->vdig));
		regulator_enable(s->vdig);
	}
	msleep(5);

	if (s->mclk) {
		clk_set_rate(s->mclk, mclk_rate);
		clk_prepare_enable(s->mclk);
		mclk0_branch_enable();
	}
	if (s->vana_en)
		gpiod_set_value_cansleep(s->vana_en, 1);
	if (s->vdig_en)
		gpiod_set_value_cansleep(s->vdig_en, 1);
	msleep(2);
	if (s->reset) {
		gpiod_set_value_cansleep(s->reset, reset_invert ? 0 : 1);
		msleep(2);
		gpiod_set_value_cansleep(s->reset, reset_invert ? 1 : 0);
	}
	msleep(20);
	s->powered = true;
}

static int imx398_write_table(struct r11s_imx398 *s, int idx)
{
	struct i2c_client *c = s->client;
	const struct tab_ent *t;
	unsigned int n, i, ok = 0;

	if (idx < 0 || idx >= ARRAY_SIZE(tabs))
		return -EINVAL;
	t = tabs[idx];
	n = tab_sizes[idx];

	for (i = 0; i < n; i++)
		if (!imx398_write(c, t[i].r, t[i].v))
			ok++;
	if (ok != n) {
		dev_err(&c->dev, "table %d: only %u/%u writes ok\n", idx, ok, n);
		return -EIO;
	}
	dev_dbg(&c->dev, "table %d: %u writes ok\n", idx, n);
	return 0;
}

static int imx398_apply_table(struct r11s_imx398 *s)
{
	imx398_write(s->client, 0x0100, 0x00);	/* standby */
	msleep(10);

	if (init_table_index >= 0) {
		int ret = imx398_write_table(s, init_table_index);

		if (ret)
			return ret;
		msleep(5);
	}
	return imx398_write_table(s, table_index);
}

/* ---------------------------------------------------------- subdev ops */

static int imx398_s_stream(struct v4l2_subdev *sd, int enable)
{
	struct r11s_imx398 *s = container_of(sd, struct r11s_imx398, sd);
	int ret = 0;

	mutex_lock(&s->lock);
	if (enable && !s->streaming) {
		imx398_power_on(s);
		ret = imx398_apply_table(s);
		if (ret)
			goto out;
		if (extra_seq) {
			imx398_write(s->client, 0x3004, 0x01);
			imx398_write(s->client, 0x3005, extra_seq == 1 ? 0x01 : 0x00);
			msleep(5);
		}
		ret = imx398_write(s->client, 0x0100, 0x01);
		if (ret)
			goto out;
		s->streaming = true;
		{
			u8 v0 = 0, v1 = 0, v2[2] = { 0 }, v3[2] = { 0 };

			imx398_read(s->client, 0x0100, &v0, 1);
			imx398_read(s->client, 0x0114, &v1, 1);
			imx398_read(s->client, 0x0301, v2, 2);
			imx398_read(s->client, 0x0307, v3, 2);
			dev_info(&s->client->dev,
				 "streaming %ux%u: 0x0100=0x%02x 0x0114=0x%02x 0x0301=%*phD 0x0307=%*phD\n",
				 s->fmt.width, s->fmt.height, v0, v1,
				 2, v2, 2, v3);
		}
	} else if (!enable && s->streaming) {
		imx398_write(s->client, 0x0100, 0x00);
		imx398_power_off(s);
		s->streaming = false;
		dev_info(&s->client->dev, "stream off\n");
	}
out:
	mutex_unlock(&s->lock);
	return ret;
}

static int imx398_get_fmt(struct v4l2_subdev *sd,
			  struct v4l2_subdev_state *state,
			  struct v4l2_subdev_format *fmt)
{
	struct r11s_imx398 *s = container_of(sd, struct r11s_imx398, sd);

	mutex_lock(&s->lock);
	if (fmt->which == V4L2_SUBDEV_FORMAT_TRY)
		fmt->format = *v4l2_subdev_state_get_format(state, fmt->pad);
	else
		fmt->format = s->fmt;
	mutex_unlock(&s->lock);
	return 0;
}

static int imx398_set_fmt(struct v4l2_subdev *sd,
			  struct v4l2_subdev_state *state,
			  struct v4l2_subdev_format *fmt)
{
	struct r11s_imx398 *s = container_of(sd, struct r11s_imx398, sd);
	struct v4l2_mbus_framefmt *f;

	mutex_lock(&s->lock);
	if (fmt->which == V4L2_SUBDEV_FORMAT_TRY) {
		f = v4l2_subdev_state_get_format(state, fmt->pad);
		*f = fmt->format;
	} else {
		fmt->format.width = mode_w;
		fmt->format.height = mode_h;
		fmt->format.code = IMX398_MBUS_CODE;
		fmt->format.field = V4L2_FIELD_NONE;
		s->fmt = fmt->format;
		f = &s->fmt;
	}
	fmt->format = *f;
	mutex_unlock(&s->lock);
	return 0;
}

static int imx398_enum_mbus_code(struct v4l2_subdev *sd,
				 struct v4l2_subdev_state *state,
				 struct v4l2_subdev_mbus_code_enum *code)
{
	if (code->index != 0)
		return -EINVAL;
	code->code = IMX398_MBUS_CODE;
	return 0;
}

static int imx398_enum_frame_size(struct v4l2_subdev *sd,
				  struct v4l2_subdev_state *state,
				  struct v4l2_subdev_frame_size_enum *fse)
{
	if (fse->index != 0)
		return -EINVAL;
	fse->min_width = mode_w;
	fse->max_width = mode_w;
	fse->min_height = mode_h;
	fse->max_height = mode_h;
	return 0;
}

static int imx398_get_mbus_config(struct v4l2_subdev *sd, unsigned int pad,
				  struct v4l2_mbus_config *cfg)
{
	int i;

	cfg->type = V4L2_MBUS_CSI2_DPHY;
	cfg->link_freq = link_freq_hz;
	cfg->bus.mipi_csi2.num_data_lanes = 4;
	cfg->bus.mipi_csi2.clock_lane = 0;
	for (i = 0; i < 4; i++)
		cfg->bus.mipi_csi2.data_lanes[i] = i + 1;
	return 0;
}

static const struct v4l2_subdev_video_ops imx398_video_ops = {
	.s_stream = imx398_s_stream,
};

static const struct v4l2_subdev_pad_ops imx398_pad_ops = {
	.enum_mbus_code = imx398_enum_mbus_code,
	.enum_frame_size = imx398_enum_frame_size,
	.get_fmt = imx398_get_fmt,
	.set_fmt = imx398_set_fmt,
	.get_mbus_config = imx398_get_mbus_config,
};

static const struct v4l2_subdev_ops imx398_subdev_ops = {
	.video = &imx398_video_ops,
	.pad = &imx398_pad_ops,
};

/* --------------------------------------------------------------- probe */

static const s64 imx398_link_freq_menu[] = { IMX398_LINK_FREQ };
static const char *const imx398_test_pattern_menu[] = { "disabled" };

static const struct v4l2_ctrl_ops imx398_ctrl_ops = {};

static void bus_scan_all(const char *tag)
{
	int bus, a, found = 0;
	char line[512];
	int len = 0;

	line[0] = 0;
	for (bus = 0; bus < 12; bus++) {
		struct i2c_adapter *adap = i2c_get_adapter(bus);

		if (!adap)
			continue;
		for (a = 0x08; a < 0x78; a++) {
			u8 addr[2] = { 0x00, 0x16 };
			u8 buf[2] = { 0 };
			struct i2c_msg m[2] = {
				{ .addr = a, .flags = 0, .len = 2, .buf = addr },
				{ .addr = a, .flags = I2C_M_RD, .len = 2, .buf = buf },
			};

			if (i2c_transfer(adap, m, 2) == 2) {
				len += scnprintf(line + len, sizeof(line) - len,
						 " i2c%d:0x%02x=%02x%02x",
						 bus, a, buf[0], buf[1]);
				found++;
			}
		}
		i2c_put_adapter(adap);
	}
	if (len == 0)
		scnprintf(line, sizeof(line), " (none)");
	pr_info("r11s-imx398: scan[%s]: %d dev%s\n", tag, found, line);
}

static int imx398_probe(struct i2c_client *client)
{
	struct device *dev = &client->dev;
	struct r11s_imx398 *s;
	int ret;

	s = devm_kzalloc(dev, sizeof(*s), GFP_KERNEL);
	if (!s)
		return -ENOMEM;
	s->client = client;
	mutex_init(&s->lock);

	s->vio = devm_regulator_get_optional(dev, "vio");
	s->vana = devm_regulator_get_optional(dev, "vana");
	s->vdig = devm_regulator_get_optional(dev, "vdig");
	if (IS_ERR(s->vio)) s->vio = NULL;
	if (IS_ERR(s->vana)) s->vana = NULL;
	if (IS_ERR(s->vdig)) s->vdig = NULL;

	s->mclk = devm_clk_get_optional(dev, "cam_src_clk");
	if (IS_ERR(s->mclk))
		return dev_err_probe(dev, PTR_ERR(s->mclk), "no cam_src_clk\n");
	s->reset = devm_gpiod_get_optional(dev, "reset", GPIOD_OUT_HIGH);
	s->vana_en = devm_gpiod_get_optional(dev, "vana", GPIOD_OUT_LOW);
	s->vdig_en = devm_gpiod_get_optional(dev, "vdig", GPIOD_OUT_LOW);
	if (IS_ERR(s->reset) || IS_ERR(s->vana_en) || IS_ERR(s->vdig_en))
		return dev_err_probe(dev, -EINVAL, "gpio error\n");

	if (power_order >= 0) {
		int ord = power_order;
		char tag[32];

		/* 四种上电顺序变体 */
		if (ord == 1 && s->mclk) {
			clk_set_rate(s->mclk, mclk_rate); clk_prepare_enable(s->mclk);
			mclk0_branch_enable(); msleep(10);
		}
		if (s->vio) { regulator_set_voltage(s->vio,1800000,1800000); regulator_enable(s->vio); }
		if (s->vana) { regulator_set_voltage(s->vana,3300000,3600000); regulator_enable(s->vana); }
		if (s->vdig) { regulator_set_voltage(s->vdig,1340000,1350000); regulator_enable(s->vdig); }
		msleep(5);
		if (ord == 3) {
			gpiod_set_value_cansleep(s->reset, reset_invert ? 0 : 1);
			msleep(5);
		}
		gpiod_set_value_cansleep(s->vana_en, 1);
		gpiod_set_value_cansleep(s->vdig_en, 1);
		msleep(5);
		if (ord == 2) {
			gpiod_set_value_cansleep(s->reset, reset_invert ? 0 : 1);
			msleep(5);
		}
		if (ord != 1 && s->mclk) {
			clk_set_rate(s->mclk, mclk_rate); clk_prepare_enable(s->mclk);
			mclk0_branch_enable();
		}
		msleep(50);
		gpiod_set_value_cansleep(s->reset, reset_invert ? 0 : 1);
		msleep(10);
		gpiod_set_value_cansleep(s->reset, reset_invert ? 1 : 0);
		msleep(300);

		scnprintf(tag, sizeof(tag), "order %d", ord);
		bus_scan_all(tag);
		return -ENODEV;
	}

	if (power_retry > 1) {
		int it;

		for (it = 0; it < power_retry; it++) {
			char tag[32];

			if (s->vio) { regulator_set_voltage(s->vio, 1800000, 1800000); regulator_enable(s->vio); }
			if (s->vana) { regulator_set_voltage(s->vana, 3300000, 3600000); regulator_enable(s->vana); }
			if (s->vdig) { regulator_set_voltage(s->vdig, 1340000, 1350000); regulator_enable(s->vdig); }
			msleep(5);
			gpiod_set_value_cansleep(s->vana_en, 1);
			gpiod_set_value_cansleep(s->vdig_en, 1);
			msleep(5);
			if (s->mclk) {
				clk_set_rate(s->mclk, mclk_rate);
				clk_prepare_enable(s->mclk);
				mclk0_branch_enable();
			}
			msleep(5);
			gpiod_set_value_cansleep(s->reset, reset_invert ? 0 : 1);
			msleep(2);
			gpiod_set_value_cansleep(s->reset, reset_invert ? 1 : 0);
			msleep(50);

			scnprintf(tag, sizeof(tag), "retry %d", it);
			bus_scan_all(tag);

			/* 断电 */
			if (s->reset) gpiod_set_value_cansleep(s->reset, reset_invert ? 1 : 0);
			if (s->mclk) clk_disable_unprepare(s->mclk);
			gpiod_set_value_cansleep(s->vana_en, 0);
			gpiod_set_value_cansleep(s->vdig_en, 0);
			if (s->vdig) regulator_disable(s->vdig);
			if (s->vana) regulator_disable(s->vana);
			if (s->vio) regulator_disable(s->vio);
			msleep(30);
		}
		return -ENODEV;
	}

	if (power_scan) {
		int r, v, x;

		if (s->mclk) {
			clk_set_rate(s->mclk, mclk_rate);
			clk_prepare_enable(s->mclk);
			mclk0_branch_enable();
		}
		for (v = 0; v < 2; v++) {
			for (r = 0; r < 2; r++) {
				for (x = 0; x < 2; x++) {
					char tag[64];
					int i;

					gpiod_set_value_cansleep(s->vana_en, v);
					gpiod_set_value_cansleep(s->vdig_en, x);
					gpiod_set_value_cansleep(s->reset,
						reset_invert ? !r : r);
					msleep(30);
					scnprintf(tag, sizeof(tag),
						  "vana=%d vdig=%d rst_gpio=%d",
						  v, x, reset_invert ? !r : r);
					bus_scan_all(tag);
				}
			}
		}
		(void)r;
		return -ENODEV;
	}

	/* 上电 + 写表验证，保证驱动加载就能确认硬件在位 */
	imx398_power_on(s);
	ret = imx398_apply_table(s);
	if (ret) {
		dev_err(dev, "register table %d failed\n", table_index);
		return ret;
	}
	{
		u8 id[8] = { 0 };

		imx398_read(client, 0x0000, id, sizeof(id));
		dev_info(dev, "ID 0x0000 = %*phD\n", (int)sizeof(id), id);
	}

	s->fmt.width = mode_w;
	s->fmt.height = mode_h;
	s->fmt.code = IMX398_MBUS_CODE;
	s->fmt.field = V4L2_FIELD_NONE;
	s->fmt.colorspace = V4L2_COLORSPACE_RAW;

	v4l2_i2c_subdev_init(&s->sd, client, &imx398_subdev_ops);
	s->sd.flags |= V4L2_SUBDEV_FL_HAS_DEVNODE;
	s->sd.entity.function = MEDIA_ENT_F_CAM_SENSOR;
	s->pad.flags = MEDIA_PAD_FL_SOURCE;
	ret = media_entity_pads_init(&s->sd.entity, 1, &s->pad);
	if (ret)
		return ret;

	v4l2_ctrl_handler_init(&s->ctrl_handler, 1);
	s->link_freq = v4l2_ctrl_new_int_menu(&s->ctrl_handler, &imx398_ctrl_ops,
					      V4L2_CID_LINK_FREQ,
					      ARRAY_SIZE(imx398_link_freq_menu) - 1,
					      0, imx398_link_freq_menu);
	if (s->link_freq)
		s->link_freq->flags |= V4L2_CTRL_FLAG_READ_ONLY;
	if (s->ctrl_handler.error) {
		ret = s->ctrl_handler.error;
		goto err_handler;
	}
	s->sd.ctrl_handler = &s->ctrl_handler;

	ret = v4l2_async_register_subdev_sensor(&s->sd);
	if (ret)
		goto err_handler;

	dev_info(dev, "IMX398 subdev registered (%ux%u, link %d Hz)\n",
		 s->fmt.width, s->fmt.height, link_freq_hz);
	return 0;

err_handler:
	v4l2_ctrl_handler_free(&s->ctrl_handler);
	media_entity_cleanup(&s->sd.entity);
	return ret;
}

static void imx398_remove(struct i2c_client *client)
{
	struct v4l2_subdev *sd = i2c_get_clientdata(client);
	struct r11s_imx398 *s = container_of(sd, struct r11s_imx398, sd);

	v4l2_async_unregister_subdev(sd);
	v4l2_ctrl_handler_free(&s->ctrl_handler);
	media_entity_cleanup(&sd->entity);
	if (s->streaming)
		imx398_write(client, 0x0100, 0x00);
	imx398_power_off(s);
}

static const struct of_device_id imx398_of_match[] = {
	{ .compatible = "sony,imx398" },
	{ }
};
MODULE_DEVICE_TABLE(of, imx398_of_match);

static struct i2c_driver imx398_driver = {
	.driver = {
		.name = "r11s-imx398",
		.of_match_table = imx398_of_match,
	},
	.probe = imx398_probe,
	.remove = imx398_remove,
};
module_i2c_driver(imx398_driver);

MODULE_DESCRIPTION("Sony IMX398 sensor driver (OPPO R11s)");
MODULE_LICENSE("GPL v2");
