# alioth kit 1.9 — runtime facts (what actually boots)

Read-only inspection of `/home/sharan/Documents/Workspace/alioth-kit-1.9` and the assembled
`/home/sharan/Documents/Workspace/ios-alioth-k40` (the package the user booted on Mi 11X / alioth).
No device and no CI were used. Everything below is measured from the files, not inferred from source
intent; where a number comes from source (e.g. loader appends) it is marked as such.

---

## 1. `boot/run-payload.bin` — format, exact cmdline, ADT

`tools/mkpayload.py` (ours) expects **`SWEETXNU`**, a flat header with `adt_off`/`adt_size` at
`0x20` and a 608-byte cmdline at `0x48`. The kit's payload is a **different container**: `XNUP`.
`mkpayload.py` would reject it, so it was decoded by hand.

```
offset  size  field
0x000   4     magic  = 0x50554E58  ("XNUP", little-endian)
0x004   4     total  = 40,677,040  (bytes of body after this 8-byte header)
0x008   24    entry { char name[16]; u32 len; u32 reserved; }
              data follows, padded to 16 bytes
...           repeated; a 24-byte all-zero terminator ends the container
```

Measured entries in the assembled payload (`boot/run-payload.bin`, 40,677,048 bytes):

| name | data offset | length | padded end |
|---|---:|---:|---:|
| `kernel` | 32 | 17,669,520 | 17,669,552 |
| `ramdisk` | 17,669,576 | 23,007,232 | 40,676,808 |
| `cmdline` | 40,676,832 | 183 (incl. NUL) | 40,677,024 |
| terminator | 40,677,024 | 24 zeros | 40,677,048 |

**There is no ADT in the payload.** `adt_size` is not a field; the loader synthesises the Apple
device tree at run time from `prebuilt/device-tree.dtb` (933,795 bytes, appended to the boot image,
see §2) plus the iPhone identity in `loader.efi`. So the "ADT size" question has no answer in the
kit's format: only the kernel, the root disk and the cmdline travel in `run-payload.bin`.

For comparison, our own `ios-sweet/shim/out/payload.bin` (stale) is `SWEETXNU` v1, 10 segments,
`adt_off=0xfdd230`, **`adt_size=10,104`**, cmdline at `0x48`:
`debug=0xc serial=3 cpus=1 keepsyms=1 rd=ufsroot0 sweettouch=1 sweettouchdelay=0 sweetkeys=1 sweetusb=1`.
The current `ios-sweet/shim/out/alioth.adt` on disk is 94,788 bytes; the payload on disk predates it.

### Exact cmdline carried by the kit's payload (183 bytes with NUL)

```
sb_delay=8 bootcpu=7 cpus=7 adsp=1 adsp_umi=1 sound=4 gpu=1 fb_threads=4 fb_filter=0 cpufreq=1 wifi=1 umi_bt=1 cam=5 torch=3 usb=3 wifi_file=1 touch_exit=0 wifi_mac=8a:f9:bf:2d:a0:e9
```

This is the **bake-time** line. `start.sh` / `start.ps1` rewrite only the tail at boot:

```
<line above> epoch=<UTC unix seconds> [cam_back=ultra|macro] [apps_token=<32 hex>] [touch_exit=1]
```

- `epoch=…` is always appended (clock is set from it).
- `cam_back=…` only when `--back ultra|macro`; wide is the baked default (no token).
- `apps_token=…` only when `apps/*.ipa` exist and the PC has a LAN address; token is accepted by
  `ipainstall -d` on port 48620.
- `--touch-exit` **removes** the baked `touch_exit=0` and appends `touch_exit=1` (five fingers end iOS).
- `--no-baseband` removes `dt_baseband=…`/`mdm_*` **if present**. In kit 1.9's baked line none are
  present (no modem args), so for this package `--no-baseband` is a no-op.

