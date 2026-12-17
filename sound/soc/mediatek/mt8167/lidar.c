/*
 * lidar.c  --  Echo Plus 2nd gen (lidar) ALSA SoC machine driver
 *
 * Amazon's lidar machine driver is not in the released source. This one
 * is rebuilt from the donut driver and from what the stock lidar kernel
 * does, read back from its image:
 *
 *  - TDM capture from the four TLV320AIC3101 ADCs (0-0018..0-001b). The
 *    ADCs run straight from the 4.096 MHz TDM bit clock.
 *  - DL1 playback and VUL capture on the TLV320AIC3204 (2-0018) over I2S,
 *    with the codec as clock slave. The SoC sends MCLK = 512 x fs
 *    (mediatek,i2s-1-2-mclk-in-double-rate): 24.576 MHz at 48 kHz,
 *    22.5792 MHz at 44.1 kHz.
 *  - "Ext_Speaker_Amp_Switch" drives the speaker amp enable (GPIO 105)
 *    through the "extamp-on" and "extamp-off" pin states. The amp starts
 *    off; user space turns it on, as on stock.
 *  - "Audio_DacMux_Setting" drives the DAC mux (GPIO 109): 1 sends the
 *    DAC to the speaker amp, 0 to the 3.5 mm line out.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 and
 * only version 2 as published by the Free Software Foundation.
 */

#include <linux/module.h>
#include <sound/soc.h>
#include <linux/of_device.h>
#include <linux/pinctrl/consumer.h>
#include <sound/pcm_params.h>
#include "../../codecs/tlv320aic3101.h"

#define LIDAR_ADC_BCLK		4096000
#define LIDAR_DAC_MCLK_PER_FS	512

enum lidar_pin_state {
	PIN_STATE_DEFAULT = 0,
	PIN_STATE_EXTAMP_ON,
	PIN_STATE_EXTAMP_OFF,
	PIN_STATE_DAC_MUX_SPEAKER,
	PIN_STATE_DAC_MUX_LINEOUT,
	PIN_STATE_MAX
};

static const char * const lidar_pin_str[PIN_STATE_MAX] = {
	"default", "extamp-on", "extamp-off",
	"dac-mux-speaker", "dac-mux-lineout",
};

struct lidar_priv {
	struct pinctrl *pinctrl;
	struct pinctrl_state *pin_states[PIN_STATE_MAX];
	int spk_amp_on;
	int spk_amp_saved;
	int dac_mux_speaker;
	int linein_adc;
};

static int lidar_select_pins(struct snd_soc_card *card, int state)
{
	struct lidar_priv *priv = snd_soc_card_get_drvdata(card);

	if (IS_ERR_OR_NULL(priv->pinctrl) ||
	    IS_ERR_OR_NULL(priv->pin_states[state])) {
		dev_err(card->dev, "pin state %s not available\n",
			lidar_pin_str[state]);
		return -ENODEV;
	}
	return pinctrl_select_state(priv->pinctrl, priv->pin_states[state]);
}

static int lidar_set_spk_amp(struct snd_soc_card *card, int on)
{
	struct lidar_priv *priv = snd_soc_card_get_drvdata(card);
	int ret;

	ret = lidar_select_pins(card, on ? PIN_STATE_EXTAMP_ON :
					   PIN_STATE_EXTAMP_OFF);
	if (ret)
		return ret;
	priv->spk_amp_on = on;
	dev_dbg(card->dev, "speaker amp %s\n", on ? "on" : "off");
	return 0;
}

static int lidar_spk_amp_get(struct snd_kcontrol *kcontrol,
			     struct snd_ctl_elem_value *ucontrol)
{
	struct snd_soc_card *card = snd_kcontrol_chip(kcontrol);
	struct lidar_priv *priv = snd_soc_card_get_drvdata(card);

	ucontrol->value.integer.value[0] = priv->spk_amp_on;
	return 0;
}

