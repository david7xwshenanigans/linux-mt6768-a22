# Samsung Galaxy A22 (SM-A225F / MT6768) Bringup Status

- Target: Samsung Galaxy A22 (`SM-A225F`, MediaTek MT6768 / MT6769V/CT + MT6358 PMIC, 6 GB LPDDR4X, 128 GB eMMC)
- Bootloader: Stock Samsung S-Boot (LK) with stock eMMC `dtbo` (`a22_eur_open_w00_r02.dtbo`)
- Kernel base: `7.4.0-rc6` (`bringup/v7.3/samsung-a22`)
- Defconfig: `arch/arm64/configs/a22_mainline_defconfig`
- Device tree: `arch/arm64/boot/dts/mediatek/mt6768-samsung-a22.dts`

## Working

### Boot & Memory
- Stock S-Boot (LK) boot with Android `dt_table` (`0xd7b7ab1e`), `-@` (`__symbols__`), and DTBO overlay compatibility stubs.
- Full 6 GB DRAM detected (`6291456 KiB` total, `~5.37 GiB` usable after modem/TEE/firmware reservations) via `CONFIG_WMK_PATCH_MTK_ZMC_RECLAIM` skipping unused 1 GiB `mediatek,zone_movable_cma`.
- Early RAM logging (`ramlog_early`) to `0x46c00000` (`sec_log`) and `0x4d060000` (`ramlog_kmsg`), plus `ramoops` pstore at `0x4d010000` (`0x40000`).
- Hardware reset hook (`drivers/misc/a22_hard_reset.c`): arms recovery in SRAM `0x0010dc00`, 5s `VOL_DOWN + POWER` TOPRGU hard reset, 8s PMIC silicon fallback.

### CPU, Clocks, Power, Thermal
- SMP 8-core (6x Cortex-A55 + 2x Cortex-A75), GICv3, arch timer.
- `mtk-cpufreq` (`policy0`: 500–1800 MHz, `policy6`: 850–2000 MHz, `schedutil`).
- `mtk-ccifreq` (`cci` devfreq, up to 1277 MHz).
- `mtk-svs` (`1100bc00.svs`) calibration on CPU little/big/CCI banks.
- MT6358 PMIC via `mt-pmic-pwrap` (`1000d000.pwrap`): all regulators, `mt6358-keys`, `mt6359-auxadc` (`iio:device0`), `11001000.adc` (`iio:device1`).
- Thermal zones `thermal_zone0..4` (`a55-cluster`, `a75-cluster`, `cci`, `gpu`, `soc`).
- `mtk-wdt` (`10007000.watchdog`).

### Display & GPU
- OLED panel (`panel-samsung-s6e3fc3-a22`, 720x1600@60, 4-lane DSI command mode, 1177 Mbps HS rate) on `mediatek-drm` (`/dev/dri/card0`, `/dev/fb0`, `fbcon` 45x50 with `TER16x32`).
- CMD-mode frame trigger via `CONFIG_WMK_PATCH_MTK_DSI_CMD_MODE` (`mtk_mutex_set_cmd_mode` + `cmd_lock`-serialized `MUTEX_EN` 0->1 pulse after `DSI_BUSY` idle + 30 Hz refresh work).
- Live OLED backlight control (`/sys/class/backlight/14014000.dsi.0/brightness`, 0–1023).
- Mali-G52 GPU via `panfrost` (`13040000.gpu`, `/dev/dri/card1`, `/dev/dri/renderD128`, devfreq `simple_ondemand`).
- `mtk-iommu` (`10205000.iommu`) + `mtk-smi` (`14002000.smi`, LARB0–3).

### Storage, USB, Input, Audio, I2C
- eMMC (`11230000.mmc`, renamed `bootdevice`): HS400 + CQHCI, 116.5 GiB, GPT + 49 partitions.
- microSD controller (`11240000.mmc`, renamed `externdevice`): probes with CD GPIO9.
- USB 2.0 peripheral (`11200000.usb` / `musb-hdrc`, `CONFIG_USB_INVENTRA_DMA=y`): ConfigFS composite CDC-ACM (`/dev/ttyGS0`) + CDC-NCM (`usb0`).
- Hardware keys: `mtk-pmic-keys` (Power + Vol Down), `mt6779-keypad` (Vol Up, GPIO92–94 `MTK_PUPD_SET_R1R0_01`).
- Audio AFE (`mt6768-sound` + `mt6358-sound`): ALSA card0 (`Playback_1/2/3`) and mixer controls register without regcache warnings.
- I2C buses responding: `i2c-0` (`0x11007000`, AW8896 @ `0x34` reads ID `0x0310`), `i2c-30` (`i2c-gpio`, S2MPB03 @ `0x56`), `i2c-31` (`i2c-gpio`, ISG5320A @ `0x2c`).

