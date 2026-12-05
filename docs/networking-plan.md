# Wi-Fi / networking on alioth (Mi 11X, SM8250, Adreno 650): port plan

Status: **research only**, 2026-12-05. Read-only clones in `/tmp/opencode`
(`Akhdaa/hakios-xiaomi-munch` `main` @ `9144f00`; `xiongnemo/hakios-alioth`
branch `alioth` @ `183c1e9`), plus `phone/live.dts` from this workspace. No
device, CI or flash command was run; this file is the only change.

Two premises need correcting before the plan:

1. **`xiongnemo/hakios-alioth` is not a sibling phone — it is this phone.**
   `alioth` is the Redmi K40 / POCO F3 / Mi 11X (the DT says
   `androidboot.cert=M2012K11AI`). That repository already has working Wi-Fi
   on Mi 11X hardware: scan, WPA2 join, `en0`, DHCP, 309–426 Mbit/s
   (`docs/alioth/status.md:33,72`). Our tree did not merge it.
2. **Wi-Fi is QCA6390 on PCIe0, not WCN6750/WPSS.** The earlier
   `hakios-net` import took the WCN6750 path; that is the Mi 10 / SC7280
   radio and alioth never executes it.

## 1. What the phone actually has (our own DT, not memory)

| Fact | Evidence in `phone/live.dts` |
|---|---|
| Wi-Fi is a **QCA6390** | `wlan: qcom,cnss-qca6390@b0000000`, `compatible = "qcom,cnss-qca6390"` (`:8227-8228`) |
| Host is **PCIe0**, domain 0 | `qcom,wlan-rc-num = <0x00>` (`:8237`); `pcie0: qcom,pcie@1c00000` (`:10904`), `linux,pci-domain = <0>` (`:10909`) |
| Endpoint node | `pcie0_rp/cnss_pci`, 20 MiB IOMMU pool (`:10962-10986`); `cnss_wlan_region` 0x1400000 (`:35557`) |
| Card enable | `wlan-en-gpio = <&tlmm 20>` (`:8231`); BT enable GPIO 21, SW ctrl GPIO 124 (`:8232-8233`) |
| PCIe reset / wake | PERST# GPIO 79 (`:10920`), WAKE# GPIO 81 (`:10921`) |
| PCIe core power | `pcie_0_gdsc` @ `0x16b004` (`:3832-3838`), supply phandle `0x16d` |
| Rails | AON/DIG = `pm8150_s6` (`:6115`), IO = `pm8150_s4` (`:6087`), RFA1 = `pm8150_s5` (`:6101`), RFA2 = `pm8150a_s8` (`:6542`) |
| MHI on the card | 30 channels, 32 KiB buffers, `qcom,cmd_db_name = "smpf2"` (`:8242`, `:8260-8263`) |
| Separate modem | `pcie2 @1c10000` (`:11084`), `mhi_0` with `esoc-names = "mdm"` (`:11143-11156`) — **not** the Wi-Fi controller |
| PCIe1 is the 60 GHz wil6210 and is disabled | `status = "disabled"` (`:11048`) |

`phone/iomem.txt` agrees: the only `cnss` window is inside
`60300000-63ffffff : qcom,pcie@1c00000`. The kernel command line
(`phone/cmdline.txt`) has no Wi-Fi argument; nothing is started today.

**Verdict:** the hardware claim is right — QCA6390, PCIe0 + MHI — and it is
the same chip munch uses. It is not WPSS and it is not the modem's PCIe2.

## 2. What munch proves (task 3, plainly)

Munch (POCO F4, SM8250-AC) is **not** a modem-only tree. It drives both, and
its Wi-Fi is the same QCA6390 path we need:

| Part | State on munch | Evidence |
|---|---|---|
| Wi-Fi | **Works**: QCA6390 on PCIe0, own firmware, joins from Settings | `README.md:20`, `devices/munch/device.conf:25`, `configs/munch.config:24,56-59` |
| Modem | **Partial**: X55 on PCIe2 boots to mission mode, then restarts after ~1 min; no SIM/signal/data; kit does not start it | `README.md:32`, `device.conf:27` |

What the modem took: BHI download with **MSI on and a cacheable SMMU
buffer** (the OnePlus 8 Pro fix), Sahara (11 images), QRTR with 46 services,
DMS online, NAS answering, carrier config over TFTP; it still restarts
before registration (`README.md:32`). None of that is needed for Wi-Fi.