static int lidar_spk_amp_put(struct snd_kcontrol *kcontrol,
			     struct snd_ctl_elem_value *ucontrol)
{
	struct snd_soc_card *card = snd_kcontrol_chip(kcontrol);

	return lidar_set_spk_amp(card, !!ucontrol->value.integer.value[0]);
}

static int lidar_dac_mux_get(struct snd_kcontrol *kcontrol,
			     struct snd_ctl_elem_value *ucontrol)
{
	struct snd_soc_card *card = snd_kcontrol_chip(kcontrol);
	struct lidar_priv *priv = snd_soc_card_get_drvdata(card);

	ucontrol->value.integer.value[0] = priv->dac_mux_speaker;
	return 0;
}

static int lidar_dac_mux_put(struct snd_kcontrol *kcontrol,
			     struct snd_ctl_elem_value *ucontrol)
{
	struct snd_soc_card *card = snd_kcontrol_chip(kcontrol);
	struct lidar_priv *priv = snd_soc_card_get_drvdata(card);
	int speaker = !!ucontrol->value.integer.value[0];
	int ret;

	ret = lidar_select_pins(card, speaker ? PIN_STATE_DAC_MUX_SPEAKER :
						PIN_STATE_DAC_MUX_LINEOUT);
	if (ret)
		return ret;
	priv->dac_mux_speaker = speaker;
	return 0;
}

static int lidar_linein_adc_get(struct snd_kcontrol *kcontrol,
				struct snd_ctl_elem_value *ucontrol)
{
	struct snd_soc_card *card = snd_kcontrol_chip(kcontrol);
	struct lidar_priv *priv = snd_soc_card_get_drvdata(card);

	ucontrol->value.integer.value[0] = priv->linein_adc;
	return 0;
}

static int lidar_linein_adc_put(struct snd_kcontrol *kcontrol,
				struct snd_ctl_elem_value *ucontrol)
{
	struct snd_soc_card *card = snd_kcontrol_chip(kcontrol);
	struct lidar_priv *priv = snd_soc_card_get_drvdata(card);

	priv->linein_adc = !!ucontrol->value.integer.value[0];
	return 0;
}

static const struct snd_kcontrol_new lidar_controls[] = {
	SOC_SINGLE_BOOL_EXT("Ext_Speaker_Amp_Switch", 0,
			    lidar_spk_amp_get, lidar_spk_amp_put),
	SOC_SINGLE_BOOL_EXT("Audio_DacMux_Setting", 0,
			    lidar_dac_mux_get, lidar_dac_mux_put),
	SOC_SINGLE_BOOL_EXT("LineIn ADC", 0,
			    lidar_linein_adc_get, lidar_linein_adc_put),
};

/* TDM capture from the four ADC3101s, clocked from the TDM bit clock. */
static int tlv3101_hw_params(struct snd_pcm_substream *substream,
			     struct snd_pcm_hw_params *params)
{
	struct snd_soc_pcm_runtime *rtd = substream->private_data;
	struct snd_soc_dai *codec_dai = rtd->codec_dai;
	struct lidar_priv *priv = snd_soc_card_get_drvdata(rtd->card);
	int ret;

	ret = snd_soc_dai_set_pll(codec_dai, 0, AIC3101_ADC_FS_CLKIN_BCLK,
				  LIDAR_ADC_BCLK, params_rate(params));
	if (ret)
		dev_err(rtd->card->dev, "ADC clock setup failed %d\n", ret);

	snd_soc_dai_set_fmt(codec_dai, SND_SOC_DAIFMT_CBS_CFS |
			    SND_SOC_DAIFMT_DSP_B | SND_SOC_DAIFMT_NB_NF);

	/* Line in uses one slot only; otherwise the seven mic slots. */
	if (priv->linein_adc)
		return snd_soc_dai_set_tdm_slot(codec_dai, 0x00, 0x80,
						params_channels(params), 0);

