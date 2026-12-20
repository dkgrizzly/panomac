# Upstream Source: TG68K.C

- **Upstream Repository:** `https://github.com/TobiFlex/TG68K.C`
- **Commit:** `ade33e396a1e647c2de9daf71ff9d5b3979639b2`
- **Author:** Tobias Gubener (`TobiFlex`), with community contributions
- **License:** GNU Lesser General Public License v3.0 or later (`LGPL-3.0-or-later`), compatible with PanoMac (`GPL-3.0-or-later`)
- **Vendored Files:** `README.md`, `TG68K_Pack.vhd`, `TG68K_ALU.vhd`, `TG68KdotC_Kernel.vhd`, `TG68K.vhd`
- **Local Modifications (PanoMac):** Added `pmmu_stub_en` and `pmmu_op` ports plus `0xF000–0xF03F` 68030 PMMU no-op stub handling under `WHEN "1111"` in `TG68KdotC_Kernel.vhd`.
