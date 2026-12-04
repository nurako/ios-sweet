# munch (POCO F4, Adreno 650): what the other A650 port says about our park

Status: **research only**, 2026-12-04. Read-only clone of
`https://github.com/Akhdaa/hakios-xiaomi-munch` in `/tmp/opencode/munch`, `main` @ `9144f00`
(30 Nov 2026); branch `metal` @ `4d8ff86` adds only `userland/src/redwood-metal/` and changes
nothing under `drivers/gpu`. No device or CI was touched; this file is the only change.

Our symptom, for the rows below: the first Mesa client submission of a boot draws; later ones
park with `RBBM_STATUS 0xe51005`, `CP_HW_FAULT 0`, `CP_INTERRUPT_STATUS 0`,
`CP_IB1_REM_SIZE` frozen (or 0) and the fence word never advancing; fine after a power cycle,
black after a warm `fastboot boot` (`README.md:51`, `hakios-port-gpu2/PORT-NOTES.md` §21-26).
We boot `gpu_spaces=1 gpu_table_update=1` (`README.md:160`).

`m` = munch `drivers/gpu/hakios.adreno.c`; **ours** = `hakios-port/kernel/bsd/dev/hakios.adreno.c`
(patch 0200); `gpu.cpp` = the matching `iokit/Kernel/hakios.gpu.cpp`. Both descend from
`xiongnemo/hakios-alioth`; munch imported it on 30 Nov (`8d7ce45` "gpu: adreno: update the A650
driver ... Based on ... hakios-alioth drivers/gpu"), so munch is a sibling, not an ancestor.

## 1. Side by side

| Topic | munch (file:line) | ours (file:line) | verdict |
|---|---|---|---|
| SoC / GPU | `README.md:3-4` "POCO F4 (`munch`, also sold as the Redmi K40S): Qualcomm Snapdragon 870 (**SM8250-AC**), **Adreno 650**"; `device.conf:18` "Adreno 650" | Mi 11X `alioth`, SM8250, Adreno 650 | **Same GPU, same family**; munch is the AC bin. Best-matched external reference we have |
| Claimed GPU UI | `README.md:18` "GPU works ... Adreno 650 through Mesa (OpenGL ES) ... System Check's GPU tab: 82 of 83 on the first run after boot ... 83 of 83 when run again"; `:19` Metal works in installed apps, "The desktop stays on OpenGL ES" | one correct frame per boot (`README.md:51`) | **They claim a working GPU-composited UI** (two System Check runs in one boot). No munch fps is stated; the 100+ fps numbers (`CHANGELOG.md:26,42`) are redwood/A642L runs, not munch |
| `CP_RB_CNTL` / NO_UPDATE | `m:2670` `CP_RB_CNTL_VALUE (12u \| 2u << 8 \| 1u << 27)`, put at `:3121` | `:2737`, put at `:3192` | **Identical**: bit 27 set, 32-byte blocks, 2^12 pairs |
| RPTR source | `m:2643` `CP_RB_RPTR 0x0806`; no `CP_RB_RPTR_ADDR` define; room at `:4994` reads the register | `:2700` defines `CP_RB_RPTR_ADDR 0x0804`; `cp_rptr()` `:3874-3890` reads a shadow only with `gpu_rptr_shadow=1` (default 0); enable `:3905-3911` | Ours has the FFT-style shadow, **off by default**; munch never uses it. Both read the register on the default path |
| Ring room / reservation | `m:4992` `wanted = 26 + 4 * count`; `:4994` room loop 20000 x 100 us; `:5000` "ring full" return | `:5383` `wanted = 22 + (updates ? 11 : 0) + 4*count`; `:5385` same loop; fence event's five words now counted (`:5378` comment) | **Ours is ahead**: 26 undercounts the wrapped tail by five words (our own note). Not the park |
| Address-space model | `m:4601-4611` "off by default on munch until tested: `gpu_spaces=1` turns client-private tables on"; `:4604` `uint32_t value = 0` | `:4296` same `-1`/0 default, **but our UI boot line passes `gpu_spaces=1`** (`README.md:160`) | **The decisive difference**: munch's claimed-working GPU runs one shared `core_space`; we run the per-client experiment |
| In-ring `CP_SMMU_TABLE_UPDATE` | only in `ring_switch()` for `gpu_ring_switch=1`, off by default (`m:4723-4748`; `docs/boot-args.md:144`); no per-submit update | `:5489` emitted when `gTableUpdate && gpu_spaces_on()`, plus a CPU-side TLBI before every kick (`:5525-5531`, `:5571`) | munch's submit has **no table update and no per-kick TLBI** (`m:5020-5033`) |
| SMMU context / TTBR0 | `m:2692-2693` one context, `.context = 0`, `SMMU_SCTLR_SERVE_AFTER_FAULT (1<<8)`; `space_load()` `:4660-4675` writes `SMMU_CB_TTBR0`, `TLBIASID 0`, `TLBSYNC` | `:2759-2760`, `space_switch()` `:4392` same ASID 0 | Same model; our extra is the in-ring switch |
| Space free / lifetime | `m:4754-4783`: waits `space->last_fence` 500 ms (`waited < 5000`, 100 us), then keeps the space "for good"; otherwise `bzero` + 512-entry spare list (`:4779`) | `:4544-4590` same shape (verify the `cp_used` quarantine is actually on) | Same design. Both recycle tables the CP may still name, guarded only by a fence wait |
| Completion fence | `m:5020-5033`: monotonic `gpu_fence`, `ring_register(CP_SCRATCH_REG2, fence)`, `CP_EVENT_WRITE 4` `EVENT_CACHE_FLUSH \| IRQ`, `CORE_SCRATCH_ADDRESS + GPU_FENCE_AT` | same packet (ours adds post-IB `CACHE_INVALIDATE`, `:5531`) | **Identical scheme**; the fence is not the difference |
| Fence wait | `gpu.cpp:425` `gpuWait()`: poll + `hakios_gpu_irq_wait` (`:475`), break on timeout or `gGPUReported` | `gpu.cpp` same wait, plus cleanup before the ring (`cleanForSubmit` `:2264`) | Equivalent |
| Hang detection | `m:5075-5100`: 2 s in which the fence word, `CP_RB_RPTR`, `CP_IB1_BASE` and `CP_IB1_REM_SIZE` have not moved; no fault needed | `:5690-5720` same four words, same 2 s | **Identical, and it is timeout-only**: no fault bit is required, which matches our `cp fault 0` |
| Soft reset / recovery | `m:5098-5185`: AHB fence clear `GMU_AHB_FENCE_STATUS_CLR` (`:5138`, 0x9314=7), CM3 reset, `RBBM_SW_RESET_CMD 0x0043` 1/0 (`:5150-5153`), GX off, RPMh asleep, then wake; 3/minute cap | `:5728-5800`, same sequence, plus `gpu_park_retry()` | Ours is a superset. **No hang fix exists in munch to port** |
| Warm boot / stale GX | `m:718` "THE 3D CORE HAS POWER ALREADY: not usable until the phone is restarted"; `stale_stop()` `:3341` probes clocks first (`:3344-3353`, opt-in `adreno_stale_clocks`, `:5537`) and clears the AHB fence before CM3 reset (`:3357-3359`) | `:640` same message; `stale_stop()` `:3419` has **no clock probe and no AHB fence clear** (the macros exist at `:976`, used only in recovery `:5751`) | **munch is ahead here**; this is the only per-boot difference found |
| Park documented? | no mention of `0xe51005`, `REM_SIZE`, "second submit" or a ring staying full anywhere in the tree; the closest is `hakios-metal/README.md:265` "a dispatch the GPU never finishes is found by the wait's timeout alone (no fault register was set in any hang measured)" | `PORT-NOTES.md` §21-26 has the measured park | **No, they do not document our park and state no fix.** Their GPU simply does not park on the shared-space path |
| Userland dylib | `userland/build.sh:161` `/redwood/lib/libhakios.dylib backboardd ...`, `:372`; EAGL: `:487` `libhakios.gl.dylib` (Mesa linked in), `GL=1` also builds `libhakios.appgl.dylib` + injector (`:492-496`) | `hakios-port-userland/build-eagl.sh:8` `out/libhakios.gl.dylib`; inject path per `PORT-NOTES.md` | Same scheme and same library name |
| Mesa | `tools/mk-mesa.sh:44` `VERSION=25.0.7`; patches `tools/mesa/{air-frontend,air-ir3,freedreno-darwin,ir3-round-default,ir3-shift-split,ir3-ssbo-subdword,osmesa-es-profile,osmesa-hakios-copy,turnip-darwin}.patch` | Mesa 25.0.7 (`build-mesa.sh:35`); no patch directory (Mesa patched in place per `PORT-NOTES.md`) | Same version; munch's patch set is explicit and worth diffing if we re-base |
| Wi-Fi | QCA6390 on PCIe 0, vendor/device `0x17cb:0x1101` (`devices/munch/drivers/wifi/hakios.munch_pcie.c:494`), MHI to mission mode + QRTR under `ath11k`, `wifi=1 fw-wifi/` (`drivers/wifi/conf`); BT on QUP0 SE6 | no Wi-Fi driver in this tree (`README.md:52`) | munch has it; not GPU-relevant |

## 2. What is inference, not evidence

- **Inferred:** because munch's `gpu_spaces` is 0, its working GPU exercises the shared space,
  no in-ring table update, no per-kick TLBI and no post-IB invalidate. Its source shows those
  code paths absent; it does not say so in prose.
- **Inferred:** the shared-space path is what removes our park. Our own `PORT-NOTES.md` §18
  recorded a shared-space stop, but that run predates the TLBI-on-map fix (§20) and the
  22/33-word reservation fix, so it is stale evidence, not a counter-example.
- **Their claim is not a log.** `README.md:18` (82/83 then 83/83) has no attached run log in the
  repository; munch's own `device.conf:18` still grades the GPU "partial" (dated 19 Nov), and
  Metal "still a bit choppy, one Reachability area drawn wrong". Treat the repeat claim as
  strong-but-unverified.
- **Not transferable:** munch's fps figures and `docs/reference/metal.md` are redwood
  (POCO X5 Pro, Adreno 642L, sc7280), a different SoC and driver profile.

## 3. Actions for us, ranked by evidence

1. **Boot the shared space for the UI and re-test two clients in one boot.** Drop
   `gpu_spaces=1 gpu_table_update=1` from the UI boot line (`README.md:160`, `:217`) and boot with
   `gpu_spaces=0 gpu_table_update=0`. Then `updates` is false (`adreno.c:5383`), `CP_SMMU_TABLE_UPDATE`
   at `:5489` never goes out and the per-kick TLBI at `:5571` is unnecessary. Evidence: munch
   `adreno.c:4601-4611` defaults this path off as "until tested" on munch, and its GPU then does
   the repeat run (`README.md:18`); our apollo note (`docs/reference-apollo-a650.md:116`) and
   `reference-smooth-ui.md:82` already recommend it. Check under `adreno_loud` that no
   `preamble: TABLE_UPDATE` appears, then run `gl_test` twice.
2. **Port munch's `stale_stop()` clock probe and AHB fence clear** into our `adreno.c:3419`:
   `GMU_AHB_FENCE_STATUS_CLR` (0x9314) = 7 and `GMU_AO_AHB_FENCE_CTRL` (0x9310) = 0 before the
   `GMU_CM3_SYSRESET` write, plus the opt-in `adreno_stale_clocks` probe of `GPUCC_CX_GMU_CBCR`
   and `GPUCC_DEBUG_AHB` (`m:3344-3359`). Evidence: this is the only warm-vs-cold branch either
   tree has, and our warm boots are the broken ones. If the clocks are dead, collapse CX without
   touching GMU/SMMU MMIO, as munch does (`m:3351-3352`).
3. **Remove the two local submit additions and A/B against munch's packet set:** the post-IB
   `CP_EVENT_WRITE CACHE_INVALIDATE` (`adreno.c:5531`) and the per-kick `hakios_gpu_tlb_invalidate()`
   (`:5571`). munch's submit (`m:5020-5033`) is exactly depth-invalidate, colour-invalidate, IBs,
   `CP_SCRATCH_REG2`, `CACHE_FLUSH_TS|IRQ` — no UCHE invalidate after the IBs. **Inferred:** an
   invalidate issued while HLSQ/SP/VPC/PC are busy (`0xe51005`) is a plausible wedge.
4. **A/B `gpu_push_ms=0`.** munch ships `CONFIG_GPU_PUSH_MS=0` (`devices/munch/configs/munch.config:66`),
   i.e. push a surface before every submission; ours defaults to 4 ms (`hakios.gpu.cpp:218`). If
   our `cleanForSubmit` misses a buffer (it walks live buffers, `gpu.cpp:2264`), a surface written
   twice inside 4 ms reaches the GPU stale. Cheap, reversible, no code change.
5. **Make the warm path reproducible and use it to prove action 2:** boot with `adreno_dirty=1`
   (`adreno.c:3948` comment) so every run leaves the GPU as a panic does, then compare a cold
   power-cycle boot with a warm one under `adreno_loud`. Watch for `THE 3D CORE HAS POWER ALREADY`
   (`:640`) and `stale GPU clocks unavailable` (`m:3351`). This isolates the per-boot variable the
   task describes without touching the submit path.

**Do not** port a "repeated-submit fix" from munch: there is none. Its driver has the same
timeout-only detector, the same 2 s window, the same full GMU/GX reset and the same
bzero-and-recycle space lifetime as ours; it simply runs the shared space.

## 4. Sources

- `Akhdaa/hakios-xiaomi-munch` `main` @ `9144f00`, read 2026-12-04: `README.md`,
  `devices/munch/{README.md,device.conf,configs/munch.config,drivers/wifi/conf,
  drivers/wifi/hakios.munch_pcie.c}`, `drivers/gpu/{hakios.adreno.c,hakios.gpu.cpp}`,
  `userland/build.sh`, `tools/mk-mesa.sh`, `tools/mesa/*.patch`, `docs/{boot-args.md,
  reference/metal.md}`, `hakios-metal/README.md`, `CHANGELOG.md`, commit `8d7ce45`.
- Ours: `README.md:51,160`, `hakios-port/kernel/bsd/dev/hakios.adreno.c`,
  `hakios-port/kernel/iokit/Kernel/hakios.gpu.cpp`, `hakios-port-gpu2/PORT-NOTES.md` §17-26,
  `docs/reference-{apollo-a650,repeated-submits,smooth-ui}.md`.
