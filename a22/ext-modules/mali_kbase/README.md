# MT6768 Mali-G52 `mali_kbase.ko` (Linux 7.4-rc6 forward port)

Out-of-tree forward port of Arm Mali Bifrost Job Manager (JM) `mali_kbase.ko`
from `donor-6.6` (`mali_avalon/mali-r49p1/drivers/gpu/arm/midgard/`) targeting
Linux 7.4-rc6 (`ARCH=arm64 LLVM=1`) with the `platform/devicetree/` backend.

## Runtime conflict with Panfrost

`linux-mt6768` builds `CONFIG_DRM_PANFROST=y`, which also matches
`"arm,mali-bifrost"` on `gpu@13040000`. Before loading `mali_kbase.ko` on real
hardware, unbind or blacklist `panfrost` (e.g. unbind via
`/sys/bus/platform/drivers/panfrost/unbind` or pass
`initcall_blacklist=panfrost_platform_driver_init`).

## Stock SM-A225F ABI comparison (libGLES_mali.so)

- Stock SM-A225F (`mali-r25p0`): `BASE_UK_VERSION_MAJOR=11`, `MINOR=27`, magic `0x80`.
- Donor `mali-r49p1` (JM mode): `BASE_UK_VERSION_MAJOR=11`, `MINOR=46`, magic `0x80`.
- Of the 26 unique `0x80`-magic ioctls used by stock `vendor/lib64/egl/libGLES_mali.so`
  (from `a22/tracker/audit_v3/ioctls_reconciled.jsonl`):
  - **25/26 match** `mali-r49p1` JM ioctl dir/nr/size (including `0x00008004` =
    `KBASE_IOCTL_POST_TERM` and `0x4018800e` = `KBASE_IOCTL_MEM_JIT_INIT` 24-byte struct).
  - **1/26 removed** in UK `11.33`: `0x40188009` (`KBASE_IOCTL_HWCNT_ENABLE`, nr 9,
    24 bytes), replaced by `kinstr_prfcnt` (`nr 56/57`).
  - `KBASE_IOCTL_VERSION_CHECK` truthfully reports `11.46` when queried with `0.0`
    and negotiates `min(11.46, client_minor)` (so stock `11.27` negotiates `11.27`).

## 6.6 -> 7.4 API deltas fixed

1. `Kbuild` / `Makefile`: Linux 6.13+ out-of-tree `M=` cwd change (`src := $(abspath ...)`),
   removed duplicate `KBUILD_EXTRA_SYMBOLS=$(KDIR)/Module.symvers`, added
   `MODULE_DESCRIPTION()`, built with `platform/devicetree/` and `MALI_USE_CSF=0`.
2. `include/linux/version_compat_defs.h`:
   - `no_llseek` -> `noop_llseek` (6.12+)
   - `del_timer` / `del_timer_sync` -> `timer_delete` / `timer_delete_sync` (6.15+)
   - `dma_buf_{map,unmap}_attachment{,_unlocked}` -> `dma_buf_{map,unmap}_sgt{,_unlocked}` (7.0+)
   - `SetPagePrivate` no-op / `ClearPagePrivate` -> `set_page_private(p, 0)` (7.0+)
3. `hrtimer_init` / `hrtimer_init_on_stack` -> `hrtimer_setup` / `hrtimer_setup_on_stack` (6.15+)
   across 7 call sites (`irq_linux`, `pm_metrics`, `jm_hw`, `js_backend`, `pm_driver` x2, `js`, `kinstr_prfcnt`).
4. `dma_fence` (7.0+): `dma_fence_init(..., 0)` flag arg, `void dma_fence_signal()`,
   dropped removed `.fence_value_str`.
5. `mali_kbase_core_linux.c`: `FMODE_UNSIGNED_OFFSET` guarded (`< 6.12`),
   `void kbase_platform_device_remove()` (`>= 6.11`).
6. `device/mali_kbase_device.c`: `void dma_set_max_seg_size()` (`>= 6.15`).
7. `thirdparty/mali_kbase_mmap.c`: `vm_unmapped_area` is not exported in 7.4; added
   `kbase_vm_unmapped_area_topdown()` using exported `mas_empty_area_rev()` and
   `find_vma_intersection()`.
8. `mali_kbase_mem_migrate.c` & `mmu/mali_kbase_mmu.c`: guarded removed
   `__SetPageMovable` / `__ClearPageMovable` on `>= 6.18` and kept
   `page_migration_static_key` disabled (optional compaction optimization).
9. Guarded unguarded MTK-only `#include`s and `MTK_update_gpu_LTR` telemetry
   under `#if IS_ENABLED(CONFIG_MALI_MTK_COMMON)`.

## Build & smoke test

```sh
make -j$(nproc)
make -C tests
```

`tests/test_mali` is a static `aarch64` binary checking `/dev/mali0` open/close,
`KBASE_IOCTL_VERSION_CHECK` (`0xc0048000`), `KBASE_IOCTL_SET_FLAGS` (`0x40048001`),
`KBASE_IOCTL_GET_GPUPROPS` (`0x40108003`), `KBASE_IOCTL_GET_CONTEXT_ID` (`0x80048011`),
and `EBADF`/`EFAULT`/`ENOTTY` error paths.

## Hardware bring-up note

`mt6768.dtsi` declares two power domains (`core0`, `core1`) on `gpu@13040000`.
`platform/devicetree` uses standard single-domain `pm_runtime`; verify during
Gate 3 hardware testing whether `core1` requires multi-PM-domain attachment
(`dev_pm_domain_attach_by_name`).
