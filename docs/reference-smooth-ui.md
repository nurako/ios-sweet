# Smooth GPU-composited UI on iOS 16+: who has it, and what fixed "works once, then parks"

Status: **research only**, 2026-11-30. Live sources read with `webfetch`/`curl`/`gh`; read-only clones
were not needed. No device, build, CI or flashing. Quotes are verbatim (whitespace collapsed).
**Inferred** marks my conclusion where a source does not state it. Our prior readings are
`docs/reference-repeated-submits.md`, `docs/reference-gpu-plumbing.md`, `docs/guacamole-ios16-metal.md`.

## The two direct answers

**Who has a smooth GPU UI working today?** `xiongnemo/hakios-alioth` — the *same* SoC/GPU as ours
(SM8250 / Adreno 650, iOS 16.5): its compositor and apps draw with Mesa/freedreno through our kind
of `EAGLContext` on `backboardd`, the panel runs at 120 Hz, and it publishes measurements, not a
marketing claim: "Scrolling with a finger down | about 75 % of frames at the 120 Hz pace, the rest
about 16 ms", "Compositor CPU time per frame | about 3.1 ms", games "60.6 / 60.6 / 62 frames a
second", "6 clients, 33 012 switches in 25 minutes, none refused, no SMMU fault"
(`docs/alioth/status.md`). Also `coreycusick/ios-guacamole` (A640, iOS 16.7.16: swipes "25 -> 37-44
fps", games ~60 fps), `NWylynko/ios-flame` (A640, iOS 16.7.16: full Metal UI tour screenshot, "about
20-26 fps"), `rui12366B/UniXNU-gts7xlwifi` (A650, iPadOS 17.7.11: "AdrenoMetal ... compositing the
whole UI"), `UniXNU/UniXNU-sheng` (A740, iPadOS/iOS 17/26/27: render server composites the system UI).
Registry-side social claims (evidence D): `andyleenz/pixel3-ios` "GPU UI near 60 fps" (A630),
`DenialOfGravity/ios-redfin` "native Metal, 90 Hz UI" (A620), `danstronics/ios-s9plus-exynos`
"smoothest iOS 16.5 ... GPU". Those videos are mostly **GLES/EAGL or Turnip/Metal on other GPUs**;
the closest same-chip, sustained, measured result is alioth's.

**Did any hit "first submission works, later ones park", and what fixed it?** Yes, on our exact chip
id `0x06050002`. FFT-infra/Adreno650 `alioth-ring` commit `70771a7`
(https://github.com/FFT-infra/Adreno650/commit/70771a71795d7e1a78afdb82badd7943adb0a3a0):
> "With the bit set the shadow stayed 0, the ring always looked full, and every submission after the
> first returned kIOReturnBusy: [gpu wptr] issues=6, CP_RB_RPTR stuck at 0x68"
> "Sending the SRAM wait every time is what parked the first self-test round in fix123: tgt1 read
> deadbeef deadbeef deadbeef while round two read all three markers."
> "Submit failures 2480 -> 0, wptr writes 6 -> 636 ... publish per submission 29227 us -> 1443 us."

Fix, verbatim from that commit: `CP_RB_CNTL.NO_UPDATE` **off** (`unsigned noUpdate = 0;` — the A650
has `ADRENO_QUIRK_HAS_HW_APRIV`) + CP writes the RPTR shadow at `CP_RB_RPTR_ADDR` which `readRptr()`
reads; `emitA6xxPrologue(at, bool reset, end)` sends the full `a6xx_set_pagetable` entry (protected
mode, TYPE4 `RBBM_PERFCTR_SRAM_INIT_CMD`, UCHE invalidate, `CP_WAIT_REG_MEM` on SRAM status) **only
when the context actually changes** (`reset_pending_`), otherwise only the two CCU invalidates;
and one cache clean at BO **allocation** even when write-combined (fix126: "read it back as 0 0 0
0, and the GPU had been handed the zero fill still sitting in the CPU's cache"). Mainline's gate is
`if (ctx->seqno == ring->cur_ctx_seqno) return;` (`a6xx_gpu.c:244-245`). A second, exact twin of our
CPU_PREP symptom is guacamole `ios16` fix `0122` (`docs/guacamole.md`, "First run (gl1)"):
> "the zeroed fence/scratch were never flushed before the submit and the poll did not invalidate the
> fence page (cached stale 0); ... 0122 fixes both."

Neither alioth nor guacamole resets the GPU per frame; both reset only on a detected hang.

## Comparison table

| Project | GPU path | Reliability claim (video/issue/doc) | How they start and keep the GPU | Repeated submissions | Verdict for us |
| --- | --- | --- | --- | --- | --- |
| **xiongnemo/hakios-alioth** (`alioth`, A650, iOS 16.5) | **EAGL/GLES** on Mesa/freedreno for `backboardd` + apps; Metal for installed apps only | Measured: 120 Hz panel, 75 % of scroll frames at TE, 3.1 ms compositor, 60.6/60.6/62 fps games, 33,012 space switches/25 min, no SMMU fault; "A GPU hang ... Detected and recovered (`gpu_recover=1`, the daily default)" (README, `docs/alioth/status.md`) | Full re-init each start (GMU firmware, zap, `CP_SQE_CNTL`, `CP_ME_INIT`, `CP_SET_SECURE_MODE 0`). Warm boot: step 4 "CX is on already: an earlier kernel left the GPU block running; stopping it first" → `stale_stop()`; if GX still powered, "not usable until the phone is restarted". GPU stays powered across session (lowest speed at screen-off, not sleeping) | Per-client space, **CPU-side** `space_switch()` after waiting for the last fence with the core idle; in-ring `CP_SMMU_TABLE_UPDATE` (`gpu_ring_switch=1`) "not run on the phone yet; do not use it" (`boot-args.md`) | Strongest same-chip proof. Copy its start/switch path and hang recovery; abandon our in-ring per-submit switch |
| **FFT-infra/Adreno650** `alioth-ring` (A650, `0x06050002`) | NativeAdreno KMD over a6xx PM4 (Metal through AdrenoMetal) | Commit `70771a7`: "nine clients connected with no refusal", 2480 → 0 submit failures; FFT/UniXNU-alioth records "desktop and wallpaper", `GPUROW24 METAL ok`, 8 clients | Full KMD init; NO_UPDATE off on HW-APRIV part; RPTR shadow at `CP_RB_RPTR_ADDR`; clean WC BO at allocation; hang/restart work in the branch | **Yes, hit it** — "every submission after the first returned kIOReturnBusy"; fixed by shadow RPTR + prologue only on context switch | Closest fix to our symptom on our chip; highest-value diff |
| **FFT-infra/UniXNU-alioth** (A650, iPadOS 17.7.11) | AdrenoMetal → metal2vulkan → Turnip, A650 KMD | `docs/evidence/2026-11-07-secure-exit-is-required.md`: "第一笔 IB 挂住，`offered 1 done 0`" without zap; with `zap=1` "offered 59 done 59"; 9 askers/5 devices, desktop confirmed | Requires complete zap load + secure exit; CP left secure hangs the first client IB (`fsr 400`, no fault bit); "rotation can reset the SoC" in sibling t970 | "First client IB hangs" is the same observable; cause = inherited secure state, not table lifetime | Verify our zap/auth path on every warm start; do not assume CP state is clean |
| **rui12366B/UniXNU-gts7xlwifi** (SM8250-AB/A650, iPadOS 17.7.11) | AdrenoMetal whole-UI compositing | README: "Adreno 650 kernel driver + AdrenoMetal ... compositing the whole UI"; "GPU 加速合成 ... 出错后可自动恢复"; known issue: "UI rotation can reset the SoC (being bisected)", portrait held by default | Native UFS, persistent Data; addon-provided GPU userland; auto-recover on GPU error | Rotation (a warm-state change) resets the SoC; held portrait rather than fixed | Sustained UI exists on A650, but warm-state transitions still fragile |
| **coreycusick/ios-guacamole** (`ios16`, A640, iOS 16.7.16) | GLES CoreAnimation in `backboardd` (Mesa 25.0.7); SweetMetal2 for listed apps | `docs/guacamole.md`: "CoreAnimation in backboardd on the GPU ... at 60 Hz"; "2 submissions (245 + 68 words)"; "SUBMIT fence 2 ... second run same iova, fence 3"; swipes 25 → 37-44 fps | GPU stages 60 s after boot, full init/zap; GPU 585 MHz, 55-82 % busy; recovery patch 0238 for a stuck shader; swap held until GPU's last fence (0145) | Fence 2 and fence 3 both complete. Fixed stale-zero fence with `0122` (flush zeroed fence/scratch, invalidate on poll) | Our CPU_PREP/fence twin; our `block_new()` already flushes, keep it as a regression test |
| **NWylynko/ios-flame** (A640, iOS 16.7.16) | Metal via metal2vulkan + Turnip; backboardd, SpringBoard, apps | README screenshot of full UI tour, "Swiping home screens runs at about 20-26 fps"; "Every reset lands back in fastboot" | `fastboot boot`, shim → XNU; `sweetmtl=2`; GPU root in `userdata` | Per-process page tables are a "Later" item (`METAL-NEXT.md:152`): "Later: per-process page tables (CP_SMMU_TABLE_UPDATE ...)" | Closest OS/ABI match, one generation older GPU; no A650 evidence |
| **oosexgang/hakios-metal** / `aTechGeekDev/ios-apollo` (A650, Mi 10T) | Direct Metal→PM4 on `HakiosGPU`/`SweetGPU`, no Mesa; probe, not a compositor | README: "`gpu_recover=1` is not optional: a dispatch the GPU never finishes is found by the wait's timeout alone (no fault register was set in any hang measured) ... the hang on purpose reset in 2.1 s and the fill after it landed"; apollo `SWEET.md:46`: "shares the GPU with backboardd's GL bridge (one SMMU context for every client)" | Probe waits for GPU; kept on with `sweetgpukeep=1`; one shared SMMU context | 40 command buffers in order, 200 draws in one command buffer pass; hang → full reset, then retry | Recovery design to copy; shared context sidesteps our per-client switch problem (**inferred**) |
| **UniXNU/UniXNU-sheng + AdrenoMetal** (A740, iPadOS 17/26/27) | Native Metal render server composes system UI | README: "fault-free SMMU/GPU execution ... validated on `sheng` (Adreno 740)"; registry: "render server composites the system UI through the Adreno 740" | Full UniXNU stack, Metal plug-in published to `backboardd` | Different chip/ABI; no A650 repeated-submit data | Proof the class works, not transferable to a6xx gen3 ring |
| Registry GPU claims (evidence C/D) | Mixed: A630/A620/A710 GLES or Metal, MediaTek Mali | Pixel 3 "GPU UI near 60 fps"; Pixel 5 "native Metal, 90 Hz UI"; S9 Exynos "smoothest ... GPU"; A22 5G "Mali ... about 43-52 fps"; no repo gives a repeat-submit fix | Mostly `ios-sweet` forks, `fastboot boot` or flash | No technical write-up at all | Evidence for the user's videos, not a source of fixes |

Registry audit: `/api/forks?limit=2000` (457,661 bytes, 500 rows returned) has 84 GPU-adjacent rows
but **no** occurrence of "repeated", "subsequent", "works once", "fence never" or "CP parked" in any
`best_result`. The site's "18 with Metal" and "63 GPU accelerated" counters disagree; use per-row
sources only (`docs/hackios-port-registry.md:20`).

## Five concrete actions, ranked by evidence

1. **Emit the CP set-pagetable/SMMU prologue only when the context changes.** Site:
   `hakios-port/kernel/bsd/dev/hakios.adreno.c:4934` and `:4974` (`CP_SMMU_TABLE_UPDATE` block
   `5f/1/0, 53/4/ttbr/asid, EVENT/1/49, 5f/1/1`) plus the TLBI before the kick at `:5546-5547`.
   Add a `cp_space` shadow and gate on `gpu_space_now != cp_space`; start with `CP_WAIT_FOR_IDLE`,
   as alioth's `ring_switch()` does (`hakios.adreno.c:4291`). Evidence: FFT `70771a7` "Sending the
   SRAM wait every time is what parked the first self-test round"; mainline `a6xx_gpu.c:244-245`.
2. **Clear `CP_RB_CNTL.NO_UPDATE` (bit 27) on this HW-APRIV part and read the RPTR shadow.**
   Site: `CP_RB_CNTL_VALUE` in `hakios.adreno.c` (bit 27 set; see `reference-gpu-plumbing.md:51`);
   program `CP_RB_RPTR_ADDR` 0x0804/0x0805 to `CORE_SCRATCH_ADDRESS + 0x08` (our opt-in path at
   `adreno.c:3875-3902`, default 0 at `:3845`) and use that word for room/kick (`:4742` equivalent).
   Evidence: FFT measured on `0x06050002` — shadow stayed 0, ring looked full, "every submission
   after the first returned kIOReturnBusy". Caveat: alioth works with the bit set and reads the
   register, so keep an A/B boot-arg.
3. **Boot the proven switch configuration: `gpu_spaces=1 gpu_table_update=0`**, i.e. CPU-side
   `space_switch()` (wait last fence, core idle, TTBR0 + `SMMU_CB_TLBIASID`) instead of the in-ring
   update. Site: our `gpu_spaces` default 0 at `adreno.c:4287`; alioth `adreno.c:4175`, `:4258-4270`,
   and `docs/alioth/boot-args.md` "not run on the phone yet; do not use it". This is the exact path
   alioth measured 33,012 times without a refusal.
4. **Make step 4 report and enforce the cold/warm branch.** Site: `adreno.c:598-618` and
   `stale_stop()` at `:3395`: on "CX is on already", call `stale_stop()` (GMU CM3 reset, GX off,
   RPMh asleep, clear all SMMU stream matches and `CB_SCTLR`, collapse CX) and **do not continue**
   if CX/GX is still powered; log the bits. Evidence: alioth's "not usable until the phone is
   restarted" for GX-on, and FFT-alioth's `offered 1 done 0` when the CP inherits secure state.
5. **Add timeout-only hang recovery (`gpu_recover`-like) before any repeated-submit work.**
   Site: our `hakios_gpu_recover()` called from `hakios-port/kernel/iokit/Kernel/hakios.gpu.cpp`
   wait path (`:634`), and fence advancement after a reset. Evidence: hakios-metal "`gpu_recover=1`
   is not optional ... no fault register was set in any hang measured"; alioth "Detected and
   recovered"; guacamole 0238. Keep guacamole `0122` as the fence-coherence regression test.

## Confidence and thin spots

- **Measured on our chip, same failure:** action 1 and 2 (FFT `70771a7`). **Measured on our chip,
  sustained UI:** xiongnemo alioth (GLES, 120 Hz). Everything else is a different GPU or OS version.
- **Inferred:** that our per-submit in-ring table update is the *cause* (no source names our tree);
  that a shared SMMU context avoids the problem; that FFT's `kIOReturnBusy` ring-full refusal and our
  fence timeout share a mechanism. Both are hypotheses to A/B, not findings.
- No issue thread was found that says "the second submission parks" verbatim; the closest are FFT's
  commit message, FFT-alioth's `offered 1 done 0` evidence file, and guacamole's gl1/0122 story.
- Sources: `https://github.com/xiongnemo/hakios-alioth` (`alioth`: README, `docs/alioth/status.md`,
  `docs/alioth/boot-args.md`, `hakios.adreno.c`, issue #1); `https://github.com/FFT-infra/Adreno650`
  (`alioth-ring` @ `70771a7`, `619a5ba`); `https://github.com/FFT-infra/UniXNU-alioth`
  (`docs/evidence/2026-11-07-secure-exit-is-required.md`); `https://github.com/rui12366B/UniXNU-gts7xlwifi`;
  `https://github.com/coreycusick/ios-guacamole` (`ios16`, `docs/guacamole.md`);
  `https://github.com/NWylynko/ios-flame`; `https://github.com/oosexgang/hakios-metal`;
  `https://github.com/aTechGeekDev/ios-apollo` (`userland/metal/SWEET.md`);
  `https://github.com/UniXNU/UniXNU-sheng`; `https://hackios.appaiproxy.com/api/forks?limit=2000`.