Its Wi-Fi files are the alioth stack, ported:
`devices/munch/drivers/wifi/hakios.munch_pcie.c` (944 lines; steps
`pcie_probe=1..4`, config ID `0x17cb:0x1101` at `:494,558`) and
`hakios.munch_mhi.c` (1,177 lines; header `:1-30` says ported from alioth
`umi_wifi.c`). **Verdict:** munch corroborates the QCA6390 path; it is not a
shortcut around it, and its modem work is unrelated.

## 3. What `xiongnemo/hakios-alioth` carries (the exact device)

Their kernel is XNU `8796.121.2`; ours is `8796.141.3`. Wi-Fi works there
with Linux `ath11k` compiled as **kernel code**, not userland and not a
FreeBSD kernel (`docs/alioth/status.md:33`; throughput `:72`).

### 3.1 Layering

| Layer | Files (branch `alioth` @ `183c1e9`) | Size |
|---|---|---|
| PCIe0 + rails + MHI + QRTR/QMI | `devices/redmi-k40/overlays/xnu/files/bsd/dev/umi_pcie.c` 363; `umi_rpmh.c` 674; `umi_mhi.c` 810; `umi_wifi.c` 997 | 2,844 lines |
| Radio shell / firmware / station / Apple80211 | K40 overlay `hakios.wifi.c` 4,702; `hakios.wlfw.c` 819; `hakios.qmi.c` 993; `hakios.lx.c` 659; `hakios.net.c` 459; `hakios.sta.c` 642; `hakios.apple80211.c` 1,025 | 9,299 lines |
| IOKit surface | `xnu/files/iokit/Kernel/hakios.wlan.cpp` 137 | 137 |
| LinuxKPI functions (FreeBSD-shaped) | K40 overlay `wifi/lx/src/lx_80211.c` 2,825; `lx_base.c` 1,367; `lx_bus.c` 1,196; `lx_wpa.c` 687 | 6,075 lines |
| Firmware reader | `xnu/files/bsd/dev/hakios.image.c` 187 | 187 |
| Driver proper | Linux **7.0.14** `drivers/net/wireless/ath/ath11k` | 18 of 33 `.c`, 1,282,308 B source |

The K40 overlay copies replace the smaller generic `wifi/lx` files; use the
overlay versions (`devices/redmi-k40/overlays/wifi/lx/src/`), not
`wifi/lx/src/` (2,825 vs 2,097 for `lx_80211.c`).

**How the object is made.** `tools/mk-ath11k.sh` pins Linux 7.0.14
(`:39-40`) and FreeBSD 15.1 headers (`:74-93`), compiles the driver subset
with `clang -target arm64-apple-ios16.5 -mkernel` (`:117-127`), resolves
only kernel libc names, stubs every not-yet-built driver function, and
exports exactly four entry points (`:160-183`):

```
lx_prepare  lx_start  lx_stop  lx_transmit
```

`xnu-build.sh:8-19` links `xnu-deps/build/ath11k/out/ath11k.o` through
`HAKIOS_OBJECTS`, which reaches `LD_KERNEL_ARCHIVES`. The build prints the
object size (`mk-ath11k.sh:185`); no `.o` is committed.

**Kernel API it needs.** Exactly the **40 `lx_os_*` calls** in
`devices/redmi-k40/overlays/xnu/files/bsd/sys/hakios.lx.h`, implemented by
`hakios.lx.c`. Categories: zeroed memory, radio-visible uncached memory,
register mapping, print/tell/panic, monotonic time, kernel threads, one
mutex + sleep/wakeup, random, boot option, firmware file, rproc boot, radio
MAC, network credentials, `ifnet` attach/link/input, MSI/GIC attach and
masking, and the station scan/join/leave contract (`hakios.sta.h`). Nothing
runs in interrupt context. FreeBSD is a **build-time header dependency
only** — no FreeBSD kernel code is ported.

### 3.2 Firmware: from `/vendor`, but not read from `/vendor` at runtime

The reference boots from a small RAM image; `userland/build.sh` copies the
pulled files into `/fw`, and `hakios_image_file()` reads that image.
`hakios_wifi_driver_file()` maps ath11k's Linux names to the vendor names
(`hakios.wifi.c:4197-4219`):

