// SPDX-License-Identifier: GPL-2.0-only
/*
 * Awinic AW8896 Smart Speaker PA ASoC codec driver for Samsung Galaxy A22.
 *
 * Supports optional request_firmware() loading of aw8896_reg.bin and
 * aw8896_fw_e.bin with automatic DSP-bypass fallback when firmware blobs
 * are absent. Exposes the "aw8896_speaker_switch" kcontrol expected by
 * stock Android SmartPa_AudioParam.xml.
 */

#include <linux/a22_of_gpio.h>
#include <linux/delay.h>
#include <linux/firmware.h>
#include <linux/gpio/consumer.h>
#include <linux/i2c.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/regmap.h>
#include <sound/core.h>
#include <sound/pcm.h>
#include <sound/pcm_params.h>
#include <sound/soc.h>
#include <sound/tlv.h>

#define AW8896_REG_ID			0x00
#define AW8896_REG_SYSST		0x01
#define AW8896_REG_SYSINT		0x02
#define AW8896_REG_SYSINTM		0x03
#define AW8896_REG_SYSCTRL		0x04
#define AW8896_REG_I2SCTRL		0x05
#define AW8896_REG_I2STXCFG		0x06
#define AW8896_REG_DSPCFG		0x07
#define AW8896_REG_PWMCTRL		0x08
#define AW8896_REG_I2SCFG		0x21
#define AW8896_REG_DSPMADD		0x40
#define AW8896_REG_DSPMDAT		0x41
#define AW8896_REG_AMPDBG1		0x65

#define AW8896_CHIP_ID			0x0310

#define AW8896_SYSST_PLLS		BIT(0)
#define AW8896_SYSST_DSPS		BIT(12)

#define AW8896_SYSCTRL_PWDN		BIT(0)
#define AW8896_SYSCTRL_DSPBY		BIT(2)
#define AW8896_SYSCTRL_I2SEN		BIT(6)
#define AW8896_SYSCTRL_RCV_MODE		BIT(7)

#define AW8896_I2SCFG_I2SRXEN		BIT(0)

#define AW8896_DSPCFG_SMUTE		BIT(0)
#define AW8896_DSPCFG_VOL_SHIFT		8
#define AW8896_DSPCFG_VOL_MASK		GENMASK(14, 8)

#define AW8896_PWMCTRL_HMUTE		BIT(0)

#define AW8896_AMPDBG1_OPD		BIT(14)
#define AW8896_AMPDBG1_IPWM_20UA	BIT(3)

#define AW8896_I2S_SR_MASK		GENMASK(3, 0)
#define AW8896_I2S_BCK_MASK		GENMASK(5, 4)
#define AW8896_I2S_FMS_MASK		GENMASK(7, 6)
#define AW8896_I2S_MD_MASK		GENMASK(9, 8)
#define AW8896_I2S_CHS_MASK		GENMASK(11, 10)

#define AW8896_DSP_FW_BASE		0x8c00
#define AW8896_DSP_FW_BACKUP		0x8d80
#define AW8896_MAX_FW_SIZE		512
#define AW8896_START_RETRIES		20

struct aw8896_priv {
	struct device *dev;
	struct regmap *regmap;
	struct gpio_desc *reset_gpio;
	bool fw_loaded;
	bool spk_switch;
	bool stream_active;
	int vol;
};

static const struct regmap_config aw8896_regmap_config = {
	.reg_bits = 8,
	.val_bits = 16,
	.max_register = 0x7f,
	.val_format_endian = REGMAP_ENDIAN_BIG,
	.cache_type = REGCACHE_NONE,
};

static void aw8896_hw_reset(struct aw8896_priv *aw)
{
	if (!aw->reset_gpio)
		return;

	gpiod_set_value_cansleep(aw->reset_gpio, 1);
	usleep_range(1000, 2000);
	gpiod_set_value_cansleep(aw->reset_gpio, 0);
	usleep_range(1500, 2500);
}

