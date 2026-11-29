# Reference GPU plumbing: `xiongnemo/hakios-alioth` @ `alioth` (`35bd9fa`) vs ours

Read-only clone at `/tmp/opencode/ref-plumbing` (commit `35bd9fa`, 2026-11-30 01:44 +1100).
Paths below are relative to the repo root; `ref/…` is the reference, `our/…` is
`hakios-port/kernel/…` in this tree. Quotes are verbatim; **inferred** marks a conclusion of mine
that is not written in either source. No device, CI or flashing was used.

Files compared:
`devices/redmi-k40/overlays/xnu/files/bsd/dev/hakios.adreno.c` (5410 lines),
`devices/redmi-k40/overlays/xnu/files/iokit/Kernel/hakios.gpu.cpp` (1888 lines),
`devices/redmi-k40/overlays/userland/src/eagl.c`, `tools/mesa/hakios-drm/hakios.drm.c`.
Our `hakios.adreno.c` is a superset of the reference's functions (no function is missing); the
differences are inside functions plus our experiments (`gpu_table_update`, `gpu_rptr_shadow`,
`gpu_ib_chunks`, `gpu_space_return`, `gpu_wc`, post-IB invalidate).

## The two direct answers

**1. Do they treat a fence-0 submission as done? Yes at the primitive, no at the API.**

`hakios_gpu_done(0)` is true (`ref/…/hakios.adreno.c:4429-4434`:
`return (int32_t)(*word - fence) >= 0;` with the word 0 at boot), and `WAIT_FENCE 0` is accepted and
returns at once (`ref/…/hakios.gpu.cpp:1817-1824` only refuses `fence > hakios_gpu_last()`). But no
real submission ever carries 0: the counter skips it (`adreno.c:4752-4753`, `if (++gpu_fence == 0)
gpu_fence = 1;`) and a refused submission returns 0, which the ioctl turns into an error
(`hakios.gpu.cpp:1688`, `ret = request->fence != 0 ? kIOReturnSuccess : kIOReturnTimeout;`). Crucially
their **CPU_PREP does not wait on the buffer's own fence**; it waits on the last fence handed out
(`hakios.gpu.cpp:1801-1802`, `if (!gpuWait(hakios_gpu_last(), patience))`). Ours waits on
`b->fence` (`our/iokit/Kernel/hakios.gpu.cpp:2691`, comment "[0] never submitted, therefore done"),
so an unsubmitted BO is reported done in 0 µs — the closest thing in either tree to the observed
"glFinish/glReadPixels in 0 ms, then zeros".

**2. What they do on a cold boot that we might be skipping: they never trust the GPU's state.**

Step 4 finds CX already on and calls `stale_stop()` before anything else
(`adreno.c:598-611`): "an earlier kernel left the GPU block running; stopping it first", then
`stale_stop()` (`adreno.c:3365-3393`) resets the GMU's CM3, switches GX off, puts the RPMh channel
asleep, clears all SMMU stream matches and `CB_SCTLR` for every context, and collapses CX. If CX is
off but GX still powered they refuse the GPU outright (`adreno.c:630-641`,
"THE 3D CORE HAS POWER ALREADY … not usable until the phone is restarted"). Every start then
re-writes `CP_SQE_INSTR_BASE`, `CP_RB_BASE`, `CP_RB_CNTL`, all RBBM/UCHE/GBIF registers, reloads the GMU
firmware (step 14), re-authenticates the zap (19), starts the CP (`CP_SQE_CNTL=1`) and re-sends
`CP_ME_INIT` (20) and `CP_SET_SECURE_MODE 0` (21) — including after a sleep, where `gpu_wake_core()`
re-runs steps 14-17, 20, 21 and resets `ring_at = ring_sent = 0` (`adreno.c:3940-3943`).
Our port has this code verbatim (`our/bsd/dev/hakios.adreno.c:591-618`, `3395`, `4041`), so the
question is not "what are we missing" but "which branch does our warm boot take" — see change 6.

## Reference vs ours

