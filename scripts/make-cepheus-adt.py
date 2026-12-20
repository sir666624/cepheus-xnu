#!/usr/bin/env python3
"""UniXNU ADT step for cepheus (Redmi K20 Pro / Mi 9T Pro, SM8150).

cepheus is the same SM8150 silicon as guacamole (OnePlus 7 Pro); only the
board compatible string and the panel resolution differ (1080x2340). The
UniXNU payload driver passes the generic ADT flags (chip-id, owned-memory-size,
root-match UUID, CPU registers, PSCI method, trust cache, ...). The cepheus
hardware profile in mkadt.py owns those values; accept the flags and generate
the D22AP/cepheus tree with the requested DRAM size.

The iPhone X /chosen node carries the NVRAM bank properties. mkadt.py only
copies /product from the base tree, so merge those properties here.
"""
import argparse
import os
import subprocess
import sys
from pathlib import Path


def merge_chosen_nvram(output, base):
    sys.path.insert(0, str(Path(__file__).resolve().parent))
    import adt

    base_path = Path(base)
    out_path = Path(output)
    if not base_path.is_file():
        print(f"warning: base ADT missing: {base_path}", file=sys.stderr)
        return
    base_root, _ = adt.parse(base_path.read_bytes())
    out_root, _ = adt.parse(out_path.read_bytes())

    def chosen(root):
        for child in root.children:
            if child.name == "chosen":
                return child
        return None

    base_chosen = chosen(base_root)
    out_chosen = chosen(out_root)
    if base_chosen is None or out_chosen is None:
        print("warning: /chosen missing; nvram not merged", file=sys.stderr)
        return

    wanted = {"nvram-bank-size", "nvram-bank-count",
              "nvram-current-bank", "nvram-proxy-data"}
    existing = {name for name, _flags, _value in out_chosen.props}
    added = []
    for name, flags, value in base_chosen.props:
        if name in wanted and name not in existing:
            out_chosen.props.append((name, flags, value))
            added.append(name)
    out_path.write_bytes(adt.serialize(out_root))
    print("merged /chosen nvram properties: " + (", ".join(added) if added else "none"))


def main():
    parser = argparse.ArgumentParser(add_help=False)
    parser.add_argument("--output", required=True)
    parser.add_argument("--dram-size", default="0xc0000000")
    parser.add_argument("--owned-memory-size", type=lambda value: int(value, 0))
    parser.add_argument("--base-d22ap", default=None,
                        help="path to base-d22ap.adt (iPhone X artifact)")
    known, _unknown = parser.parse_known_args()
    tool = Path(__file__).resolve().parent / "mkadt.py"
    command = [sys.executable, str(tool), known.output, "--device", "cepheus",
               "--dram-size", known.dram_size]
    if known.owned_memory_size is not None:
        command += ["--owned-memory-size", str(known.owned_memory_size)]
    # Optional isolation-test knob; unset by default so the board default tree
    # is unchanged.
    wifi_addr = os.environ.get("CEPHESUS_WIFI_ADDR")
    if wifi_addr:
        command += ["--wifi-addr", wifi_addr]
    canvas = os.environ.get("CEPHESUS_CANVAS")
    if canvas:
        command += ["--canvas", canvas]
    display_scale = os.environ.get("CEPHESUS_DISPLAY_SCALE")
    if display_scale:
        command += ["--display-scale", display_scale]
    base = (known.base_d22ap or os.environ.get("UNIXNU_D22AP_ADT")
            or str(Path(__file__).resolve().parent / "base-d22ap.adt"))
    if known.base_d22ap is not None:
        env = dict(os.environ)
        env["UNIXNU_D22AP_ADT"] = known.base_d22ap
        subprocess.run(command, check=True, env=env)
    else:
        subprocess.run(command, check=True)
    merge_chosen_nvram(known.output, base)

    fw = os.environ.get("CEPHESUS_GPU_FW")
    if fw:
        raph = Path("/home/ubuntu/UniXNU-raphael")
        tool = raph / "tools" / "adt-gpufw.py"
        tmp = Path(str(known.output) + ".gpu")
        env = dict(os.environ, PYTHONPATH=str(raph / "scripts"))
        subprocess.run(
            [sys.executable, str(tool), str(known.output), str(tmp),
             "--fw", fw, "--zap", fw, "--gpu", "a640"],
            check=True, env=env,
        )
        os.replace(tmp, known.output)
        print("injected A640 GPU firmware into", known.output)


if __name__ == "__main__":
    main()
