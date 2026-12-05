# Repeated submissions on A650: what the tracked projects hit, and how they fixed it

Status: **research only**, 2026-11-29. Sources were cloned read-only into `/tmp/opencode/rr`
(no device, no CI). Every claim below is pinned to a branch and a commit; quotes are verbatim
(whitespace collapsed). Where a conclusion is mine and not in the source it says **inferred**.

Our symptom, for reference: per-client SMMU space + `CP_SMMU_TABLE_UPDATE` (5f/1/0,
53/4/ttbr/asid, EVENT/1/49, 5f/1/1) + TLBI before the kick. First client submission of a boot
often draws a correct 1080x2400 frame; later submissions stall with `CP int 0`, both waits hit
their ~2.1 s cap and the fence word never moves. Sometimes the first frame is a white corner or
zeros. See `hakios-port-gpu2/PORT-NOTES.md` sections 18-21 for our own readings.

## 1. Verdict table

| Project (branch @ commit) | Hit our symptom? | Evidence | Their fix |
| --- | --- | --- | --- |
| **FFT-infra/Adreno650**, `alioth-ring` @ `70771a7` | **Yes, two variants, measured on A650** | "every submission after the first returned kIOReturnBusy: [gpu wptr] writes=6, CP_RB_RPTR stuck at 0x68" and "Sending the SRAM wait every time is what parked the first self-test round … tgt1 read deadbeef deadbeef deadbeef while round two read all three markers" (`git show 70771a7`) | (1) `CP_RB_CNTL.NO_UPDATE` **off** + read the RPTR shadow; (2) the `set_pagetable` entry **only when the context changes**, never per submit. Measured: "Submit failures 2480 -> 0" |
| **xiongnemo/hakios-alioth**, `alioth` @ `367a1f6` | **No** for the default path (Metal at 60 fps); the in-ring switch path is untested | `docs/alioth/boot-args.md:73`: `gpu_ring_switch=1` … "not run on the phone yet; do not use it" | Serialise: `space_switch()` waits for the **last fence** (500 ms) and switches TTBR0 from the CPU with the core idle; the in-ring variant (`ring_switch()`) starts with `CP_WAIT_FOR_IDLE` and only runs **when the space changes** |
| **oosexgang/hakios-metal**, `main` @ `d36f329` | **Unknown** (documents the hang, not repeats) | `README.md:267`: "a dispatch the GPU never finishes is found by the wait's timeout alone (no fault register was set in any hang measured)"; "the hang on purpose reset in 2.1 s and the fill after it landed" | Timeout-only hang detection + full GPU reset (`gpu_recover=1`), then retry; no table-lifetime story |
| **coreycusick/ios-guacamole**, `ios16` @ `29e3cf3` | **No** — repeated submits work | `docs/guacamole.md:117-118`: "2 submissions (245 + 68 words)" … "SUBMIT fence 2 … second run same iova, fence 3" | Not applicable; but fixed the fence-coherence bug: "the zeroed fence/scratch were never flushed before the submit and the poll did not invalidate the fence page (cached stale 0)" (`:501-503`) |
| **FFT-infra/UniXNU-alioth**, `main` @ `8540a26` | **Yes for "first client IB hangs"**, root cause different (mapping/secure state) | `docs/evidence/2026-11-07-no-zap-metal-publishes-ib2-hangs.md:56`: "ib1 100027000+3f4 ib2 10002c000+0 … fsr400"; `:78-82`: the IB2 address "falls in a 16 MiB unmapped region" | Map the GMEM/sysmem range in the client's tables; keep the zap (secure exit). Its history note (`:80`) says the same "first client IB hangs" shape was fixed instead by "`native_adreno_wc_enabled=0` (clean cache before every submit) and `RingNoUpdate`/`fence_[0]` shadow read" |
| **aTechGeekDev/ios-apollo**, `main` @ `ad66fdc` | **No** — avoids per-client spaces | `userland/metal/SWEET.md:46`: "It shares the GPU with backboardd's GL bridge (one SMMU context for every client)" | Deliberately one shared SMMU context; no `CP_SMMU_TABLE_UPDATE` in the tree |
| **NWylynko/ios-flame**, `main` @ `745c434` | **Unknown** — planned only | `METAL-NEXT.md:152`: "Later: per-process page tables (CP_SMMU_TABLE_UPDATE, as msm does) for isolation" | Not implemented |
| **UniXNU/AdrenoMetal**, `main` @ `1f75f38` | **No** — different chip | `README.md:29`: "fault-free SMMU/GPU execution … validated on `sheng` (Adreno 740)" | A740/Turnip path; nothing transferable to A650 table lifetime |
| **hackios.appaiproxy.com** registry | **No claim found** | `/api/forks?limit=2000` (457 KB) has 0 occurrences of "repeated", "subsequent", "works once", "ttbr" | — |

