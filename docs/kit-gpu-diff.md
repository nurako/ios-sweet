# GPU path differential: alioth-kit-1.9 (works) vs ios-sweet-integrate (stalls)

Read-only analysis, 2026-12-06. Reference is the kit checkout at
`/home/sharan/Documents/Workspace/alioth-kit-1.9/source`, build `gpu=1`,
`bootcpu=7 cpus=7 fb_threads=4`. Ours is this tree. Line numbers are current
working-tree lines.

Abbreviations:

- `R` = `devices/redmi-k40/overlays/xnu/files/bsd/dev/hakios.adreno.c`
- `RG` = `devices/redmi-k40/overlays/xnu/files/iokit/Kernel/hakios.gpu.cpp`
- `RF` = `devices/redmi-k40/overlays/xnu/files/iokit/Kernel/MiniIOMobileFramebuffer.cpp`
- `O` = `hakios-port/kernel/bsd/dev/hakios.adreno.c`
- `OG` = `hakios-port/kernel/iokit/Kernel/hakios.gpu.cpp`
- `OA` = `hakios-port/adapter/hakios_gpu_adapter.c`

The short verdict: **the reference's client path is per-client spaces switched
on the CPU with the core idle, and it has no in-ring table update, no post-IB
cache invalidate and no per-kick TLBI. Our boot line never exercises that path.**
`gpu_spaces=1` is refused unless `gpu_table_update=1`, and the line sets
`gpu_table_update=1`, so every submission carries an in-ring
`CP_SMMU_TABLE_UPDATE` and a pre-kick TLBI. That is the highest-confidence
difference for the stalled draw. Our in-place soft reset / retry machinery,
which the reference does not have, is the highest-confidence difference for the
second-run panic. Everything else is secondary.

## 1. Boot args and defaults

Reference `gpu=1` is parsed in `hakios_adreno_init()` (`R:5291`). When the
`adreno` key is absent it requires `gpu!=0` and `start_by_itself()` (`R:5305-5308`),
then sets:

| setting | reference `gpu=1` | ours `adreno=22 adreno_keep=1 ...` |
|---|---|---|
| last step | 21 (`R:5310`) | 22 (`adreno` is parsed at `O:6676`; no `start_by_itself`) |
| skip mask | steps 10-12 only on HK; 0 on UMI A650 (`R:5311-5312`) | whatever `adreno_skip` says; default 0 (`O:6691`) |
| pause / watch | 0 / 0 (`R:5313-5314`) | `adreno_pause`, `adreno_watch`; defaults 0 |
| keep | 1 (`R:5315`) | `adreno_keep=1` (`O:6722`) |
| `gpu_exact` | default 1 (`R:3805`; read `R:5376`) | default 1 (`O:3955`; read `O:6747`) |
| `gpu_irq` | 1 via the daily kernel defaults (`R:5378`) | 1 on the command line (`O:6750`) |
| `gpu_spaces` | **1 by default** (`R:4172-4180`) | code default **0**, and `=1` is refused unless `gTableUpdate`/window (`O:4326-4344`) |
| in-ring table update | no such knob; the equivalent `gpu_ring_switch` is off and marked "not run on the phone" (`R:3010-3030`) | `gpu_table_update=1` on the line; emits the packet every submit (`O:3881`, `O:5418`) |

Consequences:

- Their `gpu=1` stops **before** step 22. Our `adreno=22` runs `step_frame()`
  (`O:3343`; reference equivalent `R:3276`), which writes the 2D engine,
  programs `RB_CCU_CNTL = 0x10000004`, fills a 10 MB target and leaves those
  registers and extra ring content in place before HakiosGPU is published.
  *Can explain a stalled draw* (engine/UCHE state handed over differently);
  medium confidence. It cannot explain a park by itself.
- Their `gpu_spaces` default is 1; ours is 0 and the line's `gpu_spaces=1`
  is silently conditional on `gpu_table_update=1`. So the value of
  `gpu_spaces` is the same, **but the mechanism is not**: their 1 means CPU
  switch, ours 1 means in-ring table update.
- Their recovery is on through the daily `gpu_recover=1`; ours defaults
  `recover = 1` in code (`OG:989-1004`) and additionally runs the 5 s watchdog.
  Our line does not override this, but it is a behavioural difference from the
  reference's code path.

## 2. Ring and submission