static void aw8896_try_load_fw(struct aw8896_priv *aw)
{
	const struct firmware *fw = NULL;
	int i, ret;

	ret = request_firmware_direct(&fw, "aw8896_reg.bin", aw->dev);
	if (!ret && fw && fw->size >= 4 && (fw->size % 4) == 0) {
		for (i = 0; i < fw->size; i += 4) {
			u16 addr = fw->data[i] | (fw->data[i + 1] << 8);
			u16 val = fw->data[i + 2] | (fw->data[i + 3] << 8);

			if (addr <= 0x7f)
				regmap_write(aw->regmap, addr, val);
		}
		dev_info(aw->dev, "loaded aw8896_reg.bin (%zu bytes)\n", fw->size);
	}
	if (fw)
		release_firmware(fw);

	fw = NULL;
	ret = request_firmware_direct(&fw, "aw8896_fw_e.bin", aw->dev);
	if (!ret && fw && fw->size > 0 && fw->size <= AW8896_MAX_FW_SIZE &&
	    (fw->size % 2) == 0) {
		for (i = 0; i < fw->size; i += 2) {
			u16 word = fw->data[i] | (fw->data[i + 1] << 8);

			regmap_write(aw->regmap, AW8896_REG_DSPMADD,
				     AW8896_DSP_FW_BASE + (i / 2));
			regmap_write(aw->regmap, AW8896_REG_DSPMDAT, word);
		}
		for (i = 0; i < fw->size; i += 2) {
			u16 word = fw->data[i] | (fw->data[i + 1] << 8);

			regmap_write(aw->regmap, AW8896_REG_DSPMADD,
				     AW8896_DSP_FW_BACKUP + (i / 2));
			regmap_write(aw->regmap, AW8896_REG_DSPMDAT, word);
		}
		aw->fw_loaded = true;
		dev_info(aw->dev, "loaded aw8896_fw_e.bin (%zu bytes)\n", fw->size);
	}
	if (fw)
		release_firmware(fw);

	if (!aw->fw_loaded)
		dev_info(aw->dev, "DSP firmware absent; operating in DSP bypass mode\n");
}

static void aw8896_power_on(struct aw8896_priv *aw)
{
	unsigned int sysst = 0, sysint = 0, sysctrl = 0, i2sctrl = 0;
	bool pll_locked = false;
	int i;

	regmap_update_bits(aw->regmap, AW8896_REG_AMPDBG1,
			   AW8896_AMPDBG1_OPD | AW8896_AMPDBG1_IPWM_20UA | 0x2,
			   AW8896_AMPDBG1_OPD | 0x2);

	/*
	 * Match stock aw8896_start(): clear PWDN first with DSP bypassed,
	 * wait for I2S PLL lock, then enable DSP (when fw is loaded) and unmute.
	 */
	regmap_update_bits(aw->regmap, AW8896_REG_SYSCTRL,
			   AW8896_SYSCTRL_PWDN | AW8896_SYSCTRL_I2SEN |
			   AW8896_SYSCTRL_RCV_MODE | AW8896_SYSCTRL_DSPBY,
			   AW8896_SYSCTRL_I2SEN | AW8896_SYSCTRL_DSPBY);

	regmap_update_bits(aw->regmap, AW8896_REG_I2SCFG,
			   AW8896_I2SCFG_I2SRXEN, AW8896_I2SCFG_I2SRXEN);

	for (i = 0; i < AW8896_START_RETRIES; i++) {
		if (!regmap_read(aw->regmap, AW8896_REG_SYSST, &sysst) &&
		    (sysst & AW8896_SYSST_PLLS)) {
			pll_locked = true;
			break;
		}
		usleep_range(1500, 2500);
	}

	if (pll_locked && aw->fw_loaded)
		regmap_update_bits(aw->regmap, AW8896_REG_SYSCTRL,
				   AW8896_SYSCTRL_DSPBY, 0);

	regmap_update_bits(aw->regmap, AW8896_REG_DSPCFG,
			   AW8896_DSPCFG_SMUTE, 0);
	regmap_update_bits(aw->regmap, AW8896_REG_PWMCTRL,
			   AW8896_PWMCTRL_HMUTE, 0);

	regmap_read(aw->regmap, AW8896_REG_SYSCTRL, &sysctrl);
	regmap_read(aw->regmap, AW8896_REG_I2SCTRL, &i2sctrl);
	regmap_read(aw->regmap, AW8896_REG_SYSST, &sysst);
	regmap_read(aw->regmap, AW8896_REG_SYSINT, &sysint);
	dev_info(aw->dev,
		 "power_on: pll=%d fw=%d SYSCTRL=0x%04x I2SCTRL=0x%04x SYSST=0x%04x SYSINT=0x%04x\n",
		 pll_locked, aw->fw_loaded, sysctrl, i2sctrl, sysst, sysint);
}

static void aw8896_power_off(struct aw8896_priv *aw)
{
	regmap_update_bits(aw->regmap, AW8896_REG_PWMCTRL,
			   AW8896_PWMCTRL_HMUTE, AW8896_PWMCTRL_HMUTE);
	regmap_write(aw->regmap, AW8896_REG_SYSINTM, 0xffff);
	usleep_range(1000, 2000);
	regmap_update_bits(aw->regmap, AW8896_REG_SYSCTRL,
			   AW8896_SYSCTRL_PWDN | AW8896_SYSCTRL_I2SEN,
			   AW8896_SYSCTRL_PWDN);
}

