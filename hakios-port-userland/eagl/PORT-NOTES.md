# EAGL/GLES on alioth: what was ported, from where, and what is still unverified

Status: 2026-11-29, branch `hakios-eagl` (from `hakios-integrate`). Reference read at
`xiongnemo/hakios-alioth`, branch `alioth` @ `367a1f6`. The device tree there is
`devices/redmi-k40/` (Redmi K40 = alioth), so the K40 overlay **is** the alioth model.

## 1. Reference file -> our file

| reference (`devices/redmi-k40/overlays/userland/src/`, @367a1f6) | ours | state |
| --- | --- | --- |
| `eagl.c` (7 346 lines, 295 533 B) | `eagl/eagl.c` | verbatim + the hook in §3 + five `(Class)` casts |
| `gl_osmesa.c` (315 lines) | `eagl/gl_osmesa.c` | verbatim (needs `OSMesaHakiosCopy`, already in `mesa/patches/osmesa-hakios-copy.patch`) |
| `hakios.gl.h` (43 lines) | `eagl/hakios.gl.h` | verbatim (the K40 version: `create_shared`, `has_current`, `is_current`, `copy`) |
| `pvrtc.h` (192 lines) | `eagl/pvrtc.h` | verbatim (PVRTC decode used by `app_glCompressedTexImage2D`) |
| `ca_probe.c` (272 lines) | `eagl/ca_probe.c` | verbatim + one `(Class)` cast |
| `eagl_slots.txt` (414 lines) | `userland/eagl_slots.txt` | already ported, byte-identical |
| `mkeagl.py` (184 lines) | `userland/mkeagl.py` | already ported, byte-identical |
| `build.sh` lines 344-355 (the `python3 mkeagl.py` + `clang -dynamiclib` recipe) | `build-eagl.sh` | rewritten for this tree (`/usr/local/lib`, ad-hoc sign) |
| `gl_test.c`, `metal_test.m`, `inject*.c` | not needed / not ported | see §4 |

`eagl.c` is one library with two roles, chosen by `getprogname()` at load:
`backboardd` gets the CoreAnimation (window-server) methods, every other process gets
the application methods (`app_role`). That is why one `libhakios.gl.dylib` serves both.

## 2. What each part of `eagl.c` does (the pieces the goal names)

* **`EAGLContext`** - `eagl_init()` + `my_initWithAPI:` (and the app `initWithAPI:` /
  `initWithAPI:sharegroup:`) create a Mesa context through `hakios_gl_create()`
  (`gl_osmesa.c`), make it current, and install the function table from
  `mkeagl.py` (`getMacroContextPrivate` -> `e->table`, entry 0 = the context). The
  app role also puts the context in OpenGLES.framework's TLS slot 30, so the exported
  `gl*` symbols dispatch into our table.
* **`EAGLSharegroup`** - `app_sharegroup_APIs/debugLabel/dealloc`; contexts made with
  `-initWithAPI:sharegroup:` share Mesa objects via `hakios_gl_create_shared()`.
* **`CAEAGLLayer` / renderbuffer** - `storage_now()` (behind
  `-renderbufferStorage:fromDrawable:`) reads the layer's `bounds` and `contentsScale`,
  gives the bound `GL_RENDERBUFFER` ordinary storage, then makes `app_surfaces` (3)
  BGRA `IOSurface`s of that size and a texture per surface. `hakios_gl_surface_texture()`
  makes each texture the surface's own memory (`glEGLImageTargetTexture2DOES` with the
  surface ID; Mesa calls back through `hakios-drm` selector `0x7e`). The GPU draws
  straight into the IOSurface; no copy when that import works. `app_drawable` holds the
  ring and the layer.
* **`-presentRenderbuffer:`** - `present_now()` binds the application's renderbuffer as
  the read framebuffer and the next surface-texture as the draw framebuffer, blits with
  `glBlitFramebuffer(..., 0 0 w h, 0 h w 0, ...)` (turned over, so surface row 0 is the
  top), flushes, moves the surface seed (`seed_drawn()`), then hands the IOSurface to the
  layer with `-[CALayer setContents:]` inside a `CATransaction` on the main queue. That
  is the reference's backboardd handoff: CoreAnimation then composites the layer.
* **`-texImageIOSurface:` / `-attachImage:toCoreSurface:`** - the window-server half:
  the texture CoreAnimation binds becomes the IOSurface's memory (`surface_shared`), or
  a copied mirror; `surface_to_texture` / `target_to_surface` keep the two in step.
* **`CALayer`/`CAContext`** - there is no CAContext construction in the reference: it
  runs *inside* backboardd, whose own `CA::WindowServer` owns the context, and a client
  app's layer is the one UIKit gave it. `ca_probe.c` only reads `CAWindowServer` for
  refresh diagnostics. So the plumbing to port was the `bounds`/`contentsScale` read and
  the `setContents:`+CATransaction handoff, both in `eagl.c`.

## 3. The edits to `eagl.c` (everything else is verbatim)

The hook (three hunks):
1. `#include "hakios_show.h"`.
2. `static int show_panel;` next to `app_last`, set in `install()` from the environment
   (`EAGL_SHOW_PANEL`).
3. At the `handed:` label of `present_now()`: when `show_panel` is set, `glFinish()` and
   `hakios_show_surface(d->surface[i])`, which calls `HakiosGPU` selector `0x7f`
   (`kHakiosShow` -> `MiniIOMobileFramebufferShow`). This is the port's presentation:
   the kernel has no page-flip/CA composition of these surfaces yet, so a shell-run test
   asks for the frame to be copied to the panel. It is **off by default** so an
   application that loads the library does not overwrite the window server's screen.