Ring geometry and control are identical: `CORE_RING_SIZE 0x8000` (`R:2680`,
`O:2684`), `CP_RB_CNTL_VALUE (12 | 2<<8 | 1<<27)` (`R:2722`, `O:2737`),
`CP_RB_WPTR = ring_at` in `ring_send()` (`R:2797`, `O:2850`). The differences
are what is put in the ring and around the kick.

| # | Reference | Ours | Matters? |
|---|---|---|---|
| 2.1 | `block_new` ring = 0x8000, SQE = size-4 (`R:2853-2855`) | ring = 0x8000+4096, SQE = size-4+4096, one guard page (`O:2896-2902`) | Not the stall. Changes the client-space table footprint and hides a CP 1 KiB over-fetch; if anything it removes an SMMU-fault failure mode. |
| 2.2 | `wanted = 26 + 4*count` (`R:4740`) | `wanted = 22 + (updates?11:0) + 4*count` (`O:5418-5419`) | Accounting matches both emitters. Not a cause while `gpu_table_update=1`; if the packet is removed, restore 26. |
| 2.3 | `ring_send()` only flushes ring and writes WPTR (`R:2797-2807`) | adds GMU AHB-fence drop check and up to 3 WPTR rewrites (`O:2805-2836`) | Cannot explain pipeline busy. It can mask/lose a kick or make a dropped-kick look like a stall; low. |
| 2.4 | `CP_WAIT_FOR_IDLE` after IBs when `gpu_exact` (`R:4772-4773`) | same (`O:5583-5584`) | Same. Note our Mesa patch removes the *client's* WFI, but the kernel still appends one. |
| 2.5 | one `CP_INDIRECT_BUFFER(3)` per command buffer (`R:4766-4771`) | same by default; split only under `gpu_ib_chunks=1` (`OG:2240-2285`) | Same in the failing configuration. |
| 2.6 | flush policy: only surfaces whose seed moved / named for write / mapped, and **scan-out surfaces are skipped** (`RG:1462-1526`, skip at `RG:1477-1486`) | `cleanForSubmit()` cleans every live buffer of the client, including `surface->scanPhys != 0` (`OG:1384-1410`, called `OG:2276`) | Can corrupt an IOSurface (CPU lines written over GPU output) and costs time, but does not park the 3D pipeline. Low for the stall, medium for wrong pixels. |
| 2.7 | fence: `ring_time(1)`, `CP_SCRATCH_REG2=fence`, `CP_EVENT_WRITE CACHE_FLUSH_TS` (with IRQ bit), scratch+0x40, 0, fence (`R:4776-4782`) | identical order (`O:5600-5611`), plus a fence-line clean and TLBI before `ring_send()` (`O:5632-5633`) | Fence placement is the same. The extra TLBI is the concern, below. |
| 2.8 | **no `CP_SMMU_TABLE_UPDATE` in submit**. It exists only inside `ring_switch()` behind `gpu_ring_switch=1` (`R:4288-4310`), with `CP_WAIT_FOR_IDLE`, `53/4/<root_lo>/<root_hi|ctx<<16>/0/<core_space.context>`, `CP_MEM_WRITE` of the root, `EVENT/49`. Off by default. | emits `CP_SET_PROTECTED_MODE 0`, `CP_SMMU_TABLE_UPDATE 4` (`<root_lo>/<root_hi|asid<<16>/0/0`), `EVENT/49`, `CP_SET_PROTECTED_MODE 1` on **every** submission when `gTableUpdate` (`O:5539-5558`) | **Highest-confidence stalled-draw difference.** The CP microcode keeps a private copy of the tables; the CPU also writes TTBR0. Ours moves the CP's copy every submit, with CONTEXTBANK 0 (the reference's experimental packet puts `core_space.context` there). Later submissions can fetch through a table/ASID the CPU side no longer matches, leaving HLSQ/SP/VPC busy with no fault. |
| 2.9 | CPU switch: wait last fence up to 500 ms, then `space_commit`, TTBR0, `TLBIASID`, `TLBSYNC` (`R:4253-4271`, `R:4231-4247`). Unmap also TLBIs (`R:4367-4380`). No TLBI in submit. | same CPU switch exists (`O:4428-4456`), but it is unreachable for per-client spaces unless `gTableUpdate` (then the submit also emits 2.8). `space_load` invalidates the **incoming** ASID *before* TTBR0 (`O:4443-4449`), and `gpu_submit()` runs `hakios_gpu_tlb_invalidate(gpu_space_now)` before **every** `ring_send()` (`O:5633`). | **High-confidence stalled-draw difference.** No mature A650 tree does a TLBI before every kick; the reference and rui do none per submit. The per-kick TLBI can drop CP/UCHE translations between command fetch and draw. |
| 2.10 | per-client spaces **on by default**, CPU switch only (`R:4172-4180`, `R:4389-4404`) | per-client **default 0**, and `gpu_spaces=1` is refused unless the table-update path or ring window is on (`O:4326-4344`) | **Highest-confidence structural difference.** Our line's 1 therefore selects the unproven in-ring path, never the reference's proven CPU path. |
| 2.11 | all client spaces reuse `core_space.context = 0` (`R:4206`) | unique ASID/context 16..250 per client (`O:4369-4382`) | Medium. The SMMU `CB` is also indexed by this value in `space_on()`; the packet's word 1 carries it while word 4 stays 0. It is new and untested with the table update; A/B after 2.8/2.9. |

