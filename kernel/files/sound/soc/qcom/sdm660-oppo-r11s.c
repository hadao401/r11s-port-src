// SPDX-License-Identifier: GPL-2.0-only
/*
 * sdm660-oppo-r11s.c -- OPPO R11s ASoC machine driver (mainline port)
 *
 * The OPPO R11s ships a downstream audio stack driven by
 * techpack/audio/asoc/sdm660-common.c + sdm660-internal.c
 * (compatible "qcom,sdm660-asoc-snd", model "sdm660-snd-card-mtp").
 * Its routing is fixed by the DT properties:
 *
 *   oppo,headphone-pa = "akm"    -> AK4376 headphone DAC on PRIMARY MI2S
 *   oppo,speaker-pa   = "maxim"  -> MAX98927L speaker PA on SECONDARY MI2S
 *
 * This driver reproduces exactly the two backend DAI links the downstream
 * sdm660-internal.c builds for those properties (see ak4376_be_dai_link /
 * maxim_be_dai_links there), but wires them to the mainline qdsp6 ASoC
 * components instead of the downstream msm-pcm/q6 stack:
 *
 *   FE:  MultiMedia1 (q6asm-dai) --- q6adm routing
 *   BE1: PRI_MI2S_RX (q6afe-dai)  -> ak4375/ak4376 ("ak4375-hifi")
 *   BE2: SEC_MI2S_RX (q6afe-dai)  -> tfa9890     ("tfa989x-hifi")
 *
 * All component nodes are located by their mainline compatible strings so
 * the driver does not depend on specific DT node names; it becomes fully
 * functional once the DTB carries the mainline apr/q6 subtree
 * ("qcom,q6asm-dais", "qcom,q6afe-dais", "qcom,q6adm-routing").  Until
 * then probe defers, which is the expected behavior for the current
 * (downstream-binding) DTB.
 *
 * Reference: android_kernel_oppo_sdm660_source techpack/audio/asoc/
 *            sdm660-common.c, sdm660-internal.c
 */

#include <linux/module.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <sound/soc.h>

#include "qdsp6/q6afe.h"

/*
 * The DTB sound node uses the downstream machine compatible.  Match it so
 * this driver takes over card creation without any DTB rewrite; also
 * accept a mainline-style compatible in case the DT is modernized later.
 */
static const struct of_device_id r11s_snd_of_match[] = {
	{ .compatible = "qcom,sdm660-asoc-snd" },
	{ .compatible = "qcom,oppo-r11s-sndcard" },
	{ }
};
MODULE_DEVICE_TABLE(of, r11s_snd_of_match);

/*
 * Find the first enabled device-tree node matching any of the given
 * mainline compatibles.  Used to bind DAI link endpoints by compatible
 * string rather than by fragile node-name/dev_name strings.
 */
static struct device_node *r11s_find_node(const char * const compatibles[])
{
	struct device_node *np = NULL;
	const char * const *c;

	for (c = compatibles; *c; c++) {
		np = of_find_compatible_node(NULL, NULL, *c);
		if (np)
			return np;
	}

	return NULL;
}

static const char * const fe_cpu_compat[] = { "qcom,q6asm-dais", NULL };
static const char * const be_cpu_compat[] = { "qcom,q6afe-dais", NULL };
static const char * const plat_compat[]   = { "qcom,q6adm-routing",
					      "qcom,q6adm", NULL };
static const char * const hp_codec_compat[] = {
	"asahi-kasei,ak4375", "asahi-kasei,ak4376",
	/* legacy downstream binding found in the R11s DTB */
	"akm,ak4376", NULL
};
/* R11s (device 17011): speaker PA = NXP TFA9890 on SEC_MI2S, I2C 0x36
 * (downstream dts 17011/sdm660-mtp.dtsi:543 "nxp,tfa98xx" @ reg 0x36;
 * the max98927L nodes in 16118/17021 belong to other OPPO models). */
static const char * const analog_codec_compat[] = {
	"qcom,pm8916-wcd-analog-codec", NULL
};
static const char * const spk_codec_compat[] = {
	"nxp,tfa9890",
	"nxp,tfa98xx", NULL
};

/* Frontend: userspace capture <- q6asm session 2 (MultiMedia2) */
SND_SOC_DAILINK_DEFS(r11s_mm2,
	DAILINK_COMP_ARRAY(COMP_EMPTY()),
	DAILINK_COMP_ARRAY(COMP_DUMMY()),
	DAILINK_COMP_ARRAY(COMP_EMPTY()));

