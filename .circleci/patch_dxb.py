#!/usr/bin/env python3
import pathlib, sys

p = pathlib.Path(sys.argv[1])
s = p.read_text()

old_arch = 'ARCHS="x86_64 arm64e" VALID_ARCHS="x86_64 arm64e"'
new_arch = 'ARCHS="x86_64 arm64e arm64" VALID_ARCHS="x86_64 arm64e arm64"'
assert s.count(old_arch) == 1, 'arch line layout changed'
s = s.replace(old_arch, new_arch)

needle = '                warning "Skipping patch ${PATCH} (already upstream, previously applied, or malformed): ${APPLY_CHECK}"\n'
assert needle in s, 'build.sh patches() layout changed; update the fatal-patch hook'
if 'our patch does not apply' not in s:
    s = s.replace(
        needle,
        needle
        + '                case "$(basename "${PATCH}")" in *0287-sweet-memory-excluded-ranges.patch) error "our patch does not apply: ${PATCH}"; exit 1 ;; esac\n',
    )
assert 'our patch does not apply' in s
p.write_text(s)
print('patched build.sh: arch + fatal 0287 patch hook')