## 3. BO allocation and CPU mappings

Both sides use softpin, not relocations. GEM memory is
`IOBufferMemoryDescriptor::inTaskWithOptions(kernel_task, kIODirectionInOut |
kIOMemoryKernelUserShared | kIOMapWriteCombineCache, size, PAGE_SIZE)`
(`RG:1161-1164`; `OG:1769-1772`), and addresses are 64 KiB-aligned from
`0x20000000` for `0xe0000000` bytes (`R:3782-3783`, `O:3853-3854`). Both map
every 4 KiB page eagerly in `newBuffer()` (`RG:996-1040`, `OG:1552-1645`).
`block_new()` gives the ring/SQE/scratch zeroed `kmem_alloc` blocks with a
write-combined alias (`R:1434-1471`, `O:1438-1475`).

Real differences:

- **Physical-address filter.** Reference maps any nonzero `getPhysicalSegment()`
  (`RG:1013-1028`). Ours refuses any run that fails `hakios_gpu_phys_ok()`
  (`OG:1594-1618`), which only accepts kernel-managed DRAM in the linear map or
  the framebuffer for scan-out (`OA:329-349`). This is the guard added after
  IOVA-shaped "physical" addresses reached `phystokv_range()` and panicked.
  *Can explain* a refused BO / dropped work, not a pipeline park; low-medium.
- **Mapping budget.** Ours abandons a buffer that takes >250 ms to map
  (`OG:1604-1630`); reference has no budget. Could turn a slow map into a
  refused buffer; not a stall inside a successful submit.
- **Client mmap.** Ours verifies every page is backed in
  `clientMemoryForType()` (`OG:2523-2568`), and the userland tap probes each
  page under a SIGBUS handler (`hakios-port-userland/hakios-drm/hakios.drm.c`,
  `hakios_drm_map`). Reference maps directly (`RG:1090-1099`). This is the
  SIGBUS-on-first-touch fix; it cannot cause the GPU-side stall.
- **Cache clean at alloc.** Both zero the buffer, and only clean at allocation
  when `gpu_cached=1` (`RG:1195-1196`, `OG:1806-1808`). Ours adds a `gpu_wc=0`
  opt-out (`OG:224-225`, `OG:1770`). Not a stall difference in the default.
- **Per-client self-mapping.** Reference maps ring/SQE/scratch into each space
  when the space is made (`R:4185-4215`). Ours does it lazily on the first
  client submit (`O:5510-5522`) and then walks the tables. Equivalent after the
  first submit; it does mean the first submit pays the cost.

## 4. Interrupts, waits, timeouts and recovery

- **IRQ source and handler.** Both use GIC SPI 300, level (INTID 332), clear
  `RBBM_INT_0_STATUS` by writing `RBBM_INT_CLEAR_CMD`, then wake
  `gpu_irq_event` (`R:3449-3520`; `O:3537-3588`). The reference's
  `gic_v3_spi_attach` belongs to the kit's GIC driver; ours is implemented in
  `OA:538-600` via `ml_install_interrupt_handler(NULL,0,...)` and a
  software lookup table. A level IRQ that is re-enabled after GX power is
  removed, or a handler racing the soft reset, is a plausible source of the
  **second-run panic on int45**; it cannot explain the first stalled draw. Be
  suspicious of the adapter's single global dispatcher and masked/detached
  ordering (`OA:600-626`).
