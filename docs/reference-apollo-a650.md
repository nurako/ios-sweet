# Reference: ios-apollo, QCA6390 / Adreno 650 (EmirCakir7/ios-apollo @ 9b58cc9)

Status: **research only**, 2026-12-04. Read-only clone at `/tmp/opencode/apollo-9b`; no device, CI,
flashing or repo file outside `docs/` was touched. Commit `9b58cc9f4504853a8ced19f0bacd7b17c19aab3c`
(`main`, 2026-11-09). `main` has since moved to `7ed024a` (later work); everything cited here is
the target commit. Licence: MIT (`LICENSE`); the HackiOS-derived files keep their own MIT notices.
Quotes are verbatim but shortened; **inferred** marks my conclusion, not the source's.

"Ours" is this worktree (`bf38b1f`, `0200-hakios-gpu` plus the AHB-fence kick retry). Paths are
from the repo root. The two drivers share ancestry: apollo says its kept-GPU code is "Ported from
HackiOS redwood_adreno.c" (`xnu/patches/0112-apollo-gpu-kept-service.patch:137-138`), and ours is
the hakios Adreno driver.

## Short answers

1. **UI: yes, GPU-composited, through an EAGL shim injected into backboardd.** `libsweet-ca.dylib`
   is inserted into `backboardd` (`sweetinject=...:backboardd`); its constructor waits for the
   `SweetGPU` service and `dlopen`s `libsweet-gl.dylib` (`userland/ca-bridge/sweet_ca.c:1-5,38,
   84-136`). That library is `eagl.c`, "an OpenGL ES implementation behind iOS's EAGLContext,
   inside the window server (backboardd) ... Mesa (libOSMesa.8.dylib) ... through the kernel's
   SweetGPU service" (`userland/ca-bridge/eagl.c:1-5`). CoreAnimation falls back to GLES when its
   Metal renderer is absent (`eagl.c:13-15`). Both paths exist at this commit, but the working
   compositor is the EAGL bridge: Metal/Turnip (`metal2`) was being brought up for `backboardd` and
   was intermittent (black screens), while the README says "Until then apps and games that need
   Metal do not run, and iOS draws through an OpenGL ES bridge" (`README.md:139`;
   `NOTES.md:240-251,312`).
   Evidence is measured, not a screenshot in the repo: "Adreno 650 runs Mesa (OpenGL ES 3.2,
   freedreno); iOS's CoreAnimation draws the whole UI on it through a bridge, blur and materials
   included" (`README.md:42`) and "25-55 fps (boot 90)" (`README.md:44`). The repo keeps no images;
   the photos referred to in `NOTES.md:300-303` are external.
2. **Kernel: apollo's own `sweet_gpu.c` + `SweetGPU.cpp`, one SMMU context, one ring, polled
   fence, hard reset on a hang.** It does **not** use per-client page tables and does **not** put
   `CP_SMMU_TABLE_UPDATE` in the ring: "one space for every client"
   (`xnu/patches/0112-apollo-gpu-kept-service.patch:224`), "PRIORITIES: one ring" (`:212-213`).
   Fences are a monotonic word written by `CP_EVENT_WRITE CACHE_FLUSH_TS` and polled from memory
   (`:316-322,343-388`); no completion interrupt is involved.