/* Backend capture: SEC_MI2S_TX <- TFA9890 I2S output on SD0
 * (r11s: 用于验证播放数据是否真的到达功放——功放 I2SDOE=1，会把它的 I2S 输出
 * 送到 SD0，SoC 在 gpio26 上接收) */
SND_SOC_DAILINK_DEFS(r11s_mic,
	DAILINK_COMP_ARRAY(COMP_EMPTY()),
	DAILINK_COMP_ARRAY(COMP_DUMMY()),
	DAILINK_COMP_ARRAY(COMP_EMPTY()));

/* Frontend: userspace PCM -> q6asm session 1 (MultiMedia1) */
SND_SOC_DAILINK_DEFS(r11s_mm1,
	DAILINK_COMP_ARRAY(COMP_EMPTY()),
	DAILINK_COMP_ARRAY(COMP_DUMMY()),
	DAILINK_COMP_ARRAY(COMP_EMPTY()));

/* Backend: PRI_MI2S_RX -> AK4376 headphone DAC (downstream: ak4376-AIF1) */
SND_SOC_DAILINK_DEFS(r11s_hp,
	DAILINK_COMP_ARRAY(COMP_EMPTY()),
	DAILINK_COMP_ARRAY(COMP_CODEC(NULL, "ak4375-hifi")),
	DAILINK_COMP_ARRAY(COMP_EMPTY()));

/* Backend: SEC_MI2S_RX -> NXP TFA9890 speaker PA (downstream: tfa98xx) */
SND_SOC_DAILINK_DEFS(r11s_spk,
	DAILINK_COMP_ARRAY(COMP_EMPTY()),
	DAILINK_COMP_ARRAY(COMP_CODEC(NULL, "tfa989x-hifi")),
	DAILINK_COMP_ARRAY(COMP_EMPTY()));

/*
 * r11s: the q6afe I2S port defaults to AFE_PORT_CONFIG_I2S_WS_SRC_EXTERNAL
 * (0x0, "CPU is slave") unless the DAI format says we are the bit/frame
 * provider.  With the default the DSP never drives BCLK/WS, the TFA9890 PLL
 * never locks (STATUS: PLLS=0, flag_lost_clk=1) and the speaker stays silent.
 * The vendor's msm_mi2s_be_ops does the same via snd_soc_dai_set_fmt().
 */
#define R11S_DAI_FMT	(SND_SOC_DAIFMT_BP_FP | SND_SOC_DAIFMT_I2S | \
			 SND_SOC_DAIFMT_NB_NF)

static int r11s_spk_hw_params(struct snd_pcm_substream *substream,
			      struct snd_pcm_hw_params *params)
{
	struct snd_soc_pcm_runtime *rtd = snd_soc_substream_to_rtd(substream);
	struct snd_soc_dai *cpu_dai = snd_soc_rtd_to_cpu(rtd, 0);
	int ret;

	ret = snd_soc_dai_set_fmt(cpu_dai, R11S_DAI_FMT);
	if (ret < 0 && ret != -ENOTSUPP) {
		dev_err(rtd->dev, "[r11s] set_fmt failed: %d\n", ret);
		return ret;
	}

	return 0;
}

/*
 * r11s: the MI2S bit clock (LPASS IBIT) has to be enabled explicitly, just
 * like the other mainline qcom machines do in their startup callback.  Without
 * it the AFE port is "started" but has no BCLK, so its DMA never advances:
 * the DSP keeps every queued buffer until the stream is stopped and then
 * flushes them all at once (which looks like "no realtime audio at all",
 * plus ALSA read/write timeouts).
 */
#define R11S_MI2S_BCLK_RATE	1536000

static int r11s_spk_startup(struct snd_pcm_substream *substream)
{
	struct snd_soc_pcm_runtime *rtd = snd_soc_substream_to_rtd(substream);
	struct snd_soc_dai *cpu_dai = snd_soc_rtd_to_cpu(rtd, 0);
	int ret;

	ret = snd_soc_dai_set_fmt(cpu_dai, R11S_DAI_FMT);
	if (ret < 0 && ret != -ENOTSUPP) {
		dev_err(rtd->dev, "[r11s] set_fmt failed: %d\n", ret);
		return ret;
	}

	ret = snd_soc_dai_set_sysclk(cpu_dai, Q6AFE_LPASS_CLK_ID_SEC_MI2S_IBIT,
				     R11S_MI2S_BCLK_RATE,
				     SNDRV_PCM_STREAM_PLAYBACK);
	if (ret < 0 && ret != -ENOTSUPP) {
		dev_err(rtd->dev, "[r11s] MI2S bit clock enable failed: %d\n", ret);
		return ret;
	}

	return 0;
}