- **Wait loop.** Reference `gpuWait()` breaks on the deadline **or**
  `gGPUReported` (`RG:339-360`, `RG:426-433`) so one park fails fast for every
  later waiter. Ours removed the `gGPUReported` fast-fail, gives every wait its
  own deadline, and prints a stall dump (`OG:596-720`). This makes the second
  and later waits burn the full ~2 s; it does not create the park.
- **Recovery.** Reference has one recovery: after 2 s with the fence, RPTR and
  IB1 unchanged, `hakios_gpu_recover()` does the full GMU/GX power cycle, then
  advances the fence and blames the client (`R:4817-4932`). It has **no
  watchdog, no in-place reset, no retry**.
- **Ours adds all three:** a 5 s watchdog (`O:6010-6044`), an in-place soft
  reset (`O:5913-5999`, `CP_SQE_CNTL=0`, `RBBM_SW_RESET_CMD`, `core_hw_regs()`,
  `CP_ME_INIT`, `CP_SET_SECURE_MODE`, fence advance), and
  `gpu_park_retry()` which resets and re-emits the **same** IB list
  (`O:6234-6295`). The reference and FFT's A650 tree both avoid re-running the
  job that parked. *This is the best explanation for the second `gl_test`
  kernel panic*: the soft reset does not halt GBIF/VBIF, does not TLBI the
  context, and does not validate with a fenced no-op, while the IRQ is
  detached and reattached. High confidence for the panic, none for the initial
  stall.
- **Blame.** Reference always sets `gpu_failed_space = blamed` on recovery
  (`R:4915-4919`). Ours only blames when `CP_HW_FAULT` or
  `CP_INTERRUPT_STATUS` is nonzero (`O:5820-5840`), which is better for a
  no-fault park; not a cause.

## 5. `fb_threads`, panel and compositor surfaces

- Reference display: `MiniIOMobileFramebuffer.cpp` has `fb_threads` default 3
  (`RF:208-212`), scales a frame with that many threads (`RF:1351`, `RF:1511`),
  and the K40 line runs `fb_threads=4`. GPU-composited IOSurfaces reach the
  panel with no CPU copy: `surfaceBuffer()` wraps the surface's client memory,
  marks `scanPhys`, and `submit()` skips cache pushes for scan-out
  (`RG:1477-1486`).
- Ours: there is **no `MiniIOMobileFramebuffer.cpp` and no `fb_threads`** in the
  tree. Display is Apple IOMFB via `xnu/patches/0046-sweet-iosurface-iomfb.patch`
  and `MiniIOSurface`; `MiniIOMobileFramebufferShow()` in the adapter is only
  the `gl_test`/step-22 CPU copy (`OA:362`). The `scanPhys` skip exists in
  our `submit()` (`OG:2100-2112`), but our tunables changed the reference's
  policy: `gpu_push_write 1` (reference 0) and `gpu_push_gpuonly 0`
  (reference 1) (`OG:502-509` vs `RG:247-252`). So a compositor surface named
  for write, or marked GPU-only, is pushed every submit.
- Classification: presentation/cache-coherency issue only. It is after the
  fence and cannot explain HLSQ/SP/VPC busy before the fence. It matters once
  the draw stalls are gone, not before.

## 6. Firmware and ADT

- Reference: `userland/build.sh` copies `fw-gpu/*` into the small image's
  `root/fw/` (reference `userland/build.sh:393-398`); the kernel's
  `image_file()` reads them from the RAM-disk image via `hakios_image_file()`
  (`R:1706-1725`). Names are `a650_gmu.bin`, `a650_sqe.fw`, `a650_zap.mdt`,
  `a650_zap.b02` on UMI, `a660_*` on HK (`R:1731-1736`). On-disk sizes in the
  kit: GMU 41548, SQE 31632, zap.mdt 6860, zap.b02 1676 bytes.
- Ours: `tools/mkadt.py --gmu-fw/--sqe-fw/--zap-mdt/--zap-seg` embeds the same
  four files as `/sweet-gpu` properties (`tools/mkadt.py:355-361`), and
  `hakios_image_file()` in `OA:120-170` returns the ADT property directly. No
  RAM-disk dependency; the GPU profile probe and filenames are the same
  (`O:1732-1770`).
- If the same vendor files are passed, the bytes are identical, so this cannot
  explain the stall. A wrong/truncated blob would fail before `CP_ME_INIT`
  (no client submissions at all). The zap region still comes from
  `board_pil_gpu=0x8681a000` / `board_pil_gpu_size=0x2000` in both
  (`R:2915-2935`, `O:2953-2975`). Boot/panic only; no stalled-draw explanation.