static int aw8896_spk_switch_get(struct snd_kcontrol *kcontrol,
				 struct snd_ctl_elem_value *ucontrol)
{
	struct snd_soc_component *cmpnt = snd_kcontrol_chip(kcontrol);
	struct aw8896_priv *aw = snd_soc_component_get_drvdata(cmpnt);

	ucontrol->value.integer.value[0] = aw->spk_switch ? 1 : 0;
	return 0;
}

static int aw8896_spk_switch_put(struct snd_kcontrol *kcontrol,
				 struct snd_ctl_elem_value *ucontrol)
{
	struct snd_soc_component *cmpnt = snd_kcontrol_chip(kcontrol);
	struct aw8896_priv *aw = snd_soc_component_get_drvdata(cmpnt);
	bool on = !!ucontrol->value.integer.value[0];

	if (aw->spk_switch == on)
		return 0;

	aw->spk_switch = on;
	if (on && aw->stream_active)
		aw8896_power_on(aw);
	else if (!on)
		aw8896_power_off(aw);

	return 1;
}

static const DECLARE_TLV_DB_SCALE(aw8896_vol_tlv, -6350, 50, 0);

static const struct snd_kcontrol_new aw8896_controls[] = {
	SOC_SINGLE_RANGE_TLV("Master Playback Volume", AW8896_REG_DSPCFG,
			     AW8896_DSPCFG_VOL_SHIFT, 0, 127, 1,
			     aw8896_vol_tlv),
	SOC_SINGLE_BOOL_EXT("aw8896_speaker_switch", 0,
			    aw8896_spk_switch_get, aw8896_spk_switch_put),
};

static const struct snd_soc_dapm_widget aw8896_dapm_widgets[] = {
	SND_SOC_DAPM_AIF_IN("AIF_RX", "Playback", 0, SND_SOC_NOPM, 0, 0),
	SND_SOC_DAPM_AIF_OUT("AIF_TX", "Capture", 0, SND_SOC_NOPM, 0, 0),
	SND_SOC_DAPM_OUTPUT("SPK"),
};

static const struct snd_soc_dapm_route aw8896_dapm_routes[] = {
	{ "SPK", NULL, "AIF_RX" },
};

static int aw8896_hw_params(struct snd_pcm_substream *substream,
			    struct snd_pcm_hw_params *params,
			    struct snd_soc_dai *dai)
{
	struct aw8896_priv *aw = snd_soc_component_get_drvdata(dai->component);
	unsigned int sr, fms, bck;

	switch (params_rate(params)) {
	case 8000:
		sr = 0;
		break;
	case 16000:
		sr = 3;
		break;
	case 32000:
		sr = 6;
		break;
	case 44100:
		sr = 7;
		break;
	case 48000:
		sr = 8;
		break;
	default:
		return -EINVAL;
	}

	switch (params_width(params)) {
	case 16:
		fms = 0;
		bck = 0;
		break;
	case 24:
		fms = 2;
		bck = 2;
		break;
	case 32:
		fms = 3;
		bck = 2;
		break;
	default:
		return -EINVAL;
	}

	return regmap_update_bits(aw->regmap, AW8896_REG_I2SCTRL,
				  AW8896_I2S_SR_MASK | AW8896_I2S_BCK_MASK |
				  AW8896_I2S_FMS_MASK | AW8896_I2S_MD_MASK |
				  AW8896_I2S_CHS_MASK,
				  sr | (bck << 4) | (fms << 6) | (3 << 10));
}

static int aw8896_mute(struct snd_soc_dai *dai, int mute, int direction)
{
	struct aw8896_priv *aw = snd_soc_component_get_drvdata(dai->component);

	if (direction != SNDRV_PCM_STREAM_PLAYBACK)
		return 0;

	if (!mute) {
		aw->stream_active = true;
		if (aw->spk_switch)
			aw8896_power_on(aw);
	} else {
		aw->stream_active = false;
		aw8896_power_off(aw);
	}

	return 0;
}

static const struct snd_soc_dai_ops aw8896_dai_ops = {
	.hw_params = aw8896_hw_params,
	.mute_stream = aw8896_mute,
};