static void r11s_spk_shutdown(struct snd_pcm_substream *substream)
{
	struct snd_soc_pcm_runtime *rtd = snd_soc_substream_to_rtd(substream);
	struct snd_soc_dai *cpu_dai = snd_soc_rtd_to_cpu(rtd, 0);

	snd_soc_dai_set_sysclk(cpu_dai, Q6AFE_LPASS_CLK_ID_SEC_MI2S_IBIT,
			       0, SNDRV_PCM_STREAM_PLAYBACK);
}

static const struct snd_soc_ops r11s_spk_ops = {
	.startup = r11s_spk_startup,
	.shutdown = r11s_spk_shutdown,
	.hw_params = r11s_spk_hw_params,
};

/* PM660 analog codec: no DAI in any link, so attach it as an aux device */
static struct snd_soc_aux_dev r11s_aux_devs[] = {
	{
		.dlc = COMP_CODEC(NULL, "pm8916_wcd_analog_pdm_rx"),
	},
};

/*
 * r11s: card-level DAPM widgets/routes.  The speaker path is entirely
 * q6asm -> q6adm routing -> SEC_MI2S_RX -> TFA9890 (external, I2C-controlled),
 * so no card-level routes are needed; DPCM wires FE->BE through the q6routing
 * platform widgets ("SEC_MI2S_RX Audio Mixer").  The PM660 analog codec rides
 * along as an aux device for later mic/headset work.
 */
static const struct snd_soc_dapm_widget r11s_dapm_widgets[] = {
	SND_SOC_DAPM_OUTPUT("Speaker"),
	SND_SOC_DAPM_OUTPUT("Earpiece"),
	SND_SOC_DAPM_OUTPUT("Headphone Jack"),
};

static struct snd_soc_dai_link r11s_dai_links[] = {
	{
		/* FE: userspace PCM -> q6asm session 1 */
		.name = "MultiMedia1 Playback",
		.stream_name = "MultiMedia1",
		.dynamic = 1,
		.playback_only = 1,
		.ignore_pmdown_time = 1,
		/* r11s: TFA9890 在 bypass 模式下只吃 16 位 I2S；把 BE codec 的
		 * 格式（S16_LE）合并进 FE 约束，否则 PipeWire 会协商 S24_LE，
		 * 表现为"声音很小且音高偏低"。 */
		.dpcm_merged_format = 1,
		SND_SOC_DAILINK_REG(r11s_mm1),
	},
	{
		/* BE: SEC_MI2S_RX -> NXP TFA9890 speaker PA */
		.name = "Speaker Playback",
		.stream_name = "SEC_MI2S_RX",
		.no_pcm = 1,
		.playback_only = 1,
		.ignore_suspend = 1,
		.ops = &r11s_spk_ops,
		SND_SOC_DAILINK_REG(r11s_spk),
	},
	{
		/* FE: capture (MultiMedia2) */
		.name = "MultiMedia2 Capture",
		.stream_name = "MultiMedia2",
		.dynamic = 1,
		.capture_only = 1,
		.ignore_pmdown_time = 1,
		SND_SOC_DAILINK_REG(r11s_mm2),
	},
	{
		/* BE: SEC_MI2S_TX capture (TFA9890 I2S feedback, SD0) */
		.name = "MI2S Capture",
		.stream_name = "SEC_MI2S_TX",
		.no_pcm = 1,
		.capture_only = 1,
		.ignore_suspend = 1,
		.ops = &r11s_spk_ops,
		SND_SOC_DAILINK_REG(r11s_mic),
	},
	/* BE: PRI_MI2S_RX -> AK4376 headphone DAC: DISABLED for now - the
	 * mainline ak4375 codec driver rejects this unit's AK4376/A chip ID
	 * ("found unsupported AK4376/A"), which blocked card registration
	 * entirely. Re-add once ak4376 support lands. */
};

