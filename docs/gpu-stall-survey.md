# GPU stall survey: the no-fault A650 park, per repo

Status: **research only**, 2026-12-05. Read-only clones in `/tmp/opencode/survey`; no device, no
CI, no flashing, no repo file outside this `docs/` page touched. Every claim below is pinned to a
branch and a commit; quotes are verbatim with whitespace collapsed. **Inferred** marks my
conclusion, not the source's. "Ours" is this worktree (`7e5b3fd`), paths from the repo root:
`hakios-port/kernel/bsd/dev/hakios.adreno.c` = `adreno.c`,
`hakios-port/kernel/iokit/Kernel/hakios.gpu.cpp` = `gpu.cpp`.

## 0. What we are looking for

The measured shape, for the rows below:

- first client submission of a boot often draws a correct 1080x2400 frame (26% triangle, correct
  colours);
- later submissions park: `RBBM_STATUS 0xe51005` (`GPU_BUSY_IGN_AHB | GPU_BUSY_IGN_AHB_CP |
  HLSQ_BUSY | SP_BUSY | VPC_BUSY | PC_DCALL_BUSY | CP_BUSY | CP_AHB_BUSY_CX_MASTER`), `CP_HW_FAULT
  0`, `CP_INTERRUPT_STATUS 0`, `CP_IB1_REM_SIZE` frozen, fence word never advances, app blocks;
- cold power-on is good, a warm `fastboot boot` over a previous session is black;
- after the latest full reset: `adreno: THE GPU IS BACK after 61 ms; submissions 9 to 28 are lost`,
  then frames present with a zero centre pixel and the app blocks again.

Our boot line runs `gpu_spaces=1 gpu_table_update=1`, i.e. a table of its own per client **and**
`CP_SMMU_TABLE_UPDATE` in the ring on every submission (`README.md:160,217`; `adreno.c:5407,
5528-5549`).

The literal value `0xe51005` appears in **no** surveyed repository. The closest same-shape report
is ios-apollo's `cp fault 0, int 0`, IB1 `rem 0` or frozen, recovered in 2 ms; its status values
are `0xc00905` / `0xe71da7`, not ours (`EmirCakir7/ios-apollo`, `NOTES.md:406`).

## 1. Verdict table

