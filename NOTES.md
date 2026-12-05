
## 2026-12-04 - SWEETBOX via ADT (boot-image payload), mailbox bypass

- `fastboot flash userdata` leaves the userdata-tail mailbox stale, so `0400` now also installs
  from the boot image: `tools/mkadt.py --box [DEST=]SRC` emits `/sweet-box` (`version`, `count`,
  `file<N>` = `u16 destlen | dest | u32 size | data`). `sweet_box_adt_init()` runs in `bsd_init`
  after `sweet_box_init()`, needs `sweetboxroot=1`, reuses `box_path_ok`/`box_root_allowed_path`
  and does not consult mailbox state. Prints `SWEET BOX: ADT: N file(s), root install on`,
  `SWEET BOX: ADT installed PATH (SIZE B)`, `SWEET BOX: ADT done, K/N installed`.
- Proved: `0400` (new `+461` hunk) applies on the reversed 46721824668 `xnu-buildtree` baseline
  after 0200, then 0300/0500/0501 apply; `xnu-cc.py` syntax check of `bsd/dev/sweet_box.c`
  against that tree: 0 failed. `check-patch-sources.sh` still 15 match / 3 skipped. Not booted.

## 2026-11-30 - GPU: reference plumbing diff (research only, no boot)

- Read `xiongnemo/hakios-alioth` @ `alioth` `35bd9fa` (read-only clone at `/tmp/opencode/ref-plumbing`)
  against our `hakios.adreno.c` / `hakios.gpu.cpp`; wrote `docs/reference-gpu-plumbing.md`
  (table with file:line + quotes, packet-order block, 6 ranked changes).
- Answers: (1) fence 0 **is** "done" at the primitive (`done(0)` true, `WAIT_FENCE 0` succeeds), but a
  real submission never gets 0 (counter skips 0; failed submit → `kIOReturnTimeout`) and the reference's
  CPU_PREP waits `hakios_gpu_last()`, not `b->fence` — ours waits `b->fence`, so an unsubmitted BO is
  "done" in 0 us. (2) On a cold/warm start the reference never trusts the block: step 4 calls
  `stale_stop()` (GMU CM3 reset, GX off, RPMh asleep, all SMMU contexts off, CX collapse) and refuses
  if CX is off but GX is on; we have that code verbatim, so the warm-boot question is which branch runs.
- Top-ranked change: `hakios.gpu.cpp:2691` `waitFence = b->fence` → `hakios_gpu_last()`. Next: drop the
  post-IB `CACHE_INVALIDATE` (`hakios.adreno.c:5506-5507`), restore `|| gGPUReported` in `gpuWait`.

## 2026-11-28 (night) - GPU: the first submission of a boot draws; later submissions stall

- Measured truth: per-client SMMU space plus a correctly encoded `CP_SMMU_TABLE_UPDATE`
  (`gpu_spaces=1 gpu_table_update=1`; `5f/1/0`, `53/4/<ttbr_lo>/<ttbr_hi|asid<<16>/0/0`,
  `EVENT/1/49`, `5f/1/1`) makes the **first** client submission of a boot complete: `gl_test`
  draws 1080x2400 in 124 ms, reads back in 73 ms, 673920/2592000 pixels (26%, matches the
  geometry), and `kHakiosShow` shows it for 6 s. Two boots, same kernel build.
- Every later submission in that boot stalls: the second `gl_test` takes ~2.1 s draw and ~2.1 s
  readback (both at the wait cap), the fence word never lands and the readback is zeros. One
  correct frame per boot, not sustained rendering.
- Failure modes: shared space -> `CP int 0x1` at 256 dwords; per-client space without the table
  update -> `CP int 0` then a `HLSQ/SP` wedge at ~448 dwords (`RBBM_STATUS 0xe51005`), white
  corner and ~15-19k pixels.
- Boot args for the working runs: `adreno=22 adreno_keep=1 adreno_loud=1 gpu_irq=1
  gpu_recover=1 gpu_spaces=1 gpu_table_update=1`. `804901a` reverted baked defaults for the last
  two because that build drew a partial frame; the arrangement stays boot arguments, not defaults,
  until the second-submission bug is fixed.
- `boot_b` now holds OrangeFox recovery (192 MiB; the boot partition is 192 MiB and there is no
  separate recovery partition), so power-on lands in recovery with adb and iOS boots with
  `fastboot boot`; `boot_b` persistence conflicts with recovery but was verified earlier. Chain:
  `power-on -> OrangeFox adb -> adb reboot fastboot -> fastbootd -> fastboot reboot bootloader`.
- CDC-ACM still enumerates as `Xiaomi` / `Mi 11X` on `fastboot boot` boots.


## 2026-11-26 - GPU and USB both working (branch hakios-all)

The hakios-alioth Adreno 650 driver, ported into our XNU (patch 0200, boot arg
`adreno=N`), draws a correct 1080x2400 frame on the panel and takes the GPU
interrupt; `HakiosGPU` is published with SweetSurface-backed surfaces. The same
kernel carries their DWC3 stack (patch 0300, `usbhakios=1 usb=2`): it enumerates
as 1209:316d with a CDC-ACM console on /dev/ttyACM0, so boots are logged to a
file instead of photographed (tools/sweet-usb-console.sh; `usbreplay=1` replays
the persistent ring on open).

USB's last blocker was not TrustZone but the apps-SMMU match: the shim now writes
SMR0 = VALID, id 0, mask 0 before XNU starts (`shim/loader.c`), after which the
controller's DMA works. This also removes the "secure SMMU" assumption recorded
earlier for USB.

Combined cmdline: `sweetgpu=0 sweetusb=0 usbhakios=1 usb=2 adreno=22
adreno_keep=1 gpu_irq=1 board_pil_gpu=0x8681a000 board_pil_gpu_size=0x2000`.

Branches: hakios-all (GPU+USB), hakios-gpu, hakios-usb, hakios-battery (0500),
hakios-small (0501 haptics/torch), hakios-net (0300-net), hakios-autorun (0400
SWEETBOX), hakios-infra (CI cache, userland workflow, usbreplay), hakios-userland
(GPU userland DRM/Mesa), docs/guacamole-research.
## 2026-11-28 (late) - GPU: per-client spaces fixed the opcode error; the draw still wedges

- Shared space: `CP int 0x1` (opcode error), IB stops at 256 dwords.
- Per-client spaces (`gpu_spaces=1`): `CP int 0`, the CP consumes ~448 dwords, then
  `RBBM_STATUS 0xe51005` (CP/HLSQ/SP/VPC/PC busy), no fault bit, fence word 0. The
  readback is no longer all zeros (white corner, ~15k pixels vs 26% expected): the
  draw reaches the front end and never drains. This is the `hakios-metal` signature.
- A `CP_SMMU_TABLE_UPDATE` attempt made it worse (opcode error returned): our word 3
  used `core_space.context` where Linux writes `CONTEXTBANK(0)`; the sequence is now
  behind `gpu_table_update=1`, default off. Recorded in `hakios-port-ref/DIFF-SUBMIT.md`.
- A byte-verified `CACHE_INVALIDATE` before the IBs is emitted (`preamble:
  CACHE_INVALIDATE at ring 131..132`) and did not clear the wedge on its own.
- `reboot fastboot` from usbsh writes the IMEM reason (`hakios: restart reason
  0x77665500 written (mode 1)`) but Xiaomi's ABL boots recovery anyway; the reliable
  chain stays `adb reboot fastboot` -> fastbootd -> `fastboot reboot bootloader`
  (`tools/sweet-fastboot.sh`).


## 2026-11-28 - GPU submit: the CP stops 256 dwords into every IB

Every client submission now reaches the CP, parses the ring and starts the
command buffer, then stops after exactly 256 dwords with `CP int 0x1`
(opcode error) and `CP_SQE_STAT_DATA` reading 0; `CP_IB1_REM_SIZE` freezes at
1736-256. Reproduced with our own packet order and with the reference
(hakios-alioth) submit ported verbatim, in the shared SMMU space, so it is not
packet order or spaces. 256 dwords is 1 KiB, the size of one CP IB prefetch
chunk, which points at how the IB memory is presented (cache attributes /
second chunk fetch) rather than at the dwords themselves. Next idea: allocate
the GEM buffers the way the reference does and/or with cache-inhibited
attributes, and watch `CP_IB1_REM_SIZE` after the first chunk.


## 2026-11-28 (reboot): usbsh reboot / fastboot / recovery

`usbsh` now has `reboot`, `reboot fastboot`, `reboot recovery` and `halt`.
The three reboot modes call `ioctl(/dev/hakios-usb, HAKIOS_USB_RESTART, &mode)`
(0300, `_IOW('u', 6, int)`); the driver maps IMEM with `ml_io_map` (4 KiB,
uncached), writes `restart_reason@65c` (0x146bf65c alioth / 0x146aa65c sweet,
`board_imem=`), `dsb sy`, prints `hakios: restart reason 0x... written (mode
N); restarting`, then `reboot_kernel(RB_AUTOBOOT, NULL)` -- the `reboot(2)`
path to `PEHaltRestart(kPERestartCPU)`. **0120** implements
`SweetPlatformExpert::haltRestart()` with PSCI SYSTEM_RESET/SYSTEM_OFF;
without it `PE_halt_restart` is NULL and the kernel spins at `MACH Reboot`.
CI 46127059873 failed because the hook was first put in 0016, which changed
0059's context; 0016 is restored byte-for-byte from `hakios-integrate`
(`4822377`) and 0120 is the only addition. Chain verified on the 46123576757
buildtree with 0200..0501 reversed: 0001..0119 -> 0120 -> 0200 -> 0300 ->
0400 -> 0500 -> 0501 all apply.
Reason values follow LK/Xiaomi aboot: fastboot 0x77665500, recovery
0x77665502, normal/ADB 0x77665501 (the shim's `RESTART_BOOTLOADER` is the
fastboot value). 0300 regenerated from a pre-0300 46123576757 buildtree,
in-place blocks carried; 0300 applies, 0400/0501 apply after,
`check-patch-sources.sh` 6/6. `SweetPlatformExpert.cpp` and `hakios.usb.c`
compile with `xnu-cc.py` (0/1 each); `usbsh.c` compiles with the real
iPhoneOS16.5 SDK. **Not booted/tested on the phone**: a reason ABL ignores
just boots normally; do not claim `fastboot devices` until seen. SWEETBOX
install path documented in `docs/usb-shell.md` and `docs/sweetbox.md`.

## 2026-11-27 (ref): the submit path aligned with xiongnemo/hakios-alioth

The reference's current `drivers/gpu` keeps **one address space for every
client**; it has no `space_switch()`/`gpu_space_new()`/`hakios_gpu_submit_in()`.
Our `gpu_spaces` experiment (on by default after the import) switched TTBR0 to a
new client's tables and the first submission there stopped the CP
(`CP_INTERRUPT_STATUS` bit 0, opcode error; the loud line showed `RPTR` reaching
`WPTR`, so it was not the doorbell). `gpu_spaces` now defaults to 0; the old
per-client path is `gpu_spaces=1`. Also removed the three gpu2 guesses the
reference does not have: `dsb` after `CP_RB_WPTR`, the WPTR re-kick loop, and
the `RPTR == ring_sent` drain before a space switch. The one-space mapping,
`CP_INDIRECT_BUFFER` shape, `0x1200040` fence page and poll are unchanged
because they already matched. `hakios_gpu_report()` now decodes the opcode
error and reads `CP_SQE_STAT`. Comparison with quotes and line references:
`hakios-port-ref/PORT-NOTES.md`. Compile 0/2; `check-patch-sources.sh` 9 match;
0200 regenerated and re-applied in order. **Not booted from this branch.**

## 2026-11-27 - a userland OpenGL program draws on the panel

`gl_test` (Mesa 25.0.7, freedreno FD650, OpenGL ES 3.2) runs on the iOS root and
puts a triangle on the panel through `0x7f SHOW`, with iOS still responsive. The
fence word reached 2 (early submissions complete); later submissions (fence 4)
time out at ~1008 ms with the word stuck at 2, so the submit path works once or
twice and then stops landing - next bug.

What made it work: in `submit()`, every named BO (command buffers included) is
pushed to memory before the ring is kicked. Before that the CP fetched a stale
command buffer, so no fence ever landed. Client waits now return ETIMEDOUT
rather than Busy, so a stalled wait cannot trap a thread.

Reproduction: `adreno=22 adreno_keep=1 gpu_irq=1 adreno_loud=1`, run
`/usr/local/bin/gl_test` (the launchd job needs /var/tmp/run-gl-test; the manual
run through `tools/sweet-usbsh.sh` is the reliable path).
## 2026-11-28 (late 2) - GPU: the hakios-metal reference runs one shared SMMU space
## 2026-12-04 (gpu2) - GPU: the park recovery is ios-apollo's in-place soft reset, and an always-on watchdog

ios-apollo (EmirCakir7, xnu `0163`/`0174`) met this exact park on this same GPU: boot 110, eight hangs, each
`cp fault 0, int 0`, IB1 `rem 0` or frozen, each recovered in **2 ms** by an in-place soft reset, no power cycle.

Ported as `gpu_soft_reset_inplace(why)` in `hakios-port/kernel/bsd/dev/hakios.adreno.c`, in apollo's order:
`CP_SQE_CNTL = 0`; `RBBM_SW_RESET_CMD` (0x0043) `= 1`, 100 us, `= 0`, 100 us; clear the SMMU context's `SMMU_CB_FSR`
(write the bits read back, as they do; our one context serves every client -- clients are ASIDs in it); the whole
core register block again (`core_hw_regs()`, extracted from `step_core_start()` so both use one copy); CP bases to
ring/SQE, `CP_RB_CNTL`, `CP_SQE_CNTL = 1`, 2 ms; `CP_ME_INIT` {0x2f, 3, 0x20000000, 0,0,0,0,0} and
`CP_SET_SECURE_MODE 0` at ring word 0; `CP_RB_WPTR = 11`; poll `CP_RB_RPTR == 11` and `RBBM_STATUS` idle for 2 s;
on success `ring_at = ring_sent = 11` and the fence word := the last submission (**everything before counts as
done**, so blocked waiters retire), one line:
`adreno: gpu: in-place soft reset after submission N (why): back in K ms, reset R (SMMU FSR was 0x..., no power
cycle); submissions up to N count as done`.

Called **first** from `gpu_park_retry()` (a client submission that parked with no fault) and from
`hakios_gpu_recover()` (the watch); the full GMU/GX power cycle is only the fallback. Three soft resets within a
minute and the GPU is declared dead (`hakios_gpu_ready()` false, clients get errors).

The watchdog (apollo `0174`) is `hakios_gpu_watchdog()`: every 250 ms from HakiosGPU's watch thread, a submission
whose fence has not moved for 5 s, `CP_HW_FAULT == 0` and `CP_INTERRUPT_STATUS == 0`, is reset in place. The watch
thread is now armed by default; `gpu_recover=0` turns the watchdog and every recovery off for an A/B boot.

Boot to prove it: `adreno=22 adreno_keep=1 adreno_loud=1`, then `gl_test` twice; look for
`adreno: gpu: in-place soft reset after submission N (...): back in K ms` and
`adreno: gpu: ... the retry drew (fence M, ... re-emitted, ...)`, or
`adreno: gpu: watchdog: submission N not done after 5 s (word W, CP fault 0, int 0)`.

## 2026-11-29 (gpu2) - GPU: the chunk path's ring write is right; the tail check and the retry were not

The phone's log (`submission 1: 8 chunk(s)`, `submission 2: 1 chunk(s)`, `ring_at 223`, `IB1 ... dwords 256 rem 63`)
and a replay of the emitter's exact call sequence give: submission 1 = 64 words (11 table + 4 time + 2 + 2 + 8x4 IB +
2 invalidate + 4 time + 2 scratch + 5 fence), submission 2 = 36 words, ending at 123 + 64 + 36 = **223**, with the
completion packet in words 218..222 -- **the last five**. So there is no arithmetic or ordering bug in the chunk
path: `wanted` (22 + 11 + 4*count, minus nothing for gpu_exact=0 because the reservation keeps the WFI word) is
never short, each chunk packet is 4 words (header + address-lo/hi + size), and nothing is emitted after the fence
event. `rem 63` inside a 256-dword chunk also says the CP *fetched* the chunk and parked in the pipeline.

What was wrong was the diagnostic and the retry:

- `ring_tail_say()` compared the fence packet against the last 8 words ending at **`ring_at`** -- "where the ring
  ends now", which is a later submission's (or a retry's) end. In this log the readback is queued behind the parked
  draw, so the draw's stall checks the readback's tail. It now uses the range recorded for **that submission**, set
  after `ring_send()` (the first cut recorded `ring_to` before the emission -- a real bookkeeping bug), and says
  when `ring_at` has moved past it.
- **The emitter self-checks at submit time** (loud): `submission N: the fence packet is the last thing in the ring`
  or `THE FENCE PACKET IS NOT THE RING'S TAIL (found X, last is 3)` with the 8 words -- at the one moment `ring_at`
  is certainly that submission's end, so an emitter fault and a moved-`ring_at` can never be confused again.
- **The retry re-emits the IB list recorded for the fence that parked** (`cp_submission_of(fence)`), which with
  `gpu_ib_chunks=1` is that submission's chunk list -- before, it resubmitted whatever was queued last (the phone's
  retry re-ran the readback's single chunk, not the draw's 8). If the list was truncated by the 16-IB record, it
  refuses with a line rather than re-running a partial submission.

Boot as before: `... gpu_ib_chunks=1 gpu_exact=0`, then `gl_test`. Look for `submission 1: the fence packet is the
last thing in the ring (words 123..187)`, and on a stall `submission 1's ring range is ... 123..187` (not "a later
submission's end"), then `the retry drew (fence N, 8 IB(s) of submission 1 re-emitted, ...)`.

## 2026-11-29 (gpu2) - GPU: the chunk experiment (`gpu_ib_chunks=1`) and the ring-tail decode

The clean-every-BO build still parks, sometimes after exactly 256 dwords (1 KiB, one CP IB prefetch) and sometimes
after the whole IB (`rem 0`) with the fence word untouched. Two experiments, both one boot arg or one line:

1. **`gpu_ib_chunks=1`** (`chunkIb()` in `submit()`, before the driver): each client IB is handed over as N
   `CP_INDIRECT_BUFFER` packets of at most 256 dwords, **cut on PM4 packet boundaries** (so each chunk is a valid
   command buffer; a single packet longer than 1 KiB is its own chunk). Bound 64 chunks; if it does not fit, the
   whole IB is used and the line says so. Loud, once: `adreno: loud: submission N: M chunk(s) of <=256 dwords
   (K command buffer(s), largest L dwords)`. If the 256-dword stop is the CP failing to fetch beyond one chunk, the
   chunked form all completes; if the first chunk parks too, chunking is not the cause. The retry resubmits the same
   (already chunked) list.
2. **Ring-tail decode at a stall** (`ring_tail_say()`, always printed with the other stall lines): the last 8 ring
   dwords and whether the completion packet (`46/4/<event>/<scratch+0x40>/0/<fence>`) is the last thing in the ring,
   with the verdict `the ring write is right: the CP is not executing the tail` or `THE RING WRITE IS THE BUG`;
   then the CP's queues: `CP_IB1_DWORDS`, `CP_IB1_REM_SIZE`, `CP_IB2_BASE/DWORDS/REM_SIZE`, `CP_ROQ_AVAIL_RB/IB1/
   IB2/MRB` (REM bits 16-31) and `CP_ROQ_IB1_STATUS` (RPTR/WPTR). `CP_MEQ_AVAIL`/`CP_CSQ_AVAIL`/`CP_STAT` are the
   a3xx/a5xx register map (0x1d7/0x1d9); on an A6xx the same state is the ROQ/CSQ status registers printed, and the
   line says so rather than reading an undecoded CP address.

Boot: `adreno=22 adreno_keep=1 adreno_loud=1 gpu_irq=1 gpu_recover=1 gpu_spaces=1 gpu_table_update=1
gpu_rptr_shadow=1 gpu_wc=0 gpu_ib_chunks=1`, then `gl_test`. Look for the chunk line, then either `fence 1 DONE`
(all chunks ran: the large IB's later fetches were the problem) or the STALL's `ring tail` + `the fence event ...
the LAST packet in the ring` (the CP is not executing the tail) / `NOT at its end` (the ring write is the bug).

## 2026-11-29 (gpu2) - GPU: every client BO cleaned and checked before the ring; an invalidate after the IBs

The reset-and-retry build measured on the phone: `the retry parked too (fence 2, word 0, IB1 0x20468000 rem 1288)`,
`CP fault 0`, `CP int 0`, `status 0xe51005`, and every page the CP fetches translated. A reset does not clear it, so
it is state the submission brings, not the CP's tables.

1. **Pre-submit pass over every live buffer of the client**, in `HakiosGPUUserClient::cleanForSubmit()` (called from
   `submit()` before `hakios_gpu_submit_in`, i.e. before the ring): `hakios_gpu_to_memory(b->kernel, b->size)` (dc
   civac + barrier) for each buffer, not only the ones this submission names (a shader/state/descriptor BO mapped
   earlier is never in `MSM_SUBMIT_CMD_BUF`), and `hakios_gpu_space_covers()` over each buffer's pages. Loud:
   `adreno: loud: submission N: cleaned K buffers (M MiB) and invalidated them before the ring; U with an unmapped
   page, S IB(s) past a buffer's end`. A buffer with a page missing prints the buffer and the page.
2. **`CP_EVENT_WRITE CACHE_INVALIDATE` after the IBs** and before the completion fence packet (ring reservation goes
   from 20 to 22 words without the table update, 31 to 33 with it); the pre-IB one inside the table-update block stays.
3. **Read of each IB's first 4 KiB for `CP_INDIRECT_BUFFER`**: a target that is not inside any of this client's
   buffers, or that runs past its end (`IB touches 0x… beyond buffer end 0x…`), is printed; the scan is bounded to the
   dwords actually inside the host buffer, so a short IB can never be read past its memory.
4. **`gpu_wc=0`**: client GEM buffers are allocated without `kIOMapWriteCombineCache` (the reference's
   `native_adreno_wc_enabled=0`); default 1 keeps today's write-combined allocation. The mode is printed once:
   `client buffers are write-combined (gpu_wc=1, gpu_cached=0)` or `cacheable`.

Boot: `adreno=22 adreno_keep=1 adreno_loud=1 gpu_irq=1 gpu_recover=1 gpu_spaces=1 gpu_table_update=1
gpu_rptr_shadow=1 gpu_wc=0`, then `gl_test`. Look for `client buffers are cacheable (gpu_wc=0, ...)`, the
`submission N: cleaned K buffers (M MiB) ...` line with `0 with an unmapped page, 0 IB(s) past a buffer's end` (the
answer to "is a BO short or stale"), then the STALL and retry verdict. If it still parks with everything mapped and
cleaned, the IB bytes and the engine state (not the BOs) are what is left.

## 2026-11-29 (gpu2) - GPU: one reset-and-retry of a parked client IB, and the first byte-level IB diff

Measured: the client submission parses and the CP starts it (`RPTR 144, WPTR 158`, then `IB1 0x20488000 dwords 1736
rem 904`, `status 0xe51005`, `CP fault 0`, `CP int 0`); the pipeline parks with no fault. The probe's own 2D draws
work every boot, so the difference is not the ring or the CP's tables.

1. **Reset and retry, once per submission.** `hakios_gpu_recover()`'s reset was split into `gpu_core_restart(release,
   ...)`: the same KGSL-order GMU/core/GX reset and wake, but a retry passes `release=false`, so the fence word is not
   moved (a recovery moves it, which would make the client's wait "succeed" with zeros) and the space is not blamed.
   `gpu_park_retry()`, called from `hakios_gpu_stall()`, retries only when: the core is running, the word has not
   advanced, `CP_HW_FAULT == 0 && CP_INTERRUPT_STATUS == 0`, the IB record is this submission's (`cp_ib_fence`), and
   this fence has not been retried before. It resubmits the same command buffers with a new fence and waits up to 1 s:
   `adreno: gpu: the first submission parked with no fault; reset and retry`, then `... the retry drew (fence N, ...)`
   or `... the retry parked too (fence N, word ..., IB1 ... rem ...)`. A submission that faulted prints `... stalled
   with a fault (CP fault ..., CP int ...): not retried`.
2. **IB byte comparison.** `iokit/Kernel/hakios.gpu.cpp` keeps the first 4 KiB of the last four client IBs with the
   fence each was submitted as (`gIbHistory`). On a stall (`hakios_gpu_ib_compare()`, loud) it prints the parked IB's
   first 32 dwords, then the first differing byte against the newest IB whose fence completed:
   `first difference at +0x40 (dword 16): parked 00 00 00 00 | completed 41 00 00 00; that dword is CP_... (packet at
   dword 15, 4 words)`. Identical bytes print `the IB is IDENTICAL to the one that completed (submission N, B bytes
   compared): the command content is not the difference -- engine state is`. With no completed client IB it says so.

Boot: `adreno=22 adreno_keep=1 adreno_loud=1 gpu_irq=1 gpu_recover=1 gpu_spaces=1 gpu_table_update=1
gpu_rptr_shadow=1` (drop `gpu_rptr_shadow` if step 20 regressed on that boot), then `gl_test`. Look for the STALL
line, `CP fetch pages: ... every page ... translated`, the IB `first 32 dwords` and the diff/identical line, then
`the first submission parked with no fault; reset and retry` and `the retry drew` (a frame may then land on the
client's next wait) or `the retry parked too` (engine state, not the IB: the next thing to compare is the register
state at the park).

## 2026-11-29 (gpu2) - GPU: the CP's translation state, the writeback address, and the fence page

The probe's step-20 fault with `CP_RB_CNTL.NO_UPDATE` (bit 27) cleared -- `THE SMMU REFUSED the 3D core: status
0x80000402, address 0, syndrome 0x20032` -- is a **write to IOVA 0**, not the CP's fetch: with the bit clear the
microcode copies its read pointer to `CP_RB_RPTR_ADDR` (0x0804/0x0805), which this driver never programmed, so it
was 0:0. That is also why NO_UPDATE hid it (no writeback, no fault) and why the same shape shows up later: the
repeated-submission fix everyone uses (FFT-infra/Adreno650: "Submit failures 2480 -> 0") is *both* halves -- bit 27
off **and** the writeback address mapped, read back from memory instead of the register.

What this round adds (`hakios-port/kernel/bsd/dev/hakios.adreno.c`):

- `cp_rptr()`: every bookkeeping read of the CP's read position (room, drain, kick, hung, logs) now goes through one
  function that reads the register, or the memory shadow when `gpu_rptr_shadow=1`.
- `cp_rptr_shadow_enable(seed)`, called from `step_core_start()` at every CP start (boot **and** wake, since GX power
  loses both registers): writes `CP_RB_RPTR_ADDR = CORE_SCRATCH_ADDRESS + 0x50`, clears bit 27, seeds the shadow with
  the ring's end the core is known to have reached. Off by default (`gpu_rptr_shadow=0`), because it changes the boot
  probe's step 20 as well -- that is the experiment.
- `cp_translation_dump()`: on the first client submission (and in `hakios_gpu_stall()`, which prints once per stalled
  fence **without** loud), the SMMU context (`SCTLR/TCR/TTBR0/FSR/FAR/FSYNR0/TCR2`), the global `gsCR0/SMR0/S2CR0`, the
  CP's `CP_RB_BASE/CNTL/RPTR/RPTR_ADDR`, the SQE base and IB1, and a hand walk (L1 1 GiB -> L2 2 MiB -> L3 4 KiB; no
  L0 at 39 bits) of every 4 KiB page the CP can fetch for the ring, the microcode, the scratch page and each IB, plus
  the page past each buffer's end. One always-printed verdict line ends in `every page the CP can fetch is translated`
  or `FIRST NOT PRESENT <addr>`. If NO_UPDATE is clear with a 0 writeback address it says so.
- The ring and the microcode each get one extra zeroed page after their last (`CORE_RING_SIZE + 4096`,
  `size - 4 + 4096`), mapped in every space, so a chunk fetch that starts in the last page cannot fault; `RING_WORDS`
  is unchanged.
- Fence coherence (ios-guacamole ios16): the fence page is cleaned before every kick (`gpu_submit()` and the ring
  hand-back); reads already invalidate it in `hakios_gpu_done()`.
- `gpu_submit()` refuses to leave NO_UPDATE clear with an unprogrammed writeback address (puts the bit back, one line).

Boot command for the experiment:

```
adreno=22 adreno_keep=1 adreno_loud=1 gpu_irq=1 gpu_recover=1 gpu_spaces=1 gpu_table_update=1 gpu_rptr_shadow=1
```

Look for: `adreno: gpu: the CP copies its read position to 0x1200050 (starts at 0; ...)`, then
`adreno: 20: the 3D core has done it (ring read up to N)` from the shadow; at the first client submission
`adreno: the first client submission: CP fetch pages: TTBR0 ... ring ...: N/N pages ...; every page the CP can fetch
is translated`; a second `gl_test` should complete with `fence 2 DONE`. If instead `FIRST NOT PRESENT 0x...` appears,
that address is the page to map next. If step 20 fails with the same address-0 fault, the writeback was not
programmed/translated and the boot arg must go back to 0.

## 2026-11-29 (gpu2) - GPU: where the picture lands on the panel (and the console on top of it)

The panel copy (`MiniIOMobileFramebufferShow()`, `hakios-port/adapter/hakios_gpu_adapter.c`) was a plain
row-for-row copy: source row y -> panel row y, top to top, **no Y flip**, source pitch = the caller's
`rowBytes`, destination pitch = `vinfo.v_rowbytes` (4320), no source or destination offset, height clipped to
2400. The `row 4352 -> 4320` line in the boot log is step 22's own 2D surface (`TARGET_ROW = 4352`), not
`gl_test`; `gl_test` copies a packed, already flipped 4320-pitch `shown` buffer, so its panel picture is the
readback's rows reversed by the test itself. A white pixel in the readback at GL row 2 (the test's "corner")
therefore appears at panel row 2397 -- **the artefacts at the bottom are the GPU's actual output, displayed
faithfully**, not a misplaced copy.

New: `panel_stats=1` (on by default with `adreno_loud=1`) scans the source and the panel framebuffer at
`vinfo.v_baseaddr` (phys 0x9c000000, 1080x2400, 4320) after every copy (first, then every 5 s) and prints,
for each, the first/last non-black row, the count per 100-row band, the four corner pixels, and how many
copied rows the console has since repainted (it draws into the same framebuffer; the `0x7f -> 0` line used
to print after the copy, i.e. text on the picture). `0x7f` SHOW now carries `pad` as flags: bit 0 = the
source is bottom-up (a GL surface as it lies), and the rows a shorter picture does not cover are cleared so
the console's old text cannot remain at the bottom. The copy logs every distinct geometry, so step 22's
4352 and a test's 4320 are both visible. `gl_test` prints the same histogram for its `shown` buffer.

Expected on the next boot (first `gl_test`): `panel stats: source 1080x2400 row 4320: rows ...` and
`panel after` the same rows and bands as the source, `0 of the 2400 copied rows differ` (if the log was
quiet); a correct picture has bands non-zero where the triangle is (not all in band 0 or band 23).

## 2026-11-29 (gpu2) - GPU: hand the CP back to the shared tables before a client's are recycled

Measured state: with `gpu_spaces=1 gpu_table_update=1` the **first** client
submission of a boot draws (gl_test 1080x2400, 124 ms, 26% pixels, on the
panel); the second and third `gl_test` in the same boot wait out the 2 s cap and
the fence word never lands. Every later submission differs from the working ones
in one way: the previous client's space was **freed**, its tables zeroed and put
on the spare list, and the next client's space was made from those pages.

The command processor translates its indirect buffers through the table
`CP_SMMU_TABLE_UPDATE` last gave it, and a processor write to the SMMU
context's TTBR0 (`space_load()`) does not move that copy. So after the first
client exits, the CP still named a pagetable that `space_free()` had zeroed and
recycled -- possibly as a different level of the next space. Fix: before those
tables are cleared, `ring_core_space_return()` puts the same table-update packet
for `core_space` in the ring (the ring is mapped in the old tables, and they are
still whole while the CP reads it), followed by a fence packet, and waits for
the core to take it (500 ms). If it does not, the tables are kept instead of
zeroed under the CP. The handoff takes 17 ring words and one fence number.

Instrumentation for submission 2 (all under `adreno_loud=1`):
- every submit: `submission N begins` with `ring_at/ring_sent`, free/wanted
  words, `RPTR/WPTR`, the fence word, space/context/root and the SMMU TTBR0;
- the **full preamble dwords** (`submission N preamble: ring A..B:` every word),
  the table-update dwords and the fence packet `46/4/ev/addr/0/fence`;
- the 1 ms line now has WPTR and TTBR0; the 20x1 ms probe has IB1/rem/ROQ;
- after every wait (done or not) `hakios_gpu_state()` prints the word, RPTR/WPTR,
  ring_at/sent, IB1/dwords/rem/ROQ, RBBM/CP int/fault/protect, space and TTBR0;
- a >=1 s timeout prints the full `hakios_gpu_report()` **on every wait** under
  loud (it used to print once per boot), and the hang dump now names *this*
  submission's first non-empty IB by address and says whether it is the CP's
  `CP_IB1_BASE`.

Also fixed the ring reservation: a submission writes 31 words with the table
update (20 without), not the 26 the room check assumed, so near the ring's end
the last five words could be written past `CP_RB_RPTR` into unread words.

0200 regenerated against the `hakios-integrate` build tree (run 46155313102,
decf04a); `check-patch-sources` 9 match; `sweet_gpu.c` has no hunk. Not booted
from this branch.



The native-Metal reference (now `oosexgang/hakios-xnu-kernel`,
`components/metal`; old repo `oosexgang/hakios-metal`) speaks the same
HakiosGPU/msm ABI. Its kernel submit (`drivers/board/adreno.c:3676-3732`) is:
`ring_time(fence,0)`, `CP_EVENT_WRITE INVALIDATE_DEPTH`, `... INVALIDATE_COLOR`,
one `CP_INDIRECT_BUFFER` per command buffer, optional `CP_WAIT_FOR_IDLE`,
`ring_time(fence,1)`, `CP_SCRATCH_REG2 = fence`, and a 4-word `CACHE_FLUSH`
event; **no** SMMU table update, no protected mode, no CP_PROTECT. Its wait
(`drivers/iokit/BoardGPU.cpp:276-309`) polls the fence word, and a >=1 s timeout
calls `hakios_gpu_report("no answer")` then `hakios_gpu_recover()`; the report
names the command by `CP_IB1_BASE`/`CP_IB1_REM_SIZE` (`adreno.c:3745-3752`).
The draw's batch start (CP_SET_MODE, the three invalidates, HLSQ_INVALIDATE_CMD,
WFI, static registers, CP_SET_DRAW_STATE disable-all) is in the IB, not the ring.

Changes this round: default `gpu_spaces=0` (the reference's one space), and
`gpu_spaces=1` is refused with a line unless `gpu_table_update=1` or the
`gpu_ring_switch` window is open (our CP table-update encoding is still
unproven). Removed the pre-IB `CACHE_INVALIDATE` that is not in the reference;
it stays inside the `gpu_table_update=1` switch. The timeout/recover path now
prints `CP_IB1` dwords/ROQ and decodes the packet at `IB dword N`, eight dwords
either side. 0200 regenerated; `check-patch-sources` 9 match; xnu-cc 0/2.

## 2026-11-28 (gpu2): systematic diff against the working alioth reference

Fetched the real driver for this phone (xiongnemo/hakios-alioth, branch
`alioth`, `devices/redmi-k40/...`, 5410 + 1888 lines) and diffed it: our port is
that file plus diagnostics. Restored the reference's end-of-submit
`ring_time(fence,1)` + `CP_SCRATCH_REG2` write (they were dropped by mistake;
they are after the IB, so not the 1 KiB stop), and extended the loud probe
(64 IB dwords, nested-IB targets, `CP_ROQ_AVAIL_IB1`). Reference's kept-GPU run
is `gpu=1` -> steps 1..21, not our `sweetgpu=22` (step 22's 2D fill runs before
the handover); next boot `gpu=1 gpu_irq=1 adreno_loud=1`, then add
`gpu_sleep_test=1`. Also corrected in the notes: the working alioth build uses
per-client spaces by default (`gpu_spaces=1`), not the shared space.
Details: `hakios-port-ref/DIFF-SUBMIT.md`.

## 2026-11-28 (gpu2): TLBI before ring; shared default

Mappings committed page tables but only unmaps did TLBIASID, so the SMMU could
hold stale/not-present entries at a new BO's IOVA. Added
hakios_gpu_tlb_invalidate() (TLBIASID + TLBSYNC + poll + dsb) before ring_send,
with a loud line. gpu_spaces defaults 0 (shared); table update fixed to
CONTEXTBANK(0) dwords and opt-in gpu_table_update=1.

## 2026-11-28 (gpu2): table update opt-in; UCHE invalidate before IB

The SMMU-table-update packet sequence returned CP opcode error, so it is behind
gpu_table_update=1 (default 0) and the Linux/reference bytes are recorded in
hakios-port-ref/DIFF-SUBMIT.md. Default per-client path now emits only the
verified CP_EVENT_WRITE CACHE_INVALIDATE before the IBs; timeout prints IB rem,
ROQ_AVAIL_IB1 and 8 IB dwords around the stop. 0200 regenerated (guard 9/9);
regen-0200.sh copied from hakios-integrate but the CI tree version skew needed
the splice path.

## 2026-11-28 (gpu2): per-client SMMU table update in the ring

Per-client run stalls 448 dwords into the IB with ROQ full, no fault. The ring
was missing CP_SMMU_TABLE_UPDATE (only processor TTBR0 was written); added
CP_SET_PROTECTED_MODE 0 / CP_SMMU_TABLE_UPDATE 0x53 / CACHE_INVALIDATE /
CP_SET_PROTECTED_MODE 1 before the IB for gpu_spaces=1. Default remains
per-client (evidence: it executes), shared with gpu_spaces=0. Recover watch now
logs before reset; probe prints IB offset. 0200 regenerated (guard 9/9).

## 2026-11-28 (gpu2): reference submit ported; shared space default

Fetched the reference submit (drivers/gpu/hakios.adreno.c): same one-packet
CP_INDIRECT_BUFFER, count 3, words = size/4, no 256-dword split. The real
difference was our default per-client SMMU space; set gpu_spaces=0 (shared) by
default and restored the reference packet order. dc-civac polling and the IRQ
bit stay. 0200 regenerated (guard 9/9).

## 2026-11-28 (gpu2): UCHE invalidate before client IBs

Status 0xe51005 decodes to CP_BUSY + HLSQ/SP/VPC/PC busy: the IB executes but the
pipeline never idles, so CP_WAIT_FOR_IDLE blocks before the fence. The
processor-side SMMU switch leaves stale shader lines in the UCHE. Emit
CP_EVENT_WRITE CACHE_INVALIDATE before the IBs (as Linux a6xx_set_pagetable) and
probe IB1 base/dwords/rem/status every ms for 20 ms.

## 2026-11-28 (gpu2): client timing packets removed; SQE decode

The first client submit begins at ring 123 with `CP_REG_TO_MEM` (ring_time) and a
type-4 `CP_SCRATCH_REG2` write, neither exercised by the internal probe; CP int
0x1 (opcode error) lands there. Removed both from the client submit (fence and
draw unchanged), and the 1 ms probe now decodes `CP_SQE_STAT_ADDR/DATA` on CP int
0x1. Zero-length IBs remain emitted as Build A. 0200 regenerated (guard 9/9).

## 2026-11-28 (gpu2): zero-length-IB skip reverted

Build B (`02ab450`) completed but drew/read zeros; Build A drew the triangle.
The empty-IB skip and the `count == 0` refusal were the only behaviour changes
and are reverted: 0-length `MSM_SUBMIT_CMD_BUF`s are emitted as before. Kept:
the non-behavioural diagnostics and a handover line with ring_at/ring_sent/
RPTR/WPTR. 0200 regenerated cleanly (guard 9/9); draw should return.

## 2026-11-27 (gpu2): readback empty IB skipped

The readback submit carries a zero-length `MSM_SUBMIT_CMD_BUF`; emitting
`CP_INDIRECT_BUFFER` with length 0 stalls the CP before the fence packet.
`submit()` now skips empty command buffers and refuses a submission with no
non-empty IB. Loud adds every BO, the first 16 IB dwords, and fence-word/RPTR
polls every 100 ms.

## 2026-11-27 (gpu2): re-kick ring and idle the CP before space switches

Fences 1-2 complete, 3-4 stay queued. `ring_send` now DSBs after WPTR, and
`gpu_submit` re-writes WPTR if RPTR has not moved (the doorbell can be lost
between submissions). `space_switch` now waits for RPTR == ring_sent, not just
the fence word, so a queued IB cannot be fetched under the next client's tables.
Client waits are per-client (`fLastFence`, and CPU_PREP of an unsubmitted BO is
done). Loud adds IB addresses, the last 8 ring dwords, and CP status/fault after
1 ms.

## 2026-11-27 (gpu2): push client command buffers before submit

The client ring is kicked (same `ring_send`/`CP_RB_WPTR` as the internal test)
and the fence page is mapped in every client space, so the likely failure was
the core reading a stale command buffer from the client mapping. `submit()` now
flushes every named BO (command buffers included) to memory before the kick.
Loud adds ring base/RPTR/WPTR around the kick and client space/context/root;
blocking CPU_PREP timeout now returns `kIOReturnTimeout`; 0200 regenerated from
sources (guard: 9 match, 9 skipped).

## 2026-11-27 (gpu2): 0200 actually regenerated; guard added

The fence fix was committed in the sources but the old `0200` was left behind,
so CI rebuilt the old driver. `0200-hakios-gpu.patch` is regenerated from the
current 14 files and verified against a pre-0200 baseline (applies; all content
matches; 0300/0400/0500/0501 apply after it; no `sweet_gpu.c`). Added
`tools/check-patch-sources.sh` to catch the next drift. Patched sha256:
adreno `6fd7d0e6...`, gpu.cpp `a2b42452...` (full in PORT-NOTES §10).

## 2026-11-27 (gpu2): stale-fence poisoning fixed

`gpuWait()` used a global `gGPUReported` flag to skip waiting after any earlier
timeout; one stale fence made every later client wait return `NOT DONE` in
~150 us. Removed that break: each wait uses its own patience (clients 2 s), and
`adreno_loud=1` now logs the fence word at wait start/end, the submit's fence
word, and the completion packet address/value. Kernel compile 0/2; 0200 gpu.cpp
and adreno.c chunks regenerated.

## 2026-11-27 (gpu2): map probe now reads and writes

ul4 already had the per-page probe and still SIGBUSed on the first store: the
probe only read. `hakios_drm_map` now writes the first and last byte of every
4 KB page under the SIGBUS/SIGSEGV jump, reports the failing page offset, and
prints `mapped ... probed N pages, ok` under `hkdrm=1`. The kernel logs the GEM
descriptor (flags/direction/length, kernel view) and the map descriptor's
flags/direction. Kernel compile 0/1; 0200 gpu.cpp hunk regenerated.

## 2026-11-27 (gpu2): GEM mmap SIGBUS made a checked failure

The GPU client now reaches the driver: GET_PARAM/GEM_NEW/SUBMITQUEUE succeed and
the crash is a client SIGBUS on the first touch of a just-mapped GEM buffer.
`clientMemoryForType` now checks the descriptor length and every page's physical
segment, returns `kIOReturnNoSpace` with a loud line otherwise, and logs each
successful map (`map type N -> bytes`). `hakios_drm_map` rejects zero/short maps
and probes each 4 KB page under a temporary SIGBUS/SIGSEGV handler, so an
unbacked mapping is `MAP_FAILED`, not a crash; `gl_test` prints the fault address
and exits 128+N. 0200's gpu.cpp hunk regenerated; compile 0/1.
## 2026-11-27 (persist): persistent boot plan, tooling and on-device measurements

Branch `hakios-persist` (from `hakios-integrate`). Goal: iOS on a normal
power-on, no `fastboot boot` and no per-reboot reflash. **Nothing was flashed
or booted from this branch**; only read-only `fastboot getvar`/`oem device-info`
queries were run.

Measured while the phone was in fastboot: `current-slot: b`, `slot-count: 2`,
`unlocked: yes`, `secure: yes`, `partition-size:boot_a|boot_b: 0xC000000`
(192 MiB, exactly the `phone/boot.img` dump), `vbmeta_*: 0x20000`,
`dtbo_*: 0x2000000`, `slot-retry-count:a|b: 6`, `max-fetch-size` unsupported
(no `fastboot fetch`), `is-userspace: no`, `oem device-info` says
`Verity mode: true / Device unlocked: true / critical unlocked: true /
Charger screen enabled: false`, `off-mode-charge: 0`. **`fastboot getvar all`
wedges this ABL** (it stops answering individual getvars) — do not use it.

Decision: write only the active `boot_b` with `shim/out/shim-boot-alioth.img`
(header v2, self-contained DTB+payload cmdline; stock is v3 — v2 is fine and is
the exact format that already boots via `fastboot boot`). `boot_a` stays stock.
`vbmeta` is not required in the orange/unlocked state; `--vbmeta` is a fallback.
Never re-lock.

New: `docs/persistent-boot.md` (full rationale, exact commands, AVB, escape
hatch, risks), `tools/install-persistent-boot.sh` (refuses without `--yes`,
checksums `boot_<slot>`/`vbmeta_<slot>` into `phone/`, preflights the baked
payload cmdline, prints every command) and `tools/persistent-boot-restore.sh`.
`shim/build.sh` now puts `root=/dev/ram0` in the boot-header cmdline:
Qualcomm's published boot code skips A/B retry decrements for a cmdline
containing `root=` ("boot dev image"), which should prevent the phone from
falling back to slot A after 6 unsuccessful normal boots (unverified on this
ABL; the change cannot affect XNU, which uses the payload cmdline). The installer's `--dev-image-cmdline` patches the existing
image's 512-byte v2 header cmdline in a copy (kernel/payload byte-identical).

Open: `slot-successful:b` could not be read (the ABL was wedged at the time).
If it is `yes`, ABL never decrements retries and plain `--yes` is enough; if
`no`/unknown, use `--dev-image-cmdline`. Permanent fix to consider: have the
shim/kernel write `successful=1` to the `misc` slot metadata on boot.

## 2026-11-27 (gpu2): second illegal-PA panic hardened at the cache primitives

The reported caller `0xfffffe0007b0ce7c` resolves to `phystokv_range.cold.1+0x48`
only in the pre-guard kernel 45778296613; in 45876690142 it is kperf. The panic
is therefore the old unguarded path. Value `0x5800000` is below `gPhysBase`
(0x1_00000000), not an IOVA/handle/offset; most likely a truncated high-bank PA.

Fix: `flush_dcache()`/`clean_dcache()` now skip `phys=TRUE` addresses outside
`gPhysBase..gPhysBase+real_phys_size`; `bcopy_phys_internal()`/`bzero_phys()`
and `copypv()` use the same linear-map test plus `pmap_valid_address()`.
`newBuffer()` logs `HakiosGPU: <what> 0x... is not kernel memory; refused`.
`gl_test` got the `/var/tmp/run-gl-test` sentinel check and the launchd job is
now a plain `ProgramArguments` entry with `GL_TEST_LAUNCHD=1` (no `/bin/sh`).
Compile-verified 0/5 kernel files (gpu, adreno, adapter, caches, loose_ends);
0200 regenerated (caches.c added, loose_ends updated), order verified earlier.
Details: `hakios-port-gpu2/PORT-NOTES.md` §6.

## 2026-11-26 (gpu2): Mesa client path traced and bounded

Branch `hakios-gpu2` (from `hakios-integrate`). The userland `gl_test` client is
now observable and cannot hang silently:

- `gl_test` is unbuffered, prints `gl_test: step N: ...` before each phase, and
  has a 20 s `SIGALRM` watchdog that prints the step and exits 124.
- new boot arg `adreno_loud=1` (default off): one kernel line per user-client
  request with selector/key parameters/result, plus every fence wait and the
  `CP_EVENT_IRQ`/`CP_CACHE_FLUSH_TS` wake path.
- client waits (`0x44`, `0x47`) are capped at 2 s; `0x44` now waits on the named
  buffer's fence, not the newest submission of any client; SMMU entry of one
  buffer has a 250 ms budget. Existing waits were already bounded.
- `0200-hakios-gpu.patch` regenerated: applies after `0119`, `0300` applies
  after it, and it does not touch `bsd/dev/sweet_gpu.c`.
- Details, expected lines and the ring-dump command: `hakios-port-gpu2/PORT-NOTES.md`.

Not yet done: boot with `adreno_loud=1`, run the opt-in launchd job, and read
the step where the first real fault is. No device work from this branch.

## 2026-11-26 (night) - one image with everything that works

`hakios-integrate` + image HKN (`a43ed26f15b8`): Adreno 650 drawing on the panel
with interrupts and `HakiosGPU` published; USB DWC3 enumerating as 1209:316d with
the CDC-ACM console (usbreplay); SWEETBOX mailbox; real battery percentage from the
PM8150B fuel gauge. Verified on the phone: home screen, touch, keys, live battery.

Left out and why: `haptichakios` (AW8697 over GENI SE11): even with every wait
bounded the boot still reset before the probe's first print, so the chip is almost
certainly not on SE11 on alioth - needs the live DT checked for the real I2C engine
and reset/INT GPIOs. `torchstep`: the flash module reports type 0x18/subtype 0x0000,
not PM8150L, so the torch driver refuses; a different module driver is needed.
`sweetloggrep` also did not filter in the last two dump boots (whole ring printed);
check the argument parse before relying on it again.

Known-good boot args:
`sweettouch=1 sweetkeys=1 sweetgpu=22 sweetgpukeep=1 usbhakios=1 usb=2 usbreplay=1
sweetbox=1 batteryhakios=1` plus board_pil_gpu/board_pil_gpu_size and the usual UI line.

# iOS 16 on sweet (Redmi Note 10 Pro, SM7150) - working notes

## UPDATE 2026-11-26 (hakios-integrate): one branch for all current work
`hakios-integrate` is `hakios-panicfix` plus `hakios-infra` (CI object/KDB
caching, `usbreplay=1`, udev rule), `hakios-battery` (0500 PM8150B fg-gen4),
`hakios-small` (0501 AW8697 haptics, PM8150L torch), `hakios-autorun` (0400
SWEETBOX) and `hakios-userland` (DRM client, Mesa 25.0.7 patches, gl_test,
build scripts; its workflow keeps both the usbsh/usbmux and Mesa/gl_test +
llvm/bison + signing steps).  Verified patch order on the CI buildtree
(`45833002347`, upstream blacktop xnu 6639065 + 0001..0118):
`0200` GPU -> `0300` USB (with usbreplay) -> `0400` SWEETBOX -> `0500`
battery -> `0501` haptic/torch; each `git apply --check` passes after the
previous one, and none of them touches `bsd/dev/sweet_gpu.c`.  `0400` and
`0501` were regenerated for the post-`0300` context.  The single boot line
that turns every extra on (each still opt-in) is the common UI line plus:

```
sweetgpu=22 sweetgpukeep=1 usbhakios=1 usb=2 usbreplay=1 \
sweetbox=1 batteryhakios=1 haptichakios=1 torchstep=1
```

`hakios-net` (unbuilt ath11k/LinuxKPI object) and `hakios-console` (active
work elsewhere) are deliberately not merged.  SWEETBOX, battery and
haptic/torch log through the existing `printf`/`sweet_log_append()` console
tee, and all use the shared `sweet_spmi_read()` helper; no second tee or
duplicate global was added.

## UPDATE 2026-11-26 (hakios-panicfix): gl_test panic fixed and made opt-in
The userland GPU client panic (`phystokv_range: illegal PA 0x50304000`) is
diagnosed in `hakios-port/PORT-NOTES.md` (last section): an IOVA-shaped value
reached `copypv()`'s physical cache flush via `newBuffer()`. `newBuffer()` now
validates every `getPhysicalSegment()` run against `hakios_gpu_phys_ok()`, and
`copypv()` only flushes `pmap_valid_address()` physical ranges. The gl_test
launchd job no longer runs on a normal boot; touch `/var/tmp/run-gl-test` to
run it once. Patch `0200` regenerated and compile-verified against CI
`45778296613`; `0300` still applies after it.

## Agent handoff 2026-11-26: hakios-infra CI + USB boot replay

- **Caching in `xnu.yml`:** caches `dxb` (source/patches/`build/xnu.obj`/fakeroot)
  and the installed 13.5 KDK. Key = dxb SHA + hash of `xnu/patches/*` + workflow
  inputs + the workflow file. Expected repeat run ~2-4 min (from 12m45s); a hit
  skips patch re-application after checking the cached HEAD and patch hash.
  Risk is stale objects, which the strict key prevents; a miss costs a cold run.
- **`userland.yml` (workflow_dispatch):** pinned Theos `8167f59` + pinned
  `theos/sdks` `master-146e41f` iPhoneOS16.5.sdk (17.4 MB, sha256 checked);
  builds `usbsh`/`usbmux` with `hakios-port-usb/userland/build.sh`, plus
  `userland/sweet-autorun.c` when the branch has it; uploads `hakios-userland`.
- **`usbreplay=1` in 0300/`hakios.usb.c`:** on the host's DTR edge replay the
  last 4 MiB of the `sweet_log_append()` ring, `SWEET USBCON: replay N bytes`
  ... `SWEET USBCON: end`, then live ring output. Queue-driven, cuts after 30 s
  if the host never reads; default off.
- **Docs:** `docs/udev/99-hakios-usb.rules`, `BRANCHES.md`, replay notes in
  `docs/usb-shell.md` and `hakios-port-usb/PORT-NOTES.md`.
- Verified: 0300 applies to baseline+0001..0118; `hakios.usb.c` compiles
  (`0 of 1 failed`, log 45735232511); both workflow YAMLs parse; 0300 does not
  touch `bsd/dev/sweet_gpu.c`. Not verified: a cached CI run, a userland build
  on a Mac, and the replay on the phone (nothing booted from this branch).

### >>> UPDATE 2026-11-26 (alioth): BATTERY PHASE 1 (compile-only, opt-in) <<<

Patch `0500-hakios-battery.patch` (branch only, after 0118) adds alioth's
PM8150B fg-gen4 gauge to the existing `SweetBattery` IOPMPowerSource. SPMI
SID 2 blocks 0x40/0x41 (SOC, VBATT/IBATT shadows) plus the SMB5 charger at
0x1006/0x1007/0x1310 are read-only; `batteryhakios=1` selects it, everything
else (including the default boot) keeps the static 100% / 4200 mV fallback.
One probe line prints all raw registers + derived percent/mV/mA/temp. Both
files pass xnu-cc (`0 of 2 failed`) and the patch applies cleanly to the
45735232511 buildtree (0001..0118). Temperature stays fixed 25.0 C (RRADC
not ported), cycles 0. Not booted. Notes: `hakios-port-battery/PORT-NOTES.md`.
## Agent handoff 2026-11-26: SWEETBOX no-reflash install channel (branch `hakios-autorun`)

- **Goal:** stop rebuilding/flashing the 16 GiB userdata image for every userland change.
  Design basis: `ios-guacamole`'s `SWEETBOX` (kernel 0115/0116/0118/0119, `ROOT/<path>`,
  `SWEETDNE` stamp, `sweet-autorun`) and `xiongnemo/hakios-alioth`'s `usbmux`/`usbsh`
  (better live channel, but needs the USB gadget that is blocked here: apps-SMMU/DWC3).
- **Implemented, all opt-in behind `sweetbox=1`:** `xnu/patches/0400-sweetbox.patch`
  (new `bsd/dev/sweet_box.c`; `sweet_ufs_box_read/write` for a 1 MiB mailbox placed
  immediately before the last-1025-block log ring, so 0047/0097/0108 are unchanged;
  `bsd_init` call before launchd; `sweetnull` default + sweet-autorun), `tools/sweet-box.py`
  (pack/apply/pull/clear/status via recovery ADB raw `dd`), `tools/sweet-launchd-autorun.py`,
  `userland/sweet-autorun.c` + `userland/build.sh`, `docs/sweetbox.md`.
- **Compile-verified** with `XNU_CC_CLANG=/usr/bin/clang tools/xnu-cc.py /tmp/ci-box.log
  research/ci-buildtree ...` against CI run `45735232511`: `bsd/dev/sweet_box.c`,
  `bsd/dev/sweet_ufs.c`, `bsd/kern/bsd_init.c`, `bsd/dev/mem.c` -> 0 failures.
  `0400-sweetbox.patch` applies with `git apply --check` to the exact CI tree.
- **Not done / next:** (1) dispatch ONE manual CI run for patch 0400 and confirm it applies
  after 0118 (the local log is the 0118 tree); (2) build `userland/sweet-autorun` on a Mac,
  boot `sweetbox=1 sweetboxroot=1` with a test binary and read `SWEET BOX`/`SWEET RUN` from
  the log. `userdata` risk is bounded: the mailbox is outside the HFS image, every write is
  bounded to its 1 MiB, the kernel CRCs before opening files, and `ROOT/` installs are
  allowlisted and happen before launchd so a bad file can be replaced on the next boot.
- **Trade-off:** phase 1 applies on the NEXT boot (the PC must be in recovery to write raw
  blocks); no live channel until USB works. See `docs/sweetbox.md`.
## Agent handoff / active work (2026-11-26 #2, log-first USB shell)

### >>> UPDATE 2026-11-26 #2 (branch `hakios-console`): USB port is log-first;
###     shell only on the magic line; usbsh no longer opens at boot <<<

Hardware showed the previous `usb=2` rule (usbsh owns the port from boot) could
leave the CDC-ACM port with no log and no shell. Reworked:

* Kernel `usb=2` is in **log mode** from bring-up; the log always flows when no
  program is attached. `usbsh` opens only `/dev/hakios-usb-shell` at boot.
* Host magic line `1d 1d 53 48 45 4c 4c 0a` (`"\x1d\x1dSHELL\n"`) is matched
  in `shell_input()` while in log mode. The kernel stops the log, queues
  `--- usbsh: log paused; 'log' resumes it ---`, sets `shell_wanted`, wakes the
  control node. `usbdev_open` refuses `/dev/hakios-usb` unless a request is
  pending, so an accidental open cannot silence the log.
* `usbdev_open` sets `shell_active`; `HAKIOS_USB_LOG` / the shell's `log` /
  120 s with no shell input / 10 s with no attach all call `shell_to_log()`.
* Kernel prints exactly `usb: log mode`, `usb: host asked for a shell`,
  `usb: shell took the port`, `usb: log mode again`. Ring dump shows the last
  transition, so a silent port is diagnosable.
* `tools/sweet-usbsh.sh` sends the magic, waits `-a` (3 s) for the banner, then
  runs the command; on no ack it prints `-t` seconds of the log and exits 1.
  `usb=3`/`usbmux` is unchanged (boot-arg gate still there).

Compile: run 45868317204 log + buildtree, overlaid patched files:
`XNU_CC_CLANG=/usr/bin/clang python3 tools/xnu-cc.py /tmp/ci-con2.log /tmp/bt2
bsd/dev/sweet_ufs.c osfmk/console/serial_console.c bsd/dev/hakios.usb.c` ->
0 of 3 failed. `usbsh.c` host syntax check with clang + stub sysctl/sockaddr
headers -> clean. Patch series `0119 -> 0200 -> 0300` applies on 0001..0118.

## Agent handoff / active work (2026-11-26, console + USB ownership)

### >>> UPDATE 2026-11-26 (branch `hakios-console`): userland console in the ring;
###     one owner for /dev/hakios-usb (usb=2 usbsh, usb=3 usbmux); GLTEST markers <<<

**A. Persistent ring now captures userland /dev/console (patch 0119, new).** The
hook moved from `_cnputs` (only reached when the kernel console buffer is
drained) to the entry of `console_write()` and `console_write_unbuffered()`
in `osfmk/console/serial_console.c`. Every writer - kernel printf and the tty
path `kmoutput()` -> `console_write()` used by launchd jobs' `/dev/console` -
is appended once. `sweet_log_append()` is gated by `sweet_log_ready`, set by
`sweet_log_start()` only after the UFS partition is found and the writer thread
starts, so pre-ring boot text is dropped and `sweetlogdump` (which runs before
start) cannot append itself. No per-byte cost added (same loop, one branch).
Compile: `XNU_CC_CLANG=/usr/bin/clang python3 tools/xnu-cc.py /tmp/ci-con.log
research/ci-buildtree bsd/dev/sweet_ufs.c osfmk/console/serial_console.c
bsd/dev/hakios.usb.c` -> 0 of 3 failed (run 45833002347 log; used a copy of
`ios-sweet/research/ci-buildtree` with the patched files overlaid).

Read it back: wait >=10 s after the program writes (the writer flushes every
`sweetlogsecs`, default 10; `ufslogsecs=1` for tests), then reboot with
`sweetlogdump=262144 sweetloggrep=GLTEST sweetlogdumpwait=30` (or grep `USBSH`).
The dump prints the previous session's tail from the last 4 MiB+4 KiB of
userdata before this boot's log; `sweetloggrep` filters lines.

**B. USB shell silent on most boots: a one-opener race, not a deadlock.**
`usbmux` opened `/dev/hakios-usb` unconditionally. On `usb=2` it could win the
`user_open` CAS before `usbsh`, fail `HAKIOS_USB_IPHONE` with `ENOTSUP`, and
return 0 (so launchd's KeepAlive-on-failure never restarted it). `usbsh` then
got `EBUSY`, treated it as success, and exited. The first host CR was queued to
the ring and set `log_mode=false`, with no program reading: silence.
Fix: both programs read `usb=` from `kern.bootargs` before opening. `usb=2` ->
`usbsh` sole owner, retries `ENXIO/EBUSY/ENOENT`; `usb=3` -> `usbmux` sole
owner, same retry. Kernel logs every transition. Host sequence and doc:
`docs/usb-shell.md` (open raw, assert DTR/RTS optional, send one bare CR, wait
`ios:/#`, then `command\r`; `tools/sweet-usbsh.sh` does it).

**GLTEST:** the job now echoes `GLTEST: start` before the 5 s delay and
`GLTEST: exit N` after `gl_test`, so screen/ring shows whether it ran and how
it ended. Updated in both `tools/add-launchd-jobs.py` and
`tools/daemons/com.hakios.gltest.plist`.

**Uncertain / next:** userland was not compiled here (no iOS SDK on this box);
the edits are C89-style and use only existing headers. `0300` was regenerated
and re-checked to apply after 0200 (which itself stays after 0001..0118); it
does not touch `bsd/dev/sweet_gpu.c`. On-device boot verification of the retry
and markers is still needed.

## Agent handoff / active work (2026-11-22, latest)

### >>> UPDATE 2026-11-22 #2 (alioth): **iOS 16.7.16 HOME SCREEN + TOUCH WORKING**.
###     Root cause of the SpringBoard SIGABRT: our ADT had NO /product node <<<

**MILESTONE (user photo `IMG_20261122_123020280.jpg`):** the iPhone X 16.7.16 home screen
is on the Mi 11X - Settings, App Store, Photos, dock (Messages/Safari/Phone), widgets,
home indicator. The user **interacted with touch and opened Settings**. Console text is
still painted at the screen edges because Image G leaves the kernel console on.

**Stage 4 sequence that got here (all today):**
1. Built the root from the iPhone10,3 16.7.16 (20H392) IPSW: three DMGs (OS 087-86698-044,
   SystemOS 087-86593-047, AppOS 087-86715-047; CRC-32 verified via `tools/remotezip.py`)
   -> `tools/mkiosroot.sh` 16 GiB journaled case-sensitive HFS+ ->
   `~/Documents/Workspace/hackiOS/ios-root/ios16-root-alioth.{img,simg}`.
2. Flashed userdata (24 sparse chunks, ~286 s). Android internal storage is gone.
3. First boot (Image D) reached launchd + daemons but **SpringBoard aborted**
   (`CRASH SpringBoard reason ns 2 code 0x6` = OS_REASON_SIGNAL, SIGABRT) in
   `SBStartupTransitionLockOut`; heap strings showed it already knew the display
   (`375x812@3x 60Hz sRGB SDR`), version 20H392, and AKS worked.
4. Applied `tools/sweet-root-tweaks.py` (Setup skipped, BKNoWatchdogs, migration,
   containers, audio off) - still aborted.
5. **ROOT CAUSE: the ADT had no `/product` node.** `tools/mkadt.py` copies it from
   `research/ipsw-x/d22ap.adt`; that file was missing on this machine, so mkadt printed
   `warning: ... no /product node` and MobileGestalt lacked the iPhone X product data.
   Extracted `Firmware/all_flash/DeviceTree.d22ap.im4p` from the same IPSW, decompressed
   the LZFSE (`bvx2`) payload (pyliblzfse in `/tmp/opencode/lzvenv`; 186084 B) to
   `research/ipsw-x/d22ap.adt`, regenerated: **ADT 10104 -> 12788 B, product-name
   "iPhone X"**. Image G with that ADT: **SpringBoard starts and the UI appears.**

**IMAGES (all kernel 0096 + tweaked root in userdata):**
- D `fe5f627a...` cpus=1, console on, first userland boot (SpringBoard SIGABRT)
- F `c1c0142c...` cpus=4, console on (same SIGABRT, pre-/product)
- **G `c8ff725b...` cpus=4, console on, /product ADT -> UI VISIBLE (the milestone image)**
- **H `6ecfc7e6...` cpus=4, `sweetfb_noconsole=1 sweetfb_hz=30` - clean UI (built, NOT booted)**
- Boot cmdline used: `debug=0xc serial=3 cpus=4 keepsyms=1 -noprogress rd=ufsroot0
  unentitled_ios_sim_launch=1 ignition_level=1 wdt_test=no_user_checkin ufsrw=1 rootrw=1
  launchd_unsecure_cache=1 wdt=-1 sweettouch=1 sweettouchdelay=0 sweetkeys=1 sweetusb=0`
  (+ `sweetfb_noconsole=1 sweetfb_hz=30` for H).

**LOGS:** the kernel console ring (patch 0047) is written to the **last 1025 blocks (4 MiB)
of the userdata partition**, beyond our 16 GiB image, and survives reboots. Retrieval
options: (a) boot a recovery with ADB and run `tools/sweet-log-pull.sh OUT.txt`;
(b) **patch 0097 `sweetlogdump=N`** - at the next boot the kernel prints the last N bytes
(max 4 MiB) of the previous session's ring before starting its own log; add
`sweetlogdump=8192` (or larger) to the cmdline. Sanitized output (printable ASCII, 128-col
lines) so NUL padding and non-text bytes do not break printf. **0097 built: CI run
44996870649 SUCCESS, kernel sha256 `f2349325...e6f367`, Image I `f05a01ea...fb57f` = Image G
+ `sweetlogdump=16384`.** VERIFIED ON DEVICE (2026-11-22, 4K video frames): the dump prints
at UFS init and ends with `SWEET LOGDUMP: end`; the previous session's tail showed a HEALTHY
SpringBoard (surfaces 1125x2436 created, `SWEET HID: touch 0 down at 784,2374`, AKS sel 17
calls, `[SpringBoard] trying to set state of nil layer` spam) - no panic. The dump scrolls
in <1 s, so film the boot (video) rather than a single photo if more lines are needed.
(c) the parked USB gadget (QUSB2 PHY is powered down after ABL, needs full PHY init).

**SMP VERIFIED ON ALIOTH (2026-11-22, boot log):** `SWEET CPU: requested=4 selected=4
(limit=8)`, `cpu=1/2/3 PSCI CPU_ON rc=0`, `4/4 CPUs initialized, SG1 verified`. **Then
`cpus=8` (Image J `cf21aab7...`, video `VID_20261122_150725728.mp4`): `requested=8
selected=8`, `cpu=1..7 PSCI CPU_ON rc=0`, `8/8 CPUs initialized, SG1 verified`, and the
iOS LOCK SCREEN renders (date/time + padlock, no console text left on screen). So all
eight cores including the A77 cluster and prime come up via PSCI - use `cpus=8` from now
on. Also observed at mount:
`hfs: mounted IOSRoot on device b(1, 0)`, `hfs: Removed 27 orphaned / unlinked files and 20
directories` (journal replay after the hard resets), root unsealed, launchd loaded.

**USB PHY ROOT CAUSE (2026-11-22): wrong PHY block.** live.dts `usb2_phy0: hsphy@88e3000`
is a **Synopsys femto HS PHY** (`qcom,usb-hsphy-snps-femto`, regs 0x88e3000/0x110,
`eud_enable_reg` 0x88e2000, reset `<&gcc 0x1b>`), NOT the QUSB2 v2 block the old probe
read at 0x88e2000 - hence the all-zero "PLL_STATUS/PWR_CTRL1" and the DWC3 soft-reset
death. Patch **0098-sweet-usb-femto-phy.patch** implements `msm_hsphy_init()` from Linux
`drivers/usb/phy/phy-msm-snps-hs.c`: assert/deassert **GCC_QUSB2PHY_PRIM_BCR 0x12000**
(gcc-kona.c reset map), then CFG0 override, POR, FSEL=0, PLLBTUNE, REFCLK_SEL=2,
VBUSVLDEXTSEL0/VBUSVLDEXT0, DT `qcom,param-override-seq = <0xe5 0x6c 0xfa 0x70 0x2c
0x74>` (value,offset pairs), VREGBYPASS, SUSPEND_N_SEL|SUSPEND_N, SLEEPM, POR off,
SUSPEND_N_SEL off, override off - with before/after register dumps. Round-trip OK,
xnu-cc 0 of 1 failed. Needs one CI run; if the PHY comes up, the existing gadget path
(sweetusb=2) should finally enumerate.

**USB: BLOCKED BY THE SECURE-OWNED APPS SMMU (2026-11-22, Image P log).** The femto PHY
fix (0098) and the 64-bit PAR0/PAR1 fix (0099) both landed: the PHY now reads non-zero
(`54=0x80800000 58=0x1b3b3b 60=0x1010101 64=0x60606`), the DWC3 soft reset completes, and
ep0 config succeeds (`DALEPENA=0x3 DCTL=0x0 DSTS=0x2d2001`). It still wedges inside the
first `DEPCMD_STARTTRANSFER` (no timeout print => the AHB access itself stalls). Patch 0101
prints the SMMU right before it: `sCR0=0x240406 SMR0=0x800000e0 S2CR0=0x20000`. sCR0 bit0
(CLIENTPD) is 0, so the SMMU is translating, and S2CR0 type = 2 = **FAULT** - and our 0100
bypass write (`0x10000`) did **not** stick. Same behaviour UniXNU-alioth recorded for the
GPU SMMU: writes from EL1 are accepted but have no effect (the SMMU is owned by the secure
world / configured by ABL). live.dts `usb0: ssusb@a600000` has `iommus = <&apps_smmu 0x00
0x00>`, `qcom,iommu-dma = "atomic"`, `qcom,iommu-dma-addr-pool = <0x90000000 0x60000000>`,
so the controller cannot fetch our physical TRB at 0x104ae5000. Getting the gadget working
needs either a secure (SCM) SMMU setup like the GPU zap path, or DMA inside a mapping the
secure side already installed. **Live USB console is therefore parked**; use patch 0097
`sweetlogdump` (previous boot's ring, printed at UFS init) plus **0102
`sweetlogdumpwait=N`** which holds the boot thread on the dump for N seconds so it can be
read/photographed (`sweetlogdump=8192 sweetlogdumpwait=120 ufslogsecs=1` is the usable
combination: 1 s flush so the tail is complete). Image Q `a2ad091e...` is that
configuration with the normal cpus=8/touch/keys setup and sweetusb=0.

**GPU PHASE 1 PORTED (2026-11-22):** `0103-sweet-gpu-phase1.patch` adds `bsd/dev/sweet_gpu.c`
(adapted from aTechGeekDev/ios-apollo 0096, which descends from hackios-xnu-kernel's
redwood_adreno.c) plus the `bsd/conf/files` entry and a `sweet_gpu_init()` call after
`sweet_usb_probe()` in `sweet_ufs_init`. Read-only unless boot-arg `sweetgpu=N`:
step 1 GCC GPU clocks (gcc_gpu_cfg_ahb 0x71004, memnoc 0x7100c, snoc 0x71018, iref 0x8c014,
vote 0x52000), step 2 gate write, step 3 GPUCC 0x3d90000 (PLL1 0x100, GMU RCG 0x1120, CX
GDSC 0x106c, GX domain 0x1508, CX HW ctrl 0x1540, SMMU vote 0x5000). Addresses verified
against alioth live.dts (gpucc@3d90000, kgsl-3d0@3d00000, gmu@3d6a000, kgsl-smmu@3da0000 -
identical to apollo). Round-trip OK; xnu-cc 0 of 1 failed. NOTE: the apps SMMU being
secure-owned (above) is the same wall the GPU GMU/SMMU path hits in UniXNU's notes, so
expect the GPU SMMU stage to need the secure route or a working bypass.

**GPU PHASE 1 RESULT (alioth boot R, Image `f2eff179...`, `sweetgpu=3`):**
`gcc_gpu_cfg_ahb 0x71004 = 0x80000001` (running/enabled, so step 2 wrote nothing),
`gcc_gpu_memnoc_gfx 0x7100c = 0x80000021` off, `gcc_gpu_snoc_dvm_gfx 0x71018 = 0x80006681`
off, `gcc_gpu_iref_en 0x8c014 = 0` off, `gcc vote 0x52000 = 0x01280d7f`. GPUCC reachable:
PLL1 `0x00000000` (not locked), GMU RCG cmd `0x00000000` cfg `0x00000601`, `gpu_cc_ahb`
and `gpu_cc_cxo` `0x80000001` (enabled, halted), `gpu_cc_cx_gmu 0x80004220` off,
`gpu_cc_gx_gmu 0x80000000` off, `gpu_cc_cx_snoc_dvm 0x80000000` off,
`gpu_cc_hlos1_vote_smmu 0`, `cx gdsc 0x00222001` (off, sw-collapse requested, NOT under
hw control - same value apollo saw on boot 11), `gx domain 0x0003c001`. No freeze: phase 1
is safe. Patch 0104 adds phase 2 (steps 4-6: clear CX collapse, GPLL0 votes + GPU bus
clocks + GMU 200 MHz + GPUCC branches, then read GMU and its always-on counter; CX is
re-collapsed unless `sweetgpukeep=1`). Image S `c154b8fd...` is `sweetgpu=6`.

**GPU CX/GMU ALIVE ON ALIOTH (2026-11-22, Image S `c154b8fd...`, `sweetgpu=6`, patch 0104).**
The first GPU writes work and do not freeze the phone:
- step 4: `cx gdsc 0x106c = 0xf0222000`, `cx hw ctrl = 0x00001fe0` -> **CX ON**
- step 5: `gcc_gpu_memnoc_gfx` / `snoc_dvm_gfx` / `ddrss_gpu_axi` all **running**; GMU clock
  source `0x00000001 -> 0x00000602` (200 MHz), `gpu_cc_cxo`, `ahb`, `cx_snoc_dvm`, `cx_gmu`
  (`0x80004221`) and `hlos1_vote_smmu` (`0x1`) all **running** (`cx_apb` reads off, status not
  reliable on this branch)
- step 6: GMU readable: `cm3_sysreset 0x1`, `cm3_cfg 0x00004052`, `rpmh_power_state 0xf`,
  `sptprac_pwr_clk_status 0xc0`, `ao_gpu_cx_busy 0x30000000`, and
  **`GMU always-on counter 0x520ba counts 19198456 Hz` = the 19.2 MHz crystal, THE GPU BLOCK
  IS ALIVE**. CX is then collapsed again (`0x00222001`), i.e. default is safe; use
  `sweetgpukeep=1` to leave it on.

**NEXT GPU STAGE (apollo 0098, steps 7-10, our next patch):** read the GMU's RPMh channel
(RSCC 0x3de0000), read the GPU's own SMMU (kgsl-smmu 0x3da0000, MMU-500 "under the
hypervisor" - note the apps-SMMU lesson above, but this one is a separate instance), read
SMMU context 0, then hold the GMU in reset and test-write two words of its DTCM. Apollo also
ships `sweet_cpufreq.c` in the same patch (EPSS LUT at 0x320/0x100, rows 4 bytes); we have
no cpufreq driver yet and cores stay at the bootloader level - worth porting separately.

**GPU STEP 7-8 READINGS + SMMU CBAR WALL (boot T, Image `45e31e15...`, `sweetgpu=10`):**
- step 7 RSCC 0x3de0000: `drv_config 0x4000000a`, `rsc_status0 0`, `pdc_slave_id 0x1`,
  `seq_busy 0`, `seq_mem0 0`, `tcs0_status 0x1`, `gmu rscc_control_ack 0`.
- step 8 GPU SMMU 0x3da0000: `idr0 0x4c017e06 idr1 0x20000005 idr2 0x5511 idr7 0x24
  scr0 0x250406 sgfsr 0` -> 6 stream matches, 5 contexts, 8 pages of 0x1000 (total 0x10000,
  matches the DT). **All SMRs read 0** (no valid stream match) while S2CR0..5 hold values
  (`0x0ffae0ff, 0x07bee9ff, 0x30a2bff, 0x09f6faff, 0x033feb0f, 0x3376ebff`).
- **Then the boot froze** reading the CBAR array (`smmu cbar0`), before the DTCM test could
  run: the GPU SMMU answers its global registers but not its context banks - the same
  secure-ownership wall as the apps SMMU. With `wdt=-1` there is no automatic reboot, so it
  sits there.
- Patch 0106 reorders: **step 9 = GMU DTCM write/read test**, **step 10 = SMMU CBAR/context
  reads** (last, opt-in, documented as freezing). Image U `0fcb540c...` is `sweetgpu=9`.

**GMU DTCM ACCESS FREEZES (2026-11-23, boot U dumped by Image X, `sweetloggrep=GPU:`):**
the filtered dump ends at

```
SWEET GPU: step 9: GMU in reset; write two DTCM words (0x3d6bc00), read back, restore
SWEET LOGDUMP: holding 120 s
```

i.e. the `read back` line never printed: the session froze on the GMU reset/DTCM access (with
`wdt=-1` it never reboots). So the GMU registers are readable but its data memory is not
reachable from EL1 - consistent with the SMMU walls. **GPU firmware cannot be booted from
EL1.** aTechGeekDev/ios-apollo's later patches confirm the real route: the **zap shader via
SCM/TrustZone** (`sweetgpuzap` ladder, 0105-0109: PAS_INIT_IMAGE authenticates `a650_zap.mdt`
added to the ADT by `mkadt.py --zap-mdt --zap-seg`, then CP_SET_SECURE_MODE 0). They report
boots 22-24 of that ladder "work" and leave secure mode by default.

**LOG-DUMP TOOLING (now solid):** 0097 dump + 0102 `sweetlogdumpwait=N` + 0107 (seconds, XNU
`delay()` is microseconds) + 0108 `sweetloggrep=STRING` (whole 4 MiB ring, filtered) - the
usable recipe is `sweetlogdump=4194304 sweetloggrep=GPU: sweetlogdumpwait=120 ufslogsecs=1`,
and cap the previous session before userland fills the ring.

**GPU: FULL STAGED BRING-UP ADOPTED (2026-11-23, patch 0109).** Our phase-1/2 file (0103-0106)
is replaced by aTechGeekDev/ios-apollo's complete staged driver (`bsd/dev/sweet_gpu.c`,
steps 1-21, ~1900 lines, attribution kept). Their header records the same CBAR freeze we hit
on boot T and its real cause - **not** secure ownership: the hypervisor traps SMMU/GMU
accesses and only handles plain single-register ldr/str, and a compiled post-indexed load
froze the phone. Their accessors are `__attribute__((noinline))` single `ldr`/`str`, CBAR
moved to step 9, and the probe runs on its own thread `sweetgpudelay` seconds (default 15)
after the drivers start so the persistent log keeps everything.
Steps: 1-10 GCC/GPUCC/CX/GMU/SMMU/DTCM probes, 11-14 GMU firmware from ADT + HFI start,
15-17 RPMh cmd_db votes + 3D core power, 18-19 SQE microcode + CP start, **20 zap shader via
TrustZone SCM** (PAS image 13, `sweetgpuzap` ladder, default 3), 21 leave secure mode.
`tools/mkadt.py` now takes `--gmu-fw --sqe-fw --zap-mdt --zap-seg` and emits a `/sweet-gpu`
node (alioth ADT grows 12788 -> 94744 bytes). Firmware came from FFT-infra/UniXNU-alioth's
`package/GpuFirmwareA650.c` (gmu 41548, sqe 31632, zap.mdt 6860, zap.b02 1676) into
`research/alioth-gpu/` (gitignored). Image Y `f3813ca0...` = kernel 0109 + fw ADT +
`sweetgpu=10 sweetgpudelay=5`.

**SMMU/DTCM UNBLOCKED (Image Y `f3813ca0...`, `sweetgpu=10`):** with the `noinline`
single-access helpers, step 9 (CBARs + context 0) and step 10 both complete on alioth:

```
SWEET GPU: step 10: read back 0x600d0001 0x0a110002:
           THE GMU'S MEMORY TAKES WHAT IS WRITTEN: its firmware can be loaded
SWEET GPU: done after step 10
```

So the earlier freezes were the hypervisor's trap limitation, not secure ownership, and GPU
firmware can be loaded. Next: step 14 (GMU firmware from the ADT + HFI queues), then 17
(3D core power), 19 (SQE + CP), 20 (zap via SCM). Image Z `10e8fb4d...` is `sweetgpu=14`.

**GMU FIRMWARE RUNS ON ALIOTH (Image Z `10e8fb4d...`, `sweetgpu=14`):**
```
step 12: THE GPU'S FIRMWARE IS LOADED; versions core 0x2 … power 0x20100000 hfi 0x20000001
step 13: RSCC program (a650 family), PDC enable (0x088); GMU configuration, chip 0x6050200
step 13: fw_init_result 0x100 … THE GPU'S FIRMWARE RUNS
step 14: hfi_ctrl_status 0x1 hfi_version 0x20000001 … THE GPU'S MESSAGE QUEUES ARE UP
SWEET GPU: GMU held in reset again; RPMh channel asleep; stream and SMMU context off again;
           CX collapsed again; done after step 14
```
So the whole GMU path works and tears down cleanly. Next: steps 15-17 (RPMh votes + 3D core
power), 18-19 (SQE + CP), 20 (zap via SCM).

**3D CORE POWERED ON ALIOTH (Image AA `ca2c7fc2...`, `sweetgpu=17`):**
```
step 15: cmd_db … gfx.lvl 11 levels 0 48 64 128 144 192 224 256 320 384 416;
         cx.lvl 9 levels …; mx.lvl 9 levels …; bus MC0/SB0/ACV/CN0 at 0x58000/…/0x58074
step 16: HFI tables accepted (GPU speeds, bus votes), core firmware start, start
         → THE GMU HAS ITS TABLES AND IS STARTED
step 17: ask 305 MHz (level 1) then the 3D core's power
         after: gx gdsc 0xf8222800 (was 0x00222001), gx domain 0x3c0000,
                pll0 0xd9000005 L=0x1f (595 MHz if locked), rpmh_power_state 0
         rbbm_status 0x1, rbbm_int_0_status 0, rbbm_clock_cntl 0, cp_rb_base 0
         → THE 3D CORE HAS POWER AND ANSWERS
teardown: OOB clear, prepare slumber, GMU held in reset, RPMh asleep, stream/SMMU
          context off, CX collapsed, done after step 17
```

**CP TAKES COMMANDS (Image AB `6c5d2b13...`, `sweetgpu=19`):**
```
step 18: SMMU context 0 <- tables 0x15be9000, stream 0 mask 0x401 via match 0;
         read back smr0=0x04010000 s2cr0=0 cbar0=… sctlr=… ttbr0=… tcr=0x80351f fsr=0x400
step 18: the core's ring and microcode mapped; rbbm_status 0x1
step 18: a650_sqe.fw 31632 bytes, version word 0x…d03 (0xd03: older than Linux's
         minimum 0x95 in their numbering; vendor kgsl runs it) - used for our own
         commands only
step 19: the core's registers (Linux a6xx hw_init, a650); after start:
         status 0x1, int 0, cp_fault 0, sp_int 0, prot 0, rptr 0
step 19: give it CP_ME_INIT (ring words 0..8): rptr 9 of 9, status 0x1, cp_fault 0
step 19: THE 3D CORE TAKES COMMANDS
teardown: core halted (gblf halt_ack 0x3), given back, slumber, GMU reset, CX collapsed
```
Next: step 20, the zap shader via TrustZone SCM (`sweetgpuzap=3` default), the last gate
before leaving secure mode.

**ZAP / SECURE MODE (Image AC `fac24bc3...`, `sweetgpu=20`):** TrustZone answers the whole
safe-query ladder (`is-call-available` 0, signature call present, authenticate-and-reset present,
audio/modem/video probes) and reads our zap metadata (3 ELF segments, hashes 6712, file 6860).
The **signature call is refused**: `smc 0x42000001 args 0x02 (0xd, 0x10d2b4000, 0)` returns
**-3145797**, answer 0 - "a kernel before this one may already hold one", so TrustZone keeps
whatever shader it already has. The driver then commands `CP_SET_SECURE_MODE 0` (rptr 11 of 11,
`cp_int 0x1`) and reports **THE 3D CORE IS OUT OF SECURE MODE**, then tears down cleanly
(`done after step 20`). Open question: whether the CP is really out of secure mode without an
authenticated shader of our own, or whether TrustZone's retained shader is doing the work.

**UI RE-VERIFIED + PosterBoard CRASH EXPLAINED (2026-11-24, Image AD `7569f43d...`):** home
screen loads, touch and buttons work. The `CRASH PosterBoard … sig 5 code 0x60000001 … reason
ns 2 code 0x5` line that appears once before the home screen is the lock-screen/wallpaper daemon
aborting - it needs Metal/GPU rendering, which does not exist yet. It is not a regression and it
does not loop. Also seen: `hfs_clonefile: cluster_write failed - 34` during userland writes
(benign-looking; revisit if writes fail).

**CP DOES NOT EXECUTE YET (Image AE `eb62d4db...`, `sweetgpu=22`):** steps 20 and 21 run, but
after `CP_MEM_WRITE` the CP consumes the packets (`rptr 15 of 15`) and never goes idle
(`rbbm_status` has GPU_BUSY set), so the test page is not written and step 21 reports "the
command processor does not get through CP_MEM_WRITE"; step 22 (2D fill) therefore never paints
the panel (screen showed no bands). Consistent with the CP still being in secure mode: the zap
signature was refused (`-3145797`) and our `CP_SET_SECURE_MODE 0` was accepted only by the
packet parser. Ideas, in order: (1) a **full power-off** before the next boot - `fastboot boot`
never power-cycles the SoC, and TrustZone may still hold the shader it refused to replace;
(2) pull the phone's own `a650_zap.mdt/.b02` from `/vendor/firmware` instead of the UniXNU
copies; (3) decode `-3145797`.

**NEW REFERENCE: `xiongnemo/hakios-alioth` (2026-11-24).** A HakiOS port to the *same phone*
(K40/POCO F3, alioth) that runs the stock iOS 16.5 userland with **real GPU acceleration**:
OpenGL ES 1/2/3 games (Minecraft, Terraria, Sims 3) at 60 fps, Metal/SceneKit checks, all from a
RAM boot with its own UEFI loader. Its `devices/redmi-k40/overlays/xnu/files/bsd/dev/hakios.adreno.c`
(5350 lines) and `iokit/Kernel/hakios.gpu.cpp` are the reference for a working Adreno 650 driver
on this exact board; GPU firmware is pulled from the phone's own `/vendor/firmware` into `fw-gpu/`.
Its zap code (steps 11-12) is the same SCM ladder and the same call encoding we ported, and it
requires the zap .mdt to fit one 16K page (ours does: 6860 bytes).

Our firmware is genuine: `pico-phoenix-reimplementation/firmware` has the a650 set and the sizes
match ours exactly (mdt 6860 = b00 148 + b01 6712, b02 1676, gmu 41548, sqe 31632-but-31920 in
that repo). So the refused signature is not a bad image; the leading hypothesis is the **physical
address above 4 GiB** (our kernel page was at 0x160110000). Patch 0111 retries the signature with
the header copied into the PIL region at 0x8681a000 (below 4 GiB). Image AF `ba5e2028...`.

**ZAP ORDER + CI RUNNER (2026-11-24).** The low-address retry (0111, PIL region) also got
`-3145797`, so it is not the address. hakios-alioth (working GPU on this phone) runs the zap
ladder with the GPU still in reset - signature at their step 12, load at 19, before the command
processor starts - while we (apollo's order) asked at step 20 with the GMU firmware running and
CP_ME_INIT already accepted. Patch 0112 hoists the ladder (new `gpu_zap_ladder()`) to just
before step 11, keeping the late attempt as a fallback. Image AG `f35acd0c...`.
CI now runs on **macos-15-intel**: the arm64 `macos-15` pool failed to acquire a runner three
times in a row (capacity), the Intel pool built in 15m28s.

**ROOT CAUSE FOUND: OUR zap.mdt WAS CORRUPT (2026-11-25).** The phone's own firmware came out
of the LineageOS OTA's `vendor.img` (EROFS; `fsck.erofs --extract --path=/firmware`). Its
`a650_gmu.bin`, `a650_sqe.fw` and `a650_zap.b02` are byte-identical to our copies, but
`a650_zap.mdt` **differs in 6481 of 6860 bytes**: our copy (sliced out of UniXNU's
`GpuFirmwareA650.c` array) is zeros after the ELF header - the hash/certificate block was missing.
TrustZone was refusing a malformed image all along; the address (0111) and order (0112) theories
were red herrings, and so was the "another kernel holds a shader" guess. `research/alioth-gpu/`
now holds the phone's real blobs (mdt sha256 2458df52...). Image AI `4019d008...` = same 0113
kernel with the corrected firmware.

**ZAP WORKS, CP STILL HANGS ON MEM_WRITE (2026-11-25).** With the phone's own `.mdt`, the log
dump confirms the whole zap ladder succeeds: `TRUSTZONE ACCEPTS THE ZAP SHADER'S SIGNATURE FROM
THIS KERNEL`, `tell TrustZone where the image goes: 0x8681a000`, `writing 1676 bytes`,
`TRUSTZONE HAS AUTHENTICATED AND STARTED THE ZAP SHADER`, `THE 3D CORE IS OUT OF SECURE MODE`
(rptr 11 of 11, cp_int 0x1), and at teardown `zap shader given back to TrustZone`. Step 21 then
fails: `CP_MEM_WRITE` moves rptr to 15 but `rbbm_status` stays `0x800005` (GPU busy) and no word
is written. Remaining difference to hakios (working): they authenticate the zap AFTER the core is
powered (their step 19, after step 18 power), we did it before CX power came up, so the zap shader
may never have actually run on the GPU. Patch 0114 moves the ladder to just after step 17 and adds
two hw_init registers (`0x8e04` rb_dbg_eco_cntl 0x04100000, `0x0534` rbbm_nc_mode_cntl 1).

**CI BLOCKED:** GitHub Actions is disabled on the repo (dispatch 422) - private-repo macOS minutes
exhausted. 0114 is committed and unbuilt until the repo goes public or the limit resets.

**THE COMMAND PROCESSOR WORKS (2026-11-25, Image AU `a9846e93...`, patch 0117).** The wedge was
`CP_SET_SECURE_MODE` itself: with the zap shader authenticated *before* the CP starts, sending it
made the CP wait for a shader that never ran on the GPU, and every later packet was swallowed but
never completed (rptr advances, `rbbm_status` stays busy). Skipping the command when `zap_loaded`
already ran early fixed it in one step:
```
step 20: the zap shader was authenticated before the CP started; not sending CP_SET_SECURE_MODE
step 21: ring words 9..12: CP_MEM_WRITE; rptr 13 of 13, status 0x1, cp fault 0, protect 0
step 21: the page reads 0x600dc0de: THE 3D CORE WRITES OUR MEMORY ON COMMAND
step 22: 1080x2400 picture, three solid fills + flushes; rptr 121 of 121, status 0x1
step 22: flush words 0xc0c0c0c 0xd0e0d0e (told 0xc0c0c0c, 0xd0e0d0e)
step 22: the picture is not what the core was told to draw
```
So the GPU executes command streams and writes our memory. Remaining: the 2D fill's pixel content
(the `pixels (b g r a): first … middle … last …` line says whether it is a format, pitch or
CCU/write-back issue). Also noted: the panel copy at the end calls `ml_io_map_wcomb(FB_PA,
FB_ROW*TARGET_H)` = ~10.4 MB, but the io submap is only 8 MB (`IO_MAP_SIZE`, osfmk/arm/io_map.c),
so that mapping must be avoided or chunked - the powered-point 17.5 MB panic is the same io-submap
ceiling, not a GPU fault.

**REFERENCE: `coreycusick/ios-guacamole`** (noted 2026-11-22) - an older-SoC port that
reports iOS 27 working; useful for userland/driver compatibility questions later.

**NEXT IDEAS (in order):** boot H for a clean UI session and verify touch/keys in SpringBoard;
try `cpus=8` (SMP only tested to 4); then GPU (ios-apollo patches 0107-0186 / ios-alioth
`redwood_adreno.c`), WiFi/BT (apollo 0126-0152), USB live log. Stage 4 destructive step is
DONE; returning to Android later needs only a recovery format-data or a fastboot ROM.

### >>> UPDATE 2026-11-22: TOUCH CONFIRMED WORKING ON THE PHONE (0096). USB gadget
###     deferred: QUSB2 PHY is fully powered down after ABL handoff <<<

**TOUCH (0096, Image A `fd1b8b25...`): CONFIRMED BY THE USER ON THE PHONE.** Probe passes
(`chip-id=56:52`), the event loop runs, and touching the screen produces streaming reports
with no `reject range` - i.e. the 15-bit decode + /8 scaling is correct. No photo was
captured because the touch log floods fbcon within seconds (that is itself evidence the
report path is busy). The driver side of the touch port is DONE; what remains for visible
touch behaviour is an iOS userland that consumes HID events (stage 4).

**USB live log (deferred at the user's request 2026-11-22):** `sweetusb=2` still kills the
session on alioth. Evidence this round:
- Image B (`e20df8db...`, kernel 0096 + `sweetusb=2`) reboots the phone; no USB device on
  the PC (`lsusb` has no 1209, no 02:00:5e:77:ee:01 link).
- The boot photo shows gadget_start DID run: `SWEET USB: ue0 192.168.7.2/24 up (err 0)`
  (printed by ud_if_create, before the reset), but **no `soft reset ... done/STUCK` line
  and none of the later stage prints** -> it dies in the DWC3 DCTL soft-reset
  write/poll. The loop is bounded (500 ms) and always prints, so the CPU never got to
  that print.
- Image C (`e566058f...`, quiet: `sweettouch=0 sweetkeys=0 sweetusb=1`) is stable and
  prints the PHY: **`SWEET USB: QUSB2 PLL_STATUS 0x00000000 PWR_CTRL1 0x00000000
  PORT_TUNE1 0x00000000 TEST1 0x00000000`** - the QUSB2 PHY is fully powered down /
  unclocked after ABL hands off (on sweet ABL left USB running, so the same code worked).
  => a real USB fix needs the full QUSB2 PHY init sequence (clocks/reset/PLL lock) before
  the DWC3 soft reset, not a one-line change. Not needed for kernel progress; parked.
- Clock-print caveat found while checking: on kona, `0x8c010` is **gcc_usb3_SEC_clkref_en**
  (secondary USB), not prim, and our `sleep`/`utmi` offsets (0xf014/0xf018) are shifted vs
  gcc-kona.c (sleep 0xf018, mock_utmi 0xf01c). The per-clock "(on/off)" lines in the USB
  probe are therefore not trustworthy; fix them when USB is picked up again.

**IMAGES BUILT THIS ROUND (all from kernel 0096, sha256 `b8875425...06768c`):**
- A `shim/out/shim-boot-alioth-A.img` `fd1b8b25...baec122` - touch verify (sweetusb=1)
- B `shim/out/shim-boot-alioth-B.img` `e20df8db...0e0627` - USB attempt (sweetusb=2)
- C `shim/out/shim-boot-alioth-C.img` `e566058f...60738801` - quiet USB/PHY probe

**NEXT:** stage 4 (iOS root into `userdata`) is the only step that unlocks visible touch,
SpringBoard and any GPU work. It is DESTRUCTIVE to Android user data and still needs the
user's explicit go-ahead for the concrete flash.

### >>> UPDATE 2026-11-21: 0096 cross-validated against a WORKING alioth port; community
###     code audit (touch + GPU). 0096 kernel/Image A are built; boot state unknown <<<

**0096 STATUS:** CI run **42211217252 SUCCESS** (macos-15) built
`0096-sweet-touch-focaltech-spi-15bit-coords.patch`; kernel installed
`xnu/out/kernel.development.sweet` sha256 `b8875425...06768c` (17222376 B) and **Image A
(0096) rebuilt** `shim/out/shim-boot-alioth-A.img` sha256 `fd1b8b25...baec122`
(17645568 B). A `fastboot boot` was issued at the end of the 2026-11-06 session;
the phone is NOT on adb/fastboot now, so the 0096 result is STILL UNOBSERVED. Check the
phone screen and re-boot before drawing any conclusion.

**INDEPENDENT CONFIRMATION of the 0096 decode (same phone, working touch):**
`MrMoxing/ios-alioth` (Redmi K40/POCO F3 = alioth; XNU-8796 too) drives this exact panel
from `src/hackios-xnu-kernel-main/xnu/files/bsd/dev/redwood_goodix.c` ("FocalTech"
section). Their code is hardware-verified: `docs/SESSION-HANDOFF.md` records
"real finger touch works 2026-10-22 23:30, `focaltech: finger 0 down/move ...` 240
reports/s, 0 bad", root cause of their earlier failure = TLMM tile base (we fixed the
same class of bug in 0084).
- report read: reg **0x01**, 62 bytes, FTS frame `[addr,0xA0,lenH,lenL,3 dummy,data,crc16]`,
  data at rx[7], status rx[3]&0xA0, CRC16 Kermit - IDENTICAL to our 0089/0094.
- chip id: `FOCALTECH_ID_H 0x56` + `FOCALTECH_ID_L_ALSO 0x52` for alioth - our 0091 is right.
- report layout (their `focaltech_report()`): `report[0]` gesture, `report[1]&0xF` count,
  6-byte records at `report[2+6i]`; event `t[0]>>6`, id `t[2]>>4`;
  `x = (t[0]&0xF)<<11 | t[1]<<3 | t[4]>>5`, `y = (t[2]&0xF)<<11 | t[3]<<3 | (t[4]&0x1C)>>2`
  - EXACTLY patch 0096 (15-bit, not the 16-bit focaltech_core layout). Report space
  `TOUCH_MAX_X 8640 / TOUCH_MAX_Y 19200` = DTS `focaltech,display-coords = <0 0 0x21c0 0x4b00>`
  (1080x2400 panel at 8x). So the /8 scaling to panel px in 0096 is right.
- they poll on IRQ like our 0094, track per-finger down state, and post UP for fingers
  missing from the report - same semantics we adopted.

**COMMUNITY CODE AUDIT (2026-11-21), most useful first:**
1. `MrMoxing/ios-alioth` - SAME DEVICE. Working GL/GPU path (docs/evidence/
   `2026-10-31-gpu-step20-passed.log`, `2026-10-31-gpu-step22-passed.log`,
   `2026-10-31-gpu-home-gl.png`, `gpu-live-springboard.png`), WiFi join + page load
   (2026-11-04 commits), APFS root with working /private/var. Driver set in
   `xnu/files/bsd/dev/redwood_*.c` (adreno, focaltech fw header, wifi, audio, haptic...).
   GPU: Adreno 650 via `redwood_adreno.c` (235794 B, the hardware-passing version).
   Their earlier CP_SQE_CNTL reset was NOT "starting the CP is fatal": the baseline was
   incomplete - adding `hwcg_table[49]`/`set_hwcg()` and `protect_table[39]`/
   `set_cp_protect()` fixed it (`docs/unixnu-fft-gpu-ufs.md` section 1 + step 20 pass).
   Boot args: `adreno_soc=a650 adreno=22` for the step ladder; `gpu=1` (= `adreno=21
   adreno_keep=1`) keeps the GPU and starts `RedwoodGPU` for the window server.
2. `aTechGeekDev/ios-apollo` (Mi 10T, SM8250 + A650) - a fork of **ios-sweet** like us,
   so its patches drop into our series with the same numbering base (`xnu/patches/0001-...
   0186`, and their 0167 is the same IORPC.kernelContent fix as our 0095). GPU stack:
   0107-0113 (zap/SCM/frame), 0114 CA bridge, 0169-0186 (Turnip accelerator, display
   copy, Metal options), plus `userland/mesa` (freedreno-darwin patch), `userland/metal`,
   `userland/metal2`, `userland/ca-bridge/sweet_gl_osmesa.c`. WiFi/BT/audio too
   (0126-0152). LOWEST-FRICTION GPU source for our tree.
3. `NWylynko/ios-flame` (Pixel 4, A640) - `phone/gpu`, `phone/metal`, `phone/metal2`,
   `phone/turnip`; `sweetmtl=2` Metal-on-Turnip.
4. `UniXNU/UniXNU` - generic ARM64: NativeAdreno / NativeMetal / AirNir, BSD-2-Clause.
   `MrMoxing/ios-alioth` has a per-item comparison in `docs/unixnu-fft-gpu-ufs.md`.

**NEXT (in order):** confirm phone state -> boot Image A (0096) -> expect
`selected FTS 0x5652, 1080x2400` and `first report mask=0x1 id0=249,1109`-style values with
NO `reject range`; then Image B (sweetusb=2) USB ladder; then GPU planning from (1)/(2).

### >>> UPDATE 2026-11-06 #3 (alioth, read first): 0096 BUILT by CI 42211217252
###     (success, 7m33s) and baked into Image A. Next action: user "go" ->
###     `fastboot boot shim/out/shim-boot-alioth-A.img` <<<

**WHAT THE 0094 BOOT PHOTO SHOWED (observation):** real, moving frames, e.g.
`01 00 01 00 f9 04 55 a0 30`, then `01 80 01 00 fb 04 4b 10 30` while the finger
moved; `gpio39 low #N`, `int0x8f` counting, probe `chip-id=56:52`, `flow0x91` ticking.
So the SE4 FIFO/IRQ path is correct. The only failure was our parser: it produced
`reject range id=0 x=2496 y=11090` from that frame.

**ROOT CAUSE (confirmed against vendor source, not a guess):** alioth uses the
`focaltech_spi` driver (`compatible = "focaltech,fts"`, Lineage
`drivers/input/touchscreen/focaltech_spi/`), not the older `focaltech_core.c` whose
16-bit split + `*10/16` patches 0091..0095 carried. `focaltech_spi` decodes **15-bit**
coordinates and reports them in the DTS range
`focaltech,display-coords = <0 0 0x21c0 0x4b00>` = **8640 x 19200** = exactly 8x the
1080 x 2400 panel. Same layout independently confirmed by `MrMoxing/ios-alioth`'s
`redwood_goodix.c` (same phone, `TOUCH_MAX_X 8640`).
- `x = (p[0]&0xF)<<11 | p[1]<<3 | (p[4]&0xE0)>>5`, `y = (p[2]&0xF)<<11 | p[3]<<3 | (p[4]&0x1C)>>2`
- `record[0]` bits 7..6 = event, `record[2]` bits 7..4 = finger id, `record[4]` bits 1..0 = pressure.
- The 0094 frame decodes to x=1996 y=8872 -> **249,1109 px**, i.e. inside the panel.

**PATCH 0096 (`xnu/patches/0096-sweet-touch-focaltech-spi-15bit-coords.patch`, 97 lines):**
replaces the 16-bit split and `*10/16` with the 15-bit `focaltech_spi` decode and
`raw * 1080/8640` (raw * 2400/19200) scaling; adds `TOUCH_RAW_MAX_X/Y` and
`TOUCH_PANEL_W/H`; renames the diagnostic strings `FT3698` -> `FTS 0x5652`.
Generated from the authoritative 0094 CI buildtree (`gh run download 42177798541`,
`bsd/dev/alioth_touch.c` sha256 `2aec81d16d46f48cdca9e0ff063fab1c5230c13848fc2dcd56a54d063019f0f6`).
Validation: `git apply --check` OK, forward byte-exact to the edited tree, reverse
byte-exact to the 0094 original, and `xnu-cc.py` (Xcode 16 command line from
`/tmp/opencode/ci42177798541.log`) reported **0 of 1 files failed**.

**NEXT:** (1) this section is committed+pushed to `fork/main`; (2) ask the user for
exactly **one** manual CI run (`gh workflow run xnu.yml -R nurako/ios-sweet`); if it
fails, stop and report the log (standing rule: no retry). (3) On success download
`xnu-kernel`, verify `FTS 0x5652` + `TOUCH_RAW_MAX` markers, install to
`xnu/out/kernel.development.sweet`, rebuild Image A, then **notify + wait for "go"**
before `fastboot boot`.

**CI RUN 42208757059 (commit 94fa598) = FAILED, BUT NOT OUR CODE.** The single
user-approved run was queued ~14 min, then the build job failed after 15m1s with
`The job was not acquired by Runner of type hosted even after multiple attempts`
(annotation: "Due to capacity constraints, jobs targeting macOS arm64 runners may
experience longer queue times"). **No step ever ran and there is no log**
(`gh run view --log` -> "log not found"; `--log-failed` empty). Per the standing rule
this was not retried at the time.

**CI RUN 42211217252 (commit dd9c66d) = SUCCESS (7m33s, single user-approved retry).**
- `Skipping patch .../patches/[0-9]{4}-` matches: **0**; log shows 0094, 0095 and
  **0096 applied** (`Applying patch: .../0096-sweet-touch-focaltech-spi-15bit-coords.patch`).
- Buildtree `xnu/bsd/dev/alioth_touch.c` (sha256
  `9f8a65693941559cb7ba672101aa7b06255a943b6fce8557262431d7b19e6485`) is **byte-identical**
  to the locally validated 0096 tree -> exactly the code we intended was compiled.
- `xnu-kernel` artifact **sha256 `b8875425773444b4b71936f9c37ce2e35b20f0c6236445eaf26786548d06768c`**,
  installed as `xnu/out/kernel.development.sweet` (0094 kept at `/tmp/opencode/kernel-0094.sweet`).
  Markers: `FTS 0x5652` (2), `evt n=`, `stuck err=`, `first report`, `flow0x91`;
  old `FT3698` count **0**.
- **IMAGE A (0096) rebuilt**: `shim/out/shim-boot-alioth-A.img`, 17645568 B,
  **sha256 `fd1b8b256e64e2fe05c2d94a6da66b416b856f20350cbbf4d1dce48f6baec122`**;
  payload `shim/out/payload-A.bin` sha256 `17fbcc0e5117e7768b63d54a53ab0e147a9df896694e04415af8992380d8004a`,
  byte-identical to the boot image's ramdisk; cmdline exactly
  `debug=0xc serial=3 cpus=1 keepsyms=1 rd=ufsroot0 sweettouch=1 sweettouchdelay=0 sweetkeys=1 sweetusb=1`
  (0 hits for `sweetusb=2`); image contains `selected FTS 0x5652` and no `FT3698`.

**NEXT: notify user and wait for "go"**, then `adb reboot bootloader` -> `fastboot boot
shim/out/shim-boot-alioth-A.img`. Expected photo: probe `chip-id=56:52`, `selected FTS 0x5652`,
`gpio39 low #N`, moving `int0x8f`, frames such as `01 00 01 00 f9 04 55 a0 30`, and
**`first report mask=0x1 id0=249,1109`** (subsequent frames ~251,1099 -> 253,1081 -> 255,1066
as the finger moves). No `reject range`. If `stuck err=`/`IC unresponsive` appears, the
frames are not decoding as expected and we investigate SPI timing/idle keepalive.

### >>> UPDATE 2026-11-06 #2 (alioth): macos-15 + 0095 WORKED - run
###     42177798541 SUCCESS (7m49s, Xcode 16.0/iig 16), kernel has all 0094 markers,
###     Image A rebuilt + booted (real touch frames) - superseded by #3 above <<<

**CI RUN 42177798541 = SUCCESS** (commits 00f572c; single user-approved run).
- Ran on `macos-15`, Xcode **16.0 (16A242d)**, `iig` from `/Applications/Xcode_16.app`.
  So patch 0095 was genuinely exercised (Xcode 16 iig was the blocker) and the rest of
  the tree compiles under Xcode 16 clang/SDK on the first try - no further source fixes.
- `Skipping patch .../patches/[0-9]{4}-` matches: **0**; log shows
  `Applying patch: .../0094-...patch` then `.../0095-...patch`.
- `xnu-kernel` artifact downloaded to `/tmp/opencode/k0094/`; installed as
  `xnu/out/kernel.development.sweet`, **sha256 `31c32d05cb403542c1155cc7c7abf6171e9b7d3ffd91873867d744932d698ee8`**
  (was 0093 `71d9f395...`). Markers present: `evt n=`, `evt cont:`, `gpio39 low #`,
  `stuck err=`, `IC unresponsive`, `framechg`, `first report`, `flow0x91`;
  0093-only `fts reg 0 status=` count 0.
- **IMAGE A (0094) rebuilt**: `shim/out/shim-boot-alioth-A.img`, 17645568 B,
  **sha256 `d2c16816378174671a2c2654dadd1839e23de9cfdd5109ed38fa8c6bc82815d7`**.
  Pipeline: `mkadt.py shim/out/alioth.adt --board alioth --highmem` (10104 B) ->
  `mkpayload.py xnu/out/kernel.development.sweet ... shim/out/payload-A.bin --cmdline "$CMD"`
  -> `BOARD=alioth CC=clang OBJCOPY=llvm-objcopy NM=llvm-nm READELF=llvm-readelf ./build.sh`.
  Verified: unpacked ramdisk `cmp`s identical to `payload-A.bin`; cmdline string
  `debug=0xc serial=3 cpus=1 keepsyms=1 rd=ufsroot0 sweettouch=1 sweettouchdelay=0 sweetkeys=1 sweetusb=1`
  (0 hits for `sweetusb=2`); 0094 marker strings present in the image.

**NEXT (in order): NOTIFY USER + WAIT for "go"** -> boot
`shim/out/shim-boot-alioth-A.img` -> read the photo per the 0094 expectation matrix
(below / previous section): expect `gpio39 low #N` on touch, `int0x8f` moving,
`evt n=1:` with real bytes, `first report mask=0x1 id0=x,y`.

## GPU acceleration references found 2026-11-06 (for after touch/USB)

Researched per user request; all are XNU-on-Android ports with published source.
Ranked by usefulness to alioth (SM8250-AC, Adreno 650, our same ios-sweet base):

1. **`aTechGeekDev/ios-apollo`** (Mi 10T, SM8250 + Adreno 650) - **best match**.
   Kernel patches `xnu/patches/0096..0186-apollo-gpu*`; `userland/mesa/` with
   `patches/0001-freedreno-darwin.patch`, `sweet-drm/sweet_drm.c` (DRM shim),
   `ca-bridge/sweet_gl_osmesa.c` (inject OpenGL ES into backboardd),
   `userland/metal/` (HakiosMetal, a6xx + PM4), `userland/metal2/` (metal2vulkan +
   Turnip), `tools/pull-gpu-fw.sh` (a650 firmware/PM4 tables). Boot args:
   `sweetgpu=22 sweetgpukeep=1`, `sweetgpulevel=N`,
   `sweetinject=/usr/local/lib/libsweet-ca.dylib:backboardd`, `sweetgl=0`.
2. **`MrMoxing/ios-alioth`** (Redmi K40/POCO F3 = **alioth itself**) - same device.
   `xnu/files/bsd/dev/redwood_adreno.c` (A650 via `adreno_soc=a650`; steps 1-19 pass,
   step 20 hung as of 2026-10-23), `redwood_input.c`/`rwtouch.c` (touch replay),
   `RedwoodGPU.cpp`, Mesa freedreno + AIR, `docs/PROJECT-MAP.md`,
   `docs/SESSION-HANDOFF.md`. Their `gpu=1` switch is buggy - use
   `adreno=21 adreno_skip=0 adreno_keep=1`. It also confirms our FTS layout.
3. **`NWylynko/ios-flame`** (SM8150 + Adreno 640) - `phone/gpu/gpu.c`,
   `phone/metal/`, `phone/metal2/`, `phone/turnip/`, GPU patches 0095-0122;
   `sweetmtl=2` = Metal-on-Turnip. Older SoC/GPU, but the metal2vulkan glue is
   board-independent.
4. **`UniXNU/UniXNU`** (general non-Apple ARM64 iOS/macOS boot stack) -
   NativeAdreno / NativeMetal / AirNir, BSD-2-Clause-Patent, reusable patches.
5. **`FFT-infra/UniXNU-alioth`** (Redmi K40 = **alioth**, same SM8250-AC) - the most
   advanced GPU state on this exact board (user-provided 2026-11-22). UEFI + xnuloader,
   donor iPad7,1 iPadOS 17.7.11. **Staged Metal accelerator works**: Adreno650 driver +
   AdrenoMetal/Turnip render the desktop and the J120 wallpaper
   (`SUPER sw=8/8/0 own=1`, `PANEL 916`, `GPUCLI clients=8`); widgets absent, no WiFi.
   Reusable: `drivers/Adreno650`, `drivers/AdrenoMetal` (NativeTurnipSwapTest,
   `scripts/metallib.py`), `package/GpuFirmwareA650.c`, `GpuPowerBoard.h`, `GpuProbe.cpp`,
   `scripts/build-adreno*-plugin.py`, and `docs/evidence/*` with the A650 bring-up order
   (GMEM colour-order test, SMMU slot, presentation fixes, GPU freq poll issue,
   stale-Metal addon). `porting.toml` is their verified-status source.

Two viable render paths: kernel Adreno driver + Mesa freedreno (OpenGL ES) feeding
CoreAnimation, or metal2vulkan + Turnip for Metal. Software framebuffer fallback
currently used is MiniIOMobileFramebuffer. Nothing GPU-related has been ported yet;
touch is the gate.

### >>> UPDATE 2026-11-06 (alioth): CI RUN 42175366402 CANCELLED IN 1 s by GitHub
###     ("configuration 'macos-14-arm64-us-default' is not supported") - macOS 14
###     runner images were RETIRED 2026-11-02; fix = macos-15 + patch 0095
###     (IORPC.kernelContent for Xcode 16 iig) - superseded by 2026-11-06 #2 above <<<

**WHAT FAILED (observation, not our code):** `gh run view 42175366402` shows the single
build job `cancelled` after 1 s with annotation
`The configuration 'macos-14-arm64-us-default' is not supported`. No step ran, no log.
`actions/runner-images` README (fetched 2026-11-06): *"All macOS 14 images retired from
GitHub Actions on November 2, 2026"* (issue #15226). The last good build (42042781115,
2026-11-05) ran on `Image: macos-14-arm64` with **Xcode 15.0.1 / iig DriverKit-286**;
that image is now gone. Repo is public; GitHub status was operational (not an outage).
Per the standing rule ("if CI fails this run, stop attempting") this was NOT retried.

**FIX 1 - patch 0095 (`0095-xnu-iorpc-kernel-content-field.patch`):** Xcode 16's iig
generates `.iig.cpp` code that stores/loads `IORPC.kernelContent` (a fast-path message
pointer added to the struct in newer xnu). xnu-8796's `struct IORPC` has only
message/reply/sendSize/replySize, so every generated DriverKit file fails to compile.
Upstream xnu main has exactly `IORPCMessage * kernelContent;` guarded by `#ifdef KERNEL`;
0095 adds those three lines to BOTH byte-identical copies (`iokit/IOKit/IORPC.h` and
`iokit/DriverKit/IORPC.h`). Purely additive; we use no DriverKit RPC runtime.
VALIDATED LOCALLY: an Xcode-15-generated `OSObject.iig.cpp` with a `.kernelContent`
access fails `xnu-cc.py` with `error: no member named 'kernelContent' in 'IORPC'`
(control), and passes 0 of 1 failed after applying 0095 to the source headers and the
buildtree's `EXPORT_HDRS/iokit/{IOKit,DriverKit}/IORPC.h`. Patch itself: generated from
the 0093 buildtree headers, `git apply --check` OK, forward and reverse byte-exact.

**FIX 2 - workflow runner:** `runs-on: macos-14` -> `macos-15` (arm64, same
architecture as the last working macos-14-arm64 image). The Deps step already selects
the OLDEST installed Xcode (`sort -V | head -1`), which on macos-15 is Xcode 16.0.
The KDK is 13.5 downloaded from dortania's KDKSupportPkg, independent of Xcode.
RISK (guess): this is the first build with Xcode 16 clang/SDK; only the iig incompat was
known from the earlier notes. If other Xcode-16 errors appear, read the log before
changing anything else.

**NEXT (original plan, superseded by 2026-11-06 #2):** commit+push -> ask user -> one
`gh workflow run xnu.yml` -> verify 0094 markers (`evt n=`, `evt cont:`, `gpio39 low #`)
AND that 0095 is in the build log/artifact -> rebuild Image A -> ask user -> boot -> touch.

### >>> UPDATE 2026-11-05 (alioth, read first): runner capacity is back, but CI built a
###     0092 kernel because `git apply` silently skipped patch 0093; patch regenerated
###     from the CI buildtree + a "reject skipped patches" guard added to the workflow <<<

### >>> UPDATE 2026-11-05 #2 (alioth, read first): 0093 BOOT - FW IS ALIVE AND SEES
###     TOUCHES (int0x8f counts, IRQ toggles), but polling the event buffer mid-update
###     returns status 0xc1; 0094 = IRQ-gated vendor-exact reads (reg 0x01) <<<

**BOOT of the 0093 kernel (2026-11-05, Image A sha 4ecca7bbe8e140f2, user photo):**
- `flow0x91=0x52 over 400ms ticking` -> FW main loop is ALIVE (vendor ESD test passes).
- `power0xa5=0` -> work mode.
- `int0x8f 0 -> 1 -> 2 -> 5` -> **the IC's interrupt counter counts events**. This is the
  first time the FW has ever shown that it sees input.
- `gpio39 low (irq asserted)` ... `gpio39 high (irq released)` -> IRQ asserts and reading
  the bus releases it; the line is not stuck.
- `frame0 n=0 buf0=00: 00 00 10 23 00 0a 00 00 00 02 00 00 00 3e 12 00` (reg-0 read,
  0092/0093 layout - idle register content, no event) then:
  `fts reg 0 status=0xc1 hdr=c1c1c1c1` + a 16-byte `c1` frame -> reads started coming
  back as ALL 0xc1, i.e. the status byte fails the vendor check `rx[3] & 0xa0`.
- No `first frame`/`framechg`/`first report` were printed: the event buffer never
  produced a point frame.

**INTERPRETATION (observation vs guess):** observed - FW ticks, 0x8f increments, IRQ
toggles. Guess (best supported): `0xc1` is the IC's "busy / not ready" answer because we
poll the event buffer every 10ms regardless of IRQ, while the vendor only ever reads
inside its IRQ handler. Also observed: we were reading register 0x00 (WORKMODE area) for
the frame, while the vendor's `fts_read_touchdata()` writes `buf[0] = 0x01` itself and
reads register **0x01**. Register 0 was never the vendor's frame read.

**PATCH 0094 (`0094-sweet-touch-irq-gated-vendor-frame.patch`):**
- **Vendor-exact frame read**: `buf[0] = 0x01; touch_read(0x01, buf + 1, 62)`.
- **IRQ-gated reads**: read only while GPIO39 is low, while a finger is down (to catch
  the release), plus a 1s keepalive so a dead IRQ cannot silence the driver. First five
  low/high transitions printed (`gpio39 low #N` / `gpio39 high #N`).
- **Full event dump**: when 0x8f moves, the next successful read dumps all 63 bytes on
  two lines (`evt n=.. int=..:` + `evt cont:`), first 3 times - an event can be
  anywhere in the buffer, the old 16-byte dumps could miss it.
- **Throttled status dumps** (first 3 + every 1000th) so a 0xc1 repetition does not
  flood fbcon; 0x91 sampled every 500ms, 0x8f every 50ms (first 5 changes each).
- **Liveness fallback**: after 10 consecutive read failures, re-read chip-id (0xA3/0x9F)
  + 0x91 and print `stuck err=.. id=.. flow=..`; if the IC no longer identifies, apply
  the vendor ESD remedy once (`IC unresponsive; ESD reset`).
- Handshake makes `sweettouchirq` irrelevant for correctness (the IRQ gate is always on).
- VALIDATION: patch generated from run 42042781115's buildtree file (authoritative 0093
  base), `git apply --check` OK, forward byte-exact, reverse byte-exact, xnu-cc 0 of 1
  failed against the 42042781115 log.
- **CI: NOT built yet** - the 2026-11-06 attempt was cancelled by GitHub (macOS 14
  runners retired); see the 2026-11-06 section at the top for patch 0095 + macos-15.

**NEXT:** CI -> verify 0094 markers (`evt n=`, `evt cont:`, `gpio39 low #`, `stuck err=`,
`IC unresponsive`) -> rebuild Image A -> ask user -> boot -> touch. Expected if the
busy-status theory is right: `gpio39 low` at touch, `int0x8f` moves, `evt n=1:` dump
with real bytes, `first report mask=0x1 id0=x,y`. If `stuck err=`/`IC unresponsive`
appears instead, the IC is dying under our reads and the next step is SPI timing/CS.


### >>> UPDATE 2026-10-27 #3 (alioth, read first): 0092 boot = idle flood GONE, frame0
###     shows WORKMODE=00 + static idle bytes, irq asserted; 0093 = heartbeats+change-trk <<<

**BOOT of the 0092 kernel (2026-10-27, Image A sha 398a357237f9bd89, user photo):**
- Everything 0092 targeted worked mechanically: **ZERO `report err` lines** (idle frames
  now succeed as clean releases), `frame0` + `gpio39 low` one-shots fired.
- `ALIOTH TOUCH: frame0 n=0 buf0=00: 00 00 10 23 00 0a 00 00 00 02 00 00 00 3e 12 00`
  (hex OCR-fuzzy) - first successful read ever: **buf0 = reg0 WORKMODE = 0x00 = work
  mode**, so the dropped `buf[0]&0x70` check would NOT have rejected this frame anyway
  (chip is in work mode). Raw bytes at mem[0..15] look like register content, not a
  framed event; n = buf[2]&0xF = 0 (buf[2]=0x10 low nibble 0). Vendor with this data
  would also parse point_num=0.
- `ALIOTH TOUCH: gpio39 low (irq asserted)` - printed on the FIRST loop iteration:
  panel IRQ line (active-low, our pull-up) reads LOW from boot = chip asserting.
- **Touch produced no visible change** - BUT epistemic caveat: 0092's `first frame`
  one-shot needs n>0 AND fires only once; if the buffer updated with n staying 0 (or
  any bytes changed) nothing would print. Silent by construction - that's what 0093
  fixes.
- All reads succeed (no status/crc/spi prints, no report err) => every poll returned a
  valid-CRC frame with n=0 the whole session.
- Power re-verified against live.dts ground truth: focaltech `vdd-supply` phandle ->
  **ldoc10 (pm8150a_l10)**, `vcc_i2c-supply` -> **ldoc1 (pm8150a_l1)** - exactly the
  two rails we enable. reset-gpio 33 / irq-gpio 39 confirmed. No missing rail.

**OPEN QUESTION:** FW answers SPI (id + CRC frames), sits in work mode, asserts IRQ -
but the event area never showed a finger-down frame. Is the FW's main loop alive?
Does it ever rewrite the buffer? Does it count events? 0093 answers with vendor-sourced
signals.

**PATCH 0093 (`0093-sweet-touch-flow-heartbeat-framechg.patch`, commit 7f9c053):**
- **frame change-tracking**: memcmp each read vs previous 63B, print first 3 changes
  (`framechg n=..: <bytes>`) - shows whether/when the FW rewrites the event area.
- **Vendor ESD liveness**: reg 0x91 FLOW_WORK_CNT sampled over 400ms at probe; STATIC
  = hung FW per focaltech_esdcheck.c `get_flow_cnt` -> apply the vendor's own remedy
  (panel reset via GPIO33, 300ms) and re-test; both phases printed.
  `flow0x91=.. over 400ms ticking|STATIC`.
- **Loop heartbeats**: 0x91 (FW main loop alive) + 0x8F INT_CNT (event counter = does
  the FW SEE touches), first 3 changes of each printed. Interpretation matrix:
  - 0x91 static everywhere -> FW hung (even after remedy reset) -> deeper FW problem.
  - 0x91 ticks, 0x8F never moves during touch -> FW alive but not SENSING (scan/
    sensing problem: FW init or hardware).
  - 0x8F moves but frame0/framechg never shows events -> event buffer address or
    protocol wrong -> re-examine read path.
- gpio39 prints assertion AND release (`gpio39 high (irq released)`) - if reading the
  buffer never releases INT, we're reading the wrong address or need an ACK.
- `power0xa5=` snapshot (sleep would be 0x03).
- VALIDATION: pre-0093 reconstructed by reverse-applying the exact 0093 edits
  (ci-buildtree file is NOT in git - `git show HEAD:` failed; reconstruct method is
  the reliable one), round-trip byte-exact, xnu-cc -> 0 of 1 failed (memcmp OK).
- **CI capacity outage resolved 2026-11-05; run 42041034521 SUCCEEDED in ~8 min - but the
  kernel did NOT contain 0093.** Root cause found in the run log:
  `[warning] Skipping patch .../0093-sweet-touch-flow-heartbeat-framechg.patch
  (already upstream, previously applied, or malformed): error: patch failed:
  bsd/dev/alioth_touch.c:735 ... patch does not apply`. build.sh applies patches with
  `git apply` (ZERO fuzz) and **only warns on failure**, so the job compiled the 0092
  driver and reported success (kernel sha `3473590a0d0776b8`, markers absent ->
  post-CI verifier correctly refused to install it; Image A untouched at 0092
  `398a3572`).
  - Why: 0093's hunk contexts came from a reverse-applied reconstruction of the 0092
    file which was off by one line in the gpio39/loop hunk (`patch` applied it with
    fuzz 2, `git apply` refuses). The 0092-state reconstruction method is therefore
    UNRELIABLE for patch generation - see the fixed method below.
- **FIX (2026-11-05):** downloaded this run's `xnu-buildtree` artifact, extracted the
  exact `xnu/bsd/dev/alioth_touch.c` the runner produced from patches 0001-0092, and
  regenerated `0093-sweet-touch-flow-heartbeat-framechg.patch` as a diff FROM that file
  TO our local 0093 file. Verified: `git apply --check` OK, forward result byte-identical
  to our 0093 source, reverse byte-identical to the CI 0092 base, xnu-cc 0 of 1 failed.
  **New rule: generate every new patch from the previous run's buildtree file (the
  authoritative base), never from a reverse-applied reconstruction** - and always
  validate with `git apply --check`, not just `patch`.
- **Workflow hardened:** Build step now tees to `build.log` (with `pipefail`) and a new
  step "Reject silently skipped patches" fails the job if `Skipping patch` appears, so
  a mis-contexted patch can never again yield a green build with an old kernel.
- USER INSTRUCTION 2026-10-28 stands: no automatic re-triggering of CI. The next
  `gh workflow run` happens only after the user says so.
- **Run 42042781115 (2026-11-05, user approved one manual run): BUILD SUCCEEDED, patch
  0093 APPLIED.** Verified from the run's buildtree artifact: `xnu/bsd/dev/alioth_touch.c`
  sha `5ee0522ce4677d78` is byte-identical to our local source and contains all six 0093
  markers. The job still shows `failure`, but ONLY because the new guard step matched
  blacktop's own dxb patches (`TrustCache.patch`, `iobuffermemd_monterey.patch`,
  `skywalk_sonoma.patch`, `syntax_checker_sonoma.patch`), which legitimately do not
  apply to macOS 13.5; zero of OUR numbered patches skipped.
  - Guard narrowed to `Skipping patch .*/patches/[0-9]{4}-` (our patches only).
  - **Kernel is valid and was used**: `xnu-kernel` artifact,
    sha256 `71d9f395a824c2605137c38d7b0726979a0aeda827cf8e5bcc7bff569582e6aa`
    (markers verified: framechg, flow0x91(+after reset), int0x8f, gpio39 high,
    power0xa5, vendor ESD remedy, frame0, first report).
  - **Image A (0093) rebuilt and verified**: `shim/out/shim-boot-alioth-A.img`,
    17678336 B, sha256 `4ecca7bbe8e140f2...`; cmdline unchanged
    (`... sweettouch=1 sweettouchdelay=0 sweetkeys=1 sweetusb=1`), no `sweetusb=2`.

**NEXT (in order): NOTIFY USER + WAIT for "go"** -> boot
`fastboot boot shim/out/shim-boot-alioth-A.img` -> read the photo per the interpretation
matrix above (flow0x91 STATIC vs ticking; int0x8f movement; framechg; gpio39 high;
power0xa5). Then: Image B (sweetusb=2, 0085 ladder) still UNBOOTED - after touch.
Stage 4 (iOS root flash) still ON HOLD pending explicit user confirmation.

### >>> UPDATE 2026-10-27 #2 (alioth, read first): 0091 boot = probe PASSES, event loop
###     rejects everything pre-dump; vendor buf[0] is a CONSTANT; 0092 = dumps+reasons <<<

**BOOT of the 0091 kernel (2026-10-27, Image A sha 283730afb92a4d1f, user photo):**
- `packing tx=0x7f8fe/0xffefe` OK, `probe err=0/0 chip-id=56:52` OK, and
  **`selected FTS FT3698, 1080x2400, poll=10ms irq-hint=0`** printed - 0091's chip-id
  accept worked and the event loop started (first time ever).
- But then a constant `report err=5 irq=0x4c000001` flood (~1 line/sec = 100 errors at
  the 10ms poll) and **NO `first frame` dump even while touching the screen**; no
  `fts reg ... status=/crc=`, no `spi irq/timeout` lines either.
- DIAGNOSIS (code paths, not guesswork): touch_spi/touch_read print on every failure
  path and none appeared => reads SUCCEED; the parse rejects BEFORE its dump point
  (dump was gated behind the header check and `n &&`), i.e. either
  `(buf[0] & 0x70) || n > 10` or n==0 with the old `active(1) != n(0)` idle reject.
- Buttons fine, session stable, usual benign root-wait below.

**VENDOR RE-FETCH THIS SESSION (Lineage android_kernel_xiaomi_sm8250 lineage-20,
local copies at /tmp/opencode/vendor - tmp-cleaned daily):**
- `fts_read_touchdata()`: `buf[0] = 0x01` is set **BY HAND**, then
  `fts_read(buf, 1, buf+1, size-1)` reads reg **0x01** into buf[1..]. The vendor never
  reads reg 0 and never validates buf[0] - so the sweet-ported `buf[0] & 0x70` check
  (reg 0 = `FTS_REG_WORKMODE`, factory=0x40) had **no vendor counterpart**.
- Frame rejections vendor-side are only: `point_num > max_touch_number`, the all-0xFF
  buffer case, `EVENT_DOWN && point_num==0`, `touch_point==0`. There is **no
  active-vs-point_num comparison**; the loop is `i < max_touch_num` with
  `pointid >= FTS_MAX_ID(0x0A)` break - same sentinel we use.
- Vendor is **IRQ-driven** (reads only in the irq handler) => it never parses idle
  frames; our poll hits idle zeros => old `active != n` => the 1/sec error flood.
- Coordinate decode re-verified byte-exact: `FTS_TOUCH_X_H_POS=3, X_L=4, PRE=7,
  Y_H=5, Y_L=6, EVENT=3, ID=5, POINT_NUM=2, ONE_TCH_LEN=6, MAX_ID=0x0A`;
  x = (buf[3+6i]&0xF)<<12 | buf[4+6i]<<4 | (buf[7+6i]>>4), then *10/16 - **0091's
  decode is correct**; EVENT_DOWN = flag 0 or 2, UP = 1.
- Vendor probe: power -> `fts_reset_proc(200)` (GPIO33 low 1ms high) -> chip-id. We
  already do the reset pulse (low 2ms, high, 300ms) before probes - matches.

**PATCH 0092 (`0092-sweet-touch-frame-dumps-reject-reasons.patch`, commit 76fa2a6):**
- `frame0 n=%u buf0=%02x: <16B>` on the FIRST successful read (before any validation -
  shows WORKMODE byte + raw idle content), `first frame n=%u:` moved before validation
  too (fires on first n>0 read).
- Every reject path prints a ONE-SHOT reason with values: `reject n=.. buf0=..`,
  `duplicate id=..`, `event=3 id=..`, `range id=.. x=.. y=..`, `count active=.. n=..`.
- `buf[0] & 0x70` check DROPPED (no vendor counterpart); n==0 -> clean release
  (kills the idle flood; vendor's IRQ model never sees idle frames).
- One-shot `ALIOTH TOUCH: gpio39 low (irq asserted)` - GPIO39 is the panel IRQ line
  (active low); independent evidence of whether the FW signals touches at all.
- VALIDATION: pre-0092 snapshot in /tmp/opencode/pre0092, patch round-trips byte-exact
  both ways, xnu-cc vs ci40360955917.log -> 0 of 1 failed.
- **CI: runs 40527677128 + 40530283284 CANCELLED (runner capacity, "job was not
  acquired by Runner of type hosted" - not code); retry loop succeeded: run
  40535675620 (2026-10-27, SUCCESS)** -> kernel sha256 `db7cb4f890d31aee...`,
  downloaded kernel verified to contain `frame0`/`reject`/`gpio39`/`first frame`/
  `first report` strings BEFORE installing to xnu/out/.
- **Image A (0092) rebuilt and verified**: `shim/out/shim-boot-alioth-A.img`,
  17661952 B, sha256 `398a357237f9bd89...`; strings-verified cmdline (unchanged,
  `... sweettouch=1 sweettouchdelay=0 sweetkeys=1 sweetusb=1`, no `sweetusb=2`) and
  the new markers.

**REFERENCE (user-provided 2026-10-27): https://github.com/UniXNU/UniXNU** - 1.1k-star
project running iOS/macOS on non-Apple ARM64 via UEFI (OpenCore-like loader + device
repos: UniXNU-sm8550-common, UniXNU-sheng = Xiaomi Pad 6S Pro, uefi-sheng). Notable:
**Adreno740 + AdrenoMetal GPU acceleration driver on sheng** (docs unixnu.com/drivers/
adreno740), reusable `drivers/`, `kits/`, `profiles/`, `devices.toml` component
catalog. Different boot model than ours (UEFI package vs our fastboot/shim), but the
driver components, GPU work and porting docs are worth mining - especially once touch
works and GPU/display become the next wall. Not explored yet.

**NEXT (in order):** Image A (0092) built + verified (see above), user has given "go".
Boot: `adb devices` -> `adb reboot bootloader` -> `fastboot devices` -> `fastboot boot
shim/out/shim-boot-alioth-A.img`. Read the photo for: `frame0 n=.. buf0=..: <bytes>`
(idle content: zeros? 0xff? workmode bits?); touch -> `first frame n=N: <bytes>` + `first report mask=.. id0=x,y` OR a
`reject <reason>` line (tells exactly which check fails with values); `gpio39 low`
prints if the panel IRQ ever asserts. Combinations:
- frame0 all 0xff + reject n=15 -> FW returns empty buffer (no events generated).
- frame0 zeros, no first frame, no gpio39 -> FW alive but not scanning/reporting.
- gpio39 low but no first frame -> IRQ fires but frame content wrong -> dump decodes it.
Then: Image B (sweetusb=2, 0085 ladder) still UNBOOTED - after touch. Stage 4 (iOS root
flash) still ON HOLD pending explicit user confirmation.

### >>> UPDATE 2026-10-27 (alioth, read first): SPI WORKS - chip answers 0x56:0x52 (which
###     IS the vendor's id); 0090 validated on hardware; patch 0091 = accept id + 16-bit events <<<

**BOOT of the 0090 kernel (2026-10-27, Image A sha 5d311409a111d7c8, cmdline
`... sweettouch=1 sweettouchdelay=0 sweetkeys=1 sweetusb=1`, user photo) - THE SPI NOW
WORKS END TO END:**
- `ALIOTH TOUCH: packing tx=0x7f8fe/0xffefe rx=0x7f8fe/0xffefe gran=0` - 0090's MSB-first
  packing landed and read back correct (the mismatch guard did not trip).
- `ALIOTH TOUCH: probe err=0/0 chip-id=56:52 irq=0x4c000001` - BOTH 0xa3/0x9f reads
  passed status + CRC16 ON THE FIRST ATTEMPT (zero `fts reg ... status=` retry lines on
  screen). A valid CRC over the data byte proves the byte is exactly what the IC sent:
  **hardware reg 0xa3 = 0x56, reg 0x9f = 0x52.**
- It then stopped at `FT3698 not confirmed (chip-id=0x56:0x52 dead=0)` - only because our
  driver demanded 0x54:0x52, a 0083-era constant with no source behind it.
- Buttons healthy in the same session (`ALIOTH KEYS: arb=0x50010000 apids=512 ...`);
  session stable; usual benign root-wait (`hfs_mountfs error=22`, errno 19) below.

**0x56:0x52 IS THE VENDOR'S EXPECTED ID (ground truth):** Lineage
`focaltech_3658u/focaltech_common.h` `FTS_CHIP_TYPE_MAPPING` - the ONLY entry for this
panel: `{0x88, 0x56, 0x52, 0x00, 0x00, 0x00, 0x00, 0x56, 0xB2}` over
`struct ft_chip_t { u64 type; u8 chip_idh; u8 chip_idl; u8 rom_idh; rom_idl; pb_idh;
pb_idl; bl_idh; bl_idl; }` => type 0x88, **chip_idh 0x56, chip_idl 0x52**, rom/pb
00:00, bl 0x56:0xb2. `fts_get_chip_types()` matches id_h/id_l against exactly this.
Our read is correct; the expectation was wrong.

**EVENT LAYOUT (also verified against vendor this session, fixed in 0091):** vendor
`fts_read_touchdata()` puts reg-0x01 data at buf[1..], so with OUR reg-0 read both
buffers are index-identical for k>=1 and the macros apply directly:
- count `FTS_TOUCH_POINT_NUM=2` (buf[2]&0x0F, we had it), records at `3+6i`,
  `FTS_TOUCH_EVENT_POS=3`, `FTS_TOUCH_ID_POS=5` (we had those) - but **coordinates are
  16-bit split**: x = `(buf[3]&0xF)<<12 | buf[4]<<4 | (buf[7]>>4)`, y likewise with
  buf[5]/buf[6]/buf[7]&0xF, then `x*10/16` ("fw report 16x, dts report 10x"). Our old
  12-bit decode put x_h at bits 8..11 and ignored byte 7 => ~10x-too-small coordinates
  that STILL passed the <=1079/<=2399 range check (silent wrongness).
- vendor counts UP records toward point_num; our `active != n` check rejected any frame
  containing a lift (EIO + forced-release churn) - 0091 counts them (no mask bit = the
  finger is released, which is the correct semantics for mixed up/down frames).

**PATCH 0091 (`0091-sweet-touch-chip-id-56-event16.patch`, commit c1dab08):**
- chip-id accepts 0x56:0x52 with a comment citing FTS_CHIP_TYPE_MAPPING; header comment
  refreshed (real 0089 frame, 0x56:0x52, 16-bit layout).
- 16-bit coordinate decode + *10/16; UP records count toward n.
- one-shot diagnostics: `first frame n=N: <16 raw bytes>` (first frame with a finger)
  and `first report mask=... id0=x,y` (first parsed report).
- VALIDATION: both pre-0090 /tmp/opencode copies had been tmp-cleaned; pre-0091 was
  reconstructed by reverse-applying the exact 0091 edits (verified: 0090 markers present,
  0091 markers absent), patch round-trips byte-exact both ways, xnu-cc vs refetched CI
  log 40360955917 -> **0 of 1 failed**.
- **CI: run 40485852515 (10:06Z) was a MISFIRE** - it built fork/main at b863ee9 (0090
  tree) because 0091 was committed locally but not pushed before the workflow was
  triggered (kernel had no `first frame`/`first report` strings; sha 37990094d2c7ee6a...).
  0091 pushed (c1dab08) and **run 40486904418 (10:14Z, SUCCESS) is the real 0091 build**:
  kernel sha256 `ae273504134fa8b0...` - downloaded kernel confirmed to contain
  `first frame n=%u:` + `first report mask=%#x` before installing to xnu/out/.
- **Image A (0091) rebuilt and verified**: `shim/out/shim-boot-alioth-A.img`,
  17661952 B, sha256 `283730afb92a4d1f...`; strings-verified cmdline
  (`... sweettouch=1 sweettouchdelay=0 sweetkeys=1 sweetusb=1`, no `sweetusb=2`) and
  the new one-shot markers.

**NEXT (in order):** Image A (0091) is built and strings-verified (see above).
**NOTIFY THE USER and WAIT for their "go" before `fastboot boot
shim/out/shim-boot-alioth-A.img`**. Watch:
- `selected FTS FT3698, 1080x2400, poll=10ms irq-hint=0` = probe confirmed, event loop.
- touch the screen -> `first frame n=1: <bytes>` then `first report mask=0x1 id0=x,y`:
  coordinates must be full-panel scale (NOT ~10x small) - sanity-check against where the
  finger touched.
- `report err=N irq=...` = read/parse failures (the raw dump + status/CRC lines localize
  SPI vs parser).
Then: Image B (sweetusb=2, 0085 ladder) still UNBOOTED - after touch. Stage 4 (iOS root
flash) still ON HOLD pending explicit user confirmation.

### >>> UPDATE 2026-10-26 (alioth, read first): 0089 showed LIVE MISO; constant 0x80/0x90
###     root-caused to LSB-first FIFO packing -> patch 0090, CI run 40358367056 building <<<

**BOOT A''' (2026-10-25, kernel e2d7d8af = 0089, Image A SHA 5ba130c5372c7f1e,
`sweettouchdelay=0 sweetusb=1`, user photo):** the vendor FTS frame moved MISO from
silent 00:00 to LIVE non-zero data:
- `fts reg 0xa3 status=0x80 hdr=80808080`, `status=0x90 hdr=90909090` x2, `fts reg 0x9f
  status=0x90 hdr=90909090` x2, `probe err=5/5 chip-id=00:00 irq=0x4c000001` -> clean
  stop, session stable. Per-transfer CONSTANT bytes that CHANGE between attempts
  (0x80 -> 0x90): neither a floating line (would read 00/ff) nor loopback (would echo
  a3 a0 00 01) can produce that - the bus carries real activity.
- Buttons re-confirmed in the same session: `ALIOTH KEYS: arb=0x50010000 apids=512 ...`
  on physical presses (user).

**ROOT CAUSE of the constant bytes (code-verified 2026-10-26, patch 0090): our SE FIFO
packing config was LSB-first.** alioth_touch.c hand-wrote SE_GENI_TX/RX_PACKING_CFG0/1
(regs 0x260/0x264/0x284/0x288) = 0x0004380e/0x000c3e0e. Decoded field-by-field against
Linux `se_get_packing_config()` (drivers/platform/msm/qcom-geni-se.c:605) that is exactly
`(bpw=8, pack_words=4, msb_to_lsb=false)`: every entry has bit4=0, start bits 0/8/16/24.
Linux calls it with `msb_first = !(mode & SPI_LSB_FIRST)` = true for mode 0
(spi-geni-qcom.c spi_setup_word_len) => cfg0 = 0x0007f8fe, cfg1 = 0x000ffefe (start bits
7/15/23/31, bit4=1) - computed by hand AND cross-checked against the WORKING sweet I2C
driver sweet_touch.c, which already uses SE_PACK0/SE_PACK1 = 7f8fe/ffefe ("MSB on the
wire"). Consequence: every byte was bit-reversed BOTH ways - the IC saw addr 0xc5 /
cmd 0x05 (bitrev of 0xa3/0xa0) instead of the read command, so it never executed the
read, and our rx[] bytes were reversed on the way in.
- Ruled out meanwhile (verified against vendor sources this session): SPI mode
  (fts-core.c forces `spi->mode = SPI_MODE_0`, bits_per_word 8 - we match), clock-div
  format (SE_GENI_CLK_SEL 0x7c + GENI_SER_M_CLK_CFG 0x48, CLK_DIV_SHFT=4, SER_CLK_EN=
  bit0: our `(7<<4)|1` is exactly spi_geni_clk_conf's format; SER ~2.74 MHz, SCK
  ~1.4-2.7 MHz, under the child's 6 MHz cap), WORD_LEN = bits-4 = 4 (MIN_WORD_LEN=4),
  BYTE_GRAN = bpw>>4 = 0, FIFO byte-lane order (both ours and vendor put byte0 in lane
  0), MISO sampling delay (vendor gates it on DT property `qcom,set-miso-sampling`;
  SE4 has neither that nor `qcom,change-sampling-rate` - only the disabled SE2 UART
  node does), wrapper RCG = XO/1 19.2 MHz (DFS level0 check passed in boot A').
  SE4 spi-max-frequency = 50 MHz parent, focaltech child = 6 MHz (0x5b8d80).

**PATCH 0090 (`0090-sweet-touch-spi-msb-packing.patch`, commit b3b9270, pushed):**
- packing writes -> SE_PACK0/SE_PACK1 (MSB-first) with the decode comment;
  `ALIOTH TOUCH: packing tx=... rx=... gran=...` readback print + skip-probes guard on
  mismatch (same guard pattern sweet_touch.c uses).
- explicit vendor-faithful setup_fifo_params writes we never did: loopback clear
  (0x22c &= ~3), CS-demux output invert 0 (0x24c), delay counters 0 (0x278); new
  defines SE_SPI_LOOPBACK / SE_SPI_INV / SE_SPI_DELAY.
- new `touch_trace()` dumps the FULL rx frame (up to 24 bytes) after every failed
  status/CRC check, so the next boot shows all 10 bytes of a chip-id response, not
  only the 4 hdr bytes.
- VALIDATED: patch round-trips byte-exact both directions against the pre-0090 file;
  `XNU_CC_CLANG=/usr/bin/clang tools/xnu-cc.py /tmp/opencode/ci40195127590.log
  research/ci-buildtree bsd/dev/alioth_touch.c` -> **0 of 1 files failed**.
- **CI: run 40358367056 (manual) FAILED WITHOUT RUNNING** - "The job was not acquired by
  Runner of type hosted ... capacity constraints" (macOS arm64 runner shortage;
  infrastructure, no build logs, NOT a code failure). Re-triggered manually as **run
  40360955917 -> SUCCESS 2026-10-26 16:45Z (7m17s)**.
- **KERNEL pulled**: xnu/out/kernel.development.sweet (17222856 B, sha256
  7c43eb6940d8ffb1...); strings verified - `ALIOTH TOUCH: packing tx=%#x/%#x rx=...`,
  `packing readback mismatch; probes skipped`, `ALIOTH TOUCH: fts reg %#x %s frame:`
  all present (0089's `fts reg` strings also still there).
- **IMAGE A⁗ READY TO BOOT**: `shim/out/shim-boot-alioth-A.img` (17645568 B, sha256
  5d311409a111d7c8...), cmdline strings-verified as
  `debug=0xc serial=3 cpus=1 keepsyms=1 rd=ufsroot0 sweettouch=1 sweettouchdelay=0
  sweetkeys=1 sweetusb=1` (0 hits for sweetusb=2). Built with the standard pipeline:
  mkadt --board alioth --highmem -> mkpayload -> shim BOARD=alioth build.sh.
- **repo hygiene (user request 2026-10-26): `site/` deleted** - the hackiosx.dev static
  docs (84 K, one old commit) is irrelevant to the port; removed in the next commit.

**NEXT (in order):** **NOTIFY THE USER and WAIT for their "go" before `fastboot boot
shim/out/shim-boot-alioth-A.img`** (standing rule; flow: `adb devices` -> `adb reboot
bootloader` -> `fastboot devices` -> `fastboot boot`, phone serial 13e30f30, Lineage
slot _b; user replugs if `fastboot devices` is empty). Read the new prints:
- `chip-id=54:52` -> WIN, touch probe proceeds to event polling.
- frame bytes VARY per position -> chip parses the frame; tune status/CRC/event parsing.
- still constant per transfer -> electrical layer; next suspects: geni_se_io_init /
  geni_se_io_set_mode (vendor runs them in geni_se_init, we skip), SE clock div vs
  vendor's div for 6 MHz.
- `packing readback mismatch` -> the guard tripped; use the printed values.
Then: Image B (sweetusb=2, 0085 DEVTEN ladder) still UNBOOTED - after touch. Stage 4
(iOS root flash) still ON HOLD pending explicit user confirmation.

# ===== ALIOTH PORT (Xiaomi Mi 11X, SM8250-AC "kona") - started 2026-10-22 =====
# Separate device from sweet. Goal: run the same iOS 16.7 xnu on alioth, following
# hackiosx.dev/porting.html. Strategy: keep sweet working, add a board switch so one
# tree supports both. Non-destructive first (fastboot boot only; nothing flashed).

### >>> UPDATE 2026-10-25b (alioth, read first): RPMh WORKS; probe runs but frame
###     was wrong -> patch 0089; CI is MANUAL from now on <<<

**BOOT A'' (2026-10-25, kernel eb2202da = 0087+0088, Image A SHA 044cfffa4eda8fb6,
`sweettouchdelay=0 sweetusb=1`)** - furthest reach yet, no panic, clean bail:
- **RPMh both rails enable**: `SWEET RPMH: ldoc10 addr=0x412000 slave=4 ... TCS0 ACTIVE
  3000 mV mode=7 enable=1 ... done=1 cmd-status=0x10101/0x10101/0x10101 ... rail ACTIVE
  vote complete`, then `ldoc1 addr=0x42d00` at 1800 mV identically. 0087/0088 guards
  passed; cmd-db lookups resolved; TCS transactions completed (actual PMIC voltage still
  hardware-unverified - the prints say so).
- **Probe ran**: `ALIOTH TOUCH: probe err=0/0 chip-id=00:00 irq=0x4c000001` ->
  `FT3698 not confirmed (chip-id=00:00 dead=0); stopping`. GENI full-duplex transfer
  completes cleanly (DONE, sent=got=n) - engine side is alive.
- **Verified CORRECT this session** (observation against sources): TLMM banks from
  pinctrl-kona.c (`NORTH 0x00900000` = pins 8..11, `SOUTH 0x00500000` = 33/39/69) match
  the driver's offsets; qup4 mux matches live.dts (gpio8/9/10 qup4 6 mA, gpio11 CS qup4
  16 mA pull-up); SE base 0x990000 = `qupv3_se4_spi` spi@990000 with focaltech@0 child
  status ok; GENI semantics match spi-geni-qcom.c (CPOL=BIT(2), CPHA=BIT(0),
  WORD_LEN=bits_per_word-4 so 4 = 8-bit, TX/RX_TRANS_LEN counted in words, CS_TOGGLE
  cleared, M_CMD FULL_DUPLEX=3<<27); FTS_REG_CHIP_ID=0xA3, CHIP_ID2=0x9F.

**ROOT CAUSE of chip-id 00:00 (patch 0089): our read frame is not the FTS frame.**
Vendor `drivers/input/touchscreen/focaltech_3658u/focaltech_spi.c` (Lineage
android_kernel_xiaomi_sm8250 lineage-20; `focaltech_spi/` is byte-identical, md5 match):
`tx = [addr8, READ_CMD(0x80|0x20 = 0xa0), len_hi, len_lo, 3 dummy zeros, data x len,
crc16 x 2]`; status at rx[3] must have `(st & 0xa0) == 0`; **data at rx[7]**; CRC16
init 0xffff, poly 0x8408 reflected, over the data, appended little-endian; SPI_RETRY 3,
CS_HIGH_DELAY 150 us. Our old frame `[addr_hi, addr_lo, len, 0x0a]` put the address where
the command byte belongs: the IC parsed addr 0x00, cmd 0xa3 (invalid) and stayed silent,
and MISO (pull-down in qupv3_se4_spi_active) read 00:00. 0089 rewrites touch_read to the
vendor frame with status + CRC validation, 3 retries and `delay(150)` (delay(int) comes
from kern/clock.h - do NOT redeclare it; a `delay(unsigned)` extern fails to compile).
If MISO is still silent after 0089 the new prints tell us how: status 0 passes but
zero-data CRC fails -> `crc=0xffff got=0x0 hdr=...`, i.e. frame OK, bus dead -> next
suspect is the ldoc10 voltage (raw mode=7 vote unverified) or wiring.
- **gpio69 downgrade**: live.dts uses gpio69 ONLY in `tsif0_signals_active` (tuner TS-IF);
  the vendor fts driver requests no power GPIO (regulator_bulk only). The 0083-era
  "GPIO69 = vddio enable" claim is NOT DT-supported - kept (drives an unused pin high,
  harmless) but classed as unverified guess. Power = ldoc10 vdd + ldoc1 vcc_i2c only.
- The old NOTES claim `FTS read frame [addr_hi,addr_lo,len,0x0A] ... rx[4]` (see the
  0083 entry below) was WRONG; kept as history, superseded here.
- **CI is MANUAL now** (2026-10-25, user request): the `push:` trigger was removed from
  `.github/workflows/xnu.yml`; trigger with
  `gh workflow run xnu.yml -R nurako/ios-sweet` only.

### >>> UPDATE 2026-10-25 (alioth, superseded by 2026-10-25b above): 0084 PANIC FIXED (verified), touch
###     reaches SE4; blocked at RPMh ldoc10 guard -> patches 0087/0088 (boots 12/A/A'
###     history + USB DEVTEN theory below) <<<

**STATE:** three blockers cleared in order today, each verified on hardware:
1. **0084 validated (boot A):** `ALIOTH TOUCH: mapping GCC/TLMM/SE4` prints and the session
   stays up past the old +65 s death - the 16 MiB kmem panic is GONE. Boots with
   `sweettouchdelay=0 sweetusb=1` are stable (no reset, no panic, minutes of runtime).
2. **USB freeze root-caused to DEVTEN=0x7 (guess, well-supported):** boot 12 (0084 + step
   prints) ran ~60 s, NO panic, last line `DCFG/DEVTEN set`, then watchdog reset. Writes to
   0xc000-0xcfff all share one mapped page (GEVNT/DCFG/DEVTEN writes succeeded post-reset),
   so the freeze cannot be address-based; the driver never registers an interrupt handler
   (grep: "thread (no interrupt)", GEVNTSIZ interrupt-masked) - DEVTEN=0x7 asserted an
   unhandled dwc3 IRQ line (ABL left a pending fastboot event), freezing CPU0 (cpus=1) with
   no panic. Fits boots 7/9 too (0083 had no prints between `soft reset done` and DEVTEN).
   **Patch 0085** (commit 213c129, CI 40179478439): DEVTEN=0 (correct for a polled driver)
   + per-DEPCMD probe ladder (DALEPENA write-back 0xc720, DEPCMD0 read 0xc80c, a print per
   DEP command). **Image B (sweetusb=2) with this kernel is STILL UNBOOTED.**
3. **Touch clock halt poll fixed (boot A -> A'):** boot A died at `GCC branch ... halted`.
   Verified all four offsets against Lineage gcc-kona.c (lineage-20, fetched raw):
   0x17004 wrap_0_m_ahb, 0x17008 wrap_0_s_ahb (**HWCG**: hwcg_reg 0x17008 hwcg_bit 1),
   0x23000 wrap0_core, 0x174cc wrap0_s4, all enable_reg 0x52008 bits 6/7/8/14 (the vote
   read back 0x41043e8 = correct). clk-branch.c skips the halt poll in HWCG mode
   (clk_branch_in_hwcg_mode); our unconditional bit31 poll can never pass on idle s_ahb.
   **Patch 0086** (commit 1b6900d, CI 40183327287): mirror the skip + GCC pre/post dumps.

**BOOT A' (2026-10-25, 0086 kernel, `sweettouchdelay=0 sweetusb=1`):** `GCC pre m=0
s=0x80000002 core=0x42200 s4=0x80004220` (s_ahb exactly the diagnosed HWCG state; skipped,
no `halted` line) -> `se4 fw=0x101 proto=1 status=0 tx=0x20102064 rx=0x20104000 ios=0`
(SE4 engine alive, firmware present) -> `TLMM reset33=0 irq39=0 vddio69=0` -> NEW BLOCKER:
`SWEET RPMH: expected ldoc11 and 2950..3400 mV` / `L10C RPMh enable failed 22; probes
skipped` (EINVAL - no chip-id line). Root cause: sweet_rpmh.c's guard hardcodes sweet's
L11C rail but alioth_touch.c correctly calls `("ldoc10", 3000)` - **live.dts verified**:
focaltech,fts vdd-supply = phandle 0x2e1 = pm8150a_l10 (resource `ldoc10`, 2950..3410 mV),
vcc_i2c-supply = phandle 0x2d8 = pm8150a_l1 (resource `ldoc1`, fixed 1800 mV). The
callers are alioth (ldoc10/3000) and sweet_touch.c (ldoc11/3200, must stay valid).

**Patches 0087 (sweet_rpmh.c rails: ldoc10 2950..3410, ldoc11 2950..3400, ldoc1 1800;
de-L11C the messages) + 0088 (alioth_touch.c also enables ldoc1 1800 mV as vcc_i2c,
non-fatal)** - written, round-trip OK, xnu-cc 0 of 2 failed, CI pending this commit.
Next boot after CI: same Image A cmdline; expect `TCS%u ACTIVE 3000 mV ...` RPMh prints
then `probe err=?/? chip-id` (want 54:52). rh_send mode=7 (HPM raw) is unverified for
L10C - if cmd-status errors, that is the next suspect; extensive TCS prints will show it.

**NEXT ACTIONS:** (SUPERSEDED by 2026-10-25b above: 0087/0088 booted, chip-id 00:00
root-caused to the SPI frame -> patch 0089; Image B (sweetusb=2, 0085 ladder) still untested.)

### >>> UPDATE 2026-10-24 (alioth, read first): PANIC ROOT FOUND = our TLMM 16 MiB
###     ml_io_map; fix = patch 0084 (boots 4-10 history below) <<<

**STATE:** stage 1+2+3 done; keys (0082) confirmed WORKING on the phone; touch (0083) never got
past its first MMIO because it killed the kernel. The mystery "~65 s session resets" on boots
7-10 were OUR OWN PANICS (not button resets, not USB): `alioth_touch.c` mapped the kona TLMM's
full 16 MiB DT window via ml_io_map -> kmem_alloc(io_submap, 16 MB, KMA_NOFAIL) -> KERN_NO_SPACE
-> panic at touch_thread wake. Fixed in **patch 0084** (this session, committed; CI to run).

**BOOT HISTORY 2026-10-24 (boots 4-10, fastboot boot of 0083-kernel images, nothing flashed):**
- Boot 4 (cmdline `... sweettouch=1 sweetkeys=1`): **ALIOTH KEYS runs clean** - sane SPMI reads
  (PON apid 13, PM8150 GPIO6 apid 25; pon=0x4/1, gpio=0x1/1, en=0x80/1, subtype=0x11/1) = the
  0082 keys driver is verified end to end on kona. Also added `rd=ufsroot0` to the cmdline: the
  root-wait now loops `BSD root: ufsroot0` / `hfs_ValidateHFSPlusVolumeHeader: unknown Volume
  Signature : da17` / `cannot mount root, errno = 19` (EXPECTED - userdata is f2fs, not HFS+).
- Boots 7-9 (`sweettouch=1`): the session died ~65 s after boot and the phone came back in
  Lineage (slot _b). **Hands-off experiment (nobody touched the phone) proved these are kernel
  panics, ~"just over a minute" in - NOT force-resets.** The timing decomposes: driver probe at
  ~+20 s + the 45 s `sweettouchdelay` + panic at touch_thread wake. Sessions WITHOUT drivers
  (boots 3 and 6) were rock stable 25+ min.
- Boot 10 (isolation: `sweetusb=1`, gadget start disabled): **same panic at the same point** ->
  the USB/gadget code is EXONERATED as the reset cause. This time the panic screen STAYED UP
  (boots 7-9 had auto-reset into Lineage) and was photographed (user).

**PANIC DECODE (photos + local xnu-8796 source, all line-exact):**
- Screen string `kmem_alloc(<map>, 16777216, 0x100021): failed with 3` =
  osfmk/vm/vm_kern.c:177 `__kmem_failed_panic`, KMA_NOFAIL branch vm_kern.c:1002.
  Flags 0x100021 decode from vm_kern.h: **KMA_NOFAIL|KMA_PAGEABLE|KMA_PERMANENT**; kr=3 =
  KERN_NO_SPACE. `zone_fill_initially` ruled out (no callers in this config).
- The ONLY (NOFAIL|PAGEABLE|PERMANENT) allocator in the tree is osfmk/arm/io_map.c:115-127:
  `ml_io_map()` -> `kmem_alloc(io_submap, alloc_size, ...)` -> panics on failure. => the panic
  IS an ml_io_map of 16 MB (16777216), and alioth_touch.c:33-34 is the only 16 MiB map:
  `TOUCH_TLMM_PA 0x0f000000 / TOUCH_TLMM_SIZE 0x1000000` (the DT really is reg <0xf000000
  0x1000000> - the window is real, the allocation just does not fit io_submap). Fires at
  touch_thread wake: right after `ALIOTH TOUCH: mapping GCC/TLMM/SE4` (GCC 0x60000 map before
  it succeeds - small maps are fine). Panicked task = kernel_task pid 0, tid 173.
- The panic screen's `handshake structure not initialized` = osfmk/kdp/output_stages/
  out_shmem.c:499, a SECONDARY log from the coredump output stage (no debugger attached).
  Benign, not the cause.

**KONA REGISTER MODEL VERIFIED against LineageOS android_kernel_xiaomi_sm8250 (lineage-21,
fetched raw):** pinctrl-kona.c `NORTH 0x900000 / SOUTH 0x500000 / WEST 0x100000 / REG_SIZE
0x1000`, PINGROUP: ctl = base+0x1000*id, io = ctl+4, intr_cfg +8, intr_status +0xc, mux_bit 2,
pull_bit 0, drv_bit 6, oe_bit 9 - EXACTLY patch 0083's model. gpio8-11 = qup4 at mux index 1
(matches our func_sel 1); gpio33/39/69 usable as GPIOs. dwc3-msm.c `QSCRATCH_REG_OFFSET
0xF8800` -> our QSCRATCH_PA 0x0a6f8800 is correct on kona too.

**USB OBSERVATION (secondary, separate bug):** sweet_usb_gadget_start never completes on
alioth - it dies/hangs after `SWEET USB: soft reset done ...` and before the QSCRATCH print;
DCTL_RUN_STOP is never set => no D+ pull-up => the host sees no device => sweet-usbnet.sh can
never attach until this is fixed. Ep commands are bounded and print on failure, so the hang is
between those prints; patch 0084 adds step prints (event buffer / DCFG+DEVTEN / ep0 / qscratch
map) to localize it on the next boot. Also noted (unexplained, low priority): with the gadget
disabled (boot 10) the QUSB2 PHY reads ALL ZEROS at 0x88e3000 and clkref CBCR 0x8c010 reads off.

**PATCH 0084 (`0084-sweet-alioth-tlmm-maps-usb-steps.patch`, this session):**
- alioth_touch.c: the 16 MiB TLMM map is split into two small per-bank maps - SOUTH
  ml_io_map(0xf500000, 0x50000) (pins 0-79: reset 33 / irq 39 / vddio 69) and NORTH
  ml_io_map(0xf900000, 0x10000) (qup4 SPI pins 8-11); `touch_tlmm(bank)` picks the base and
  `TOUCH_GPIO_PIN(n) = n*0x1000` replaces the old absolute-offset macros; the map comment
  records the panic so this is never regressed. No register-logic changes.
- sweet_usb.c: diagnostic-only step prints in gadget_start (see USB OBSERVATION).
- LOCAL VALIDATION: the pre-edit alioth_touch.c was reconstructed by reverse-applying the
  edits and is byte-identical to patch 0083's added file content; `patch -p1` of 0084
  reproduces the edited buildtree exactly; `tools/xnu-cc.py` (XNU_CC_CLANG=/usr/bin/clang,
  CI log from run 39823118780) reports **0 of 2 files failed**.

**NEXT (in order):** trigger CI (`gh workflow run xnu.yml -R nurako/ios-sweet`), pull the
kernel, rebuild the image with **sweetusb=2 restored** (boot 10 had sweetusb=1 for isolation),
boot via `fastboot boot shim/out/shim-boot-alioth.img`, and photograph: (a) the ALIOTH TOUCH
probe block (`TLMM reset33=... irq39=... vddio69=...`, `gcc vote=...`, `probe err=... chip-id`
- expect 0x54:0x52), (b) the full SWEET USB tail through the new step prints (localizes the
gadget hang). Then write the follow-up fix for whichever fails. Stage 4 (iOS root flash) stays
ON HOLD until the user confirms the destructive step. Phone state: serial 13e30f30,
lineage_alioth slot _b, currently sitting at boot 10's panic screen.

### >>> UPDATE 2026-10-22 (alioth port) <<<

**STATE (updated after the first phone boot):** Board switch done for tools/mkadt.py + shim +
build.sh, AND **STAGE 1 + STAGE 3 ACHIEVED ON THE PHONE** (see BOOT RESULT below). The shim
builds locally with the LLVM toolchain (clang+lld; the GNU aarch64-linux-gnu-gcc is not on this
box but clang 23 + ld.lld + llvm-objcopy are). Per-board images now go to shim/out/shim-boot-$BOARD.img
(+ copied to shim-boot.img) so sweet/alioth builds stop overwriting each other. Phone dump lives
in ../phone/ (OUTSIDE the repo). No kernel driver / XNU work done yet.

### >>> BOOT RESULT 2026-10-22 (stage 1+3 on alioth) <<<

`fastboot boot shim/out/shim-boot-alioth.img` (header v2, embedded ../phone/live.dtb; NOTHING
flashed) runs on the Mi 11X. Red diagnostic screen (photo, user):
- `SHIM sweet milestone 4: xnu loader` -> shim running on SM8250; ABL accepted the header-v2
  image over fastboot boot (v2-vs-v3 risk RESOLVED); framebuffer draws to the panel via
  0x9c000000 at stride 4320 - the SHIM's own (sweet, unconditional) 1080x2400 geometry rendered
  READABLY, which later proved the panel is 1080x2400, not 1440x2880 (see PANEL CORRECTION,
  2026-10-22). This readable screen is the ground truth that overturned the bad extraction.
- `INITRD lo=0xAFFFE000 hi=0xAFFFE061` (bootloader handed the ramdisk; the tiny 0x61 range is
  unexplained - low priority), `LOADER no SWEETXNU payload` (expected: empty ramdisk, no kernel).
- **UFS milestone 5 probe (read-only): ver=0x300, cap=0x1587031F (~172 GiB), UTRLBA=0x9B13F000,
  TUR/CAP/READ rc=0 ocs=0, LUN0 lastlba=0x01D3AFFF blk=0x1000.** UFS host WORKS on alioth.
- **GPT parsed: `EFI PART`, entries=0x40 @LBA2.** Partitions >=64MiB seen: persist(0xA0000,64M),
  persistbak(0xE0000,64M), logdump(0x140000), minidump(0x1E0000), rawdump(0x260000),
  exaid(0x3E0000), cust(ext4), super, rescue, userdata (fs_type "other" = f2fs, unrecognised).
- `UFS probe done, reset in ~3 min` -> `RESET in 20s`.

**TEST-DISCIPLINE SLIP (mine):** the FIRST boot used the SWEET-constants image - my sweet
smoke-build had overwritten out/shim-boot.img after the alioth build, and I booted that. The
board-independent hardware it showed (display/UFS/GIC) is still fully valid for alioth, but the
alioth-specific constants did NOT run. Fixed build.sh to emit per-board names; rebuilt with
-DALIOTH (disasm `movk w8,#0x146b,lsl #16` before the `0x77665500` RESTART_BOOTLOADER store =
IMEM 0x146bf65c; image byte-differs from sweet; -dM gives VTIMER 27/PTIMER 30) and re-booted:
same screen. Always boot shim/out/shim-boot-alioth.img explicitly.

**OPEN (minor):** auto-reset goes to ANDROID, not fastboot, even with the correct IMEM address.
Address VERIFIED correct from live.dts (`qcom,msm-imem@146bf000` + `restart_reason@65c` =
0x146bf65c) and magic is the standard 0x77665500. GUESS: `reset()`'s `smc(PSCI_SYSTEM_RESET)` on
alioth resets via a TZ path that bypasses/overrides the imem reason (on sweet PSCI likely fell
through to the PSHOLD fallback, which honors imem). Does NOT block the port - diagnostic
convenience only; user re-enters fastboot manually. To try later: make reset() PSHOLD-only (skip
PSCI) or confirm PSCI returns on alioth.

**Build the shim here without the GNU toolchain:** `BOARD=alioth CC=clang OBJCOPY=llvm-objcopy NM=llvm-nm READELF=llvm-readelf ./build.sh`. Two fixes were needed for clang (both safe for GCC): (a) -fno-jump-tables in CFLAGS - without it clang turns the 4-way exception-name switch in shim.c into an absolute .rodata string-pointer array (R_AARCH64_ABS64), wrong because the image runs at an arbitrary load address with no relocation pass (the build's ABS64 gate rejects it); (b) ufs.c: replaced __builtin_strcmp with a tiny static name_is() - clang lowers __builtin_strcmp to a libc call (GCC inlines it) and this freestanding image has no libc. build.sh now takes CC/OBJCOPY/NM/READELF env overrides and auto-adds --target + -fuse-ld=lld for clang.

**Hardware facts (OBSERVED from ../phone/live.dts, the alioth live FDT):**
- Root: model "Qualcomm ... xiaomi alioth", compatible "qcom,kona-mtp|qcom,kona|qcom,mtp".
- DRAM (memory reg, 3 banks): 0x80000000+0x3bb00000 (low, ends 0xbbb00000);
  0xc0000000+0xc0000000 and 0x1_80000000+0x1_00000000 (=> contiguous 0xc0000000..0x2_80000000).
  Net: low bank to 0xbbb00000 + a contiguous 7 GB region 0xc0000000..0x2_80000000 spanning the
  4 GB line = ~8 GB. Highest fixed low-bank carve-out is disp_rdump @0xb0400000 (+0x1000000 =
  0xb1400000), so the low kernel window must start >= 0xb1400000. No fixed carve-out above 4 GB
  found (verify at boot). cont_splash @0x9c000000 size 0x2300000 (framebuffer).
- GIC: GICD 0x17a00000/0x10000, GICR 0x17a60000/0x100000 - IDENTICAL to sweet.
- Timer (arch_timer node): interrupts = PPIs 13,14,11,12. Linux enum order is
  [secure, phys-nonsec, virt, hyp] => virt = PPI 11 = INTID **27**, phys-nonsec = PPI 14 = INTID
  **30**. (sweet wires CNTV to PPI 3 = INTID 19, a qcom quirk; alioth uses the standard 27.)
  clock-frequency 0x124f800 = 19.2 MHz (same TIMEBASE as sweet).
- IMEM restart_reason @0x146bf65c (sweet: 0x146aa65c - MUST differ). PSHOLD 0xc264000 (same).
- UFS 0x1d84000 (same). TLMM 0xf000000 size 0x1000000 (sweet keys driver uses 0x3900000 - differs).
- Panel: ~~1440x2880~~ **CORRECTED 2026-10-22: 1080x2400, stride 4320 - IDENTICAL to sweet.**
  The earlier 1440x2880 came from the FIRST qcom,mdss-dsi-panel-width hit (live.dts:19059), a
  non-active timing node. Ground truth: cmdline `msm_drm.dsi_display0=
  qcom,mdss_dsi_k11a_38_08_0a_dsc_cmd` -> node live.dts:24074, timing@0 width 0x438 height
  0x960; corroborated by the shim's stride-4320 screen rendering readably on the phone and by
  sweet history (NOTES line ~203: "shows the centered 1080x2400").
  cont_splash @0x9c000000 matches sweet FB base.
- Touch: **FocalTech FT3698 ("focaltech,fts") over SPI** on QUP SE4 spi@990000 (0x990000), NOT
  sweet's Goodix GT9896 over I2C SE7 (0xa84000). reset GPIO 33, IRQ GPIO 39, vdd=L10C(PM8150L),
  vcc_i2c=L1C. touch_vddio fixed regulator on TLMM GPIO 69. => patch 0060 touch driver must be
  REWRITTEN (SPI + FocalTech protocol), not just an address tweak.
- Buttons: power+vol-down = PM8150 PON (base 0x800, PPID 0x008, status 0x810 - same as sweet).
  vol-up = PM8150 GPIO6 (sweet uses PM6150L GPIO2: PPID 0x4c1/RT 0xc110 => alioth PPID 0x0c5/RT
  0xc510). => patch 0060 keys driver GPIO reg changes.
- CPU: 8 cores, MPIDR = core<<8 (0x000..0x700). kryo480: 4x A55 (silver) + 3x A77 (gold) +
  1x A77 (prime). No >4G carve-outs in cpu nodes.

**DONE this session (built + phone-boot verified; stage 1+3 pass):**
1. tools/mkadt.py: added BOARDS dict + `--board sweet|alioth`. alioth sets PHYS_BASE 0xb4000000/
   MEM_SIZE 0x7000000 (low window above disp_rdump), HIGH 0x100000000/0x140000000 (5 GB, leaves
   headroom in the 6 GB high bank - GUESS, verify at boot), FB ~~1440x2880 stride 5760~~
   **corrected 2026-10-22 to 1080x2400/4320 (PANEL CORRECTION below)**, VTIMER_INTID
   27, synthetic ECID 0x414c494f54480001 ('ALIOTH'+1), root compatible
   D22AP|iPhone10,3|xiaomi,alioth|xiaomi,sweet|qcom,sm8250|AppleARM (keeps 'xiaomi,sweet' so
   SweetPlatformExpert still matches; drivers test for 'xiaomi,alioth'), cpu kryo480 tri-cluster
   freqs (1804/2419/2841 MHz). GICD/GICR/UFS/FB-base/TIMEBASE unchanged. Verified: all 4 flag
   combos build; sweet output byte-for-byte unchanged (10088 B); alioth dump correct (INTID 27,
   ~~1440x2880~~ panel since fixed, canvas 1125x2436, dram-base 0xb4000000, kryo480).
2. shim/shim.c: `#ifdef ALIOTH` switches IMEM_RESTART_REASON 0x146bf65c, VTIMER_INTID 27,
   PTIMER_INTID 30 (sweet keeps 0x146aa65c/19/18). Verified via `gcc -E -dM` both ways: no
   redefinition, constants resolve correctly.
3. shim/build.sh: `BOARD=sweet|alioth` env switch => -DALIOTH + DTB default ../dtb/... (sweet) or
   ../../phone/live.dtb (alioth). mkbootimg still header v2. Toolchain now overridable
   (CC/OBJCOPY/NM/READELF env; auto-adds clang --target + -fuse-ld=lld). Added -fno-jump-tables
   and ufs.c name_is() so the LLVM toolchain links (see STATE). Built alioth + sweet images here
   with clang/lld (see STATE).

### >>> STAGE 2 RESULT 2026-10-22 (kernel runs on alioth) <<<

**CI/artifacts (new since the boot result above):** gh 2.103.0 installed locally (no sudo,
~/.local/bin), signed in as **nurako**. Upstream run **#94** (2026-10-18, success, sha fdad0de)
built EXACTLY our patch set (verified: no xnu/patches or workflow commits fdad0de..origin/main).
Downloaded: `xnu-kernel` -> xnu/out/kernel.development.sweet (17206064 B, SHA256 OK, Mach-O arm64)
and `xnu-buildtree` -> research/ci-buildtree/ (extracted; gitignored; patched xnu + generated
headers + sdk-kernel-platform => local single-file compiles and driver work before spending CI).
Note: clone is SHALLOW - deepen before ancestry checks. Local main was pushed to the fork
nurako/ios-sweet (4 commits after rebase onto 067c9b3) - see UNFINISHED/Push DONE.

**Stage-2 image:** `mkadt.py shim/out/alioth.adt --board alioth --highmem` (10104 B; sweet-fbcon
node reg 0x9c000000/0x1700000, width 0x5a0 height 0xb40 stride 0x1680 - **these panel values were
WRONG, see PANEL CORRECTION below**; virtual-timer-intid 27) -> `mkpayload.py ... --cmdline
'debug=0xc serial=3 cpus=1 keepsyms=1 sweettouch=0 sweetkeys=0'` (payload 16610976 B, magic
SWEETXNU) -> `build.sh out/payload.bin` -> shim-boot-alioth.img 17645568 B. mkadt warning "no
/product node" = research/ipsw-x/d22ap.adt absent (gitignored); impact unknown, did not block boot.

**BOOT (17:45, fastboot boot, nothing flashed):** OBSERVED (user report; NO photo - the phone
rebooted before one was taken): not a red screen; a wall of SCRAMBLED unreadable text; readable
fragments `Boot version:sweet-shim` (= "iBoot version: sweet-shim", pe_init.c:251, value from our
ADT chosen) and `"name" not a kext` (OSKext.cpp:4668, boot-kext dictionary processing). Later the
phone was in adb as ANDROID => the image's kernel session ended in a reset -> normal power-on.

**ASSESSMENT: STAGE 2 PASSED.** The kernel ran from entry through PE_init and into libkern's
OSKext kext phase - far past memory/interrupts/timer. No instant reboot => the highmem range
0x1_00000000..0x23ff00000 did not bounce off a protected carve-out (at least in the first 24 s).

### >>> PANEL CORRECTION 2026-10-22 (supersedes the 0010 theory) <<<

**The stage-2 scramble was OUR bad ADT, not xnu/patches/0010.** RETRACTION: the earlier "0010 is
board-specific" conclusion was wrong on both facts - it claimed the early console sheared against
a "5760-stride alioth panel" that does not exist, and credited fbcon with the readable text when
fbcon was actually the scrambled one. Corrected model:
- **Panel is 1080x2400 @4320, IDENTICAL to sweet** (cmdline msm_drm.dsi_display0 =
  qcom,mdss_dsi_k11a_38_08_0a_dsc_cmd -> live.dts:24074 timing width 0x438 height 0x960; the
  wrong 1440x2880 came from the first panel-width grep hit at live.dts:19059, a non-active node).
  Ground truth that exposed it: the shim (unconditional sweet 1080x2400/4320 console) drew a
  READABLE stage-1 screen on this phone - impossible with a 5760-real stride.
- **0010's hardcoded 1080/2400/4320 is CORRECT on alioth - NO kernel change needed.**
- **The scramble = patch 0003 fbcon using OUR wrong sweet-fbcon node (1440/2880/5760).** It shears
  kprintf output (rows drift +33%): the first fbcon lines (cursor at top, PE_init messages like
  "iBoot version: sweet-shim") were aligned/readable; everything later drifted into the wall of
  garbage - matches the user report exactly. The early console's lines were the other readable bits.
- **Fix (DONE, verified): tools/mkadt.py BOARDS['alioth'] FB_W/FB_H/FB_STRIDE = 1080/2400/4320.**
  Sweet output re-verified textually identical (byte diff is only the per-run random-seed);
  alioth sweet-fbcon dump now 0x438/0x960/0x10e0. Consequence: patch 0061's "panel 1440x2880"
  plan item is also void (0061 presents the iPhone X canvas 1125x2436 over a 1080x2400 panel -
  same as sweet; no alioth change). Remaining real driver ports: 0060 keys + touch (SPI/FocalTech
  re-write), 0062 power rail.

**REBOOT CAUSE = GUESS, UNCONFIRMED:** kernel panic at/after the kext phase (its dump was mixed
into the scramble) and the panic reset landed in a normal power-on => Android. Ruled out:
root-wait (prints "Still waiting for root device" forever, no reset) and SweetWatchdog (0040 is a
deliberate no-reset stub: "SWEET has no reset path"). Next boot with the fixed ADT gives a fully
readable console (fbcon correct + early console correct) - that is the diagnostic step.

**Persistent log 0047 = dead end for rootless boots:** the RAM ring (hooked in _cnputs) fills from
kernel start without a root, but sweet_log_thread only persists when `su.writable` (rw root
mounted) => nothing was written for this boot; sweet-log-pull.sh would find nothing. The screen
on the next boot (fixed ADT) is the only panic channel for now.

### >>> FREEZE FOUND 2026-10-22 evening: SweetCPU never matched on alioth (boot 2 + fix) <<<

**BOOT 2 (20:06, fixed-panel ADT, fastboot boot, nothing flashed):** OBSERVED (user photos): the
console is FULLY READABLE end to end, no panic, no reset - screen unchanged for 25+ min. The
boot-1 reset did NOT reproduce; boots 1 and 2 differed only in the sweet-fbcon ADT node (plus the
per-run random seed).

**Freeze point (OBSERVED):** newest line = `SWEET FB: AppleCLCD 1080x2400 stride 4320 at
0x9c000000, default surface 1, presented as 1125x2436` (patch 0003 keeps the line after the
cursor blank; user confirmed the blank line is right below it). Everything older sits above the
fbcon wrap. Registered before it: AKS, WDT, SURF, HID buttons/touch, BATTERY - but NO `SWEET CPU:*
lines ever appeared, and bsd_init()'s copyright banner (bsd_init.c:503, its first statement) was
never printed => the startup thread never reached bsd_init().

**Root cause (proven by code reading; confirmation = next boot):** SweetCPU's personality matches
by NAME: `'IOProviderClass' = IOPlatformDevice; 'IONameMatch' = 'qcom,kryo470'`
(iokit/KernelConfigTables.cpp:47 - the ONLY kryo reference in the entire kernel tree).
- sweet: mkadt emitted cpu compatible qcom,kryo470 -> nubs match -> SweetCPU::start -> startAll
  thread -> ml_set_max_cpus() (SweetCPU.cpp:175; only in-tree caller that fires on our platform;
  AppleARMSMP/IOCPU paths never match) -> startup continues.
- alioth: mkadt BOARDS['alioth'] emitted **qcom,kryo480** (d08a75a board switch) -> NO personality
  matches the CPU nubs -> startAll never runs -> ml_set_max_cpus() never called -> the startup
  thread sleeps forever in ml_wait_max_cpus() (osfmk/arm/machine_routines_common.c:1288, sleeps
  THREAD_UNINT until MAX_CPUS_SET) which kperf_init_early() (osfmk/kperf/kperf.c:83) calls
  UNCONDITIONALLY right after PE_lockdown_iokit/StartIOKitMatching and just before bsd_init() -
  exactly the observed freeze (drivers registered on the matching thread, then silence, no
  copyright, no panic, no reset).
- Ruled out meanwhile: sweethidtest timer (boot-arg absent, fTest never armed), SweetBattery 30 s
  timer, vsync timer 16667 us, serial KDP (kdp_init returned; its message predates the drivers),
  CONFIG_XNUPOST (kernel_list_tests not in tree), root-wait (never reached).

**FIX (committed): tools/mkadt.py BOARDS['alioth'] CPU_COMPAT = ('qcom,kryo470', 'ARM,v8')** with
a comment. The cpu compatible is a synthetic match key, not hardware truth (sweet is really a
Kryo 460; SweetCPU prints a hardcoded "Kryo 470" anyway) and ml_parse_cpu_topology never reads
compatible => mkadt-only change, NO kernel patch, NO CI needed. Verified by dump: all 8 alioth
cpu nodes now `compatible = 'qcom,kryo470|ARM,v8'`. Image rebuilt (same cmdline
`debug=0xc serial=3 cpus=1 keepsyms=1 sweettouch=0 sweetkeys=0`, shim-boot-alioth.img
17645568 B) - booted as boot 3, fix CONFIRMED (see STAGE 2 COMPLETE below).

### >>> STAGE 2 COMPLETE 2026-10-22 ~21:30 (boot 3: CPU fix confirmed, root-wait reached) <<<

**BOOT 3 (fastboot boot of the CPU-compat-fix image, nothing flashed): OBSERVED (user photo) -**
the fix landed and the kernel now boots end to end to the BSD root wait:
- `SWEET CPU: requested=1 selected=1 (limit=8)` then `SWEET CPU: cpu=0 came alive; 1/1 CPUs
  initialized` - ml_set_max_cpus() fired, ml_wait_max_cpus() released the startup thread.
- **Apple copyright banner** (bsd_init reached), NFC framework, buffer headers, mcache,
  SWEET AMFI Mobile File Integrity + permissive Sandbox policies, `SWEET HFS: hfs-627.100.6
  registered`, dll_init, lo0/gif0/stf0 ifnet_attach.
- **`Waiting on <dict ID="6"><key>IOProviderClass</key><string ID="1">IOMedia</string><key>Content
  </key><string ID="2">Apple_HFS</string></dict>`** - IOBSD root matching started. This is the
  CORRECT terminal state without a root filesystem.
- Newest line = `Failed to write boot-picker-bringup-reason to NVRAM.`; screen stable, no panic,
  no reset.

**Why the loop stops there (code-proven):** the root-wait loop (IOKitBSDInit.cpp:921-927) on the
first 10 s timeout takes the `#if XNU_TARGET_OS_OSX && defined(__arm64__)` branch - empirically
proven because `IOSetRecoveryBoot(BSD_BOOTFAIL_MEDIA_MISSING, ..., reboot=true)` ran (its NVRAM
write failure is the last line on screen). Consequences: (1) the iOS `panic("Failed to mount root
device")` branch is compiled out of this build (it is the #elif XNU_TARGET_OS_IOS), and (2) the
"Still waiting for root device" IOLog is in the complementary #if, hence never printed. Then
IOSetRecoveryBoot calls `IOService::waitForService(serviceMatching("IODTNVRAM"))` with NO
timeout - no NVRAM service exists on our platform, so it blocks forever and never reaches
PEHaltRestart (hence the stable hang instead of a reset). Benign for the port: with a real Apple_
HFS IOMedia the matching succeeds and none of this runs.

**STAGE 2 STATUS: DONE.** Kernel + shim + UFS + GPT all work on alioth; the boot stops only
because there is no iOS root yet (stage 4, still ON HOLD).

**STATUS vs the porting guide:**
- ~~Stage 1 (shim text on screen)~~ DONE 2026-10-22 (see BOOT RESULT above). Header-v2 accepted
  by alioth ABL; display + console + UFS + GPT all working. Reboot test: `fastboot boot
  shim/out/shim-boot-alioth.img` (per-board file; never the shared shim-boot.img blindly).
- ~~Stage 2 (kernel messages scroll)~~ DONE 2026-10-22, CONFIRMED COMPLETE by boot 3 (see STAGE 2
  RESULT + PANEL CORRECTION + FREEZE FOUND + STAGE 2 COMPLETE above). Kernel reaches BSD root
  matching (`Waiting on <IOMedia, Apple_HFS>`) on alioth; blocks there only because no iOS root
  exists yet. Boot 1's scramble = our wrong sweet-fbcon panel values; boot 1's reset did NOT
  reproduce in boots 2/3 (GUESS: tied to the bad scramble-era ADT; unconfirmed, non-blocking).

### >>> DRIVER PORTS 0082 + 0083 (2026-10-22, CI running) <<<

**Patches written, validated locally, committed and pushed - ONE CI run for the batch:**
- `0082-sweet-alioth-keys.patch` (commit 3fdf6de): `bsd/conf/files` entry, new `bsd/dev/alioth_keys.c`
  (alioth_board() = SecureDTLookupEntry("/") + root "compatible" scan for "xiaomi,alioth", cached;
  PON 0x008/0x0810 power+vol-down, vol-up = PM8150 GPIO6 PPID 0x0c5/RT 0xc510), sweet_ufs.c attach
  gates `alioth_keys_init()` vs `sweet_keys_init()` on alioth_board().
- `0083-sweet-alioth-touch-rail.patch` (commit 0c69026): new `bsd/dev/alioth_touch.c` (FT3698 over
  SPI on QUP wrap0 SE4 0x990000; GCC WRAP_CLK_ENA 0x52008 bit 14; RCG 0x174d0; **TLMM 0x0f000000**
  - first draft had 0x03f00000, fixed against live.dts `pinctrl@f000000` before generating the
  patch; SOUTH bank reset 33/irq 39/vddio 69, NORTH bank qup4 pins 8-11; polled GENI FIFO duplex,
  FTS read frame [addr_hi,addr_lo,len,0x0A] data at rx[4]; power = reset low -> GPIO69 high ->
  `sweet_rpmh_vreg_enable("ldoc10",3000)` -> mux -> reset pulse -> probe 0xa3/0x9f (expect
  0x54:0x52)) + sweet_ufs.c touch gate (sweet's lito-only touch must not run on kona) +
  sweet_rpmh.c kona cmd-db fallback: sweet's locator 0x0c3f000c is `qcom,ddr-stats` on kona, so
  alioth uses live.dts constants **0x80860000/0x20000**; RSC 0x18220000 / TCS 0x18220d00 / drv-id 2
  / TCS geometry are IDENTICAL on kona (rpmh-rsc.c tcs-config: ACTIVE 2) and stay as they are.
- Tool fix (commit f95f246): `tools/xnu-cc.py` now honours `XNU_CC_CLANG` (this box has no
  ~/swift Apple-fork clang; used XNU_CC_CLANG=/usr/bin/clang, clang 23.1.3).
- **LOCAL VALIDATION PASSED:** `patch -p1` of 0082+0083 onto a pristine pre-0082 copy of the
  ci-buildtree reproduces the edited tree byte-for-byte; `tools/xnu-cc.py` (compile log =
  `gh run view --log 39158169212 -R dipa-studio/ios-sweet`, the run our buildtree came from)
  reports **0 of 1 files failed** for alioth_keys.c, alioth_touch.c, sweet_ufs.c, sweet_rpmh.c.
  There is NO research/check-patch-order.py in this repo; CI copies xnu/patches/*.patch into
  dxb/patches/ and applies them lexicographically (0082 < 0083, order correct).
- **CI: run 39823118780 on nurako/ios-sweet — SUCCESS** (`gh workflow run xnu.yml -R nurako/ios-sweet`,
  workflow_dispatch; push went to remote `fork` - origin still points at dipa-studio/ios-sweet and
  is not writable by nurako). Kernel artifact pulled: xnu/out/kernel.development.sweet
  (17222856 B, SHA256 a717a162...; `_alioth_board`/`_alioth_keys_init`/`_alioth_touch_init` present
  in the symbol table, "ALIOTH KEYS: ..." strings in the binary - the patches really compiled in).
- **BOOT 4 (2026-10-22 ~23:13, fastboot boot of the 0083 image, nothing flashed):** image
  shim/out/shim-boot-alioth.img (17645568 B) = kernel 0083 + alioth.adt + cmdline
  `debug=0xc serial=3 cpus=1 keepsyms=1 sweettouch=1 sweetkeys=1`. Sent + booted OK; the phone had
  come out of the boot-3 root-wait freeze on its own (was in Android, `adb reboot bootloader` used).
  AWAITING the user's screen photo / volume-button test - keys init at UFS attach, touch at +45 s
  (sweettouchdelay default).
- Boot-args for the first input test: `sweetkeys=1 sweettouch=1` (+ `sweettouchdelay=N`, default
  45 s; `sweettouchirq=1` optional). Watch for `ALIOTH KEYS:` / `ALIOTH TOUCH:` lines (fw proto,
  FIFO depths, GCC cfg/dfs, TLMM readbacks, chip-id actuals, first 63-B event).
- For a later stage (userland): https://github.com/oosexgang/hackios-xnu-userland (xnu userland
  repo provided by the user; not needed for the kernel-driver stage).

**UNFINISHED / NEXT (rough order):**
- ~~BLOCKER = XNU kernel~~ RESOLVED 2026-10-22: kernel + build tree pulled from CI run #94 (see
  STAGE 2 RESULT). Kernel at xnu/out/kernel.development.sweet; tree at research/ci-buildtree/xnu.
  Pipeline proven end-to-end: mkadt --board alioth --highmem -> mkpayload -> build.sh <payload> ->
  fastboot boot shim/out/shim-boot-alioth.img.
- ~~Immediate next step: boot the CPU-compat-fix image~~ DONE 2026-10-22 boot 3: SWEET CPU lines
  + copyright + root-wait all confirmed (see STAGE 2 COMPLETE above). Stage 2 closed.
- ~~Next concrete work: driver ports~~ DONE 2026-10-22: 0082 (keys) + 0083 (touch/rail) written,
  locally validated and pushed - see DRIVER PORTS 0082 + 0083 above; CI run 39823118780 building.
  Remaining: pull the kernel artifact, boot it and iterate on the `ALIOTH KEYS:`/`ALIOTH TOUCH:`
  diagnostics. (0010 panel + 0061 canvas need no alioth change - see PANEL CORRECTION.)
- **Push/GitHub DONE 2026-10-22:** forked to nurako/ios-sweet, rebased onto upstream 067c9b3
  (MIT License; no patch changes), pushed main (4 commits). The push deliberately did NOT touch
  xnu/patches/** so no CI run fired. CI via `gh workflow run xnu.yml -R nurako/ios-sweet`
  (inputs default macos 13.5 / DEVELOPMENT / SWEET). gh signed in as nurako.
- Stage 4 (Apple logo/lock) needs the iOS root: IPSW -> HFS -> flash into userdata (no GPT
  changes; approved in principle 2026-10-15, but confirm the concrete step with the user first -
  currently ON HOLD, "Need to think about it").
- Minor: shim auto-reset lands in Android not fastboot (IMEM 0x146bf65c verified correct; GUESS
  PSCI reset bypasses imem - try PSHOLD-only). Non-blocking.

# ===== SWEET DEVICE (Redmi Note 10 Pro) below - unchanged =====

### >>> UPDATE 2026-10-18 (read first, then the 10-17 handoff below) <<<

**STATE at end of 2026-10-18 (evening):**
- On the phone: userdata = **image v15** (`/run/media/dipa/android/ios-sweet-ipsw/ios16-root-20H392-v15.img/.simg`; = v14 + `/private/var/preferences/SystemConfiguration/preferences.plist` with one network service "USB Ethernet": Interface DeviceName ue0 Type Ethernet, IPv4 Manual 192.168.7.2/24 router 192.168.7.1, DNS 1.1.1.1 8.8.8.8, set "Automatic" as CurrentSet). Fallback image v14 (v12/v13 deleted).
- Kernels: **0078** = all 8 cores (`cpus=8`, cpu6/7 = A76, homogeneous SMP; mkadt now emits 8 CPU nodes; ADT `shim/out/sweet-0078hi.adt`); **0079** = display off/on via IOMFB selector 12 kern_RequestPowerChange(state) (fade over 6 vsyncs, then black; verified: power button gives "SWEET FB: display off/on"); **0080** = `SWEET NET: <proc> route add/delete/change ...` and `... add/delete address ...` trace (built, `shim/out/shim-boot-0080s.img`, NOT booted yet).
- **Internet over USB: not working yet.** Host side is ready (temporary iptables: FORWARD accept for 192.168.7.0/24 + MASQUERADE, comment "ios-sweet"; lost on host reboot). With v15 the phone sent no DNS and no outbound traffic (only mDNS/ARP) -> configd probably did not apply the service (or did, without default route/DNS). Next: boot 0080s on v15, watch `SWEET NET` lines (does configd add 192.168.7.2 / default route on ue0?). If configd ignores ue0 (not an IOKit IONetworkInterface; configd 1241.140.6 source in `research/configd-1241`, SCNetworkInterface createInterface needs IONetworkInterface -> controller (IOMACAddress, SelfNamed) -> bus), add IOKit stand-ins and/or rename the ifnet to en*.
- Live log listener (`nc -ukl 5140`) may still be running, writing `logs/live-0078s.txt`.

**LIVE LOG over USB (0077, boot 0077s): no more recovery round-trips.** Boot an image with `sweetusb=2`, run `tools/sweet-usbnet.sh logs/live-NAME.txt` on the PC: it waits for the phone's CDC-ECM interface, sets 192.168.7.1/24 (sudo) and prints/saves the kernel console the phone streams every 100 ms as UDP to 192.168.7.1:5140 (starts with the last 64 KiB). `ping 192.168.7.2` checks the link. Current image: `shim/out/shim-boot-0077s.img` (kernel 0077, ADT sweet-0069hi, cpus=6, sweetfb_noconsole=1, sweetfb_hz=30, sweetusb=2). The recovery pull (`tools/sweet-log-pull.sh`) is still the way after a panic/hang before USB comes up.

**🎉 USB networking works (boot 0076s, 18:24 local): `ping 192.168.7.2` from the PC answers in ~1 ms, 0 % loss (200-packet burst, 1500-byte frames, 512/1024-byte frames).** 0075: CDC-ECM function (bulk 0x81/0x01, interrupt 0x82 NETWORK_CONNECTION; host MAC 02:00:5e:77:ee:01) + kernel ethernet ifnet `ue0` (legacy output, header strip like if_fake) with 192.168.7.2/24 set from the kernel (proto_plumb + SIOCAIFADDR on an in-kernel socket). 0076: received frames into one cluster mbuf (mbuf_allocpacket gave a first mbuf of length 0 -> panic "Failed mbuf validity check: len -14"). Host side (Linux cdc_ether, interface `enp0s20f0u3u1`): `nmcli dev set IF managed no; sudo ip addr add 192.168.7.1/24 dev IF; sudo ip link set IF up`. Boot image `shim/out/shim-boot-0076s.img` (`sweetusb=2`). iOS itself does not see ue0 yet (configd needs an IONetworkInterface in IOKit).

**USB device mode works (boot 0074s, 17:45 local): the host enumerates the phone at high speed as `1209:0001 ios-sweet "Sweet iOS (USB bring-up)"`.** 0072 read-only probe: ABL leaves the USB30_PRIM GDSC and all 7 USB clocks on, DWC3 v3.20a (GSNPSID 0x5533320a) in device mode (GCTL 0x00112000), halted (DCTL RUN_STOP 0, DSTS 0x00d3de04), event buffer still at ABL's 0xfdfc8000, QUSB2 PHY alive. 0073 (`sweetusb=2`): DCTL soft reset, own event buffer (polled, interrupt masked), ep0 DEPSTARTCFG/SETEPCONFIG/SETTRANSFRESOURCE, setup TRB, RUN_STOP; control-transfer state machine as Linux ep0.c; descriptors: vendor class, no data endpoints. It ran but no event came: **0074** forces the VBUS session in the Qualcomm wrapper (QSCRATCH 0xa6f8800: HS_PHY_CTRL |= UTMI_OTG_VBUS_VALID(20)|SW_SESSVLD_SEL(28), SS_PHY_CTRL |= LANE0_PWR_PRESENT(24), as Linux dwc3_qcom_vbus_override_enable) -> connect + enumeration. Image `shim/out/shim-boot-0074s.img`. Black Phone app: main thread waits in -[VMVoicemailManager fetchAccounts] (sync XPC; voicemail needs the modem).

**Navigation works (boot 0071s on v14, log `logs/boot-0071s.txt`):** swipe up from the bottom edge returns to the home screen; app switcher works. Two fixes: **0070** pid_hibernate (syscall 435 was nosys on the macOS config -> SIGSYS killed SpringBoard in -[SBToAppsWorkspaceTransaction _didComplete] when an app left the foreground; the only CONFIG_EMBEDDED-only entry in syscalls.master); **0071** touches starting within 48 px of an edge carry kIOHIDDigitizerEventFromEdgeTip (UIKit `_UIEventHIDTouchEdgeTypeForHIDEvent` reads the digitizer EventMask 0xb0007 bits 0x800/0x1000/0x2000/0x40000). Diagnosed, not fixed: Settings (Preferences) SIGTRAP in PodcastsUI func_1cdc47c58: force-unwrap of `URL.volumeTotalCapacity` (nil on our HFS+ root). Phone/Photos/Messages show black (MobilePhone launches, no crash) - next: stack samples via boot-arg `sweetsample=MobilePhone,MobileSlideShow,MobileSMS,SpringBoard` (image `shim/out/shim-boot-0071s.img`).

**🎉🎉 MILESTONE 2026-10-18 ~15:30 local: iOS 16.7 SPRINGBOARD HOME SCREEN ON THE PHONE** (boot `shim/out/shim-boot-0069s.img` = kernel 0069 + ADT `shim/out/sweet-0069hi.adt`, image **v14**; log `logs/boot-0069s-v14-HOMESCREEN.txt`). Home screen with a few apps, Settings opens, Control Center / lock screen / notification center work, touch + buttons work, 6 A55 cores (`cpus=6`), `sweetfb_noconsole=1 sweetfb_hz=30`. Known issue: cannot leave Settings (home gesture / AssistiveTouch home do nothing) - to investigate.
What it took today (in order): 0058 HID services (Apple IOHIDFamily-1915 user client), 0059 iPhone X identity (hw.product etc.), 0060 SPMI keys + GENI touch, 0061 1125x2436 presented display, 0062 RPMh L11C touch power + IOPMPowerSource battery, 0063 GENI FIFO packing (Goodix GT9896), 0064 PRIV_WORK_INTERVAL grant (SpringBoard "Failed to create work interval"), 0065 SMP via PSCI (6 A55), 0066 crash map regions, 0067 console mute without cons_ops write, 0068 IOSurface lookup of an already-mapped surface returns base -1 (backboardd snapshot crash), 0069 UFS log flush 10 s. Image v13: CommCenter removed from launchd.plist, BKNoWatchdogs. **Image v14** = v13 + Setup skipped (`/var/mobile/Library/Preferences/com.apple.purplebuddy.plist` SetupDone/SetupFinishedAllSteps true, SetupVersion 11, daemonizeNeedsToRun false; purplebuddy.notbackedup mini-buddy flags false; managedconfiguration.notbackedup LockdownActivationIndicatesCloudConfigurationAvailable false; springboard MCForceShowCloudConfigurationUI false) + mobileactivationd data ark seeded (`/private/var/containers/Data/System/D90C94C4-F94E-4FCF-8A28-A93BE3846D8E/Library/internal/data_ark.plist`, -ActivationState Activated etc.) + MediaToolbox D22/D221/Default SubServerConfiguration StartRecorderServer=false (mediaserverd crash loop: portrait-filter prewarm called NULL GL). **Activation:** ADT /chosen certificate-production-status 0, effective-production-status-ap 0, certificate-security-mode 1, effective-security-mode-sep 1 -> mobileactivationd's native Hactivation branch (Codex `codex/activation/report.md`; alternative 4-byte daemon patch documented there). Fallback image v13; v12 deleted.

**🎉 TOUCH WORKS (boot 0063u on image v13, 2026-10-18 ~13:15 local):** tapping (i) on Setup's Hello opens the device-info sheet; swipe-up is recognised (spinner, then back to Hello - under investigation). Chain: RPMh L11C vote (0062, `bsd/dev/sweet_rpmh.c`) -> GT9896 @0x5d on GENI SE7 (0063 fixed FIFO packing: register address went out byte-swapped) -> sweet_hid_touch -> SweetHIDTouch -> backboardd. Battery icon OK (0062 SweetBattery IOPMPowerSource, static 100 %). **Image v13** (= v12 + CommCenter jobs removed from launchd.plist + `BKNoWatchdogs`=true and `FBLaunchWatchdogExceptions{com.apple.purplebuddy:100}` in /var/mobile/Library/Preferences/com.apple.springboard.plist): Setup no longer killed by the scene-create watchdog (it blocked in CoreTelephony getSubscriptionInfo -> CommCenter, Codex `codex/setup/report.md`; that report also lists how to skip Setup: SetupDone/SetupFinishedAllSteps/SetupVersion=11 in com.apple.purplebuddy.plist + activation check). v9 deleted, fallback = v12. Input latency ~1 min with 1 CPU -> Codex task 11 = SMP via PSCI (`codex/smp/`).

**INPUT WORKS (boot 0060u on a freshly flashed v12, log `logs/boot-0060u.txt`):** power, volume up, volume down reach iOS (PMIC -> sweet_keys.c -> SweetHIDButtons -> backboardd). Power locks/unlocks (screen "off" shows the kernel console because the panel never really turns off). **Device identity fixed: iPhone X** (home indicator, Face-ID-style Setup). Earlier test (0059u, `sweethidtest=15` fake Home presses) advanced Setup from Hello to the language list.
- **0058** HID: `iokit/Kernel/arm/hid/`: IOHIDEventServiceUserClient + IOHIDEventServiceQueue + IOHIDEvent compiled UNCHANGED from Apple IOHIDFamily-1915.140.3 (= exact version of the iOS 16.7 IOHIDLib, clone in `research/iohid-1915`) over our minimal IOHIDEventService (SweetHID.cpp: SweetHIDButtons consumer page 0x0C power 0x30 / vol 0xE9/0xEA / menu 0x40; SweetHIDTouch digitizer collections). C hooks `sweet_hid_key(key, down)` (0 power, 1 vol+, 2 vol-, 3 home) and `sweet_hid_touch(finger, down, x, y)`. HID logs go to IOLog. Boot-arg `sweethidtest=N` = fake Home press every N s.
- **0059** identity: hw.machine/hw.model/hw.target/hw.product from the ADT (macOS-config kernel used to answer "iPad8,6"/"Redmi Note 10 Pro"). mkadt: root compatible `D22AP|iPhone10,3|xiaomi,sweet|...`, model iPhone10,3, target-type D22, `/product` copied from the real D22AP device tree (`research/ipsw-x/d22ap.adt`, extracted from the IPSW, NOT in git), `/buttons home-button-type 2`. Codex report `codex/mg/report.md`: MG ProductType = sysctl **hw.product** (unrecognized -> iPod), HWModelStr = hw.target, HomeButtonType = `/buttons/home-button-type`; disk cache `/private/var/containers/Shared/SystemGroup/systemgroup.com.apple.mobilegestaltcache/Library/Caches/com.apple.MobileGestalt.plist` (keyed by build + UUID only -> stale iPod answers survived; reflashed clean v12 to clear it).
- **0060** drivers by Codex (`codex/input/hw-report.md`): `bsd/dev/sweet_keys.c` (SPMI arbiter v5 observer reads, PON 0x810 bits KPDPWR/RESIN SID0, PM6150L GPIO2 SID4 0xc110; works), `bsd/dev/sweet_touch.c` (GENI SE7 I2C @0xa84000, starts 45 s after boot). Touch result: SE7 fw ok (proto 3) but **0x5d and 0x38 both time out -> touch IC unpowered** (L11C LDO needs an RPMh vote). Codex task 8 = RPMh client (`codex/rpmh/`), task 7 = battery (`codex/battery/`).
- **0061** (CI 39117078444): red status bar "rdar:45025538" = UIKit "No status bar visual provider for screen" (360x800 pt is no real iPhone). AppleCLCD now presents **1125x2436** (iPhone X) and shows the centered 1080x2400; touch mapped the same; ADT canvas 1125x2436. `sweetfb_native=1` reverts.
- Images: `shim/out/shim-boot-0060b.img` (0060 + /buttons ADT `sweet-0060hi.adt`). Next: 0061 image with ADT from current mkadt.

### >>> HANDOFF 2026-10-17 late (read this first) <<<

**STATE: iOS 16.7 Setup.app "Hello" screen is ON THE PHONE** (boot `shim/out/shim-boot-0057u.img` on image v12). Photo `/run/media/dipa/android/ios-sweet-work/MILESTONE-setup-hello-2026-10-17.jpg`. SpringBoard + backboardd + Setup run; nothing crashes in the GUI path. Remaining crash/relaunch loops: installcoordinationd (should be fixed by 0057, unverified), mediaserverd (VirtualAudio removed in v12, unverified), mobileactivationd (~100/boot, not analysed), bluetoothd + fairplayd.H2 relaunch constantly (no hardware).

**What is on the phone now:** userdata = image **v12** (`/run/media/dipa/android/ios-sweet-ipsw/ios16-root-20H392-v12.img` + `.simg` + `.sha256`; v9 kept as fallback, v8/v10/v11 deleted or superseded). Kernel **0057** (`xnu/out-0057`, CI `39067532732`). ADT **`shim/out/sweet-0057hi.adt`** (QEMU twin `research/q0057-hi.adt`). Boot image **`shim/out/shim-boot-0057u.img`**. Boot args: `debug=0xc serial=3 cpus=1 keepsyms=1 -enable_kprintf_spam -noprogress rd=ufsroot0 unentitled_ios_sim_launch=1 ignition_level=1 wdt_test=no_user_checkin ufsrw=1 rootrw=1 launchd_unsecure_cache=1 wdt=-1`.

**Build a phone image** (kernel K, ADT A): `python3 tools/mkpayload.py $K $A shim/out/payload-X.bin --cmdline "$B" && (cd shim && ./build.sh ../shim/out/payload-X.bin && cp out/shim-boot.img out/shim-boot-X.img)` then check `python3 tools/unpack_bootv2.py shim/out/shim-boot-X.img shim/out/check-X && cmp shim/out/check-X/ramdisk shim/out/payload-X.bin`. QEMU smoke test: `python3 tools/mkpayload.py $K research/q0057-hi.adt $S/csq/payloadX.bin --ramdisk $S/csq/root-fork.img --cmdline "debug=0xc serial=3 cpus=1 keepsyms=1 -enable_kprintf_spam -noprogress rd=md0"` + `PATH=~/swift/usr/bin:$PATH python3 tools/qemu-sweet.py ... --secs 40 --kernel $K --fail-on-panic` (S = scratchpad; root-fork.img lives in the session scratchpad csq/ dir and may be gone in a new session).

**Kernel workflow:** edit `research/bt28/xnu/...` (keep the pre-edit copy in `research/preNNNN/`), syntax check `python3 tools/xnu-cc.py research/run28.log research/bt28 <file>`, make `xnu/patches/NNNN-*.patch` with `diff -u pre bt28 | sed` path rewrite, add new/changed files to `research/check-patch-order.py` list, run it (must say applied + MATCH), commit + push -> GitHub Actions `xnu` builds (~8 min) -> `gh run download <id> -R dipa-studio/ios-sweet -n xnu-kernel -D xnu/out-NNNN`. **Repo is PUBLIC since 2026-10-17** (private macOS runner minutes ran out: "recent account payments have failed"); public = free runners. Commit trailer: only `Co-Authored-By: dipa-studio <183933817+dipa-studio@users.noreply.github.com>`.

**Phone workflow (user does buttons, Claude runs commands):**
- Boot test kernel: phone in fastboot -> `fastboot boot shim/out/shim-boot-X.img`. NEVER `fastboot getvar`.
- **Read logs WITHOUT filming:** after a test the user holds Power+VolDown -> fastboot -> `fastboot boot recovery/recovery.img` (OrangeFox, temp) -> wait for `adb shell true` -> `tools/sweet-log-pull.sh /run/media/dipa/android/ios-sweet-work/logs/<name>.txt` (reads the 4 MiB console ring the kernel keeps in the last 1025 blocks of userdata; patch 0047). Then `adb reboot bootloader` brings the phone back to fastboot without the user.
- **Flash a root image:** `fastboot flash -S 512M userdata <img>.simg` (7 min, 25 chunks). After a big flash the Xiaomi ABL fastboot hangs: next `fastboot boot` stalls at "Sending" -> the USER must re-enter fastboot by hand (Power+VolDown). Do not retry commands against the hung ABL. A flash right after `adb reboot bootloader` once failed on chunk 1 (USB protocol error): just retry. User must NOT unplug during flash (once interrupted at 25/25 -> reflash).
- **Edit the phone root without reflashing (same-length only):** find the file's raw offset in the local image (it is one extent; search the image for its first 4 KiB), compare with `adb exec-out dd if=/dev/block/sda34 ...`, then `adb push` changed 4 KiB blocks and `dd of=/dev/block/sda34 seek=... conv=notrunc,fsync`, read back. Recovery kernel has no hfsplus.
- **Pull the whole phone root** (12 min): `adb exec-out "dd if=/dev/block/sda34 bs=1048576 count=16384" > img`; mount ro with udisksctl or `sudo mount -t hfsplus -o loop,ro`. To write into a pulled image: `sudo fsck.hfsplus -fy` first (volume is never cleanly unmounted -> Linux mounts ro even with -o force), then `sudo mount -t hfsplus -o loop,force`.
- Making images: copy latest img with `cp --sparse=always`, mount rw with force, change, `sync; umount`, `sha256sum`, `img2simg`. Keep only the latest image + one fallback on the SSD (/home is ~98% full; big work files live in `/run/media/dipa/android/ios-sweet-work/`, old kernels/images archived in `.../ios-sweet-work/archive/`).

**Diagnostics built into the kernel (all SWEET-only):** persistent console log (0047, boot-arg sweetlog=0 off; flush every ~1 s); `|name| text` copies of /dev/null writes for processes in `sweetnull` (default backboardd,SpringBoard; 0048); `IOK name:` IOKit lookup/open trace for `sweetiolog` (default backboardd,SpringBoard; 0049/0054, 400 lines max); `SWEET Sandbox: proc op N` (0050); `STR ...` heap text dump on SIGABRT/SIGTRAP for `sweetscan` (default backboardd,SpringBoard; 0051/0053) - this is how NSException/BSAssert reasons were found; `SMP name tN pc .. bt ..` user stack sampler for `sweetsample` (default SpringBoard,backboardd; first at 90 s then every 120 s, 40 samples, 16 frames; 0054/0055); `SWEET FB: N swaps` every 1000 swaps; `CRASH name ...` crash reports (0043/0044). Symbolicate cache addresses with `ipsw dyld a2s research/dsc/dyld_shared_cache_arm64 <addr - slide>`; main-binary addresses: addr - mh + 0x100000000.

**Patches added today (0046-0057, all CI-built):** 0046 IOSurface (IOCoreSurfaceRoot) + IOMobileFramebuffer (AppleCLCD on /arm-io/disp0) + arm-io nubs; 0047 persistent log; 0048 /dev/null tee; 0049 IOKit trace; 0050 permissive "Sandbox" MAC policy; 0051/0053 heap text on crash; 0052 RENAME_SWAP via exchangedata on HFS; 0054/0055 sampler, swap counter, AKS selectors 35 (extended device state = 17) and 101; 0056 panel copy from the vsync timer at 10 Hz (sweetfb_hz) instead of every swap; 0057 no config_ext_resolver (ACL group entries resolve without memberd). ADT (tools/mkadt.py): /arm-io/disp0, /chosen/display-scale 3, /chosen/unique-chip-id (synthetic 0x5357454554000001) + chip-id 0x8015 -> IOPlatformUUID A9683613-3704-53F2-95D0-98A8FB574E78. Image v9-v12: /private/var/containers/{Bundle,Data/System,Shared/SystemGroup,Temp}; launchd.plist StandardOut/ErrorPath renamed to ...PatX (pointing jobs at /dev/console stops them launching: EACCES); v12: LastSystemVersion=20H392 in plain /var/mobile/Library/Preferences/com.apple.migration.plist (stops the 1-hour data migration that ran every boot), VirtualAudio.plugin moved to /Library/Audio/Plug-Ins/HAL.disabled/.

**Codex helper** (`codex exec --skip-git-repo-check -m gpt-6.1-sol -c model_reasoning_effort=high -s workspace-write -C /run/media/dipa/android/ios-sweet-work/codex -o OUT "$(cat task.md)" < /dev/null`, run detached with setsid nohup; config already defaults to gpt-6.1-sol high). Reports in `/run/media/dipa/android/ios-sweet-work/codex/`: mediaserverd-report.md, installcoordinationd-report.md (-> 0057), ufs-performance.md (ranked UFS speed plan), **ufs/0058-sweet-ufs-faster.patch** (READY, not yet applied: ufslogsecs default 10 s log flush batching, optional ufscache=1 directional cache ops, optional ufswait=1 spin-then-sleep; syntax-checked, host-stub verified; see ufs/README.md). Apply it as patch 0058 after review.

**Claude safety-classifier note:** several messages about QuartzCore renderer selection / writing an HFS reader tool were cut off by an automatic classifier (false positives, user agrees). Keep those topics short or let them be; they are not blockers now (rendering already works).

**NEXT STEPS (in order):**
1. **Input** (Setup stuck on Hello): touch + power + volume as IOHIDEventService/IOHIDDevice services backboardd matches (log shows backboardd matching IOHIDDevice with DeviceUsagePairs and IOService with HIDServiceSupport=true). Phone hardware: Goodix/Focaltech touch over I2C/SPI (check live DT `dtb/`), buttons via PMIC (pon) and GPIO keys. Start with a fake HID service (e.g. power button via a timer or boot-arg) to learn the ABI, then real drivers.
2. **Device identity**: MobileGestalt reports iPod + Home button. Add /product node / product-type (iPhone10,3, D22AP), device class iPhone, home-button-less (Face ID) properties in mkadt; find exact MG keys (MGIOMFBSupport.c, `IODeviceTree:/product` lookups seen in backboardd trace).
3. **Battery**: AppleSmartBattery/IOPMPowerSource style service (status bar shows empty red battery).
4. Apply Codex 0058 (UFS speed), consider cpus>1, check whether installcoordinationd/mediaserverd loops are gone, analyse mobileactivationd.
5. Hide kernel console over the GUI when not debugging: boot-arg sweetfb_noconsole=1 (but then panics are not on screen).

- **🎉 MILESTONE: iOS GUI ON THE PHONE - Setup.app "Hello" screen (2026-10-17 ~21:30 UTC, boot 0057u on image v12).** Photo: `/run/media/dipa/android/ios-sweet-work/MILESTONE-setup-hello-2026-10-17.jpg` (animated "dobar d(an)" hello lettering, status bar "iPod" + battery icon, bottom "Pritisnite Home za otvaranje" = "Press Home to open" (locale hr), (i) button). Rendered by iOS 16.7 SpringBoard/Setup through CoreAnimation -> backboardd -> kernel IOSurface (IOCoreSurfaceRoot) -> kernel AppleCLCD swaps -> ABL panel memory. What made it: data migration finally skipped (v12: `LastSystemVersion` 20H392 in the plain `/var/mobile/Library/Preferences/com.apple.migration.plist`; ADT `/chosen/unique-chip-id` + `chip-id` for IOPlatformUUID), 0057 (no ext resolver -> ACL containers work), plus everything before (0046 display/IOSurface, 0050 Sandbox policy, display-scale 3, containers dirs, RENAME_SWAP, AKS 35/101, 10 Hz present).
  **Missing (next work, in rough order):**
  - **Input: no touch, no power button, no volume buttons** (no HID drivers; backboardd looks for IOHIDDevice / HIDServiceSupport services). Setup is stuck on "Hello".
  - **Device identity: it thinks it is an iPod with a Home button** (status bar "iPod", "Press Home to open"): MobileGestalt has no product/model identity (no /product node, product-type, etc.) - give it iPhone10,3 / home-button-less (Face ID class) identity.
  - **No battery detection** (no battery/charger/PMIC service; status bar battery shows empty/red).
  - Locale came up Croatian (hr) - harmless.
  - Performance: cpus=1, polled UFS (Codex UFS patch in progress: `codex/ufs/`), backboardd presents at 60 Hz.
- **README refreshed (2026-10-17):** read the full notes and updated the public overview through patch 0045, v7 hardware observations and prepared v8 diagnostics. Documents real Apple userspace, the missing display/IOSurface GUI work, limited security services, highmem, persistent userdata root, current tooling and build examples. Documentation only; no kernel build, tests, flashing or phone boot performed.

- **v11 still migrated (boot 0056u, 20:32 UTC, `logs/boot-0056u-v11.txt`).** On iOS kCFPreferencesCurrentHost lands in the plain plist: all DMEnvironment setters (setLastBuildVersionPref, setUserDataDispositionPref, ...) use CurrentHost and the phone's `/var/mobile/Library/Preferences/com.apple.migration.plist` holds DMUserDataDisposition; datamigrator's XPC service runs with `_RoleAccount: mobile`. **Image v12** = v11 + `LastSystemVersion` = 20H392 added to that plain `com.apple.migration.plist` (keeps DMUserDataDisposition, 501:501 0600) + `/Library/Audio/Plug-Ins/HAL/VirtualAudio.plugin` moved to `/Library/Audio/Plug-Ins/HAL.disabled/` (Codex: stops the mediaserverd SIGSEGV loop; untested). **installcoordinationd loop explained (Codex `codex/installcoordinationd-report.md`):** os_crash "Failed to create data directory" EACCES for `/private/var/containers/Shared/SystemGroup/systemgroup.com.apple.installcoordinationd/Library/InstallCoordination`: `Library`/`Library/Caches` in the container are ACL-only (uid/gid 0xfffffffe, mode 0000, ACE for group GUID ...012B = gid 299 systemusers); with `config_ext_resolver` the kernel asks an identity resolver (memberd/opendirectoryd) that iOS does not run -> EWOULDBLOCK -> ACE skipped -> EACCES. **Patch 0057**: drop config_ext_resolver from FILESYS_BASE (compatibility UID/GID<->GUID mapping is used instead), likely fixes other ACL-protected containers too. Codex task 3: UFS driver performance design (`codex/ufs-performance.md`).
- **mediaserverd SIGSEGV loop explained (Codex report `/run/media/dipa/android/ios-sweet-work/codex/mediaserverd-report.md`):** the fault (FAR 0x390) is in the HAL plug-in `/Library/Audio/Plug-Ins/HAL/VirtualAudio.plugin/VirtualAudio` (ApplyBeamFormerPreference <- VirtualAudio_PlugIn::SetPropertyData <- HALS_AHPPlugIn::ObjectSetPropertyData <- AudioObjectSetPropertyData <- MediaExperience vaemVADSerializationListener): the default virtual audio device ('vdef', VirtualAudioDevice_Default) does not exist (no audio hardware/driver, no /product/audio). Proposed workaround for GUI bring-up: move VirtualAudio.plugin out of /Library/Audio/Plug-Ins/HAL/ in the next root image (untested). v11 reflashed OK after an interrupted flash (USB unplugged at chunk 25/25). Codex task 2: installcoordinationd crash loop.
- **ROOT CAUSE of the endless migration: no IOPlatformUUID (2026-10-17).** datamigrator's `-[DMMigrator isMigrationNeededWithBuildVersion:lastBuildVersion:clientPID:]` gets lastBuildVersion from `-[DMEnvironment lastBuildVersionPref]` = `CFPreferencesCopyValue("LastSystemVersion", "com.apple.migration", kCFPreferencesCurrentUser, kCFPreferencesCurrentHost)` -> a ByHost file. The phone had `/var/mobile/Library/Preferences/com.apple.migration.plist` (only DMUserDataDisposition) and NO `Preferences/ByHost` directory at all. On arm XNU publishes IOPlatformUUID (gethostuuid) only from `/chosen/unique-chip-id` (8 bytes) + `/chosen/chip-id` (4 bytes) (IOPlatformExpertDevice::generatePlatformUUID, called from IOPlatformExpert::start); the SWEET ADT had neither, so every CurrentHost preference write failed. Fix: mkadt adds `unique-chip-id` = 0x5357454554000001 (synthetic) and `chip-id` = 0x8015 -> UUID `A9683613-3704-53F2-95D0-98A8FB574E78` (same SHA1 namespace computation as the kernel). ADT `shim/out/sweet-0057hi.adt`, boot image `shim/out/shim-boot-0056u.img` (0056 kernel + 0057hi ADT, QEMU OK). **Image v11** = v10 + `Preferences/ByHost/com.apple.migration.<UUID upper and lower>.plist` {LastSystemVersion: 20H392} (501:501, dir 0755 files 0600). Flashing v11 2026-10-17 ~20:10 UTC. Codex (gpt-6.1-sol high) analysing the mediaserverd SIGSEGV loop in `/run/media/dipa/android/ios-sweet-work/codex/` (report `mediaserverd-report.md`).
- **v10 did NOT stop the migration (boot 0056n on v10, 19:18 UTC, `logs/boot-0056n-v10.txt`):** datamigrator + migrationpluginwrapper ran again, backboardd drew the progress UI (13000+ swaps in ~5 min). So `com.apple.DataMigration.plist`/LastSystemVersion is not the deciding input. What is known about the decision (datamigrator XPC service `DataMigration.framework/XPCServices/com.apple.datamigrator.xpc/com.apple.datamigrator`, strings): `Migration sentinel present. Migration necessary.` (sentinel `/private/var/datamigrator/migrate`, created and removed by datamigrator itself; absent in v10), `System build version changed from %@ to %@. Migration necessary.` / `...unchanged... not necessary`, `Disposition dictionary with build version %@ is out of date relative to current build version %@`, `SyntheticDidUpgrade`, DMUserDataDispositionManager; previous build source not found yet (not in the binary's plain strings; likely in DataMigration.framework's DMUserDataDispositionManager / preferences domain `com.apple.migration`). backboardd calls `DMPerformMigrationIfNeeded` and holds SpringBoard in `checkInAndWaitForDataMigration` until it returns. NEXT: find where the previous build version / disposition dictionary is stored (disassemble DataMigration.framework DMUserDataDispositionManager + datamigrator's isMigrationNeeded path), write it into the image; or get datamigrator's os_log out (OS_ACTIVITY_DT_MODE needs a launchd env change).
- **Data migration never records completion -> skip it (image v10, 2026-10-17).** Boot 0056n (18:16 UTC, `logs/boot-0056n.txt`, 30 min): 10 Hz panel copies, backboardd still presents at ~60 Hz (107k swaps), SpringBoard still in `BKSSystemShellService _checkIn` at sample 14. Every migration run takes 1+ hour on cpus=1 and repeats each boot. DataMigration decides from `/var/mobile/Library/Preferences/com.apple.DataMigration.plist` key `LastSystemVersion` (vs ProductBuildVersion 20H392); the pulled phone root (21:01 local) had NO such file. **v10** = that pulled phone state + fsck.hfsplus -fy (volume was marked not cleanly unmounted -> Linux mounts it read-only even with -o force; fsck found only hard-link counts + minor volume header, repaired) + `com.apple.DataMigration.plist` {LastSystemVersion: 20H392} (501:501 0600). `/run/media/dipa/android/ios-sweet-ipsw/ios16-root-20H392-v10.img` (+ .sha256, .simg); v8 files deleted, v9 kept as fallback.
- **Repo made PUBLIC (2026-10-17, user request) so GitHub-hosted macOS runners are free:** the 0056 CI run was refused ("recent account payments have failed or your spending limit needs to be increased"). Checked before: no device dumps, serials, IMEI or Apple binaries in the history (.gitignore keeps backup/, dtb/, recovery/, research/ out); commit author emails are public now. 0056 rerun `39056660104` passed -> `xnu/out-0056`, QEMU OK, image `shim/out/shim-boot-0056n.img` booted 18:16 UTC.
- **Boot 0055n (17:16 UTC, ~65 min, `logs/boot-0055n.txt`): migration bar reached 99% in ~30 min (was ~60), then crawled.** Root cause of the slowness: backboardd presents the progress UI at ~58 Hz (**167,000 swaps in ~48 min**) and AppleCLCD copied the full 10 MB frame into the panel on every swap -> ~600 MB/s memcpy on the single CPU (cpus=1), starving everything (polled UFS I/O too). Sampler (16 frames): **SpringBoard waits in `-[BKSSystemShellService _checkIn]`** (synchronous BSXPC call to backboardd, from FBSystemShellInitialize <- SBSystemAppMain) - backboardd holds the system shell check-in until the data migration ends, so the migration is the gate to SpringBoard UI. **Patch 0056**: swap only records the latest swap record; the vsync timer copies it to the panel every 60/sweetfb_hz ticks (default 10 Hz); `SWEET FB: N swaps` every 1000.
- **Boot 0054n (16:53 UTC, ~12 min, `logs/boot-0054n.txt`, patch 0054 sampler):** the data migration runs AGAIN on every boot (it completed once in the 0053s run) - completion is not being recorded. backboardd keeps swapping the progress UI (3700+ swaps in ~10 min, `SWEET FB: N swaps`). Sample during migration: SpringBoard main thread blocked in a synchronous XPC call (`mach_msg2_trap <- dispatch_mach_send_and_wait_for_reply <- xpc_connection_send_message_with_reply_sync <- -[BSXPCServiceConnectionMessage _sendSynchronously:] <- BSXPCServiceConnectionProxy ...`). Unsupported AKS selectors seen: 101 `aks_assert_consume`, 93 `aks_get_internal_info`, 34 `_aks_stash_load` (datamigrator), **35 `aks_get_extended_device_state`** (SpringBoard, chronod, remindd, searchd, symptomsd...). **Patch 0055**: AKS 35 answered like 17 (same DER device state), 101 succeeds; sampler backtraces 16 frames, 40 samples (~80 min).
- **MILESTONE: FIRST iOS PIXELS ON THE PANEL (boot 0053s long run, 15:33 UTC, ~60 min; photos IMG_20261017_183029/183222/183419; log `/run/media/dipa/android/ios-sweet-work/logs/boot-0053s-long.txt`, 407 KB, 1428 flushes).** The iOS data-migration boot screen (Apple logo + progress bar) was shown and the bar advanced to full in ~60 minutes. It is drawn by **backboardd through our kernel display path**: `SWEET SURF: backboardd create id 2/3 1080x2400 fmt 0x42475241 (BGRA) bpe 4 bpr 4352 size 10452992 keys 11`, IOSurface sels 9, 27, 5, 34 and traps 2/3 (lock/unlock), IOMFB SwapBegin (4) / SwapEnd (5, 1132-byte struct) / GetLayerDefaultSurface (3) / 68 / 55, then `SWEET FB: swap N layer 0 surface 2|3 1080x2400 ... a 0,0 1080x2400 b 0,0 1080x2400` alternating (double buffering; only the first 16 swaps are logged). Triggered by `com.apple.datamigrator` (AKS sels 101/93/34 return unsupported) and `com.apple.migrationpluginwrapper`. Probably ProgressUI-style CoreGraphics drawing into IOSurfaces (no GPU used). After the migration: SpringBoard and backboardd stay up (exec once each, no crash), nothing new drawn; crash loops only for mediaserverd, installcoordinationd, mobileactivationd (~108 each in the hour); bluetoothd and fairplayd.H2 relaunch constantly (no hardware). Kernel console text overlays the image (sweetfb_noconsole=1 would hide it).
- **MILESTONE: SpringBoard and backboardd both stay up (boot 0053s on v9, 15:29 UTC, `logs/boot-0053s.txt`).** With /chosen/display-scale = 3: `exec SpringBoard` once, `exec backboardd` once, no CRASH for either; MobileGestaltHelper reads IOMFB size/dot pitch; backboardd opens AppleCLCD (sels 57,15,22,29,33,79,74 as before). No IOSurface creates and no swaps: backboardd keeps polling `IOProviderClass IOAcceleratorES` (-> 0 found) and AGXAccelerator/IOAcceleratorESLegacy - no GPU, so no CoreAnimation renderer yet. Log goes quiet after ~47 s (only 47 flushes): the system idles. NEXT WALL: CoreAnimation rendering without a GPU (CPU path) so the window server produces frames.
- **SpringBoard's invalid mode = scale 0 (boot 0053n, 15:19 UTC, `logs/boot-0053n.txt`, heap scan):** `FBSDisplayMode cannot be configured as requested : <FBSDisplayMode: ...; infxinf@0x (1080x2400/0) 60Hz sRGB SDR>` - pixel size and 60 Hz are fine, scale is 0. libMobileGestalt (MGIOMFBSupport.c, sub_19c560a54) reads `display-scale` (u32, default 0) and `display-rotation` from **IODeviceTree:/chosen**, pixel size via IOMobileFramebufferGetDisplaySize (MobileGestaltHelper sel 8/28 in the log). mkadt now adds `/chosen/display-scale` = 3 (1080x2400 @3x = 360x800 pt). ADT `shim/out/sweet-0054hi.adt` (QEMU `research/q0054-hi.adt`), image `shim/out/shim-boot-0053s.img` = 0053 kernel + 0054hi ADT. Possible catch: MobileGestalt may have cached scale 0 in `/private/var/containers/Shared/SystemGroup/systemgroup.com.apple.mobilegestaltcache/...`.
- **MILESTONE: backboardd survives and opens the display (boot 0052n on v9, 15:07 UTC, `logs/boot-0052n.txt`).** No `CRASH backboardd`. It walks `IODeviceTree:/arm-io` children, matches IOMobileFramebuffer, `open AppleCLCD type 0 -> 0x0`, calls IOMFB selectors 57, 15, 22, 29, 33, 79 (GetBlock, out 1580/40), 74 (SupportedFrameInfo), 12, 6, 27, 17, 84, 50; opens IOCoreSurfaceRoot (sel 13); looks for AGXAccelerator / IOAcceleratorES / IOAcceleratorESLegacy (none, repeatedly), `IODeviceTree:/product` (none, repeatedly), `/buttons`, aop-smart-cover, IOPMrootDomain. No swaps yet. **SpringBoard now gets past display discovery** and dies (sig 5) in `-[FBSDisplayMode _initWithWidth:height:preferredScale:scaleOverride:refreshRate:gamut:hdr:rotation:virtual:validityCheck:]+580` <- `_initWithCADisplayMode:scale:rotation:` <- `FBSDisplayConfiguration _initWithImmutableDisplay:` <- `FBSDisplaySource initWithDisplay:` <- `FBSDisplayMonitor` (slide 0x14504000): "FBSDisplayMode cannot be configured as requested". Checks: width/height >= 2, preferredScale > 0, scaleOverride >= 0, refreshRate non-zero, valid gamut/HDR/rotation. Suspects: refresh rate 0 (IOMFB timing blocks answered with zeros) and/or scale 0 (MobileGestalt main-screen-scale; no /product node in the ADT). **Patch 0053**: heap text scan also on SIGTRAP and for SpringBoard (default sweetscan list backboardd,SpringBoard) to read the exact mode description.
- **Image v9 (2026-10-17) = v8 + `/private/var/containers/{Bundle,Data/System,Shared/SystemGroup,Temp}` (root:wheel 0755; on iOS these live on the data volume, absent from the rootfs) + launchd.plist with StandardOutPath/StandardErrorPath renamed to ...PatX (the in-place phone fix; daemons' stdout reaches the log via the 0048 /dev/null tee).** `/run/media/dipa/android/ios-sweet-ipsw/ios16-root-20H392-v9.img` SHA256 aa9f9139...6e67, `.simg` 12,145,303,864 bytes; written through `sudo mount -t hfsplus -o loop,force`. **Patch 0052** (`xnu/patches/0052-sweet-hfs-rename-swap.patch`, CI `39042761826` -> `xnu/out-0052`, QEMU OK, image `shim/out/shim-boot-0052n.img`): vn_rename falls back to VNOP_EXCHANGE when VNOP_RENAMEX(RENAME_SWAP) returns ENOTSUP for two regular files on one volume (HFS exchange swaps data and cnode descriptors = swap semantics). Flashing v9 started 2026-10-17 ~15:00 UTC.
- **backboardd EXCEPTION FOUND (boot 0051n, 14:41 UTC, `logs/boot-0051n.txt`, patch 0051 heap scan):** `*** Terminating app due to uncaught exception 'NSInvalidArgumentException', reason: '*** -[NSURL initFileURLWithPath:]: nil string parameter'`. First-throw stack (slide 0x337f0000): `+[NSURL fileURLWithPath:]` <- `-[BSSystemContainerForCurrentProcessPathProvider libraryPath]` <- `cachesPath` <- backboardd main+0x1d858 (StartWindowServer, shader cache path). BaseBoard: libraryPath = `BSSystemSharedResourcesDirectoryForIdentifier` = `BSSystemSharedDirectoryForIdentifier(id)` + "/Library"; that calls `container_system_path_for_identifier` (libsystem_containermanager -> `_container_legacy_lookup` -> containermanagerd XPC), which returned NULL (BaseBoard logs "Error getting shared system container ..."). With 0050 the sandbox denials are gone. containermanagerd.log.0 in the pulled (pre-0050) image: "Did not receive any persona attributes", "Expected to find at least one persona", notify_register_dispatch failed 9; `/private/var/containers` does NOT exist in the root image (on iOS it lives on the data volume). usermanagerd does create kernel personas 99/199/1000, but fails to save `/private/var/keybags/usersession.kb` and `persona.kb`: "Failed to atomically swap writing file: Operation not supported (45)" (HFS has no RENAME_SWAP). NEXT: create `/private/var/containers` (and check what containermanagerd needs for system group containers), fix or emulate RENAME_SWAP on HFS, then re-check backboardd.
- **Disk housekeeping (2026-10-17):** /home was at 4 GiB free. Moved (not deleted) `xnu/out-0010..0044` and old `shim/out/*.img`/`payload-*.bin` (everything before 0046) to `/run/media/dipa/android/ios-sweet-work/archive/{xnu,shim-out}` (6.3 GiB); /home now 8.7 GiB free. Large work files (phone-root.img 16 GiB, logs, tracev3 dumps) live in `/run/media/dipa/android/ios-sweet-work/`. **Patch 0051** (`xnu/patches/0051-sweet-crash-heap-strings.patch`, CI `39041440935`): on SIGABRT of a process in boot-arg `sweetscan` (default backboardd) the crash log prints heap text runs as `STR ...` (to find the NSException reason). Boot 0051n 14:41 UTC.
- **Boot 0049n (14:11 UTC, `logs/boot-0049n.txt`, patch 0049 trace): backboardd's IOKit lookups before it dies** (each run): `IODeviceTree:/arm-io/pearl-sep` -> none, matching ApplePearlSEPDriver -> none, `IOService:/IOResources/AppleKeyStore` open OK, matching IOHIDDevice (DeviceUsagePairs) / `HIDServiceSupport` notifications, `usb-drd,t8027` notification; **never any IOMobileFramebuffer / display lookup** - the exception happens before display detection. launchd (tracev3) shows backboardd's mach lookups denied with `error = 159: Sandbox restriction`: com.apple.mobilegestalt.xpc, com.apple.iohideventsystem, com.apple.system.notification_center, com.apple.logd, containermanagerd, ACCHWComponentAuthService, oscard. libsystem_sandbox uses `__mac_syscall("Sandbox", op, arg)` (ops: 1 init, 2 check, 3 note, 4 container path, 5/6/7/8 extensions, 0x15 check_bulk, ...); with no policy named "Sandbox" every call gets ENOPOLICY. **Patch 0050** (`xnu/patches/0050-sweet-sandbox-policy.patch`): built-in permissive MAC policy "Sandbox" in sweet_amfi.c (mpo_policy_syscall returns 0, container/extension ops ENOENT; logs first use of each op as `SWEET Sandbox: proc op N`).
- **Phone root pulled (16 GiB, 12 min, `adb exec-out dd if=/dev/block/sda34`) to `/run/media/dipa/android/ios-sweet-work/phone-root.img` (loop-mounted ro at /run/media/dipa/iOSRoot).** No .ips crash reports. logd tracev3 (Persist, LZ4 `bv41` blocks, decompressed strings in `ios-sweet-work/tracev3/all.txt`): /private/var/db/uuidtext is EMPTY so only launchd's own messages are readable. Findings: v8 launch failure = `Service could not initialize: posix_spawn(/usr/libexec/backboardd), error 0xd - Permission denied` (xpcproxy exit 78) - /dev/console not openable for the mobile user; backboardd[98] spawned `com.apple.MTLCompilerService` before SIGABRT; **launchd denies many mach lookups with `error = 159: Sandbox restriction`** (mediaserverd -> com.apple.backboard.display.services, remoted, mobiletimerd -> sleepd, identityservicesd -> apsd) and **tccd exits OS_REASON_SANDBOX "profile not found"** - no Sandbox kext/profiles on SWEET; likely cause of many daemon crash loops (next wall after the display). CF's uncaught-exception text never reaches stderr for daemons (no CF handler; libc++abi prints only the type). **Patch 0049** (`xnu/patches/0049-sweet-iokit-trace.patch`): `IOK name: ...` console lines for registry path lookups, child iterators, matching (with result count/class), matching notifications and IOServiceOpen of the processes in boot-arg `sweetiolog` (default backboardd), max 400 lines.
- **CONFIRMED: launchd StandardOut/ErrorPath=/dev/console stops backboardd from launching.** After the in-place rename (boot 0047n-b, log `logs/boot-0047n-b.txt`) backboardd launches again and dies as on v7: sig 6, `___pthread_kill <- abort <- demangling_terminate_handler <- _objc_terminate <- std::terminate <- _dispatch_client_callout <- _dispatch_once_callout <- main+0x9334` (window-server dispatch_once). It never opened AppleCLCD or IOCoreSurfaceRoot (no `SWEET FB/SURF: backboardd` lines) -> throws before/at display detection. **Patch 0048** (`xnu/patches/0048-sweet-devnull-tee.patch`, CI `39037749668` -> `xnu/out-0048`, image `shim/out/shim-boot-0048n.img`): writes to /dev/null by processes named in boot-arg `sweetnull` (default `backboardd,SpringBoard`) are printed as `|name| text`. Boot 0048n (13:48 UTC, log `logs/boot-0048n.txt`): only `|backboardd| libc++abi: terminating due to uncaught exception of type NSException` (CF's reason line goes to os_log, not stderr, despite CFLOG_FORCE_STDERR/OS_ACTIVITY_DT_MODE). Next: pull the whole 16 GiB root from recovery (`adb exec-out dd if=/dev/block/sda34`) to `/run/media/dipa/android/ios-sweet-work/phone-root.img` and read ReportCrash .ips files / logd tracev3 for the exception reason.
- **Persistent log WORKS (boot 0047n on v8, 13:31 UTC; pulled from OrangeFox: 70 KB, 111 flushes, `/run/media/dipa/android/ios-sweet-work/logs/boot-0047n.txt`).** In 3 min **backboardd was never exec'd** (v7 ran it), ~70 bare `exec xpcproxy`, SpringBoard loops on FBSDisplayMonitor (no display), mediaserverd sig 11 loop, locationd, lockdownd sig 5. Suspect the v8 plist (StandardOut/ErrorPath=/dev/console on backboardd). **In-place plist edit from recovery (no reflash):** launchd.plist is one extent at image/partition byte offset 0x1e025f000 (195 blocks; verified bytes identical on phone vs local v8 mount); renamed StandardOutPath->StandardOutPatX and StandardErrorPath->StandardErrorPatX (same length, both jobs) in blocks 68 and 105 via `adb push` + `dd of=/dev/block/sda34 seek=... conv=notrunc,fsync`, read back VERIFIED. Phone now differs from local v8 image in those 2 blocks (files in `/run/media/dipa/android/ios-sweet-work/`). Test boot 0047n 13:38:42 UTC. Recovery kernel has no hfsplus (raw block edits only).
- **Patch 0047: persistent console log (CI `39036478663` -> `xnu/out-0047`, QEMU no panic; phone image `shim/out/shim-boot-0047n.img` = 0047 + sweet-0046hi.adt + 0045n cmdline).** `_cnputs` (all console output: kernel printf + daemons' /dev/console) also appends to a 4 MiB ring in sweet_ufs.c; after the UFS partition is ready and writable (ufsrw=1) a thread writes new ring blocks + header to the LAST 1025 blocks (4 KiB) of userdata every ~1 s and SYNCHRONIZE CACHE (prints `SWEET LOG: console log to the last 4100 KiB ...`). Read: phone to fastboot -> `fastboot boot recovery/recovery.img` (OrangeFox) -> `tools/sweet-log-pull.sh OUT.txt` (adb dd of that area + `tools/sweet-log.py`). Not yet verified on the phone. Panics after the last flush are not in it (screen still shows them). 2x font attempt reverted: XNU's v_scale only scales the progress icon.
- **Boot 0046n on v8 (13:05 UTC, VID_20261017_150522_HSR_120):** phone prints `SWEET SURF: IOCoreSurfaceRoot registered` and `SWEET FB: AppleCLCD 1080x2400 stride 4320 at 0x9c000000, default surface 1` (nubs + match work on hardware). Visible userspace: early boot tasks, launchd_cache_loader, `exec SpringBoard`; no `exec backboardd` / `SWEET FB: backboardd` line seen in the readable frames (video blurry). Frame 00:47: lower half of the screen shows OLDER console text (16:01:12) below newer lines -> unconfirmed hint that a swap copied an old snapshot of the panel (CA reads the default/displayed surface = panel memory). SpringBoard still dies in `-[FBSDisplayMonitor _initWithBookendObserver:transformer:]+1160` (sig 5, slide 0x30960000). **Shim: 2x console font** (`shim/loader.c` Video.v_depth scale field = 1) so phone videos are readable; image `shim/out/shim-boot-0046b.img` = 0046n + 2x font.
- **Patch 0046: built-in IOSurface + IOMobileFramebuffer (2026-10-17, offline, NOT phone-tested).** `xnu/patches/0046-sweet-iosurface-iomfb.patch`: new `iokit/Kernel/arm/SweetSurface.{h,cpp}` (IOCoreSurfaceRoot + IOSurfaceRootUserClient: sel 13/0/4/34/35, traps 0-5, wired buffers mapped into the caller, per-client refs) and `SweetFramebuffer.cpp` (AppleCLCD : IOMobileFramebuffer on /arm-io/disp0: sizes, swap = CPU copy of enabled layers into the ABL panel memory, 60 Hz vsync via sendAsyncResult64WithOptions(CanDrop), panel memory published as the default IOSurface, kernel text console paused on the first swap only with `sweetfb_noconsole=1` (default keeps the console: pausing switches it to serial and would hide panics)); SweetPlatformExpert creates nubs for /arm-io children (not gic) attached to the platform expert (IOPlatformDevice::compareName casts its provider to IOPlatformExpert, so nubs under the arm-io nub never matched - first CI build showed that in QEMU). mkadt: /arm-io/disp0 {device_type display-subsystem, compatible sweet,display, canvas-width 1080, canvas-height 2400}. CI `39021572169` -> `xnu/out-0046`. **QEMU** (`research/q0046-hi.adt`, RAM disk init, msgbuf): `SWEET SURF: IOCoreSurfaceRoot registered`, `SWEET FB: AppleCLCD 1080x2400 stride 4320 at 0x9c000000, default surface 1`, init alive, no panic. Phone image **`shim/out/shim-boot-0046n.img`** (SHA256 9c4d2fe9..., CI `39024108588` with the review fixes: swap bounds check, zeroed 64-bit async ref, port release, 1.5 GiB wired budget, ref leak/race fixes; QEMU re-checked) = 0046 kernel + `shim/out/sweet-0046hi.adt` + the 0045n cmdline; boot it on image v8 (backboardd/SpringBoard log to console) and film. Expected new console lines: `SWEET SURF: <proc> create id ...`, `SWEET FB: backboardd sel N ...`, `SWEET FB: swap ...`. Open question for the next wall: QuartzCore's IOMFB server builds its renderer from Metal first (`CAMetalContextCreate`), GLES only when enabled; how the CPU renderer gets selected on a device without a GPU is not yet established.
- **IOSurface values ABI (offline RE, `/run/media/dipa/android/ios-sweet-work/iosurface-values.md`) - TODO in SweetSurface (0046 only accepts and drops values, so IOSurfaceCopyValue always returns NULL):** sel 9 SetValue in = {u32 id, u32 pad, IOCFSerialize([value, key]) or ([dict] = merge)}, sel 0xb RemoveValue in = {u32 id, u32 pad, key\0} (empty key = remove all); both out 4 bytes = new generation, client accepts only (gen+2)|1. Kernel after each change: gen = (gen+2)|1 (odd, never 0) -> state+0x20, serialized size (>=1) -> state+0x28. sel 0xa in {u32 id, u32 0, u8 0}, out {u32 ?, u32 gen, serialized non-bulk dict}; too small -> 0xe00002db + needed size (client retries x16). sel 0x1b in 0x88: bulk struct 0x70 @0, u64 valid size @0x70, u64 changed mask @0x78, u32 id @0x80 -> copy masked fields into state+0x30 (bit0 32B @0, bit1 16B @0x20, bit2 8B @0x30, bits3-10 1B @0x38..0x3f, bits11-14 24B @0x40/4B @0x58/8B @0x5c/1B @0x64).
- **IOMFB display matching confirmed (offline RE, `/run/media/dipa/android/ios-sweet-work/iomfb-match.md`):** the framework never matches on "AppleCLCD"; any registered IOMobileFramebuffer subclass works. `iomfb_match_callback` reads only `dfr`/`AppleTV`/`external` (CFBoolean, service itself, no parents); internal main display = all absent/false (type 0, name "primary"). Display count = /arm-io children whose device_type starts with "display-subsystem" (count 0 -> CreateDisplayList returns NULL; more nodes than services -> 30 s wait). IOMobileFramebufferOpen fails only on IOServiceOpen failure; canvas-width/height read as 4-byte CFData from the IOService-plane parent (optional). CopyProperty = IORegistryEntrySearchCFProperty on the service only. Patch 0046 (disp0 node, `external`=false, AppleCLCD : IOMobileFramebuffer) fits all of this.
- **IOMobileFramebuffer swap + notification ABI (2026-10-17, offline).** Swap record = fb+0x18, **0x46c bytes**, zeroed by SwapBegin and sent whole by `kern_SwapEnd` = IOConnectCallStructMethod(sel 5, rec, 0x46c, no output). **SwapBegin** = sel 4, no input, 1 scalar out = swap id (stored at rec+0x50). `kern_SwapSetLayer(fb, layer<4, IOSurfaceRef, CGRect a, CGRect b, flags)`: rec+0x54+4*layer = **IOSurface id**; rec+0x104 bit layer = layer enabled (rec+0x108 bit cleared); rect a (int x,y,w,h, scaled) at rec+0x64+16*layer, rect b at rec+0xc4+16*layer; rec+0x114+4*layer = transform from flags&0xf; flag bits 5/31/6/7/8/9 set bytes rec+0x2ca/0x2cc/0x2e3/0x2e5/0x2e6/0x467+layer. A NULL surface only sets the enable bit with zero id. SwapWait = sel 6 scalars [swap id, timeout, 0].
  - **Notifications**: `IOMobileFramebufferScheduleWithDispatchQueue`/`GetRunLoopSource` create an IONotificationPort and `IOConnectSetNotificationPort(conn, type, port, 0)` (kernel `registerNotificationPort`). `kern_EnableNotifications(fb, type, cb, ctx)` = **sel 72 scalars [NotifyCallbackFuncs[type], fb, type, 0]** -> the kernel keeps an async reference {port, func, refcon=fb} per type and fires it with `sendAsyncResult64`. Types: 0 HotPlug, 1 Power, 3 FrameInfo (args[0] = mask of 31-bit keys, args[1] u32, then values), 4 CRC, **5 Vsync**: 6 args, each a 32-bit half in a u64 slot: (ts lo, ts hi), (t2 lo, hi) passed through the time-ingest helper, (t3 lo, hi); the framework then calls the client's vsync callback(fb, ts, t2', t3, ctx). Vsync callbacks are dropped while the notification port has queued messages.

- **IOSurface.framework user-client ABI reversed (2026-10-17, offline, step 2 of the GUI plan).** `ipsw dyld disass research/dsc/dyld_shared_cache_arm64 --image IOSurface` (selector scan script: scratchpad `selscan.py`).
  - Connect (`_iosConnectInitalize`, pthread_once): `IOServiceGetMatchingService(IOServiceNameMatching("IOCoreSurfaceRoot"))`, retried with sleep(1) up to 241 times (a missing service stalls every client ~4 min, no crash); `IOServiceOpen(type 0)`; then **sel 13** (no inputs, struct out 0x18 bytes = `_ioSurfaceLimits`) and requires u16 at out+0x16 == 1 (ABI version); out+0 = offset/plane-base alignment mask, out+4 = bytes-per-row alignment mask (used as (x+m)&~m), +0..+0x14 also copied into IOSurface remote-method init, otherwise logs and closes the connection.
  - **Create = sel 0**: scalar in [parent id or 0], struct in = `IOCFSerialize(props, kIOCFSerializeToBinary)` (OSUnserializeBinary format; keys IOSurfaceWidth/Height/BytesPerRow/BytesPerElement/PixelFormat/AllocSize/PlaneInfo/CacheMode/IsGlobal/...), struct out **0xa68 bytes** ("lock result"). **Lookup = sel 4**: scalar in [id], same struct out. LookupFromMachPort = sel 0x22 (scalar in [port name]); CreateMachPort = sel 0x23 (scalar in [id, options], scalar out [port name]).
  - Lock result (copied to client+0x68, size 0x68 + planes*0x80, min 0xe8): 0x00 u64 base address **mapped in the caller's task**; 0x08 u64 task VA of a per-surface shared state page (+0 u64 registry id, +8/+0xa u16 bound accel ids, +0xc u32 seed, +0x14 u8 tiled, +0x20 u32 value generation, +0x24 YCbCr matrix, +0x28 u32 non-bulk values size, +0x2d u8 displayable, +0x2e u8 sysmem-only, +0x30 0x70 bytes bulk attachments); 0x10 u64 task VA of timestamp page (4 u64 indexed timestamps, +0x20 detach code); 0x18 u32 surface id; 0x1c u32 alloc size; 0x20 width; 0x24 height; 0x28 bytes per row; 0x2c buffer offset; 0x30 pixel format; 0x34 u32 (dcache flush length); 0x38 plane count; 0x40 u16 bytes/element; 0x42 u8 element width; 0x43 u8 element height; 0x44 cache mode; 0x4c u8 subsampling; 0x4d u8 prohibit-use count; 0x50 parent id; 0x54 slice count; 0x58 u64 trace id; 0x60 u64 protection options; planes[n] at 0x68+n*0x80 (+0 width, +4 height, +8 bytes/row, +0xc offset, +0x14 size, +0x18 u16 bpe, +0x1a/+0x1b u8 element w/h, +0x1c u8 component count, +0x1d address format, +0x54 u8 compression type (non-zero -> no CPU base address)).
  - **Traps** (IOConnectTrapN -> `IOUserClient::getTargetAndTrapForIndex`): 0 IncrementUseCount(id, category), 1 DecrementUseCount(id, category), 2 **Lock**(id, options, &seed_out), 3 **Unlock**(id, options, &seed_out), 4 Release(id), 5 Release after a failed create/lookup setup (id).
  - Other selectors: 5 SetYCbCrMatrix, 6 WrapClientImage, 7 WrapClientMemory, 9 SetValue (serialized), 0xa UpdateNonBulkValueCache (struct in 9), 0xb RemoveValue, 0xc BindAccel, 0x11 SetSurfaceNotify (async), 0x12 RemoveSurfaceNotify, 0x13 Log, 0x14 SetPurgeable, 0x15 SetOwnership, 0x16 SetTiled, 0x18 SetTimestamp, 0x19 GetTileFormat, 0x1a CopyDataValueBytes, 0x1b SetBulkAttachments (struct 0x88), 0x1e/0x2e-0x31 (via outlined helpers), 0x1f SetCompressedTileDataRegionMemoryUsed, 0x20 GetGraphicsCommPageAddress, 0x21 SetIndexedTimestamp, 0x24-0x26/0x2d IOSurfaceAccelerator, 0x27-0x29 shared events, 0x2a SignalEvent, 0x2b Set/InitDetachModeCode, 0x2c SetOwnershipIdentity, 0x32-0x34 data properties.
  - => SWEET kernel service: class/name **IOCoreSurfaceRoot** + IOSurfaceRootUserClient; minimum = sel 13, 0, 4, 9/0xa/0xb (values), traps 0-5, 0x22/0x23 later for cross-process surfaces (CA sends surfaces to backboardd by mach port). Memory: IOBufferMemoryDescriptor per surface, mapped into each task with createMappingInTask; ids from a global table.

- **Image v8: daemon logs on the console.** `tools/patch-launchd-plist.py IN OUT LABEL...` rewrites launchd.plist (binary, plistlib): renames every `_PanicOnCrash` to `_PanicOnCrasX` and gives the listed jobs `StandardOutPath`/`StandardErrorPath` `/dev/console` (devfs console is 0622, writable by mobile) plus `OS_ACTIVITY_DT_MODE=YES` (os_log mirrored to stderr) and `CFLOG_FORCE_STDERR=1`. v8 = v7 + that plist for com.apple.backboardd and com.apple.SpringBoard, written through the mount (796310 bytes, root:80 0644), SHA256 in `ios16-root-20H392-v8.img.sha256`, `.simg` ready; boot with `shim/out/shim-boot-0045n.img`. Goal: see backboardd's uncaught exception text and the window server's display probing. ODDITY (unresolved): the v5 raw-image rename at offset 0x1e025f000 is present in the v5-v7 image bytes, but the plist read through a Linux mount of v7 still had the original `_PanicOnCrash` keys; filefrag shows the file as one extent. Never patch file contents through raw offsets again; write through the mount.
- **IOMobileFramebuffer.framework reversed (step 1 of the GUI plan).** `ipsw dyld disass research/dsc/dyld_shared_cache_arm64 --image IOMobileFramebuffer`.
  - Display discovery (`IOMobileFramebufferCreateDisplayList` -> `getDisplayListNumber`): iterates children of `IODeviceTree:/arm-io`, counts nodes whose `device_type` is "display-subsystem" or "ext-display-subsystem" (or `compatible` "paravirtualizedgraphics,gpu"); then `iomfb_populate_display_infos` adds an IOServiceAddMatchingNotification(IOServiceFirstMatch, **IOServiceMatching("IOMobileFramebuffer")**) and runs the run loop up to 30 s until that many services matched. `iomfb_match_callback` reads service properties `dfr`, `AppleTV`, `external` (CFBoolean) and names displays (external ones "%s-%d").
  - `IOMobileFramebufferOpen(service, task, type, &fb)`: `__ioMobileFramebufferAlloc` (CFPreferences com.apple.iokit.IOMobileGraphicsFamily: canvas_width/height, override_display_width/height, override_panel_width/height, benchmark, enable_ktrace), `IOServiceOpen(service, task, type)` (GetMainDisplay passes type 0), `getEDTProperty` reads `canvas-width`/`canvas-height` from the service's IODeviceTree parent, then fills a table of `kern_*` function pointers.
  - User client selectors (`kern_*` -> IOConnectCall*): 3 _kern_GetLayerDefaultSurface[ScalarMethod_stub]; 4 _kern_SwapBegin[ScalarMethod_stub]; 5 _kern_SwapEnd[StructMethod_stub]; 6 _kern_SwapWaitWithTimeout[ScalarMethod_stub] _kern_SwapWait[ScalarMethod_stub]; 7 _kern_GetID[ScalarMethod_stub]; 8 _kern_GetDisplaySize[ScalarMethod_stub]; 10 _kern_SetTVOutMode[ScalarMethod_stub]; 11 _kern_SetWSSInfo[ScalarMethod_stub]; 12 _kern_RequestPowerChange[ScalarMethod_stub]; 13 _kern_EnableStatistics[ScalarMethod_stub]; 14 _kern_SetFlags[ScalarMethod_stub]; 15 _kern_SetDebugFlags[ScalarMethod_stub]; 16 _kern_SetTVOutSignalType[ScalarMethod_stub]; 17 _kern_SetGammaTable[StructMethod_stub]; 18 _IOMobileFramebufferIsMainDisplay[ScalarMethod_stub]; 19 _kern_SetWhiteOnBlackMode[ScalarMethod_stub]; 20 _kern_SwapSignal[ScalarMethod_stub]; 22 _kern_SetDisplayDevice[ScalarMethod_stub]; 23 _kern_SetDigitalOutMode[ScalarMethod_stub]; 24 _kern_GetHDCPDownstreamState[StructMethod_stub]; 25 _kern_GetDigitalOutState[ScalarMethod_stub]; 26 _kern_printDisplayRegs[ScalarMethod_stub]; 27 _kern_GetGammaTable[StructMethod_stub]; 28 _kern_GetDotPitch[ScalarMethod_stub]; 29 _kern_GetDisplayArea[StructMethod_stub]; 30 _kern_EnableDisableDithering[ScalarMethod_stub]; 31 _kern_SetUnderrunColor[ScalarMethod_stub]; 33 _kern_EnableDisableVideoPowerSavings[ScalarMethod_stub]; 34 _kern_SetVideoDACGain[ScalarMethod_stub]; 35 _kern_SetLine21Data[ScalarMethod_stub]; 41 _IOMobileFramebufferEnableMirroring[ScalarMethod_stub]; 42 _IOMobileFrameBufferGetMirroringCapability[StructMethod_stub]; 43 _IOMobileFramebufferSetRenderingAngle[StructMethod_stub]; 44 _IOMobileFramebufferSetMirrorContentRegion[StructMethod_stub]; 47 _kern_HDCPSendRequest[ScalarMethod_stub]; 48 _kern_HDCPGetReply[ScalarMethod_stub]; 49 _kern_SurfaceIsReplaceable[ScalarMethod_stub]; 50 _kern_SetBrightnessCorrection[ScalarMethod_stub]; 51 _kern_SetColorRemapMode[ScalarMethod_stub]; 52 _kern_SwapCancel[ScalarMethod_stub]; 53 _IOMobileFramebufferSetCanvasSize[ScalarMethod_stub]; 54 _IOMobileFramebufferGetMatrix[Method_stub]; 55 _IOMobileFramebufferSetMatrix[Method_stub]; 56 _IOMobileFramebufferKernelTests[StructMethod_stub]; 57 _kern_GetColorRemapMode[ScalarMethod_stub]; 66 _kern_SPLCSetBrightness[ScalarMethod_stub]; 67 _kern_SPLCGetBrightness[ScalarMethod_stub]; 68 _kern_SetParameter[Method_stub]; 69 _kern_SwapSetColorMatrix[StructMethod_stub]; 72 _kern_DisableNotifications[ScalarMethod_stub] _kern_EnableNotifications[ScalarMethod_stub]; 73 _kern_ChangeFrameInfo[ScalarMethod_stub]; 74 _kern_SupportedFrameInfo[Method_stub]; 75 _kern_FactoryPortal[StructMethod_stub]; 77 _kern_GetCurrentAbsoluteTime[ScalarMethod_stub]; 78 _kern_SetBlock[Method_stub]; 79 _kern_GetBlock[Method_stub]; 80 _kern_GetLinkQuality[ScalarMethod_stub]; 81 _kern_SwapCancelAll[ScalarMethod_stub]; 82 _kern_GetProtectionOptions[ScalarMethod_stub]; 83 _kern_CopyLayerDisplayedSurface[ScalarMethod_stub]; 84 _kern_SetContrast[StructMethod_stub]; 85 _kern_GetBufBlock[Method_stub]; 86 _IOMFBGainEncoderFinishEncoding[Method_stub]; UNKNOWN {}
  - => Kernel needs: an `/arm-io` child node with device_type "display-subsystem" (+ canvas-width/height) and an IOService of class **IOMobileFramebuffer** (subclass name match) attached under it, opened with type 0, implementing at least GetDisplaySize(8), IsMainDisplay(18), GetID(7), GetLayerDefaultSurface(3), SwapBegin(4)/SwapEnd(5 struct)/SwapWait(6), Enable/DisableNotifications(72), frame info(73/74), CopyLayerDisplayedSurface(83), plus IOSurface for the swapped buffers. NEXT: CoreAnimation's AppleDisplay/IOMFBDisplay usage of these (constructor, first swap, vsync), then IOSurface.framework's IOSurfaceRoot selectors.
- **GUI PLAN (decided 2026-10-16): CPU rendering + kernel IOMobileFramebuffer.** User: CPU rendering is fine for now (goal = prove the GUI runs), may later research an Apple-style GPU driver for the Adreno 618 -> keep display output and renderer separable. QuartzCore findings (symbols from the cache's .symbols subcache: `ipsw dyld symaddr research/dsc/dyld_shared_cache_arm64 --image QuartzCore`; strings: `ipsw dyld macho ... QuartzCore --strings`):
  - Renderers: `sw_new_context` (CA::OGL::SWContext, full CPU renderer incl. blur, images, IOSurface-backed surfaces, make_buffer_current(WindowServer::Surface)), `gles_new_context`, `metal_new_context`, `new_null_context`. Env knobs include CA_ENABLE_OGL, CA_DISPLAY_TYPE, CA_FORCE_LOCAL_SERVER, CA_FORCE_TIMER, CA_CANVAS_WIDTH/HEIGHT, CA_MAIN_DISPLAY_SCALE/ORIENTATION, CA_DISABLE_RENDER, CA_ALWAYS_RENDER (selection logic not traced yet).
  - `-[CAWindowServer _detectDisplays]` (0x1884e3150) iterates static tables `open_funcs`/`count_funcs` = AppleCLCDDisplay, AppleRGBOutDisplay, AppleWirelessDisplay only; each `count()` = `display_count_of_type(IOMFBDisplayType)` over **`IOMobileFramebufferCreateDisplayList()`**, `open(i)` = `create_display_of_type` -> `CA::WindowServer::AppleDisplay(CFString name, ..., IOMFBDisplayType)` (an IOMFBDisplay driven by IOMFBServer: vsync_callback, frame_info_callback, swaps). `CA::WindowServer::VirtualDisplay` exists but is never auto-detected (explicit API only). => the main display MUST come from an IOMobileFramebuffer kernel service.
  - NEXT: reverse IOMobileFramebuffer.framework: IOMobileFramebufferCreateDisplayList / IOMobileFramebufferOpen (service matching, display type property), the user-client selectors used by IOMFBServer (display size/modes, swap begin/set-layer/end with IOSurface ids, vsync notifications), then the IOSurface kernel side (IOSurfaceRoot user client: create/lookup/lock, memory mapping) that both IOMFB swaps and CA surfaces need. Kernel: SWEET IOMobileFramebuffer service that copies the swapped IOSurface to the 1080x2400 framebuffer at 0x9c000000.
- **logd fixed; backboardd = DISPLAY WALL (boot 0045n on v7, 21:08:57 UTC, frames VID_20261016_230850 00:55-01:28, slide 0x4c3ec000, `research/crash-0045n-v7.txt`).** No `CRASH logd` any more; new daemons run (runningboardd, WirelessRadioManagerd, networkserviceproxy, dasd, cloudpaird, magicswitchd, atc, askpermissiond, ManagedSettingsAgent, containermanagerd uses AKS 0/17). New: locationd sig 11 at CFRunLoopAddSource+132 (NULL source) from its main+0x2af138 in a dispatch_once. **backboardd** sig 6: abort <- std::terminate <- _objc_terminate <- dispatch_once <- main+0x9334 = the "start %{public}@..." wrapper (0x100009264) for **"window server"** (block 0x10000a770 -> dispatch_once body 0x10001d7f0 = StartWindowServer): MTLSetShaderCachePath, `[CAWindowServer serverWithOptions:@{kCAWindowServerDisableUpdatesOnMainDisplay: @YES}]`, `setRendererFlags:`, **`mainDisplay`** -> `displayId` -> `[CADisplay displayWithDisplayId:]`, setWindowServerDisplay:, bounds, pointScale, currentMode, preferredScale, nativeOrientation, touchScales... With no display, mainDisplay is nil and it throws. (HID system and GS start fine before it.) SpringBoard dies on the same missing display (FBSDisplayMonitor). QuartzCore display backends (from the cache's .symbols subcache, `ipsw dyld str`): `CA::WindowServer::AppleCLCDDisplay` (IOMobileFramebuffer hardware) and **`CA::WindowServer::VirtualDisplay`** (open(), new_server, clone_update). `CA_DISPLAY_TYPE` and `CA_FORCE_LOCAL_SERVER` strings exist in QuartzCore but have no direct xref (likely read via a table of CA_* env names). NEXT: find how CA::WindowServer::Server enumerates displays (IOMobileFramebuffer services vs VirtualDisplay / CA_DISPLAY_TYPE) and choose: (a) kernel IOMobileFramebuffer service + IOSurface, or (b) a VirtualDisplay rendered by CA's CPU path (CA::OGL::SW) and copied to the framebuffer.
- **watchdogd + CommCenter + identityservicesd fixed (boot 0045n on v6, 20:41:30 UTC, frames VID_20261016_224133 00:39-01:13, slide 0x20fec000).** `SWEET WDT: watchdogd sel 0 in 0/0 out 1/0 -> ok`, no watchdogd/CommCenter/identityservicesd crashes (CommCenter/identityservicesd now call AKS 0/17/7). usermanagerd boot task runs (UMD_INIT creates primary session uid 501 "mobile", personas 99 System and 199 Default registered with the kernel); `Failed to atomically swap writing file /private/var//keybags/usersession.kb: Operation not supported (45)` (HFS lacks the atomic swap rename; non-fatal so far). Remaining: SpringBoard (FBSDisplayMonitor, no display), backboardd (uncaught exception), mediaserverd, lockdownd (crash inside obfuscated code, main+0x4c1b4?), logd. **logd**: main+0x18160 = `BUG IN LIBTRACE: Failed to migrate directory` from 0x10001801c(dir 0): 0x100016538 requires the dir to exist with uid/gid/mode from the table at 0x10002df14 (0: /private/var/db/diagnostics 272:272 0751, 1: /private/var/db/uuidtext 272:272 0755, 2: /private/var/db/diagnostics/timesync 272:272 0755) plus a `.migrated` file, else XPC "operation 6" to a helper and crash. **Image v7** = v6 + those dirs/markers (also in mkiosroot.sh), SHA256 in `ios16-root-20H392-v7.img.sha256`, `.simg` ready. Boot with `shim/out/shim-boot-0045n.img`.
- **Exit-reason text works (boot 0044n, frames VID_20261016_221726 00:32-00:53, slide 0x22d5c000).** CommCenter/identityservicesd: `couldn't dlopen libobjc-trampolines.dylib: dlopen(/usr/lib/libobjc-trampolines.dylib, 0x0106): tried: '/usr/lib/libobjc-trampolines.dylib' (no such file, not in dyld cache)`: the file only exists in the OS cryptex and dyld does not search cryptexes at ignition_level=1. 19 cryptex files have no root counterpart (OS: DriverKit dyld cache + .symbols, VisualTestKit, libffi-trampolines, libobjc-trampolines, libstdc++ 6.0.9 + 2 symlinks; App: SafariSupport.bundle, AuthenticationServicesAgent, com.apple.Safari.History, passwordbreachd, safarifetcherd, webbookmarksd, webinspectord, webpushd) -> hard-linked (symlinks copied: Linux hfsplus cannot hard-link symlinks); `tools/mkiosroot.sh` does it generically. watchdogd still crashed: the `-wdt_no_pmu` / `/arm-io/wdt no-pmu` check (0x10000a01c) only runs when os_variant_has_internal_diagnostics; otherwise 0x100009b18 looks up IOServiceMatching("IOService") + IOPropertyMatch {IOPMUPrimary: 1} (NSConstantDictionary) and crashes if absent, then IORegistryEntrySetCFProperty(boot stage 0xff) (failure only logged). Patch **0045**: IOWatchdog sets IOPMUPrimary = 1 and accepts setProperties; CI `38961814194` -> `xnu/out-0045`. **Image v6** = v5 + the 19 cryptex links, SHA256 7c610c6a...297a, `ios16-root-20H392-v6.simg` (full flash needed). Boot image `shim/out/shim-boot-0045n.img` (0045 + sweet-0044hi.adt). Still open: SpringBoard (no display), backboardd (uncaught exception, reason none), mediaserverd (Fig NULL dict), logd (main+0x18160), lockdownd (main+0x4c1b4).
- **System survives daemon crashes (boot 0043p, video frames VID_20261016_215006 00:25/00:42/00:54).** With the v5 plist patch no panic: launchd keeps launching (runningboardd, powerd, tccd, healthd, peopled, cryptexd, routined, aksd, mediaremoted, familynotificationd, nanoprefsyncd, navd, cloudpaird, passd, amsaccountsd, accessoryupdaterd, wcd ...). Shared cache slide that boot 0x406b4000 (`research/crash-0043p.txt`). watchdogd still crashed at main+0xb82c from the PMU step: `-wdt_no_pmu` is only honored when os_variant_has_internal_diagnostics; customer builds read `no-pmu` from IODeviceTree:/arm-io/wdt (IORegistryEntrySearchCFProperty) -> mkadt adds /arm-io/wdt {no-pmu}. **cryptexd** sig 6: abort_with_payload <- os_crash_fmt <- `__darwin_arm_secure_boot_chip.cold.7` ("panic: failed to get crypto algorithm") <- `_img4_chip_select_personalized_ap`: reads /chosen use-ddi-secure-boot, allow-ecid-mismatch, crypto-hash-method ("sha1" | "sha2-384"), /chosen/asmb lp-smb0/1 -> mkadt adds crypto-hash-method "sha2-384". **identityservicesd** sig 6 = same `_objc_fatal` in imp_implementationWithBlock as CommCenter (block trampolines; message needed). lockdownd sig 5 at main+0x4c1b4. Patch **0044**: crash report adds `CRASH name reason ns N code X: text` (exit reason description = abort_with_payload text). CI `38959096811` -> `xnu/out-0044`, QEMU OK. Image `shim/out/shim-boot-0044n.img` = 0044 + `shim/out/sweet-0044hi.adt` (wdt no-pmu, crypto-hash-method) + cmdline (wdt=-1, no -wdt_no_pmu).
- **First symbolicated daemon crashes (boot 0043u on journaled v4, 19:38:53 UTC; video frame chat image 36; transcribed in `research/crash-0043u.txt`; shared cache slide 0x40d60000 for every process).** (Gemini's video transcription invented values, use frames only.) `tools/sweet-crash.py research/dsc/dyld_shared_cache_arm64 x research/crash-0043u.txt`:
  - **watchdogd** pc main+0xb82c (`_os_crash` trap helper) from 0x100009bb0 = set PMU boot stage via IORegistry (no PMU) -> fix: boot-args `wdt=-1 -wdt_no_pmu` (Apple's own test mode writes "%s wdt=-1 -wdt_no_pmu"; watchdogd logs "skipping setting PMU boot stage because -wdt_no_pmu found in boot-args or no-pmu found in EDT"). Kernel effect of wdt=-1: sched hygiene debug off, zone_exhausted_timeout -1 (harmless).
  - **SpringBoard** sig 5 in `-[FBSDisplayMonitor _initWithBookendObserver:transformer:]+1160` <- `+[FBDisplayManager sharedInstance]` <- `FBSystemShellInitialize` <- `SBSystemAppMain`: no main display. GUI WALL: display service (IOMobileFramebuffer / CoreAnimation display).
  - **backboardd** sig 6: abort <- std::terminate <- _objc_terminate (uncaught exception; message not shown).
  - **CommCenter** sig 6: `_objc_fatal` in `imp_implementationWithBlock` (from `+[_PFRoutines initialize]`, CoreData): objc block trampolines cannot be allocated -> likely kernel gap (trampoline page remap); will hit many processes.
  - **mediaserverd** sig 11: CFDictionaryGetValue(NULL) in FigNotificationListenerStartNotifications (routing session manager).
  - **logd** sig 5 at its main+0x18160 (bt main+0x9dfc); lockdownd sig 5 (not yet symbolicated).
  - Image v5 = v4 + launchd.plist (`/System/Library/xpc/launchd.plist`, contiguous at image offset 0x1e025f000, 1456980 bytes) with the 7 `_PanicOnCrash` keys renamed `_PanicOnCrasX` in place (raw image patch, no metadata change) -> `diff-v4-v5.simg` = 7 blocks; v5 SHA256 78f96974...185a. Boot image `shim/out/shim-boot-0043p.img` = 0043 + `wdt=-1 -wdt_no_pmu`.
- **0043 console crash reports (QEMU verified); image `shim/out/shim-boot-0043u.img`; NEXT: flash v4 + boot 0043u.** Boot 0042u (video photo IMG_20261016_211646): short exec lines work; watchdogd crashes with NO `SWEET WDT:` line (fails before its first IOWatchdog call: lookup or IOServiceOpen, or elsewhere); lockdownd, SpringBoard, mediaserverd, CommCenter, identityservicesd, backboardd, watchdogd all crash repeatedly ("Too many corpses being created" = corpse limit, no crash reports). AKS callers: lockdownd (0, 7), imagent/sleepd (0, 17, 7), backboardd (0, 17), UserEventAgent (0, 7, 102, 103 -> unsupported). Patch **0043**: `sweet_crash_log` (osfmk/kern/exception.c, called from proc_prepareexit for crash exits on the current proc) prints `CRASH name[pid] sig S code (exc<<32|code) sub X slide SR mh MH`, `CRASH name pc lr sp fp far`, `CRASH name bt` (10 fp frames); AKS sel 103 notify_state_is_set -> 0. CI `38954520419` -> `xnu/out-0043`. QEMU test: init forks, child `brk #1`: `CRASH launchd[2] sig 5 code 0x600000001 sub 0x1000004f0 slide 0x0`, pc correct, parent keeps running (pid 1 crashes panic before proc_prepareexit, so test with a child). `tools/sweet-crash.py CACHE ROOT [report]` symbolicates typed-in CRASH lines (`ipsw dyld a2s` with addr - slide; main binary offsets = addr - mh + 0x100000000).
- **v3 reflashed 18:50-18:55 UTC (`research/flash-userdata-v3b.log`, 24/24 OKAY); 0042u booted 19:01:17 UTC on the clean disk (`research/boot0042u-2.log`), SLOW MO VID pending (watchdogd failure reason).** ABL hangs on the first `fastboot boot` after every big flash; user re-enters fastboot. User gave standing approval to reflash/boot without asking (memory standing-flash-approval). Commits now end with `Co-Authored-By: dipa-studio <183933817+dipa-studio@users.noreply.github.com>` (user request; never a Claude trailer).
  - watchdogd flow: connect_to_kext (0x100005408): IOServiceGetMatchingService("IOWatchdog") fails -> "failed to discover" + _os_crash; IOServiceOpen(type 1) fails -> "IOServiceOpen failed with error : 0x%x" + _os_crash. Then sel 0 (out 1 scalar): 0 -> "userspace monitoring disabled", 0x100009bb0, sleep 2, exit(0); nonzero -> "userspace monitoring enabled", normal operation.
  - **Image v4 (JOURNALED):** `tools/mkiosroot.sh` now does `mkfs.hfsplus -J`, mounts with `-o loop,force`, adds the /System/Library/Caches/com.apple.dyld hard links (44) and /private/var/keybags/systembag.kb (0700/0600 root). Built from the IPSW dmgs (OS 087-86698-044, SystemOS 087-86593-047, AppOS 087-86715-047) -> `/run/media/dipa/android/ios-sweet-ipsw/ios16-root-20H392-v4.img` SHA256 fba4aeae...ec0f9 + `.simg`. Header: attr 0x80002100 (unmounted, journaled), journal info block 129, journal 8 MiB at 532480 flagged need-init. Linux `fsck.hfsplus -n` reports "Volume header needs minor repair" on any fresh journaled volume even after -y (quirk). QEMU: 64 MB journaled test root (`rd=md0 rootrw=1`, 0042 kernel): `hfs: Initializing the journal (joffset 0x3000 sz 0x80000)` -> mounted -> init runs, no panic. NEXT: flash v4 (full), boot 0042u.
- **SPRINGBOARD STARTS (boot 0041u 18:39:53 UTC, photo IMG_20261016_204142).** backboardd, bluetoothd, fairplayd.H2, SpringBoard (pid 111, crashed: "Too many corpses"), xpcproxy run; `SWEET AKS: backboardd sel 0 -> 0`, `sel 17 in 1/0 out 0/4096 -> 0`. Panic: watchdogd[113] exited, namespace 2 subcode 5 (SIGTRAP = its _os_crash): watchdogd crashes on purpose when IOServiceGetMatchingService("IOWatchdog") fails ("connect_to_kext() unexpectedly failed") or IOServiceOpen(type 1) fails ("IOServiceOpen failed with error"); IOWatchdog DOES register (QEMU msgbuf: `SWEET WDT: IOWatchdog registered`), cause not on screen yet -> need video. Note `wdt_test=no_user_checkin` makes watchdogd log "detected testing boot-args to not run, exiting" (path not reached here?). **HFS CORRUPTION:** `hfs_swap_BTNode: offset #0 invalid (0xBC1D) (blockSize 0x2000 numRecords 81)`, `node=19677 fileID=4` (catalog), `hfs_mark_inconsistent` repeated. Likely cause: non-journaled HFS + unclean panics while writing (0038e wrote a 2.7 GB core then panicked; every boot since ends in panic). Plan: reflash v3 (clean), longer term HFS journaling. Patch **0042**: one short `exec NAME` console line instead of the 3-line "Allowing spawn of iOS binary" notice; CI `38949451276` -> `xnu/out-0042`; image `shim/out/shim-boot-0042u.img` (same cmdline as 0041u).
- **LAUNCHD DAEMONS RUN (boot 0039u, 18:29:13 UTC, photo IMG_20261016_203052).** With `launchd_unsecure_cache=1` all boot tasks pass and launchd starts LaunchDaemons (pids > 100: identityservicesd 114 and lockdownd 106 crash, "Too many corpses being created"). Fatal: `watchdogd: ERROR: failed to discover watchdog KEXT service` -> exit (namespace 2 = signal, subcode 5) -> `_PanicOnCrash` panic. watchdogd: IOServiceMatching("IOWatchdog"), IOServiceOpen type 1, IOConnectCallScalarMethod sel 0/1 (check in)/3/4 (disable/enable userspace monitoring)/5, IOConnectCallStructMethod sel 2 (1 KiB in) and 9 (small out); VM path ("detected virtual machine environment and no watchdog KEXT found, exiting...") only when it detects a VM. Console also flooded with `hfs: set hardlink bit on vol=iOSRoot cnid=321318` (Linux-made hard links lack kHFSHasLinkChainBit; repaired only in memory on each lookup). Patches **0040** (`iokit/Kernel/arm/SweetWatchdog.cpp`: IOWatchdog + IOWatchdogUserClient, all selectors succeed with zeroed outputs, each logged once as `SWEET WDT: ...`) and **0041** (sweet_hfs hfs_catalog.c: the three link-repair printfs limited to 8 per boot); CI `38948245372` PASSED -> `xnu/out-0041` (QEMU regression OK). Image `shim/out/shim-boot-0041u.img` (0041 + sweet-0038hi.adt + ufsrw rootrw + launchd_unsecure_cache=1) booted 18:39:53 UTC (`research/boot0041u.log`), photo pending.
- **v3 FLASHED + keybag passes; next wall AMFI (launchd_cache_loader).** User said "flash, nothing to lose": `fastboot -S 512M flash userdata ios16-root-20H392-v3.simg` 17:51:52-17:57:01 UTC, 24/24 chunks OKAY (`research/flash-userdata-v3.log`). userdata = v3 (SHA256 fa84274c...22df) until the next rw boot. ABL fastboot then hung ("Sending" forever, `reboot bootloader` timed out) until the user re-entered fastboot by hand (common Xiaomi ABL crash). Boot 0038e 18:06:15 UTC (`research/boot0038e-3.log`), photos IMG_20261016_200812/200838: keybag OK, then boot tasks tzinit (`Bad zoneinfo link`, resets to system partition, OK), finish-restore, finish-demo-restore, sysstatuscheck, prng_seedctl (`failed to load kernel prng seed`, `failed to load virtual random (-147)`, AllowCrash), auearlyboot, then **launchd_cache_loader: `abort: Unable to find AMFI`** -> 2.7 GB core written to /cores in 91 s -> launchd panic `launchd_cache_loader[22] exited -- exit reason namespace 7 subcode 0x1`. launchd_cache_loader: SecStaticCodeCheckValidity of /System/Library/xpc/launchd.plist with detached .sig, then IOServiceMatching("AppleMobileFileIntegrity") + IOServiceOpen type 0 + IOConnectCallMethod sel 6 (1 scalar = 1, struct in = cdhash) = trust the cdhash, then sends the cache to launchd. Boot-arg `launchd_unsecure_cache=1` skips signature + AMFI ("Using unsecure cache"); the value is parsed with strtoul base 10 (helper 0x100002da8), so a path = 0 = off: boot 0039w (18:17:13 UTC, `=/System/Library/xpc/launchd.plist`, photo IMG_20261016_202008) still aborted `Unable to find AMFI` (core dump now skipped: `Failed to generate core file ... error 14`, so 0039 works). Image `shim/out/shim-boot-0039u.img` uses `launchd_unsecure_cache=1`. Patch **0039**: do_coredump = 0 on SWEET (kern.coredump sysctl still works); CI `38945267341` -> `xnu/out-0039` (_do_coredump now in __common). Image `shim/out/shim-boot-0039w.img` = 0039 + sweet-0038hi.adt + ufsrw rootrw + `launchd_unsecure_cache=/System/Library/xpc/launchd.plist`. TODO later: real AppleMobileFileIntegrity IOService (sel 6 trust cdhash etc.).
- **Image v3 ready, awaiting user "flash".** Boot 0038w 17:38:10 UTC, photo (chat image 30): `SWEET AKS: keybagd sel 0 -> 0x0`, `sel 14 out 1/0 -> 0x0` (x2), `MKB_INIT: mount is with NO CPROTECT ... does not support Data Protection`, `System Keybag loaded`; then keybagd still opens /private/var/keybags/systembag.kb (0x100012d3c, for BackupKeyBagKeys) -> ENOENT, `no-effaceable-storage` not set -> `Can't load the keybag. tears in rain... Time to die` -> `FATAL KEYBAG ERROR: kb_load` -> reboot -> Halt/Restart Timed Out panic. Fix: ADT `/defaults/no-effaceable-storage` (mkadt.py; `shim/out/sweet-0038hi.adt`, `research/q0038-hi.adt`, QEMU OK) + file `/private/var/keybags/systembag.kb` (0600 root, dir 0700; XML plist {KeyBagKeys: data}). **v3 image** `/run/media/dipa/android/ios-sweet-ipsw/ios16-root-20H392-v3.img` = v2 + that file, fsck OK, SHA256 fa84274c...22df; `ios16-root-20H392-v3.simg` (img2simg: zero blocks become FILL chunks, so a full flash overwrites every block the rw boots changed). Flash: `fastboot -S 512M flash userdata ios16-root-20H392-v3.simg`, then boot `shim/out/shim-boot-0038e.img` (0038 + sweet-0038hi.adt + ufsrw=1 rootrw=1).
- **0038 AppleKeyStore (CI 38938744130 PASSED -> `xnu/out-0038`; QEMU msgbuf: `SWEET AKS: AppleKeyStore registered (no passcode, unlocked)`; phone image `shim/out/shim-boot-0038w.img` booted 17:38:10 UTC, `research/boot0038w.log`, photo pending).** QEMU full kernel log trick (fb.txt is only the last screen): `llvm-nm KERNEL | grep _msgbufp` -> `--hmp "x /1gx ADDR"` gives struct msgbuf address (static, 0xfffffe0007b56678 on 0038) -> `--hmp "x /3gx STRUCT"` gives bufc (3rd quad) -> `--hmp "memsave BUFC 0x20000 \"FILE\""` (quote the file name), `tr -d "\0" < FILE`. Same inputs give the same addresses. Boot 0037w 17:08:35 UTC, photo IMG_20261016_191052: bindfs fixed mount; mount-phase-1/2 pass; `cc_fips_test` boot task: all corecrypto FIPS POST tests PASSED in userspace; then keybag boot task `keybagd --init`: `MKB_INIT: FATAL KEYBAG ERROR: failed to load system bag`, `Could not get options entry from the device tree` (x2, IODeviceTree:/options = NVRAM, non-fatal), `REBOOTING INTO RECOVERY MODE` -> reboot -> panic `Halt/Restart Timed Out @IOPlatformExpert.cpp:884` (no restart path on SWEET).
  - keybagd (static libaks): load_devicebag (0x100012c30) calls aks_get_system (sel 14, 0-1 scalar in, 1 out) and loads /private/var/keybags/systembag.kb only if the result is 0xe00002f0 (NotFound); any other error -> fatal; SUCCESS -> skip the file (userspace-reboot path). systembag.kb is a plist {KeyBagKeys}; decrypted with effaceable storage unless IODeviceTree:/defaults has `no-effaceable-storage`. Image has no /private/var/keybags. has_data_protection: statfs of /private/var; no cprotect on our HFS -> device-bag volume mapping skipped.
  - libaks connection: IORegistryEntryFromPath / IOServiceMatching("AppleKeyStore"), IOServiceOpen type 0, then selector 0 (no args) must succeed.
  - **AppleKeyStore selector map (iOS 16.7 AppleKeyStore.framework, via `ipsw dyld disass`):** 0 open, 2 create_bag, 3 save_bag, 4 unload_bag, 5 set_system_with_passcode, 6 load_bag, 7 get_lock_state (1 in, 1 out; bit 2 = unlocked since boot), 9 unlock_device, 10 wrap_key, 11 unwrap_key, 12 unlock_bag/test_stashed_kek, 13 lock_bag, 14 get_system, 15 change_secret_se, 16 internal_state, 17 get_device_state (1 in, struct out <=4K: DER SET of SEQUENCE{UTF8 key, INTEGER}: ss state, sls lock_state (MKBGetDeviceLockState returns it), sb backoff, sbo, sfa failed attempts, sfao, sgs generation, sas assertions, sgpe grace, srcd countdown, sr reserved), 18 recover_with_escrow_bag, 19 obliterate_class_d, 20 drain_backup_keys, 21/22 set/clear_backup_bag, 23 get_bag_uuid, 24 rewrap_key_for_backup, 26/27 assert_hold/drop, 30/31 set/get_configuration, 33-37 stash, 38 auth_token_create, 40 generation, 41 fdr_hmac_data, 42 verify_password, 43 _aks_operation, 44 remote_session, 49/50 signing keys, 51/53/54 stash enable/persist/escrow, 55 unload_session_bags, 57/58 remote peer, 59-62 smartcard, 63 migrate_s_key, 65 set_keybag_for_volume_with_cookie_persona, 66/67 sync bags, 68 copy_volume_cookie_persona, 69-73 se_*, 74-79/84/85/99 fv_* (FileVault/VEK), 80/81 absinthe, 82 make_public_backup_bag, 83 drop_auxiliary_auth, 86 kext get/set options, 87 invalidate_bag, 88-91/94/95/106/107 se_*, 92 lower_iteration_count, 93 get_internal_info, 96-98/117 keybag_persona create/list/delete, 100/101 assert promote/consume, 102/103 notify_state set/is_set, 104 fairplay, 105 change_secret_epilogue, 108 delete_xart_leak, 110-113 backup volume, 114 sealed_hashes_set, 115 prewarm_sps, 118-128 AKSIdentity*/AKSGetLastUser.
  - Patch **0038**: `iokit/Kernel/arm/SweetKeyStore.cpp` (class AppleKeyStore on IOResources, IOUserClientClass AppleKeyStoreUserClient; personality in KernelConfigTables.cpp): 0/4/5/9/12/13/26/27/55/102 success, 14 -> handle 0, 7 -> 0x4, 17 -> DER state (ss 4, sls 0), others kIOReturnUnsupported; logs `SWEET AKS: <proc> sel N arg0 in a/b out c/d -> ret` for every call.
  - Tools: shared cache copied to `research/dsc/` (git-ignored; ipsw needs a writable dir for its .a2s symbol cache); `ipsw dyld disass research/dsc/dyld_shared_cache_arm64 --image AppleKeyStore|MobileKeyBag`; scratchpad `annot2.py BIN DIS FIXUPS` annotates llvm-objdump output with strings and import names (`ipsw macho info --fixups`).
- **0037 bindfs (phone boot 0037w pending photo).** Boot 0036mw 16:57:47 UTC, photo IMG_20261016_190102: WRITABLE ROOT WORKS: `/dev/ufsroot0 on / (hfs, local, noatime)` after mount_hfs update (GetMasterBlock EBUSY harmless), coredump of mount written to /cores (rw). Then `mount: failed to mount /private/preboot/5CBE3601.../usr/standalone/firmware -> ...: Operation not supported by device (19)` -> exit 74 -> launchd panic `mount[2] exited`. Cause: the macOS-derived config had nullfs but no bindfs (ENODEV = unknown fs type). Caller passes env 0 -> bind not required, ENOENT (missing source dir) tolerated. Patch **0037** adds `bindfs` to FILESYS_BASE in MASTER.arm64.sweet; CI `38936550483` -> `xnu/out-0037` (bindfs_vfsops present; QEMU probe regression OK). Image `shim/out/shim-boot-0037w.img` (0037 + sweet-0036hi.adt + ufsrw=1 rootrw=1) booted 17:08:35 UTC (`research/boot0037w.log`). NOTE: userdata has now been modified by rw boots; it no longer equals the v2 image, so sparsediff with v2 as OLD is not safe any more (full reflash or a new baseline needed).
- **0036 phone: launchd boot tasks run; mount -P 1 needs /chosen/boot-manifest-hash.** Boot 0036hr 16:15:32 UTC, photo IMG_20261016_185236: platform check passes; fsck boot task runs (`fsck: not booting main or diagnostic OS. Skipping fsck on OS container`); mount-phase-1: `failed to get filesystem info` x2 (no IODeviceTree:/filesystems/fstab, non-fatal), `mount: data volume missing, but not required in env: 0`, mount_hfs update of /: `GetMasterBlock: Error 16 opening /dev/ufsroot0` (EBUSY, mounted block dev, non-fatal) then mount() EROFS (read-only boot) -> `mount: / failed with 1`; then `failed to get boot-manifest-hash` -> errx exit 66 -> launchd panic `mount[3] exited`. /sbin/mount: fn 0x100005f90 reads IODeviceTree:/chosen boot-manifest-hash (hex), bindfs-mounts /private/preboot/<HEX>/usr/standalone/firmware (ENOENT tolerated unless required). `tools/mkadt.py` now adds `boot-manifest-hash` = SHA-384("sweet boot manifest") (5CBE3601...5205). ADTs `shim/out/sweet-0036hi.adt`, `research/q0036-hi.adt` (QEMU probe OK, csops 0x26000001). Image `shim/out/shim-boot-0036mw.img` (0036 + new ADT + ufsrw=1 rootrw=1), booted 16:57:47 UTC (`research/boot0036mw.log`): FIRST WRITABLE BOOT of userdata (restore source: v2 image on SSD).
- **0036 CS_SIGNED (phone boot 0036hr pending photo).** Phone boot 0035hr 2026-10-16 15:57:02 UTC (`research/boot0035hr.log`, photo IMG_20261016_180249): highmem works on hardware; shared cache maps (trust-cache warnings only), Apple launchd runs (`Darwin Bootstrapper Version 7.0.0`, `entering ondemand mode`), starts boot task fsck, then userspace panic `boot task is not a platform binary (fsck, /sbin/fsck)`. launchd+0x3fea0: `csops(pid, CS_OPS_STATUS)` must have bit 0x04000000. Cause: nothing set CS_SIGNED (AMFI does it in vnode_check_signature), so csproc_get_blob() returns NULL for every process and csops never reports CS_PLATFORM_BINARY (also breaks per-process cdhash/entitlement queries). QEMU probe init (`csops` status printer, scratchpad csq/) on 0035: `0x02000001`; patch **0036** (`*cs_flags |= CS_SIGNED` in the SWEET AMFI hook), CI `38929635791` -> `xnu/out-0036`: `0x26000001`. Images `shim/out/shim-boot-0036hr.img` / `-0036hw.img` (same cmdlines as 0035). 0036hr booted 16:15:32 UTC (`research/boot0036hr.log`). Next launchd boot tasks (embedded __config plist): fsck -qL and mount -P 1/2 (RequireSuccess); no /etc/fstab on the image.
- **0035 ENTITLEMENTS + PLATFORM BINARIES (QEMU verified).** `xnu/patches/0035-sweet-amfi-entitlements-platform-binaries.patch`: new `iokit/Kernel/arm/SweetEntitlements.cpp` (OSObject subclass: OSDictionary from OSUnserializeXML of the signature's XML entitlements + original XML for CS_OPS_ENTITLEMENTS_BLOB); `bsd/kern/sweet_amfi.c` answers queryEntitlementBoolean/String(+WithProc, string also matches array members), copyEntitlementAsOSObject(+WithProc, retained), asdict (retained), get_xml (kalloc_data copy); built-in MAC policy "SWEET AMFI" (registered from bsd_init before vfs/exec) with mpo_vnode_check_signature: every signed binary on the MNT_ROOTFS mount gets CS_PLATFORM_BINARY (stand-in for AMFI's static trust cache: iOS system binaries are ad-hoc, cd_flags 0x2, platform byte 0), and attaches entitlements ONLY for the writable copy (cs_blob != csb_ro_addr; revalidation passes the RO blob). LESSON: first version attached in adjustContextWithoutMonitor -> QEMU `unable to adjust OSEntitlements context without monitor: 53` because ubc_cs_convert_to_multilevel_hash (4K-page signatures on 16K kernel) sets csb_entitlements_blob = NULL; ALL iOS 16 binaries (launchd, backboardd, SpringBoard) use 4K code pages, so this would have broken launchd on the phone. Boot-arg `sweet_amfi_debug=1` logs `SWEET AMFI: <ident>: N entitlements (test: ...)`. `tools/mkinit.py OBJ OUT [ENTS.plist]` adds an XML entitlements blob (special slot -5; default output byte-identical). QEMU `research/q0035-ent` (RAM disk `research/root-hfs-ent.img`, init with 3 test entitlements, highmem): `org.sweet.init: 3 entitlements (test: bool 1 string 1 array 1)` then init PID 1. MAC policies loaded: 0034 = 1, 0035 = 2 (QMP `mac_policy_list`). CI `38909807230` -> `xnu/out-0035`. Phone images: `shim/out/shim-boot-0035hr.img` (highmem, ro), `-0035hw.img` (highmem, +ufsrw=1 rootrw=1), `-0035r.img` (low mem fallback).
- **PHONE TEST ORDER (updated):** 0035hr -> if instant reset, 0035r -> then 0035hw.

- **HIGHMEM: XNU in the upper DDR bank, ~3.95 GiB (was 1.2 GiB).** Live FDT memory = <0x80000000 2G> + <0x1_00000000 0xfcc00000>; all fixed reserved-memory carve-outs are in the low bank (highest: ramdump_fb 0xaf000000, rmtfs ~0xfde01000), dynamic pools have alloc-ranges <= 0xffffffff, UFS node has no `iommus` (Linux DMAs anywhere). `tools/mkadt.py --highmem` sets /chosen dram-base 0x100000000 dram-size 0xfcc00000; `tools/mkpayload.py` now takes phys_base/mem_size from the ADT (default payloads byte-identical, verified); `tools/qemu-sweet.py` sizes -m from the payload (8G for highmem). Patch **0034** (`0034-sweet-ufs-dma-above-4g.patch`): UFS refuses DMA memory above 4G without UFSHCI CAP.64AS (bit 24), logs `DMA at 0x...`. CI `38905889883` success -> `xnu/out-0034`. **QEMU verified** (`research/q0034-hi`, ADT `research/q0034-hi.adt` --qemu --highmem, HFS RAM disk): phys_base 0x100000000, init PID 1 heartbeat, no panic; `max_mem` = `mem_size` = 0xfcc00000 read via QMP (`research/q0034-hi-mem`). Phone images: `shim/out/shim-boot-0034hr.img` (read-only) / `-0034hw.img` (+ufsrw=1 rootrw=1), ADT `shim/out/sweet-0034hi.adt` (asmb SIP + sweet-ufs + highmem). PHONE RISK: unknown runtime TZ/XPU protection in the upper bank would show as an instant reset; fall back to 0033r/w. Watchdog ruled out for the overnight reset: msm-watchdog bark is 20 s (qcom,bark-time 0x4e20) yet panic screens stay up for many minutes.

- **Offline research 2026-10-16 (user away, phone unavailable). Images rebuilt** `shim/out/shim-boot-0033r.img` / `-0033w.img` now also carry `wdt_test=no_user_checkin`. NEXT ON PHONE: boot 0033r (expect past in6_nigroup), then 0033w (first writes: rw root fixes HFS link-chain bits itself and gives /var for launchd sockets /var/run/syslog, /var/run/lockdown.sock).
- **launchd.plist** (`/System/Library/xpc/launchd.plist`, compiled; 532 daemons, 66 RunAtLoad/KeepAlive, list in scratchpad `early-daemons.txt`). `_PanicOnCrash` daemons: containermanagerd/usermanagerd (InternalOnly), lockdownd/remoted/trustd/remotepairingdeviced (AutomationOnly), **watchdogd unconditional** (KeepAlive SuccessfulExit=false). watchdogd needs IOKit `IOWatchdog` kext service; if absent it exits only when `kern.hv_vmm_present` (ADT `/defaults/vmm-present`, hvg_sysctl.c) or with boot-arg `wdt_test=no_user_checkin` ("detected testing boot-args to not run, exiting"; reads kern.bootargs). Using the boot-arg (vmm-present would change many daemons; keep as an option).
- **GUI path research (QuartzCore in the shared cache, `ipsw dyld str CACHE STR`, ~10 s/search):** CA::WindowServer has IOMFBServer/IOMFBDisplay (Apple DCP/IOMobileFramebuffer), AppleCLCDDisplay, AppleRGBOutDisplay, **VirtualServer/VirtualDisplay** and **MemorySurface**, EAGLServer. Renderers: CA::OGL::MetalContext, GLContext and a **CPU software rasterizer CA::OGL::SW** (samplers/blend modes; "image is too large for software renderer"). Env knobs: `CA_ENABLE_OGL`, `CA_DISPLAY_TYPE`, `CA_FORCE_LOCAL_SERVER` (249 CA_* vars). Hypothesis (unverified): backboardd's render server could run a VirtualServer/MemorySurface with the SW renderer and we copy the surface to the ABL framebuffer -> needs disassembly of CA::WindowServer server creation. Expected other GUI walls: IOSurface (closed-source kext; needs a reimplementation), IOMobileFramebuffer user client, IOHID touch events, AppleKeyStore/keybag (SEP) for lock state, MobileGestalt answers (AppleCLCD etc.).

- **0032r RESULT (boot 05:07:50 UTC, `research/boot0032r.log`, photo IMG_20261016_071200): SHARED CACHE MAPPED, LAUNCHD RUNS.** With SIP relaxed (ADT asmb) the `not in trust cache` lines are only warnings for every subcache (.31 ... .42.dyldlinkedit); no SIP rejection; libSystem loads; launchd configures networking (`skip attaching fsw to lo0 using legacy TX model`) -> kernel data abort far 0x28 in `SHA1Init` (symbolized as sha1_init) from `in6_nigroup` (IPv6 on lo0): g_crypto_funcs NULL. Kernel addresses are unslid: `~/swift/usr/bin/llvm-symbolizer --obj=KERNEL ADDR` works directly.
- **0032** BearSSL SHA-1 (`0032-sweet-bearssl-sha1.patch`), **0033** BearSSL SHA-384/512 (`0033-sweet-bearssl-sha384-sha512.patch`, BearSSL ctx stored in SHA512_CTX, static-asserted to fit; ubc_subr.c uses SHA-384 for code directories). `0020-stage-bearssl.sh` now also stages hash/sha1.c, hash/sha2big.c, codec/{dec,enc}{32,64}be.c. CI `38854909053` success (0032-only run `38854802073` superseded). Kernel `xnu/out-0033` (SHA1Init -> _br_sha1_init verified by disassembly; nm symbols have a leading underscore). Images (ADT sweet-0032): `shim/out/shim-boot-0033r.img` (read-only), `shim-boot-0033w.img` (+ufsrw=1 rootrw=1). Still NULL g_crypto_funcs users: des, chacha20poly1305, rsa, aesxts, rand, flow_divert.
- `research/check-patch-order.py` now skips patches touching CI-staged sweet_hfs sources (0031) instead of stopping.

- **0031r RESULT (boot 05:03:52 UTC 2026-10-16, `research/boot0031r.log`, photo IMG_20261016_070508): SHARED CACHE FOUND.** dyld now opens `dyld_shared_cache_arm64` (v2 image hard links), kernel refuses to map it: `shared_region: ... map(...'dyld_shared_cache_arm64'): not in trust cache` -> `vnode is not SIP-protected` (vm_unix.c: macOS arm64 path needs trust cache, else root-owned + SF_RESTRICTED unless CSR_ALLOW_UNRESTRICTED_FS) -> `dyld cache '(null)' not loaded: syscall to map cache into shared region failed` -> libSystem not loaded -> coredump to /cores fails error 30 (EROFS) -> panic initproc failed -> "MACH Reboot" (spins; screen kept). Lots of `hfs: set hardlink bit on vol=iOSRoot cnid=... linkid=...` spam (Linux-made hard links lack the link-chain bit; read-only mount cannot persist the fix). FIX: ADT `/chosen/asmb` with `lp-sip0`=0x6f (u64; incl. CSR_ALLOW_UNRESTRICTED_FS) and `lp-sip1`=1 (unauthenticated root), `tools/mkadt.py` -> `shim/out/sweet-0032.adt`. Images with kernel 0031: `shim/out/shim-boot-0032r.img` (read-only) and `shim-boot-0032w.img` (+ufsrw=1 rootrw=1).

- **2026-10-16 morning:** userdata now = **v2** image (`diff-v1-v2.simg` flashed 21:06:50 UTC 2026-10-15, OKAY, `research/flash-userdata-diff-v2.log`); future diffs use `ios16-root-20H392-v2.img` as OLD. Booted `shim-boot-0029k.img` (ignition_level=1) right after (`research/boot0029k-v2.log`); **no photo** (user asleep). Next morning the phone was in PixelOS recovery = some hardware reset (ABL then booted Android, which cannot use userdata). OBSERVATION: our kernel cannot reset the SoC itself (`PE_halt_restart` is never set; reboot/halt print "MACH Reboot"/"CPU halted" and spin), so the reset came from outside XNU: Qualcomm watchdog or a TZ/XPU violation. Unknown which; re-boot 0029k and watch/video until the reset. Do NOT tap factory reset/format data in recovery (would wipe the iOS image).
- **0030** (`xnu/patches/0030-sweet-ufs-writes.patch`, CI `38852655542`): UFS WRITE(10) + read-modify-write for partial 4 KiB blocks + SYNCHRONIZE CACHE (DKIOCSYNCHRONIZE), only with boot-arg `ufsrw=1`; `ufs_write_blocks` re-checks partition bounds before every write (only place data goes out).
- **0031** (`xnu/patches/0031-sweet-read-write-root.patch`, CI `38852837176`): boot-arg `rootrw=1` clears MNT_RDONLY before the root mount (no data volume on sweet: /private/var is on the root; image has no /etc/fstab); Apple HFS accepts a dirty non-journaled ROOT read-write on SWEET (logs "mounting dirty non-journaled root read-write"). Later: journaled HFS for crash safety. Kernel `xnu/out-0031` (CI `38852837176` success, 5m31s; 0030 run cancelled by the newer push). Boot images (phone ADT `sweet-0028.adt`, ramdisk byte-matched): `shim/out/shim-boot-0031r.img` = 0029k args (read-only, ignition_level=1) and `shim/out/shim-boot-0031w.img` = same + `ufsrw=1 rootrw=1`. PLAN: boot 0031r first and film until the reset (diagnose overnight reset), then 0031w (first ever writes to userdata; v2 image on the SSD is the restore source). `research/check-patch-order.py` cannot check 0031 (staged sweet_hfs files are not in its index); CI stage scripts run first, so CI is the check.

- **ignition_level=1 result** (boot 21:01:39 UTC, `research/boot0029k.log`, photo IMG_20261015_230308): preboot/cryptex stages skipped (need >= 2/3), `dylib_cache: finding shared cache on system volume: ignition level = 1, search root fd = 4, subpath = System/Library/Caches/com.apple.dyld/` -> not found -> `ignition boot failed: 19` -> no shared cache -> libSystem not loaded. FIX IN PROGRESS: image v2 = copy of the flashed image + `/System/Library/Caches/com.apple.dyld/` with HARD LINKS to the 44 cryptex cache files (no extra space; avoids symlink-following doubts), then `tools/sparsediff.py ios16-root-20H392.img ios16-root-20H392-v2.img diff.simg` and flash only the diff. Boot with `ignition_level=1` (shim-boot-0029k.img).
- **ignition_level=0 result** (boot 20:58:07 UTC, `research/boot0029j.log`, photo IMG_20261015_230037): all stages skipped as "ignition level insufficient" (hello/preboot/cryptex1 sniff >= 2, select os cryptex path/graft >= 3, **dyld_cache >= 1**), `ignition boot failed: 89`, "ignition partially disabled", then same `Library not loaded: /usr/lib/libSystem.B.dylib (no such file, no dyld cache)`. => dyld gets the shared cache directory from ignition's dyld_cache stage. Next: `ignition_level=1` (`shim/out/shim-boot-0029k.img`) to skip preboot/cryptex stages but run dyld_cache; its log "finding shared cache on %s ... subpath = %s" will show where it searches. If it searches rootfs /System/Library/Caches/com.apple.dyld, add a symlink there (image rebuild; consider a diff-only sparse flash tool to avoid rewriting 12 GB).
- **APPLE dyld/launchd RUNNING (libignition) with `unentitled_ios_sim_launch=1`** (boot 20:53:24 UTC, `research/boot0029i.log`, photo IMG_20261015_225617): kernel prints "Allowing spawn of iOS binary ... boot-arg set to true"; `shared_region: ... check_np ... vm_shared_region_start_address() failed` (no region yet, normal); dyld's built-in **libignition** (Darwin Ignition Sequence 1.0.0, libignition-51~1974; prints rd=ufsroot0, hardware target sweet, ignition level 0x5, platform 0x2, boot spec local, 7 stages): `hello from launchd.1` -> `preboot: mounting preboot` -> `failed to lookup preboot: 25` (ENOTTY: looks for a separate Preboot volume by role) -> ignition fails -> dyld `Library not loaded: /usr/lib/libSystem.B.dylib ... (no such file, no dyld cache)` -> launchd exit -> panic initproc failed. dyld boot-args found via strings: `ignition_level`, `ignition_force_dylib_root` (forced rootfs/livefs/cryptex fallback), `ignition_halt_after`, `ignition_live_app_graft`; dyld cache search paths include /System/Cryptexes/OS, /System/Volumes/Preboot/Cryptexes/OS/, /private/preboot/Cryptexes/OS/ (present in our image). Next try `ignition_level=0` (`shim/out/shim-boot-0029j.img`).
- **APPLE launchd EXECUTED FROM UFS (2026-10-15).** Flashed iOS image: `img2simg` -> `ios16-root-20H392.simg` (12.1 GB) then `fastboot -S 512M flash userdata ...simg` (24 chunks, 307 s, `research/flash-userdata-ios16.log`; a raw-image flash was killed by earlyoom at 2.6 GB RSS - always flash the sparse image). ABL fastboot hung on getvar after the flash; power+vol-down fixed it. Boot 0029u 20:49:04 UTC (`research/boot0029u-ios16.log`), photo IMG_20261015_225134: `hfs: mounted iOSRoot` -> load_init_program /sbin/launchd -> panic `unexpected SIGKILL of launchd (CS_KILLED) with reason -- namespace 9 code 0xe` = OS_REASON_EXEC / EXEC_EXIT_REASON_WRONG_PLATFORM: our kernel is XNU_TARGET_OS_OSX, iOS-platform binaries are "alien" and refused unless spawn attr platform set or DEVELOPMENT TUNABLE `unentitled_ios_sim_launch`. Next try: same kernel, cmdline + `unentitled_ios_sim_launch=1` (`shim/out/shim-boot-0029i.img`). LONGER TERM: macOS-config kernel marks iOS maps alien (vm_map_mark_alien) and differs from iOS in many policies; an iPhoneOS-config kernel build may eventually be needed.
- **iOS 16 ROOT IMAGE BUILT:** `/run/media/dipa/android/ios-sweet-ipsw/ios16-root-20H392.img` (16 GiB case-sensitive HFS+, label iOSRoot, 12 GB used, fsck OK after `fsck.hfsplus -y` rewrote 32 non-ASCII localized WorkflowKit Shortcut names Linux decomposes differently). Built by `tools/mkiosroot.sh OS.dmg SYSTEMOS.dmg APPOS.dmg OUT.img [SIZE]` (needs sudo; apfs-fuse as root; OS dmg is UDIF -> link must end .dmg). Contents: iPhone X 20H392 OS root + SystemOS cryptex at /private/preboot/Cryptexes/OS (so /System/Cryptexes/OS -> cache, 44 files, dyld_v1 arm64) + AppOS at .../App. /sbin/launchd and /usr/lib/dyld root:wheel 0755. NEXT: (confirm) `fastboot flash userdata ios16-root-20H392.img` (auto-sparse), boot 0029u (rd=ufsroot0) -> Apple launchd attempt.
- **MILESTONE ON HARDWARE: BOOT FROM INTERNAL FLASH.** 0029 CI `38797924912` PASSED, `xnu/out-0029` SHA256 `a68bc847...2a37`. Image `shim/out/shim-boot-0029u.img` (payload-0029u = 0029 kernel + `shim/out/sweet-0028.adt` + `rd=ufsroot0`, NO RAM disk). Boots 20:01:34 and 20:12:37 UTC (`research/boot0029u*.log`), photo IMG_20261015_221403: `SWEET UFS: "userdata" on LUN 0: first block 0x2b8c00, 109643 MiB, read-only` -> `BSD root: ufsroot0, major 1, minor 0` -> `hfs: mounted SweetRoot on device b(1, 0)` -> `SWEET: root volume is not authenticated (error 25); continuing unsealed` -> `load_init_program ... /sbin/launchd` -> `*** SWEET userspace: init running as PID 1 ***` -> heartbeat (ran for minutes unattended). userdata currently holds the 8 MB `research/root-hfs.img`. NEXT: build a multi-GB HFS+ image with the iOS 16 (iPhone X 20H392) userland (OS rootfs + SystemOS cryptex contents incl. dyld shared cache at /System/Library/Caches/com.apple.dyld; preserve modes/owners/symlinks; decompress LZBITMAP via apfs-fuse), flash it to userdata (sparse, needs user OK), then try Apple's dyld/launchd. Driver is read-only (root mounts RDONLY), fine for first launchd attempts.
- **userdata FLASHED with the 8 MB HFS test volume** (user said "flash it", 2026-10-15 19:53:17 UTC, `research/flash-userdata-hfs-test.log`: `fastboot flash userdata research/root-hfs.img` OKAY; pre-checks: one sweet device, partition-size:userdata 0x1AC4BFB000, partition-type f2fs, image fsck OK, SHA256 3626ea69...). Android userdata is now destroyed (expected/approved). Boot 0028u at 19:53:20 (`research/boot0028u-hfs.log`), photo IMG_20261015_215541: `BSD root: ufsroot0` -> **`hfs: mounted SweetRoot on device b(1, 0)` from internal UFS** -> panic `rootvp not authenticated after mounting @bsd_init.c:931` (arm64 macOS-config requires FSIOC_KERNEL_ROOTAUTH sealed root for non-ramdisk roots). Patch **0029** (`dd1c284`): SWEET logs `SWEET: root volume is not authenticated (error N); continuing unsealed` instead of panicking (Apple configs keep the panic; pivot_root still requires auth). CI **`38797924912`** running. Next: download out-0029, phone image with sweet-0028.adt + rd=ufsroot0 (no RAM disk), boot -> expect init from UFS.
- **UFS ROOT DRIVER VERIFIED ON HARDWARE (read-only).** 0028 CI `38796139570` PASSED, `xnu/out-0028` SHA256 `8b981640...9da6`; QEMU HFS RAM-disk regression `research/q0028-hfs` still runs init. Phone boot 2026-10-15 19:50:24 UTC (`research/boot0028u.log`, image `shim/out/shim-boot-0028u.img`, phone ADT `shim/out/sweet-0028.adt` with /sweet-ufs, NO RAM disk, `rd=ufsroot0`), photos IMG_20261015_215151/215220: `SWEET UFS: "userdata" on LUN 0: first block 0x2b8c00, 109643 MiB, read-only` -> `BSD root: ufsroot0, major 1, minor 0` -> `hfs_ValidateHFSPlusVolumeHeader: unknown Volume Signature : f188` (Android-encrypted data, as expected) -> `cannot mount root, errno = 19`, kernel retries mountroot (no panic). Nothing written to flash. NEXT (destructive, needs user confirmation right before): `fastboot flash userdata research/root-hfs.img` (8 MB HFS with test init) then boot rd=ufsroot0 -> expect init from internal flash.
- **PATCH 0028 (`33aceac`): XNU read-only UFS root device**, CI **`38796139570`** running (next artifacts xnu/out-0028, research/bt29, run29.log). `bsd/dev/sweet_ufs.c`: reuses ABL's UFSHCI state (like the shim probe), takes over UTRL at a kmem_alloc_contig region (DMA layout: UTRL 0x0, UCD 0x1000, 1 MiB bounce 0x4000), verifies UTRLBA readback before any doorbell, IE=0 polled, one SCSI cmd at a time on LUN0 (TUR x3, READ(10) via bounce, PRDT 256 KiB chunks), flush_dcache64 by PA around each command (host not dma-coherent per DT), finds GPT partition by name (`ufsroot=` boot-arg, default `userdata`), exposes `/dev/ufsroot0`/`rufsroot0` (512-byte logical sectors, physical 4 KiB, DKIOC* ioctls), refuses writes (EROFS). IOKitBSDInit: `rd=ufsroot0` -> sweet_ufs_rootdev() (lazy init) else panic. ADT: `tools/mkadt.py` adds `/sweet-ufs` reg <0x1d84000 0x3000> for the PHONE only (not --qemu). Local compile OK, imports resolve. Sandbox research/bt28 (pre0028 originals). FIRST PHONE TEST PLAN (non-destructive): boot 0028 with phone ADT + `rd=ufsroot0` and NO RAM disk: expect `SWEET UFS: "userdata" on LUN 0: first block 0x2b8c00, 109643 MiB` + `BSD root: ufsroot0`, then root mount failure (userdata is still Android-encrypted) -> panic. That validates the driver before flashing an HFS image into userdata (needs explicit user confirmation at that time).
- **SUPERSEDES the 64 GiB iosroot GPT plan: user said "u can delete android" (2026-10-15).** Use the existing `userdata` partition (LUN0 sda34, 4K LBA 0x2B8C00, 0x1AC4B MiB ~107 GiB) directly as the iOS root: NO GPT changes. Keep bootloaders, recovery (OrangeFox), modem/persist/fsg/modemst untouched. Write the HFS image later with `fastboot flash userdata` (sparse, auto-split under the 768 MiB limit). Android will no longer boot normally (expected; reinstallable). Order: XNU UFS driver first, read-only against the current GPT; flash only once it can locate userdata. Nothing erased yet.
- **DECIDED (user, 2026-10-15): 64 GiB `iosroot` on LUN0 (sda), taken from userdata (wipes Android user data; Android/super kept).** Planned GPT (4K LBAs): userdata 0x2B8C00..0xD7D6FF (~43 GiB, keep type/unique GUIDs and attributes); iosroot 0xD7D700..0x1D7D6FF (0x1000000 blocks = 64 GiB, 1 MiB aligned); backup GPT area unchanged. Procedure: user backs up phone data -> boot OrangeFox recovery (adb) -> back up GPT (sgdisk --backup + raw dd of LBA 0-5 and last 6 blocks) to research/ -> sgdisk edit -> Format Data -> verify Android boots to setup. NOT EXECUTED YET.
- **INTERNAL UFS WORKS FROM THE SHIM (read-only), user authorized internal-UFS approach incl. flashing (2026-10-15, "i allow everything").** Shim probe `shim/ufs.c` (commit `12ed3ed` + filter): ufshc@1d84000 is UFSHCI 2.1 (ver 0x210, cap 0x1587031F, 32 slots), ABL leaves HCE=1, HCS=0x10F (device present, lists ready, UIC ready); probe takes over UTRL at its own buffer (verifies UTRLBA readback before any doorbell), TEST UNIT READY/READ CAPACITY/READ(10) all succeed. LUN0 = 0x1D7D800 x 4 KiB (~126.6 GB), valid GPT (64 entries at LBA 2). Photos IMG_20261015_212916/213325/213429. Big LUN0 partitions (start in 4K LBAs / MiB): super 0xCA00/0x2200 (8.5 GiB), logdump 0x22CA00/64, minidump 0x230A00/128, rawdump 0x238A00/128, recovery 0x240C00/128, cache 0x248C00/384 ext4, exaid 0x260C00/384, cust 0x278C00/1024 ext4, **userdata 0x2B8C00/0x1AC4B MiB (~107 GiB), fs unreadable = encrypted (metadata encryption)**. cache..cust contiguous = only 1.75 GiB (too small for iOS ~10+ GiB). Plan needing user consent: shrink userdata in GPT (wipes Android data) and add an `iosroot` partition at the end of LUN0. LUNs 1-5 not listed yet (sdb..sdf backed up in backup/lun).
- **fastboot limit measured (2026-10-15, read-only getvar):** `max-download-size: 805306368` (768 MiB); `max-fetch-size` unsupported; `is-userspace: no` (ABL fastboot). A `fastboot boot` image (shim+kernel+RAM disk) must be < 768 MiB, so the 2.5 GiB iOS shared cache cannot ride in the boot RAM disk even if XNU gets all RAM. Real userland needs storage access (UFS driver, or USB host) or a much smaller cache. Unlocking full RAM is still needed later (GUI).
- **iOS 16 USERLAND SOURCE (Claude, 2026-10-15).** Chose **iPhone X (iPhone10,3/10,6, D22/D221AP)** iOS **16.7.16 (20H392)** over iPhone 8: same A11 (no PAC -> plain arm64, runs on Kryo 470/ARMv8.2), last iOS for A11; X userland is home-button-less and tall-screen (1125x2436 vs sweet 1080x2400), better fit for later GUI. Note the X has its OWN SystemOS cryptex (different digest from iPhone 8's). IPSW URL in `research/ipsw-x/URL.txt` (+ BuildManifest). Images on the user's external SSD (NOT in git, do not format that disk: it holds the user's photos): `/run/media/dipa/android/ios-sweet-ipsw/iPhone10,3_16.7.16_20H392/` — `087-86593-047.dmg` = Cryptex1,SystemOS (2,743,074,816 B), `087-86698-044.dmg` = OS rootfs (4,730,814,044 B), both zip CRC-32 verified, plus Firmware/*.root_hash/.trustcache/.mtree. AppOS cryptex is 087-86715-047.dmg (10 MB, same as iPhone 8).
  - Images are raw APFS; files use LZBITMAP (decmpfs type 14). 7z cannot decode. Tools: `ipsw` 3.1.738 (AUR ipsw-bin, user-approved) needs apfs-fuse on Linux; **apfs-fuse** built in user space (system cmake broken: cmake 4.4.4 wants libjsoncpp.so.27, jsoncpp 1.9.6 installed = partial upgrade, NOT fixed) with pip cmake + `-DCMAKE_POLICY_VERSION_MINIMUM=3.5 -DCMAKE_CXX_FLAGS="-include cstdint"`, installed to `~/.local/bin/apfs-fuse` (+apfs-dump-quick). Mount via a comma-free symlink (apfs-fuse splits options on ',' in `iPhone10,3`; exFAT has no symlinks -> put link elsewhere): `apfs-fuse LINK/087-86698-044.dmg MNT` -> `MNT/root/...`; unmount `fusermount3 -u MNT`.
  - Verified from headers: `dyld_shared_cache_arm64` magic `dyld_v1   arm64`; `/sbin/launchd`, `/usr/lib/dyld` = cputype 0x100000c subtype 0 (plain arm64). libSystem exists only inside the cache.
  - **BLOCKER for real userland via RAM disk:** shared cache = 3.10 GiB in 44 files (~2.5 GiB without the 592 MB `.symbols`), but the kernel manages only 1.20 GiB (0xb0000000..0xfd000000). Options: (A) give XNU the phone's full ~6 GB (banks 0x80000000+2G and 0x100000000+0xfcc00000, carve-out holes need pmap support) AND check fastboot max-download-size for a multi-GB boot image; (B) storage driver (Qualcomm UFS) to read a root from flash (no flashing allowed: would need a file/partition strategy); (C) run against individual dylibs extracted from the cache (uncertain).
- **MILESTONE ON HARDWARE: HFS+ ROOT FILESYSTEM -> PID 1.** Boot 2026-10-15 18:22:12 UTC (`research/boot0027b.log`, image `shim/out/shim-boot-0027b.img`), photo `IMG_20261015_202334.jpg`: `BSD root: md0` -> `hfs: mounted SweetRoot on device b(1, 0)` -> `load_init_program: attempting to load /sbin/launchd` -> `*** SWEET userspace: init running as PID 1 ***` -> repeated `SWEET init: still alive`, no panic. Kernel 0027 (built-in Apple OSS HFS + BearSSL MD5), init with SP alignment fix. NEXT: real iOS 16 userland on the HFS image (dyld, libSystem/dyld shared cache, launchd). Known gaps: entitlements (none granted), SHA-1/SHA-384/512 providers, no storage driver (RAM disk only), root mounted read-only.
- **PHONE HFS ROOT (0027) + SIGBUS ROOT-CAUSED.** Phone boot 2026-10-15 17:49:06 UTC (`research/boot0027.log`, photo `IMG_20261015_200031.jpg`): `hfs: mounted SweetRoot on device b(1, 0)` (HFS works on hardware), init printed its first line, then `pid 1 exited -- exit reason namespace 2 subcode 0xa` = SIGNAL/SIGBUS -> `initproc failed to start` panic. Diagnostic boot 18:08:13 UTC (`research/boot0027d.log`, image `shim/out/shim-boot-0027d.img`, diag init `research/diag-init` from scratch diag-init.S with [a][b][c] markers, `cs_debug=1`; photo `IMG_20261015_201547.jpg`): output `PID [a][b]` then SIGBUS -> fault at first `strb w21,[sp]`; no code-signing messages. Cause: kernel enters a static binary with sp at argc, not necessarily 16-aligned (depends on arg/apple string lengths, differs mockfs vs HFS); EL0 SP alignment check -> EXC_ARM_SP_ALIGN -> SIGBUS (sleh handle_sp_align). QEMU does not enforce SP alignment. NOT a kernel bug: real binaries start in dyld which aligns. Fix `1a8fc15`: sweet-init aligns sp at entry. Rebuilt `research/root-hfs.img`, QEMU `research/q0027-hfs2` OK. Phone image `shim/out/shim-boot-0027b.img` SHA256 `098ba46c...c5c` (payload-0027b, ramdisk match check-0027b) ready, awaiting FASTBOOT. Lesson: Assembly `;` is a comment in Apple arm64 asm (use .macro, not ;-joined #define).
- **HFS ROOT WORKS (QEMU).** 0027 CI `38779441895` PASSED, `xnu/out-0027` SHA256 `a8643886...5f6a`. QEMU `research/q0027-hfs` (RAM disk = `research/root-hfs.img`, rd=md0): `BSD root: md0` -> `hfs: mounted SweetRoot on device b(1, 0)` -> `load_init_program: attempting to load /sbin/launchd` -> `*** SWEET userspace: init running as PID 1 ***` + heartbeat, no panic. Phone image `shim/out/shim-boot-0027.img` (payload-0027 = 0027 kernel + sweet-0021.adt + root-hfs.img + rd=md0, ramdisk byte-match check-0027) ready; awaiting FASTBOOT for phone test.
- **HFS ROOT WORK (Claude), patches 0026-0027.**
  - 0026 (`f0e990c` + link fix `64c96f4`): Apple OSS **hfs-627.100.6** (commit `31d5ec238dfab485e78a9a30b8b92d13e8914f03`, paired with xnu-8796.141.3 in macos-135 release.json) staged by `xnu/patches/0026-stage-hfs.sh` into `bsd/sweet_hfs` (core + hfs_encodings; AppleKeyStore include/key prototypes guarded by CONFIG_PROTECT; SDK TargetConditionals copied). New config option `sweet_hfs` (MASTER + MASTER.arm64.sweet); 40 `optional sweet_hfs` files; Makefile.template foreach adds `_CFLAGS_ADD = -include sweet_hfs_compat.h -I...` (MUST come after kernel -D flags; compat undefs BSD/XNU_KERNEL_PRIVATE and the CONFIG_* HFS tests so kext-config.h decides: macOS profile, no content protection). `sweet_hfs_iokit.c` replaces hfs_iokit.cpp/hfs_encodings_kext.cpp: `sweet_hfs_register()` called in bsd_init after vfsinit (encodings init, vfs_fsadd VFS_TBLCANMOUNTROOT, zones, sysctls); is_ejectable 0, iterate_media none, serial KERN_NOT_SUPPORTED, OSKextGetCurrentLoadTag -> kOSKextInvalidLoadTag (renamed via compat macro). hfs_encodings' own `hfs_allocated` renamed per object (separate kexts on Apple; first CI `38777325964` failed on that duplicate at link). mockfs now validates Mach-O magic (its TODO) so non-Mach-O roots fall through to HFS (new fs entries come AFTER mockfs in vfsconf). CI `38778133720` PASSED, `xnu/out-0026` SHA256 `0b49170c...701a`, prints `SWEET HFS: hfs-627.100.6 registered`.
  - HFS+ image: `research/root-hfs.img` (8 MB, mkfs.hfsplus from AUR hfsprogs installed with user approval; loop-mounted with sudo; /sbin/launchd = research/sweet-init, /dev; fsck.hfsplus OK). QEMU `research/q0026-hfs`: `BSD root: md0` then data abort in MD5Init from hfs_getvoluuid (mount computes volume UUID).
  - 0027 (`14bf2b7`): 0020 stager also copies BearSSL hash/md5.c + codec/dec32le.c/enc32le.c; `corecrypto_md5.c` SWEET branch converts MD5_CTX <-> br_md5_context around br_md5_* calls; wrappers sweet_md5.c/sweet_dec32le.c/sweet_enc32le.c. Host test 40/40 match md5sum. CI **`38779441895`** running.
  - Local tooling: `tools/xnu-cc.py` has `XNU_CC_POST` (flags after logged ones). Sandbox `research/bt28/xnu` = 0025 CI tree + 0026/0027 edits; originals `research/pre0026`, `research/pre0027`. HFS local objects `research/hfs-objs`. Checker entries updated to bt28.
  - SHA-1 / SHA-384/512 still have no provider.
- **MILESTONE ON HARDWARE: USERSPACE PID 1 RUNS ON THE PHONE.** Boot 2026-10-15 17:16:00 UTC (`research/boot0025.log`: send OKAY0.410s, boot OKAY0.135s), image `shim/out/shim-boot-0025.img` SHA256 `9dbfa0b1...89db0`. Photo `IMG_20261015_191733.jpg`: `BSD root: md0` -> `load_init_program: attempting to load /sbin/launchd` -> `*** SWEET userspace: init running as PID 1 ***` -> repeated `SWEET init: still alive` (5 s heartbeat), no panic. Kernel 0025 + mockfs RAM disk + built-in no-entitlements AMFI. No flashing performed.
- **NEXT (toward real iOS userland):** real root filesystem with real binaries. Options: (a) build Apple OSS `hfs` (macOS 13.5 tag `hfs-627.100.6`) into SWEET like libpthread, then an HFS RAM disk image; (b) iOS 16 dyld + libSystem/dyld shared cache from the IPSW (needs APFS or repacking onto HFS). Expected hurdles: entitlements (sweet_amfi grants none), SHA-1/MD5/SHA-384/512 providers (BearSSL), missing kexts/daemons. Current init is a static test program, not launchd.
- **MILESTONE: USERSPACE RUNS (QEMU).** 0025 CI `38774788048` PASSED, `xnu/out-0025` SHA256 `5496069b...4877`. QEMU `research/q0025-rd` (150 s, no panic): `BSD root: md0` -> `load_init_program: attempting to load /sbin/launchd` -> `*** SWEET userspace: init running as PID 1 ***` -> `SWEET init: still alive` every 5 s. Exec, ad-hoc SHA-256 code signature, syscalls, devfs /dev/console, select timeouts all work. Phone image prepared: `shim/out/shim-boot-0025.img` 16,515,072 bytes SHA256 `9dbfa0b15140c0bd733a16c4f727f6a7df44a8741f98d8e266d5f2fa4f689db0` (payload-0025 = 0025 kernel + sweet-0021.adt + research/sweet-init + rd=md0; ramdisk byte-match check-0025). Waiting for user to put phone in FASTBOOT.
- **0024 CI `38773277811` PASSED**, `xnu/out-0024` SHA256 `a0ba964b...4348`. QEMU `research/q0024-rd` and **PHONE (boot 2026-10-15 17:05:55 UTC, `research/boot0024.log`, image `shim/out/shim-boot-0024.img` SHA256 `cf3dac86...6964`, 16,510,976 bytes, payload `shim/out/payload-0024.bin` = 0024 kernel + `shim/out/sweet-0021.adt` + RAM disk `research/sweet-init` + rd=md0; ramdisk byte-match `check-0024`)** agree: `Added memory device md0`, `BSD root: md0`, `load_init_program: attempting to load /sbin/launchd`, then data abort in accelerate_entitlement_queries (PC 0x...77d2458, FAR 0x1a0) = NULL AMFI interface. Photo `IMG_20261015_190715.jpg`. RAM disk root is physically verified.
- **0025 (`2518c79`)**: new `bsd/kern/sweet_amfi.c` registers a built-in AMFI interface at EARLY_BOOT/MIDDLE: no entitlements (adjustContextWithoutMonitor succeeds without creating a context, queries KERN_DENIED, copies NULL/KERN_NOT_FOUND, get_xml/transmuted false); WithMonitor KERN_NOT_SUPPORTED; OSEntitlements_query and query_context_to_object panic explicitly (CoreEntitlements closed; no kernel caller); TrustCache version 0 (0015 keys on trust_cache_rt==NULL, img4 absent -> still unavailable); CoreEntitlements table zero (PMAP_CS only). Compiles locally; checker updated (bt27 entries). CI **`38774788048`** running. Next artifacts `xnu/out-0025`, `research/bt29`, `research/run29.log`. Real iOS binaries will need real entitlements later (no OSS CoreEntitlements exists).
- **0021-0024 RAM-disk-root iteration (Claude), QEMU only so far, no new phone boot since 0020.** Each kernel tested with `tools/mkpayload.py KERNEL research/q0021.adt OUT --ramdisk research/sweet-init --cmdline "debug=0xc serial=3 cpus=1 keepsyms=1 -enable_kprintf_spam -noprogress rd=md0"` then `tools/qemu-sweet.py OUT DIR --secs 150 --kernel KERNEL --fail-on-panic` (PATH needs ~/swift/usr/bin for llvm-nm). Fresh ADTs: `research/q0021.adt` (QEMU), `shim/out/sweet-0021.adt` (phone).
  - 0021 CI `38769532000` PASSED, `xnu/out-0021` SHA256 `2b7500a1...962e`, `research/bt25`/`run25.log`. QEMU `research/q0021-rd`: md0 root, then assert `iomediaClass` in IOService::publishHiddenMedia.
  - 0022 (`20ece9c`, publishHiddenMedia without IOMedia class) CI `38770666158` PASSED, `xnu/out-0022` SHA256 `a4d0e787...30c5`, `research/bt26`/`run26.log`. QEMU `research/q0022-rd`: data abort in SHA256_Init (NULL g_crypto_funcs) from vm_kernel_addrhash_internal.
  - 0023 (`c8089d1`, libkern SHA256_Init/Update/Final use built-in ccsha256_ltc_di + ccdigest_init/update on SWEET; also serves code-signing SHA-256; SHA-1/MD5/SHA-384/512 still have NO provider - BearSSL from 0020 could supply them later) CI `38771876423` PASSED, `xnu/out-0023` SHA256 `d763fed7...1003`, `research/bt27`/`run27.log`. QEMU `research/q0023-rd`: **mockfs mounted md0, `load_init_program: attempting to load /sbin/launchd`**, then panic `mockfs_fsnode_vnode failed to create fictitious pages ... rvalue = 5` (mockfs.c:351).
  - 0024 (`3293c80`): mockfs used memdev mi_base (4K page number of a VIRTUAL kernel address for IOKit RAMDisk, truncated to 32 bits) << PAGE_SHIFT as a physical address. Now zero-copy pager mapping only when mi_phys (with 4K units); virtual md uses pagein/blockmap/strategy -> memdev bcopy. memdev's own mdPhys path assumes 4K ppnums (unsafe on 16K arm64), so do NOT switch the RAMDisk to physical. CI **`38773277811`** running. Next artifacts `xnu/out-0024`, `research/bt28`, `research/run28.log`.
  - Sandboxes: bt25/bt26/bt27 contain the next patch's edited files; pristine copies in `research/pre0022`..`pre0024`.
- **PATCH 0021 (Claude): RAM disk root via mockfs -> first userspace program.** Commits `9c37771` (initial; CI `38768500280` FAILED: mockfs_fsnode.c kfree_type(mockfs_fsnode_t) typed-alloc static assert; local xnu-cc stubs `__builtin_xnu_types_compatible` so it can't catch this) and `193772f` (fix), CI **`38769532000`** running: https://github.com/dipa-studio/ios-sweet/actions/runs/38769532000. Next artifacts: `xnu/out-0021`, `research/bt25`, `research/run25.log`.
  - Kernel: `config/MASTER.arm64.sweet` FILESYS_BASE += `mockfs` (XNU's built-in FS: root device is itself a Mach-O, served as /sbin/launchd, plus /dev for devfs). Upstream mockfs bit-rot fixed: kalloc_type/kfree_type used the POINTER typedef mockfs_fsnode_t (nodes were 8 bytes) -> `struct mockfs_fsnode`. `IOService::setRootMedia` asserted IOBlockStorageDriver class exists (IOStorageFamily absent): SWEET-only, a missing class means root=NULL (same as IOSetImageBoot); Apple path keeps assert. All 21 patches apply (`research/check-patch-order.py`); 5 TUs compile locally with -DMOCKFS (`research/mockfs-objs`), imports resolve vs 0020 kernel. Sandbox `research/bt24/xnu` now holds 0021 versions of those 3 files; pristine 0020 copies in `research/pre0021`.
  - Tools: `tools/mkpayload.py --ramdisk IMAGE` appends IMAGE as an extra payload segment right after the kernel, moves kernel_end past it (shim unchanged: ADT+boot_args follow it, image stays below topOfKernelData), and adds ADT `/chosen/memory-map` `RAMDisk`=<phys,size>. Boot with `rd=md0`. Without --ramdisk output is byte-identical to existing 0020 QEMU and phone payloads (verified). `tools/sweet-init.S` + `tools/mkinit.py`: PIC static init (open /dev/console, print PID, heartbeat every 5 s via select, never exits) wrapped into a static arm64 Mach-O (__PAGEZERO, __TEXT@0x100000000, LC_UNIXTHREAD, ad-hoc SHA-256 CodeDirectory v0x20400, 4K pages). Build: `~/swift/usr/bin/clang -target arm64-apple-ios16.0 -c tools/sweet-init.S -o X.o && tools/mkinit.py X.o research/sweet-init` (ld64.lld cannot link static iOS). Signature not verified by a real codesign; the kernel will tell.
  - QEMU with 0020 kernel + RAM disk (`research/q0020-rd.bin`, rd=md0, 150 s `research/q0020-rd150`): `Added memory device md0`, **`BSD root: md0, major 1, minor 0`** (plumbing works), then the setRootMedia assert (now fixed in 0021). NOTE: QEMU needs >60 s to reach IOFindBSDRoot (60 s run showed nothing after stf0; likely RTC/inittodr wait), so use --secs 150.
  - NEXT: download 0021, QEMU 150 s with ramdisk; expect mockfs mount then init exec -> `*** SWEET userspace: init running as PID 1 ***`. Then phone boot with same payload (phone ADT shim/out/sweet-0020.adt pattern + --ramdisk + rd=md0).
- **0020 PHONE RESULT (user transcription of screen, 2026-10-15): KERNEL INIT COMPLETE, WAITING FOR ROOT.** After Skywalk self-tests PASSED, kminit, ifnet_attach lo0/gif0/stf0, screen prints `BSD`, then `Waiting on <dict><key>IOProviderClass</key><string>IOMedia</string><key>Content</key><string>Apple_HFS</string></dict>` and `Failed to write boot-picker-bringup-reason to NVRAM.` No panic. This is IOFindBSDRoot waiting for a root device (none exists); NVRAM warning is expected (no NVRAM driver). QEMU `cpu_idle` snapshot is presumably the same wait (not GDB-confirmed; milestone GDB run was cancelled by user since phone answered it). Draft `research/check-milestones20.gdb` (hbreaks inittodr/vfs_mountroot/IOFindBSDRoot/bsd_utaskbootstrap) left uncommitted/ignored.
- **NEXT MILESTONE: root filesystem -> launchd.** Plan: (1) RAM disk: shim places an image in RAM, ADT /chosen/memory-map `RAMDisk` entry, boot-arg `rd=md0` (XNU md driver). (2) HFS is a separate kext on Apple; build Apple OSS `hfs` (tag paired with macOS 13.5 in distribution-macOS macos-135 release.json) into SWEET like libpthread 0019. APFS is closed. (3) Minimal HFS image with iOS 16 launchd (later: dyld/shared cache; AMFI/code-signing absent will be a later hurdle). User's end goal is full iOS GUI.
- **0020 (AES) VERIFIED + PHONE BOOTED (Claude took over after Codex usage limit).** Actions `38765422261` (`ab9e23f`) PASSED; kernel `xnu/out-0020/kernel.development.sweet` checksum OK; buildtree `research/bt24`, log `research/run24.log`. Actual-kernel AES checks PASS (`research/check-aes20.gdb` / `.log`, 12 extra CBC cases match OpenSSL). 45s QEMU `research/q0020`: no panic, zero unknown glyphs, past old TCP/AES panic -> Skywalk self-tests PASSED -> bsd_autoconf kminit -> ifnet_attach lo0/gif0/stf0; final snapshot PC in `cpu_idle` (idle or waiting; NOT yet diagnosed, could be root-device wait). Image `shim/out/shim-boot-0020.img` 16,461,824 bytes SHA256 `775200cb02d95fc750981516b79d91dcdc96184bbe67a38f9d57c59b4a391828`, ramdisk byte-matches `payload-0020.bin` (`check-0020`). **Phone temporarily booted 2026-10-15 16:10:00 UTC**: one FASTBOOT product sweet, send OKAY0.407s, boot OKAY0.134s, total0.549s, exit0 (`research/boot0020.log`). Awaiting user photo; do not reboot the phone before it. NEXT: read photo; diagnose what QEMU waits on after stf0 (GDB backtrace of threads / longer run). Codex's STOP request below is complete.
- User requests STOP after completing the current0020 AES iteration (Actions/QEMU/phone), then leave a precise committed handoff for another AI. User says FASTBOOT ready again after0019 photo. Do not start a new blocker fix after this iteration.
- Goal: iOS16-generation XNU on Redmi Note10Pro sweet/SM7150. Always commit, use gh/Actions for kernel builds, keep this handoff current. Temporary fastboot boot only; preserve Android/backups. No userland/root filesystem boot yet.
- **Patch0020 update:** initial `e71098d` / Actions `38765012466` superseded by scalar-only compile flags. Added -mgeneral-regs-only to all six provider/BearSSL TUs and corecrypto_aes.c; object disassembly now confirms no SIMD. Updated implementation `ab9e23f`, Actions `38765422261` queued/running: https://github.com/dipa-studio/ios-sweet/actions/runs/38765422261. Do not launch another run. portable BearSSL AES CBC and legacy one-block ECB wired directly into SWEET corecrypto_aes.c. Genuine bitslice implementation, no CPU AES/SIMD requirement, heap or fake global crypto table. Source fetched by `0020-stage-bearssl.sh` from official BearSSL git at immutable `7bea48e5e850ab4cafbe68d3765cdaba13a86d6f`; MIT license retained, downloaded source stays out of git. Kernel limits include adapter only. All128/192/256-bit keys, CBC encrypt/decrypt, copied contexts, in-place/out-of-place; zero block count and size overflow handled, invalid keys clear context. Seven TUs compile to arm64 objects (`research/aes-objs`), imports resolve, all20 patches apply and sources match (`research/patch0020-check.log`). Sandbox `research/bt23/xnu`, originals `research/pre0020`. NEXT: Actions then actual-kernel NIST/random CBC/ECB checks and >=45s QEMU before another phone boot. Next artifacts out-0020 / bt24 / run24.log. 0020 updated CI pending. Local sources/checks match the scalar-only patch.
- **Latest built kernel0019**, implementation `256d3f0`, patches0001-0019. Actions `38763072907` PASSED (4m5s): https://github.com/dipa-studio/ios-sweet/actions/runs/38763072907. Kernel `xnu/out-0019/kernel.development.sweet`, SHA256 `a27df7568f03fb541cf0e8024c0a594fa178a85054fcf9eba29158cbd4c5ecc0`; checksum verified. Log/source `research/run23.log` / `research/bt23` (no nested .git). Seven pthread source/build/header files and staged adaptations byte-match local compile inputs.
- **0019 hardware photo received** `IMG_20261015_175306.jpg`: pthread registration visible, passes mbinit and DLIL checksum/scheduling, same AES fault as QEMU: PC`0xfffffe00079174e0` (`aes_encrypt_key128`), LR`0xfffffe000767c3a4` (`tcp_init`), FAR0x78, x8=0. Disassembly proves NULL g_crypto_funcs->ccaes_cbc_encrypt. Photo processed; no more0019 observation pending. General crypto table remains absent, other hash/mode operations may still fault after0020. DO NOT bypass TCP or install fake crypto. XNU already contains SHA256/HMAC implementations; AES source there is a dispatch wrapper. Full future provider interface libkern/libkern/crypto/register_crypto.h. Apple/corecrypto default README describes evaluation-only licensing, so no external corecrypto was fetched or staged; BearSSL selected for this portable AES integration.
- **0019 pthread FIXED in QEMU and observed beyond its init on phone**: 45s QEMU `research/q0019`, zero unknown glyphs, then AES panic. Actual-kernel API checks PASS `research/check-pthread19.gdb` / `.log`, guest `research/q0019-api`: function/callback table identity, actual provider pthread_init returns, locks/global hash/threadcall/typed zones initialized, thread_selfid via syscall shim + buffer bounds, process hash init/delete via shims restores NULL. Monitor quit prints expected remote-disconnect after PASS. All fixture guests stopped.
- **0019 provider**: genuine Apple libpthread-514.100.2 commit `a6c70ca0e544347a0377babf748f831577ec24f9`, exact paired release with xnu8796.141.3 in distribution-macOS/macos-135/release.json (`research/macos-135-release.json`). 0019 shell stage runs before patches (workflow copies *.sh); three SWEET wrapper TUs use kext BSD header view, vm_fault_external, renamed provider-side pthread_kern/current_uthread; register real function table at EARLY_BOOT SECOND, real pthread_init later. Stager applies bounded address casts, zero user addresses, proper panic format. SWEET opaque ksyn storage enlarged48->56 for trailing kwe_uth, checked with provider static assertion. Local pre-CI TargetConditionals fixture was syntax-only; artifact bt23 carries actual SDK header and CI is authoritative.
- **Phone0019 temporarily booted** 2026-10-15 15:51:36 UTC: exactly one FASTBOOT/product sweet verified; send OKAY0.406s, boot OKAY0.134s, total0.546s, exit0 (`research/boot0019.log`). Image `shim/out/shim-boot-0019.img`, 16,457,728 bytes, SHA256 `19429a57e486b856880df9e27327ed488e0139345311fdb0350974e72103a9a1`. Phone ADT/payload `shim/out/sweet-0019.adt` / `payload-0019.bin` timer19, unpacked ramdisk byte-match (`check-0019`). EntryPA0xb146b488, kernelendPA0xb2000000, boot_argsPA0xb2004000/top0xb2008000. Last user FASTBOOT+USB reply preceded this boot; do not assume phone is still in FASTBOOT.
- **CPU0018 physically verified** by `IMG_20261015_173951 (2).jpg`: boot CPU0 registered, real SGI1 verified, initialization complete -> BSD/MAC/mbinit -> old pthread-table panic. SweetCPU uses legacy IOCPU, ml_processor_register/processor_start/initCPU, real SGI1 clears SIGPdisabled before max CPUs completion; no forced flags/skipped waits. CPU APIs and two-CPU rejection passed (`research/check-cpu18.gdb`, `q0018-api`, `q0018-smp`). Single core; SMP/suspend unsupported. CURRENT SWEET has NO USE_APPLEARMSMP.
- QEMU next run: generate fresh `tools/mkadt.py research/q0020.adt --qemu` (timer27), mkpayload with `debug=0xc serial=3 cpus=1 keepsyms=1 -enable_kprintf_spam -noprogress`, then `tools/qemu-sweet.py PAYLOAD OUT --secs 45 --kernel KERNEL --fail-on-panic`. 12s can miss later panics because IORTC waits30s. Runner snapshot only: panic exit2, blank/incomplete exit3; absence of panic does not mean complete boot. Qualcomm XPU/ABL/panel and phone SMC PSCI require hardware checks.
- Local checker `tools/xnu-cc.py research/run23.log research/bt23 FILTER --per-file`, XNU_CC_OBJDIR for objects. For new BearSSL TUs add XNU_CC_EXTRA with -I bt23/xnu/libkern/crypto/sweet_bearssl/{inc,src}. Patch checker `research/check-patch-order.py` uses temporary upstream index; source fixtures/artifacts ignored under research. GDB mask registers to unsigned64, use function-entry manual-call return traps, discard manipulated guests. No QEMU guest intentionally left running.

## Session log and earlier handoffs (superseded by the active summary above)

### Prior 0019 transition notes (superseded)

- Goal: iOS 16 generation XNU on sweet. Always commit completed work, use gh/Actions for kernel builds, keep this handoff current. Temporary fastboot boot only; preserve Android/backups.
- **0019 build PASSED** Actions `38763072907` (4m5s), implementation `256d3f0`. Kernel `xnu/out-0019/kernel.development.sweet`, SHA256 `a27df7568f03fb541cf0e8024c0a594fa178a85054fcf9eba29158cbd4c5ecc0`; checksum verified. Log/source `research/run23.log` / `research/bt23`; all seven patched files and staged provider adaptations match local compile inputs. Prefer bt23 as the next baseline.
- **0019 pthread FIXED in QEMU**: 45s run `research/q0019` registers provider, passes mbinit, DLIL SUM16 checks and DLIL thread scheduling. Actual-kernel GDB checks `research/check-pthread19.gdb` / `.log` PASS: function/callback table identity, real _pthread_init returns, locks/global hash/cleanup threadcall/typed zones non-NULL, thread_selfid via actual syscall shim with output bounds, process hash init/delete through actual shims restores NULL. Guest stopped after tests; no fixture left running. GDB monitor quit prints expected remote disconnect after PASS.
- **Current next blocker:** QEMU0019 panic data abort FAR0x78 at `aes_encrypt_key128` PC`0xfffffe00079174e0`, called by `tcp_init` LR`0xfffffe000767c3a4`. Disassembly confirms `g_crypto_funcs == NULL`, loading ccaes_cbc_encrypt at+0x78. General crypto registration is still absent; DO NOT bypass TCP or supply fake crypto. Next integrate a genuine compatible crypto implementation/provider (AES first needed here, other digest/mode APIs also used). XNU contains SHA256/HMAC but no AES implementation; its corecrypto_aes.c is a dispatch wrapper. Full crypto table is in libkern/libkern/crypto/register_crypto.h.
- **0019 phone image prepared and verified**, user reports FASTBOOT+USB again; exactly one device/product sweet verified. `shim/out/shim-boot-0019.img`, 16,457,728 bytes, SHA256 `19429a57e486b856880df9e27327ed488e0139345311fdb0350974e72103a9a1`; unpacked ramdisk matches phone payload (`shim/out/check-0019`, `payload-0019.bin`, `sweet-0019.adt`, timer19). EntryPA0xb146b488; kernelendPA0xb2000000; boot_argsPA0xb2004000/top0xb2008000. Usual debug cmdline cpus=1/-noprogress. **Temporarily booted 2026-10-15 15:51:36 UTC**: send OKAY0.406s, boot OKAY0.134s, total0.546s, exit0 (`research/boot0019.log`). User asked for photo after45s. Await the photo; DO NOT reboot again before observation. Bootloader acceptance only; no0019 physical progress observed yet.
- **Hardware photo confirms 0018 progress** (`IMG_20261015_173951 (2).jpg`): real phone prints `SWEET CPU: boot CPU 0 registered, SGI1 verified, initialization complete`, enters BSD/MAC, reaches `mbinit: done`, then the same missing-pthread-function-table panic as QEMU at pthread_shims.c:318. CPU completion/interrupt delivery is now physically observed. The photo was received; no further phone boot performed yet.
- **Patch0019 committed/pushed `256d3f0`; Actions `38763072907` queued/running:** https://github.com/dipa-studio/ios-sweet/actions/runs/38763072907. Do not launch a duplicate. genuine Apple OSS libpthread-514.100.2 provider (immutable commit `a6c70ca0e544347a0377babf748f831577ec24f9`), paired with xnu-8796.141.3 by Apple's `distribution-macOS/macos-135/release.json` (`research/macos-135-release.json`). `0019-stage-libpthread.sh` fetches/stages it before patches; workflow now copies shell scripts too. SWEET-only wrappers compile all three real kernel sources, rename provider-side symbols, use kext header view and vm_fault_external, register the real function table at EARLY_BOOT SECOND. Existing pthread_init then runs the actual provider initialization. No pthread wait/syscall is bypassed. Source staging includes bounded explicit address casts/zero user addresses and panic-format fixes. SWEET kernel opaque ksyn storage enlarged from48 to56 bytes to contain this provider's trailing kwe_uth, with a provider size assertion. Local compile of three provider TUs plus pthread_shims/kern_fork passed; imports resolve and provider exports do not collide with existing kernel symbols. All19 patches apply and changed sources match (`research/patch0019-check.log`). Source sandbox `research/bt22/xnu`, originals `research/pre0019`, objects `research/pthread-objs`. Local TargetConditionals fixture only has target macros for syntax; CI stages the real macOS SDK header and is authoritative. Next Actions artifacts: out-0019 / bt23 / run23.log; run QEMU >=45 seconds. 0019 CI is pending; no 0019 QEMU run yet.
- **Latest kernel implementation `e7d9550`, patches0001-0018; CI `38760004398` PASSED (3m56s)**: https://github.com/dipa-studio/ios-sweet/actions/runs/38760004398. No build is pending. Kernel `xnu/out-0018/kernel.development.sweet`, SHA256 `b3c8d59acc88f93a2c836eb2527a05ed4fbaac7c580a2ea8c3b795137f4aadf1`; checksum verified. Source/log `research/bt22` / `research/run22.log` (baseline for patch0019; no nested .git). New driver/config sources match CI exactly.
- **CPU wait FIXED in QEMU**: SweetCPU uses legacy IOCPU, validates single boot CPU, ml_processor_register -> processor_start -> initCPU real SGI1 -> scheduler/IOKit completion -> ml_set_max_cpus. It does NOT force a flag or skip a wait. CPU APIs passed: Running CPU0, processor_array[0] association, SGI signalling enabled, name, unsupported secondary-start error (`research/check-cpu18.gdb` / `.log`, `research/q0018-api`). Single-core only; SMP and suspend unsupported. Two-CPU topology fails explicitly (`research/q0018-smp`).
- **Next blocker reproduced in 45s QEMU** (`research/q0018-long`, zero unknown glyphs): BSD initialization reaches MAC framework, network mcache and `mbinit: done`, then **`pthread kernel extension not loaded (function table is NULL). @pthread_shims.c:318`**. Do not bypass pthread_init: find/integrate the matching open-source libpthread kernel implementation and register its real function table. A 12s run `research/q0018` looked panic-free before the 30s IORTC wait elapsed; use >=45s or GDB checkpoints for the next iteration. No userland/root filesystem boot yet.
- **Phone 0018 TEMPORARILY BOOTED** 2026-10-15 **15:31:15 UTC**: exactly one FASTBOOT device verified product sweet; send OKAY0.400s, boot OKAY0.134s, total0.539s, exit0. Local log `research/boot0018.log`. This confirms bootloader acceptance only. User was asked for a photo; await it, DO NOT reboot the phone again before their observation. No flashing performed.
- Current hardware image `shim/out/shim-boot-0018.img`, **16,437,248 bytes**, SHA256 **`b7a23595d143a76c72c9fe2cfcc5d77a8f16987b5af1a2703bbffdfa6922908c`**. Phone ADT/payload `shim/out/sweet-0018.adt` / `shim/out/payload-0018.bin` (timer19), unpacked ramdisk exactly matches payload (`shim/out/check-0018`). EntryPA0xb146b488; kernelendPA0xb1ffc000; boot_argsPA0xb2000000/top0xb2004000. Command line `debug=0xc serial=3 cpus=1 keepsyms=1 -enable_kprintf_spam -noprogress`.
- QEMU payload/ADT `research/q0018.bin` / `research/q0018.adt` (timer27). Run `python3 tools/qemu-sweet.py research/q0018.bin research/NEW-OUT --secs 45 --kernel xnu/out-0018/kernel.development.sweet --fail-on-panic`; fresh ADT seed for a new payload. Output fb.png/fb.txt/regs.txt/qemu.log/result.json. Visible panic exit2; blank/incomplete decode exit3; no_panic_observed is snapshot-only, not successful boot. -noprogress prevents the graphical indicator corrupting console text. Qualcomm XPU/bootloader/panel and SMC PSCI still need physical validation.
- Patches0014-0017 fixed PRNG registration/direct SHA256, explicit unavailable trust-cache service with rejected loads/no matches, built-in SweetPlatformExpert, and timer PPI from ADT (phone19/default19, QEMU27). All their checks/artifacts are preserved in the history below. CURRENT SWEET has NO USE_APPLEARMSMP; do not assume gCPUIC/gAIC/gPMGR AppleARMSMP globals exist.
- Local single-file checker: tools/xnu-cc.py research/run22.log research/bt22 FILTER --per-file, output via XNU_CC_OBJDIR. Patch checker `research/check-patch-order.py` applies all18 via temporary index, matches sandbox sources. Sandbox for0018 `research/bt21/xnu`, originals `research/pre0018`, objects `research/cpu-objs`. First compiler issues were missing machine/atomic.h and nonexistent getNameSymbol; fixed and both TUs compiled successfully before CI. Fixtures/artifacts under research are local-only/ignored.
- GDB: mask int(register)&((1<<64)-1) for unsigned kernel pointers; use function-entry manual-call return traps, discard manipulated guests. No QEMU fixture is intentionally left running.

### Earlier active handoff snapshot (superseded)


- **0018 milestone:** Actions `38760004398` PASSED (3m56s), checksums passed, new CPU/build files byte-match CI tree. Kernel `xnu/out-0018/kernel.development.sweet`, SHA256 `b3c8d59acc88f93a2c836eb2527a05ed4fbaac7c580a2ea8c3b795137f4aadf1`; log/tree `research/run22.log` / `research/bt22`. QEMU `research/q0018` 12s: boot CPU registered, SGI1 verified, CPU initialization complete, **BSD initialization entered** (copyright, MAC framework, buffer headers), no panic/zero unknown glyphs. Direct CPU API checks PASS (`research/check-cpu18.gdb`, `.log`, `research/q0018-api`): CPU0 Running, processor matches processor_array[0], real SGI enabled, CPU name correct, secondary-start returns KERN_NOT_SUPPORTED. Two-CPU ADT correctly panics before registration (`research/q0018-smp`). Longer 45s run `research/q0018-long` still running; next BSD wait/fault not yet identified.
- **Prepared 0018 phone image:** `shim/out/shim-boot-0018.img`, 16,437,248 bytes, SHA256 `b7a23595d143a76c72c9fe2cfcc5d77a8f16987b5af1a2703bbffdfa6922908c`. Phone ADT/payload `shim/out/sweet-0018.adt` / `shim/out/payload-0018.bin`, usual debug args with cpus=1 and -noprogress. Unpacked ramdisk byte-compared (`shim/out/check-0018`). Entry PA remains 0xb146b488; kernel end PA 0xb1ffc000, boot_args 0xb2000000/top0xb2004000. User reports FASTBOOT+USB ready; read-only check found exactly one product sweet. NEXT: temporary fastboot boot of this verified image, record send/boot results, then await hardware photo without rebooting again.
- Patch 0018 committed/pushed **`e7d9550`**; Actions **`38760004398`** queued/running: https://github.com/dipa-studio/ios-sweet/actions/runs/38760004398. Do not launch a duplicate run.
- Active continuation: patch **0018** implemented in `iokit/Kernel/arm/SweetCPU.cpp` + arm64 source list + exact qcom,kryo470 personality. Keeps legacy IOCPU, accepts ONLY the single boot CPU, fills ml_processor_info from parsed topology with CPU object as cpu_id, calls ml_processor_register and processor_start. initCPU sends SGI1 via ICC_SGI1R_EL1 and waits (1-second deadline) for real cpu_signal_handler to clear SIGPdisabled. Only after successful startup calls ml_cpu_init_completed/cpusRunning and publishes completion/max CPUs. Secondary startup/suspend are explicitly unsupported. Local C++ compile passed for both TUs (`research/cpu-objs`), all imports resolve, object contains dsb ishst / ICC_SGI1R / isb; all18 patches apply in order and match sources. Sandbox `research/bt21/xnu`, originals `research/pre0018`; next CI artifacts should use `xnu/out-0018`, `research/bt22`, `research/run22.log`. User has the phone available; first run QEMU, then prepare/temporarily boot useful hardware progress.
- Goal: iOS 16 generation XNU on Redmi Note 10 Pro / sweet. User wants persistent progress, commits, kernel builds via `gh` Actions, and this handoff kept current across agent switches. Temporary `fastboot boot` only; preserve Android and backups.
- Latest kernel implementation: **`aa3f991`**, patches **0001-0017**. All four new Actions builds PASSED: 0014 `38748543058` (4m0s), 0015 `38749549779` (4m3s), 0016 `38750733996` (4m3s), 0017 **`38751507437` (4m7s)**. Latest: https://github.com/dipa-studio/ios-sweet/actions/runs/38751507437. No build is pending.
- **Current blocker: CPU initialization has no SWEET CPU driver.** QEMU registers SweetPlatformExpert, then kernel_bootstrap_thread waits in **kperf_init_early -> ml_wait_max_cpus**. Confirmed via actual-kernel GDB call stack (`research/locate-cpu-wait2.log` / `.symbols`) and normal-run `max_cpus_initialized == 2` (MAX_CPUS_WAIT). Do not force the flag or remove the wait. Next implement real CPU registration and completion using XNU's CPU/processor interfaces. CURRENT SWEET uses legacy IOCPU (`USE_APPLEARMSMP` is absent); enabling AppleARMSMP is a separate architectural change requiring GIC/PMGR services. No userland/root filesystem boot yet.
- Fixed this session: PC=0 unregistered PRNG callback (0014, built-in HMAC-SHA256 provider + direct entropy/write_random hashing); absent Image4/AMFI trust-cache service (0015, unavailable runtime, loads rejected and queries no-match); missing platform driver (0016, SweetPlatformExpert exact personality); incorrect QEMU timer IRQ (0017, validated ADT PPI property, phone default19/QEMU27).
- **Latest kernel** `xnu/out-0017/kernel.development.sweet`, SHA256 `055a80190ab998b4df9203f1102072dcc78faad1779a537a514e522b682b582f`. Buildtree/log **`research/bt21` / `research/run21.log`**; all nine changed C/C++/header/config files byte-match local checked sources. Checksums passed. Entry PA `0xb146b488`, kernel end PA `0xb1ff4000`. Preferred baseline for patch 0018: `research/bt21/xnu` (no nested .git).
- **QEMU verified**: `research/q0017-noprogress` ran **30 seconds**, no visible panic, **zero unknown glyphs**, IRQ exceptions returned normally (4 IRQs, tickless idle). It still waits for CPU completion, so this is NOT a completed boot. Earlier 15s run `research/q0017` captured 122 IRQs, timer value27, GICR_ISENABLER0 `0x08000002`, and CPU WAIT; graphical progress overlay corrupted 13 glyphs. Add **`-noprogress`** to keep the console readable. New runner classifies incomplete/blank decoding explicitly (exit3 with --fail-on-panic), visible panic exits2. Snapshot-only; use regs/GDB to diagnose stalls.
- Current QEMU payload/ADT: **`research/q0017-noprogress.bin` / `research/q0017.adt`**. Run: `python3 tools/qemu-sweet.py research/q0017-noprogress.bin research/NEW-OUT --secs 30 --kernel xnu/out-0017/kernel.development.sweet --fail-on-panic`. Generate fresh seed with mkadt for a new payload. QEMU virt models generic ARM execution, not Qualcomm XPU/bootloader/panel or the phone's SMC PSCI conduit.
- **Prepared phone image**: **`shim/out/shim-boot-0017.img`**, 16,416,768 bytes, SHA256 `51ff7fe30b4a6668c3452ffe1da922c5ac30cb8de60625c2a652587ecbd0ec92`. Phone ADT/payload `shim/out/sweet-0017.adt` / `shim/out/payload-0017.bin` (timer19). Unpacked ramdisk exactly matches payload (`shim/out/check-0017`). Command line **`debug=0xc serial=3 cpus=1 keepsyms=1 -enable_kprintf_spam -noprogress`**. NOT sent to phone this session: known CPU-driver wait should be addressed in QEMU first. Last actual phone boot remains 0013; user's latest photo `IMG_20261015_160033.jpg` confirmed the old PRNG PC=0 panic.
- Direct QEMU/GDB API checks: PRNG 600-byte chunking, buffer bounds, changing output, zero-length reads/writes, user reseed, contended refresh, generator1 init/output PASS again on latest0017 (`research/check-prng17.gdb` / `.log`, guest `research/q0017-api`). Trust-cache unavailable-service/argument/output cases PASS on0015 (`research/check-trustcache.gdb` / `.log`). Platform registration + target/product normal/truncated/zero/null/bounds PASS on0016 (`research/check-platform.gdb`, `research/check-platform3.log`). Different platform ID correctly retains IOPanicPlatform fallback (`research/q0016-negative`). Timer PPI32 and size2 correctly panic (`research/q0017-badppi`, `research/q0017-badsize`); omitted property selects19 (`research/q0017-default`). These are API/bring-up checks, not crypto certification or SMP scheduling validation.
- Local checker **`research/check-patch-order.py`** verifies all17 patches and changed source equality using a temporary upstream git index. Fixtures/logs/artifacts under research are local-only and ignored. For GDB unsigned kernel pointers, mask `int(register_value) & ((1<<64)-1)`; x30/x29 may be rendered signed. Stop at a function entry for manual-call return traps, and discard each manipulated guest after API tests. All fixture QEMU guests have been stopped.


- User wants persistent progress toward iOS 16, commits for completed changes, builds through `gh` / GitHub Actions.
- Keep this file current at every milestone so another agent can resume immediately, including when usage limits interrupt a session.
- Patch 0017 committed/pushed `aa3f991`, Actions `38751507437` running: https://github.com/dipa-studio/ios-sweet/actions/runs/38751507437. Next artifacts: xnu/out-0017, research/bt21, research/run21.log. Do not duplicate.
- Patch 0016 kernel downloaded/checksum verified: SHA256 `d06336c54baa06e0df6561a8bd7df98a9b9f7502c9381c62d1a44c045cd1ce46`, `xnu/out-0016/kernel.development.sweet`; buildtree/log `research/bt20` / `research/run20.log`. QEMU `research/q0016` (10s) prints platform expert registered, zero unknown glyphs, no panic observed BUT stalls (timer mapping still wrong until 0017). Direct actual-kernel GDB tests passed for registered instance and target/product names, including maxLength=1/0 and NULL, sentinels intact (`research/check-platform.gdb`, `research/check-platform3.log`, `research/q0016-api3`). First two fixture attempts used premature/wrong return breakpoints; discarded, corrected fixture uses start-return observation then a function-entry return trap. No phone boot yet.
- Patch 0016 CI `38750733996` PASSED (4m3s); artifacts not yet downloaded/booted. Patch 0017 prepared to fix QEMU timer fidelity BEFORE interpreting future no-panic/stall runs: actual `qemu-system-aarch64 -M virt,gic-version=3,dumpdtb=research/qemu-virt.dtb ...` timer property has virtual PPI 11 => INTID 27, while phone uses INTID 19. Kernel formerly hardcoded 19. New optional /arm-io/gic virtual-timer-intid property selects the PPI (validate exact u32 and 16..31); missing property retains phone default 19. One RO-late global drives GIC enable and sleh_irq dispatch. tools/mkadt.py emits phone19/QEMU27. Both C TUs compile (`research/timer-objs`), ADT serialize/parse checks confirm values/addresses, all 17 patches apply and match. Sandbox `research/bt19/xnu`, originals `research/pre0017`; initial local sleh compile failed due read-only exported header not updated, fixed export and BOTH recompiled successfully. CI exports normally.
- Architecture correction for next agent: CURRENT SWEET board_config does NOT define USE_APPLEARMSMP; it compiles the legacy IOCPU path, not cpu_boot_thread/IOPMGR AppleARMSMP. Existing roadmap mentions AppleARMSMP as a future approach. Do not look for gCPUIC/gAIC/gPMGR globals in the current kernel: they are absent. Determine the actual CPU-init wait after platform registration before choosing the next driver architecture.
- Patch 0016 committed/pushed as `0dcdf5c`; Actions `38750733996` running: https://github.com/dipa-studio/ios-sweet/actions/runs/38750733996. Next artifacts: `xnu/out-0016`, `research/bt20`, `research/run20.log`.
- Patch 0016 implemented: new `iokit/Kernel/arm/SweetPlatformExpert.cpp`, arm64 source list, built-in personality in KernelConfigTables.cpp guarded by ARM64_BOARD_CONFIG_SWEET. Matches only xiaomi,sweet at score 10000, keeps IOPanicPlatform fallback for other hardware. Uses IODTPlatformExpert base initialization/power domain and createNubs CPU logical-ID annotation; overrides top-level publishing because base requires nonexistent Apple NVRAM /options. Publishes real CPU/top-level nodes, provides bounded target/product names, and registers the platform service. GIC/PMGR and arm-io child-bus drivers remain separate work. Both C++ TUs compile (`research/platform-objs`), all imports resolve against 0015/own objects, all 16 patches apply and sources match. Sandbox `research/bt19/xnu`; originals `research/pre0016`. NEXT: full Actions/QEMU; inspect CPU boot waits after the platform registers, do not equate absence of panic with successful boot.
- Patch 0015 CI `38749549779` PASSED (4m3s), checksum verified. Kernel `xnu/out-0015/kernel.development.sweet`, SHA256 `ca1b424a596c7058550ad1659080a333e7643270f019656401d80bf2b876645f`; buildtree/log `research/bt19` / `research/run19.log`. QEMU `research/q0015` (10s, zero unknown glyphs) passes trust-cache handling and machine lockdown, then panics `Unable to find driver for this platform: "xiaomi,sweet" @IOPlatformExpert.cpp:2319` (IOPanicPlatform fallback). Next concrete work: add a built-in SWEET IODTPlatformExpert personality/class; keep the fallback for mismatched platforms. No phone boot yet.
- Direct trust-cache API checks PASSED in the actual 0015 kernel under QEMU/GDB (`research/check-trustcache.gdb`, `research/check-trustcache.log`, `research/q0015-api`): runtime pointers NULL, hash/UUID queries return NOT_FOUND, typed/untyped/legacy loads return NOT_SUPPORTED, capabilities outputs zero and bounds preserved, invalid-argument cases still reject. Second PRNG check also verifies contended refresh returns immediately (`research/check-prng2.log`, `research/q0014-api2`).
- Patch 0015 committed/pushed `8f851d4`, Actions run `38749549779` running: https://github.com/dipa-studio/ios-sweet/actions/runs/38749549779. Do not duplicate.
- Direct PRNG API checks passed in the REAL 0014 kernel under QEMU/GDB, stopped before trust-cache init (`research/check-prng.gdb`, log `research/check-prng.log`, guest `research/q0014-api`). Invoked read_random for 600 bytes (chunking and buffer sentinel intact), repeated output differed, zero-length read/write succeeded, write_random(64-byte input) succeeded, secondary generator 1 initialized and generated distinct output. QEMU log has no exceptions during these checks; guest was discarded after the tests. This tests API behavior, not a cryptographic certification or SMP scheduling.
- Patch 0015 implemented in `bsd/kern/kern_trustcache.c`: SWEET with missing Image4/AMFI marks both runtime pointers NULL and logs service unavailability. Existing static loader handles NULL. Public load APIs return KERN_NOT_SUPPORTED; hash/UUID queries return KERN_NOT_FOUND; capabilities outputs are zero with KERN_NOT_SUPPORTED. Invalid-input checks remain, and Apple paths/available-provider initialization retain existing behavior. No trust is granted. Local arm64 compile passed (`research/trustcache-objs`), all 15 patches apply and sources match. Sandbox `research/bt18/xnu`, baseline `research/pre0015`. Next: Actions/QEMU and direct unavailable-service API checks using GDB.
- Patch 0014 CI `38748543058` PASSED (4m0s), artifact checksum passed. Kernel `xnu/out-0014/kernel.development.sweet`, SHA256 `741de20c851755d333759d7e668346f3edb4f325efac4cc7c142d80d1f5ff75c`; buildtree/log `research/bt18` / `research/run18.log`. QEMU run `research/q0014` (10s, zero unknown glyphs) prints `SWEET PRNG: HMAC-SHA256 registered`, passes commpage initialization, loads vnguard policy, THEN panics `image4 interface not available @kern_trustcache.c:253`. PC=0 fault FIXED IN QEMU. No new phone boot performed.
- Next work: SWEET currently has neither AppleImage4 nor AMFI. `trust_cache_runtime_init` unconditionally requires both; unlike BCM2837, SWEET enters this startup path. Investigate an explicitly unavailable trust-cache runtime with rejected loads/no query matches while providers are absent; preserve all Apple-platform checks. Merely skipping the startup call would leave later AMFI/IMG4 dereferences unsafe. Existing load_static_trust_cache already handles trust_cache_rt == NULL.
- QEMU runner now supports `--kernel MATCHING_KERNEL --fail-on-panic`: runtime font extraction from the payload produces exact `fb.txt`, plus `result.json`; a visible panic returns 2. Baseline 0013 re-run `research/q0013-text` detects the same NULL callback panic with zero unknown glyphs. Synthetic glyph roundtrip (including literal `?`) and invalid-VA rejection passed. Screen rows remain circular, not a full log; `no_panic_observed` does not prove successful boot. README has the invocation.
- Patch 0014 committed/pushed as `be61f99`; Actions run `38748543058` is running: https://github.com/dipa-studio/ios-sweet/actions/runs/38748543058. Do not start a duplicate build.
- 2026-10-15 active: hardware photo `IMG_20261015_160033.jpg` confirms the same PC=0 instruction-fetch abort as QEMU (LR `0xfffffe0007443fe4` = read_random). Independently reproduced with kernel 0013 in `research/q0013` (8-second run); prior allocator fix works. Latest tooling commit reviewed: `8d66d2d`.
- Patch 0014 implemented: registers a built-in HMAC-SHA256 DRBG provider at EARLY_BOOT/FIRST, before commpage creation. A shared mutex serializes output/reseed across CPUs (correctness first; no per-CPU scaling yet), initgen validates CPU identities, refresh uses try-lock and the existing entropy filter/health tests. SWEET entropy accumulation and write_random now use the built-in SHA256 directly; no incomplete g_crypto_funcs table is registered. The existing bootloader-seed requirement remains enforced.
- Local validation: both PRNG translation units compile to arm64 objects in `research/prng-objs`; no SHA256 wrapper imports remain. All 14 patches apply in CI order and resulting PRNG sources match local inputs. Sandbox `research/bt17/xnu`, originals `research/pre0014`, checker `research/check-patch-order.py`. NEXT: Actions kernel build, download to `xnu/out-0014`, run the QEMU payload before requesting another phone boot. Baseline QEMU ADT/payload are `research/q0013.adt` / `research/q0013.bin`.
- 2026-10-15 08:15 QEMU EMULATION WORKS (`tools/qemu-sweet.py`, see "QEMU emulation" below). Patch 0013 VERIFIED in QEMU: boot passes kmem_crypto_init and ulock_initialize. NEXT BLOCKER (reproduced in QEMU, expected on hardware too): `pmap_create_commpages -> random() -> RandomULong -> read_random -> prng_funcs.refresh == NULL` (instruction fetch abort at pc 0, lr read_random+0x34). Nobody calls `register_and_init_prng` (closed corecrypto kext does it on Apple). Fix = patch 0014: SWEET-registered cckprng_funcs provider (osfmk/prng/prng_random.c); note random_cpu_init also panics while !prng_ready. The 07:26 hardware boot of 0013 will most likely show this same panic.
- Previous hardware boot: patch 0013 (`a3a46e2`) CI `38686345689` PASSED (3m44s), image `shim/out/shim-boot-0013.img` was temporarily booted on 2026-10-15 at 05:26 UTC: send OKAY (0.407s), boot OKAY (0.134s), total 0.546s. Superseded by the hardware/QEMU PC=0 observation and patch 0014 work above.
- Latest kernel implementation commit: `8f851d4`. Latest successful kernel CI: `38749549779` (patch 0015), https://github.com/dipa-studio/ios-sweet/actions/runs/38749549779.
- CURRENT image: `shim/out/shim-boot-0013.img`, 16,412,672 bytes, SHA256 `110d1c46aee4b60253db24b6535e9781c4cf0fd25ca2a70e9016cf81378cea25`. Kernel `xnu/out-0013/kernel.development.sweet`, SHA256 `f0b1d375995316c550ce7014ff234d8271e9b9ac2857795ceff41b76ba2cd740`, plain arm64. CI log confirms 0013 applied; checksums passed. Entry PA `0xb146b488`, kernel end PA `0xb1ff4000`.
- Current log/buildtree: `research/run17.log`, `research/bt17` (extracted, no nested .git; preferred baseline for patch 0014). Payload/ADT: `shim/out/payload-0013.bin`, `shim/out/sweet-0013.adt` (includes /defaults). Unpacked ramdisk byte-compared with payload in `shim/out/check-0013`.
- Patch-0012 original image: `shim/out/shim-boot-0012.img`, 16,412,672 bytes, SHA256 `cf4b8ec4a65a51888d71c17d09cd0831d6b761b90e2531fdb8e575c32f4fd24a`. Kernel `xnu/out-0012/kernel.development.sweet`, SHA256 `69b78f49f6459cc63a0af44e7cf73c1779ef72130ef72b12ae86c88183ffc742`; checksums passed and sweet_early_relocate symbol present. Entry PA remains `0xb146b488`, kernel end PA `0xb1ff4000`.
- Patch-0012 log/tree: `research/run16.log`, `research/bt16` (extracted, no nested .git; preferred baseline for next patch). CI log confirms 0012 applied. Payload `shim/out/payload-0012.bin`, ADT `shim/out/sweet-0012.adt`; packed ramdisk byte-compared with payload in `shim/out/check-0012`.
- Active payload command line: `debug=0xc serial=3 cpus=1 keepsyms=1 -enable_kprintf_spam`.
- Latest observed photo: `/home/dipa/Downloads/IMG_20261015_071346.jpg` (local only). Stages 9 (kernel framebuffer VA), 10 (TTBR0 off/TLB flush), 11 (physmap table pointers) and 12 (calling pmap_bootstrap) all visible. Persistent diagnostics are VERIFIED ON HARDWARE.
- pmap.c:1987 is the assert after SecureDTLookupEntry(NULL, "/defaults", &entry). The pmap-max-asids property itself is optional; an empty /defaults uses XNU's MAX_ASIDS. Do not bypass the assertion or guess an ASID limit.
- Previous payload-only fix image: `shim/out/shim-boot-0012-defaults.img`, SHA256 `3ff61a268853c6ea7cbf284833f1346a1d791980ca366b6e1a215a86e040512b` (16,412,672 bytes). Same kernel/CI as 0012; ADT 2516 bytes (`shim/out/sweet-0012-defaults.adt`), root /defaults present with no ASID override. Payload `shim/out/payload-0012-defaults.bin`; unpacked ramdisk exactly matches payload (`shim/out/check-0012-defaults`). This boot reached the allocator crypto NULL-pointer fault below.
- Latest hardware photo: `/home/dipa/Downloads/IMG_20261015_071608.jpg` (local only). Normal serial framebuffer console works. VM bootstrap/zone initialization, logging, scheduler, IPC, KDP and ulock_initialize print before the kmem_crypto_init data abort. gPanicBase warnings are expected because PLATFORM_PANIC_LOG_DISABLED is configured, and are not the faulting call.
- Faulting instruction: `ldr x0, [x8, #0x150]` in crypto_random_kmem_ctx_size; x8 = NULL g_crypto_funcs. Source: libkern/crypto/corecrypto_rand.c and osfmk/vm/vm_kern.c:2448. rand.h explicitly permits NON-cryptographic kmem RNGs, but requires no locking in generation and context size <=256. Do not substitute read_random here: the global PRNG provider is also unregistered and kmem generation must remain lock-free. early_random may seed contexts during single-CPU bootstrap; it uses the built-in HMAC-SHA256 DRBG with the host-generated ADT seed.
- Patch 0013 keeps the replacement entirely private to vm_kern.c: SplitMix64 state is 8 bytes per CPU/sizeclass, initialized using early_random. Uniform selection uses rejection sampling to avoid modulo bias. Other platforms retain the original corecrypto calls; SWEET's generic crypto APIs/registration remain untouched. Reference: https://prng.di.unimi.it/splitmix64.c (Sebastiano Vigna, public domain).
- Validation: vm_kern.c compiles to arm64 (`research/kmem-rng-objs`, using `research/run16.log` + `research/bt16`). Undefined symbols include early_random and NO crypto_random_* references. All 13 patches apply in CI order and match the checked source. Original saved as `research/vm_kern.pre0013.c`.
- RNG host checks: extracted actual new helper in `research/kmem-rng-check.c`; 16,384 outputs match the author's downloaded reference (`research/splitmix64-reference.c`), 147,456 bounded outputs satisfy their limits (including 1 and UINT64_MAX), and a forced rejection advances correctly. Full kernel crypto services and the registered kernel PRNG provider remain future work; this patch only supplies the allocator RNG contract.
- Patch-0011 artifacts: kernel `xnu/out-0011/kernel.development.sweet`, log `research/run15.log`, extracted buildtree `research/bt15` (no nested .git). CI log confirms patch 0011 applied; artifact checksums passed. Kernel is plain arm64, entry VA `0xfffffe000746b488` -> PA `0xb146b488`, kernel end PA still `0xb1ff4000`.
- Patch-0011 image: 16,412,672 bytes, SHA256 `29ad5cbfc752473de4af2c471a24a8b34f92da4bff5afec65c614b90cd3ad53a`. Kernel SHA256 `8ac3a956894b09f7bd0d890de8c5de38c65513287feb1e1bcd12db8ca772ee5c`. Payload/ADT in `shim/out/payload-0011.bin`, `shim/out/sweet-0011.adt`. Header unpacked/checked in `shim/out/check-0011`.
- First patch-0011 attempt timed out waiting for FASTBOOT; superseded by the successful send/boot recorded above. Do not repeat the boot before the user reports the current screen.
- Patch-0011 photo: `/home/dipa/Downloads/IMG_20261015_070218.jpg` (local only). Visible stages 1-8 and old red shim text; entry PA B146B488, boot args PA B1FF8000 / top B1FFC000. No evidence yet locating execution after stage 8.
- Patch-0012 sandbox: `research/bt15/xnu` (NO nested .git). Proposed permanent debug VA: VM_MIN_KERNEL_ADDRESS + ARM_TT_L2_SIZE, in the reserved gap below gVirtBase and above low globals; map the same PA framebuffer as Normal-NC in the final TTBR1 before arm_vm_physmap_init changes phystokv(). Keep the early panic sink until normal kprintf startup.
- Patch 0012 validation: all 4 changed C translation units compiled to arm64 objects in `research/post-ttbr0-objs`; internal header export added to osfmk/arm64/Makefile and recreated locally in EXPORT_HDRS for pe_serial.c. All 12 patches apply in CI order and match all 6 edited files. Baselines are saved under `research/pre0012/`.
- Actual mapping-helper host model (`research/early-map-check.c`, barrier stubbed only for host compilation) confirms: VA `0xfffffe0002000000`, L1 index 2016, L2 index 1; descriptor `0x006000009c000605` = framebuffer PA, Normal-NC, outer-shareable, EL1 RW, PXN+UXN. All other L2 entries preserved. The gap is excluded by ARM_LARGE_MEMORY's pmap_virtual_region(0).
- Next boot command line MUST add `-enable_kprintf_spam`: DEVELOPMENT disables kprintf_output by default even when DB_KPRT is set (`pexpert/arm/pe_kprintf.c`). Planned command line: `debug=0xc serial=3 cpus=1 keepsyms=1 -enable_kprintf_spam`.

### Patch 0012 screen legend (after original stages 1-8)
- 9: kernel framebuffer VA live; 10: TTBR0 off / TLB flushed; 11: physmap pointers rebound.
- 12: calling pmap_bootstrap; 13: pmap_bootstrap returned; 14: early I/O page tables ready; 15: arm_vm_init returned.
- 16: calling serial_init; 17: fbcon config read / mapping; 18: fbcon mapping returned; 19: serial_init returned; 20: kprintf startup complete.
- Normal serial initialization clears the screen, so earlier stages may disappear before 19. If serial exists, early console disables after 20; otherwise early panic output stays enabled.
- Local source sandbox: `research/bt13/xnu` (git baseline `623b060`, patches 0001-0008 already in baseline; uncommitted export edits correspond to patch 0009). Preserve those edits when producing patch 0010.
- Previous compile log/tree: `research/run13.log`, `research/bt13`; previous kernel: `xnu/out/kernel.development.sweet`. New successful log/tree: `research/run14.log`, `research/bt14`; new kernel: `xnu/out-0010/kernel.development.sweet`.
- Current device access: patch-0012 image was temporarily started from FASTBOOT; no adb connection is expected. Never flash partitions for bring-up; use `fastboot boot` with the shim image.
- Patch `0010` lives in `xnu/patches/0010-sweet-early-framebuffer-debug.patch`. Its exact compiled sources are under `research/bt13/xnu`; generated objects are in `research/early-objs`.
- Local checks passed: all 5 changed/new translation units compiled to arm64 Mach-O objects; new console only imports `_doprnt` and `iso_font` (both exist in the previous kernel). All 10 patches applied to a temporary upstream git index in CI order, and all 7 resulting changed source files matched the local compile inputs.
- Reproduce changed-file compilation: `XNU_CC_OBJDIR="$PWD/research/early-objs" python3 tools/xnu-cc.py research/run13.log research/bt13 arm_init.c arm_vm_init.c kern/debug.c arm64/start.s osfmk/arm64/sweet_early.c --per-file` (create the output directory first). The helper now accepts explicit new source paths absent from the old artifact's Makefiles and rejects empty selections.
- Device command result: `adb reboot bootloader`, then `timeout 30s fastboot boot shim/out/shim-boot-0010.img`: send OKAY (16028 KB), boot OKAY, total 0.541s. This confirms bootloader acceptance only, not XNU progress.
- The successful boot above was on 2026-10-14. On 2026-10-15, `timeout 45s fastboot boot ...` timed out waiting for a device; no image was sent. Boot image SHA256 rechecked and unchanged. No new build is needed to repeat the trial.
- Earlier retry: `timeout 90s fastboot boot shim/out/shim-boot-0010.img` timed out (exit 124). This is superseded by the successful 2026-10-15 repeat boot recorded above; do not repeat it until the user reports the screen.
- User observation confirms MMU-on C entry, platform expert, CPU topology/bootstrap, startup bootstrap and cpu_init all complete. Failure is within arm_vm_physmap_init (non-XNU_MONITOR branch), before stage 8 / TTBR0 teardown. Old red shim text remains behind the early console; this is expected because only written rows are cleared.
- New edit/compile sandbox is `research/bt14/xnu` (extracted artifact, NO nested .git; `git diff` there would act on the parent project). Use a saved baseline file / generated unified diff, or explicitly initialize a local baseline before editing. `research/bt13/xnu` does have its own baseline git repo.
- Exact user-reported panic: `arm_vm_init.c:1606 Assertion failed: (temp_ptov_table[ptov_index - 1].va + temp_ptov_table[ptov_index - 1].len) <= physmap_end`.
- Root cause: MacOSX build sets `ARM_LARGE_MEMORY=1`; `XNU_MONITOR` is off. Block alignment in arm_vm_physmap_slide can add gaps, but the non-PPL large-memory physmap_end omitted the padding already present in the small-memory branch. Patch 0011 reserves PTOV_TABLE_SIZE*ARM_TT_TWIG_SIZE (8*32MB) in both the aperture bound and its L1 allocation; monitor/PPL builds retain zero padding. The assertion is preserved.
- Validation: `arm_vm_init.c` compiled to an arm64 object using `research/run14.log` + `research/bt14` (object in `research/physmap-objs`). All 11 patches apply in CI order and produce exactly that source. Host harness `research/physmap-check.c` extracts the real XNU slide function with page-table-write stubs: all 65,536 page-aligned slides within 1GB checked against the current kernel memory layout; old bound fails 65,504 cases, padded bound fails zero; worst overrun 0x1ffc000 bytes. Baseline source saved as `research/arm_vm_init.pre0011.c`.
- CI: https://github.com/dipa-studio/ios-sweet/actions/runs/38638702083 (success; artifacts and full log downloaded).
- New image: `shim/out/shim-boot-0010.img` (16,412,672 bytes, SHA256 `ed2c270e0081bad5ff517be415f9bfe8805463aea7866732203fa97ac737e64e`). Previous image preserved as `shim/out/shim-boot-pre0010.img`.
- New kernel SHA256: `3ee05270cc291c49589a101678f904b1b69cb2f2575e05398bce8a4e052f409a`. Artifact checksums passed; arm64 (not arm64e), early-console symbols present. Payload entry VA `0xfffffe000746a488` -> PA `0xb146a488`; kernel end PA `0xb1ff4000`. Command line remains `debug=0xc serial=3 cpus=1 keepsyms=1`.

### Patch 0010 screen legend
- Bottom-left white 64x32 tile: assembly entered `start_first_cpu`, before page tables/MMU.
- Text `SWEET EARLY 1`: entered `arm_init` with MMU on; 2: platform expert done; 3: CPU topology done; 4: CPU bootstrap done; 5: startup bootstrap done; 6: CPU init done; 7: entering `arm_vm_init`; 8: leaving bootstrap TTBR0.
- `SWEET EARLY PANIC:` prints a copy of panic arguments before normal panic handling needs per-CPU/thread state.
- In patches 0010/0011 the console disabled before TTBR0 invalidation; patch 0012 replaces that with a persistent kernel VA alias and diagnostics through normal serial/kprintf startup (see its legend above).
- Screen contents require a physical observation from the user: adb cannot capture a framebuffer after Android has been replaced by a bare-metal kernel.

## QEMU emulation (2026-10-15)
- `tools/mkadt.py OUT.adt --qemu` = same ADT with QEMU virt GICD 0x08000000 / GICR 0x080a0000 / CNTFRQ 62.5 MHz.
- `tools/qemu-sweet.py PAYLOAD OUTDIR [--secs N] [--hmp "x /8gx ADDR"] [--gdb]`: host-side copy of shim/loader.c
  (segments + ADT + boot_args at their PAs, 6-instruction stub sets x0 and jumps), `-M virt,gic-version=3 -cpu cortex-a76`
  (same ID_AA64MMFR0 as Kryo 470), 4G RAM so 0x9c000000 fb and 0xb0000000 kernel are plain RAM.
  Outputs `fb.png` (the screen), `regs.txt`, `qemu.log` (exceptions with ESR/FAR/ELR). `--gdb` halts with a stub on :1234
  (system `gdb` + `set architecture aarch64`, `hbreak *VA` works with the MMU on).
- Not emulated: Qualcomm XPUs, ABL, real panel, PSCI conduit (QEMU virt uses hvc). Hardware still decides those.
- Example: `python3 tools/mkadt.py /tmp/q.adt --qemu && python3 tools/mkpayload.py xnu/out-0013/kernel.development.sweet /tmp/q.adt /tmp/pq.bin --cmdline 'debug=0xc serial=3 cpus=1 keepsyms=1 -enable_kprintf_spam' && python3 tools/qemu-sweet.py /tmp/pq.bin /tmp/q`

## Layout
- `backup/`  partition dumps + full sdb..sdf LUNs, `SHA256SUMS` (all verified on-device == local)
- `dtb/`     live FDT (from OrangeFox), PixelOS boot.img dtb, dtbo, dts versions
- `shim/`    bare-metal boot shim (`./build.sh` -> `out/shim-boot.img`)
- `research/` mainline sm7150 dts, XNU pe_fiq.c etc, PocketDarwin patches
- `tools/unpack_bootv2.py`

## Device access
- No root in PixelOS 17 (user build, adb root disabled). Root = `fastboot boot recovery/recovery.img` (OrangeFox R12.0_2, temp boot, not flashed).
- `fastboot boot` works for stock boot.img, OrangeFox, and our shim.
- Shim resets itself via PSCI SYSTEM_RESET; IMEM restart_reason 0x77665500 is seen
  (bootreason=bootloader) but ABL still boots Android, so it does not stop in fastboot.

## Hardware facts (live DT + shim measurements)
- Framebuffer (ABL cont splash): 0x9c000000, 1080x2400, stride 4320, a8r8g8b8, panel is DSC *video* mode (no kick needed).
- RAM: 0x80000000+2G, 0x100000000+0xfcc00000. Live reserved-memory = PixelOS base dtb + sweet dtbo fixups.
- GICv3: GICD 0x17a00000, GICR 0x17a60000 (stride 0x20000, 8 PEs). GICD_TYPER 0x007B041D: SecurityExtn=1 (DS=0).
  ABL leaves GICD_CTLR = 0x10 (ARE_NS on, groups off). Writing 0x13 reads back 0x12: EnableGrp1A (bit1) is the one that matters.
- GIC Group 1 VERIFIED (shim 2c): vtimer INTID 19 = 30 IRQs/300ms, ptimer INTID 18 = 30, SGI 1 to self = 10/10.
  ICC_SRE=1 already, ICC_CTLR 0x8440, priority/enable writes stick. GICR_IGROUPR0 and GICD_IGROUPRn read 0 from NS
  even though Group 1 delivery works (RAZ in NS view) - do not use them as a health check.
  INTID 28 shows pending constantly (unknown PPI 12).
- Timer 19.2 MHz. Qualcomm PPI numbering: secure-phys/phys/virt/hyp = PPI 1/2/3/0 -> vtimer INTID 19, ptimer 18 (NOT 27/30).
- PSCI 1.1 via SMC, SMCCC 1.1. CPU_ON ok; SYSTEM_SUSPEND and SYSTEM_RESET2 unsupported.
- SMP: CPU_ON works for all 7 secondaries (MPIDR 0x81000n00).
- Entry EL1, MMU off, x0 = DTB (magic ok). ID_AA64MMFR0 = ...101122: 16K granule YES, 4K YES.
- No serial console: debug UART SE is in SPI mode on sweet. Screen is the only debug channel.

## XNU implications
- XNU GICv3 path (pexpert/arm/pe_fiq.c, VMAPPLE) puts the timer (PPI 27) in Group 0 = FIQ. With SecurityExtn=1,
  Group 0 is secure -> impossible from NS EL1. Need: Group 1 IRQ, ICC_IGRPEN1, INTID 19, and the timer handled in the IRQ path.
- XNU VMAPPLE PSCI uses `hvc`; sweet needs `smc`.
- PocketDarwin NonAppleGenericCpu.patch only swaps -mcpu=apple-h7 for -march=armv8-a.

## Milestone 3 (2026-10-14): 16K MMU verified
- ABL loads the Image at 0x80080000 (base 0x80000000 + 0x80000) regardless of text_offset=0.
- 16K granule, T0SZ=28 (L2 start, 32MB blocks), MAIR 0x44ff00, TCR 0x1409CB51C, PARange=2 (40-bit PA).
- Only own image pages WB (Qualcomm XPUs: never map carve-outs cacheable); fb Normal-NC; rest Device.
- AT S1E1R checks all as expected; unmapped -> translation fault L2.
- Fill fb: 110 ms (MMU off) -> 3.5 ms (NC). Memory loop 70 ms -> 0.7 ms. vtimer + SGI IRQs still fine with MMU on.

## XNU loader design notes (xnu-8796)
- Entry: `_start` -> `start_first_cpu`, x0 = boot_args (PA), MMU off, EL1. boot_args: Revision/Version 2,
  virtBase/physBase/memSize/topOfKernelData, Boot_Video (fb 0x9c000000, rowBytes 4320, 1080x2400, depth 32),
  deviceTreeP/Length (ADT), CommandLine[608], bootFlags, memSizeActual.
- start.s maps [kernel mach header .. physBase+memSize) with cacheable BLOCKS. On Qualcomm every XPU carve-out
  must therefore lie below the kernel: use physBase = 0xb0000000 (above ramdump_fb 0xaf000000+16M,
  cdsp_sec, qseecom), end before rmtfs 0xfde01000 -> memSize ~0x4d000000 for bring-up.
- Base ADT: iPhone 8 d20ap DeviceTree from iOS 16.7.16 IPSW (tools/remotezip.py + tools/adt.py; LZFSE payload).
  Template values are empty: the loader must fill chosen/*, memory-map, cpu*/reg etc. like iBoot.
- XNU build: GitHub Actions (dipa-studio/ios-sweet, xnu.yml) via blacktop/darwin-xnu-build, MACOS_VERSION=13.5.
  New-clang fixes in xnu/patches; Xcode 16 iig is incompatible (IORPC.kernelContent) -> macos-14 runner, oldest Xcode.

## Kernel architecture plan (SWEET machine config)
- First stock build (VMAPPLE) is arm64e (PAC). Kryo 470 = ARMv8.2, no PAC -> SWEET must build plain arm64
  (HAS_APPLE_PAC is only defined for __arm64e__, so arm64 drops PAC automatically).
- Template: VMAPPLE (16K pages, GICv3 code in pe_fiq.c) minus APPLEVIRTUALPLATFORM hypercalls/paravirt PAC,
  plus BCM2837 (generic ARM: no APPLE_ARM64_ARCH_FAMILY Apple sysregs). Do not link the KDK lib<cfg>.os.*.a.
- Timer: XNU expects it on FIQ (sleh_fiq -> rtclock_intr). SWEET: GIC Group 1, so sleh_irq must ack ICC_IAR1,
  route INTID 19 to the same timer path, SGIs to cpu_signal_handler, EOI via ICC_EOIR1.
- SMP/interrupts: open-source AppleARMSMP (USE_APPLEARMSMP) needs an IOInterruptController (AIC role) and an
  IOPMGR (CPU power -> PSCI CPU_ON via SMC). Plan: built-in IOKit classes (SweetGIC, SweetPMGR, platform
  expert) compiled into the kernel and matched via iokit/KernelConfigTables.cpp -> no closed kexts needed.
- Debug: xnu patch 0003 sweet-fbcon = kprintf drawn on the framebuffer (ADT node "sweet-fbcon").
- ADT /arm-io ranges must not map to parent 0 (pe_arm_get_soc_base_phys()==0 disables serial): use parent 0x1000000.

## Status 2026-10-14 late: first XNU boot attempt
- SWEET kernel builds (CI run 38635343732, patches 0001-0009). Verified offline: arm64, no PAC, no >v8.2 code,
  70300 classic relocs all in range (slide 0 = no loader work), entry = __start.
- Boot: shim loader worked (initrd 0x846F0000-0x855FE3E0, BOOTARG 0xB1FF8000, JUMP 0xB146A488) but screen stayed
  red -> xnu died/hung before serial_init (fbcon). kprintf is a no-op before STARTUP_SUB_KPRINTF.
- Historical next-step plan (patch 0010, now implemented and built; see active handoff above): early fb debug channel
  1. start.s start_first_cpu (after mov x20,x0 / mov x21,#0): PA marker band (MMU off, direct store to 0x9c000000).
  2. start.s after both create_bootstrap_mapping calls: add ONE block entry to the existing V=P L2 table
     (x25 + 2*PGBYTES; do NOT call create_bootstrap_mapping again: fb and RAM share L1 entry 0, it would replace
     the L2 table). Entry = TYPE_BLOCK|VALID|SH(OUTER)|ATTRINDX(CACHE_ATTRINDX_WRITECOMB=1)|AF|PNX|NX|0x9c000000,
     index = (va & ARM_TT_L2_INDEX_MASK) >> ARM_TT_L2_SHIFT.
  3. new osfmk/arm64/sweet_early.c (+files.arm64 entry): sweet_early_mark(n) colored bands at screen bottom and
     sweet_early_putc using iso_font via VA=PA while the bootstrap TTBR0 is live; disable before
     arm_vm_init's set_mmu_ttb(invalid_ttep) (arm_vm_init.c:2148).
  4. markers in arm_init after PE_init_platform, ml_parse_cpu_topology, cpu_bootstrap, kernel_startup_bootstrap,
     cpu_init, before arm_vm_init.
  5. panic hook at top of panic_trap_to_debugger: va_copy + _doprnt(fmt, &copy, sweet_early_putc, 16).
  Verify with tools/xnu-cc.py (compile+symbols) and patch-order simulation before the single CI run.

### >>> UPDATE 2026-11-26 (alioth): HAPTIC BOOT-HANG FIX (compile-only) <<<

First hardware run with `haptichakios=1` reached the launchd early-boot phase
and then watchdog-rebooted; without the flag the same build booted. Cause: the
AW8697 probe's GENI/QUP waits had no shared bound, and its 5 s start delay was
a `delay()` busy-spin. Fix in `0501-hakios-haptic-torch.patch`: every poll is
bounded by `mach_absolute_time` (2 ms per wait, 20 ms for the whole probe,
plus a round cap); on expiry one line
`HAKIOS HAPTIC: timed out waiting for <what> (0x%x)` is printed, gpio130 is
driven low, no further register is written, and the thread returns. The probe
is still only spawned by `alioth_haptic_init()` (called from
`sweet_ufs_init()` on alioth and only when the boot arg is present) but runs
on its own kernel thread; the pre-probe delay is now
`assert_wait_deadline()`/`thread_block()`, the GPU adapter pattern. The torch
reads type/subtype before `show()` or any write: alioth's `0x18/0x0000`
prints once, forces `lit=0`/`wanted=0`, and never lights. 0501 was
regenerated against the post-0500 tree and order-simulated on blacktop
`6639065` + `0001..0118`: `0119` -> `0200` -> `0300` -> `0400` -> `0500` ->
`0501`; it does not touch `bsd/dev/sweet_gpu.c`. Compile: `0 of 2 files
failed` (xnu-cc, `gh run view 45852234119`). Next: temporary-boot with
`haptichakios=1 haptichakiosdelay=0` and confirm the GUI appears with either
the AW8697 proof or exactly one timeout line. Notes:
`hakios-port-small/PORT-NOTES.md`.

## 2026-11-28 (splitboot): Open Mapple's dual boot checked against alioth — defer

Read `open-mapple/mapple_splitboot` and its site: it is **not** a bootloader
replacement and **not** A/B. It carves `xnusys` off the end of `userdata` in the
GPT, flashes an HFS+ root into it, and chains a menu (`mtkloader` + PMIC keys)
in front of Android's own kernel in the boot image; the menu either relocates
Android's `Image` to 0x40080000 or boots XNU. The bootloader stays stock. The
code is MediaTek-only (MTK display/PMIC/UART, 0x40080000, 32 MiB boot), and its
carve direction would hand our iOS root's first 16 GiB back to Android. The
alioth equivalent is a GPT **front**-carve (`darwin` over the existing HFS
volume, `userdata` moved after it), a menu in our shim, and `fastboot
set_active` done from the shim via `misc`; our kernel already takes a root by
GPT name (`ufsroot=`). Deferred: the only new brick vector is the first GPT
write, which Power+VolDown/`fastboot boot`/`boot_a` do not cover.
Decision doc: `docs/splitboot-feasibility.md`.
https://github.com/open-mapple/mapple_splitboot · https://open-mapple.pages.dev/splitboot/

## 2026-11-28 (AdrenoMetal): Metal-on-Adreno checked against alioth — after the GL path

Read `UniXNU/AdrenoMetal` (415 commits, active, MIT; upstream A740 on macOS 27 /
iPadOS 27, no releases), its `FFT-infra` fork with `Adreno650` (A650 on iPadOS
17.7.11) and `NWylynko/ios-flame` (the same stack on iOS 16.7.16 / A640).
AdrenoMetal is only the userland Metal frontend plus the
`MetalPluginName`/`IOAcceleratorES` discovery bundle over metal2vulkan and
Turnip; it is not an `IOAcceleratorES` provider and cannot open `HakiosGPU`'s
msm-DRM ABI. A650 UI compositing is shown only on iPadOS 17.7.11 (FFT; partial —
widgets/posters/Wi-Fi missing, fragile) and iOS 16 only on A640 (ios-flame, an
older fork). **Verdict: after the GL path** — then a NativeAdreno-v1 facade over
`HakiosGPU` with the iOS 16 Turnip/frontend, or FFT's full A650 stack if an
iPadOS 17.7.11 rebase is acceptable; do not drop in upstream AdrenoMetal on
iOS 16. Doc: `docs/adrenometal-feasibility.md`.
https://github.com/UniXNU/AdrenoMetal · https://github.com/FFT-infra/UniXNU-alioth · https://github.com/NWylynko/ios-flame

## 2026-11-28 (ios-guacamole ios16): Metal on A640 checked — iOS 16 stack found, still A640-only

Read `coreycusick/ios-guacamole` branch **`ios16`** (commit `29e3cf3`, 2026-11-20; README
retired 2026-11-12 to focus on iOS 27.2). It runs iOS **16.7.16 (20H392)** iPhone X userland
on XNU 8796 on a OnePlus 7 Pro (SM8150, **Adreno 640**). Its "Metal acceleration" is a real
device-tested CA compositor: an `IOAcceleratorES` stub published from `AppleCLCD` (0088)
carries `MetalPluginName=SweetMetal2` / `MetalPluginClassName=SweetMTL2Device` (0144; 0145
adds the present fence);
Metal loads `SweetMetal2.bundle`, whose frontend (`NativeBridgeMetalFrontend.mm`) drives
metal2vulkan + Turnip through a 609-line **NativeAdreno ABI v1** user client over their
existing `sweet_gpu.c`/RedwoodGPU ring (BO alloc/import/map, 16 IBs, CP fences, `0x4147`).
backboardd, WebKit GPU/WebContent and Telegram are listed in `/var/local/mtl2-clients`;
`NOTES.md:2223` confirms "backboardd composes with Metal, NOT libsweet-gl". Evidence: owner
reports + `mtltest` PASS + swipe rate 25 -> 37-44 fps; no screenshot/video/CI, DeviceLost
and GPU hangs need recovery, GLES-only apps still crash.
This is the same ios-flame lineage at a newer, fully documented state: it supplies the
iOS 16 `IOAcceleratorES` + frontend + facade that upstream AdrenoMetal lacks, and the facade
maps cleanly onto our `hakios_gpu_ready/map/submit(_in)/done/last` KPI and existing
per-client spaces. It is still A640-only (chip 0x06040001, GMEM/bank/UBWC, 585 MHz, SM8150
pool ranges) and does not solve a650 or our 256-dword submit stop. **Verdict: ordering
unchanged — finish GL/submit first; then this is the concrete reference for the NativeAdreno
facade, and its userland bundle can be built offline in parallel.**
Doc: `docs/guacamole-ios16-metal.md`.
https://github.com/coreycusick/ios-guacamole/tree/ios16

## 2026-11-28 (registry): iOSOnAnd surveyed — native-Metal and QCA6390 leads

Read <https://hackios.appaiproxy.com/> (iOSOnAnd) and its public JSON API: 296 phones, 600 repos,
26 areas, per-row provenance (`reddit claim` / registry / maintainer / artifact). Registry, not a
wiki or marketing; operator not disclosed. Full inventory, claims-vs-evidence table and ranked
reading list: `docs/hackios-port-registry.md`. Read-only; no build, flash or device command.

Top three finds for our open problems:

1. **(a)(b)(c) `oosexgang/hakios-metal`** (MIT; now `oosexgang/hakios-xnu-kernel/hakios-metal/`):
   a native Metal implementation in C++ on the **msm-DRM/HakiosGPU ABI**, PM4 + a6xx encoders checked
   against Mesa XML, compute/blit/first draw, AIR→NIR→ir3 without Vulkan. Same kernel ABI as ours,
   unlike AdrenoMetal's NativeAdreno/v2 + Turnip. Its README records our hang signature: a dispatch
   that never finishes sets **no fault bit**, only the wait timeout; `gpu_recover=1` resets in ~0.1 s
   and names the hanging line. Read before more AdrenoMetal work.
   https://github.com/oosexgang/hakios-metal

2. **(e)(f) `rui12366B/UniXNU-gts7xlwifi`**: SM8250-AB + Adreno 650 (same family/GPU as alioth),
   iPadOS 17.7.11, with **QCA6390 Wi-Fi via Linux ath11k + a wpa_supplicant service**, ADSP audio,
   persistent UFS Data and USB device mode. The only non-HakiOS QCA6390+SM8250 working Wi-Fi found
   in this survey; its README is a state table with per-area detail, not a claim list.
   https://github.com/rui12366B/UniXNU-gts7xlwifi

3. **(a)(b) the reference's `docs/ru/metal.md` and `bsd/dev/hakios.adreno.c`**: the exact Metal
   discovery chain (`IOAcceleratorES` → `MetalPluginName`/`MetalPluginClassName` → bundle →
   `_MTLDevice` subclass), proof the port publishes an empty `IOAcceleratorES` ("sgx") so
   CoreAnimation does not wait 30 s, and the per-client SMMU switch that lives in
   `bsd/dev/hakios.adreno.c` (`space_switch`/`ring_switch`, `CP_SMMU_TABLE_UPDATE 0x53`), not in
   `drivers/gpu` — the file our 11-27 diff read. Lead for the 256-dword stop under `gpu_spaces=1`.
   https://github.com/xiongnemo/hakios-alioth/blob/alioth/docs/ru/metal.md

Correction to our framing: Metal is **not** required for a GPU-composited UI on iOS 16 — the
reference's SpringBoard/backboardd composite through its own EAGLContext on Mesa/freedreno; Metal is
for installed apps. The compositor path is GLES, so the submit stall still gates the UI. Also, Wi-Fi
on alioth is solved on the HakiOS stack (ath11k/LinuxKPI, 5 GHz); the UniXNU alioth "no Wi-Fi" is a
different stack failing at PCIe DBI step 10 with ath12k, not a chip limit.

## 2026-11-29 (research): repeated submissions — who hit it, and the fixes we can copy

Read-only survey of the tracked trees for our per-client-SMMU symptom (first submit draws,
later submits stall with `CP int 0`, fence never lands, ~2.1 s waits). Sources cloned into
`/tmp/opencode/rr`, branches and commits pinned. Full table, quotes with file:line, the six
questions and six ranked patches: `docs/reference-repeated-submits.md`.

Only **FFT-infra/Adreno650** (`alioth-ring`, `70771a7`) reproduced it on the same A650
(`0x06050002`) and fixed it: (1) `CP_RB_CNTL.NO_UPDATE` **off** and read the RPTR shadow
("every submission after the first returned kIOReturnBusy", Submit failures 2480 -> 0);
(2) the `a6xx_set_pagetable` entry **only when the context changes**, never per submit
("sending the SRAM wait every time … parked the first self-test round"). Linux confirms the
same early return (`a6xx_gpu.c:244-245`). `UniXNU-alioth` saw the same observable (first
client IB fetched, never retires, `fsr 400` = no fault) but its cause was an unmapped 16 MiB
GMEM range and secure mode, not table lifetime. `ios-guacamole` repeats submits fine on one
shared space (fence 2, then fence 3) and its only related bug was a stale cached zero in the
fence page. `ios-apollo` avoids per-client spaces on purpose; `AdrenoMetal` is A740.

Recommendation to try first: **quarantine** — never `bzero`/recycle a space the CP has been
switched to (alioth's "its tables stay, for good" fallback), then stop re-emitting
`CP_SMMU_TABLE_UPDATE` when the space is unchanged and put `CP_WAIT_FOR_IDLE` in front of a
real switch. `ring_core_space_return()` is then not needed for the free path.

## 2026-12-05 — presents never wait; the stall moves into submit; ADT installs files

Measured this session on `alioth`, HM7/HM8/HM9 images (kernel int40/int41, Mesa 25.0.7 freedreno):

- **Userland files now install from the boot image.** `tools/mkadt.py --box [DEST=]SRC` packs
  files into a `/sweet-box` ADT node; patch 0400's `sweet_box_adt_init()` writes them at boot under
  the SWEETBOX allowlist with `sweetboxroot=1`, independent of the mailbox state. Verified:
  `SWEET BOX: ADT done, 4/4 installed` for `libhakios.gl.dylib`, `usbsh`, `eagl_test`, `gl_test`.
  The end-of-partition mailbox cannot be replaced by `fastboot flash userdata` (12 GB sparse
  flashes left it at an old one-file box), so it is no longer used for installs.
- **The present no longer blocks.** `app_present()` called `glFinish()` before the panel copy:
  measured 2.4 s of a 2.45 s present with 5 ms of real copy. `glFenceSync`/`glClientWaitSync`
  replacements crashed inside OSMesa (`sig 11`, `app_present+0x9dc`, far 0x1c), so the panel path
  is now `glFlush()` + copy with no wait at all: a torn frame for one refresh beats a frozen screen.
  With that, frames 1-3 draw the yellow triangle (`centre 255,255,0,255`) and present at once.
- **The stall is now in submit, not present.** After ~3 frames the app blocks with no output for a
  minute. Kernel int41 makes a full ring that has not seen `CP_RB_RPTR` move for 2 s reset in place
  and take the submission (`a full ring no one drains`). On HM9 the GPU instead reported
  `THE GPU IS BACK after 61 ms; submissions 9 to 28 are lost`, then frames presented with a zero
  centre (nothing drawn) and the app blocked again. So reset-and-continue loses the submissions it
  promised to keep, and the draws after it produce nothing.
- **`fastboot boot` is refused** (`Failed to load/authenticate boot image: Load Error`) while slot
  `b` (OrangeFox) is active or after many boots; `fastboot --set-active=a` + `fastboot reboot-bootloader`
  clears it. OrangeFox lives on `boot_b`; slot `a` stays active for RAM boots.

### Later the same day — the wait was part of it, the draw is the wall

- Lead from the repo survey: the parked IB carries a `CP_WAIT_FOR_IDLE` a completed IB does not.
  `mesa/patches/freedreno-no-wait-idle.patch` makes `OUT_WFI`/`OUT_WFI5` emit nothing. Rebuilt userland.
- Measured (HM12, kernel int43 with per-space ASIDs, userland from CI 47506890813):
  the park **moved from IB dword 256 to dword 832** — so the 1 KiB boundary was the wait, not a
  prefetch limit. The new stop is a type-4 write of 6 registers from 0x8822, and the readback
  submission then reads all 68 dwords (`CP_IB1_REM_SIZE 0`) yet its `CP_EVENT_WRITE` fence packet
  (dword 63) never executes. The CP has the whole stream and the fence still does not land: the
  *draw* is what never retires, which is `RBBM_STATUS 0xe51005` (HLSQ/SP/VPC busy) seen all along.
- ASID experiment (lead 3): unique ASID per client space is honoured — park dump shows
  `context 18`, `TTBR0 0x1200021b5cf000` — and the park is unchanged. The secure SMMU does take
  ASID bits.
- Blame experiment (lead 1): never reached, because in-place resets do not set `gpu_failed_space`;
  only the power-cycle path does. Kept the gate (blame only on a real fault) for the path that does.
