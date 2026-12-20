#!/usr/bin/env python3
"""Fill the [ipsw] device identity in board.toml from a local IPSW.

The UniXNU IPSW reader selects a BuildManifest identity by DeviceClass,
ApBoardID and ApChipID. Those values are not known until the user supplies the
restore image, so board.toml starts with empty/zero placeholders. This script
reads only BuildManifest.plist from the IPSW zip (no extraction, no network)
and writes the three values:

    device_class = "d22ap"
    board_id = 0x06
    chip_id = 0x8015

It also reports the components the userdata step needs. Nothing is downloaded
and nothing is flashed.

Examples:
    python3 scripts/parse-ipsw.py --ipsw ~/Downloads/iPhone10,3_16.7.16_20H392_Restore.ipsw
    python3 scripts/parse-ipsw.py --ipsw ... --board-id 0x06 --check
"""
from __future__ import annotations

import argparse
import json
import plistlib
import re
import sys
import zipfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
DEFAULT_BOARD = ROOT / "board.toml"

# Public product -> (DeviceClass, ApBoardID) hints. The manifest remains the
# source of truth; the hint only breaks a tie when a universal IPSW carries
# more than one Erase identity for the product.
PRODUCT_HINTS = {
    "iPhone10,3": ("d22ap", 0x06),   # iPhone X (Global), D22AP
    "iPhone10,6": ("d221ap", 0x0E),  # iPhone X (GSM), D221AP
}

COMPONENTS_TO_REPORT = (
    "KernelCache",
    "DeviceTree",
    "StaticTrustCache",
    "Cryptex1,SystemTrustCache",
)
USERDATA_COMPONENTS = ("OS", "Cryptex1,SystemOS")


def hex_int(value) -> int:
    """BuildManifest stores ApBoardID/ApChipID as hex strings ("0x06")."""
    if isinstance(value, int):
        return value
    return int(str(value).strip(), 16)


def load_manifest(ipsw: Path) -> dict:
    if not ipsw.is_file():
        raise SystemExit(f"IPSW not found: {ipsw}")
    try:
        with zipfile.ZipFile(ipsw) as archive:
            return plistlib.loads(archive.read("BuildManifest.plist"))
    except zipfile.BadZipFile:
        raise SystemExit(f"{ipsw} is not a zip/IPSW")
    except KeyError:
        raise SystemExit(f"{ipsw} has no BuildManifest.plist")


def select_identity(manifest: dict, product: str, device_class: str | None,
                    board_id: int | None, chip_id: int | None) -> dict:
    products = manifest.get("SupportedProductTypes", [])
    if product not in products:
        raise SystemExit(
            f"this IPSW does not support {product}; supported: {', '.join(products) or 'none'}"
        )

    hint_class, hint_board = PRODUCT_HINTS.get(product, (None, None))
    expected_class = device_class or hint_class
    expected_board = board_id if board_id is not None else hint_board
    if not expected_class:
        classes = sorted({
            item.get("Info", {}).get("DeviceClass", "?")
            for item in manifest.get("BuildIdentities", [])
            if item.get("Info", {}).get("RestoreBehavior") == "Erase"
        })
        raise SystemExit(
            f"unknown DeviceClass for {product}; pass --device-class "
            f"(manifest Erase classes: {', '.join(classes) or 'none'})"
        )

    candidates = []
    for item in manifest.get("BuildIdentities", []):
        info = item.get("Info", {})
        if info.get("RestoreBehavior") != "Erase":
            continue
        if info.get("DeviceClass") != expected_class:
            continue
        item_board = hex_int(item.get("ApBoardID", "0x0"))
        item_chip = hex_int(item.get("ApChipID", "0x0"))
        if expected_board is not None and item_board != expected_board:
            continue
        if chip_id is not None and item_chip != chip_id:
            continue
        candidates.append(item)

    if not candidates:
        listed = [
            (item.get("Info", {}).get("DeviceClass"), item.get("ApBoardID"), item.get("ApChipID"))
            for item in manifest.get("BuildIdentities", [])
            if item.get("Info", {}).get("RestoreBehavior") == "Erase"
        ]
        raise SystemExit(
            f"no Erase identity for {product} device_class={expected_class} "
            f"board_id={expected_board!r}; manifest Erase identities: {listed}"
        )

    # A universal IPSW can list the same identity more than once; collapse
    # exact duplicates while keeping the first occurrence.
    unique = {}
    for item in candidates:
        key = (
            item.get("Info", {}).get("DeviceClass"),
            hex_int(item.get("ApBoardID", "0x0")),
            hex_int(item.get("ApChipID", "0x0")),
        )
        unique.setdefault(key, item)
    if len(unique) > 1:
        options = ", ".join(f"{cls}/board={board:#x}/chip={chip:#x}" for cls, board, chip in unique)
        raise SystemExit(
            f"several Erase identities match {product}: {options}; "
            "pass --board-id (and optionally --chip-id) to choose one"
        )
    return next(iter(unique.values()))