/*
 * Fill the DAI link component placeholders with the of_nodes found by
 * compatible.  Returns -EPROBE_DEFER while the q6/codec subtree is absent
 * so card registration is retried once the DT is complete.
 */
static int r11s_bind_links(struct snd_soc_card *card)
{
	struct device_node *fe_cpu, *be_cpu, *plat, *spk, *analog_codec;

	fe_cpu = r11s_find_node(fe_cpu_compat);
	be_cpu = r11s_find_node(be_cpu_compat);
	plat   = r11s_find_node(plat_compat);
	spk    = r11s_find_node(spk_codec_compat);
	analog_codec = r11s_find_node(analog_codec_compat);

	if (!fe_cpu || !be_cpu || !plat || !spk || !analog_codec) {
		dev_err_probe(card->dev, -EPROBE_DEFER,
			      "audio components not described in DT yet (fe=%d be=%d plat=%d spk=%d)\n",
			      !!fe_cpu, !!be_cpu, !!plat, !!spk);
		of_node_put(fe_cpu);
		of_node_put(be_cpu);
		of_node_put(plat);
		of_node_put(spk);
		return -EPROBE_DEFER;
	}

	r11s_dai_links[0].cpus->of_node = fe_cpu;
	r11s_dai_links[0].cpus->dai_name = "MultiMedia1";
	r11s_dai_links[0].platforms->of_node = plat;

	r11s_dai_links[1].cpus->of_node = be_cpu;
	r11s_dai_links[1].cpus->dai_name = "SEC_MI2S_RX";
	r11s_dai_links[1].platforms->of_node = plat;
	r11s_dai_links[1].codecs->of_node = spk;
	r11s_dai_links[1].codecs->dai_name = "tfa989x-hifi";

	/* index 2 = capture FE */
	r11s_dai_links[2].cpus->of_node = fe_cpu;
	r11s_dai_links[2].cpus->dai_name = "MultiMedia2";
	r11s_dai_links[2].platforms->of_node = plat;

	/* index 3 = capture BE */
	r11s_dai_links[3].cpus->of_node = be_cpu;
	r11s_dai_links[3].cpus->dai_name = "SEC_MI2S_TX";
	r11s_dai_links[3].platforms->of_node = plat;

	r11s_aux_devs[0].dlc.of_node = analog_codec;

	/* r11s: dump the link state at registration (debug) */
	dev_info(card->dev,
		 "[r11s] dai_links: [0]FE cpu=%s codec=%s plat=%p | [1]BE cpu=%s codec=%s\n",
		 r11s_dai_links[0].cpus->dai_name,
		 r11s_dai_links[0].codecs->dai_name,
		 r11s_dai_links[0].platforms->of_node,
		 r11s_dai_links[1].cpus->dai_name,
		 r11s_dai_links[1].codecs->dai_name);

	return 0;
}

static int r11s_snd_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct snd_soc_card *card;
	int ret;

	card = devm_kzalloc(dev, sizeof(*card), GFP_KERNEL);
	if (!card)
		return -ENOMEM;

	card->dev = dev;

	card->owner = THIS_MODULE;
	card->dapm_widgets = r11s_dapm_widgets;
	card->num_dapm_widgets = ARRAY_SIZE(r11s_dapm_widgets);
	card->aux_dev = r11s_aux_devs;
	card->num_aux_devs = ARRAY_SIZE(r11s_aux_devs);
	card->dai_link = r11s_dai_links;
	card->num_links = ARRAY_SIZE(r11s_dai_links);

	/* downstream DTB says qcom,model = "sdm660-snd-card-mtp" */
	if (of_property_read_string(dev->of_node, "qcom,model", &card->name))
		card->name = "oppo-r11s";

	ret = r11s_bind_links(card);
	if (ret)
		return ret;

	ret = devm_snd_soc_register_card(dev, card);
	dev_info(dev, "[r11s] register_card -> %d (links=%d)\n",
		 ret, card->num_links);
	return ret;
}

static struct platform_driver r11s_snd_driver = {
	.probe = r11s_snd_probe,
	.driver = {
		.name = "sdm660-oppo-r11s-snd",
		.of_match_table = r11s_snd_of_match,
	},
};
module_platform_driver(r11s_snd_driver);

MODULE_DESCRIPTION("OPPO R11s ASoC machine driver (mainline port)");
MODULE_LICENSE("GPL");