| ath11k asks | file in `fw/` | check |
|---|---|---|
| `amss.bin` | `qca6390/amss20.bin` | size printed, not fixed |
| `m3.bin` | `qca6390/m3.bin` | **must be `0x411bc` (266,684 B)** — `hakios.wlfw.c:760-767` |
| `board.bin` | `qca6390/bd_k11a.elf` | vendor board data |
| `regdb.bin` | `qca6390/regdb.bin` | regulatory DB |
| `network` | SSID line 1, passphrase line 2 (up to four pairs) | not firmware |
| `mac` | 17-char radio address | optional |

Source on the phone: `/vendor/firmware_mnt/image/qca6390/…` and
`WCNSS_qcom_cfg.ini` from `/vendor/etc` or `/vendor/firmware`. **Do not pull
the WPSS set** (`wpss.mdt`, `wpss.b02-b09`, `bd_m20gl.elf`,
`regdb_xiaomi.bin`); it belongs to WCN6750 and only feeds the unused ladder.

Our delivery is already sketched on `hakios-net2`: `tools/mkadt.py
--wifi-fw DIR` writes `/sweet-wifi` properties `qca6390-amss`,
`qca6390-m3`, `qca6390-board`, `qca6390-regdb`, `qca6390-config`,
`network`, `mac`. That is the right contract (before root mount), but the
`hakios-net` adapter still only knows the WPSS names and must be replaced.

### 3.3 Boot arguments (reference, `docs/alioth/boot-args.md:64-70`, `hakios.wifi.c:100-140`)

| Argument | Meaning |
|---|---|
| `wifi=1` | master gate; also implies `wifi_irq=1 wifi_ba=1 wifi_wide=1` |
| `wifi_lx=2` | use Linux ath11k, not the stand-in; `wifi_lx_step=MS` traces stubs |
| `wifi_smmu=2` | give the radio's SMMU stream our page tables (DMA); `1` only reads |
| `wifi_scan=1` | radio up, station interface, scan only |
| `wifi_join=1` | join `fw/network`, keep the link behind `en0` |
| `wifi_keep=1` | stay up while the system runs (else stop after the steps) |
| `wifi_file=0` | do not auto-join; wait for Settings/wifid |
| `wifi_mac=…` | radio address from `fw/mac` |
| `wifi_irq=1`, `umi_wifi_irq=2` | MSI instead of polling; `2` also MHI vectors 0-2 |
| `wifi_idle=50`, `wifi_mon_ms=100`, `wifi_wq_idle=1000` | idle/poll cadence |
| `wifi_he=1` | include HE (Wi-Fi 6) capabilities |
| `wifi_mimo=1` | SM power save "off", two receive chains |
| `wifi_ht_ampdu=3`, `wifi_rssi_event=1`, `wifi_answers=1`, `wifi_off_wait=300` | throughput / status-bar / wifid / shutdown fixes |
| `wifi_step=N`, `wifi_mission=1`, `wifi_cal=1`, `wifi_radio_read=1`, `wifi_return=1` | step ladder; `wifi_again=1` has reset the phone twice — do not use |
| `pcie_probe=N` (munch), `umi_wifi_step=N` (alioth) | PCIe/radio diagnostics |

## 4. Our tree today: the prior attempt and why it is not done

`ios-sweet-integrate` is XNU `8796.141.3` with `0200` GPU, `0300` USB,
`0400` SWEETBOX, `0500/0501` battery/haptic/torch. `find . -iname '*wifi*'`
in the working tree returns **nothing**: no driver, no PCIe, no MHI.

There are two unmerged branches:

| Branch | Commit | What it has | What it lacks |
|---|---|---|---|
| `hakios-net` | `32edc82` | 27,013 insertions; `xnu/patches/0300-hakios-net.patch` (9,261 lines); 7 XNU files + adapter compile-only | ath11k object; UMI/QCA path is stubbed out (`umi_wifi_is_board()` returns **false**, adapter `:197-212`); adapter knows WPSS names, not `qca6390-*`; never booted |
| `hakios-net2` | `ba0a195` | decision report `research/hakios-net-decision.md`; `mkadt --wifi-fw` with correct `qca6390-*` names | still no driver, no object, adapter unchanged |

`hakios-net` was imported from reference commit `adc69bca` (2026-11-26);
the reference is now `183c1e9`, which adds the Settings scan/switch rework
(`docs/alioth/wifi-settings.md`, SunStarJ `35fae74`, merged 2026-12-02),
`wifi_rssi_event`, and reconnect fixes. A straight cherry-pick is stale.