The loader prepends its own arguments at run time (source `loader/loader.c`), in this order:
`debug=0x8` (+`serial=3` only if the platform has a UART; alioth's is muxed as SPI, so **not**
added), `cpus=1` only if the payload lacks `cpus=`, `usbfree=1` when `usb>=2` and the kernel runs on
another core, `rd=md0` (the payload's `ramdisk` entry), `hv_wdt_pet=1` if armed,
`vm_compression_limit=262144` above 8 GB, then computed `fb_slots_more=`/`fb_slots_pa=`,
`otg_pool_pa=`, `ufs_shared_pa=`, `darwin_map_pa=`, `battery_shared_pa=`. The payload's own words
come **last**. The device kernel then appends `k40_defaults` (see §4) when a key is absent.

---

## 2. `boot/alioth-boot.img` — shim / loader split, and `kernel-k40.bin`

`file`: `Android bootimg, kernel (0x10008000), ramdisk (0x11000000), page size: 2048`.
Header v1, name/board **`HACKiOS`**, cmdline empty, 2,043,904 bytes total.

| field | value |
|---|---:|
| kernel_size | 2,039,376 |
| kernel_addr | 0x10008000 |
| ramdisk_size | 5 (empty) |
| ramdisk_addr | 0x11000000 |
| page_size | 2048 |
| header_version | 1 |

The boot-image "kernel" is **gzip**, not XNU. Decompressed: **3,284,240 bytes**, which is three
things concatenated, then 8 bytes of 16-byte padding:

| part | size | what |
|---|---:|---|
| BootShim | 176 | AArch64 Linux-Image stub (`tools/bootshim.S`): copies FD to `FD_BASE=0x9FC00000`, copies the XNUP payload to `PAYLOAD_BASE=0xF0000000`, branches to the FD |
| SILICIUM_UEFI.fd | 3,145,728 (0x300000) | Mu-Silicium UEFI for `alioth`, with the XNU loader hook |
| XNUP usb-payload | 138,328 | `loader.efi` (138,240) + `usb=2`; built by `xnuloader/mkpayload.py --usb` |
| trailing FDT | 933,795 | `device-tree.dtb` (`d00dfeed…`), appended after the gzip stream by `mkimage.py` |

So the split is: **Android bootimg → 176-B shim → 3-MiB UEFI FD → loader.efi (staged payload) →
XNU**. `boot/run-payload.bin` is staged separately by `fastboot stage` and is read by the loader;
the boot image only carries the loader, not the kernel.

`prebuilt/kernel-k40.bin`: **Mach-O 64-bit arm64 executable**, flags `NOUNDEFS|PIE`,
**17,669,520 bytes**. It is byte-for-byte the `kernel` entry of `run-payload.bin` (same size and
offset). Version banner in `strings`:

```
Darwin Kernel Version 22.5.0: Sat Dec  5 13:22:28 UTC 2026; runner:xnu-8796.121.2-dirty/BUILD/obj/DEVELOPMENT_ARM64_BCM2837
```

(`22.5.0` = Darwin for iOS 16.5; `-dirty` because the device overlay is applied on top of the tag.)

---

## 3. Provenance: commit, config, patches, overlays

`prebuilt/BUILD`:

```
alioth kit 1.9
built 2026-12-05 13:25 UTC from 46612618109fab9061d978741704b195351f1a91
kernel: xnu-8796.121.2 with HakiOS and devices/redmi-k40 (no firmware in it)
userland: devices/redmi-k40/overlays/userland, COMPILE_ONLY=1 (GL=1, Mesa 25)
```

- **Kit commit:** `46612618109fab9061d978741704b195351f1a91` (`xiongnemo/hakios-alioth`).
- **XNU base:** tag `xnu-8796.121.2`, commit
  `c54f35ca767986246321eb901baf8f5ff7923f6a` (pinned in `source/xnu/apply.sh`).
- **Kernel config** (`build-kernel.sh` → `xnu-build.sh`): stock Makefile build, no separate config
  file, with
  `SDKROOT=iphoneos ARCH_CONFIGS=ARM64 MACHINE_CONFIGS=BCM2837 KERNEL_CONFIGS=DEVELOPMENT`,
  `BUILD_WERROR=0 BUILD_LTO=0 DO_CTFMERGE=0`, and `HAKIOS_OBJECTS=<ath11k.o>` when the Wi-Fi object
  exists. Output: `BUILD/obj/DEVELOPMENT_ARM64_BCM2837/mach.development.bcm2837`. Bluetooth
  firmware is embedded only when `BT_EMBED!=0`; the published kit leaves it out (`fw-bluetooth` absent).
- **Patch list applied to XNU, in order** (`prepare.py`):
  1. `xnu/apply.sh` — Apple tag → `xnu/hakios.patch` (**73** changed files) + `xnu/files/`
     (**110** new files).
  2. `devices/redmi-k40/xnu-device.patch` (**10** changed files), re-applied/reversed idempotently.
  3. `devices/redmi-k40/overlays/xnu/files/` — **130** files copied over the tree (adds/overrides).
  4. HFS+ (`hfs/`, Apple hfs-627.100.6), msdosfs, NTFS sources fetched and patched in.
- **Device overlay files compiled into the kernel** (130, by directory):

```
bsd/dev: alioth_dsi.c alioth_mdm.c alioth_mhi.c alioth_pcie2_phy.h coachz_bb_channels.h
  coachz_bb_control.h coachz_bb_data.h coachz_bb_pdp.h coachz_bb_qmux.h coachz_bb_sahara.h
  hakios.adreno.c hakios.adsp.c hakios.apple80211.c hakios.battery.c hakios.board.c
  hakios.camera.c hakios.cpufreq.c hakios.display.c hakios.dwc3.c hakios.dwc3.h
  hakios.dwc3.LICENSE hakios.dwc3regs.h hakios.exfat.c hakios.exfat_core.c hakios.exfat.h
  hakios.fs.c hakios.goodix.c hakios.haptic.c hakios.input.c hakios_imsrtp_abi.h
  hakios.lp.generic_hub.c/.h hakios.lp.h hakios.lp.names.h hakios.lp.usb.c/.h
  hakios.lp.usbhub.c hakios.lp.xhci.c hakios.lp.xhci_commands.c hakios.lp.xhci_devconf.c
  hakios.lp.xhci_events.c hakios.lp.xhci_private.h hakios.lp.xhci_rh.c hakios.lx.c
  hakios.mic.c hakios.net.c hakios.nfc.c hakios.otg.c hakios.pd.c hakios.pd_pe.c/.h
  hakios.qmi.c hakios.slpi.c hakios.sound.c hakios.speaker.c hakios.sta.c hakios.thermal.c
  hakios.torch.c hakios.ufs.c hakios.uim_status.h hakios.usb.c hakios.usbhid.c
  hakios.usbhost.c hakios.usbmsc.c hakios.wds_binding.h hakios.wifi.c hakios.wlfw.c
  umi_baseband.h umi_bb_pending.h umi_bluetooth.c umi_camera.c umi_camera_dma.c
  umi_cellinfo.inc umi_cellinfo_qmi.h umi_cs35l41_audio.h umi_cs35l41_otp.h umi_gnss_abi.h
  umi_gnss.inc umi_gnss_qmi.h umi_ims.inc umi_ims_protocol.h umi_keys.c umi_mhi.c
  umi_pcie.c umi_pcie_phy.h umi_rpmh.c umi_touch_boost.c umi_touch.c
  umi_voice_audio_control.inc umi_voice.inc umi_wifi.c
bsd/hfs: hfs_builtin.c
bsd/kern: kern_minimac.c subr_log_stream.c
bsd/miscfs/ramfs: ramfs.c
bsd/sys: alioth_mhi.h alioth_qrtr.h alioth_sahara.h hakios.audio.h hakios.bluetooth.h
  hakios.board.h hakios.display.h hakios.idle.h hakios.input.h hakios.lx.h hakios.nfc.h
  hakios.qmi.h hakios.qrtr.h hakios.sta.h hakios.thermal.h umi_mhi.h umi_pcie.h
bsd/uxkern: ux_exception.c
iokit/Kernel: GenericARMPE.cpp hakios.alioth_baseband.cpp hakios.bluetooth.cpp
  hakios.gpu.cpp hakios.media.cpp hakios.sensors.cpp hakios.usbmux.cpp
  MiniIOMobileFramebuffer.cpp MiniIOSurface.cpp MiniIOSurface.h
osfmk/arm: pmap/pmap.h
osfmk/arm64: gic_v3_irq.c hakios_prof.c loader_return.c psci_smp.c psci_smp.h
pexpert/arm: pe_bootargs.c
```

The device build is a *superset* of HakiOS: `xnu-device.patch` selects the `alioth` platform,
loads `boot.args` as `XL_CMDLINE`, and `run.sh` appends `wifi-boot.args` (`wifi_file=1 wifi_mac=…`)
when `wifi=1` and no `wifi_mac=` is present.

---

## 4. Boot arguments, in order — theirs vs ours

**Theirs.** Baked line (§1) + `epoch` + optional `cam_back` / `apps_token` / `touch_exit=1`.
The loader prepends `debug=0x8`, `rd=md0`, the shared-memory addresses; the kernel appends
`k40_defaults` (see below) to `PE_boot_args` only, not to `boot_args.CommandLine`.

**Ours** (known-good line, `README.md` 2026-11-26 / `ios-sweet/tools/mkpayload.py` invocation):
`debug=0xc serial=3 cpus=8 keepsyms=1 -noprogress rd=ufsroot0 …`.

| their argument (in line order) | ours | note |
|---|---|---|
| `sb_delay=8` | — | **lack**: SpringBoard start delay |
| `bootcpu=7` | — | ours clears CPUs with PSCI, `cpus=8` |
| `cpus=7` | `cpus=8` | both SMP; different count |
| `adsp=1` `adsp_umi=1` | — | **lack**: no ADSP/audio DSP |
| `sound=4` | — | **lack**: no audio |
| `gpu=1` | `adreno=22` + `sweetgpu=0`, `gpu_irq=1`, `gpu_spaces=1`, `gpu_table_update=1` | different GPU driver |
| `fb_threads=4` `fb_filter=0` | — | **lack**: their display pipeline |
| `cpufreq=1` | — | **lack** |
| `wifi=1` | — | **lack**: no Wi-Fi |
| `umi_bt=1` | — | **lack**: no Bluetooth |
| `cam=5` | — | **lack**: no camera |
| `torch=3` | — | **lack** (ours parked) |
| `usb=3` | `usb=2` + `usbhakios=1 usbreplay=1` | we have the `usb=3` path but it is unverified |
| `wifi_file=1` | — | **lack**: baked Wi-Fi network |
| `touch_exit=0` | — | **lack**: no five-finger exit (ours has `sweettouch=1`) |
| `wifi_mac=8a:…` | — | **lack**: phone's Wi-Fi MAC |
| `epoch=…` (runtime) | — | **lack**: our clock is not set from the cmdline |
| `cam_back=…` (runtime) | — | **lack** |
| `apps_token=…` (runtime) | — | **lack**: no IPA push |
| `dt_baseband=1` / `mdm_*` | — | absent in this kit's line too; `--no-baseband` is a no-op here |
| — | `debug=0xc serial=3 keepsyms=1 -noprogress` | ours only |
| — | `rd=ufsroot0` (vs their `rd=md0`) | **root model differs**: UFS root vs RAM disk |
| — | `unentitled_ios_sim_launch=1 ignition_level=1 wdt_test=no_user_checkin ufsrw=1 rootrw=1 launchd_unsecure_cache=1 wdt=-1` | ours only |
| — | `sweettouch=1 sweettouchdelay=0 sweetkeys=1 sweetusb=0 sweetbox=1 batteryhakios=1 board_pil_gpu=0x8681a000 board_pil_gpu_size=0x2000` | ours only |

Kernel-side defaults the kit appends when absent (their runtime line, not `boot_args`):
`touchscreen=1 umi_keys=1 umi_haptic=5 mic=4 cpugov=1 gpugov=1 panel_sleep=1
exec_env=CA_FRAME_RATE_POLICY=2,CA_ACCEL_BACKING=0 slpi=1 refresh_idle=1 gpu_sleep=1 gpu_recover=1
bl_auto_pct=40 gpu_irq=1 umi_wifi_irq=2 wifi_idle=50 wifi_mon_ms=100 mdm_irq=1 glink_irq=1 bt_irq=1
gpugov_idle=1 gov_idle=100 sound_pause=10 wifi_rssi_event=1 nfc=2`.

Our port's equivalent compiled defaults live in the sweet patches and ADT; no `k40_defaults` table.

---

## 5. Userland inventory (`prebuilt/userland/`, 73 files)

Loadable binaries/dylibs; `.nm` files are symbol dumps, not runtime pieces.

| file | bytes | what it is |
|---|---:|---|
| `apfs_mmap_test` | 67,576 | APFS `mmap`/`vnop_pagein` read+hash test |
| `battery_test` | 69,704 | PM8150B fuel-gauge/IOKit battery test |
| `camera_avtest` | 66,808 | AVFoundation video-capture test (camera → 420v buffers) |
| `camera_test` | 102,360 | camera/ISP still-capture + colour-matrix test |
| `cg_test` | 68,256 | CoreGraphics into IOSurface (WebKit-tile path) test |
| `child` | 34,520 | fork/exec helper: reports how it was started |
| `corenfc_probe` | 69,960 | CoreNFC public-API client probe |
| `corenfc_server` | 94,840 | Core NFC server daemon (`com.apple.nfcd`) |
| `cow_test` | 68,264 | copy-on-write `vm_map` test |
| `cpu_test` | 66,576 | CPU count + real parallel-speed test |
| `font_test` | 68,296 | CoreText system-font fallback/render test |
| `gl_test` | 69,144 | Mesa/freedreno GLES triangle + readback client |
| `gnss_feed` | 74,016 | feeds a seed position to locationd/CoreLocation |
| `HakiosAudio` | 68,496 | CoreAudio HAL driver bundle (`HakiosAudio.driver`) |
| `hello` | 16,480 | minimal static raw-syscall hello |
| `hello_dyn` | 66,128 | dynamically linked hello/uname |
| `hk_telephony` | 93,560 | CoreTelephony client (SIM/cell info) |
| `init` | 69,040 | PID 1: mounts `/var`, checks, runs `etc/rc`, execs `launchd.ios` |
| `ipainstall` | 142,424 | IPA installer CLI (path/URL/spool, `-d` port 48620) |
| `IPAInstaller` | 93,784 | IPA Installer app (UI shell around the CLI) |
| `isp_bench` | 101,680 | camera ISP preview timing, writes pictures |
| `jbunpack` | 67,640 | unpacks the jailbreak prefix `.tar.xz` |
| `keychain_test` | 67,952 | keychain add/delete test |
| `libhakios.app.dylib` | 68,248 | injection into Sileo: lifecycle/uid watchdog |
| `libhakios.at.dylib` | 67,088 | assistivetouchd: Home press via `/dev/hakios-touch` |
| `libhakios.bluetooth.dylib` | 68,288 | bluetoothd: QCA6390 H4 init compatibility |
| `libhakios.bthid.dylib` | 89,016 | BTLEServer/bluetoothd: BT HID report stand-in |
| `libhakios.dylib` | 95,800 | **compositor/core injection** into backboardd + containermanagerd; loads `libhakios.gl.dylib`; CA renderer, input, display-link |
| `libhakios.fairplay.dylib` | 70,032 | fairplayd.H2 injection |
| `libhakios.fpd.dylib` | 83,616 | fileproviderd: HFS data volume / "On My iPhone" |
| `libhakios.gl.dylib` | 421,944 | **EAGL → OSMesa**: OpenGL ES 3 implementation for backboardd's render server |
| `libhakios.gl.dylib.nm` | 45,047 | symbol dump of the above |
| `libhakios.lsd.dylib` | 83,384 | lsd: `identifierForVendor`/clipboard unblock |
| `libhakios.mad.dylib` | 84,032 | apsd: MobileActivation/MadGate identity fix |
| `libhakios.media.dylib` | 147,184 | mediaserverd: silent audio + camera metadata |
| `libhakios.np.dylib` | 69,360 | SpringBoard Now-Playing layer probe (`np_probe=1`) |
| `libhakios.pb.dylib` | 68,032 | PosterBoard store isolation (`pb_store=1`) |
| `libhakios.prefs.dylib` | 67,808 | Settings: show Cellular row, guard empty specifiers |
| `libhakios.sb.dylib` | 90,680 | SpringBoard: activation, skip setup, snapshots, delay |
| `libhakios.search.dylib` | 84,312 | searchd: canned-model nil-URL fix |
| `libhakios.store.dylib` | 89,240 | appstored/App Store: storefront answer |
| `libhakios.tweaks.dylib` | 67,976 | Preferences tweak loader (`/var/jb`) |
| `libhakios.ui.dylib` | 111,112 | every app/appex: CoreImage/Metal-context fallback |
| `libhakios.uvfs.dylib` | 83,600 | UVFSService: answers `lifs.kext` grant (USB disk in Files) |
| `libOSMesa.8.dylib` | 14,856,568 | **Mesa 25.0.7 OSMesa** (GLES/GL software + freedreno) |
| `libOSMesa.8.dylib.nm` | 1,330,588 | symbol dump of the above |
| `livefs_auto` | 70,496 | attach/detach a USB partition through userfsd+LiveFS |
| `livefs_mounter` | 72,656 | stand-in for `livefileproviderd` (Files Locations) |
| `livefs_probe` | 70,336 | probes for `UserFS.framework` |
| `loc_enable` | 69,808 | turns Location Services on at boot |
| `logsave` | 69,328 | saves console/os_log to a file |
| `metal_test` | 71,712 | Metal device/feature query test |
| `mg_test` | 66,400 | MobileGestalt `MGGetProductType` test |
| `net_test` | 71,472 | TCP connect/waitaddr test |
| `psample` | 68,768 | `top`-style process sampler |
| `record_test` | 67,704 | AVAudioRecorder test |
| `rwtouch` | 66,728 | raw touch/button writer to `/dev/hakios-touch` |
| `shm_test` | 66,864 | POSIX shared-memory entry test |
| `snap_test` | 67,312 | decodes SpringBoard launch images/snapshots |
| `sound_test` | 69,216 | audio tone/volume test |
| `stage0` | 34,560 | `/sbin/launchd`: mounts `/dev/md1` on `/redwood`, execs `init` |
| `store_test` | 67,984 | uid/store "become" test |
| `surf_test` | 69,672 | `IOSurfaceCreate` test |
| `svc_test` | 83,688 | pid/uid/Mach-service test |
| `torch_test` | 66,416 | `AVFlashlight` test |
| `u2f_test` | 68,288 | U2F/security-key context test |
| `umi_bluetool` | 68,408 | Bluetooth HCI tool (`com.hakios.bluetooth`) |
| `usbmount` | 68,048 | watches `kern.hakios.usbdisk`, mounts HFS/APFS/FAT/NTFS/exFAT |
| `usbmux` | 68,696 | **usbmuxd** for the iPhone USB personality |
| `usbsh` | 69,736 | USB CDC-ACM shell |
| `var_store` | 52,816 | packs/unpacks `/private/var` to flash across boots |
| `vol_ls` | 67,504 | lists mounted volumes/filesystems |
| `wifipw_test` | 67,936 | MobileWiFi password/join test (Wi-Fi itself is the kernel) |

Especially: **compositor injection** = `libhakios.dylib` (backboardd, loads the GL library);
**EAGL** = `libhakios.gl.dylib` (`src/eagl.c`); **Mesa/OSMesa** = `libOSMesa.8.dylib`;
**usbmux** = `usbmux`; **Wi-Fi** has no dedicated userland binary — the kernel
(`bsd/dev/hakios.apple80211.c`, `hakios.wifi.c`, `umi_wifi.c`) answers stock `wifid`, and
`wifipw_test` is only a probe; **sensors** likewise are kernel-side
(`iokit/Kernel/hakios.sensors.cpp`) with the store's `SensorCheck` app as the client.

---

## 6. launchd: theirs vs ours

**Theirs — an image-built job directory, no mailbox.**

- `stage0` is the system image's `/sbin/launchd`; it mounts the small APFS root disk `/dev/md1`
  on `/redwood` and execs `/redwood/sbin/init`.
- `init` (PID 1) mounts ramfs on `/private/var` (or the kept data volume), runs
  `/redwood/etc/rc`, whose default (`rc.launchd`) execs `/sbin/launchd.ios` — Apple's real
  launchd — still as PID 1.
- Jobs live in **`root.apfs:/LaunchDaemons`**, mounted at `/redwood/LaunchDaemons`;
  `/System/Library/LaunchDaemons` is a **symlink to that directory**. The system image is
  rebuilt when jobs change, but the small image is cheap and travels with the kernel.
- `mkjobs.py` copies the chosen stock plists from `sysimage/rootfs/System/Library/LaunchDaemons`,
  redirects stderr to the console, optionally sets `OS_ACTIVITY_DT_MODE`, and with `--rest` strips
  `RunAtLoad`/`KeepAlive` so the remaining ~490 daemons and LaunchAngels start only on Mach-service
  demand. `com.hakios.*.plist` jobs are added by `build.sh`.
- Injection is not plist-level: `init` writes `etc/inject.conf` to
  `sysctl kern.exec_inject`, and the kernel sets `DYLD_INSERT_LIBRARIES`/`exec_inject` per program
  (`libhakios.dylib` → backboardd, `libhakios.sb.dylib` → SpringBoard, etc.).
- No `xpc/launchd.plist` rewriting: Apple's cache is used as shipped; only the job directory is
  ours. `launchctl load` is not used — the directory is read at boot.

**Ours — inline plist + SWEETBOX mailbox.**

- The root is the HFS+ image on `userdata` (or a recovery-installed copy); jobs are files under
  `/System/Library/LaunchDaemons` plus the binary launchd cache
  `/System/Library/xpc/launchd.plist`.
- `tools/sweet-launchd-autorun.py` adds the `com.sweet.autorun` job **inside** that cache (an
  inline `LaunchDaemons` dict entry, `RunAtLoad`, `/usr/libexec/sweet-autorun`), rather than adding
  a separate plist. One unmodified cache is kept as a rescue copy.
- Changes arrive via **SWEETBOX**: a 1 MiB checksummed mailbox in the reserved tail of `userdata`
  (before the 4 MiB console ring), written from recovery ADB by `tools/sweet-box.py apply`, read by
  patch `0400` and installed by `bsd_init` **before launchd**, with `sweetbox=1`. `ROOT/<path>`
  entries need `sweetboxroot=1` and are allowlisted (`private/var/tmp/`, `private/var/mobile/`,
  `usr/local/bin/`, `System/Library/LaunchDaemons/`, `System/Library/xpc/launchd.plist`).
- Net difference: theirs ships jobs in a rebuildable APFS image and reads a job directory at boot;
  ours patches the launchd cache and pushes files through a pre-launch mailbox, so a new job needs
  no image rebuild but does need a patched binary cache and a reboot.

---

## Bottom line

- **Exact baked cmdline:**
  `sb_delay=8 bootcpu=7 cpus=7 adsp=1 adsp_umi=1 sound=4 gpu=1 fb_threads=4 fb_filter=0 cpufreq=1 wifi=1 umi_bt=1 cam=5 torch=3 usb=3 wifi_file=1 touch_exit=0 wifi_mac=8a:f9:bf:2d:a0:e9`
  (runtime adds `epoch=…`, optional `cam_back=…`, `apps_token=…`, `touch_exit=1`). No ADT in the
  payload; the tree is synthesised by the loader.
- **Kernel provenance:** kit commit `46612618109fab9061d978741704b195351f1a91`, XNU
  `xnu-8796.121.2` at `c54f35ca767986246321eb901baf8f5ff7923f6a`, Darwin 22.5.0.
- **Three userland pieces we have no counterpart for at all:** `HakiosAudio` (CoreAudio HAL
  driver), `ipainstall` + `IPAInstaller` (network IPA install), and the camera/ISP userland
  (`camera_test`, `camera_avtest`, `isp_bench`). (We also lack their Wi-Fi/BT/telephony/NFC/LiveFS
  userland, but those are additional, not the three headline gaps.)