3. **They hit our no-fault submit-park on the same part, and their fix is a reset, not a root
   cause.** Boot 94: 1149 `submit failed: -60`, "'the ring stays full' -> gGPUStopped =
   true for good ... nothing recovered it" (`NOTES.md:527`). After xnu 0163, boot 110 hung eight
   times and recovered each time: "`the ring stays full` x8 ... each `RECOVERED the hung core
   (recovery N, 2 ms; smmu fsr was 0x400)` ... status 0xc00905 (0xe71da7 the last), cp fault 0,
   protect 0, int 0; ib1 with 0 words to go ... or 1809 / 1403 words to go" (`NOTES.md:406`).
   Our status is `0xe51005` (`NOTES.md:43`), so the masks differ, but the shape is the same:
   CP/HLSQ/SP/VPC/PC busy, no fault bit, no CP interrupt, fence word 0. They never name the cause:
   "the 3D core hung once (cause unknown: report lost)" (`NOTES.md:527`); the watchdog comment says
   "whether the GPU had hung is not known" (`xnu/patches/0174-apollo-gpu-watchdog.patch:27-29`).
4. **Wi-Fi: QCA6390 on PCIe0/MHI, Linux ath11k built into XNU.** `wifi/README.md:1-11,
   tools/mk-ath11k.sh:2-15`: Linux 7.0.14's `ath11k` is compiled unmodified as FreeBSD 15.1 kernel
   code against FreeBSD LinuxKPI plus `wifi/lx`, linked as one `ath11k.o`. The chip is enumerated on
   PCIe0 (`xnu/patches/0126-apollo-wifi-pcie-mhi.patch:209-244,430-436`), firmware is loaded over
   MHI with the WLFW QMI handshake (`xnu/patches/0127-apollo-wifi-wlfw-handshake.patch:18-26`),
   and steps 11/12 run the driver or leave it up as `en0` for `wifid`
   (`xnu/patches/0128-apollo-wifi-ath11k-en0.patch:25-28`). Firmware: `amss20.bin`, `m3.bin`,
   `regdb.bin`, board `bd_j3sgl.elf`, pulled read-only from the modem partition
   (`tools/pull-wifi-fw.sh:1-7`). Result: "scan, WPA2, saved networks, signal bars, on/off switch,
   internet in apps and Safari" (`README.md:38`). Our `0200` already declares the
   `hakios_lx_*`/`hakios_wifi_*` interface (`xnu/patches/0200-hakios-gpu.patch:7455-7475`) but has
   no transport or `ath11k.o`; the missing pieces are exactly apollo's `sweet_pcie.c`,
   `sweet_mhi.c`, `sweet_wifi.c`, `sweet_wlfw.c` and the `mk-ath11k.sh` build rule.

## Side by side

In the table, `0102`, `0112`, `0163`, `0174` mean the matching
`xnu/patches/01xx-apollo-*.patch`; `adreno.c` is our
`hakios-port/kernel/bsd/dev/hakios.adreno.c`, `hakios.gpu.cpp` our
`hakios-port/kernel/iokit/Kernel/hakios.gpu.cpp`.
| Topic | What apollo does (file:line) | What we do (file:line) | Verdict |
|---|---|---|---|
| UI compositor | EAGL shim in `backboardd`: `libsweet-ca` loads `libsweet-gl` (`userland/ca-bridge/sweet_ca.c:1-5,84-136`), which is `eagl.c` on Mesa/freedreno (`userland/ca-bridge/eagl.c:1-5,13-15`); `README.md:42` | Same HackiOS `eagl.c`: `hakios-port-userland/eagl/eagl.c:1-3`; injection/wiring is the open part (`hakios-port-userland/PORT-NOTES.md:197`) | Same design; apollo has the end-to-end proof (25-55 fps), ours has one composed frame |
| Kernel driver | `bsd/dev/sweet_gpu.c` + `iokit/Kernel/arm/SweetGPU.cpp`, HackiOS lineage (`0112:130-138`) | `hakios-port/kernel/bsd/dev/hakios.adreno.c` + `hakios.gpu.cpp`, `0200` | Same family; ours is a bigger fork with extra diagnostics |
| Ring control | `CP_RB_CNTL = (12u OR 2u<<8 OR 1u<<27)` — 32 KiB, 32-byte blocks, `NO_UPDATE` set, no `CP_RB_RPTR_ADDR` (`0102:61,69-72`) | Identical value (`adreno.c:2737`); optional shadow clears bit 27 and writes `CP_RB_RPTR_ADDR` (`adreno.c:3892-3911`) | Same by default; do not ship the shadow (change 5) |
| Reading RPTR | `gpu_rd(kept.gpu, GPU_CP_RB_RPTR)` for room and progress (`0112:353-354`) | `cp_rptr()` returns the register unless shadow is on (`adreno.c:3879-3888`) | Same by default |
| SMMU / space | One context, one TTBR0, all clients mapped into it: "one space for every client" (`0112:224`), `sweet_gpu_map()` maps into `core_space` (`0112:285-303`) | Shared space is the code default (`adreno.c:4278-4321`), but the documented boot line still sets `gpu_spaces=1 gpu_table_update=1` (`README.md:160,217`) | **Different on the phone**: we run the path apollo rejected; change 3 |
| Table update / ASID | None in the ring; `CP_SMMU_TABLE_UPDATE` never appears; one ASID 0 (`0102:69`) | Emitted only when both args are on (`adreno.c:5382,5477-5498`); `ring_switch()` also exists (`:4437-4459`) | Keep it off for the UI |
| Per-submit packet | Depth invalidate, colour invalidate, N×IB, `CP_SCRATCH_REG2`, `CACHE_FLUSH_TS`; no WFI, no post-IB invalidate (`0112:363-379`) | Same plus optional WFI, post-IB `CACHE_INVALIDATE` (`adreno.c:5530-5531`), `CP_REG_TO_MEM` timing, TLBI before kick (`:5571`) | Apollo's is minimal and works; ours adds state changes (change 4) |
| Fence / interrupt | One fence **per submission**, not per buffer; one queue, monotonic seqno, `CACHE_FLUSH_TS`, CPU polls and invalidates the line (`0112:316-322,343-388`); no completion IRQ | Same scratch word, but `CACHE_FLUSH_TS + CP_EVENT_IRQ` (`adreno.c:5545-5550`) and waits can sleep on the IRQ (`hakios.gpu.cpp:646-701`) | Different mechanism; apollo proves polling is enough |
| Hang detection | Watchdog thread on every start, 5 s default, independent of any wait (`0174:26-80`) | `hakios_gpu_stall()` only from waits ≥ 1 s (`hakios.gpu.cpp:710-712`); watchdog thread only with `gpu_recover=1` (`:986-997`) | **Gap**: short-wait clients never reach our detector; change 2 |
| Recovery / reset | In place, no power cycle: `CP_SQE_CNTL=0`, `RBBM_SW_RESET_CMD 0x43` 1/0, clear `SMMU_CB_FSR`, re-run step-19 core regs, `CP_SQE_CNTL=1`, `CP_ME_INIT` + `CP_SET_SECURE_MODE 0`, wait RPTR, move fence (`0163:87-122`) | Full GMU + GX power cycle: AHB fence clear, CM3 reset, GX off, RPMh sleep, then wake steps 14-17/20/21 (`adreno.c:5733-5773,6010`) | Ours is heavier; apollo's measured 2 ms, 8× on A650 (change 1) |
| Repeated submits | Explicitly supported; all clients share the persistent ring and fence (`0112:343-388`) | Also supported, but our second-submit park is exactly what `gpu_park_retry()` was added for (`adreno.c:5966-6036`) | Same ambition; apollo sidesteps the space switch |
| Warm boot / per-boot state | No documented `fastboot boot`-on-previous-session handling; each boot re-runs steps 1-22 and keeps the core only with `sweetgpukeep=1` (`0112:486-500`) | `stale_stop()` path and cold/warm branch (`adreno.c:591-618`); black after warm boot still open (`NOTES.md` boot log) | **No evidence from apollo**; do not copy a fix that is not there |
| Wi-Fi | QCA6390 PCIe0/MHI + in-kernel `ath11k.o` (`wifi/README.md:1-11`; `0126-0128`) | Interface only, no object (`0200:7455-7475`); `README.md:348` says not started | Copy the build + transport, not the GPU work |

## The park, in their words

`NOTES.md:406` is the closest measured match to our symptom: eight
consecutive hangs, each with **no CP fault and no CP interrupt**, IB1 either fully fetched ("0
words to go ... then waiting") or frozen mid-IB ("1809 / 1403 words to go"), recovered in 2 ms.
`NOTES.md:527` is the failure before recovery existed: "`submit failed: -60` ... 'the ring stays
full' -> `gGPUStopped = true` for good ... `CRASH backboardd`". Their commit `ebfe465` is titled
"xnu 0163: recover a hung GPU instead of stopping it for good"; `f209025` is "xnu 0174: GPU
watchdog (boot 115 froze in Settings with no hang report)". Neither commit claims a register-level
root cause.

**Inferred:** this is evidence for two things and against one. For: a no-fault A650 pipeline park
is real and survives a full core soft reset; and a 5 s watchdog is needed when clients wait in
short steps. Against: there is no magic `RBBM_STATUS`/WPTR/table-update fix in their tree — they
recover, they do not cure. Their warm-boot behaviour is undocumented, so our power-cycle/warm-boot
black screen remains ours to solve.

## Changes for us, ranked by evidence

1. **Try apollo's in-place soft reset before our GMU/GX power cycle.** In `gpu_park_retry()`
   (`adreno.c:6010`) call a new soft recovery first: `CP_SQE_CNTL=0`, `RBBM_SW_RESET_CMD` 0x0043
   1/0, clear `SMMU_CB_FSR`, repeat the step-20 register block (`adreno.c:3137-3192`),
   `CP_SQE_CNTL=1`, then `CP_ME_INIT` + `CP_SET_SECURE_MODE 0`, wait `CP_RB_RPTR`, advance the fence
   (`0163:87-122`). Evidence: measured 2 ms and eight consecutive successful recoveries on A650
   (`NOTES.md:406`), against our full GMU/GX restart at `adreno.c:5751-5773`. This is the only
   same-chip, measured recovery for the exact no-fault/IB1-stuck shape.
2. **Arm a 5 s watchdog unconditionally, not only with `gpu_recover=1`.** Start `gpuWatchWork` at
   service start (`hakios.gpu.cpp:986-997`) and watch `hakios_gpu_last()`/`hakios_gpu_done()` every
   500 ms, as `0174:26-80` does. Our detector only runs after a ≥ 1 s wait
   (`hakios.gpu.cpp:710-712`), so a client that polls in short steps can leave the core parked with
   no "no answer" line — exactly the boot-115 case `0174:27-29` describes. Apollo's watchdog makes
   recovery independent of any client's patience.
3. **Run the UI on apollo's space model: one shared SMMU context, no in-ring table update.**
   Remove `gpu_spaces=1 gpu_table_update=1` from the UI boot line (`README.md:160,217`;
   `NOTES.md:30`) and keep the already-shared default (`adreno.c:4278-4321`, `:5382`). Confirm no
   `preamble: TABLE_UPDATE` line under `adreno_loud`. Evidence: apollo's whole compositor runs
   this way (`0112:212-224,343-388`; `userland/metal/SWEET.md:46`) at 25-55 fps (`README.md:44`).
   Caveat: our own `NOTES.md:27` records a shared-space `CP int 0x1`; retest on the current build
   rather than trusting the old note.
4. **Drop the post-IB `CP_EVENT_WRITE CACHE_INVALIDATE` (and A/B the per-submit TLBI).** Remove
   `adreno.c:5530-5531`; try without `hakios_gpu_tlb_invalidate()` at `:5571`. Apollo's submit
   (`0112:363-379`) has no post-IB invalidate and no per-kick TLBI, and its UI is stable.
   **Inferred:** a UCHE invalidate issued while HLSQ/SP/VPC/PC are busy (our `0xe51005`) is the one
   engine-state change apollo never makes; our own `docs/reference-gpu-plumbing.md` already ranks
   this deletion second.
5. **Do not enable `gpu_rptr_shadow=1` for the client path.** Keep `CP_RB_CNTL` bit 27 set and read
   `CP_RB_RPTR` (`adreno.c:2737,3879-3888`); the shadow path clears `NO_UPDATE` and programs
   `CP_RB_RPTR_ADDR` (`:3892-3911`), and our own guard says clearing the bit without an address is
   "an SMMU write to IOVA 0" (`:5396-5400`). Apollo's proven configuration has bit 27 set and no
   `CP_RB_RPTR_ADDR` (`0102:61`; `0112:353-354`). This removes one unproven variable from the next
   boot rather than adding one.
