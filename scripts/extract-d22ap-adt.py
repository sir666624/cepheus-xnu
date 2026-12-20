#!/usr/bin/env python3
"""Extract the real iPhone X (D22AP) base ADT from a local IPSW.

This is the local-file counterpart of scripts/get-base-d22ap.sh: it reads
Firmware/all_flash/DeviceTree.d22ap.im4p out of the user-supplied IPSW, unwraps
the IM4P container, LZFSE-decompresses it, verifies the /product node that
mkadt.py needs, and writes scripts/base-d22ap.adt.

Nothing is downloaded and nothing is flashed.

Example:
    python3 scripts/extract-d22ap-adt.py \
      --ipsw E:/1/phone/mi9/iPhone10,3_16.7.16_20H392_Restore.ipsw
"""
from __future__ import annotations

import argparse
import hashlib
import plistlib
import sys
import zipfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "scripts"))

import adt  # noqa: E402


def hex_int(value) -> int:
    if isinstance(value, int):
        return value
    return int(str(value).strip(), 16)


def find_identity(manifest: dict, product: str, device_class: str,
                  board_id: int, chip_id: int) -> dict:
    if product not in manifest.get("SupportedProductTypes", []):
        raise SystemExit(
            f"IPSW does not support {product}; supported: "
            f"{', '.join(manifest.get('SupportedProductTypes', [])) or 'none'}"
        )
    for item in manifest.get("BuildIdentities", []):
        info = item.get("Info", {})
        if (info.get("DeviceClass") == device_class
                and info.get("RestoreBehavior") == "Erase"
                and hex_int(item.get("ApBoardID", "0x0")) == board_id
                and hex_int(item.get("ApChipID", "0x0")) == chip_id):
            return item
    raise SystemExit(
        f"no Erase identity for {product} / {device_class} / "
        f"board={board_id:#x} / chip={chip_id:#x}"
    )


def main() -> int:
    parser = argparse.ArgumentParser(
        description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter
    )
    parser.add_argument("--ipsw", type=Path, required=True, help="local restore IPSW")
    parser.add_argument("--output", type=Path, default=ROOT / "scripts" / "base-d22ap.adt",
                        help="output raw ADT (default: scripts/base-d22ap.adt)")
    parser.add_argument("--product", default="iPhone10,3")
    parser.add_argument("--device-class", default="d22ap")
    parser.add_argument("--board-id", default="0x06")
    parser.add_argument("--chip-id", default="0x8015")
    args = parser.parse_args()

    if not args.ipsw.is_file():
        raise SystemExit(f"IPSW not found: {args.ipsw}")

    with zipfile.ZipFile(args.ipsw) as archive:
        manifest = plistlib.loads(archive.read("BuildManifest.plist"))
        identity = find_identity(
            manifest, args.product, args.device_class,
            hex_int(args.board_id), hex_int(args.chip_id),
        )
        member = identity["Manifest"]["DeviceTree"]["Info"]["Path"]
        data = archive.read(member)

    payload, info = adt.im4p_payload(data)
    if info.get("encrypted"):
        raise SystemExit("DeviceTree IM4P is encrypted (KBAG present); cannot extract")
    root, end = adt.parse(payload)
    if end > len(payload):
        raise SystemExit(f"ADT parse overran the buffer: {end} > {len(payload)}")
    product = next((child for child in root.children if child.name == "product"), None)
    if product is None:
        raise SystemExit("ADT has no /product node; mkadt.py cannot use it")
    props = [(name, value) for name, flags, value in product.props
             if name not in ("name", "AAPL,phandle") and not flags]

    args.output.parent.mkdir(parents=True, exist_ok=True)
    args.output.write_bytes(payload)
    digest = hashlib.sha256(payload).hexdigest()

    print(f"IPSW:       {args.ipsw}")
    print(f"version:    {manifest.get('ProductVersion')} ({manifest.get('ProductBuildVersion')})")
    print(f"identity:   {identity['Info'].get('DeviceClass')} "
          f"board={hex_int(identity.get('ApBoardID')):#x} "
          f"chip={hex_int(identity.get('ApChipID')):#x}")
    print(f"member:     {member} ({len(data)} bytes)")
    print(f"IM4P:       type={info.get('type')} desc={info.get('desc')} encrypted={info.get('encrypted')}")
    print(f"ADT:        {len(payload)} bytes, nprops={len(root.props)}, "
          f"nchildren={len(root.children)}, product_props={len(props)}")
    print(f"wrote:      {args.output}")
    print(f"sha256:     {digest}")
    print("product properties:")
    for name, value in props:
        print(f"  {name:<28} {adt.fmt(value)}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
