# Mu-Silicium for Xiaomi Pad 7 (`uke`, Qualcomm SM7675)

Fork of [Project-Silicium/Mu-Silicium](https://github.com/Project-Silicium/Mu-Silicium) (based on `v3.8` / `f15cc43`) with clean-room source support for the Xiaomi Pad 7 (`uke`, SM7675 / `cliffs`).

## Related Repositories

- Windows ARM64 kernel drivers (MIT + GPL-3.0 offline THP): [MuxYang/uke-woa-repository](https://github.com/MuxYang/uke-woa-repository)
- Native ARM64 user-mode companion tools (`UkePadHub`, `UkeAutoRotate`, MIT): [MuxYang/uke-woa-tools](https://github.com/MuxYang/uke-woa-tools)

## What Is Included (100% Source-Only)

- `Platforms/Xiaomi/ukePkg/`:
  - `uke.dsc`, `uke.fdf`, `uke.dec`, `DeviceBuild.py`, `Include/{APRIORI,DXE,ACPI,RAW}.inc`
  - `Library/ConfigurationMapLib/`, `Library/MemoryMapLib/` (SM7675 DDR & no-map carveouts)
  - `Library/PlatformBootManagerLib/`: uke-only off-mode charging UI and controls (overrides the shared `DeviceBootManagerLib` in `uke.dsc`)
  - `Drivers/UkeUsbHostDxe/`: clean-room USB Type-C Host bring-up & Pogo power DXE (`ldob22`/`ldob23`, USB PHY/eUSB2 repeater rails, apps_smmu SID `0x40`, QMP PHY init)
  - `Acpi/` contains the Pad 7 DSDT, peripheral and CPPC SSDTs, and `gen_pptt.py` for the ACPI 6.4 processor and cache topology.
- `Resources/Configs/uke.toml`: Android boot image v4 / UEFI FD config (`0xD6500000`, 3 MiB)
- Core `Mu-Silicium` updates:
  - `SmBiosTableDxe/TableDefinitions.h`: SMBIOS Type 3 Detachable chassis (`0x20`) and Type 4 processor status (`0x41`, `2800 MHz` fallback)
  - `Silicon/Qualcomm/QcomPkg/Library/SmBiosTableLib/SmBiosTable.c`: the uke-only `PcdSmBiosMaxDdrSpeed` setting reports the highest enabled DDR speed in SMBIOS Type 17 `ConfiguredMemoryClockSpeed` instead of the boot-time snapshot; live frequency is still managed dynamically by the Windows DDR governor
  - `PlatformBootManager.c`, `BootManager.c`, `MsBootOptionsLib.c`, `RamManager.c`
- `Resources/UkePatches/`:
  - `Common-Mu-uke.patch` + `UkeUfsSnapshot.{c,h}` for `Common/Mu` (`microsoft/mu_plus`)
  - `Basecore-uke.patch` for `Mu_Basecore` (`microsoft/mu_basecore`)
  - `Basecore-diag-reset-halt.patch` (optional debug halt patch; not applied by default)
  - `apply_uke_patches.sh`: applies submodule patches and builds `.aml` tables via `iasl` + `gen_pptt.py`
  - `patch_qcom_charger_cfg.py`: generates `Platforms/Xiaomi/ukePkg/Generated/QcomChargerCfg.cfg` from the user-extracted `Binaries/uke/RawFiles/QcomChargerCfg.cfg` (sets `PrintChargerAppDbgMsg = FALSE` and raises the boot-to-HLOS thresholds to 4800 mV; the original file and `SWFlashMinBattVoltageMv` are left untouched; invoked automatically by `build_uefi.py -d uke`)

## Proprietary Binaries Strictly Excluded

Per the repository's open-source licensing boundary, **no proprietary Qualcomm or Xiaomi binary blobs are distributed in this repository**:

- `Binaries/uke/` (Qualcomm XBL/UEFI DXE `.efi`/`.depex` binaries and `XhciDxe` / `XhciPciEmulationDxe`) must be extracted from the user's own Xiaomi Pad 7 stock `xbl.elf` / UEFI firmware (or upstream `Project-Silicium/Device-Binaries` where applicable).
- `Resources/DTBs/uke.dtb` must be extracted from the user's own stock Xiaomi Pad 7 `boot` / `vendor_boot` image.
- Prebuilt `.aml`, `.efi`, and `.img` artifacts are excluded.

## Build Outline (Linux Host)

```bash
git clone --recursive -b uke https://github.com/MuxYang/Mu-Silicium-uke.git
cd Mu-Silicium-uke

# 1. Apply uke submodule patches and compile ACPI ASL + PPTT tables (requires acpica-tools / iasl)
bash Resources/UkePatches/apply_uke_patches.sh

# 2. Populate user-extracted proprietary blobs locally:
#    - Binaries/uke/
#    - Resources/DTBs/uke.dtb

# 3. Build UEFI image (generates the off-mode charging config copy automatically)
python3 build_uefi.py -d uke -r DEBUG
```

## Off-mode charging

The uke-only `DeviceBootManagerLib` (`Platforms/Xiaomi/ukePkg/Library/PlatformBootManagerLib/`) enters the charging UI from `DeviceBootManagerAfterConsole()` at `TPL_APPLICATION`, after calling the ADSP PIL loader protocol exported by `UkeUsbHostDxe`. It waits on a 20 ms timer event instead of busy-stalling, checks the charger initialize result and shutdown/thermal/reset actions, restores the console and closes the KTZ8866 I2C handles before handing off to Windows, and leaves no NVRAM or ESP log behind. Charger debug output is disabled through `PrintChargerAppDbgMsg = FALSE` for QcomChargerDxe. ChargerExDxe prints through a direct debug interface that this config cannot suppress, so its interface pointer (and QcomChargerDxe's) is redirected only after an exact SHA-256 whitelist check of the loaded `.text` section; any other ROM version is left untouched.

For diagnostics, volatile runtime UEFI variables `UkeOffModeStatus` and `UkeOffModeDebug` (GUID `4B8F2C1A-9D3E-4F70-8A11-223344556677`) record the latest charging state, exit telemetry and whitelist verification result. They are not written to NVRAM.

## Modern Standby bring-up

Set `UKE_LPI_STAGE` (one digit, `0` through `4`) before running `bash Resources/UkePatches/apply_uke_patches.sh`. Each stage adds to the preceding one and generates matching `UkeDsdt.aml`, `UkeCpuCppc_amu.aml`, `PPTT.aml`, and `UkeGtdt.aml` (Always-On per-CPU timers).

| Stage | Additional idle state | CPU namespace |
|---|---|---|
| 0 | WFI only (`0xFFFFFFFF`) | `\_SB.CPU0` through `CPU7` |
| 1 (default) | Core pc (`0x40000003`) | Flat |
| 2 | Core rail-pc (`0x40000004`) | Flat |
| 3 | Cluster l3-off (`0x41000044`) | `\_SB.CLUS.CPU0` through `CPU7` |
| 4 | cx-ret (`0x41001344`), llcc-off (`0x4100B344`) | Clustered |

**Stage 1 already allows context loss.** Before moving deeper, verify eight PEP registrations, timer wake, power-button wake and repeated resume at the current depth. The Palawan FADT selects PSCI over SMC and `UkeGtdt.aml` marks the four per-CPU Generic Timers Always-On alongside the MMIO QTimer frame at `0x17421000`.

**Stages 3 and 4 require a cluster-aware PEP** (`uke-ppm-pep >= 1.0.0.22`, merged in `MuxYang/uke-woa-repository#40`). The DSDT and PPTT use container UID 16 and retain MADT processor UIDs 0–7.

The platform-wide `_OSC` acknowledges requested CPPC, CPPC2, platform-coordinated LPI and flexible CPPC address spaces (bits 5, 6, 7 and 14). The inspected ARM64 ACPI.sys (PE timestamp `E2285079`, checksum `CE8EA`) starts with `AcpiRootFeaturesSupported = 0x022DDE75`, which includes neither bit 7 nor bit 8. The tables keep `_LPI` visible independently. FxPPM's `DecodeArmIdleState` checks for FFH width 32, offset 0 and access size 3. Core context loss includes the local timer. Only rail-pc enables the parent, whose full register entry replaces the child PSCI parameter. See [ACPI 6.4 §§5.2.29, 6.2.11 and 8.4.4](https://uefi.org/sites/default/files/resources/ACPI_Spec_6_4_Jan22.pdf) and [Arm DEN0048C §3.1 and Appendix A](https://documentation-service.arm.com/static/63342b3bda191e7fe057d050).

### Wake resources

- **SPMI (`SPMI`)**: Resource 5 is PDC pin 1 (GSIV `0x201`), `_S0W = 0`.
- **Lid Hall (`HAL0`)**: `UkePdcWakeDxe` configures PDC pin 125 (GPIO 99) and `UkePeripherals.asl` exposes direct PDC GSIV `0x05F` (`ExclusiveAndWake`) for instant lid-open wake (`uke-hall >= 1.0.0.5`).
- **Magnetic Keyboard (`KBD0`)**: `UkePdcWakeDxe` configures PDC pin 145 (GPIO 116) and `UkePeripherals.asl` exposes direct PDC GSIV `0x116` (`ExclusiveAndWake`) for instant keypress/touchpad wake (`uke-kbd >= 1.0.0.40`).
- **USB PHY (`USBP`)**: Resources 0 and 1 remain I²C and reset GPIO; resources 2, 3 and 4 describe DP, DM and SS wake IRQs respectively. `USB0` and `UFN0` retain a single shared IRQ at `0xA5`.

See [Windows ACPI device wake and power policy](https://learn.microsoft.com/en-us/windows-hardware/drivers/bringup/device-power-management).

## Licensing

- Upstream `Mu-Silicium` framework: **BSD-2-Clause** — see [LICENSE](LICENSE).
- EDK II / Project Mu / `Platforms/Xiaomi/ukePkg/` / `Resources/UkePatches/`: **BSD-2-Clause-Patent** (preserving all upstream copyright and SPDX notices).

---

## 中文说明

本仓库基于 [Project-Silicium/Mu-Silicium](https://github.com/Project-Silicium/Mu-Silicium) `v3.8`（`f15cc43`）fork，提供 Xiaomi Pad 7（`uke`，SM7675）的 UEFI 平台包、自定义 USB/Pogo 上电 DXE、完整 ACPI ASL 源码、SM7675 PPTT 生成器及子模块源码补丁。

- **许可证边界**：主框架沿用上游 `BSD-2-Clause`（见 [LICENSE](LICENSE)），`ukePkg` / ACPI / DXE / 子模块补丁采用与 EDK II / Project Mu 一致的 `BSD-2-Clause-Patent`。
- **不含专有二进制**：本仓库严格不分发高通/小米专有 DXE（`Binaries/uke/`）及原厂 `Resources/DTBs/uke.dtb`，请按上方步骤从自有设备固件提取后本地编译。
- **关机充电**：`build_uefi.py -d uke` 会调用 `Resources/UkePatches/patch_qcom_charger_cfg.py`，从本地提取的 `Binaries/uke/RawFiles/QcomChargerCfg.cfg` 生成 `Platforms/Xiaomi/ukePkg/Generated/QcomChargerCfg.cfg`（关闭充电调试输出、将启动阈值调整为 4800 mV，不修改原文件，也不修改 `SWFlashMinBattVoltageMv`）。
- **配套仓库**：内核驱动见 [MuxYang/uke-woa-repository](https://github.com/MuxYang/uke-woa-repository)（MIT），用户态工具见 [MuxYang/uke-woa-tools](https://github.com/MuxYang/uke-woa-tools)（MIT）。
