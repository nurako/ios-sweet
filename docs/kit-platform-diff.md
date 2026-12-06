# Kit vs. our port: where we went wrong

Reference package: `/home/sharan/Documents/Workspace/alioth-kit-1.9` (source + prebuilt kernel/userland)
and `/home/sharan/Documents/Workspace/ios-alioth-k40` (the assembled, user-verified bootable package).
Ours: `ios-sweet-integrate` plus the root image in `../ios-root`.

This is a design comparison, not a scoreboard. The short version: **the kit is not a better version of
our port; it is a different platform.** It never puts iOS on the phone's storage, it never lets the kernel
own the USB port for logging, and it never copies a frame with the CPU. Those three decisions remove most
of the problems we have spent sessions debugging. The parts it does not remove — the GPU submit path,
Wi-Fi, iOS compositing — it solves directly, and its code proves our blockers are not fundamental.

---

## 1. Boot chain

### What runs before XNU

| Stage | Kit (`alioth-kit-1.9` / `ios-alioth-k40`) | Ours (`ios-sweet-integrate`) |
|---|---|---|
| 1 | Stock ABL runs `fastboot boot boot/alioth-boot.img`. Nothing is flashed. | Stock ABL runs `fastboot boot shim/out/shim-boot-*.img`. Nothing is flashed. |
| 2 | `alioth-boot.img` is `gzip(BootShim + SILICIUM_UEFI.fd + XNUP(loader.efi)) + DTB`, built by `devices/redmi-k40/tools/mkimage.py` (`kernel = gzip(BootShim + UEFI FD + ["XNUP" container]) + DTB`). `BootShim` copies the UEFI FD to `0x9FC00000` and the payload to `0xF0000000`. | Our shim *is* the first stage: `shim/start.S` sets its own MMU, `shim/shim.c` reads the live FDT, `shim/loader.c` finds the payload in the ABL initrd (`linux,initrd-start/end`). There is no UEFI and no loader stage. |
| 3 | Mu-Silicium/EDK2 UEFI starts and launches `loader.efi` (`build-loader.sh`: `lld-link /subsystem:efi_application`). | — |
| 4 | The loader **is a fastboot device**. It speaks fastboot over its own DWC3 driver: `fastboot oem ramdisk`, `fastboot stage boot/system.apfs` (~2.3 GB), `fastboot stage boot/run-payload.bin` (kernel + root disk + args), `fastboot oem run`. See `devices/redmi-k40/loader/loader.c` (fastboot command table around line 5542) and `ios-alioth-k40/README.txt`. | The shim takes one payload from the boot image's ramdisk, copies segments to `phys_base + (vmaddr - virt_base)`, writes the ADT and `boot_args`, and jumps. `shim/loader.c:115-193`. No USB, no second stage. |
| 5 | XNU boots on **7 cores** (`bootcpu=7 cpus=7` in `devices/redmi-k40/boot.args`). Core 7 is left to the loader, which keeps USB for the kernel log, screenshots and the end of the run (`docs/alioth/status.md`, "How it boots"). | XNU boots on **8 cores** (`cpus=8`; `README.md` status, `tools/mkadt.py` emits 8 CPU nodes). The shim has already jumped away; there is no resident supervisor. |
| 6 | At the end of a run the kernel hands the hardware back and returns to the loader (`devices/redmi-k40/overlays/xnu/files/osfmk/arm64/loader_return.c`); the loader's screen comes back; a reboot returns to Android. | The kernel resets the SoC via PSCI (`xnu/patches/0120`, `SweetPlatformExpert::haltRestart`). It never returns to the shim; a reboot is the only exit. |

### Payload and cmdline

- **Kit:** `XNUP` container — `u32 magic 0x50554E58`, `u32 size`, then named entries (`kernel`, `ramdisk`,
  `cmdline`, …). Built by `xnuloader/mkpayload.py`; parsed by the loader at `loader.c:3175`. The kernel
  command line is up to 1024 bytes; the first 607 go into `boot_args.commandLine`, the whole line goes into
  `/chosen/alioth-boot-args` (`loader.c:80`, `4045-4096`). `run-payload.bin` carries the kernel and the
  small `root.apfs`; the 2.3 GB `system.apfs` is staged separately over USB or read from a DSU.
