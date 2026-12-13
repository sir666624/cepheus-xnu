# cepheus xnu-11215 kernel CI bundle

This directory is a **minimal GitHub repository** for the macOS kernel build.
It contains only what blacktop's `darwin-xnu-build` needs:

```text
xnu/patches-11215/            the full raphael Heartwood series + 0263
.github/workflows/xnu-11215-cepheus.yml
tools/xnu-cc.py               error-summary helper used by the workflow
```

It does **not** contain Apple SDK/KDK files, the iOS root, the kernel artifact,
or anything that is flashed to the phone.  The workflow builds and uploads a
kernel; it never touches a device.

## 1. Put it on GitHub

From this directory (after extracting the zip):

```sh
git init
git add -A
git commit -m "cepheus xnu-11215 / A640 kernel patches"
git branch -M main
git remote add origin https://github.com/<YOUR-ACCOUNT>/<YOUR-REPO>.git
git push -u origin main
```

A private repository is fine.  Actions on private repositories consume the
account's included minutes; the workflow caches host tools and ccache.

## 2. Run the workflow

GitHub -> **Actions** -> **cepheus kernel (xnu-11215, iOS 18)** ->
**Run workflow**.

Defaults that match this port:

| Input | Value |
| --- | --- |
| `macos_version` | `15.3` (the only xnu-11215 series in the workflow) |
| `xcode_version` | empty (the workflow picks Xcode 16.2) |
| `kernel_config` | `DEVELOPMENT` |
| `machine_config` | `SWEET` |
| `keep_going` | `true` |

The workflow applies its own `dxb` fixes first, then every
`xnu/patches-11215/*.patch` in filename order.  A patch that does not apply is
fatal for the `0*`/`sweet-*` series (the workflow patches `dxb/build.sh` to
enforce this), so a green run means 0261 and 0263 applied.

## 3. Download the kernel

When the run is green:

1. Open the run -> **Artifacts** -> `xnu-kernel`.
2. Extract it.  It contains `kernel.development` (or `kernel.release`) and
   `SHA256SUMS`.
3. Copy the kernel to the cepheus payload input:

```powershell
Copy-Item .\kernel.development `
  E:\1\phone\mi9\repos\UniXNU-cepheus1\inputs\cepheus\kernel.macho -Force
Get-FileHash E:\1\phone\mi9\repos\UniXNU-cepheus1\inputs\cepheus\kernel.macho -Algorithm SHA256
```

Then rebuild the payload and slim boot in WSL:

```sh
cd /mnt/e/1/phone/mi9/repos/UniXNU-cepheus1
python3 scripts/build-payload.py
# then build the boot image with the board's bootimg geometry
```

## 4. If the build fails

The run summary shows the first compile errors and the fatal patch, if any.
Download the `xnu-buildtree` artifact (`buildtree.tgz`, includes
`out/build.log.gz`, `out/errors.txt`, `out/link-errors.txt`) and send the
following:

```text
run URL
kernel_config / machine_config
the first "error:" lines
build.log.gz
```

Do **not** upload the macOS SDK's private `Kernel.framework` headers or any
Apple KDK content.  The workflow deliberately excludes them from
`buildtree.tgz`.