def set_key(text: str, section: str, key: str, rendered: str) -> str:
    """Replace key inside [section], inserting it if the section exists."""
    lines = text.splitlines(keepends=True)
    in_section = False
    section_end = None
    for index, line in enumerate(lines):
        stripped = line.strip()
        if stripped.startswith("[") and stripped.endswith("]"):
            if in_section:
                section_end = index
                break
            in_section = stripped == f"[{section}]"
            continue
        if in_section:
            match = re.match(rf"^(\s*){re.escape(key)}\s*=", line)
            if match:
                lines[index] = f"{match.group(1)}{key} = {rendered}\n"
                return "".join(lines)
    if in_section:
        if section_end is None:
            section_end = len(lines)
        lines.insert(section_end, f"{key} = {rendered}\n")
        return "".join(lines)
    if lines and not lines[-1].endswith("\n"):
        lines[-1] += "\n"
    lines.append(f"\n[{section}]\n{key} = {rendered}\n")
    return "".join(lines)


def main() -> int:
    parser = argparse.ArgumentParser(
        description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter
    )
    parser.add_argument("--ipsw", type=Path, required=True, help="local restore IPSW")
    parser.add_argument("--board", type=Path, default=DEFAULT_BOARD,
                        help=f"board.toml to update (default: {DEFAULT_BOARD})")
    parser.add_argument("--product", help="product type (default: [ipsw].product in board.toml)")
    parser.add_argument("--device-class", help="override DeviceClass (normally derived from product)")
    parser.add_argument("--board-id", help="override ApBoardID, hex (e.g. 0x06)")
    parser.add_argument("--chip-id", help="override ApChipID, hex (e.g. 0x8015)")
    parser.add_argument("--check", action="store_true", help="print the selection, do not write board.toml")
    parser.add_argument("--json", action="store_true", help="print a JSON summary")
    args = parser.parse_args()

    text = args.board.read_text(encoding="utf-8")
    current = {}
    try:
        import tomllib
        current = tomllib.loads(text).get("ipsw", {})
    except Exception:
        pass

    product = args.product or current.get("product") or "iPhone10,3"
    board_id = hex_int(args.board_id) if args.board_id else None
    chip_id = hex_int(args.chip_id) if args.chip_id else None

    manifest = load_manifest(args.ipsw)
    identity = select_identity(manifest, product, args.device_class, board_id, chip_id)
    info = identity.get("Info", {})
    device_class = info.get("DeviceClass")
    actual_board = hex_int(identity.get("ApBoardID", "0x0"))
    actual_chip = hex_int(identity.get("ApChipID", "0x0"))

    components = identity.get("Manifest", {})
    missing = [name for name in USERDATA_COMPONENTS if name not in components]
    if missing:
        raise SystemExit(
            f"the selected identity has no {', '.join(missing)} component; "
            "this IPSW cannot build the userdata image"
        )

    if not args.check:
        updated = text
        updated = set_key(updated, "ipsw", "device_class", json.dumps(device_class))
        updated = set_key(updated, "ipsw", "board_id", f"0x{actual_board:02X}")
        updated = set_key(updated, "ipsw", "chip_id", f"0x{actual_chip:04X}")
        args.board.write_text(updated, encoding="utf-8")
        try:
            import tomllib
            parsed = tomllib.loads(args.board.read_text(encoding="utf-8")).get("ipsw", {})
            assert parsed.get("device_class") == device_class
            assert parsed.get("board_id") == actual_board
            assert parsed.get("chip_id") == actual_chip
        except ImportError:
            pass
        except Exception as error:
            raise SystemExit(f"wrote {args.board} but it does not validate: {error}")

    summary = {
        "ipsw": str(args.ipsw),
        "product": product,
        "version": manifest.get("ProductVersion"),
        "build": manifest.get("ProductBuildVersion"),
        "device_class": device_class,
        "board_id": f"0x{actual_board:02X}",
        "chip_id": f"0x{actual_chip:04X}",
        "board": str(args.board),
        "written": not args.check,
        "components": {
            name: components.get(name, {}).get("Info", {}).get("Path")
            for name in (*COMPONENTS_TO_REPORT, *USERDATA_COMPONENTS)
            if name in components
        },
    }
    if args.json:
        print(json.dumps(summary, indent=2))
        return 0

    print(f"IPSW:         {args.ipsw}")
    print(f"Product:      {product}")
    print(f"Version:      {manifest.get('ProductVersion')} ({manifest.get('ProductBuildVersion')})")
    print(f"DeviceClass:  {device_class}")
    print(f"ApBoardID:    {actual_board:#04x}")
    print(f"ApChipID:     {actual_chip:#06x}")
    print(f"board.toml:   {args.board} ({'updated' if not args.check else 'check only, not written'})")
    print("Components:")
    for name, path in summary["components"].items():
        print(f"  {name:<28} {path}")
    if args.check:
        print("check only: board.toml was not modified")
    return 0


if __name__ == "__main__":
    sys.exit(main())
