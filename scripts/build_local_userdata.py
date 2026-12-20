#!/usr/bin/env python3
"""Build a SHNGROOT userdata-root.img from a local IPSW without macOS.

The normal UniXNU path uses `hdiutil` to attach OS/SystemOS DMGs and copies the
raw /dev/rdisk devices. This script does the same entirely on Linux:

  IPSW (zip)
    -> BuildManifest.plist identity for iPhone10,3 / d22ap
    -> extract OS + Cryptex1,SystemOS members
    -> UDIF/LZFSE DMG: dmg2img (LZFSE-enabled build) -> raw disk
       raw APFS: use as-is
    -> write SHNGROOT manifest + OS window + SystemOS window
    -> userdata-root.json

It never flashes anything. AEA-encrypted members are detected and stop the
build with a clear error; this script has no Apple AEA key material.

Example (reusing already-converted raw files):
    python3 scripts/build_local_userdata.py \
      --ipsw /mnt/e/1/phone/mi9/iPhone10,3_16.7.16_20H392_Restore.ipsw \
      --os-raw /mnt/e/1/phone/mi9/work/ipsw-extract/os.raw \
      --systemos-raw /mnt/e/1/phone/mi9/work/ipsw-extract/087-86593-047.dmg \
      --dmg2img /tmp/dmg2img-citruz/dmg2img

Full extraction/conversion (no --os-raw/--systemos-raw):
    python3 scripts/build_local_userdata.py \
      --ipsw /mnt/e/1/phone/mi9/iPhone10,3_16.7.16_20H392_Restore.ipsw \
      --dmg2img /tmp/dmg2img-citruz/dmg2img

Note: Ubuntu's dmg2img 1.6.7 does NOT support LZFSE. Build the citruz fork
with `make dmg2img HAVE_LZFSE=1`, or pass a LZFSE-capable dmg2img path.
"""
from __future__ import annotations

import argparse
import hashlib
import json
import os
import plistlib
import shutil
import struct
import subprocess
import sys
import zipfile
from pathlib import Path

MIB = 1 << 20
CHUNK = 8 * MIB
MAGIC = b"SHNGROOT"
VERSION = 1
BLOCK = 512
READ_ONLY = 1


def hex_int(value) -> int:
    if isinstance(value, int):
        return value
    return int(str(value).strip(), 16)


