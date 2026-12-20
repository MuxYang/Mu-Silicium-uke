#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Raise the off-mode charging boot thresholds in the user-extracted
Binaries/uke/RawFiles/QcomChargerCfg.cfg file.

The file lives in the user-provided (untracked) Binaries/uke tree, so the
repository cannot carry the modified copy directly.  build_uefi.py invokes
this script automatically for -d uke; it is idempotent and does nothing when
the proprietary tree has not been populated yet.
"""

from pathlib import Path
import re
import sys

ROOT = Path(__file__).resolve().parents[2]
DEFAULT_CFG = ROOT / "Binaries" / "uke" / "RawFiles" / "QcomChargerCfg.cfg"
THRESHOLD_MV = 4800
FIELDS = (
    "SWFlashMinBattVoltageMv",
    "BootToHLOSThresholdInMv",
    "DCInBootToHLOSThresholdInMv",
)
PATTERN = re.compile(
    r"(?m)^(" + "|".join(FIELDS) + r")[ \t]*=[ \t]*\d+([ \t]*\r?)$"
)


def main() -> int:
    cfg_path = Path(sys.argv[1]) if len(sys.argv) > 1 else DEFAULT_CFG
    if not cfg_path.is_file():
        print(f"[uke] QcomChargerCfg.cfg not found at {cfg_path}; skipping off-mode threshold patch.")
        return 0

    text = cfg_path.read_bytes().decode("utf-8")
    patched, count = PATTERN.subn(rf"\1 = {THRESHOLD_MV}\2", text)
    if patched == text:
        print(f"[uke] QcomChargerCfg.cfg thresholds already set to {THRESHOLD_MV} mV (or fields missing): {cfg_path}")
        return 0

    cfg_path.write_bytes(patched.encode("utf-8"))
    print(f"[uke] Patched {count} QcomChargerCfg.cfg threshold entries to {THRESHOLD_MV} mV: {cfg_path}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
