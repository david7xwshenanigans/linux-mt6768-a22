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

## Broken / Not Yet Brought Up

### Hardware / Kernel Bugs
- **I2C3 (`1100f000.i2c`, SM5714 bus):** All reads fail (`Error: Read failed`). Stock DTBO specifies `ch_offset_default = <0x100>` (`ch_offset_ccu = <0x200>`), indicating multi-channel AP register offset `+0x100` (`0x1100f100`), which `i2c-mt65xx.c` does not currently apply for `mt6768`.
- **DVFSRC (`10012000.system-controller`):** Disabled in `mt6768-samsung-a22.dts`. Samsung A22 ATF returns `SIP_SVC_E_NOT_SUPPORTED` (`-1`) for `MTK_SIP_DVFSRC_VCOREFS_CONTROL` (`0x506`); downstream MT6768 uses legacy `helio-dvfsrc-v2` / SPM SMC `0x82000226` instead. Disabling `&dvfsrc` removes `vcore` MM DVFS and `emi_icc` bandwidth scaling (handled via `CONFIG_WMK_PATCH_OPP_OPTIONAL_ICC`).
- **RTC year offset (`mt6358-rtc`):** Reports year `+60` (`2086` instead of `2026`). Stock Android writes `year - 1968` (`0x3a` = 58) into `RTC_TC_YEA` (`0x059e`); `rtc-mt6397.c` interprets raw value relative to 1900 (`1958 < start_secs 1968`) and wraps `+128` years.
- **Display CMD-mode TE sync:** Currently free-runs via 30 Hz delayed work without `EXT_TE_EN` hardware TE synchronization (DSI `EXT_TE` GPIO44 is wired).
- **PMIC/AUXADC occasional runtime warnings:** `mt6359-auxadc: Resetting stuck ADC!` and `mt-pmic-pwrap: unexpected interrupt int1=0x1000` seen during idle/IIO reads.

### Unbound / Unconfigured Peripherals
- **Battery / Charger / USB-PD / Flash LED (`i2c3`):** Silicon Mitus SM5714 (`0x49` MFD/charger `irq=GPIO7`, `0x71` fuel gauge, `0x33` USB-PD `irq=GPIO0`, flash LED `flash-en=GPIO151`, `torch-en=GPIO31`). Blocked on `i2c3` fix; mainline has `drivers/power/supply/sm5714-battery.c` (`siliconmitus,sm5714-fuel-gauge`) ready once `i2c3` works.
- **Touchscreen (`i2c6`):** Dual-source STM FTS5CU56A (`0x49`, `GPIO28=0`) / Melfas MSS100 (`0x48`, `GPIO28=1`), `irq=GPIO10`, `tsp_io_ldo=GPIO4` (1.8V), `tsp_avdd_ldo=mt6358_vcama2` (3.0V). Rails currently power down at 31s with no touch driver bound.
- **Speaker smart PA (`i2c0 @ 0x34`):** Awinic AW8896 (`reset-gpio=GPIO112`, responds on `i2c-0` with ID `0x0310`); no mainline ASoC codec driver bound yet, so bottom speaker output is unrouted.
- **Vibrator:** `mt6358_vibr_reg` (`3.3V`) is present as a regulator; not yet wired to `regulator-haptic`.
- **NFC (`i2c5 @ 0x2b`):** NXP PN547 / SN100U (`irq=GPIO3`, `ven=GPIO159`, `firm=GPIO158`, `clk_req=GPIO1`, `det=GPIO52`), unbound.
- **Fingerprint:** Goodix GW36T1 (`pwr=GPIO77`, `reset=GPIO53`, `irq=GPIO18`), unbound.
- **SAR grip sensors:** `isg5320a` (`i2c31 @ 0x2c`, `irq=GPIO17`, `ldo=GPIO43`) and `isg5320a_sub` (`i2c5 @ 0x28`), unbound.
- **Cameras & Sub-PMIC:** `s2mpb03` (`i2c30 @ 0x56`, 7 LDOs) and camera sensors/AF/EEPROMs on `i2c1`/`i2c2`/`i2c8`, not brought up.
- **Wi-Fi / Bluetooth / Modem:** MediaTek Connsys (`mt6631`) and MD1 cellular modem not brought up.
- **Android stock userspace boot:** Kernel shims (`ashmem_shim`, `ion_shim`, `mtk_disp_shim`) are compiled in; stock Android userspace init/HAL bringup is not yet complete (currently tested with Alpine Linux + OpenRC initramfs).
