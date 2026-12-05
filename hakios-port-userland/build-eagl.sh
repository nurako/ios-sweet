#!/usr/bin/env bash
#
# Build the EAGL half of the hakios GPU stack (macOS only):
#
#   out/libhakios.gl.dylib   Mesa/freedreno behind iOS's EAGLContext -- the reference's
#                            src/eagl.c + src/gl_osmesa.c + src/ca_probe.c, plus this port's
#                            hakios_show.c (present -> MiniIOMobileFramebufferShow, 0x7f)
#   out/eagl_test            a shell-run client: CAEAGLLayer + EAGLContext + IOSurface ring
#
# Everything here is generated from the reference tree's own files; see eagl/PORT-NOTES.md.
# build-mesa.sh must have produced out/libOSMesa.8.dylib, out/gl.xml and out/exported-gl.txt.
#
# Usage:
#   IOS_SDK=~/theos/sdks/iPhoneOS16.5.sdk ./build-eagl.sh
#   CLANG=$(xcrun --find clang) IOS_SDK=$(xcrun --sdk iphoneos --show-sdk-path) ./build-eagl.sh
set -euo pipefail
cd "$(dirname "$(readlink -f "$0")")"
ROOT=$(pwd)

find_sdk() {
	if [ -n "${IOS_SDK:-}" ]; then printf '%s\n' "$IOS_SDK"; return; fi
	if command -v xcrun >/dev/null 2>&1; then
		xcrun --sdk iphoneos --show-sdk-path 2>/dev/null && return
	fi
	return 1
}
find_clang() {
	if [ -n "${CLANG:-}" ]; then printf '%s\n' "$CLANG"; return; fi
	if command -v xcrun >/dev/null 2>&1; then xcrun --find clang; return; fi
	command -v clang
}

SDK=$(find_sdk) || {
	echo "build-eagl.sh: no iPhoneOS SDK. Set IOS_SDK (Theos) or use Xcode on macOS." >&2
	exit 2
}
CLANG_BIN=$(find_clang) || { echo "build-eagl.sh: no clang" >&2; exit 2; }
for f in out/libOSMesa.8.dylib out/gl.xml out/exported-gl.txt; do
	[ -f "$f" ] || { echo "build-eagl.sh: $f is missing; run ./build-mesa.sh first" >&2; exit 2; }
done

MIN_IOS=${MIN_IOS:-16.0}
LIBDIR=${LIBDIR:-/usr/local/lib}
CFLAGS=(-arch arm64 -isysroot "$SDK" -miphoneos-version-min="$MIN_IOS" -O2 -Wall -Wextra -fblocks)
mkdir -p obj out

echo "SDK:   $SDK"
echo "clang: $CLANG_BIN"

# The table of functions iOS's OpenGLES hands out through -[EAGLContext getMacroContextPrivate]:
# one entry per offset in userland/eagl_slots.txt, generated from the library we built (its
# gl.xml prototypes and the gl* names it exports), with the my_gl*/app_gl* functions of eagl.c.
python3 userland/mkeagl.py userland/eagl_slots.txt out/gl.xml out/exported-gl.txt eagl/eagl.c > obj/eagl_gen.h

"$CLANG_BIN" "${CFLAGS[@]}" -Iobj -Ieagl \
	-dynamiclib -install_name "$LIBDIR/libhakios.gl.dylib" \
	-framework CoreFoundation -framework IOKit -framework IOSurface -lobjc \
	out/libOSMesa.8.dylib \
	-o out/libhakios.gl.dylib \
	eagl/eagl.c eagl/gl_osmesa.c eagl/ca_probe.c eagl/hakios_show.c

"$CLANG_BIN" "${CFLAGS[@]}" -Ieagl \
	-framework CoreFoundation -framework IOKit -framework IOSurface -framework QuartzCore -lobjc \
	out/libOSMesa.8.dylib \
	-o out/eagl_test \
	eagl/eagl_test.c

# The dylib and the test find Mesa by its install name; /usr/local/lib is where the root
# installs it (tools/install-userland.sh) and what the run command puts on DYLD_LIBRARY_PATH.
mesa_id=$(otool -D out/libOSMesa.8.dylib | sed -n '2p' | tr -d '[:space:]')
if [ -n "$mesa_id" ] && [ "$mesa_id" != "$LIBDIR/libOSMesa.8.dylib" ]; then
	install_name_tool -change "$mesa_id" "$LIBDIR/libOSMesa.8.dylib" out/libhakios.gl.dylib
	install_name_tool -change "$mesa_id" "$LIBDIR/libOSMesa.8.dylib" out/eagl_test
fi

if command -v ldid >/dev/null 2>&1; then
	ldid -S out/libhakios.gl.dylib out/eagl_test
	echo "signed (ad-hoc, ldid)"
elif command -v codesign >/dev/null 2>&1; then
	codesign -f -s - out/libhakios.gl.dylib out/eagl_test
	echo "signed (ad-hoc, codesign)"
else
	echo "note: no ldid/codesign; the files are unsigned (fine for miniamfi)" >&2
fi

ls -l out/libhakios.gl.dylib out/eagl_test