Useful fact: the GIC SPI dispatcher the reference added already exists in
our tree as `gic_v3_spi_attach/mask/detach` in
`hakios-port/adapter/hakios_gpu_adapter.c:538-616` (used by GPU `0200`).
**Reuse it**; do not import `xnu/files/osfmk/arm64/gic_v3_irq.c`.

## 5. Ranked plan

Effort is in working sessions on the phone; "visible" means on the panel.

| # | Step | Effort | Proves / delivers | Risk |
|---|---|---:|---|---|
| 1 | **PCIe0 link probe** (section 6): read-only survey, then power + train; `pcie_probe=1..4` or `umi_wifi_step=1..2` | **1–2** | link up, `0x17cb:0x1101`; a log line in one day | low; must not read powered-down apertures |
| 2 | **Rebase and correct the import**: take `183c1e9` K40/UMI files, replace the WCN6750 stubs, rename patch `0300-hakios-net` → `0600` (0300 is USB), rebase on `hakios-integrate`, adapt ADT properties | **2–3** | compiles and links in our tree | medium: base drift, ifnet/GIC ABI |
| 3 | **Build `ath11k.o` in CI**: cache the Linux 150 MB + FreeBSD 253 MB archives, run `mk-ath11k.sh`, add `HAKIOS_OBJECTS` | **2–3** | the 1.28 MB driver becomes one object | **critical path**; clang/ld64 and headers are the multi-day unknown |
| 4 | **MHI/BHI → mission mode**: SMMU stream `0x1c01`, BHI/Sahara, AMSS, QRTR/IPCR | **2–3** | firmware runs; QRTR services appear | medium; MSI/SMMU timing |
| 5 | **ath11k up + scan**: `wifi_lx=2 wifi_smmu=2 wifi_scan=1` | **2–3** | beacons parsed; nearby APs in the log | low once 3–4 pass |
| 6 | **WPA2 join + `en0` + DHCP** | **2–3** | traffic through the phone's radio | medium; WPA2/4-way, keys |
| 7 | **Settings/Apple80211/wifid + IRQ/RSSI/reconnect** | **2–3** | **Settings > Wi-Fi shows networks, joins, switches** | medium; `wifid` surface |

Total **12–18 sessions**, realistically 3–5 weeks part-time. Steps 2 and 3
can run in parallel with 1. Steps 5–7 are the reference's already-debugged
code once the object links; the honest risk is 2–3, not 5–7.

**Do not** start with the modem: Wi-Fi is PCIe0, modem is PCIe2. **Do not**
port a native driver (30–60 sessions). **Do not** import the reference's
whole `xnu/hakios.patch` (73 files) over our GPU/USB/SWEETBOX tree.

## 6. First milestone that is visible on the phone

**Settings > Wi-Fi lists nearby 2.4/5 GHz networks** — step 7, about
**8–12 sessions** in, after scan (5), join (6), and the Apple80211 surface
wifid reads. That is the first *panel* result.

Earlier results are log-only, not visible:

- step 1 (1–2 sessions): `pcie: THE LINK IS UP …` and vendor/device
  `0x17cb:0x1101`;
- step 4 (5–7 sessions): MHI mission mode, QRTR services;
- step 5 (7–10 sessions): scan results in the kernel log.

## 7. Smallest experiment that proves PCIe link-up, no driver port

The addresses, GPIOs and chip are identical to the munch/alioth code, so
this is a ~500-line import, not a design:

| Item | Value (our DT) | Reference |
|---|---|---|
| GCC base | `0x00100000` | `hakios.munch_pcie.c:37` |
| PCIe0 PARF / PHY | `0x01c00000` / `0x01c06000` | `umi_pcie.c:8-15` |
| DBI / ELBI / ATU / CONF / BAR | `0x60000000` / `+0xf20` / `0x60001000` / `0x60100000` / `0x60300000` | `umi_pcie.c:8-15` |
| PCIe0 GDSC | `0x16b004` | `phone/live.dts:3832` |
| PERST# / WAKE# / WLAN_EN | GPIO 79 / 81 / 20 | `phone/live.dts:10920-10921,8231` |
| Link state | `PARF_LTSSM 0x1b0` (0x11 = L0), `ELBI_SYS_STTS 0xf28` bit 10, `DBI_LINK_STATUS 0x80` bit 29 | `hakios.munch_pcie.c:65,478-479,499-531` |
| Expected ID | vendor `0x17cb`, device `0x1101` | `hakios.munch_pcie.c:494,558` |

