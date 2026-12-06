# Where we went wrong — synthesis of the kit analysis

Sources: `kit-platform-diff.md`, `kit-gpu-diff.md`, `kit-runtime-facts.md`, plus two checks made here
(`IO_MAP_SIZE`, ADT size). The kit is `/home/sharan/Documents/Workspace/alioth-kit-1.9` (kernel commit
`4661261`, XNU `xnu-8796.121.2`), the assembled package `/home/sharan/Documents/Workspace/ios-alioth-k40`.
The user ran it on our phone: it works as documented.

## 1. The short answer

Three mistakes, in descending order of how much they cost us:

1. **We ran a different GPU submit path than the reference, on purpose.** The reference switches a
   client's SMMU tables **on the CPU with the core idle** and puts **no `CP_SMMU_TABLE_UPDATE` in the
   ring**. Our `gpu_spaces_on()` *refuses* `gpu_spaces=1` unless `gpu_table_update=1`
   (`hakios.adreno.c:4326-4344`), so every one of our working boots emitted an in-ring table update,
   a **TLBI before every kick** and a **`CACHE_INVALIDATE` after the IBs** — three things the reference
   does not do (`kit-gpu-diff.md` §2). Our own note in 0200 says the in-ring update "is still unproven
   on this phone"; we then made it mandatory. Everything we measured this week (park at IB dword 832,
   `RBBM_STATUS 0xe51005`, fence never landing) is consistent with the CP/UCHE seeing inconsistent
   translations *for the draw*, while the 2D probe (which does not use client spaces) always worked.
2. **We built a different platform around the kernel.** Their loader is a resident fastboot device that
   stages a 2.6 GB iOS system image into RAM, keeps a small RAM root, keeps the 8th core and the USB
   port, and returns to itself at the end of a run. Ours is a one-shot shim: HFS+ root in `userdata`,
   8 kernels cores, kernel-owned USB console, kernel-owned CPU copy to the panel. That choice is why we
   spent weeks on SWEETBOX installs, HFS journals, 12 GB flashes after every change, `phys_to_kv_range`
   panics from userland IOVAs, and a display path that costs 10.4 MB of memcpy per frame.
3. **We patched around symptoms instead of matching the reference.** In-place CP reset, retry of the
   same IB, unique ASIDs, ring-full reset, post-IB invalidates — all ours alone; the reference does none
   of them and does not need to. The retry and the in-place reset are also the likely cause of the
   second-run **panic** (the reference only does a full GMU/GX reset).

## 2. Hard facts worth keeping

- **Exact working cmdline:** `sb_delay=8 bootcpu=7 cpus=7 adsp=1 adsp_umi=1 sound=4 gpu=1 fb_threads=4
  fb_filter=0 cpufreq=1 wifi=1 umi_bt=1 cam=5 torch=3 usb=3 wifi_file=1 touch_exit=0` (+ runtime
  `epoch`, `cam_back`, `apps_token`). Note `gpu=1`, not `adreno=22`; `cpus=7`.
- **Payload:** XNUP container (kernel/ramdisk/cmdline), **no ADT**; their identity tree is synthesized by
  the loader from the iPhone X device tree (`identity.h`), cmdline up to 1024 bytes, 607 in `boot_args`.
- **Kernel:** `xnu-8796.121.2`, base `c54f35ca…`; driver sources in `source/devices/redmi-k40/overlays/xnu/`.
- **Userland we have no counterpart for:** `HakiosAudio` (CoreAudio HAL), `ipainstall`/`IPAInstaller`,
  the camera/ISP userland. Mesa/OSMesa, EAGL, usbmux and the compositor injection exist on both sides.
- **`IO_MAP_SIZE`:** the kit raises it to 32 MB (`devices/redmi-k40/xnu-device.patch:237-249`). **We do
  not**: our series has no such hunk (only the comment in `0118`), which is why the TLMM had to be split
  into small windows in `0084`. Our earlier memory that we had raised it was wrong.
- **ADT:** our live images carry a 786 KB ADT (GPU firmware + `/sweet-box`); the 10 KB figure in
  `kit-runtime-facts.md` is from an old payload and should be read as "ours varies by build".

## 3. What this says about the GPU bug specifically

The kit proves the same driver, same Mesa, same GPU draws at 60–120 fps **with**:
- per-client spaces switched CPU-side (drain, `space_load`, `TLBIASID`, no ring packet);
- no per-kick TLBI, no post-IB `CACHE_INVALIDATE`;
- `gpu=1` stopping before our step 22 (the 2D blit handover);
- a full reset (not our in-place one) on a hang.

So the next experiment is not another hypothesis: **boot the reference submit shape in our kernel** —
`gpu_spaces=1` allowed *without* `gpu_table_update`, per-kick TLBI and post-IB invalidate removed behind
a boot arg, `adreno=21` to skip our blit handover. If the draw still parks, the difference is then in
boot args/memory layout (32 MB `IO_MAP_SIZE`, 7 CPUs, loader-owned display), not in submit.

## 4. Recommendation

1. **Days, high confidence:** port the reference submit path exactly (option flags above), add the
   32 MB `IO_MAP_SIZE` hunk, and run `gl_test` twice. This is a small diff to `hakios.adreno.c` plus one
   XNU hunk, and it removes the three divergences we introduced ourselves.
2. **Weeks, structural:** if we want the *UI* smooth rather than one test drawing, adopt the kit's shape:
   loader-owned USB/panel and RAM system image, DSI/MDP flip instead of our CPU copy. Our HFS+ root is
   not wrong for running iOS, but it is a dead end for *iterating* on it.
3. **Do not** keep extending our in-place reset/retry experiments until (1) is measured; they are unique
   to us and are the best candidate for the new panic.