| Topic | Reference (file:line, quote) | Ours (file:line) | Verdict |
|---|---|---|---|
| Ring control | `adreno.c:2722` `#define CP_RB_CNTL_VALUE (12u \| 2u << 8 \| 1u << 27) /* … do not copy the read position to memory */` — bit 27 (NO_UPDATE) **set** | `adreno.c:2736` identical | same |
| RPTR address | never written: `CP_RB_RPTR_ADDR` does not occur in the file | `adreno.c:2699` defines it; `3875-3902` writes it only with `gpu_rptr_shadow=1` (default 0, `3845`) | same by default; ours adds an opt-in |
| Reading RPTR | register: `adreno.c:2812` `taken = rd(gpu.base + CP_RB_RPTR);`, `4742` room check | `adreno.c:3864` `return rd(gpu.base + CP_RB_RPTR);` (via `cp_rptr()`) | same |
| RPTR seed / wake | no shadow; on wake `ring_at = ring_sent = 0` and the CP is restarted from `CP_RB_BASE`/`CP_RB_CNTL` in the same wake (`adreno.c:3936-3943`), so the register is 0 again | `adreno.c:4041` + `step_core_start()` | same |
| Fence word | one scratch word `GPU_FENCE_AT 0x40` (`adreno.c:3784`), monotonic seqno, written by `CP_EVENT_WRITE CACHE_FLUSH_TS` (`4777-4782`) | same (`our` 3832, `5521-5526`) | same |
| Fence done | flush+invalidate 4 bytes then sign compare: `adreno.c:4429-4434` `to_memory(word,4); return (int32_t)(*word - fence) >= 0;` | `4667-4672` identical | same |
| Fence 0 handed out | never (`4752-4753`); refused submit → `kIOReturnTimeout` (`gpu.cpp:1688`) | same (`5380-5382`, `.cpp:2448`) | same |
| CPU_PREP target | `hakios_gpu_last()` — the newest submission (`gpu.cpp:1801-1802`) | `b->fence` — the buffer's, 0 = done (`our .cpp:2691`) | **differs** |
| Wait expiry | `gpuWait` breaks at the deadline **or** `gGPUReported` (`gpu.cpp:353-355`), then reports once (`429-432`) | deadline only (`our .cpp:634-636`, `gGPUReported` removed) | **differs** |
| Per-submit order | `ring_time(0)`, INVALIDATE_DEPTH, INVALIDATE_COLOR, N×IB, WFI, `ring_time(1)`, `CP_SCRATCH_REG2`, CACHE_FLUSH_TS\|IRQ (`adreno.c:4761-4783`) | same + `CACHE_INVALIDATE` after the IBs (`our 5506-5507`) + fence clean + TLBI before the kick (`5546-5547`) | **differs (ours adds 2 things)** |
| Protected mode / table update in the ring | none in the default path; only `ring_switch()` under `gpu_ring_switch=1`, "OFF by default, not yet run on the phone" (`adreno.c:3010`, `4288-4310`) | `gpu_table_update=1` emits `5f/1/0, 53/4, EVENT/1/49, 5f/1/1` per submit; default 0 (`our 5453-5473`) | same by default |
| IB splitting | never: one `CP_INDIRECT_BUFFER(3)` per command buffer, `wanted = 26 + 4 * count` (`adreno.c:4739`, `4766-4771`) | `gpu_ib_chunks=1` cuts at PM4 boundaries into ≤256-dword chunks (`our .cpp:2265-2285`) | **differs (ours only)** |
| Spaces | per-client **on by default**: `adreno.c:4175` `uint32_t value = 1;`; switch on the CPU with the core idle: `space_switch()` waits for `hakios_gpu_done(gpu_fence)` 500 ms then `space_load()` = `space_commit`, TTBR0, TLBIASID (`4258-4270`, `4229-4240`) | `gpu_spaces` default **0** (`our 4277-4296`), i.e. one shared space; TLBI before every kick instead | **differs** |
| Host BO cache | write-combined by default: `gpu.cpp:1163` `kIOMapWriteCombineCache`; GPU PTEs are uncached (`PTE_CORE` has no `PTE_CACHED`, `adreno.c:2677`, `1247`); only `gpu_cached=1` BOs are cleaned per submit (`1195-1196`, `1524-1527`) | same default (`our .cpp:223`, `1759`, `gpu_wc=0` opt-out); ours cleans **every** live BO per submit (`cleanForSubmit`, `our .cpp:1372`, `2264`) | differs only when `gpu_wc=0` |
| Cache maintenance primitives | `dc civac` per 64 B + `dsb sy` (`adreno.c:1287-1293`); `dc ivac` + `dsb` before reading GPU-written memory (`4417-4425`) | identical (`our 4630-4650`) | same |
| Cold/warm start | `stale_stop()` at step 4 (`adreno.c:598-611`, `3365-3393`); orderly end runs `gpu_block_stop()` (`3637-3680`), `adreno_dirty=1` simulates a panic (`4017-4024`) | identical text (`our 591-618`, `3395-3423`, `4118`) | same code; branch not verified on a warm boot |