- **Ours:** `SWEETXNU` container — header at `0x000`, segment table at `0x2a8`, ADT after the segments,
  cmdline **608 bytes total** (`shim/loader.c:15-45`, `tools/mkpayload.py:143-193`). There is no
  out-of-line copy for long lines, so our argument list is hard-capped at 607 characters.

### Memory layout

- **Kit:** the loader asks the UEFI memory map for the largest free block at runtime (`choose_window()`,
  `loader.c:3512`), 32 MB-aligned, capped at `MAX_MEM_SIZE 0x2C0000000` (11 GiB). On a 12 GB K40 the block
  is ~11 GB from `0xc0000000`; downloads are moved below 4 GB (`stage_away()`, `loader.c:3042`) so the
  payload does not sit inside the kernel window. `dram-base`/`dram-size` in `/chosen` are whatever was
  chosen; the panic log is carved inside the payload area (`PANIC_LOG_SIZE 0x80000`, `loader.c:59`).
- **Ours:** the window is fixed in `tools/mkadt.py`: sweet `0xb0000000 + 0x4d000000`, alioth high bank
  `0x1_00000000 + 0x140000000`; the panic log is carved from the top of that range (`mkadt.py:19-32`,
  `167-170`). `mkpayload.py` reads it back out of the ADT (`adt_dram()`), so the shim and kernel agree, but
  the choice is a compile-time assumption about the phone's memory map, not a runtime one.

### Shim assumptions the kit does not share

1. **ADT content.** We synthesize a minimal tree in `tools/mkadt.py`: `/chosen`, `/cpus`, `/arm-io`
   (gic, wdt, disp0), `/sweet-fbcon`, `/buttons`, `/pram`, `/product` copied from the iPhone X tree,
   `/sweet-gpu`, `/sweet-box`, `/sweet-ufs`. The kit builds a full identity tree from the iPhone X's own
   device tree (`xnuloader/identity.h`, made from `Firmware/all_flash/DeviceTree.d22ap.im4p`; see
   `dt_identity()` in `loader.c`), then adds `/chosen` properties we do not have:
   `platform-name`, `psci-method`, `boot-epoch`, `wifi`/`bluetooth` MAC addresses, `board-id`, `nvram-*`,
   `machine-timeouts`, `secure-boot`, `production-cert`, `/defaults/kern.vm_compressor`, etc.
   (`loader.c:4072-4220`). Ours boots the same userland with a much smaller set; the difference is that
   ours is a boot-legality shim, theirs is an iBoot replacement.
2. **Carveouts.** The kit discovers free RAM and **claims it** with `BS->allocate_pages(AllocateAddress, …)`
   so UEFI cannot hand it to anything else (`choose_window()`, `loader.c:3545-3565`). We hard-code the high
   bank and just hope nothing else lives there. Ours also places scan-out slots and OTG DMA by fixed
   addresses (`fb_slots_pa`, `0x9c000000 + 0x2300000`); the kit asks the firmware for those too
   (`scan_slots_take()`, `loader.c:3067`; `otg_pool()`, `loader.c:3118`).
3. **`IO_MAP_SIZE`.** The kit raises XNU's I/O submap from 8 MB to 32 MB
   (`devices/redmi-k40/xnu-device.patch:237-249`). **We still have 8 MB.** Our GPU code documents the
   consequence: a single 10.4 MB framebuffer mapping cannot be made, and patch 0118 prints
   "panel copy held back (sweetgputofb=1 maps the framebuffer, 10.4 MB > the 8 MB io submap)"
   (`xnu/patches/0118-sweet-gpu-ccu-hakios.patch:19-27`). This is a concrete assumption we got wrong.
