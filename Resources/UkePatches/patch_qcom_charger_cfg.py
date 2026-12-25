#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Generate a patched QcomChargerCfg.cfg for the uke off-mode charging UI.

The source file lives in the user-provided (untracked) Binaries/uke tree and is
never modified.  build_uefi.py invokes this script automatically for -d uke;
the patched copy is written to Platforms/Xiaomi/ukePkg/Generated/ and that
copy is what ukePkg/Include/RAW.inc embeds into the firmware.

Only the following settings are changed:
  * PrintChargerAppDbgMsg = FALSE  (silence charger debug output without
    patching proprietary DXE images in memory)
  * BootToHLOSThresholdInMv and DCInBootToHLOSThresholdInMv -> 4800 mV so the
    stock charger app does not immediately boot to HLOS while charging.

SWFlashMinBattVoltageMv is deliberately left at the stock value: raising it to
4800 mV would exceed the single-cell 4.50 V limit and can prevent charger
firmware loading.
"""

from pathlib import Path
import re
import sys

ROOT = Path(__file__).resolve().parents[2]
DEFAULT_INPUT = ROOT / "Binaries" / "uke" / "RawFiles" / "QcomChargerCfg.cfg"
DEFAULT_OUTPUT = ROOT / "Platforms" / "Xiaomi" / "ukePkg" / "Generated" / "QcomChargerCfg.cfg"
THRESHOLD_MV = 4800
NUMERIC_FIELDS = (
    "BootToHLOSThresholdInMv",
    "DCInBootToHLOSThresholdInMv",
)
NUMERIC_PATTERN = re.compile(
    r"(?m)^(" + "|".join(NUMERIC_FIELDS) + r")[ \t]*=[ \t]*\d+([ \t]*\r?)$"
)
DEBUG_PATTERN = re.compile(
    r"(?m)^(PrintChargerAppDbgMsg)[ \t]*=[ \t]*(?:TRUE|FALSE)([ \t]*\r?)$"
)


def main() -> int:
    src = Path(sys.argv[1]) if len(sys.argv) > 1 else DEFAULT_INPUT
    dst = Path(sys.argv[2]) if len(sys.argv) > 2 else DEFAULT_OUTPUT
    if not src.is_file():
        print(f"[uke] QcomChargerCfg.cfg not found at {src}; skipping generated off-mode config.")
        return 0

    text = src.read_bytes().decode("utf-8")
    patched, numeric_count = NUMERIC_PATTERN.subn(rf"\1 = {THRESHOLD_MV}\2", text)
    patched, debug_count = DEBUG_PATTERN.subn(r"\1 = FALSE\2", patched)
    if "SWFlashMinBattVoltageMv" in patched:
        # Keep the stock value; only report it for diagnostics.
        match = re.search(r"(?m)^SWFlashMinBattVoltageMv[ \t]*=[ \t]*(\d+)", patched)
        if match:
            print(f"[uke] Keeping stock SWFlashMinBattVoltageMv = {match.group(1)} mV")

    if patched == text and dst.is_file() and dst.read_bytes() == text.encode("utf-8"):
        print(f"[uke] Generated QcomChargerCfg.cfg is up to date: {dst}")
        return 0

    dst.parent.mkdir(parents=True, exist_ok=True)
    dst.write_bytes(patched.encode("utf-8"))
    print(
        f"[uke] Generated {dst} from {src} "
        f"(threshold entries={numeric_count}, PrintChargerAppDbgMsg={debug_count})"
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