### Per-submission ring, side by side

```
ref adreno.c:4761                        our adreno.c:5475
ring_time(fence, 0)                      ring_time(fence, 0)
CP_EVENT_WRITE(1) INVALIDATE_DEPTH       CP_EVENT_WRITE(1) INVALIDATE_DEPTH
CP_EVENT_WRITE(1) INVALIDATE_COLOR       CP_EVENT_WRITE(1) INVALIDATE_COLOR
for i<count: CP_INDIRECT_BUFFER(3)+3w    for i<count: CP_INDIRECT_BUFFER(3)+3w   (chunked if gpu_ib_chunks=1)
CP_WAIT_FOR_IDLE(0)   [gpu_exact]        CP_WAIT_FOR_IDLE(0)   [gpu_exact]
                                         CP_EVENT_WRITE(1) CACHE_INVALIDATE       <- ours only
ring_time(fence, 1)                      ring_time(fence, 1)
CP_SCRATCH_REG2 = fence                  CP_SCRATCH_REG2 = fence
CP_EVENT_WRITE(4) FLUSH_TS|IRQ           CP_EVENT_WRITE(4) FLUSH_TS|IRQ
  scratch+0x40, 0, fence                   scratch+0x40, 0, fence
ring_send()                              to_memory(fence); TLBI(space); ring_send()  <- ours only
```

The reference's submit has no `CP_SET_PROTECTED_MODE`, no table update, no split, no extra event,
and no cache op of its own; everything before the fence is the ring write plus `CP_RB_WPTR`
(`adreno.c:2797`), exactly as `ring_send()` does.

## Ranked changes (≤6)

**1. CPU_PREP must wait for the newest fence, not `b->fence`.**
Site: `hakios-port/kernel/iokit/Kernel/hakios.gpu.cpp:2691` — replace `waitFence = b->fence;`
with `waitFence = hakios_gpu_last();` (keep the comment about another client's hang only for the
WAIT_FENCE path). Evidence on a boot: the loud line `HakiosGPU: loud: wait for fence 0, at most …`
and `fence 0 DONE after 0 us (waited no)` disappear; a readback of a BO no submit named now waits for
the last submission and either returns after it or says `fence N NOT DONE`. This is the reference's
line 1802 verbatim and cannot lengthen any wait that already worked.

**2. Delete the post-IB `CP_EVENT_WRITE CACHE_INVALIDATE`.** Site:
`hakios-port/kernel/bsd/dev/hakios.adreno.c:5500-5507`. Evidence: the loud `preamble` dump no longer
shows `46/1/00000031` between the last `CP_INDIRECT_BUFFER` and `46/4/…`; if the parked IB still
stops at the same dword, the invalidate is proven irrelevant instead of suspected. It was added
2026-11-29 on a hunch and is not in the reference (its only `CACHE_INVALIDATE` is the one inside
`ring_switch()`, `adreno.c:4282-4304`, which is off by default). **Inferred:** an UCHE invalidate between the draws
and their completion on every submission is the kind of state change that can make a submission
behave differently from the identical one that completed.