## 7. What can explain what — ranked

| rank | difference | explains stalled draw? | explains park/panic? | confidence |
|---:|---|---|---|---|
| 1 | Per-client CPU switch is unreachable; `gpu_table_update=1` puts `CP_SMMU_TABLE_UPDATE` in every submit (2.8, 2.10) | **yes** — pipeline busy, no fault, fence never lands | yes (park) | **high** |
| 2 | Per-kick `hakios_gpu_tlb_invalidate()` before `ring_send()` (2.9) | **yes** — drops CP/UCHE translations between fetch and draw | yes (park) | high |
| 3 | In-place soft reset + re-emitting the same parked IB + IRQ detach/attach (4) | no (it responds to a stall) | **yes** — second-run kernel panic, inconsistent engine after reset | high for panic |
| 4 | `adreno=22` runs step 22 (2D blit, `RB_CCU_CNTL`) before handover (1) | possible — different engine/UCHE state | possible | medium |
| 5 | Unique per-client ASID 16..250 mixed with table update / word-4=0 (2.11) | possible — stale/incorrect translation set | possible | medium |
| 6 | Every live BO (including scan-out) cleaned before submit (2.6) | no | no; wrong pixels/perf | low |
| 7 | `phys_ok`/map-budget/mmap-page checks (3) | no | BO refusal, not a GPU park | low-medium |
| 8 | `fb_threads`/MiniIOMobileFramebuffer path absent (5) | no — after the fence | no | none for stall |
| 9 | Firmware delivered by ADT instead of RAM disk (6) | no | boot only | none |

## 8. Port these first (concrete changes to OUR files)

1. **Stop forcing the table-update path.** In `O:4326-4344`, delete the
   `gpu_spaces && !gTableUpdate && !ring_window_open` refusal. Let
   `gpu_spaces=1` select the CPU `space_switch()`/`space_load()` path exactly as
   the reference does. With `gpu_table_update=0`, a client submission must
   contain no `53/4` packet.
2. **Delete the per-submit table update.** Remove `O:5539-5558` (the
   `CP_SET_PROTECTED_MODE 0` / `CP_SMMU_TABLE_UPDATE 4` / `EVENT/49` /
   `CP_SET_PROTECTED_MODE 1` block) from `gpu_submit()`. Keep any version only
   in `ring_switch()` behind an explicit `gpu_ring_switch=1`, and make its word
   4 match the reference's `core_space.context` if it is ever tested.
3. **Delete the per-kick TLBI.** Remove `O:5633`
   (`hakios_gpu_tlb_invalidate(gpu_space_now)`); leave TLBI only in
   `space_load()` and `hakios_gpu_unmap_in()` (`O:4438-4458`, `O:4653-4670`).
4. **Delete the post-IB `CACHE_INVALIDATE`.** Remove `O:5591-5593`. The
   reference has no event between the IBs/WFI and `ring_time(1)`; the only
   invalidate is inside the opt-in table switch.
5. **Boot the reference ladder, not step 22.** Change the documented line from
   `adreno=22 ...` to `gpu=1` (or `adreno=21 adreno_keep=1`). If step 22 is
   wanted for its own test, run it with `adreno_skip` bit 22 set so it does not
   run before `HakiosGPUStart()`.
6. **Disable the new recovery for the A/B.** For the next boot set
   `gpu_recover=0`; that turns off the 5 s watchdog, in-place reset and retry
   (`OG:902-918`, `O:6010-6044`, `O:6234-6295`) without touching the reference
   full reset. If a reset must stay, halt GBIF/VBIF, TLBI cb0, and issue a
   fenced `CP_NOP` before declaring success; do not re-emit the parked IB.
7. **Restore the reference cache policy.** In `OG:502-509`, set
   `gpu_push_write=0` and `gpu_push_gpuonly=1`; in `cleanForSubmit()`
   (`OG:1384-1410`, call `OG:2276`) skip `b->surface != NULL &&
   b->surface->scanPhys != 0` so a scan-out surface is never cleaned on the CPU.
8. **Make ASIDs consistent with the chosen switch.** If CPU switching is used,
   set every client `space->context = core_space.context` (0) as in `R:4206`.
   If unique ASIDs stay, invalidate the incoming ASID before TTBR0 in
   `space_load()` (`O:4443-4449`) and do not also TLBI per kick. Test this only
   after items 1-4.