| Repo (branch @ commit) | Sees our failure? | What exactly they do (file:line, commit) | In ours? | Lead? |
|---|---|---|---|---|
| **xiongnemo/hakios-alioth**, `alioth` @ `2b09d77` (GPU file last changed `78a91a4`, 2026-11-26) | **No exact park.** Same SoC and the per-client model we copied, but its status claims sustained success: "6 clients, 33 012 switches in 25 minutes, none refused, no SMMU fault" (`docs/alioth/status.md:72`). Its hangs are any hang, reset in full, not diagnosed (`:86`). | Per-client spaces are **on by default** (`gpu_spaces` default 1, `adreno.c:4175`). The switch is a **CPU** TTBR0 write with the core idle: `space_switch()` waits the last fence up to 500 ms, then `space_load()` (`:4251-4271`, `:4229-4247`). Its submit has **no** `CP_SMMU_TABLE_UPDATE`, **no** post-IB `CACHE_INVALIDATE` and **no** per-kick TLBI (`:4761-4783`). A space whose client leaves while the CP may still be in it is kept **for good** (`:4315-4347`, "its space stays"). Recovery is the full GMU/GX reset, not a 2 ms soft reset (`:4849-4932`), and it also refuses the blamed space (`:4917`). | **The code is here, but we do not boot it.** `space_switch`/`space_load`/`space_free` are present (`adreno.c:4417-4462,4568-4605`), but our boot line forces `gpu_table_update=1`, and the submit adds the table update (`:5407,5528-5549`), a post-IB invalidate (`:5581-5582`) and a per-kick TLBI (`:5622`). Our `gpu_spaces` default is 0 (`:4321`), unlike theirs. | **Yes, highest-value.** The reference proves per-client switching works on this phone without any in-ring table update. We have never measured that path *without our three extras*. |
| **Akhdaa/hakios-xiaomi-munch**, `main` @ `9144f00` (branch `metal` @ `4d8ff86` changes only `userland/src/redwood-metal/`, not `drivers/gpu`) | **No.** Same driver as alioth, but it runs the **shared** space by default and claims two System Check runs in one boot (`README.md:18`). It documents no `0xe51005`, `REM_SIZE`, or second-submit park. | `gpu_spaces` default 0: "off by default on munch until tested" (`drivers/gpu/hakios.adreno.c:4606-4611`). Its submit is the reference's, no table update / TLBI (`:5020-5033`). It has one warm-boot improvement we lack: `stale_stop()` probes `GPUCC_CX_GMU_CBCR` and clears `GMU_AHB_FENCE_STATUS_CLR` (0x9314) before the CM3 reset (`:3341-3359`). | **Partial.** Shared default is ours (`adreno.c:4321`), but our UI line turns per-client on. Munch's `stale_stop` clock probe / AHB clear is **not** in our `stale_stop()` (`adreno.c:3432`). | **Warm boot only.** The park itself has no fix here; port the `stale_stop` probe for the cold-good/warm-black half. |
| **FFT-infra/Adreno650**, `alioth-ring` @ `70771a7` (commits `619a5ba`, `70771a7`, `f11a231`, `1855949`, `393fa53`, `56be99c`) | **Yes, two variants, same A650.** (a) Ring-full: "every submission after the first returned kIOReturnBusy ... CP_RB_RPTR stuck at 0x68"; measured "Submit failures 2480 -> 0". (b) First-submit park in the SRAM wait; measured first self-test read `deadbeef` and the second read all markers. It does not report our pipeline-busy `0xe51005`. | (1) `CP_RB_CNTL.NO_UPDATE` **off** plus a programmed `CP_RB_RPTR_ADDR`; reads the shadow (`NativeAdrenoRing.cpp:361-380`, `70771a7`). (2) The full `a6xx_set_pagetable` entry only when the context **changes**, never per submit (`NativeAdrenoRing.cpp:210-230`; mainline's `if (ctx->seqno == ring->cur_ctx_seqno) return;`). (3) A `CP_WAIT_FOR_IDLE` inside a client IB stops the CP on their board; they rewrite `0x70268000` to `CP_NOP` before the CP sees it (`NativeAdrenoVm.cpp:560-585`; `NativeAdrenoSubmit.cpp:302-315`; `f11a231`). (4) Recovery **drops the guilty job** and replays only the jobs after it (`NativeAdrenoSubmit.cpp:670-690`: "A job whose IB the GPU already stopped on is not replayed: it is what hung the ring ... fix51 read hangs=169 restarts=169"). (5) A restart clears `hang_fence_` (`NativeAdrenoSubmit.cpp:604,646`; `1855949`). | **(1) partial.** We have the full pair behind `gpu_rptr_shadow` (`adreno.c:3881-3882,3211,3924`), default off; the old step-20 fault was with the bit cleared but no writeback address (`NOTES.md:284-289`). **(2) no.** We emit the table update every submit (`:5407,5528`). **(3) no.** No IB scrub. **(4) no.** Our `gpu_park_retry` re-emits the **same** parked IB (`:6235`), the thing FFT measured as re-hanging. **(5) partial.** Watchdog resets its fence (`:5965,6017`), but the full reset path does not. | **Yes.** (3) and (4) are untried and directly address a fixed-offset park and "retry parked too"; (1) is worth one retest with the address in place. |
| **EmirCakir7/ios-apollo**, `main` @ `7ed024a` (xnu 0163, 0174, 0184) | **Yes, the closest same-part no-fault shape.** Boot 110: eight hangs, each "`cp fault 0, int 0`", IB1 `rem 0` or frozen; each recovered in 2 ms (`NOTES.md:406`). Status `0xc00905` / `0xe71da7`, not `0xe51005` (`:43` of our `reference-apollo-a650.md`). They do not name the cause: "the 3D core hung once (cause unknown: report lost)" (`NOTES.md:527`). | `sweet_gpu_recover()`: `CP_SQE_CNTL=0`, `RBBM_SW_RESET_CMD` 0x43 1/0, clear SMMU FSR, step-19 registers again, `CP_SQE_CNTL=1`, `CP_ME_INIT` + `CP_SET_SECURE_MODE 0` at ring word 0, wait RPTR; then "everything before: done" (`xnu/patches/0163-apollo-gpu-hang-recovery.patch:87-123`). A 5 s watchdog resets independently of client waits (`0174`, `:26-80`). 0184 records "the last submission that had passed when the core was last reset" and tells a client it lost work **only if it had work after that pass mark** (`0184`, patch lines 30-50, 165-190). | **Partial.** The soft reset (`adreno.c:5889-5978`) and 5 s watchdog (`:5986-6019`) are ported. **Not ported:** `sweet_gpu_done_at_reset` / recovery-done attribution; our soft reset advances the fence word and logs "submissions up to N count as done" (`:5959-5963`), with no per-client lost-work record. | **Yes, but not as a cure.** Their recovery proves a 2 ms reset on this part; 0184 is the model for not silently calling lost work done. |
| **andyleenz/pixel3-ios**, `develop` @ `8e46984` (Blueline, Adreno 630) | **Same class, different part.** Their hang is RBBM hang-detect IRQ or a present-time guard; the recovery is a full ladder, not a root cause. 0151 is the IRQ/DCVS/recovery patch; **0153 is the GPU UAPI patch**, not a separate AHB-fence patch. | 0151: RBBM hang-detect, CP state snapshot, **SQE + VBIF halt**, RBBM soft reset, `hw_init`, SQE/RB registers, `ME_INIT`, `CP_SET_SECURE_MODE 0`, 2D setup, **cb0 TLBI**, **fenced no-op**; a hung frame is a CPU copy and presents resume (`xnu/patches/0151-blueline-gpu-irq-dcvs.patch:20-27`). | **Partial.** We do `CP_SQE_CNTL=0` then RBBM reset (`adreno.c:5912-5918`), but **no GBIF/VBIF halt, no cb0 TLBI, no fenced no-op after** the soft reset. We do not use the RBBM hang-detect IRQ. | **Modest.** The halt/TLBI/no-op sequence is a cheap hardening of the soft reset for the "after reset draws nothing" half. |
| **xiongnemo/ios-gpu-check**, `main` @ `7c73b33` | **No.** It is the GPU Check application ("merged into System Check"; README), not a driver. On alioth it reports 83/83; it is the workload that shows a park, not a source of a fix. | — | — | **No.** |
| **UniXNU/AdrenoMetal**, `main` @ `bfb49d4` | **No.** A740/Turnip path: "validated on `sheng` (Adreno 740)" (`README.md:29`). Nothing about A650 table lifetime or our park. | — | — | **No, directly.** Its A650 fork is the next row and is very relevant. |
| **rui12366B/UniXNU-gts7xlwifi**, `main` @ `88b34f9` (**new find from the registry**) | **Partly: same A650/SM8250, but not our exact `0xe51005`.** It reports missed-write-pointer stalls and zeroed-IB/BO lifetime bugs, and runs a full GPU-composited iPadOS UI. | Per-process VM with a **real ASID 16..65535**, "start after the last ASID handed out (a second client on SM8250 hung reusing the first one's ASID and IOVAs)" (`drivers/Adreno650/NativeAdrenoGpuContext.cpp:118-125`). CPU table switch mode 1 **invalidates the incoming ASID before writing TTBR0** (`NativeAdrenoSubmit.cpp:154-159`). No per-submit table update and **no TLB invalidation before a submission** ("The TLBIALL here emptied the GPU's TLB on every submission (10944 in i568) ..."; `NativeAdrenoSubmit.cpp:506-511`). Stall ladder: after 50 ms invalidate TLB + re-kick WPTR; after 200 ms and only if the GPU is **idle**, drain GBIF (`NativeAdrenoSubmit.cpp:640-680`). Restart zeroes the ring and fence page (`NativeAdrenoRing.cpp:484-500`). It also documents the A650 "first command buffer above 4 GiB" hang (`NativeAdrenoGpuContext.h:26-32`) and a Turnip BO-lifetime bug where the CP executed a zeroed/recycled IB (`T970-GPU-FAULT-FREEZE.md`, combo10/combo13c). | **No.** Our spaces all use ASID 0 (`adreno.c:4372`; `space_load` writes TTBR0 then `TLBIASID 0`, `:4399-4408`; the ring update's word 1 uses the same context, `:5534`). Our submit does a TLBI before **every** kick (`:5622`). We have no stall ladder and no guarded "only drain when idle". | **Yes, high.** Unique ASIDs and "invalidate before switch, no per-submit TLBI" are untried and directly match a stale-translation / zero-draw failure. The BO-lifetime note is a separate userland lead. |
| **oosexgang/hakios-metal**, `main` @ `d36f329` | **Yes, the diagnosis only.** "a dispatch the GPU never finishes is found by the wait's timeout alone (no fault register was set in any hang measured)" (`README.md:267`). It resets and continues; no root cause. | Timeout-only hang detection + full GPU reset (`gpu_recover=1`), then retry; no table-lifetime story (`README.md:265-270`). | **Yes**, the same timeout-only shape is in our watchdog (`adreno.c:5986-6019`). | **No new fix.** Confirms "no fault bit" is expected, not our bug. |
| **coreycusick/ios-guacamole**, `ios16` @ `29e3cf3`, `ios27` @ `95b9a34` (Adreno 640) | **No.** Repeated submits work: "2 submissions (245 + 68 words) ... second run same iova, fence 3" (`docs/guacamole.md:117-118`). Its related bug was a stale cached zero in the fence page, fixed by flushing the zeroed page and invalidating on poll (`:501-503`). | Shared space, one ring, monotonic fence. | **Yes.** Ours flushes the zero fill (`adreno.c` `block_new`, `to_memory`) and invalidates before reading the fence (`hakios_gpu_done`). | **No.** Do not port a "repeat fix"; there is none. |
| **jesvi-eulah/Jesvi-iOS**, `main` @ `1b184e5` | **No.** Exynos 990 / Mali device (S20), with a redwood/HackiOS path; no A650 and no `0xe51005`. | — | — | **No.** |
| **FFT-infra/UniXNU-alioth**, `main` @ `8540a26` | **Yes for "first client IB hangs", different cause.** `GPUROW26 HANG st00800005 ... ib1 100027000+3f4 ib2 10002c000+0`; the IB2 "falls in a 16 MiB unmapped region" (`docs/evidence/2026-11-07-no-zap-metal-publishes-ib2-hangs.md:56,80`). Its history note names the same "first client IB hangs" shape fixed instead by `native_adreno_wc_enabled=0` and `RingNoUpdate`/`fence_[0]` shadow read (`:80-83`). | Map the GMEM/sysmem range in the client's tables; keep the zap. | **Partial.** Our translation dump says "every page the CP can fetch is translated" in the park (`PORT-NOTES.md:842`), so this is not our cause; our WC/clean path is stronger (`cleanForSubmit`). | **No for the park**, but a reminder to keep the WC clean. |
| **908468180/hakios-alioth**, `common` @ `62e09f8`, `alioth` @ `c63524c` (newer hakios tree) | **No exact park.** It has newer client-lifecycle fixes. | A closing client waits for **its own** last submission, not the world's; `fLastFence` is updated **after** a reset-and-resubmit; a buffer named many times is flushed once (`drivers/iokit/BoardGPU.cpp`, commit `d502c6c`). | **Mostly yes.** We already wait `fLastFence` in `clientClose` (`gpu.cpp:1317-1323`) and update it after submit (`:2313`). Our internal retry uses a new fence and the old fence is satisfied by the higher retry fence. | **Low.** One detail to verify: if the internal retry is the only submission, the user client's `b->fence`/surface still names the old fence; the old fence becomes done when the retry completes, so this is safe today. |
| **hackios.appaiproxy.com registry** | **No exact claim.** 621 fork rows fetched; 0 occurrences of `0xe51005`; no row reports a second-submit park. It points at `rui12366B/UniXNU-gts7xlwifi` and several `UniXNU-alioth` forks. | — | — | **Registry as index only.** Its useful new pointer is the rui A650 driver. |
| **nurako/...** | **No repository exists.** GitHub search for `nurako hakios|ios|adreno` returns 0; the name is the git author "Nurako Yoman" in the local `ios-sweet` history, not a GitHub project. | — | — | **No.** |

Two more forks were checked and add nothing: `bangbang0822/UniXNU-alioth` (`main` @ 19 Nov) and
`fjcx555/UniXNU-alioth` (`main` @ 26 Oct) have no GPU fix beyond upstream. `Akhdaa/munch` branch
`metal` (`4d8ff86`) changes only `userland/src/redwood-metal/`; `drivers/gpu` is identical to
`main`.

## 2. What the survey changes about our diagnosis

Three things stand out; the first two are **inferred from our code and the log**, not stated by any
repository.

1. **The post-reset block is probably our own blame, not the GPU.** On the full-reset path
   `gpu_core_restart(release=true, ...)` unconditionally does `gpu_failed_space = blamed`
   (`adreno.c:5833-5837`), and `hakios_gpu_recover()` passes the space recorded for the submission
   the CP was on (`:6036,6048`). The user client then refuses **every later submit** from that space:
   `if (hakios_gpu_space_faulted(fSpace)) { ... ret = kIOReturnNotResponding; }`
   (`gpu.cpp:2031-2034`, again `:2066-2068`). With `CP_HW_FAULT 0` and `CP_INTERRUPT_STATUS 0`, the
   client did nothing wrong; it is our driver's park. The log's "submissions 9 to 28 are lost" is
   exactly the full-reset message (`adreno.c:6055`), after which the blamed client is refused for
   the boot. That matches "frames present with a zero centre (nothing drawn) and the app blocks
   again": the lost frame is presented from the last buffer, then the client's next submit is
   refused.
2. **The zero frame is a fence that was advanced without the work.** The soft reset writes
   `gpu_fence` into the fence word and logs "submissions up to N count as done"
   (`adreno.c:5959-5963`); the full reset does the same with `*word = gpu_fence` (`:5838`). Apollo
   does the same, but 0184 added a separate "what had passed when the core was reset" value so a
   client can be told which of its submissions were lost (`0184`, patch lines 30-50, 165-190). We
   have `gpu_failed_after/upto` for the full-reset path only, and no recovery-done value; the soft
   reset sets neither.
3. **The original park is most likely one of our three submit extras, not a missing register.** The
   same phone, same GPU, with the reference's per-client CPU switch and **none** of
   `CP_SMMU_TABLE_UPDATE` per submit, post-IB `CACHE_INVALIDATE`, or per-kick TLBI, does 33,012
   switches with no fault (`xiongnemo/alioth`, `docs/alioth/status.md:72`). Our submit has all
   three (`adreno.c:5407,5528-5549,5581-5582,5622`). The prior `reference-gpu-plumbing.md` already
   ranked deleting the post-IB invalidate second; this survey adds that the per-kick TLBI is also
   absent from every mature A650 tree (alioth, munch, rui) and that the reference's space switch is
   CPU-only.

## 3. Ranked **untried** concrete changes

Each item gives the reference, the exact site in ours, and the smallest experiment. "Untried"
means: not in the measured configurations listed in §4, or tried only in a combination that also
contained one of the extras above.

### U1. Do not refuse a client's space after a **no-fault** park (cheapest, do this first)

- Ours: `gpu_core_restart()` sets `gpu_failed_space = blamed` whenever `release` is true
  (`adreno.c:5833-5837`); `hakios_gpu_recover()` passes the blamed space (`:6036,6048`); the user
  client turns that into `kIOReturnNotResponding` for every later submit (`gpu.cpp:2031-2034,
  2066-2068`).
- Reference tension: alioth does the same (`hakios.adreno.c:4915-4919`) because it assumes a client
  shader hung the core. Apollo 0184 refined the *reporting* to "only if it had work after the last
  submission that had passed when the core was reset" (`0184`, lines 30-50, 165-190). Neither
  reference has our exact situation: a no-fault park caused by the driver's own submit path.
- Change: in `hakios_gpu_recover()`, if `CP_HW_FAULT == 0 && CP_INTERRUPT_STATUS == 0`, call
  `gpu_core_restart(true, done, gpu_fence, NULL)` or clear `gpu_failed_space`/`gpu_failed_any` after
  a successful reset. Keep the blame for a real fault. Add `gpu_blame=0` as a boot-arg A/B.
- Smallest experiment: boot the current line, run `gl_test` twice; the second run must not print
  `kIOReturnNotResponding` / a client refusal after `THE GPU IS BACK`. If the app survives, U1 is
  the post-reset block.

### U2. Boot the reference per-client path **exactly**: CPU switch, no per-submit table update, no post-IB invalidate, no per-kick TLBI

- Reference: alioth's `gpu_spaces` default 1 (`hakios.adreno.c:4175`), `space_switch()` =
  wait-last-fence + CPU `space_load()` (`:4251-4271`), submit with no table update / no post-IB
  invalidate / no per-kick TLBI (`:4761-4783`); status 33,012 switches, none refused
  (`docs/alioth/status.md:72`). Munch's submit is the same (`drivers/gpu/hakios.adreno.c:5020-5033`).
  Rui's A650 does CPU table switching with no per-submit TLBI (`NativeAdrenoSubmit.cpp:506-511`).
- Ours: table update every submit (`adreno.c:5407,5528-5549`), post-IB `CACHE_INVALIDATE`
  (`:5581-5582`), `hakios_gpu_tlb_invalidate(gpu_space_now)` before every kick (`:5622`).
- Change: delete the two post-IB lines and the per-kick TLBI; boot `gpu_spaces=1
  gpu_table_update=0` (the CPU switch path already waits for the last fence at `:4417-4437`).
- Smallest experiment: one boot, two `gl_test` runs. If the first still parks at ~448 dwords,
  restore the deletions one at a time; the first one that changes the offset names the culprit.
  This is the most likely cure for the **original** park.

### U3. Give every client space a unique ASID, and invalidate the **incoming** ASID before writing TTBR0

- Reference: `rui12366B/UniXNU-gts7xlwifi` `NativeAdrenoGpuContext.cpp:118-125` (ASID 16..65535;
  "a second client on SM8250 hung reusing the first one's ASID and IOVAs"); `NativeAdrenoSubmit.cpp:
  154-159` (`vm->invalidateAsid()` **then** `write_table_`); comment "no translation of the incoming
  ASID may survive from an earlier table that carried it." Adreno650 also allocates a real ASID per
  VM (`NativeAdrenoGpuContext.cpp:108-112` in our earlier clone).
- Ours: all spaces copy `core_space.context` (= 0) at `adreno.c:4372`; `space_load()` writes TTBR0
  then `TLBIASID 0` (`:4399-4408`); the ring update's word 1 uses the same context (`:5534`);
  `hakios_gpu_unmap_in()` TLBIs `s->context`, i.e. 0 (`:4658`).
- Change: add `uint32_t asid` to `struct gpu_space`, allocate 16..65535 round-robin in
  `hakios_gpu_space_new()`, use it in `space_load`/`unmap_in`/`gpu_tlb_invalidate` and in word 1 of
  `CP_SMMU_TABLE_UPDATE` (and `ring_switch`). Invalidate the **new** ASID before TTBR0, not after.
- Smallest experiment: one client then a second client in one boot; watch for the same park and
  for the `space switch ... TTBR0` line showing two different ASIDs.

### U4. Do not replay the guilty IB; drop it and replay only later jobs (and make the watchdog replay, not release)

- Reference: FFT `alioth-ring` `NativeAdrenoSubmit.cpp:670-690`: the replay starts at `hung+1`,
  the guilty job is released, and the comment says "A job whose IB the GPU already stopped on is
  not replayed: it is what hung the ring, and replaying it hangs the ring again. fix51 read
  hangs=169 restarts=169 with the fence climbing 173..175 in 176 s." Apollo's watchdog does not
  replay at all; it recovers and lets the next frame be new work (`0174`, `:26-80`).
- Ours: `gpu_park_retry()` re-emits the **same** `sub->address/words` at `adreno.c:6235` and waits
  1 s; `hakios_gpu_watchdog()` soft-resets with release and loses the queue (`:6014`).
- Change: on a no-fault park, mark the parked fence failed and advance the fence to it; do not
  re-submit the same IB. Let the client's next (new) submission draw. For the watchdog, call the
  retry/drop path before the release-all reset. Keep `gpu_retried_fence` to avoid loops.
- Smallest experiment: `gl_test` that parks; after the reset, the next `gl_test` submission (new
  IB) must draw. Compare with today's "the retry parked too".

### U5. Quarantine a space the CP has ever been switched to; never `bzero` and recycle it

- Reference: alioth keeps the space "for good" when it cannot prove the CP left
  (`hakios.adreno.c:4324,4332`); Adreno650's `forgetVm()` waits all jobs and puts the default table
  back before release (`NativeAdrenoSubmit.cpp:164-180`). Our own comment says exactly why this
  matters: "a client's tables must not be cleared and handed to the next client while the CP still
  names them ... The second submission of a boot then never reached its fence"
  (`adreno.c:4493-4504`).
- Ours: `hakios_gpu_space_free()` calls `ring_core_space_return()` only if `gSpaceReturn` is on,
  but `gSpaceReturn` defaults **0** (`adreno.c:3954`); `ring_core_space_return()` returns true
  immediately when it is 0 (`:4514`), and `space_free` goes on to `bzero` every table
  (`:4604-4606`). With `gpu_table_update=1` the CP has a private copy of those tables, so the
  `bzero` is not safe.
- Change: add `bool cp_used` set after any `CP_SMMU_TABLE_UPDATE`/space load; in `space_free`, if
  `cp_used`, print once and return without zeroing (a few 4 KiB pages per client per boot). Or
  boot `gpu_space_return=1` as the existing, cheaper A/B.
- Smallest experiment: `gpu_space_return=1` with the current line; if the first submit regresses,
  use the `cp_used` quarantine instead. Two clients in one boot.

### U6. Retest the **full** NO_UPDATE + RPTR-shadow pair (address programmed before the bit is cleared)

- Reference: FFT `NativeAdrenoRing.cpp:361-380` (NO_UPDATE off + `CP_RB_RPTR_ADDR` to the fence
  page, shadow read), commit `70771a7`: "Submit failures 2480 -> 0"; mainline `a6xx_gpu.c:1452-1456`
  chooses NO_UPDATE by `hw_apriv`.
- Ours: `cp_rptr_shadow_enable()` already programs `CP_RB_RPTR_ADDR = CORE_SCRATCH_ADDRESS + 0x50`
  then writes `CP_RB_CNTL` (`adreno.c:3924-...`, called at `:3211`), but the knob defaults off
  (`:3882`). The old step-20 fault was with the bit cleared and no address (`NOTES.md:284-289`).
- Change: boot `gpu_rptr_shadow=1` on the current tree; no code change. If step 20 faults again,
  the address is not mapped in the step-20 space and the order is still wrong.
- Smallest experiment: one boot; look for no `status 0x80000402, address 0` at step 20 and two
  `gl_test` fences. **Contradictory evidence:** rui keeps NO_UPDATE **on** for A6xx without APRIV
  (`NativeAdrenoRing.cpp:454-462`), so this may be a no-op for us; do it after U1/U2.

### U7. Scan client IBs for `CP_WAIT_FOR_IDLE` (0x70268000) and NOP it

- Reference: FFT `NativeAdrenoVm.cpp:560-585` (`dropWaitForIdle`), `NativeAdrenoSubmit.cpp:302-315`;
  commit `f11a231`: a 52-byte self-test IB with `CP_WAIT_FOR_IDLE` first times out in both rounds,
  the same IB without it passes; the client IB carried one at word 4.
- Ours: `gpu_exact` appends `CP_WAIT_FOR_IDLE` **after** the IBs in the ring (`adreno.c:5572-5574`),
  but we never inspect the client's IB words. A fixed-offset park at 448/904 dwords is exactly
  where such a packet would sit.
- Change: add one loud line that scans the first 4 KiB of each client IB for `0x70268000` and
  reports the offset; if found, rewrite to `0x70108000` (CP_NOP) and clean the buffer before submit.
- Smallest experiment: diagnostic only, one boot; if the scan says "none", close this lead.

### U8. Warm boot: port munch's `stale_stop()` clock probe and AHB-fence clear

- Reference: `Akhdaa/hakios-xiaomi-munch` `drivers/gpu/hakios.adreno.c:3341-3359`: probe
  `GPUCC_CX_GMU_CBCR` and `GPUCC_DEBUG_AHB`, write `GMU_AHB_FENCE_STATUS_CLR` (0x9314) = 7 and
  `GMU_AO_AHB_FENCE_CTRL` (0x9310) = 0 before `GMU_CM3_SYSRESET`; if the clocks are dead, collapse
  CX without touching GMU/SMMU MMIO.
- Ours: `stale_stop()` (`adreno.c:3432`) has no clock probe and no AHB status clear (the macros
  exist at `:976`, used only in the full reset `:5802`).
- Change: add the probe/clear, gated by a boot arg. This targets the cold-good/warm-black half; it
  does not explain the in-boot park.
- Smallest experiment: one warm `fastboot boot` over a previous session; the log names whether CX
  clocks were dead before the reset.

### U9. Halt SQE + VBIF and TLBI cb0 before the in-place soft reset, then a fenced no-op

- Reference: pixel3 `xnu/patches/0151-blueline-gpu-irq-dcvs.patch:20-27` ("SQE and VBIF halt, RBBM
  soft reset, hw_init, SQE/RB registers, ME_INIT, CP_SET_SECURE_MODE 0, 2D setup, cb0 TLBI, fenced
  no-op"); rui's `gpuRestart` does a GBIF drain before `RBBM_SW_RESET_CMD`
  (`T970-GPU-FAULT-FREEZE.md`, "gpuRestart").
- Ours: `gpu_soft_reset_inplace()` does `CP_SQE_CNTL=0` then RBBM reset (`adreno.c:5912-5918`),
  no GBIF/VBIF halt, no cb0 TLBI, no no-op validation.
- Change: add `GBIF_HALT` (client|arb) and `CP_SQE_CNTL=0` before the RBBM reset; after
  `CP_ME_INIT` do a cb0 `TLBIALL`/ASID invalidate and submit a fenced CP_NOP before declaring
  success.
- Smallest experiment: one boot with the existing soft-reset trigger (`gpu_test_hang=...` or a
  natural park); the first frame after `THE GPU IS BACK (in place)` must draw.

### U10. Tell clients which submissions were lost instead of silently marking them done

- Reference: Apollo 0184 (`xnu/patches/0184-apollo-turnip-submit-says-why.patch`, lines 30-50,
  165-190): `sweet_gpu_done_at_reset` records what had really passed; a client whose last
  submission is after it gets a fault; one whose work was already done does not.
- Ours: soft reset writes `gpu_fence` and says "count as done" (`adreno.c:5959-5963`); the full
  reset sets `gpu_failed_after/upto` (`:5834-5837`) but the user client has no per-reset
  "done-at-reset" value.
- Change: record `done_at_reset` before advancing the fence, and make `WAIT_FENCE` return a
  defined error for fences in the lost range (or expose a recovery counter in `GET_PARAM`). This
  is userland-visible and should follow U1; otherwise a client that ignores the error still blocks.
- Smallest experiment: after a forced park, the log names the lost fence range and the client's next
  wait returns an error instead of success-with-zeros.

## 4. Already measured; do not re-suggest as new

- Shared space with **no** table update: `CP int 0x1` at 256 dwords (`NOTES.md:36-39`).
- Per-client space with **no** in-ring table update: wedge at ~448 dwords, `0xe51005`
  (`NOTES.md:39`, `PORT-NOTES.md:591-597`).
- Per-client + `CP_SMMU_TABLE_UPDATE` per submit: works **once**; later submissions park
  (`NOTES.md:24-35`).
- `NO_UPDATE` cleared globally: SMMU fault `0x80000402` at step 20, address 0
  (`NOTES.md:284-289`); the full address+bit pair is U6.
- AHB-fence / WPTR retry: no drops (measured; not in the repos as a cure).
- Chunked IBs at 256 dwords: still parks, at `rem 1480` or `rem 0` (`PORT-NOTES.md:864-882`).
- Reset-and-retry **the same IB**: sometimes draws, often "the retry parked too"
  (`PORT-NOTES.md:812-834`); FFT's measurement says this is the wrong shape (U4).
- Full GMU/GX reset: recovers, loses submissions and blames the space (`NOTES.md:2893-2898`);
  U1 targets the blame, U4 the loss.

## 5. Sources (all read-only)

- `https://github.com/xiongnemo/hakios-alioth`, branch `alioth` @ `2b09d77`; GPU driver
  `devices/redmi-k40/overlays/xnu/files/bsd/dev/hakios.adreno.c`; `docs/alioth/status.md`;
  commits `467d116`, `da84898`, `d0598ac`, `fd979a6`, `a0810e2`, `78a91a4`.
- `https://github.com/Akhdaa/hakios-xiaomi-munch`, `main` @ `9144f00`, `metal` @ `4d8ff86`;
  `drivers/gpu/hakios.adreno.c`.
- `https://github.com/FFT-infra/Adreno650`, branch `alioth-ring` @ `70771a7`; commits `619a5ba`,
  `70771a7`, `f11a231`, `1855949`, `393fa53`, `56be99c`; `NativeAdrenoRing.cpp`,
  `NativeAdrenoSubmit.cpp`, `NativeAdrenoVm.cpp`, `NativeAdrenoPublish.cpp`.
- `https://github.com/EmirCakir7/ios-apollo`, `main` @ `7ed024a`; `NOTES.md`;
  `xnu/patches/0163-apollo-gpu-hang-recovery.patch`, `0174-apollo-gpu-watchdog.patch`,
  `0184-apollo-turnip-submit-says-why.patch`.
- `https://github.com/andyleenz/pixel3-ios`, `develop` @ `8e46984`;
  `xnu/patches/0151-blueline-gpu-irq-dcvs.patch`, `0153-blueline-gpu-uapi.patch`.
- `https://github.com/xiongnemo/ios-gpu-check`, `main` @ `7c73b33` (application only).
- `https://github.com/UniXNU/AdrenoMetal`, `main` @ `bfb49d4` (A740).
- `https://github.com/rui12366B/UniXNU-gts7xlwifi`, `main` @ `88b34f9`; `drivers/Adreno650/`
  (`NativeAdrenoSubmit.cpp`, `NativeAdrenoRing.cpp`, `NativeAdrenoGpuContext.cpp`,
  `NativeAdrenoMemory.cpp`, `NativeAdrenoCpu.cpp`, `T970-GPU-FAULT-FREEZE.md`).
- `https://github.com/oosexgang/hakios-metal`, `main` @ `d36f329`; `README.md`.
- `https://github.com/coreycusick/ios-guacamole`, `ios16` @ `29e3cf3`, `ios27` @ `95b9a34`;
  `docs/guacamole.md`.
- `https://github.com/jesvi-eulah/Jesvi-iOS`, `main` @ `1b184e5` (Exynos).
- `https://github.com/FFT-infra/UniXNU-alioth`, `main` @ `8540a26`;
  `docs/evidence/2026-11-07-no-zap-metal-publishes-ib2-hangs.md`.
- `https://github.com/908468180/hakios-alioth`, `common` @ `62e09f8`, `alioth` @ `c63524c`;
  `drivers/iokit/BoardGPU.cpp`, commit `d502c6c`.
- `https://hackios.appaiproxy.com/api/forks?limit=500&offset=0` (621 rows; no `0xe51005`, no
  second-submit park claim); registry only.
- Linux mainline `drivers/gpu/drm/msm/adreno/a6xx_gpu.c` as quoted by the repos above:
  `a6xx_set_pagetable` context early return, `a6xx_hw_init` NO_UPDATE/APRIV, `a6xx_get_rptr`.

## 6. Summary

1. **U1, stop refusing the client's space on a no-fault reset.** A 3-line change in
   `hakios_gpu_recover()`/`gpu_core_restart()` (`adreno.c:5833-5837,6048`); the client currently
   gets `kIOReturnNotResponding` for the rest of the boot (`gpu.cpp:2031-2034`). This is the best
   explanation of "GPU is back, frames are zero, app blocks".
2. **U2, boot the reference per-client path exactly.** CPU `space_switch` only, no per-submit
   `CP_SMMU_TABLE_UPDATE`, no post-IB `CACHE_INVALIDATE`, no per-kick TLBI (`adreno.c:5407,
   5528-5582,5622` vs alioth `:4175,4251-4271,4761-4783`). Same phone, 33,012 switches, no fault.
3. **U3, unique ASID per space + invalidate before TTBR0.** `adreno.c:4372,4399-4408,5534` uses
   ASID 0 for every client; rui's A650 uses 16..65535 and invalidates the incoming ASID
   (`NativeAdrenoGpuContext.cpp:118-125`, `NativeAdrenoSubmit.cpp:154-159`).

**Single cheapest experiment:** U1. Gate the post-reset blame on
`CP_HW_FAULT != 0 || CP_INTERRUPT_STATUS != 0` (or add `gpu_blame=0`), boot the current
`gpu_spaces=1 gpu_table_update=1` line, run `gl_test` twice, and check that the second run is not
refused after `THE GPU IS BACK`.