Only one project reproduced our exact shape **on the same part** (`0x06050002`, A650) and fixed
it: FFT-infra/Adreno650's `alioth-ring` branch. The other "yes" (UniXNU-alioth) is the same
observable (first client IB fetched, never retires, `fsr 400` = format bits only, no fault) with a
different cause.

## 2. Answers to the six questions

**Q1 — "first works, later hang".** Yes: Adreno650's commit message is the closest measurement we
have ("every submission after the first returned kIOReturnBusy", "parked the first self-test
round"). UniXNU-alioth's `offered 1 done 0` is the same observable on the first IB. hakios-metal
confirms the diagnostic constraint: no fault bit, only the timeout.

**Q2 — space lifetime.** Alioth is the model we already copied, and it is conservative:
`space_free()` waits for `space->last_fence` (500 ms) before `bzero` and only then pushes the
tables on the spare list; if the wait fails it keeps the space **for good**
(`devices/redmi-k40/.../hakios.adreno.c:4316-4341`: "a client is gone while the core has its
submission %u still to do: its space stays"). Adreno650 does the equivalent with refcounted jobs:
`destroyVm()` unmaps every handle, `invalidateAsid()`, `detach()`, then `tables_.release()`
(`NativeAdrenoGpuContext.cpp:168-186`), and `forgetVm()` waits `waitAll(2.0 s)` and puts the
default table back **before** that (`NativeAdrenoSubmit.cpp:147-159`). **Neither frees a table the
CP may still name.** Neither zeroes and recycles a table that was ever installed, either: Adreno650
gives each VM its own ASID (16..65535, `NativeAdrenoGpuContext.cpp:108-112`), alioth gives every
space ASID 0 and relies on the idle wait.

**Q3 — table update every submit?** **No project re-emits it per submission.** Mainline returns
immediately when the context is unchanged: `if (ctx->seqno == ring->cur_ctx_seqno) return;`
(`a6xx_gpu.c:244-245`). Adreno650 reproduces exactly that condition (`NativeAdrenoRing.cpp:209-217`:
"`reset` is reset_pending_, which useContext() raises when the context actually changes, so it is
exactly mainline's condition"), and its A7XX path sends `CP_SMMU_TABLE_UPDATE` only inside the
`table` branch. Alioth's `ring_switch()` is called only when `to != gpu_space_now`. Only the
**protected-mode pair and the two CCU invalidates** go out on every submit (`70771a7`), plus
`CP_EVENT_WRITE CACHE_INVALIDATE` in our tree.

**Q4 — fence scheme for repeats.** Same scratch word, **monotonic seqno, never cleared**, one
`CP_EVENT_WRITE CACHE_FLUSH_TS|IRQ` per submission: mainline writes `CP_SCRATCH(2)=seqno` then the
event with `submit->seqno` (`a6xx_gpu.c:425-437`); alioth does the same with a wrap at 0
(`:4752-4785`); Adreno650's `emitFence()` writes `seqno` to `fence_iova+4` and waits with
`completed` (`NativeAdrenoRing.cpp:294-312`). Guards: guacamole's stale-zero bug (flush the zeroed
page before submit, invalidate on poll); Adreno650's `restart(completed)` advances the fence past
the hung submission rather than zeroing it.

**Q5 — warm-up / first-submit special case.** Yes, and it is the opposite of "send more": the
**first** submission after boot/context switch carries the full `a6xx_set_pagetable` entry
(`CP_SET_PROTECTED_MODE 0`, `RBBM_PERFCTR_SRAM_INIT_CMD`, table update, `CACHE_INVALIDATE`,
`CP_WAIT_REG_MEM` on `RBBM_PERFCTR_SRAM_INIT_STATUS`, `CP_SET_PROTECTED_MODE 1`), and later ones
carry none of it (`a6xx_gpu.c:277-357`; Adreno650 `619a5ba`, then `70771a7`). Adreno650 measured
that sending that entry (specifically the SRAM wait) **every** time parks the first submission.

**Q6 — boot-to-boot variance of the first draw.** Three documented sources, all first-submit:
(a) the SRAM-init wait ordering above; (b) a write-combined target BO whose zero fill never reached
memory — "the GPU had been handed that zero fill", first round read `0 0 0 0` (`70771a7`);
(c) the CP left in secure state when the zap is skipped — first client IB hangs with `fsr 400`
(UniXNU-alioth `2026-11-07-secure-exit-is-required.md`). Alioth tried a post-map UCHE invalidate and
rejected it ("Flutter Check still black 1 in 8 -- not it", `hakios_gpu_mapped_in`).

## 3. Ranked fixes for our driver

Exact files: `hakios-port/kernel/bsd/dev/hakios.adreno.c` (`adreno.c`),
`hakios-port/kernel/iokit/Kernel/hakios.gpu.cpp` (`gpu.cpp`). Line numbers are this tree.

### R1 — Quarantine a space the CP has been on; never bzero and recycle it (try this first)
Evidence: alioth keeps the space "for good" when it cannot prove the CP left; Adreno650 only
releases after `invalidateAsid`+`detach` with refcounted jobs. Ours is the only tree that
`bzero`s a table the CP may still name (`PORT-NOTES.md` §21). Change:

```c
/* struct gpu_space, adreno.c:1297 */
bool cp_used;              /* a CP_SMMU_TABLE_UPDATE has named this root */

/* space_load(), adreno.c:4263, and after the update block at :4974 */
space->cp_used = true;

/* hakios_gpu_space_free(), adreno.c:4455, before the bzero loop */
if (space->cp_used) {
    printf("adreno: gpu: a space the CP has been switched to is kept, not recycled (%u tables)\n",
        space->table_count);
    return;                /* ~3-5 pages; never hand them to another space */
}
```
This makes `ring_core_space_return()` unnecessary for the free path (keep it behind
`gpu_space_return=1` only). Cost: a few 4 KiB pages per client per boot; on 12 GB that is noise.
Test: two `gl_test` runs in one boot, second must complete.

### R2 — Emit `CP_SMMU_TABLE_UPDATE` only when the space changes, and idle the CP first
Evidence: mainline `a6xx_gpu.c:244-245`; Adreno650 `70771a7` ("the CP entry only on a table
switch"); alioth `ring_switch()` begins with `CP_WAIT_FOR_IDLE` (`:4291`). Ours emits it on every
client submission (`adreno.c:4934`, `:4974`). Change:

```c
static struct gpu_space *cp_space;      /* what the last TABLE_UPDATE named */

updates = gTableUpdate && gpu_spaces_on() && gpu_space_now != cp_space;
...
if (updates) {
    ring_command(CP_WAIT_FOR_IDLE, 0);  /* +1 word in `wanted` */
    /* existing 5f/1/0, 53/4/..., EVENT/1/49, 5f/1/1 block */
    cp_space = gpu_space_now;
}
```
`ring_core_space_return()` must set `cp_space = NULL`. This alone removes the redundant UCHE
invalidate in the middle of a client's frame, which is a plausible HLSQ/SP wedge mechanism
(**inferred**: no project states that a same-table repeat is harmful, but none does it).

### R3 — Clear `CP_RB_CNTL.NO_UPDATE` (bit 27) and read the RPTR shadow
Evidence: Adreno650 measured on `0x06050002` that with bit 27 set the shadow "stayed 0, the ring
always looked full, and every submission after the first returned kIOReturnBusy"; UniXNU-alioth's
history names the same `RingNoUpdate`/`fence_[0]` change. Our `CP_RB_CNTL_VALUE` has `1u << 27`
(`adreno.c:2732`) and we never program `CP_RB_RPTR_ADDR`; we read the `CP_RB_RPTR` register
(`:4937`, `:5067`). Mainline reads the shadow on `hw_apriv` parts (`a6xx_gpu.c:2403-2404`).
Change: `#define CP_RB_CNTL_VALUE (12u | 2u << 8)`, program `CP_RB_RPTR_ADDR` (0x0804/0x0805) to
`CORE_SCRATCH_ADDRESS + 0x08`, and use that word for room/kick. Keep it A/B-able
(`gpu_no_update=1` restores today's value). **Evidence is mixed**: alioth runs with bit 27 set and
reads the register and works, so this may be a no-op for us.

### R4 — Give each client space its own ASID
Adreno650 allocates a real ASID per VM (16..65535) and invalidates that ASID; alioth and we use
ASID 0 for every space (`space->context`). Recycled tables plus a shared ASID is exactly how a
stale translation can survive. Add `uint32_t asid;` next to `context` (`adreno.c:1299`), allocate
round-robin in `hakios_gpu_space_new()`, put it in word 1 of the update and in the TTBR0 tag
(`:4235`), and use it in `SMMU_CB_TLBIASID`. Keep `context` (0) for the register offset.

### R5 — Fence: keep what we have; add one check
Already correct: one scratch word, monotonic `gpu_fence`, `CACHE_FLUSH_TS|IRQ`, no clearing,
`(int32_t)(*word - fence) >= 0`, and `block_new()` flushes the zero fill before use (`:1447`), so
guacamole's cached-stale-zero bug cannot happen here. One thing to verify in the log: after
`hakios_gpu_recover()` sets `*word = gpu_fence`, the next `to_memory()` must not write back a stale
dirty line. No change proposed; cite guacamole `:501-503` as the regression test.

### R6 — One-time full `set_pagetable` entry (experimental, after R1/R2)
Only for the first table install of a boot (`cp_space == NULL`): add mainline's
`CP_SET_PROTECTED_MODE 0`, TYPE4 write `RBBM_PERFCTR_SRAM_INIT_CMD = 1` (0x050e), the existing
`CACHE_INVALIDATE`, `CP_SET_PROTECTED_MODE 1`, then `CP_WAIT_REG_MEM` on 0x050f bit 0
(`a6xx_gpu.c:277-357`). **Never** on later submissions — that is the measured first-submit park.
Risk: unknown on our core; keep behind `gpu_first_entry=1`.

## 4. What is thin, or inferred

- No project says "the second **submission of the same client** stalls". Adreno650 says every
  submission after the first failed, but via a ring-full refusal (`kIOReturnBusy`), not a fence
  timeout. Our fence-timeout variant is closest to UniXNU-alioth's `offered 1 done 0` (different
  cause) and hakios-metal's timeout-only hang.
- R1 is safe regardless of mechanism; R2 is **inferred** from mainline + the absence of any
  per-submit update in three mature trees. R3 has contradictory evidence (alioth works with the
  bit set). R4 is an improvement, not a proven fix.
- The claim that our `ring_core_space_return()` broke the first submission because the ring is not
  mapped in the destination tables is **not verified**; `hakios_gpu_space_new()` does map
  `core_ring`/`core_sqe`/`core_scratch`/`core_target` into every space (`adreno.c:4225`), so the
  more likely explanation is that the CP was already wedged and the 500 ms wait expired.

## 5. Sources

- `https://github.com/FFT-infra/Adreno650` branch `alioth-ring`, commits `70771a7`, `619a5ba`,
  `823f6be`; files `NativeAdrenoRing.cpp`, `NativeAdrenoRing.h`, `NativeAdrenoSubmit.cpp`,
  `NativeAdrenoGpuContext.cpp`, `NativeAdrenoPublish.cpp`.
- `https://github.com/xiongnemo/hakios-alioth` branch `alioth` @ `367a1f6`,
  `devices/redmi-k40/overlays/xnu/files/bsd/dev/hakios.adreno.c`, `docs/alioth/boot-args.md`.
- `https://github.com/oosexgang/hakios-metal` @ `d36f329`, `README.md`.
- `https://github.com/coreycusick/ios-guacamole` branch `ios16` @ `29e3cf3`, `docs/guacamole.md`.
- `https://github.com/FFT-infra/UniXNU-alioth` @ `8540a26`, `docs/evidence/2026-11-07-*.md`.
- `https://github.com/aTechGeekDev/ios-apollo` @ `ad66fdc`, `userland/metal/SWEET.md`.
- `https://github.com/NWylynko/ios-flame` @ `745c434`, `METAL-NEXT.md`.
- `https://github.com/UniXNU/AdrenoMetal` @ `1f75f38`, `README.md`.
- Linux mainline `drivers/gpu/drm/msm/adreno/a6xx_gpu.c` (read 2026-11-29):
  `a6xx_set_pagetable` `:233-357`, `a6xx_submit` fence `:425-437`, `a6xx_hw_init`
  `:1452-1456`, `a6xx_get_rptr` `:2398-2414`.
