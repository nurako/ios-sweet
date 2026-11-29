# CI workflows

Two manual-only workflows live here. Nothing in this repository triggers them
on push: a dispatch costs a macOS runner (and on `self-hosted`, the VM that is
also the development host).

| workflow | what it builds | artifact | tools that consume it |
| --- | --- | --- | --- |
| `xnu.yml` | iOS-16-era XNU (macOS 13.5 / xnu-8796) through blacktop's `dxb` at SHA `6639065`, with the numbered patches in `xnu/patches/` | `xnu-kernel` (kernel.development.sweet, KDK libs, `SHA256SUMS`), `xnu-buildtree` (`buildtree.tgz`) | `tools/mkpayload.py` (`xnu-kernel`), `tools/regen-0200.sh --run <id>` (`xnu-buildtree`) |
| `userland.yml` | Mesa 25.0.7 (`libOSMesa.8.dylib`), `gl_test`, `gpucheck-cli`, `usbsh`, `usbmux`, optional `sweet-autorun`, all arm64 iOS 16, ad-hoc signed | `hakios-userland` (flat `artifacts/` dir) | `tools/install-userland.sh` |

## Dispatching

Both workflows take a `runner` input, so the same file builds on either host.

```sh
# GitHub-hosted macos-15-intel (Xcode 16 image), the default
gh workflow run xnu.yml -R nurako/ios-sweet --ref hakios-integrate \
  -f runner=macos-15-intel

# the self-hosted macOS 26.7.3 / Xcode 26.5 VM
gh workflow run xnu.yml -R nurako/ios-sweet --ref hakios-integrate \
  -f runner=self-hosted

# userland has no kernel/machine knobs, only the runner
gh workflow run userland.yml -R nurako/ios-sweet --ref hakios-integrate \
  -f runner=self-hosted

gh run watch <id> -R nurako/ios-sweet
gh run download <id> -R nurako/ios-sweet -n xnu-kernel -D /tmp/xnu-kernel
```

`self-hosted` must be the exact label; a comma-separated label list is passed
through to `runs-on` but is treated as "not self-hosted" for cache decisions.

## Where the time actually goes

Measured from the Actions API (`/runs/<id>/jobs` step timestamps), not guessed.
Hosted numbers are `macos-15-intel`; self-hosted is the macOS 26 VM.

| step | hosted, cold tree (46157605089) | hosted, warm-ish (46155313102) | self-hosted (46242110803) |
| --- | --- | --- | --- |
| `build.sh` (Build) | **13m35s** | **7m47s** | **4m02s** |
| Stash KDK for the cache | 1m42s | 30s | skipped |
| Save dxb cache (post step) | 1m34s (failed: key taken) | 12s | skipped |
| Restore KDK cache + install | 1m11s + 43s | 44s + 27s | skipped |
| `Deps` (`brew install`) | 38s | 18s | 2s (was **62m** on 46232972420) |
| Package build tree | 7s | 5s | 3s |
| upload `xnu-kernel` | 8s | 7s | 19s |

| userland step | warm (46151892899) | cold (45964823352) |
| --- | --- | --- |
| llvm (`brew install llvm`) | **48s** | 50s |
| Build Mesa (ninja) | 21s | **4m41s** |
| Cache Theos+SDK restore | 13s | 11s |
| Cache Mesa tree restore | 12s | 1s (miss) |
| Mesa build dependencies | 7s | 8s |
| everything else | < 5s each | < 5s each |

Two conclusions drove the changes:

1. The kernel compile is not parallelisable further (serialised bootstrap/iig/
   link), so the levers are *not building* and *not moving bytes*.