Plus six `(Class)` casts on `objc_getClass()` (`eagl.c` lines 4925, 4983, 6586, 7102,
7342; `ca_probe.c` 190). The reference's older `xnu-clang` accepted `id` where a
`Class` is wanted; current Xcode clang makes that `-Wincompatible-pointer-types` an
error in C99. No behaviour changes.

`hakios_show.c` (new, 80 lines) is the only file with no reference counterpart.

## 4. Not ported, and why

* `inject.c` / `inject_ui.c` / the `kern.exec_inject` config: the reference's way to put
  `libhakios.gl.dylib` **inside backboardd**. The library's window-server half is
  built and works when loaded there, but this branch does not install an injection
  list; until it does, CoreAnimation keeps its own renderer and the proof of EAGL is
  `eagl_test` (client side) rather than every SpringBoard frame. `ca_probe.c` is only
  diagnostics.
* `metal_test.m`, `alioth_metal.m`, `alioth_mps.m`, AIR: Metal is explicitly out of scope.
* `gloss`/`ca` trace tools: not needed to compose; `gltrace=`, `glframes=` and
  `ca_probe=` boot-args are already in the ported `eagl.c`.

## 5. Build, install, run

```sh
# macOS / CI, after build-mesa.sh produced out/libOSMesa.8.dylib, out/gl.xml,
# out/exported-gl.txt:
IOS_SDK=~/theos/sdks/iPhoneOS16.5.sdk ./build-eagl.sh
#   -> out/libhakios.gl.dylib, out/eagl_test   (both ad-hoc signed)

# install (artifact dir from the userland workflow):
sudo tools/install-userland.sh <artifact-dir>
#   /usr/local/lib/libhakios.gl.dylib, /usr/local/bin/eagl_test
```

On the phone, over `usbsh` (boot the combined image with
`gpu=1 adreno_keep=1 gpu_irq=1 usb=2`):

```sh
DYLD_LIBRARY_PATH=/usr/local/lib /usr/local/bin/eagl_test 6
```

`eagl_test` loads `OpenGLES.framework` first (for `EAGLContext`) and then
`/usr/local/lib/libhakios.gl.dylib` (override with `HAKIOS_GL=`), makes a 360x800 pt
`CAEAGLLayer` at scale 3 (= 1080x2400 px) in a plain `CALayer`, creates
`EAGLContext` (API 2), calls `-renderbufferStorage:fromDrawable:`, and presents ~62
frames a second of four coloured quadrants plus a moving magenta triangle. It prints
`eagl_test:` lines for each step (renderer string, storage, framebuffer, frame number,
present result, a centre pixel) and leaves the last frame on the panel through 0x7f.

## 6. Verified here, and what still needs the macOS SDK and a boot

**Verified on this Linux host** (`check-host.sh`, host clang 23, no iOS SDK):

* `eagl_test.c` and `hakios_show.c` parse with the `check-shims/` declarations.
* all four EAGL C files (`eagl.c`, `gl_osmesa.c`, `ca_probe.c`, `hakios_show.c`)
  parse against a real `eagl_gen.h` from `mkeagl.py` (Khronos `gl.xml` + a CI
  `exported-gl.txt` from an earlier Mesa build), with the host-Darwin pthread
  difference suppressed. `mkeagl.py` recognised 30 `my_gl*` and 19 `app_gl*`
  functions and produced a 0x2148-byte table (fits the 0x440-entry `SLOTS`).

**Not verified here — needs macOS + iPhoneOS16.5.sdk, then a boot:**

* Compiling and linking for arm64 iOS, ad-hoc signing (`codesign`), and the
  generated header against **this** commit's libOSMesa (the local check used an
  older `tmpwork/ul7/exported-gl.txt`). The link will fail loudly if a
  `gl*` the table passes on is not exported.
* `OSMesaHakiosCopy` (`weak_import`, `osmesa-hakios-copy.patch`) and
  `_mesa_glapi_get_context` / `_mesa_glapi_set_context` / `_mesa_glapi_set_dispatch`
  from `libOSMesa.8.dylib` (used by `gl_osmesa.c`).
* `IOSurfaceCreate/GetBaseAddressOfPlane/GetBytesPerRow.../Lock/Unlock/IsInUse/
  GetSeed/SetValue/CopyValue/GetID`, `CF*`, `dispatch_*`, `sys_dcache_flush`,
  `pthread_main_np`, `pthread_mach_thread_np`, `task_threads`/`thread_get_state`
  and `arm_thread_state64_*` (the reference's watch-dog code) — all declared by
  the real SDK, stubbed in `check-shims/` here.
* `-[EAGLContext ...]` selector names on iOS 16.5 (20F66): `install()` logs a
  `hakios-gl: EAGLContext has no ...` line for any it cannot find; `eagl_test`
  then fails at `-initWithAPI:` with a clear line.
* the panel copy itself: `0x7f` needs `show()`'s user pointer to be the
  IOSurface's mapped base (it is), `rowBytes >= 4*width` (IOSurface aligns to 64)
  and the GPU finished (`present_now` does `glFinish()` first). The IOSurface
  path through `0x7e` has still not been exercised on the phone by any ported
  client; this is the first one that will.