## Implemented (Pending Build & On-Device Test)

### Hardware / Kernel Fixes
- **I2C3 (`1100f000.i2c`, SM5714 bus):** Added `CONFIG_WMK_PATCH_I2C_MTK_MULTI_CH` in `i2c-mt65xx.c` parsing `ch_offset_default` / `mediatek,ch-offset` (`0x100` in `mt6768-samsung-a22.dts`), shifting `i2c->base = base_top + ch_offset`, and setting `I2C_FIFO_ADDR_CLR | I2C_FIFO_ADDR_CLR_MCH` (`0x5`) when `ch_offset != 0`.
- **DVFSRC (`10012000.system-controller`):** Added `CONFIG_WMK_PATCH_MTK_DVFSRC_LEGACY` in `mtk-dvfsrc.c` (falls back to legacy SPM SMC `0x82000221`/`0x82000226` + MMIO when SMC `0x506` fails on `mediatek,mt6768-dvfsrc`) and fixed `mt6768_voltages[1]` (`0` -> `700000`) in `mtk-dvfsrc-regulator.c`. `&dvfsrc` remains disabled in DTS until opt-in verification.
- **RTC year offset (`mt6358-rtc`):** Added `CONFIG_WMK_PATCH_MT6358_RTC_YEAR_OFFSET` in `rtc-mt6397.c` applying `+68`/`-68` (1968 base year) in `read_time`, `set_time`, `read_alarm`, `set_alarm` with `range_min=1968-01-01`, `range_max=2095-12-31`.
- **Display CMD-mode TE sync:** Extended `CONFIG_WMK_PATCH_MTK_DSI_CMD_MODE` (`mtk_dsi.c`, `mtk_crtc.c`, `mtk_crtc.h`) with `EXT_TE_EN` (`BIT(9)`) + `TE_RDY_INT_FLAG` (`BIT(2)`) sync, `cmd_te_sync` module param (default `true`), and automatic fallback to 33ms free-run trigger on TE timeout.
- **PMIC/AUXADC warnings:** Added `CONFIG_WMK_PATCH_PWRAP_MT6768_FIX` in `mtk-pmic-wrap.c` (switches `pwrap_mt6768` from `mt8186_regs` to `mt8183_regs`, `.arb_en_all = 0x3fa65`, `.int_en_all = 0xfffffffe`, `.int1_en_all = 0xeef7ffff`, `PWRAP_CAP_WDT_SRC1`) and `CONFIG_WMK_PATCH_MT6358_AUXADC_FIX` in `mt6359-auxadc.c` (per-bit `regmap_set_bits`/`regmap_clear_bits` on `RQST0`/`RQST1`, re-arming `RQST0 BIT(7)` + `RQST1 BIT(6)` on MT6358 reset).

### Peripherals (All Gated by `CONFIG_WMK_PATCH_*`)
- **Battery / Charger / USB-PD / Flash LED (`i2c3`):**
  - `CONFIG_WMK_PATCH_MFD_SM5714` (`drivers/mfd/sm5714_a22.c`, `0x49`, matches `siliconmitus,sm5714mfd`/`siliconmitus,sm5714`, masks `INTMSK1..5`, registers `sm5714-charger` cell + populates OF children).
  - `CONFIG_WMK_PATCH_CHARGER_SM5714` (`drivers/power/supply/sm5714_charger_a22.c`, exposes `power_supply` `"usb"`).
  - `CONFIG_WMK_PATCH_SM5714_BATTERY_EXT` (`drivers/power/supply/sm5714-battery.c`, adds `TEMP`, `PRESENT`, `HEALTH`, `TECHNOLOGY`, `CAPACITY_LEVEL`, `CHARGE_FULL_DESIGN`, `CHARGE_COUNTER`); `sm5714_fg: fuel-gauge@71` added under `&i2c3`.
  - `CONFIG_WMK_PATCH_LEDS_SM5714_FLED` (`drivers/leds/flash/leds-sm5714-a22.c`, `"white:flash"` `led_classdev_flash` + `/sys/class/camera/flash/rear_flash`).
  - `CONFIG_WMK_PATCH_TYPEC_SM5714` (`drivers/usb/typec/sm5714_usbpd_a22.c`, `0x33`, `/sys/class/typec/port0`).