	return snd_soc_dai_set_tdm_slot(codec_dai, 0x00, 0x7f,
			params_channels(params),
			snd_pcm_format_width(params_format(params)));
}

static struct snd_soc_ops tlv3101_machine_ops = {
	.hw_params = tlv3101_hw_params,
};

/* I2S to the AIC3204 DAC: codec is clock slave, MCLK 512 x fs. */
static int tlv32x4_hw_params(struct snd_pcm_substream *substream,
			     struct snd_pcm_hw_params *params)
{
	struct snd_soc_pcm_runtime *rtd = substream->private_data;
	struct snd_soc_dai *codec_dai = rtd->codec_dai;
	int ret;

	ret = snd_soc_dai_set_fmt(codec_dai, SND_SOC_DAIFMT_I2S |
				  SND_SOC_DAIFMT_NB_NF | SND_SOC_DAIFMT_CBS_CFS);
	if (ret)
		dev_err(rtd->card->dev, "failed to set fmt for %s\n",
			codec_dai->name);

	ret = snd_soc_dai_set_sysclk(codec_dai, 0,
				     params_rate(params) * LIDAR_DAC_MCLK_PER_FS,
				     SND_SOC_CLOCK_OUT);
	if (ret)
		dev_err(rtd->card->dev, "failed to set sysclk for %s\n",
			codec_dai->name);

	return 0;
}

static struct snd_soc_ops tlv32x4_machine_ops = {
	.hw_params = tlv32x4_hw_params,
};

#define LIDAR_CODEC(_codec, _codec_dai) \
	.codec_name = _codec, \
	.codec_dai_name = _codec_dai
#define LIDAR_CODEC_X(...) LIDAR_CODEC(__VA_ARGS__)

/* The codec is given as one of the pairs below: name, then DAI name. */
#define LIDAR_FE(_name, _stream, _cpu, ...) \
	.name = _name, \
	.stream_name = _stream, \
	.cpu_dai_name = _cpu, \
	LIDAR_CODEC_X(__VA_ARGS__), \
	.trigger = { SND_SOC_DPCM_TRIGGER_POST, SND_SOC_DPCM_TRIGGER_POST }, \
	.dynamic = 1

#define LIDAR_BE(_name, _cpu, ...) \
	.name = _name, \
	.cpu_dai_name = _cpu, \
	.no_pcm = 1, \
	LIDAR_CODEC_X(__VA_ARGS__)

#define DUMMY "snd-soc-dummy", "snd-soc-dummy-dai"
#define AIC3101 "tlv320aic3101.0-0018", "tlv320aic3101-codec"
#define AIC32X4 "tlv320aic32x4.2-0018", "tlv320aic32x4-hifi"
#define I2S_CBS (SND_SOC_DAIFMT_I2S | SND_SOC_DAIFMT_NB_NF | \
		 SND_SOC_DAIFMT_CBS_CFS)