4. **`cpus=7` vs 8.** The kit deliberately keeps one core for the loader, because the loader owns USB and
   must survive the kernel. We take all eight and put the console in the kernel; when the kernel wedges,
   the only channel is a ring in `userdata` read on the next boot (`README.md`, "Reading logs without a
   serial port"). The kit's `cpus=7` is not a performance compromise; it is what makes a live console and
   a clean return possible.
5. **Watchdog.** The kit arms the Qualcomm "Haven" hypervisor watchdog, has the loader pet it on the spare
   core, and hands petting to the kernel with `hv_wdt_pet=1` (`loader.c:2852-2921`, `3936`, `4410`;
   `loader_return.c:564,739-768`). Ours has no hardware watchdog path; we satisfy iOS's `watchdogd` with a
   fake `IOWatchdog` (`xnu/patches/0040`) and a `/arm-io/wdt { no-pmu }` node so the daemon does not crash
   (`tools/mkadt.py:271-274`). That is a workaround, not a watchdog.
6. **Framebuffer console vs loader-owned panel.** Both loaders pass the same `0x9c000000` framebuffer in
   `boot_args.video` (Kit: `loader.c:3864-3869`, screen base `0x9C000000` at `loader.c:614-623`; ours:
   `shim/loader.c:162-167`, `FB_BASE` from `shim/mmu.h`). The difference is what happens after: the kit's
   kernel takes over the DSI/MDP and drives the panel (`alioth_dsi.c`), and the loader only draws its own
   screen before boot and after return (`ramfb_phone_screen()`); ours keeps painting the console into the
   ABL framebuffer forever and never programs the panel (`README.md`: "No panel on/off, brightness or
   120 Hz control yet; the panel is what ABL left on").

---

## 2. Root and data volume

| | Kit | Ours |
|---|---|---|
| System | 2.3–2.6 GB stock iOS 16.5 (20F66, iPhone X) file system packed as **APFS** (`userland/system.apfs`, `tools/apfs/mkapfs.py`), staged into RAM, mounted **read-only** as `/dev/md0`. | One **16 GiB (17.2 GB) journaled HFS+** image (`tools/mkiosroot.sh`: `mkfs.hfsplus -s -J -v iOSRoot`) written to the `userdata` partition, mounted read-write with `rootrw=1` (`xnu/patches/0031`). |
| Root disk | Small APFS `root.apfs` (~23 MB in the shipped payload; capped by the loader's 63 MB payload area) mounted on `/redwood` as `/dev/md1`; holds our programs, launchd jobs and firmware (`userland/build.sh`, `src/stage0.c`). | Same partition as the system; `/usr/local/{bin,lib}`, launchd jobs and `sweet-autorun` live inside the HFS root. |
| Data (`/private/var`) | RAM disk by default; optionally an APFS/HFS+ volume on storage with DSU (`var_hfs=`, `var_store=1`) or saved into the DSU's `userdata_gsi` at the end of a run (`docs/alioth/status.md`, "Known issues"). | `/private/var` is just a directory in the writable HFS root. Persistence is automatic — and so is every write, fsck and journal replay. |
| Installing userland | Rebuild `root.apfs` (small) or `system.apfs` (rare), re-stage over USB **in the same loader session**, `fastboot oem run`. No reflash. | Rebuild the 16 GiB image, `img2simg`, `fastboot flash userdata` (~5 min, destructive), or use SWEETBOX (`docs/sweetbox.md`) which writes a 1 MiB mailbox in the tail of `userdata` before the log ring. |

### Consequences for installs (SWEETBOX)

SWEETBOX exists **because** of the HFS-in-`userdata` decision. `docs/sweetbox.md` says it outright: "Today a
userland change means rebuilding the 16 GiB HFS image and flashing `userdata` (~5 min, plus the ABL can wedge
and need a manual fastboot)." The kit never has that problem: its root disk is a ~23 MB APFS image that is
already in RAM and is rebuilt on the PC; its base system is a separate read-only image that only changes when
iOS itself does.

SWEETBOX is a good piece of engineering, but it is a workaround for a self-inflicted constraint. The kit's
mechanism — a second RAM disk mounted on `/redwood`, plus `fastboot stage` — is strictly simpler and does
not touch the phone's storage at all.

### Consequences for the kernel paths we exercised

- **`rootrw`.** Patch 0031 clears `MNT_RDONLY` before the root mount so writes can happen; without it the
  image is read-only. This was needed to install anything and to let iOS write `/private/var`. The kit's
  root is read-only by design and `/private/var` is a separate RAM volume, so it needs no `rootrw` and no
  writable system volume.
- **HFS journal.** `mkiosroot.sh` creates a journaled volume; XNU replays the journal after a panic, Linux
  only mounts it read-write with `-o force` and leaves the journal empty. This is exactly the class of
  problem the kit avoids by never writing the system image: an APFS image built on the PC and mounted
  read-only cannot go inconsistent on the phone.
- **`phys_to_kv_range` illegal-PA panic (`0x50304000`).** This is *not* an HFS bug. `NOTES.md` (2026-11-27)
  traces it to an IOVA-shaped value reaching `copypv()`'s physical cache flush via the GPU user client's
  `newBuffer()`; the fix was to validate physical runs and skip cache flushes outside
  `gPhysBase..gPhysBase+real_phys_size` (`xnu/patches/0200`). It is a consequence of our **userspace GPU
  SHOW path handing memory through the kernel**, not of the file system. Moving to APFS/RAM would not have
  prevented it, but the kit's display path (below) does not copy client memory at all.
- **IOVA panics.** The `write to IOVA 0` SMMU fault is the GPU command processor's read-pointer writeback
  (`CP_RB_RPTR_ADDR`) being unprogrammed (`NOTES.md`, 2026-11-29). Again: a GPU submit-path bug, independent
  of HFS. The kit's reference GPU path programs the writeback address and uses one shared SMMU space; ours
  spent sessions on per-client spaces and table updates.

### Is the userdata/HFS approach a dead end for the UI work?

**For running the UI: no, it is merely different.** SpringBoard, backboardd, Settings and the home screen
do run from the HFS root; the GPU's one-frame-per-boot bug is independent of the storage stack.

**For developing the UI: yes, it is a dead end.** It converts every binary, every launchd job and every
experiment into a destructive multi-minute flash, and it makes the system volume writable, which drags in
journal replay, fsck, `rootrw`, and corruption risk for no benefit. The kit proves the alternative: a
read-only RAM system image plus a tiny RAM root disk is enough to run the whole UI, and it is re-stageable
without rebooting. The right move is not "make HFS safer"; it is "stop putting the system on `userdata`."
You do not need APFS to copy the idea — a read-only HFS+ RAM image plus a RAM data volume would already
remove the reflash loop.

---

## 3. Display path

### Theirs: the display engine scans iOS surfaces directly

The status document's claim is accurate. The code is in the device overlay, not in the generic kernel:

- `devices/redmi-k40/overlays/xnu/files/bsd/dev/alioth_dsi.c`
  - `alioth_flip_to()` (~line 1000): writes `VIG0 + SSPP_SRC0_ADDR`, then `CTL0 + CTL_FLUSH` bit 0, and
    waits for the flush bit to clear — i.e. the address is latched at the next frame.
  - `alioth_scan_source()` (~line 1129): programs VIG0's QSEED3 v3.0 scaler (`VIG + 0xa00`) with phase
    steps `src/dst` in 2^-21, preloads 4/2, `OP_MODE enable | BIL | not-DX | blend`, so a 1125×2436
    CoreAnimation surface is scaled to the 1080×2400 panel by the display engine, not the CPU.
  - The panel timing/TE handling, DCS brightness/sleep, 120 Hz switch and tear check are in the same file
    (`TEAR_*`, `panel_rate`, `alioth_panel_line`, `alioth_panel_power`).
- `devices/redmi-k40/overlays/xnu/files/iokit/Kernel/MiniIOMobileFramebuffer.cpp`
  - `aliothFlipStart()` (~line 519) maps two buffers in the bootloader's display reservation
    (`kDisplayPhys 0x9C000000`, second at `0x9CA00000`), tests the flip with MISR, then enables flips.
  - `fDirect` / `directSurface()` (~line 895) hand a whole-display CoreAnimation surface to VIG0 when it
    has a scan-out slot (`scanPhys`), so the compositor's own surface is what the engine reads.
  - `fFlip`, `fFlipBase[2]`, `alioth_flip_issue()`, `alioth_flip_wait()` implement the two-slot
    page-flip fallback when direct scan-out is not available.
  - Vsync is paced on the measured TE (`gTENs`, `gTEAt`, `nextTE()`), not a fixed 16.67 ms timer.
- Extra scan-out slots come from the loader's `scan_slots_take()` (`loader.c:3067`), which takes 12.5 MB
  slots from the firmware's memory below 4 GB and passes `fb_slots_pa=`/`fb_slots_more=` to the kernel.

So: **no CPU copy on the normal path.** The CPU only scales/copies when direct scan-out is unavailable or a
frame is drawn into the compose buffer; the status documents 120 Hz TE pacing and ~3.1 ms compositor CPU
per frame.

### Ours: a CPU copy into the console framebuffer

- `hakios-port-userland/eagl/hakios_show.c` locks the IOSurface, flushes it, and calls selector `0x7f`
  (`kHakiosShow`) with the surface's base pointer, width, height and rowBytes.
- `hakios-port/kernel/iokit/Kernel/hakios.gpu.cpp:2471-2511` `HakiosGPUUserClient::show()` does
  `IOMallocData(size)` + `copyin()` of the whole frame, then calls `MiniIOMobileFramebufferShow()`.
- `MiniIOMobileFramebufferShow()` is defined in `xnu/patches/0200-hakios-gpu.patch` (~line 7310): a
  row-by-row `memcpy` into `vinfo.v_baseaddr` (physical `0x9c000000`, stride 4320), with an optional Y flip
  and zero-fill for rows the picture does not cover.
- The normal compositor path is worse than the test path: `xnu/patches/0046-sweet-iosurface-iomfb.patch`
  `AppleCLCD::swap()` (line 1217) CPU-copies every enabled layer into the same framebuffer, unscaled, and
  `vsyncFired()` is a 60 Hz `IOTimerEventSource` (`SWEET_FB_VSYNC_US 16667`). Patch 0056 later throttles
  presents and patch 0061 presents 1125×2436, but the copy remains.
- The kernel never programs DSI, MDP, VIG0, the scaler, TE or panel power. `README.md` says so: "No panel
  on/off, brightness or 120 Hz control yet; the panel is what ABL left on."

### What would have to change to match

1. **Drive the panel.** Port the DSI init/timing/DCS code (`alioth_dsi.c`) or the equivalent for sweet:
   panel power, 120 Hz timing switch, TE, brightness, sleep. Without it there is no TE to pace on and no
   120 Hz.
2. **Program VIG0 and the QSEED3 scaler.** Source address/size/stride, `SSPP_OUT_SIZE`, pixel extension,
   scaler phase steps, `CTL_FLUSH` — i.e. `alioth_scan_source()`/`alioth_flip_to()`.
3. **Make IOSurfaces scan-out capable.** Our `SweetSurface` must expose a physical address and support
   display-sized, physically contiguous/IOMMU-mapped buffers; the compositor must be able to hand its
   surface to the display driver. The kit's `MiniIOSurface` has `scanPhys`; ours does not.
4. **Provide two or more scan-out slots.** Either take them from firmware memory below 4 GB like the
   loader does, or use the `cont_splash_region` at `0x9c000000 + 0x2300000` as the kit does. Our single
   console framebuffer is not enough for double buffering.
5. **Replace the copy.** `AppleCLCD::swap()`/`MiniIOMobileFramebufferShow()` become a flip, with the CPU
   path only as a fallback. The console should stop drawing into the scanned buffer once the GUI is up
   (the kit pauses it), otherwise text and UI fight over the same memory.
6. **Pace on TE, not a timer.** Replace `SWEET_FB_VSYNC_US 16667` with the measured TE period and tell
   CoreAnimation the real refresh rate.

Until 1–6 exist, our display is a framebuffer console with a compositor drawing into it, not a display
driver. That is why our frame rate, tearing and panel control are where they are.

---

## 4. Userland and services

### Theirs

- **Launchd jobs.** `userland/build.sh` builds a small APFS `root.apfs` containing `/LaunchDaemons`,
  our binaries and `/etc/rc`. The system image's `/System/Library/LaunchDaemons` is replaced with a symlink
  to `/redwood/LaunchDaemons` (`userland/build.sh:571-585`), and the real `/sbin/launchd` is renamed to
  `launchd.ios`; our `stage0` is `/sbin/launchd` (`src/stage0.c`). `stage0` mounts `/dev/md1` on
  `/redwood`, then execs `/redwood/sbin/init`, which runs the checks and hands process 1 to the real
  launchd. `mkjobs.py` copies selected stock plists into the root disk and rewrites their stderr/os_log to
  the console. Nothing in the system image is modified at runtime.
- **Injected libraries.** `INJECT` in `userland/build.sh:120-137` starts programs with
  `DYLD_INSERT_LIBRARIES`: `libhakios.dylib` into `backboardd`/`containermanagerd`/…;
  `libhakios.sb.dylib` into SpringBoard; `libhakios.media.dylib` into `mediaserverd`;
  `libhakios.app.dylib` into Sileo; `libhakios.tweaks.dylib` into Preferences. The list is written to
  `/redwood/etc/inject.conf` and handed to the kernel via `sysctl kern.exec_inject`; the kernel's AMFI
  stand-in honours it. `src/inject.c` supplies the virtual touch HID service, the ambient-light HID
  service, CoreMotion/rotation, and selects the OpenGL ES path; `src/inject_sb.c` handles SpringBoard.
- **EAGL / OpenGL ES.** `src/eagl.c` implements `EAGLContext` on Mesa/OSMesa + freedreno
  (`libOSMesa.8.dylib`, `libhakios.gl.dylib`), for the compositor and for apps; `CAEAGLLayer` frames are
  handed to the compositor as IOSurfaces without a copy. This is how CoreAnimation gets a renderer on a
  phone with no Apple GPU driver.
- **usbmux.** A userland daemon (`com.hakios.usbmux.plist`) plus the kernel's DWC3 device mode presents the
  phone as an iPhone (`05ac:12a8`) to the PC; lockdownd/AFC work on top. The kit installs IPAs at every
  boot from the PC (`ios-alioth-k40/start.sh`, `apps/`), or with the on-phone installer.
- **Wi-Fi / sensors.** Wi-Fi is a real kernel driver: `xnu/files/bsd/dev/hakios.wifi.c` (ath11k under a
  LinuxKPI-shaped layer) plus `hakios.apple80211.c` answering `wifid`; Settings scans/joins/switches
  networks. Sensors come from the SLPI via FastRPC (`hakios.sensors`/`hakios.adsp.c`) and are surfaced to
  iOS by the injected libraries.

### Ours

- **Launchd jobs are inline plist entries.** `tools/add-launchd-jobs.py` edits
  `/System/Library/xpc/launchd.plist` directly (the authoritative list on this root), and
  `tools/install-userland.sh` copies the plists into the mounted HFS root, then `img2simg` +
  `fastboot flash userdata`. This only works because the root is writable.
- **No injection framework.** Our userland is standalone binaries (`gl_test`, `eagl_test`, `usbmux`,
  `usbsh`) in `/usr/local/bin`; we do not inject into `backboardd` or SpringBoard, and we do not replace
  CoreAnimation's renderer. Our framebuffer is the renderer.
- **SWEETBOX** is the install channel (`xnu/patches/0400`, `tools/sweet-box.py`, `tools/mkadt.py --box`):
  a 1 MiB mailbox before the persistent log ring, or a `/sweet-box` ADT node, installed before launchd.
  It exists to avoid reflashing and still requires a reboot.
- **USB** is a kernel gadget: `xnu/patches/0300-hakios-usb.patch` implements DWC3 device mode, CDC-ACM
  `1209:316d` (`usb=2`) and usbmux (`usb=3`), with the kernel console on the wire. The loader is gone.
- **Wi-Fi** is not implemented (`README.md`: "No drivers… Wi-Fi is the next research project").

### Which of their mechanisms would have saved the SWEETBOX/HFS detour

Three, in order of value:

1. **A separate small root image mounted at a fixed path** (`root.apfs` on `/redwood`, with
   `/System/Library/LaunchDaemons` a symlink to it). This is the single change that makes userland
   iteration cheap: rebuild ~20 MB, re-stage, run. It needs no writable system volume.
2. **A loader that speaks fastboot and stays resident** (`fastboot stage` / `oem run`). This removes the
   reboot-and-reflash loop entirely: new root disk, same session.
3. **`kern.exec_inject` + an inject list in the root image.** This is how they get touch, light, motion and
   OpenGL into stock daemons without editing the system image. We currently have no equivalent, which is
   why our UI work is stuck at "the framebuffer shows what the kernel copies."

SWEETBOX would have been unnecessary under (1)+(2); it is a mailbox bolted onto a storage layout that
should not have existed.

---

## 5. What their kit proves about our blockers

### GPU park / panic

**Not avoided — solved, and our specific approach is the thing to drop.** The kit runs sustained GPU
clients: System Check reports the GPU tab 83/83 and Minecraft/Terraria at ~60.6 fps
(`docs/alioth/status.md`), and its reference GPU path uses **one shared SMMU address space for every
client** (our own `NOTES.md`, 2026-11-27: "The reference's current `drivers/gpu` keeps one address space
for every client; it has no `space_switch()`/`gpu_space_new()`"). Our first-frame-then-park bug appeared
exactly when we introduced per-client spaces and `CP_SMMU_TABLE_UPDATE`
(`NOTES.md`, 2026-11-28/29). The kit proves the hardware and Mesa/freedreno can sustain submissions; it
does not prove our per-client design is viable. The `IOVA 0` fault is a writeback-address bug
(`CP_RB_RPTR_ADDR` unprogrammed with `CP_RB_CNTL.NO_UPDATE` clear) that we found on our side; the kit's
working sustained rendering shows the engine does not inherently park.

### USB CDC enumeration on cold boot

**Avoided.** The kit's console is the **loader's** USB link, not a kernel gadget. The loader owns DWC3 and
core 7 for the whole run (`docs/alioth/status.md`, step 3; `loader.c` fastboot server), so there is no
cold-boot race between ABL's USB state and a kernel gadget driver. When iOS needs USB, the kernel gets it
in device mode for usbmux (`usb=3`), and the status documents cable pull/replug working. Our CDC-ACM
console is a kernel driver competing with ABL's leftovers, which is why `NOTES.md` is full of PHY/VBUS/
DEVTEN workarounds (`NOTES.md`, 2026-10-25). The kit did not solve that race; it removed the need for it.

### Installs without a reflash

**Avoided.** Root and system are RAM images; changing userland means rebuilding `root.apfs` and
`fastboot stage`-ing it into the running loader (`ios-alioth-k40/README.txt`; `assemble.sh:171-203`).
Apps are installed over usbmux at every boot, or by the on-phone installer
(`docs/alioth/status.md`, "Apps without signatures"). No `userdata`, no HFS, no mailbox.

### iOS UI compositing

**Solved, not avoided.** The kit has a real display driver and a real compositor path: CoreAnimation draws
through EAGL/Mesa into IOSurfaces, and VIG0 scans those surfaces with hardware scaling
(`MiniIOMobileFramebuffer.cpp`, `alioth_dsi.c`). The status reports the lock screen, home screen, Control
Center, gestures and stock apps working, at 120 Hz with ~3.1 ms compositor CPU. Our CPU-copy framebuffer
is a different, much weaker design; it can show a frame but cannot composite at rate. This is the largest
single gap and the one that requires the most porting.

### Wi-Fi

**Not avoided — ported.** The kit did the hard work: QCA6390 over PCIe/MHI, firmware, ath11k under a
LinuxKPI layer, `hakios.apple80211.c` for `wifid`, Settings scan/join/switch, measured throughput
(`docs/alioth/status.md`, Wi-Fi row). There is no design trick that makes this unnecessary; our
`README.md` estimates ~13k lines and 10–16 sessions to port. Their kit is evidence that the port is
possible and that the iOS-side integration (wifid + Apple80211) is the right shape.

---

## Summary table

| Area | Our approach | Their approach | Verdict |
|---|---|---|---|
| Pre-XNU chain | One shim, no UEFI, payload from boot-image ramdisk | BootShim → UEFI → resident fastboot loader | **Must port** the resident loader; the shim is not the problem |
| Payload / cmdline | `SWEETXNU`, 608-byte cmdline | `XNUP`, 1024-byte cmdline + `/chosen` copy | **Must port** for long args and separate staging |
| Memory window | Fixed ADT (`mkadt.py`) | Runtime largest free block, claimed | **Must port** |
| `IO_MAP_SIZE` | 8 MB, workarounds | 32 MB (`xnu-device.patch`) | **Must port** (one-line fix) |
| Cores / console | 8 cores, kernel CDC console | 7 cores, loader owns USB/log | **Must port** |
| Watchdog | Fake `IOWatchdog`, `wdt no-pmu` | Haven watchdog + `hv_wdt_pet`, loader pets | **Must port** (or accept no real watchdog) |
| System image | 16 GiB HFS+ on `userdata`, rw | 2.6 GB APFS in RAM, ro | **Must port** |
| Root disk | Same HFS root | ~23 MB APFS on `/redwood` | **Must port** |
| Data volume | Writable HFS `/private/var` | RAM disk (optional persisted volume) | **Must port** |
| Installs | Reflash or SWEETBOX mailbox | Rebuild + `fastboot stage` | **Avoid** SWEETBOX; port staging |
| Display scan-out | CPU copy into `0x9c000000` | VIG0 flips + QSEED3 scaling + TE | **Must port** |
| Panel control | None (ABL leaves it on) | DSI/MDP, 120 Hz, DCS, sleep | **Must port** |
| Launchd jobs | Inline `/System/Library/xpc/launchd.plist` | `root.apfs` `LaunchDaemons` + symlink | **Must port** |
| Injection | None | `DYLD_INSERT_LIBRARIES` + `kern.exec_inject` | **Must port** for UI/services |
| GPU spaces | Per-client SMMU + table update | One shared SMMU space | **Avoid** our per-client design |
| USB console | Kernel DWC3 CDC-ACM | Loader fastboot/log; iOS gets DWC3 | **Avoid** the kernel-console race |
| Wi-Fi | Not started | ath11k + Apple80211 + wifid | **Must port** (no shortcut) |
| Boot identity ADT | Minimal synthetic tree | Full iPhone X tree + hardware nodes | **Equivalent** for boot; theirs is more complete |

## If we started again

I would build the kit's shape from day one, in this order:

1. **A resident loader, not a one-shot shim.** UEFI or bare-metal, but it must speak fastboot, own the USB
   port on a spare core, and be able to stage a new system/root image and re-run the kernel without a
   reboot. That single decision removes the reflash loop, the SWEETBOX mailbox, and the kernel CDC console.
2. **Two RAM images, never a writable system.** A read-only system image (HFS+ is fine at first; APFS when
   convenient) and a small writable root/data image. `/private/var` is a RAM disk; persistence is an
   explicit, optional save at the end of a run. Do not put the system on `userdata`.
3. **A real display driver before a compositor.** Port DSI/MDP/VIG0/TE and the scaler first; make
   `IOMobileFramebuffer` flip surfaces instead of copying them. A CPU-copy framebuffer will always look
   like progress and will always be a dead end for UI work.
4. **One shared GPU address space, then optimize.** Start from the reference's submit path and Mesa's
   freedreno; do not invent per-client SMMU spaces until sustained rendering works.
5. **Use the iPhone identity tree from the IPSW** for the ADT, not a hand-built minimal tree; keep the
   hardware nodes separate. It costs little and avoids a class of MobileGestalt/launchd surprises.
6. **Bring userland in through a root image and `kern.exec_inject`**, not by editing the system image.
   Touch, light, motion and EAGL belong in injected libraries; launchd jobs belong in `/redwood`.

The uncomfortable conclusion is that our storage and console choices, not the kernel port, created most of
the recurring blockers. The kernel work is real and in places ahead of what a first boot needs; the platform
around it made every step harder than it had to be.