- **Touchscreen (`i2c6`):** `CONFIG_WMK_PATCH_TOUCHSCREEN_SEC_A22` (`drivers/input/touchscreen/sec_ts_a22.c`) supporting dual-source STM FTS5CU56A (`0x49`, `GPIO28=0`) and Melfas MSS100 (`0x48`, `GPIO28=1`) SEC 16-byte protocol with `/sys/class/sec/tsp/{enabled,cmd}` and no FW reflash; `regulator-always-on` added to `&mt6358_vcama2_reg`.
- **Speaker smart PA (`i2c0 @ 0x34`):** `CONFIG_WMK_PATCH_SND_SOC_AW8896` (`sound/soc/codecs/aw8896_a22.c`, optional `aw8896_reg.bin`/`aw8896_fw_e.bin` with DSP-bypass fallback, `"aw8896_speaker_switch"` kcontrol, `"aw8896-aif"` DAI) plus dynamic DAI lookup in `mt6768-mt6358.c` and DTS node `aw8896_amp@34`.
- **Vibrator:** Root `regulator-haptic` node (`mt6358_vibr_reg` 3.3V) and `CONFIG_WMK_PATCH_VIB_ANDROID_COMPAT` (`drivers/misc/a22_vib_compat.c`, `/sys/class/timed_output/vibrator/{enable,motor_type}` and `/sys/class/vibrator_compat/vibrator/{activate,duration,state,intensity,motor_type}`).
- **NFC (`i2c5 @ 0x2b`):** `CONFIG_WMK_PATCH_NFC_PN547` (`drivers/nfc/pn547_a22.c`, `/dev/pn547`, `PN547_SET_PWR`, `/sys/class/nfc_sec/nfc/{pvdd,nfc_support}`).
- **Fingerprint:** `CONFIG_WMK_PATCH_FINGERPRINT_GW36T1` (`drivers/misc/goodix_fp_a22.c`, `/dev/goodix_fp`, `GF_IOC_*`, netlink route `25`, `/sys/class/fingerprint/fingerprint/{adm,name,vendor,type_check}`).
- **SAR grip sensors:** `CONFIG_WMK_PATCH_SENSORS_ISG5320A` (`drivers/misc/isg5320a_a22.c`, `isg5320a` @ `0x2c` and `isg5320a_sub` @ `0x28`, DT `set_reg` byte-pair table, EV_REL input, `/sys/class/sensors/grip_sensor{,_sub}`).
- **Sub-PMIC (`i2c30 @ 0x56`):** `CONFIG_WMK_PATCH_REGULATOR_S2MPB03` (`drivers/regulator/s2mpb03.c`, 7 LDOs `0x03..0x09`).
- **Connsys / Modem readiness:** `CONFIG_WMK_PATCH_MT6768_CONN_MD` (`drivers/misc/mt6768_conn_md.c`, read-only `/sys/kernel/ccci/{boot,modem_info,md1_postfix,smc_status}`) plus opt-in disabled DT snippet `arch/arm64/boot/dts/mediatek/mt6768-samsung-a22-conn-md.dtsi`.
- **Android fstab/crypto config:** `CONFIG_FS_ENCRYPTION_INLINE_CRYPT=y` enabled in `a22_mainline_defconfig`.
- **Test suite:** `/home/zears/android/kernel/alpine-a22-rootfs/a22-test-all.sh` (18 subsystem checks, `A22_TEST_ACTIVE=1` gates torch/audio/vib pulses).

## Still Broken / Out-of-Scope
- **Camera sensors / AF / EEPROMs (`i2c1`/`i2c2`/`i2c8`):** Sub-PMIC `s2mpb03` driver added; sensor/ISP/CSI-2 pipeline not yet brought up.
- **Wi-Fi / Bluetooth / FM / GPS / MD1 Modem data path:** Only `/sys/kernel/ccci` metadata plumbing and disabled DT snippet exist; full functionality requires proprietary MTK 4.14 stacks (`wmt_drv`, `wlan_drv_gen4m`, `bt_drv_connac1x`, `eccci`) and vendor firmware blobs.
- **Android stock userspace boot:** Kernel shims and HAL-compatible sysfs/device nodes are present (`vibrator_compat` avoids colliding with `leds_class`; `nfc_sec/nfc/*` is nested under the `nfc` device); stock Android init/HAL bringup is not yet tested end-to-end (currently tested with Alpine Linux + OpenRC initramfs).
