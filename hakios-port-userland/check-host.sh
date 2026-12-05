#!/usr/bin/env bash
#
# The checks that can be run on a Linux host without the iOS SDK:
#   * C syntax of the DRM client and the OSMesa adapter via check-shims/
#   * gl_test syntax (format warnings for uint64_t are expected on Linux)
#   * shell/Python syntax, and the CI patch against the real userland.yml
#
# It does NOT build Mesa, link, sign or run anything for iOS.
set -euo pipefail
cd "$(dirname "$(readlink -f "$0")")"

CC=${CC:-clang}
command -v "$CC" >/dev/null 2>&1 || { echo "check-host.sh: $CC not found" >&2; exit 2; }

"$CC" -fsyntax-only -Wall -Wextra -I check-shims -include check-shims/compat.h \
	-I hakios-drm hakios-drm/hakios.drm.c
echo 'check-host.sh: hakios.drm.c syntax OK'

"$CC" -fsyntax-only -Wall -Wextra -I check-shims userland/gl_test.c
echo 'check-host.sh: gl_test.c syntax OK (uint64_t format warnings are Linux-only)'

"$CC" -fsyntax-only -Wall -Wextra -I check-shims userland/gl_osmesa.c
echo 'check-host.sh: gl_osmesa.c syntax OK'

# The EAGL library's four C files (the ported reference plus hakios_show.c) parse with a table
# generated from Mesa's gl.xml and an exported-gl list. Those two files come from a Mesa build
# (out/), so this runs only where one is present; on a fresh Linux checkout it is skipped.
if [ -f out/gl.xml ] && [ -f out/exported-gl.txt ]; then
	mkdir -p obj
	python3 userland/mkeagl.py userland/eagl_slots.txt out/gl.xml out/exported-gl.txt eagl/eagl.c > obj/eagl_gen.h
	# (host pthread_t is an integer and Darwin's is a pointer: those two warnings are the host's)
	"$CC" -fsyntax-only -fblocks -Wall -Wextra -Wno-int-conversion -Wno-incompatible-pointer-types \
		-Wno-pointer-integer-compare -Wno-conditional-type-mismatch -Wno-cast-function-type-mismatch \
		-Wno-frame-address -Wno-unused-function -Wno-unused-but-set-variable \
		-I obj -I check-shims -include check-shims/compat.h \
		eagl/eagl.c eagl/gl_osmesa.c eagl/ca_probe.c eagl/hakios_show.c
	echo 'check-host.sh: EAGL sources syntax OK (against the Mesa gl.xml table)'
else
	echo 'check-host.sh: EAGL full parse skipped (no out/gl.xml + out/exported-gl.txt; run build-mesa.sh first)'
fi

"$CC" -fsyntax-only -Wall -Wextra -I check-shims eagl/hakios_show.c
echo 'check-host.sh: eagl/hakios_show.c syntax OK'

# The ObjC casts of objc_msgSend are the SDK's own pattern; host clang 23 warns
# about them (-Wcast-function-type-mismatch), the iOS compiler does not.
"$CC" -fsyntax-only -Wall -Wextra -Wno-cast-function-type-mismatch -I check-shims eagl/eagl_test.c
echo 'check-host.sh: eagl/eagl_test.c syntax OK'

for s in *.sh; do bash -n "$s"; done
echo 'check-host.sh: shell syntax OK'

python3 -m py_compile userland/mkeagl.py
rm -rf userland/__pycache__
echo 'check-host.sh: mkeagl.py OK'

if [ -f ../../ios-sweet-main/.github/workflows/userland.yml ]; then
	tmp=$(mktemp -d)
	mkdir -p "$tmp/.github/workflows"
	cp ../../ios-sweet-main/.github/workflows/userland.yml "$tmp/.github/workflows/"
	git -C "$tmp" init -q
	git -C "$tmp" add .
	git -C "$tmp" -c user.email=check@example -c user.name=check commit -qm base
	git -C "$tmp" apply --check "$(pwd)/userland.yml.patch"
	rm -rf "$tmp"
	echo 'check-host.sh: userland.yml.patch applies'
else
	echo 'check-host.sh: ios-sweet-main/workflows/userland.yml not present; patch not checked'
fi