static struct snd_soc_dai_driver aw8896_dai = {
	.name = "aw8896-aif",
	.playback = {
		.stream_name = "Playback",
		.channels_min = 1,
		.channels_max = 2,
		.rates = SNDRV_PCM_RATE_8000 | SNDRV_PCM_RATE_16000 |
			 SNDRV_PCM_RATE_32000 | SNDRV_PCM_RATE_44100 |
			 SNDRV_PCM_RATE_48000,
		.formats = SNDRV_PCM_FMTBIT_S16_LE | SNDRV_PCM_FMTBIT_S24_LE |
			   SNDRV_PCM_FMTBIT_S32_LE,
	},
	.capture = {
		.stream_name = "Capture",
		.channels_min = 1,
		.channels_max = 2,
		.rates = SNDRV_PCM_RATE_8000 | SNDRV_PCM_RATE_16000 |
			 SNDRV_PCM_RATE_32000 | SNDRV_PCM_RATE_44100 |
			 SNDRV_PCM_RATE_48000,
		.formats = SNDRV_PCM_FMTBIT_S16_LE | SNDRV_PCM_FMTBIT_S24_LE |
			   SNDRV_PCM_FMTBIT_S32_LE,
	},
	.ops = &aw8896_dai_ops,
	.symmetric_rate = 1,
};

static int aw8896_component_probe(struct snd_soc_component *cmpnt)
{
	struct aw8896_priv *aw = snd_soc_component_get_drvdata(cmpnt);

	aw8896_try_load_fw(aw);
	return 0;
}

static const struct snd_soc_component_driver aw8896_component_driver = {
	.probe = aw8896_component_probe,
	.controls = aw8896_controls,
	.num_controls = ARRAY_SIZE(aw8896_controls),
	.dapm_widgets = aw8896_dapm_widgets,
	.num_dapm_widgets = ARRAY_SIZE(aw8896_dapm_widgets),
	.dapm_routes = aw8896_dapm_routes,
	.num_dapm_routes = ARRAY_SIZE(aw8896_dapm_routes),
};

static int aw8896_i2c_probe(struct i2c_client *client)
{
	struct device *dev = &client->dev;
	struct aw8896_priv *aw;
	unsigned int chip_id = 0;
	int ret;

	aw = devm_kzalloc(dev, sizeof(*aw), GFP_KERNEL);
	if (!aw)
		return -ENOMEM;

	aw->dev = dev;
	aw->spk_switch = true;

	aw->reset_gpio = devm_gpiod_get_optional(dev, "reset", GPIOD_OUT_LOW);
	if (IS_ERR(aw->reset_gpio))
		return PTR_ERR(aw->reset_gpio);
	if (!aw->reset_gpio) {
		aw->reset_gpio = devm_a22_of_gpiod_get_optional(dev,
								"reset-gpio",
								GPIOD_OUT_LOW,
								"aw8896-reset");
		if (IS_ERR(aw->reset_gpio))
			return PTR_ERR(aw->reset_gpio);
	}

	aw8896_hw_reset(aw);

	aw->regmap = devm_regmap_init_i2c(client, &aw8896_regmap_config);
	if (IS_ERR(aw->regmap))
		return PTR_ERR(aw->regmap);

	ret = regmap_read(aw->regmap, AW8896_REG_ID, &chip_id);
	if (ret)
		return dev_err_probe(dev, ret, "failed to read AW8896 ID\n");

	if (chip_id != AW8896_CHIP_ID) {
		dev_err(dev, "unexpected chip ID 0x%04x (expected 0x%04x)\n",
			chip_id, AW8896_CHIP_ID);
		return -ENODEV;
	}

	aw8896_power_off(aw);
	i2c_set_clientdata(client, aw);

	ret = devm_snd_soc_register_component(dev, &aw8896_component_driver,
					      &aw8896_dai, 1);
	if (ret)
		return dev_err_probe(dev, ret, "failed to register ASoC component\n");

	dev_info(dev, "Awinic AW8896 smart PA probed (id=0x%04x)\n", chip_id);
	return 0;
}

static const struct of_device_id aw8896_of_match[] = {
	{ .compatible = "awinic,aw8896" },
	{ .compatible = "mediatek,speaker_amp" },
	{ }
};
MODULE_DEVICE_TABLE(of, aw8896_of_match);

static struct i2c_driver aw8896_i2c_driver = {
	.driver = {
		.name = "aw8896-a22",
		.of_match_table = aw8896_of_match,
	},
	.probe = aw8896_i2c_probe,
};
module_i2c_driver(aw8896_i2c_driver);

MODULE_DESCRIPTION("Awinic AW8896 speaker smart PA driver (Galaxy A22)");
MODULE_LICENSE("GPL");