def sha256_file(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as handle:
        while chunk := handle.read(CHUNK):
            digest.update(chunk)
    return digest.hexdigest()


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


def extract_member(archive: zipfile.ZipFile, member: str, destination: Path) -> Path:
    destination.parent.mkdir(parents=True, exist_ok=True)
    partial = destination.with_suffix(destination.suffix + ".partial")
    digest = hashlib.sha256()
    with archive.open(member) as source, partial.open("wb") as target:
        while chunk := source.read(CHUNK):
            target.write(chunk)
            digest.update(chunk)
    partial.rename(destination)
    print(f"extracted {member} -> {destination} "
          f"({destination.stat().st_size} B, sha256 {digest.hexdigest()})")
    return destination


def read_tail(path: Path, count: int) -> bytes:
    with path.open("rb") as handle:
        handle.seek(-count, os.SEEK_END)
        return handle.read(count)


def is_aea(path: Path) -> bool:
    with path.open("rb") as handle:
        head = handle.read(8)
    return head.startswith(b"AEA1") or head.startswith(b"AEA")


def is_raw_apfs(path: Path) -> bool:
    with path.open("rb") as handle:
        head = handle.read(64)
    # APFS container superblocks start with a 32-byte object header, so NXSB
    # is at offset 32 in a raw APFS image. Some images are already trimmed to
    # the container magic at offset 0.
    return head[:4] == b"NXSB" or head[32:36] == b"NXSB"


def is_hfs(path: Path) -> bool:
    """HFS+/HFSX volume header signatures are at byte 1024 of the volume."""
    with path.open("rb") as handle:
        handle.seek(1024)
        return handle.read(2) in (b"H+", b"HX")


def is_udif(path: Path) -> bool:
    if path.stat().st_size < 512:
        return False
    return read_tail(path, 512).startswith(b"koly")


def convert_with_dmg2img(dmg: Path, output: Path, dmg2img: str) -> Path:
    if output.is_file() and output.stat().st_size:
        print(f"reusing raw image {output} ({output.stat().st_size} B)")
        return output
    output.parent.mkdir(parents=True, exist_ok=True)
    partial = output.with_suffix(output.suffix + ".partial")
    partial.unlink(missing_ok=True)
    print(f"converting {dmg} -> {output} with {dmg2img}")
    result = subprocess.run(
        [dmg2img, "-i", str(dmg), "-o", str(partial)],
        capture_output=True, text=True,
    )
    if result.returncode != 0:
        partial.unlink(missing_ok=True)
        raise SystemExit(
            f"dmg2img failed (rc={result.returncode}).\n"
            f"{result.stdout[-2000:]}\n{result.stderr[-2000:]}\n"
            "Ubuntu dmg2img 1.6.7 lacks LZFSE; build the citruz fork with "
            "`make dmg2img HAVE_LZFSE=1` and pass --dmg2img."
        )
    partial.rename(output)
    verify_raw_disk(output)
    print(f"converted {output} ({output.stat().st_size} B, sha256 {sha256_file(output)})")
    return output


def verify_raw_disk(path: Path) -> None:
    """Accept raw APFS, HFS+/HFSX, or a GPT/MBR whole-disk image."""
    if is_raw_apfs(path) or is_hfs(path):
        return
    with path.open("rb") as handle:
        head = handle.read(512)
    if len(head) != 512 or head[510:512] != b"\x55\xaa" or head[446 + 4] != 0xEE:
        raise SystemExit(
            f"{path} is not raw APFS, HFS+/HFSX, and has no protective MBR; "
            "dmg2img output is incomplete or unsupported"
        )


def prepare_raw(member: Path, label: str, work: Path, dmg2img: str) -> Path:
    if is_aea(member):
        raise SystemExit(
            f"{label} is AEA (Apple Encrypted Archive); no key material is available. "
            "Stopping without writing an image. Use a macOS/hdiutil environment or "
            "provide the decrypted raw image explicitly."
        )
    if is_raw_apfs(member):
        print(f"{label}: raw APFS, using {member} directly")
        return member
    if is_udif(member):
        output = work / f"{label}.raw"
        return convert_with_dmg2img(member, output, dmg2img)
    # Some DMGs are uncompressed UDIF with a koly trailer; is_udif catches
    # them. Anything else unknown is refused rather than guessed.
    raise SystemExit(
        f"{label}: unsupported container (head={member.read_bytes()[:8]!r}, "
        f"tail={read_tail(member, 4)!r}); expected raw APFS or UDIF"
    )


def load_board(path: Path) -> dict:
    try:
        import tomllib
    except ImportError as error:
        raise SystemExit("Python 3.11+ is required for tomllib") from error
    return tomllib.loads(path.read_text(encoding="utf-8"))


def align_up(value: int, alignment: int) -> int:
    return (value + alignment - 1) // alignment * alignment


def build_image(windows: list[tuple[str, Path]], capacity: int, output: Path) -> dict:
    if output.exists():
        raise SystemExit(f"output exists: {output}; pass --force to replace it")
    output.parent.mkdir(parents=True, exist_ok=True)
    partial = output.with_suffix(output.suffix + ".partial")
    partial.unlink(missing_ok=True)

    total = MIB
    layout = []
    for name, path in windows:
        size = path.stat().st_size
        offset = align_up(total, MIB)
        layout.append((name, offset, size, path))
        total = offset + align_up(size, MIB)
    if total > capacity:
        raise SystemExit(
            f"image {total} B exceeds userdata capacity {capacity} B; refusing to build"
        )

    print(f"image bytes {total} ({total / 2**30:.2f} GiB), capacity {capacity} B")
    entries = []
    with partial.open("wb") as target:
        target.truncate(total)
        for name, offset, size, path in layout:
            print(f"window {name}: offset {offset:#x}, size {size}, source {path}")
            digest = hashlib.sha256()
            target.seek(offset)
            with path.open("rb") as source:
                remaining = size
                while remaining:
                    chunk = source.read(min(CHUNK, remaining))
                    if not chunk:
                        raise SystemExit(f"short read from {path}")
                    target.write(chunk)
                    digest.update(chunk)
                    remaining -= len(chunk)
            entries.append((name, offset, size, digest.digest()))

        header = bytearray(4096)
        header[0:8] = MAGIC
        struct.pack_into("<IIQ", header, 8, VERSION, len(entries), total)
        for index, (name, offset, size, digest) in enumerate(entries):
            struct.pack_into(
                "<32sQQII32s40s", header, 24 + 128 * index,
                name.encode(), offset, size, BLOCK, READ_ONLY, digest, bytes(40),
            )
        header[4064:4096] = hashlib.sha256(bytes(header[:4064])).digest()
        target.seek(0)
        target.write(header)
        target.flush()
        os.fsync(target.fileno())

    partial.rename(output)
    manifest_sha = hashlib.sha256(header).hexdigest()
    image_sha = sha256_file(output)
    report = {
        "image_bytes": total,
        "image_sha256": image_sha,
        "manifest_sha256": manifest_sha,
        "windows": [
            {"name": name, "offset": offset, "size": size, "sha256": digest.hex()}
            for name, offset, size, digest in entries
        ],
        "userdata_bytes": capacity,
        "flash_command": f"fastboot flash userdata {output}",
        "source": "local IPSW / Linux",
        "hardware_tested": False,
    }
    return report


def verify_image(image: Path, report: dict) -> None:
    with image.open("rb") as handle:
        header = handle.read(4096)
    if header[:8] != MAGIC:
        raise SystemExit("bad SHNGROOT magic")
    version, count, image_bytes = struct.unpack_from("<IIQ", header, 8)
    if version != VERSION or count != len(report["windows"]):
        raise SystemExit("bad SHNGROOT version/count")
    if image_bytes != image.stat().st_size or image_bytes != report["image_bytes"]:
        raise SystemExit("SHNGROOT image size mismatch")
    if hashlib.sha256(header[:4064]).digest() != header[4064:4096]:
        raise SystemExit("bad SHNGROOT manifest checksum")
    for index in range(count):
        name, offset, size, block, flags, digest = struct.unpack_from(
            "<32sQQII32s", header, 24 + 128 * index
        )
        entry = report["windows"][index]
        if (name.rstrip(b"\0").decode() != entry["name"]
                or offset != entry["offset"] or size != entry["size"]
                or block != BLOCK or flags != READ_ONLY
                or digest.hex() != entry["sha256"]):
            raise SystemExit(f"window {index} mismatch")
    print("verify: SHNGROOT magic, checksum, sizes and windows OK")


def main() -> int:
    parser = argparse.ArgumentParser(
        description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter
    )
    parser.add_argument("--ipsw", type=Path, required=True, help="local restore IPSW")
    parser.add_argument("--board", type=Path, default=Path("board.toml"),
                        help="board.toml (default: ./board.toml)")
    parser.add_argument("--product", default="iPhone10,3")
    parser.add_argument("--device-class", default="d22ap")
    parser.add_argument("--board-id", default="0x06")
    parser.add_argument("--chip-id", default="0x8015")
    parser.add_argument("--work", type=Path, default=Path("work/local-userdata"),
                        help="temporary/extracted image directory")
    parser.add_argument("--os-dmg", type=Path, help="reuse an extracted OS .dmg")
    parser.add_argument("--systemos-dmg", type=Path,
                        help="reuse an extracted SystemOS .dmg/raw APFS")
    parser.add_argument("--os-raw", type=Path, help="reuse an already converted OS raw disk")
    parser.add_argument("--systemos-raw", type=Path,
                        help="reuse an already converted SystemOS raw APFS")
    parser.add_argument("--dmg2img", default="dmg2img",
                        help="LZFSE-capable dmg2img executable")
    parser.add_argument("--output", type=Path,
                        default=Path("out/cepheus/userdata/userdata-root.img"))
    parser.add_argument("--force", action="store_true", help="replace an existing output")
    args = parser.parse_args()

    if args.output.exists() and not args.force:
        raise SystemExit(f"output exists: {args.output}; pass --force to replace it")
    args.work.mkdir(parents=True, exist_ok=True)

    if args.os_raw is None or args.systemos_raw is None:
        with zipfile.ZipFile(args.ipsw) as archive:
            manifest = plistlib.loads(archive.read("BuildManifest.plist"))
            identity = find_identity(
                manifest, args.product, args.device_class,
                hex_int(args.board_id), hex_int(args.chip_id),
            )
            components = identity["Manifest"]
            os_member = components["OS"]["Info"]["Path"]
            sys_member = components["Cryptex1,SystemOS"]["Info"]["Path"]
            print(f"identity: {identity['Info'].get('DeviceClass')} "
                  f"board={hex_int(identity.get('ApBoardID')):#x} "
                  f"chip={hex_int(identity.get('ApChipID')):#x}")
            print(f"OS member: {os_member}")
            print(f"SystemOS member: {sys_member}")
            os_dmg = args.os_dmg or extract_member(
                archive, os_member, args.work / Path(os_member).name
            )
            sys_dmg = args.systemos_dmg or extract_member(
                archive, sys_member, args.work / Path(sys_member).name
            )
    else:
        os_dmg = args.os_dmg
        sys_dmg = args.systemos_dmg

    if args.os_raw:
        os_raw = args.os_raw
        print(f"using supplied OS raw image {os_raw}")
        verify_raw_disk(os_raw)
    else:
        os_raw = prepare_raw(os_dmg, "OS", args.work, args.dmg2img)

    if args.systemos_raw:
        sys_raw = args.systemos_raw
        print(f"using supplied SystemOS raw image {sys_raw}")
        verify_raw_disk(sys_raw)
    else:
        sys_raw = prepare_raw(sys_dmg, "SystemOS", args.work, args.dmg2img)

    board = load_board(args.board)
    spec = board.get("userdata")
    if not spec:
        raise SystemExit("board.toml has no [userdata]")
    capacity = (spec["last_lba"] - spec["first_lba"] + 1) * spec.get("lba_bytes", 4096)
    report = build_image(
        [("OS", os_raw), ("SystemOS", sys_raw)],
        capacity,
        args.output,
    )
    verify_image(args.output, report)
    json_path = args.output.with_suffix(".json")
    report["source_ipsw"] = str(args.ipsw)
    report["os_raw_sha256"] = sha256_file(os_raw)
    report["systemos_raw_sha256"] = sha256_file(sys_raw)
    json_path.write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")
    print(f"wrote {args.output}")
    print(f"wrote {json_path}")
    print(f"image sha256: {report['image_sha256']}")
    print(f"manifest sha256: {report['manifest_sha256']}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
