#!/usr/bin/env bash
# Stage the cepheus CPU/GPU diagnostics (opt-in via cephsoc=1) for xnu-11215.
# cepheus_touch.c calls cepheus_soc_init()/cepheus_cpu_activity() unconditionally;
# both are inert unless boot-arg cephsoc=1 is present.
set -euo pipefail
here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
[[ -f bsd/conf/files ]] || { echo 'not an XNU source root' >&2; exit 1; }
install -m 0644 "$here/cepheus_soc.c" bsd/dev/cepheus_soc.c
install -m 0644 "$here/cepheus_soc.h" bsd/dev/cepheus_soc.h
install -m 0644 "$here/cepheus_cpu_policy.h" bsd/dev/cepheus_cpu_policy.h
echo "Staged cepheus SoC diagnostics (xnu-11215)"