/* Same links, in the same order, as the stock lidar kernel. */
static struct snd_soc_dai_link lidar_dais[] = {
	/* Front ends */
	{ LIDAR_FE("HDMI", "HMDI_PLayback", "HDMI", DUMMY),
	  .dpcm_playback = 1 },
	{ LIDAR_FE("TDM Capture", "TDM_Capture", "TDM_IN", AIC3101),
	  .dai_fmt = SND_SOC_DAIFMT_DSP_B | SND_SOC_DAIFMT_NB_NF |
		     SND_SOC_DAIFMT_CBS_CFS,
	  .ops = &tlv3101_machine_ops,
	  .dpcm_capture = 1 },
	{ LIDAR_FE("MultiMedia1 Capture", "MultiMedia1_Capture", "VUL",
		   AIC32X4),
	  .dai_fmt = I2S_CBS,
	  .ops = &tlv32x4_machine_ops,
	  .dpcm_capture = 1 },
	{ LIDAR_FE("AWB Capture", "AWB_Record", "AWB", DUMMY),
	  .dpcm_capture = 1 },
#ifdef CONFIG_MTK_BTCVSD_ALSA
	{ .name = "BTCVSD_RX", .stream_name = "BTCVSD_Capture",
	  .cpu_dai_name = "snd-soc-dummy-dai",
	  .platform_name = "mt-soc-btcvsd-rx-pcm",
	  .codec_name = "snd-soc-dummy",
	  .codec_dai_name = "snd-soc-dummy-dai" },
	{ .name = "BTCVSD_TX", .stream_name = "BTCVSD_Playback",
	  .cpu_dai_name = "snd-soc-dummy-dai",
	  .platform_name = "mt-soc-btcvsd-tx-pcm",
	  .codec_name = "snd-soc-dummy",
	  .codec_dai_name = "snd-soc-dummy-dai" },
#endif
	{ LIDAR_FE("DL1 Playback", "DL1_Playback", "DL1", AIC32X4),
	  .dai_fmt = I2S_CBS,
	  .ops = &tlv32x4_machine_ops,
	  .dpcm_playback = 1 },
	{ LIDAR_FE("Ref In Capture", "DL1_AWB_Record", "AWB", DUMMY),
	  .dpcm_capture = 1 },
	{ LIDAR_FE("DL2 Playback", "MultiMedia2_PLayback", "DL2", DUMMY),
	  .dpcm_playback = 1 },
	{ LIDAR_FE("DAI Capture", "VOIP_Call_BT_Capture", "DAI", DUMMY),
	  .dpcm_capture = 1 },
	/* Back ends */
	{ LIDAR_BE("HDMI BE", "HDMIO", DUMMY),
	  .dai_fmt = I2S_CBS,
	  .dpcm_playback = 1 },
	{ LIDAR_BE("2ND EXT Codec", "2ND I2S", "linux_bt_sco_codec",
		   "bt-sco-pcm-wb"),
	  .dai_fmt = I2S_CBS,
	  .dpcm_playback = 1, .dpcm_capture = 1 },
	{ LIDAR_BE("MTK Codec", "INT ADDA", DUMMY),
	  .dpcm_playback = 1, .dpcm_capture = 1 },
	{ LIDAR_BE("TDM IN BE", "TDM_IN_IO", DUMMY),
	  .dai_fmt = SND_SOC_DAIFMT_LEFT_J | SND_SOC_DAIFMT_NB_NF |
		     SND_SOC_DAIFMT_CBS_CFS,
	  .dpcm_capture = 1 },
	{ LIDAR_BE("I2S BE", "I2S", DUMMY),
	  .dai_fmt = I2S_CBS,
	  .dpcm_playback = 1, .dpcm_capture = 1 },
	{ LIDAR_BE("DL BE", "DL Input", DUMMY),
	  .dpcm_capture = 1 },
	{ LIDAR_BE("HW Gain1 BE", "HW_GAIN1", DUMMY),
	  .dpcm_capture = 1 },
};

static const struct snd_soc_dapm_widget lidar_dapm_widgets[] = {
	SND_SOC_DAPM_OUTPUT("External Line Out"),
	SND_SOC_DAPM_INPUT("External Line In"),
};

/*
 * Stock also lists donut's routes to the MT8167 internal codec (AU_LOL,
 * AU_HPL, AIF TX/RX). Lidar does not use that codec (its link is a
 * dummy), so those routes could never resolve and are left out.
 */
static const struct snd_soc_dapm_route lidar_audio_map[] = {
	{"I2S Capture", NULL, "External Line In"},
	{"External Line Out", NULL, "I2S Playback"},
};

static int lidar_suspend_pre(struct snd_soc_card *card)
{
	struct lidar_priv *priv = snd_soc_card_get_drvdata(card);

	priv->spk_amp_saved = priv->spk_amp_on;
	return lidar_set_spk_amp(card, 0);
}

static int lidar_resume_post(struct snd_soc_card *card)
{
	struct lidar_priv *priv = snd_soc_card_get_drvdata(card);

	return lidar_set_spk_amp(card, priv->spk_amp_saved);
}