**T0 — half a session, read-only.** Port only munch step 1
(`hakios.munch_pcie.c:6-12,886-915`): map GCC/PARF/PHY/ELBI, read the GDSC
and the six PCIe0 clock gates, GPIO 20/79/81, `PARF_LTSSM`,
`ELBI_SYS_STTS`, `DBI_LINK_STATUS`. No writes, no DMA, no bus mastering.
Boot `pcie_probe=1`. This says what the Android bootloader left: link
already up, or GDSC/clocks off and LTSSM 0. It cannot break the phone.

**T1 — 1–2 sessions, the actual proof.** Add steps 2–4 (power the rails,
PHY sequence, release PERST#, train, read config space) from
`hakios.munch_pcie.c:87-102` or the reference's `umi_rpmh.c` +
`umi_pcie.c`. Boot:

```
… pcie_probe=4
```

Success, in order:

```
pcie: THE PHY IS READY (status …)
pcie: THE LINK IS UP: gen 3, x1; the root port is 0x…
pcie: THE CARD ANSWERS: vendor 0x17cb, device 0x1101 (QCA6390)
```

Stop there: memory decoding on, **bus mastering off**, no MHI, no firmware,
no ath11k. If T1 fails, nothing above it can work, so this is the cheapest
go/no-go in the whole plan.

## 8. Verdict, bluntly

- **A day:** the DT facts (done here) and the read-only PCIe survey; with
  luck, T1 link-up.
- **A week:** PCIe + MHI + firmware mission mode, if the object builds.
- **Multi-week:** Settings > Wi-Fi. It is 12–18 sessions because it is a
  merge of a 13,000-line board layer, a 6,000-line LinuxKPI shim and a
  1.28 MB driver compiled into XNU — not because anyone still has to invent
  the protocol.
- The fastest correct path is **copy the exact-device stack from
  `xiongnemo/hakios-alioth` @ `183c1e9`**, not the sibling munch and not a
  new driver. Our prior `hakios-net` branch is a useful head start for the
  XNU files, but it points at the wrong radio (WCN6750) and has no driver
  object; treat it as scaffolding, not a port.
- Wi-Fi does not require the modem, GPU or USB work. It does require
  accepting a multi-week integration and CI time, and it will touch
  `bsd/conf/files`, `sweet_ufs_init()`, the ADT and the CI workflow.

## 9. Sources

- `Akhdaa/hakios-xiaomi-munch` `main` @ `9144f00`: `README.md:20,32`;
  `devices/munch/{device.conf:25,27,README.md:20,32,configs/munch.config:24,56-59}`;
  `devices/munch/drivers/wifi/{hakios.munch_pcie.c:1-110,494,558,hakios.munch_mhi.c:1-30}`.
- `xiongnemo/hakios-alioth` `alioth` @ `183c1e9`: `docs/alioth/status.md:29-45,72`;
  `docs/alioth/boot-args.md:64-70`; `docs/alioth/wifi-settings.md`;
  `devices/redmi-k40/{boot.args:1,xnu-device.patch:11}`;
  `devices/redmi-k40/overlays/xnu/files/bsd/{dev/umi_*,dev/hakios.*,sys/hakios.lx.h}`;
  `devices/redmi-k40/overlays/wifi/lx/src/*`; `xnu/files/bsd/dev/hakios.image.c`;
  `tools/{mk-ath11k.sh,mk-wlfw.sh}`; `xnu-build.sh:8-19`.
- Ours: `phone/live.dts:8227-8263,10904-10995,11084-11156,35557`;
  `phone/{cmdline.txt,iomem.txt}`; `README.md:383-424`, `BRANCHES.md`;
  branches `hakios-net` (`32edc82`, `hakios-port-net/`,
  `xnu/patches/0300-hakios-net.patch`) and `hakios-net2` (`ba0a195`,
  `research/hakios-net-decision.md`, `tools/mkadt.py --wifi-fw`);
  `hakios-port/adapter/hakios_gpu_adapter.c:538-616`.
- Independent corroboration: `rui12366B/UniXNU-gts7xlwifi` (SM8250-AB +
  QCA6390 ath11k, mentioned in `NOTES.md:2836`); `FFT-infra/UniXNU-alioth`
  board notes (its own PCIe step hangs; not a working port).