**3. Restore the reference's fast-fail after a report.** Site:
`hakios-port/kernel/iokit/Kernel/hakios.gpu.cpp:634` — `if (mach_absolute_time() - began >= patience
|| gGPUReported)`. Evidence: after the first `HakiosGPU: no answer`, the next stalled fence returns in
microseconds instead of the `NOT DONE after 2.1e6 us` line we measure per submission today, so one
parked frame costs one report and Mesa retries immediately rather than every client burning 2 s.
Reference: `gpu.cpp:353-355` with the comment "a GPU that has stopped answering is not waited for again".

**4. Boot the reference's proven space configuration.** Not a code change: use
`gpu_spaces=1 gpu_table_update=0` (CPU-side `space_switch`, TTBR0 + TLBI with the core idle) instead
of the shared default plus the per-submit table update. Site if a default change is wanted:
`our/bsd/dev/hakios.adreno.c:4287` (`uint32_t value = 0;` → `1`, and drop the refusal at `4291-4295`).
Evidence: `adreno: loud: submit in …: a different space: switch before the ring` followed by
`space switch … SMMU TTBR0 0x… -> 0x…`, and **no** `preamble: TABLE_UPDATE 5f/1/0, 53/4/…` line;
the first submission in a fresh space should drain `CP_IB1 … rem` to 0, where today (section 18/21)
it stops at 448 or 256 dwords. Reference: `adreno.c:4175`, `4258-4270`.

**5. Stop the chunk experiment.** Site: `hakios-port/kernel/iokit/Kernel/hakios.gpu.cpp:2265`
(the `gpu_ib_chunks` branch; the tunable is at `225`). Evidence: the line
`submission N: M chunk(s) of <=256 dwords` disappears and `submission N begins … 1 IBs` names the
client's full dword count (1736 in our logs) instead of `1 chunk(s)` of 64. The reference never splits
(`adreno.c:4766-4771`), and our own section 26 already saw the *first* chunk park, so this removes a
variable rather than promising a fix.

**6. Make step 4 say which cold/warm branch it took, and treat "CX stays on" as a failure.**
Site: `hakios-port/kernel/bsd/dev/hakios.adreno.c:598-611` (and `3395`): log the GX/CX bits and
`stale_stop()`'s result, and do not `return true` when `stale_stop()` leaves CX on (the reference does,
line 607-610, but then the SMMU contexts and GMU are not guaranteed down). Evidence: a warm
`fastboot boot` shows `CX is on already … stopping it first` and then `CX is on` (cold path) on a
good boot; a black boot shows either the first line missing (the block was already down but GX was
not — the next check then refuses) or `CX stays on`. This is the only place the reference distinguishes
a cold start from a warm one; there is no other cold-boot register write we lack.

## What this does and does not say

* The reference's repeated submissions work **without** the NO_UPDATE/RPTR-shadow trick: it keeps
  bit 27 set, never programs `CP_RB_RPTR_ADDR`, and reads the register. Our `gpu_rptr_shadow=1` path
  (`3875-3902`) is a second, unproven mechanism; if it is used it must program address+seed and clear
  the bit together at every CP start, which is exactly what it does — but the reference gives no
  support for it and it changes the boot probe (step 20) as we measured.
* The reference does **not** emit `CP_SET_PROTECTED_MODE` in the client submit. Its per-client
  isolation is the CPU-side switch with the core idle (`space_switch` waits for the last fence).
  Any in-ring table update is our own experiment (`gpu_table_update`), and the reference's own
  ring-switch path is marked "not run on the phone yet".
* **Inferred:** because our functions are the reference's plus extras, a park that the reference does
  not have is most likely produced by one of the extras (changes 2, 4, 5) or by the wait/readback
  plumbing reporting the wrong thing (changes 1, 3), not by a missing register write. The reference's
  answer to "warm boot differs" is only `stale_stop()`; there is no GMU/zap/`CP_ME_INIT` step in it
  that our step list lacks.