2. GitHub's per-repo cache quota is 10 GB. On 2026-11-29 the repo held
   **10,256 MB**: 20 `dxb-*` trees at ~450 MB each, one 825 MB KDK, three
   128 MB Mesa trees. Hosted runs therefore never got a `dxb` hit — the entry
   for the previous patch set was evicted by the next save (and one save lost
   the race outright: "Unable to reserve cache ... another job may be
   creating this cache").

## What the caches mean

`xnu.yml`

* `kdk-macOS-<ver>-v1` — `/Library/Developer/KDKs`, 825 MB. Immutable. Saved
  only by the run that installed it; restored by every hosted run.
* `dxb-macOS-<os>-<dxb-sha>-<macos>-<kernel>-<machine>-<hash>` — the whole
  `dxb/` checkout: xnu source with our patches applied, `build/xnu.obj`,
  `fakeroot`. `hash` covers `xnu/patches/*.patch`, `xnu/patches/*.sh` **and
  `.github/workflows/xnu.yml`**, so a flag change in this file is a cache miss
  instead of a silent build with old flags. `keep_going` is deliberately not
  in the key: it only adds `-k` to `MAKEFLAGS`, and a run that produces a
  broken kernel fails and is never saved.
* A hit is checked before use (`Verify cached build tree`): HEAD must be the
  pinned dxb SHA and `.hakios-patch-hash` must match today's patches. The
  numbered patches are moved aside so `build.sh` does not re-apply them.

`userland.yml`

* `theos-<sha>-<sdk-sha>` — Theos checkout + `iPhoneOS16.5.sdk`, 26 MB.
* `mesa-<toolchain>-<patch-hash>-<sources-hash>` — the Mesa source, patched,
  plus the ninja tree, 128 MB.
* `mesa-out-<toolchain>-<patch-hash>-<sources-hash>` — only
  `libOSMesa.8.dylib`, `exported-gl.txt`, `gl.xml`, `built-from`.
  `<toolchain>` is `Xcode<ver>-<arch>`, because the dylib is linked against a
  specific SDK; `<sources-hash>` covers `build-mesa.sh` + `hakios-drm/**`.
  `built-from` (written by `build-mesa.sh`) is the sha256 of exactly those
  inputs, so the build step can *prove* the cached dylib is current instead of
  trusting the key: it skips Mesa only when `out/built-from` equals the
  freshly computed digest.

Anything that changes the dylib is in the key; everything that does not
(`gl_test.c`, `gpucheck-cli.c`, `usbsh.c`, `usbmux.c`) is compiled from the
checkout on every run, cache hit or not, so a warm Mesa cache cannot hide a
change to those sources.

## Changes in this pass

`xnu.yml`

* `Deps` installs only missing formulae, and fails fast on `self-hosted`
  instead of letting Homebrew compile them. The 62-minute `Deps` in
  46232972420 was `brew install cmake` building from source on macOS 26/x86_64
  (no bottles).
* Cache restore and save are split (`actions/cache/restore` +
  `actions/cache/save`). The tree is saved only after a successful, verified
  build, and only when the restore missed — no more 450 MB / 60-100 s re-saves
  after a failed `-k` run, and no "reserve" race.
* `Prune superseded dxb caches` deletes all but the two most recently used
  `dxb-*` entries after saving. With patch iteration creating a new 450 MB key
  per run, this is what makes a hit possible again. It needs
  `permissions: actions: write`; it never touches the KDK/Theos/Mesa caches.
* `Stash KDK for the cache` runs only when the KDK cache missed. It used to
  copy 825 MB out of `/Library` and re-upload an identical immutable entry on
  every hosted run (30-102 s).
* `xnu-buildtree` is packaged and uploaded only on success (`if: success()`).
  On failed/cancelled runs `dxb/build/xnu.obj` does not exist and the tar step
  failed anyway; `xnu-kernel` still uploads with `always()` for inspection.
* `concurrency` includes runner and kernel/machine/macOS config: a dispatch
  that is a *different* build no longer cancels the one in flight, while a
  re-dispatch of the same build still does.
* `timeout-minutes` 120 → 60 (worst measured cold run: 20m16s).

`userland.yml`

* `runner` input (default `macos-15-intel`), `concurrency`, and
  `HOMEBREW_NO_AUTO_UPDATE`.
* `meson/ninja/bison/flex` and `llvm` are installed only when missing.
* Mesa is skipped when `out/built-from` proves the cached dylib matches the
  current patches + `hakios-drm` + `build-mesa.sh`; `gl_test` and
  `gpucheck-cli` are still compiled every run, and the report step prints the
  sha256 of their sources so a cache hit cannot hide a source change.
* Mesa tree and dylib are separate caches with separate save gates, and the
  toolchain (Xcode version + arch) is part of the key.

## Rejected

* **`KDKROOT=<cache dir>` instead of copying the KDK into
  `/Library/Developer/KDKs`.** `dxb` supports `KDKROOT`, and it would save the
  15-51 s copy per hosted run. Rejected: the shared `Inspect closed KDK
  support libs` step globs `/Library/Developer/KDKs/*`, so the `xnu-kernel`
  artifact would silently lose its KDK libs, and `build.sh`'s cold path
  installs to `/Library` while `KDKROOT` points elsewhere. Not worth ~20 s
  against a changed artifact contract.
* **`restore-keys` on the `dxb` cache.** A prefix match would hand back
  objects compiled from a different patch set, which is exactly the failure
  mode the patch hash guards against (`build.sh` skips the compile entirely
  when `kernel.<type>` is present in the restored tree). Declined.
* **Dropping `.github/workflows/xnu.yml` from the key.** It over-invalidates
  on comment edits, but it is the only thing that catches a flag changed in
  the workflow without a matching input. Kept, and the churn is now bounded
  by the prune instead.
* **Excluding `.git` from the `dxb` cache** (would shrink 450 MB). `dxb` and
  the xnu source are git work trees and the verify/fetch steps use
  `git rev-parse`; `actions/cache` cannot exclude paths, so this needs a
  custom tar, and the size reduction cannot be measured without a macOS
  build.
* **Xcode's `ar`/`ranlib`/`strip` instead of Homebrew llvm** in `userland.yml`
  (48 s and 128 MB per run). `build-mesa.sh` requires `llvm-ar`/`llvm-ranlib`/
  `llvm-strip`; switching to cctools changes the archive/strip toolchain and
  needs a real build to validate, for less time than a failed run costs.
* **Auto-triggers, SHA changes, weakening the "reject silently skipped
  patches" guard, renaming artifacts.** Out of scope by rule.

`hakios-port-userland/userland.yml.patch` is the historical patch that first
added the Mesa step to this workflow; it no longer applies and is kept only as
a record.
