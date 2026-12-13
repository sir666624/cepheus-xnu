# cepheus xnu-11215 / A640 GPU patch baseline

Source: `jackyhowh/UniXNU-raphael`, `xnu/patches-11215` (full Heartwood series),
copied into `repos/UniXNU-cepheus1/xnu/patches-11215/`.

## Why the full series

`0261-raphael-gpu-a640.patch` is a delta on the A630 `sweet_a630.c` driver and
`SweetAdreno.cpp`; it does not apply to a bare XNU tree. The A630 bring-up and
the beryllium/GPU prerequisite patches (0103, 0180-0189) are part of the base.

The user-requested A640 set:

- 0261-raphael-gpu-a640.patch
- 0263-cepheus-gpu-a640.patch
- 0232-beryllium-chlorophyll-metal-plugin.patch
- 0229-beryllium-fb-gpu-gate.patch
- 0240-beryllium-fb-scanout-gpu-blit.patch
- 0251-beryllium-gpu-scm-resume.patch
- 0236-beryllium-gpu-mmio-asm-accessors.patch
- 0237-beryllium-gpu-page-table-pool.patch
- 0212-beryllium-fb-gpu-cache-policy.patch
- 0215-beryllium-fb-gpu-copy-invalidate.patch
- 0217-beryllium-gpu-sbo-alias-any-surface.patch

Plus the A630 base and raphael board/RTC patches (0260, 0262) already present in
the full series.

`0263` is the cepheus delta: 0261 selects `gpu_board_a640` only for
`xiaomi,raphael`; 0263 also selects it for `xiaomi,cepheus`. The A640 board
table itself needs no changes: cepheus's live DT has the same GPU/GMU/GPUCC/
SMMU/PDC/cmd-db/GCC/OPP values and the same `pil_gpu_region@98f15000` zap
carve-out as raphael.

The cepheus-specific touch/soc patches from `repos/UniXNU-cepheus1/xnu`
(0082/0085 and `cepheus_*`) still need a port to the xnu-11215 series; they are
not in raphael's tree. cepheus uses ST-FTS (STMicroelectronics FTM5) at I2C
0x49 on SE17 (0xc80000), **not** raphael's Goodix GT9886, so 0260's touch path
must not be selected for cepheus.

## A640 board facts from 0261

- GPU 0x02c00000, GMU 0x02c6a000, GPUCC 0x02c90000, GPU SMMU 0x02ca0000
- chip id 0x06040001 (a640)
- GPU SID mask 0x401, GMU SID mask 0x400
- GPU levels 257 / 345 / 427 / 499.2 / 585 MHz
- RPMh 64 / 128 / 192 / 224 / 256
- a640_gmu.bin, a640_zap.elf; zap carve-out 0x98f15000
- non-legacy GMU, HFI v2, MMU-500, CX/AOP power-up

## Not included / still required

- iPhone XR (iPhone11,8) iOS 18.7.8 IPSW and root (PAC-stripped XR userland)
- Chlorophyll `bgmtl-20261025` prebuilt dylibs (not published in raphael)
- macOS/Xcode or GitHub Actions for the xnu-11215 kernel build
- cepheus board/DT adaptation for `gpu_board_a640` (RPMh/GX/CX/SMMU/OPP)
- a640 firmware from the cepheus vendor image
- cepheus touch/soc patches ported to xnu-11215