static struct snd_soc_card lidar_card = {
	.name = "mt-snd-card",
	.owner = THIS_MODULE,
	.dai_link = lidar_dais,
	.num_links = ARRAY_SIZE(lidar_dais),
	.controls = lidar_controls,
	.num_controls = ARRAY_SIZE(lidar_controls),
	.dapm_widgets = lidar_dapm_widgets,
	.num_dapm_widgets = ARRAY_SIZE(lidar_dapm_widgets),
	.dapm_routes = lidar_audio_map,
	.num_dapm_routes = ARRAY_SIZE(lidar_audio_map),
	.suspend_pre = lidar_suspend_pre,
	.resume_post = lidar_resume_post,
};

static void lidar_pinctrl_probe(struct snd_soc_card *card)
{
	struct lidar_priv *priv = snd_soc_card_get_drvdata(card);
	int i;

	priv->pinctrl = devm_pinctrl_get(card->dev);
	if (IS_ERR(priv->pinctrl)) {
		dev_err(card->dev, "pinctrl_get failed %ld\n",
			PTR_ERR(priv->pinctrl));
		return;
	}

	for (i = 0; i < PIN_STATE_MAX; i++) {
		priv->pin_states[i] = pinctrl_lookup_state(priv->pinctrl,
							   lidar_pin_str[i]);
		if (IS_ERR(priv->pin_states[i]))
			dev_warn(card->dev, "no pin state %s\n",
				 lidar_pin_str[i]);
	}

	/* The default state holds the amp off and the mux on the speaker. */
	if (!IS_ERR(priv->pin_states[PIN_STATE_DEFAULT]) &&
	    pinctrl_select_state(priv->pinctrl,
				 priv->pin_states[PIN_STATE_DEFAULT]))
		dev_err(card->dev, "failed to select default pins\n");
	priv->spk_amp_on = 0;
	priv->dac_mux_speaker = 1;
}

static int lidar_dev_probe(struct platform_device *pdev)
{
	struct snd_soc_card *card = &lidar_card;
	struct device_node *platform_node;
	struct lidar_priv *priv;
	int ret, i;

	platform_node = of_parse_phandle(pdev->dev.of_node,
					 "mediatek,platform", 0);
	if (!platform_node) {
		dev_err(&pdev->dev, "Property 'platform' missing or invalid\n");
		return -EINVAL;
	}

	for (i = 0; i < card->num_links; i++) {
		if (lidar_dais[i].platform_name)
			continue;
		lidar_dais[i].platform_of_node = platform_node;
	}

	card->dev = &pdev->dev;

	priv = devm_kzalloc(&pdev->dev, sizeof(*priv), GFP_KERNEL);
	if (!priv)
		return -ENOMEM;
	snd_soc_card_set_drvdata(card, priv);

	lidar_pinctrl_probe(card);

	ret = devm_snd_soc_register_card(&pdev->dev, card);
	if (ret)
		dev_err(&pdev->dev, "snd_soc_register_card failed %d\n", ret);
	return ret;
}

static const struct of_device_id lidar_dt_match[] = {
	{ .compatible = "mediatek,mt8516-soc-lidar-card", },
	{ }
};
MODULE_DEVICE_TABLE(of, lidar_dt_match);

static struct platform_driver lidar_mach_driver = {
	.driver = {
		.name = "mt8516-soc-lidar-card",
		.of_match_table = lidar_dt_match,
#ifdef CONFIG_PM
		.pm = &snd_soc_pm_ops,
#endif
	},
	.probe = lidar_dev_probe,
};

module_platform_driver(lidar_mach_driver);

MODULE_DESCRIPTION("MT8516 lidar (Echo Plus 2nd gen) ALSA SoC machine driver");
MODULE_LICENSE("GPL v2");
MODULE_ALIAS("platform:mt8516-soc-lidar-card");
