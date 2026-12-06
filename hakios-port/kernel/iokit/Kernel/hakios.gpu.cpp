/*
 * HakiosGPU: the phone's Adreno for programs to draw with.
 *
 * bsd/dev/hakios.adreno.c wakes the GPU and, with boot-arg adreno_keep=1, keeps it on and
 * starts this service. A program that opens it speaks the interface of Linux's msm DRM driver,
 * the one Mesa's freedreno knows: every request of that interface is a call of the user client
 * with the request's number as the selector and the request's structure passed in and back
 * (userland: tools/mesa/hakios-drm, which stands in for libdrm inside Mesa). What Linux does
 * with mmap() on the device is the client memory of the type that is the buffer's handle.
 *
 * What there is of the interface is what freedreno uses to draw: parameters, buffers (made,
 * told their address in the GPU's address space, mapped, given back), submission of command
 * buffers, and waiting for one to be done. A buffer is wired kernel memory entered into the 3D
 * core's SMMU context; it is zero when made, and write-combined: what the program writes goes to
 * memory, where the GPU reads it, and not into this processor's cache (as Linux maps them for
 * freedreno; boot-arg gpu_cached=1 makes them ordinary memory, pushed out of the cache whenever
 * the GPU is given something to do: see submit()).
 *
 * One request is not Linux's: a buffer that is the memory of an IOSurface (surfaceBuffer()), for
 * drawing into what the display shows and for reading pictures where other programs have drawn
 * them. Linux hands such memory around as file descriptors; here it has a name already. That
 * memory is ordinary, cached memory, which everybody else reads and writes as such.
 *
 * Not here yet: interrupts (waiting is asking again, twenty times a millisecond at first and less
 * often the longer it goes on: gpuWait()), more than one
 * program's worth of care (every client's buffers are in the one address space; a client that
 * goes takes its own away), recovery of a GPU that has stopped answering (it is reported, see
 * hakios_gpu_report(), and stays stopped), fences and buffers as file descriptors.
 */

#include <IOKit/IOLib.h>
#include <IOKit/IOLocks.h>
#include <IOKit/IOKitKeys.h>
#include <IOKit/IOPlatformExpert.h>
#include <IOKit/IOService.h>
#include <IOKit/IOUserClient.h>
#include <IOKit/IOBufferMemoryDescriptor.h>
#include <IOKit/IOSubMemoryDescriptor.h>
#include <kern/clock.h>
#include <kern/thread_call.h>
#include <mach/mach_time.h>
#include <mach/vm_param.h>
#include <sys/systm.h>

#include "MiniIOSurface.h"

extern "C" void hakios_tl(const char * format, ...) __printflike(1, 2);

extern "C" {
/* bsd/dev/hakios.adreno.c ("the GPU kept on"; declared in bsd/sys/hakios.input.h, which is not seen from here) */
bool hakios_gpu_ready(void);
bool hakios_gpu_parameter(uint32_t which, uint64_t * value);
uint64_t hakios_gpu_address(uint64_t size);
void hakios_gpu_address_free(uint64_t address, uint64_t size);
bool hakios_gpu_map(uint64_t address, uint64_t phys, bool read_only);
void hakios_gpu_mapped(void);
void hakios_gpu_unmap(uint64_t address, uint64_t size);
void hakios_gpu_to_memory(void * start, uint64_t size);
void hakios_gpu_from_memory(void * start, uint64_t size);
uint32_t hakios_gpu_submit(const uint64_t * addresses, const uint32_t * words, uint32_t count);
/* a client's own address space (boot-arg gpu_spaces=1; NULL: the shared one) */
void * hakios_gpu_space_new(void);
void hakios_gpu_space_free(void * space);
bool hakios_gpu_map_in(void * space, uint64_t address, uint64_t phys, bool read_only);
void hakios_gpu_mapped_in(void * space);
void hakios_gpu_unmap_in(void * space, uint64_t address, uint64_t size);
uint32_t hakios_gpu_submit_in(void * space, const uint64_t * addresses, const uint32_t * words, uint32_t count);
extern uint32_t gpu_log;
bool hakios_gpu_done(uint32_t fence);
/* (11-19) the 3D core's interrupt, boot-arg gpu_irq=1: whether the waits may sleep until it, on what, and its counts */
bool hakios_gpu_irq_ready(void);
uint64_t hakios_gpu_irq_last(void);
bool hakios_gpu_irq_raised(void);
void hakios_gpu_irq_late(uint32_t * n, uint64_t * sched, uint64_t * lock);
int hakios_gpu_irq_wait(uint32_t fence, uint64_t deadline, lck_mtx_t * held);
void hakios_gpu_irq_counts(uint64_t * arrived, uint64_t * empty);
uint32_t hakios_gpu_last(void);
uint32_t hakios_gpu_fence_word(void);
uint32_t hakios_gpu_space_context(void *space);
uint64_t hakios_gpu_space_root(void *space);
bool hakios_gpu_space_covers(void * space, uint64_t address, uint64_t size, uint64_t * missing);
uint32_t hakios_gpu_ring_rptr(void);
uint32_t hakios_gpu_ib_rem(void);
uint32_t hakios_gpu_roq_ib1(void);
uint64_t hakios_gpu_ib_base(void);
void hakios_gpu_state(const char * why, uint32_t fence);
void hakios_gpu_stall(uint32_t fence);
void hakios_gpu_ib_compare(uint32_t fence);
extern void hakios_gpu_status_dump(void);       /* bsd/dev/hakios.adreno.c: RBBM_STATUS1..3 at a stop */      /* the parked IB's bytes against the last one that completed */
void hakios_gpu_ring_snapshot(uint32_t *at, uint32_t *sent, uint32_t *rptr, uint32_t *wptr);
void hakios_gpu_ib_dump(const char *why);       /* defined below, called from bsd/dev/hakios.adreno.c */
void hakios_gpu_worked(uint64_t * microseconds, uint32_t * submissions, uint32_t by[7]);
void hakios_gpu_report(const char * why);
void hakios_gpu_stop(void);
int hakios_gpu_sleep(void);
bool hakios_gpu_wake(void);
bool hakios_gpu_hung(void);
bool hakios_gpu_recover(void);
bool hakios_gpu_watchdog(void);                 /* (5 s, ios-apollo 0174): the always-on park watchdog */
bool hakios_gpu_fence_failed(uint32_t fence);
bool hakios_gpu_space_faulted(void * space);
void hakios_gpu_test_hang(void);
extern volatile bool hakios_screen_off;         /* bsd/dev/hakios.cpufreq.c */

void HakiosGPUStart(void);
void HakiosGPUStop(void);
void hakios_gpu_screen(bool on);
void MiniIOMobileFramebufferShow(const uint8_t * pixels, uint32_t width, uint32_t height, uint32_t rowBytes,
    uint32_t flags);
}

/* Linux's include/uapi/drm/msm_drm.h and drm.h: the requests' numbers and structures. */
enum {
	kDrmGemClose            = 0x09,
	kMsmGetParam            = 0x40,
	kMsmSetParam            = 0x41,
	kMsmGemNew              = 0x42,
	kMsmGemInfo             = 0x43,
	kMsmGemCpuPrep          = 0x44,
	kMsmGemCpuFini          = 0x45,
	kMsmGemSubmit           = 0x46,
	kMsmWaitFence           = 0x47,
	kMsmGemMadvise          = 0x48,
	kMsmSubmitQueueNew      = 0x4a,
	kMsmSubmitQueueClose    = 0x4b,
	kMsmSubmitQueueQuery    = 0x4c,
	kHakiosSurface         = 0x7e,         /* ours: an IOSurface's memory as a buffer */
	kHakiosShow            = 0x7f,         /* ours: pixels of the caller's onto the panel, to see a test's result */
};

struct msm_timespec {
	int64_t seconds, nanoseconds;           /* of the clock that goes on while the machine sleeps */
};
struct msm_param {
	uint32_t pipe, param;
	uint64_t value;
	uint32_t len, pad;
};
struct msm_gem_new {
	uint64_t size;
	uint32_t flags, handle;
};
struct msm_gem_info {
	uint32_t handle, info;
	uint64_t value;
	uint32_t len, pad;
};
struct msm_gem_cpu_prep {
	uint32_t handle, op;
	struct msm_timespec timeout;
};
struct msm_gem_submit_cmd {
	uint32_t type, submit_idx, submit_offset, size, pad, nr_relocs;
	uint64_t relocs;
};
struct msm_gem_submit_bo {
	uint32_t flags, handle;
	uint64_t presumed;
};
struct msm_gem_submit {
	uint32_t flags, fence, nr_bos, nr_cmds;
	uint64_t bos, cmds;
	int32_t fence_fd;
	uint32_t queueid;
	uint64_t in_syncobjs, out_syncobjs;
	uint32_t nr_in_syncobjs, nr_out_syncobjs, syncobj_stride, pad;
};
struct msm_wait_fence {
	uint32_t fence, flags;
	struct msm_timespec timeout;
	uint32_t queueid;
};
struct msm_gem_madvise {
	uint32_t handle, madv, retained;
};
struct msm_submitqueue {
	uint32_t flags, prio, id;
};
struct msm_submitqueue_query {
	uint64_t data;
	uint32_t id, param, len, pad;
};
struct drm_gem_close {
	uint32_t handle, pad;
};
struct hakios_surface {
	uint32_t surface;                       /* the IOSurface's ID */
	uint32_t handle;                        /* kHakiosDescribe: no buffer is wanted; else, back: the buffer, */
	uint64_t size;                          /* how big it is, */
	uint32_t offset, rowBytes;              /* where the pixels start in it and how long a row of them is, */
	uint32_t width, height, pixelFormat, planes;    /* and what they are */
};
struct hakios_show {
	uint64_t pixels;
	uint32_t width, height, rowBytes, pad;
};

#define kHakiosDescribe        0xffffffffu

#define MSM_INFO_GET_OFFSET     0
#define MSM_INFO_GET_IOVA       1
#define MSM_INFO_SET_NAME       2
#define MSM_INFO_GET_FLAGS      5
#define MSM_BO_GPU_READONLY     0x00000002
#define MSM_PREP_NOSYNC         0x04
#define MSM_SUBMIT_CMD_BUF      1
#define MSM_SUBMIT_BO_WRITE     0x0002
#define MSM_SUBMIT_FENCE_FD_OUT 0x20000000

#define GPU_BUFFERS             8192            /* a client's, at most */
#define GPU_BUFFER_MAX          (256u << 20)
#define GPU_SUBMIT_CMDS         128
#define GPU_SUBMIT_BOS          8192
#define GPU_PATIENCE_MS         5000            /* for a buffer or a submission that somebody waits for without a limit */
#define GPU_CLIENT_PATIENCE_MS  2000            /* boot-arg adreno_loud=1 or not: a client-triggered wait never outlasts this */
#define GPU_MAP_BUDGET_MS       250             /* how long one buffer may take to enter into the GPU's address space */
#define GPU_ASK_AGAIN_US        50              /* while waiting for the core: how long between two looks at how far it is
	                                                 * (200 put idle frames on two peaks 220 us apart: 0.1 ms on average
	                                                 * of every frame's way to the flip, work/research/gpu-120hz.md) */
#define GPU_PUSH_AGAIN_MS       4               /* a surface is pushed out of the cache again for a submission this long after the last */

/* boot-arg adreno_loud=1: one line per user-client request and per fence wait/completion (the userland bring-up) */
static TUNABLE(uint32_t, gGPULoud, "adreno_loud", 0);
/* boot-arg gpu_wc=0: client buffers are not write-combined (the reference's native_adreno_wc_enabled=0) */
static TUNABLE(uint32_t, gGPUWC, "gpu_wc", 1);
/* boot-arg gpu_ib_chunks=1: a client IB is handed over as 1 KiB-sized CP_INDIRECT_BUFFER chunks (the chunk experiment) */
static TUNABLE(uint32_t, gGPUChunks, "gpu_ib_chunks", 0);
#define GPU_LOUD(...) do { if (gGPULoud) { IOLog(__VA_ARGS__); } } while (0)

static IOLock * gGPULock;                       /* around everything that is the GPU's (hakios_gpu_...) */
static bool gGPUReported;
static uint32_t gPanelShows;                    /* 0x7f SHOWs: only the first two are logged (the console paints the panel) */
static const uint8_t * gLastIb;                  /* the last submission's first non-empty IB, for the hang dump */
static uint32_t gLastIbWords;
static uint64_t gLastIbAddress;                 /* ... and its GPU address, against the CP's CP_IB1_BASE */

/*
 * The first 4 KiB of the last four client IBs, with the submission each was given to. A parked IB is then compared byte
 * for byte with the last one whose fence completed: identical bytes move the blame from the command content to engine
 * state; a difference names the dword and the packet it is in. (A client IB is all the kernel sees of a draw; the driver
 * has never compared a good one with a parked one.)
 */
#define IB_HISTORY              4
#define IB_KEEP                 4096
struct ib_history_entry {
	uint64_t address;                       /* the IB's GPU address */
	uint32_t words;                         /* its length */
	uint32_t fence;                         /* the submission it was given to (0: not taken) */
	uint32_t bytes;                         /* how many bytes of it were copied */
	uint8_t copy[IB_KEEP];
};
static struct ib_history_entry gIbHistory[IB_HISTORY];
static uint32_t gIbNext;                        /* where the next IB is recorded */
static bool gGPUCached;                         /* boot-arg gpu_cached=1 */

/* The command processor's opcodes that a hung draw is likely to stop on (adreno_pm4.xml). */
static const char *
cpOpcodeName(uint32_t opcode)
{
	switch (opcode) {
	case 0x10: return "CP_NOP";
	case 0x12: return "CP_WAIT_MEM_WRITES";
	case 0x13: return "CP_WAIT_FOR_ME";
	case 0x26: return "CP_WAIT_FOR_IDLE";
	case 0x2c: return "CP_BLIT";
	case 0x3c: return "CP_WAIT_REG_MEM";
	case 0x3d: return "CP_MEM_WRITE";
	case 0x3f: return "CP_INDIRECT_BUFFER";
	case 0x46: return "CP_EVENT_WRITE";
	case 0x48: return "CP_ME_INIT";
	case 0x53: return "CP_SMMU_TABLE_UPDATE";
	case 0x5f: return "CP_SET_PROTECTED_MODE";
	case 0x65: return "CP_SET_MARKER";
	case 0x66: return "CP_SET_SECURE_MODE";
	case 0x73: return "CP_MEM_TO_MEM";
	case 0x75: return "CP_MEMCPY";
	default: return "CP_OPCODE";
	}
}

/*
 * The dwords around where the command processor stopped, and the packet that contains the
 * last one it ran. The reference names the hang by CP_IB1_BASE and CP_IB1_REM_SIZE
 * (drivers/board/adreno.c:3750-3752); the dword in that buffer is what turns "a draw is stuck"
 * into "the draw stopped at this packet", which is what adreno_loud=1 is for.
 */
void
hakios_gpu_ib_dump(const char *why)
{
	const uint32_t *ib = (const uint32_t *)gLastIb;
	uint32_t rem, consumed, from, to;
	uint64_t cp = hakios_gpu_ib_base();

	if (!gGPULoud || ib == NULL || gLastIbWords == 0) {
		if (gGPULoud) {
			IOLog("HakiosGPU: loud: %s: no command buffer of this submission to read (the CP is in %#llx)\n", why,
			    (unsigned long long)cp);
		}
		return;
	}
	rem = hakios_gpu_ib_rem();
	if (rem > gLastIbWords) {
		IOLog("HakiosGPU: loud: %s: IB rem %u is past the %u words of this submission's IB at %#llx (the CP is in "
		    "%#llx): not this IB\n", why, rem, gLastIbWords, (unsigned long long)gLastIbAddress,
		    (unsigned long long)cp);
		return;
	}
	consumed = gLastIbWords - rem;
	from = consumed > 8 ? consumed - 8 : 0;
	to = MIN(consumed + 8, gLastIbWords);
	IOLog("HakiosGPU: loud: %s: at IB dword %u of %u (CP_IB1_REM_SIZE %u, ROQ_AVAIL_IB1 %#x); this submission's IB at "
	    "%#llx, the CP in %#llx%s; dwords %u..%u:", why, consumed, gLastIbWords, rem, hakios_gpu_roq_ib1(),
	    (unsigned long long)gLastIbAddress, (unsigned long long)cp,
	    cp == gLastIbAddress ? " (the same)" : " (NOT the same)", from, to);
	for (uint32_t k = from; k < to; k++) {
		IOLog("%s%u:%08x", k == consumed ? " [" : " ", k, ib[k]);
		if (k == consumed) {
			IOLog("]");
		}
	}
	IOLog("%s\n", consumed < gLastIbWords ? " (the bracketed dword is the next one the CP would run)" : "");
	hakios_gpu_status_dump();               /* (the pipeline's indicators: RBBM_STATUS1..3, CP_STATUS_1) */

	if (consumed != 0) {
		uint32_t pc = 0, hdrAt = 0, hdr = 0, len = 0;
		bool found = false;

		while (pc < consumed) {
			hdr = ib[pc];
			if ((hdr >> 28) == 4) {
				len = 1 + (hdr & 0x7f);
			} else if ((hdr >> 28) == 7) {
				len = 1 + (hdr & 0x3fff);
			} else {
				pc++;
				continue;
			}
			if (pc + len >= consumed) {
				hdrAt = pc;
				found = true;
				break;
			}
			pc += len;
		}
		if (found && (hdr >> 28) == 4) {
			IOLog("HakiosGPU: loud:   the packet at IB dword %u is a type-4 write of %u register(s) from 0x%x "
			    "(0x%08x)\n", hdrAt, hdr & 0x7f, (hdr >> 8) & 0x3ffff, hdr);
		} else if (found) {
			IOLog("HakiosGPU: loud:   the packet at IB dword %u is %s (opcode 0x%x, %u words, 0x%08x)\n", hdrAt,
			    cpOpcodeName((hdr >> 16) & 0x7f), (hdr >> 16) & 0x7f, hdr & 0x3fff, hdr);
		}
	}
}

/*
 * The packet that contains dword `at` of an IB (its first dword, its length, and the opcode name where it starts).
 * PM4 in an IB: a type-7 header carries (opcode << 16) | size; a type-4 header carries (register << 8) | count.
 */
static void
ibPacketAt(const uint32_t *ib, uint32_t dwords, uint32_t at, uint32_t *start, uint32_t *len, const char **name)
{
	uint32_t pc = 0;

	*start = at;
	*len = 1;
	*name = "?";
	while (pc < dwords) {
		uint32_t hdr = ib[pc], size;

		if ((hdr >> 28) == 7) {
			size = (hdr & 0x3fff) + 1;
		} else if ((hdr >> 28) == 4) {
			size = (hdr & 0x7f) + 1;
		} else {
			break;                  /* (not a packet header: the caller names the bare dword) */
		}
		if (at < pc + size) {
			*start = pc;
			*len = size;
			*name = (hdr >> 28) == 7 ? cpOpcodeName((hdr >> 16) & 0x7f) : "a type-4 register write";
			return;
		}
		pc += size;
	}
}

/*
 * The parked IB against the last one that completed (loud): the parked IB's first 32 dwords, then the first byte that
 * differs, the dword it is in and the packet there -- or the statement that the bytes are identical, which moves the
 * blame from the command content to engine state. Called from hakios_gpu_stall(), under gGPULock.
 */
void
hakios_gpu_ib_compare(uint32_t fence)
{
	int parked = -1, good = -1;

	if (!gGPULoud) {
		return;
	}
	for (uint32_t k = 0; k < IB_HISTORY; k++) {
		uint32_t i = (gIbNext + IB_HISTORY - 1 - k) % IB_HISTORY;

		if (gIbHistory[i].fence == 0) {
			continue;
		}
		if (parked < 0 && gIbHistory[i].fence == fence) {
			parked = (int)i;
		}
		if (good < 0 && hakios_gpu_done(gIbHistory[i].fence)) {
			good = (int)i;
		}
	}
	if (parked < 0) {
		IOLog("HakiosGPU: loud: no client IB kept for submission %u (the last kept is %u)\n", fence,
		    gIbHistory[(gIbNext + IB_HISTORY - 1) % IB_HISTORY].fence);
		return;
	}
	{
		uint32_t dwords = MIN(gIbHistory[parked].words, 32u);

		IOLog("HakiosGPU: loud: submission %u: IB at 0x%llx, %u words; first %u dwords:", fence,
		    (unsigned long long)gIbHistory[parked].address, gIbHistory[parked].words, dwords);
		for (uint32_t k = 0; k < dwords; k++) {
			IOLog(" %02x%02x%02x%02x", gIbHistory[parked].copy[4 * k + 3], gIbHistory[parked].copy[4 * k + 2],
			    gIbHistory[parked].copy[4 * k + 1], gIbHistory[parked].copy[4 * k]);
		}
		IOLog("%s\n", dwords < gIbHistory[parked].words ? " ..." : "");
	}
	if (good < 0) {
		IOLog("HakiosGPU: loud: submission %u: no client IB has completed yet, so there is none to compare it with\n", fence);
		return;
	}
	if (good == parked) {
		IOLog("HakiosGPU: loud: submission %u: the last IB that completed is this one: nothing to compare\n", fence);
		return;
	}
	{
		uint32_t bytes = MIN(gIbHistory[parked].bytes, gIbHistory[good].bytes), k, dword;
		const uint32_t *ib = (const uint32_t *)gIbHistory[parked].copy;
		uint32_t dwords = gIbHistory[parked].bytes / 4, start, len;
		const char *name;

		for (k = 0; k < bytes && gIbHistory[parked].copy[k] == gIbHistory[good].copy[k]; k++) {
		}
		if (k == bytes) {
			IOLog("HakiosGPU: loud: submission %u: the IB is IDENTICAL to the one that completed (submission %u, "
			    "%u bytes compared): the command content is not the difference -- engine state is\n", fence,
			    gIbHistory[good].fence, bytes);
			return;
		}
		dword = k / 4;
		ibPacketAt(ib, dwords, dword, &start, &len, &name);
		IOLog("HakiosGPU: loud: submission %u: first difference at +0x%x (dword %u): parked %02x %02x %02x %02x | "
		    "completed %02x %02x %02x %02x; that dword is %s%s (packet at dword %u, %u words)\n", fence, k, dword,
		    gIbHistory[parked].copy[4 * dword], gIbHistory[parked].copy[4 * dword + 1],
		    gIbHistory[parked].copy[4 * dword + 2], gIbHistory[parked].copy[4 * dword + 3],
		    gIbHistory[good].copy[4 * dword], gIbHistory[good].copy[4 * dword + 1],
		    gIbHistory[good].copy[4 * dword + 2], gIbHistory[good].copy[4 * dword + 3],
		    dword == start ? "" : "inside the packet ", name, start, len);
	}
}

/* What the last seconds' submissions were and cost here, for the log. */
static struct {
	uint64_t since, flushing, waiting, taking;      /* times of the processor's clock */
	uint64_t flushed;                       /* bytes sent out of the cache */
	uint32_t submissions, commands, buffers, surfaces, waits, over;
	uint32_t made, given_again;             /* buffers of their own made for programs, and of those kept ones given again */
	uint64_t making;                        /* ... and the time it took to make the others */
	uint32_t invalidated;                   /* surfaces the GPU wrote, out of this processor's cache before they are shown */
	uint64_t invalidating;                  /* ... and the time that took */
	uint32_t pushes;                        /* (11-17) surfaces pushed out of the cache for a submission ... */
	uint64_t biggest_push;                  /* ... and the biggest of them, bytes */
	uint32_t irq_woken, irq_timed;          /* (11-19, gpu_irq=1) waits' sleeps ended by the interrupt / by the 2 ms */
	uint32_t irq_missed;                    /* ... of the latter, those that found the fence done (an interrupt lost) */
	uint32_t irq_soon, irq_soon_done;       /* (11-19) 0.2 ms looks after a wake without the fence, and those that found it */
	uint32_t irq_missed_woke;               /* (11-19) of irq_missed: an interrupt came during the sleep all the same */
	uint32_t irq_missed_raised;             /* ... none came, and the core's interrupt bit was set at the look */
	uint32_t irq_missed_after;              /* ... one came after the sleep's deadline, before the look (gGPULock taken again) */
	uint64_t irq_missed_late;               /* ... how late the looks came after their deadlines, together */
	uint32_t push_n[4];                     /* (11-19) surfaces pushed for: the seed moved, mapped here, written, interval */
	uint64_t push_bytes[4];                 /* ... and their bytes */
	uint32_t gpuonly_skips;                 /* (11-19) interval pushes left out for surfaces said GPU-only (gpu_push_gpuonly) */
	uint64_t gpuonly_bytes;
	uint32_t wrapped;                       /* (11-19) surfaces around a program's memory made GPU buffers (gpu_wrap=1) */
	uint32_t freed;                         /* (11-19) buffers given back (freeBuffer), and the time in it, the lock held */
	uint64_t freeing;
	uint32_t scan_held, scan_gave_up;       /* (11-19, fb_swap_async) submissions held for the surface on the panel */
	uint64_t scan_holding;                  /* ... and for how long together (processor's clock) */
} gGPUStat;
static uint64_t gIrqSeen, gIrqEmptySeen;        /* (11-19) the interrupt's counts at the last 5-s line */
static TUNABLE(uint32_t, gInvalScan, "gpu_inval_scan", 0);
/*
 * (the K40's, 11-17) Test roads for the cache pass of a submission (submit()). It pushes a surface's every line out of
 * this processor's cache when its seed moved, when this program has the buffer mapped, when it was last pushed
 * gpu_push_ms ago or more -- and whenever the submission names it for WRITING. freedreno names every buffer for
 * reading and writing alike, so that last reason is every submission: 3-3.5 MB pushed a submission while Flutter
 * animates, 94-162 us each, 215-370 ms of the submitting threads' time every 5 s (rounds b12/b13), for surfaces only
 * the GPU writes -- a drawable, CoreAnimation's frames -- whose lines this processor never dirtied.
 * gpu_push_write=0: naming a surface for writing is no reason by itself. gpu_push_ms=N: the again-interval.
 */
static TUNABLE(uint32_t, gPushWrite, "gpu_push_write", 1);
static TUNABLE(uint32_t, gPushAgainMs, "gpu_push_ms", GPU_PUSH_AGAIN_MS);
/* (11-19) the interval rule left out for surfaces said GPU-only (MiniIOSurface.h gpu_only; submit() says why) */
static TUNABLE(uint32_t, gPushGPUOnly, "gpu_push_gpuonly", 0);
/* (11-19) a surface around a program's memory made a GPU buffer when its rows and start allow (surfaceBuffer()) */
/* ios-sweet: SweetSurface-backed buffers are wrapped by the adapter, so the
 * wrap path is the default here (the reference defaults to 0 for its own MiniIOSurface). */
static TUNABLE(uint32_t, gWrapImport, "gpu_wrap", 1);
/*
 * (11-19) ... and its own interval: census c6 (gpu_wrap=1) moved the compositor's cost from copying and hashing those
 * surfaces to pushing them -- 3-5 GB in 5 s in home flicks, Control Center and the app switcher on the 4 ms rule. They
 * are pictures (decoded images, the apps' snapshots) seldom drawn again; one drawn again without a seed shows that
 * much later at most. 0: gpu_push_ms's.
 */
static TUNABLE(uint32_t, gWrapAgainMs, "gpu_wrap_ms", 0);

/*
 * (11-19) fb_swap_async=1 (MiniIOMobileFramebuffer.cpp): CoreAnimation is back from SwapEnd before the GPU has drawn its
 * frame, and may have the next one drawn into the surface still on the panel (it draws into two or three in turn). So
 * while a newer frame is on its way there, the display's driver names the surface on the panel here (0: none), and a
 * submission that names it waits in submit() until that is over -- the newer frame's flip taken -- SCAN_GUARD_MS at most.
 * (freedreno names every buffer for reading and writing alike: a submission that only reads it waits too; none should:
 * a frame reads the one before it, not the one before that.)
 * 50 ms (20 in 298a95e: census c19, 24,371 held, one gave up -- as Flutter Check started, its frame slow to draw): the
 * newer frame was handed over before the held submission was made, so its flip never waits for it; the bound is only
 * for a frame never shown.
 */
#define SCAN_GUARD_MS           50
static uint32_t gScanGuard;
static IOLock * gScanGuardLock;

/*
 * (11-19) A buffer's memory let go of AFTER gGPULock: freeBuffer(), reap() and dropKept() released it under the lock,
 * and letting go of tens of MB frees as many pages -- milliseconds, while every GPU wait of the system waited for the
 * lock (census c25-c27: 0.4-3.6 ms on average in the windows where an application closed and the next one started).
 * The GPU's pages of it are taken away under the lock as before; the memory itself goes on a thread call of its own.
 */
static IOLock * gReleaseLock;
static OSArray * gReleaseList;
static thread_call_t gReleaseCall;

static void
releaseWork(thread_call_param_t, thread_call_param_t)
{
	for (;;) {
		IOLockLock(gReleaseLock);
		OSArray * list = gReleaseList;

		gReleaseList = NULL;
		IOLockUnlock(gReleaseLock);
		if (list == NULL) {
			return;
		}
		list->release();                        /* (and with it what it holds) */
	}
}

/* Takes over one reference of `o` (with gGPULock held, or not). */
static void
releaseLater(OSObject * o)
{
	bool queued = false;

	if (o == NULL) {
		return;
	}
	if (gReleaseLock != NULL && gReleaseCall != NULL) {
		IOLockLock(gReleaseLock);
		if (gReleaseList == NULL) {
			gReleaseList = OSArray::withCapacity(16);
		}
		queued = gReleaseList != NULL && gReleaseList->setObject(o);
		IOLockUnlock(gReleaseLock);
	}
	o->release();                                   /* (the list's own reference holds it, if it was queued) */
	if (queued) {
		thread_call_enter(gReleaseCall);
	}
}

extern "C" void
hakios_gpu_scan_guard(uint32_t sid)
{
	if (gScanGuardLock == NULL || __atomic_load_n(&gScanGuard, __ATOMIC_RELAXED) == sid) {
		return;
	}
	IOLockLock(gScanGuardLock);
	__atomic_store_n(&gScanGuard, sid, __ATOMIC_RELEASE);
	IOLockWakeup(gScanGuardLock, &gScanGuard, false);
	IOLockUnlock(gScanGuardLock);
}

/* Wait for the 3D core to be done with submission `fence`; with the lock held, which is let go of while waiting. */
static bool
gpuWait(uint32_t fence, uint64_t milliseconds)
{
	uint64_t began = mach_absolute_time(), patience;
	uint64_t loudBegan = gGPULoud ? began : 0;
	bool soon = false;                      /* (11-19) the next sleep a short one: woken, and the fence not there yet */

	if (milliseconds > 60000) {
		milliseconds = 60000;           /* (a bad client number cannot make a 64-bit multiply wrap) */
	}
	GPU_LOUD("HakiosGPU: loud: wait for fence %u, at most %llu ms; fence word at start %u (last submitted %u)\n", fence,
	    milliseconds, hakios_gpu_fence_word(), hakios_gpu_last());
	nanoseconds_to_absolutetime(milliseconds * NSEC_PER_MSEC, &patience);
	for (bool waited = false;; waited = true) {
		if (hakios_gpu_done(fence)) {
			if (waited) {
				gGPUStat.waits++;
				gGPUStat.waiting += mach_absolute_time() - began;
			}
			if (gGPULoud) {
				uint64_t ns;

				absolutetime_to_nanoseconds(mach_absolute_time() - loudBegan, &ns);
				IOLog("HakiosGPU: loud: fence %u DONE after %llu us (waited %s); fence word %u\n", fence,
				    ns / NSEC_PER_USEC, waited ? "yes" : "no", hakios_gpu_fence_word());
				hakios_gpu_state("after the wait", fence);
			}
			return true;
		}
		if (gGPULoud) {
			static uint64_t lastPoll;
			static uint32_t polls;
			uint64_t oneTenth;

			nanoseconds_to_absolutetime(100 * NSEC_PER_MSEC, &oneTenth);
			if (polls == 0 || mach_absolute_time() - lastPoll >= oneTenth) {
				lastPoll = mach_absolute_time();
				polls++;
				IOLog("HakiosGPU: loud: fence %u poll %u: word %u, RPTR %u (want %u)\n", fence, polls,
				    hakios_gpu_fence_word(), hakios_gpu_ring_rptr(), fence);
			}
		}
		if (mach_absolute_time() - began >= patience) {
			break;                  /* (each wait has its own patience: one stale fence must not fail all the others) */
		}
		/*
		 * (the K40's) Asked again every 50 us for the first millisecond -- where the display's own waits end, and
		 * where 200 us cost every frame 0.1 ms (GPU_ASK_AGAIN_US) -- then every 200 us to 4 ms, and every 500 us
		 * after. A client waiting for a whole frame of GPU work (an application's command buffer, 10-20 ms) woke
		 * this processor up to 20000 times a second: Flutter Check 7500 a second, "caught waking the CPU"
		 * (2026-11-10). A wait that long now learns of its end at most 0.5 ms late, 0.25 ms on average.
		 */
		uint64_t waited_ns;

		/*
		 * (11-19, boot-arg gpu_irq=1) Or asleep until the 3D core's interrupt says that a submission has ended
		 * (bsd/dev/hakios.adreno.c, gpu_irq_arrived()): no processor kept busy for it. At most 2 ms at a time, so
		 * that a lost interrupt costs that and no more, and never past the patience.
		 */
		if (hakios_gpu_irq_ready()) {
			uint64_t now = mach_absolute_time(), step, deadline, recent;

			/*
			 * (11-19) b117 / census c2: in Metal apps' windows most 2 ms looks found the fence done (270 of 334) --
			 * waits that BEGAN just after an interrupt, when the fence's word was not yet in memory: they slept, and
			 * no interrupt more came for it. (a27b630's look 0.2 ms after a WAKE found the fence 11 times in 53047:
			 * not that road.) So a wait that begins within 0.3 ms of an interrupt looks again 0.3 ms on.
			 */
			nanoseconds_to_absolutetime(300 * NSEC_PER_USEC, &recent);
			soon = now - hakios_gpu_irq_last() < recent;
			bool was_soon = soon;

			nanoseconds_to_absolutetime(soon ? 300 * NSEC_PER_USEC : 2 * NSEC_PER_MSEC, &step);
			deadline = MIN(now + step, began + patience);
			int woken = hakios_gpu_irq_wait(fence, deadline, IOLockGetMachLock(gGPULock));

			if (woken > 0) {
				gGPUStat.irq_woken++;
			} else if (woken == 0 && was_soon) {
				gGPUStat.irq_soon++;
				if (hakios_gpu_done(fence)) {
					gGPUStat.irq_soon_done++;       /* (the fence came after its interrupt: caught 0.2 ms on) */
				}
			} else if (woken == 0) {
				gGPUStat.irq_timed++;
				/* (a look that finds the fence done: the interrupt that should have said so did not come) */
				if (hakios_gpu_done(fence)) {
					gGPUStat.irq_missed++;
					/*
					 * (11-19) which way: an interrupt DID come while this slept (its wake-up did not reach this
					 * wait); or none came and the core's bit is set now (raised, not taken: the line's delivery);
					 * or none came and the bit is clear (nothing raised for this fence)
					 */
					/*
					 * (census c23: nearly all "slept through" one -- but an interrupt after the deadline, while this
					 * took gGPULock again, counted the same: told apart now, with how late the look came)
					 */
					uint64_t last = hakios_gpu_irq_last(), look = mach_absolute_time();

					gGPUStat.irq_missed_late += look > deadline ? look - deadline : 0;
					if (last > now && last < deadline) {
						gGPUStat.irq_missed_woke++;
					} else if (last >= deadline) {
						gGPUStat.irq_missed_after++;
					} else if (hakios_gpu_irq_raised()) {
						gGPUStat.irq_missed_raised++;
					}
				}
			}
			continue;
		}
		absolutetime_to_nanoseconds(mach_absolute_time() - began, &waited_ns);
		uint32_t again = waited_ns < 1000000 ? GPU_ASK_AGAIN_US : waited_ns < 4000000 ? 200 : 500;

		IOLockUnlock(gGPULock);
		delay_for_interval(again, NSEC_PER_USEC);
		IOLockLock(gGPULock);
	}
	if (milliseconds >= 1000) {
		/* (the fault lines, always and once per stalled fence: the word, the CP's pointers and the page walk) */
		hakios_gpu_stall(fence);
		if (!gGPUReported || gGPULoud) {
			gGPUReported = true;
			hakios_gpu_report("no answer");
		}
	}
	if (gGPULoud) {
		uint64_t ns;
		static uint32_t saidFence;
		static uint64_t saidAt, oneSecond;

		absolutetime_to_nanoseconds(mach_absolute_time() - loudBegan, &ns);
		if (oneSecond == 0) {
			nanoseconds_to_absolutetime(NSEC_PER_SEC, &oneSecond);
		}
		/* (Mesa retries; one line for a fence, and one a second after that, is enough) */
		if (fence != saidFence || mach_absolute_time() - saidAt >= oneSecond) {
			saidFence = fence;
			saidAt = mach_absolute_time();
			IOLog("HakiosGPU: loud: fence %u NOT DONE after %llu us (patience %llu ms); fence word %u, last submitted %u; "
			    "IB rem %u, ROQ_AVAIL_IB1 %#x\n", fence, ns / NSEC_PER_USEC, milliseconds, hakios_gpu_fence_word(),
			    hakios_gpu_last(), hakios_gpu_ib_rem(), hakios_gpu_roq_ib1());
			hakios_gpu_state("after the wait", fence);
		}
	}
	return false;
}

bool
MiniIOSurfaceDrawn(MiniIOSurface * surface, uint64_t milliseconds)
{
	bool done = true;

	if (gGPULock != NULL) {
		IOLockLock(gGPULock);
		uint32_t fence = surface->drawn;
		bool ready = hakios_gpu_ready();
		bool stable = fence == 0 || !ready;
		done = stable;
		/* Waiting drops gGPULock; if the surface was submitted again, wait for its fence too. */
		for (unsigned retry = 0; ready && fence != 0 && retry < 4; retry++) {
			done = gpuWait(fence, milliseconds);
			if (!done) break;
			uint32_t latest = surface->drawn;
			if (latest == fence) {
				stable = true;
				break;
			}
			fence = latest;
			if (fence == 0) {
				stable = true;
				break;
			}
		}
		if (done && ready && !stable) done = false;
		bool invalidate = false;

		if (done && ready && stable && surface->gpu_written) {
			/*
			 * Not for a surface in a scan-out slot: that memory is write-combined wherever it is mapped (here and
			 * in every program, MiniIOSurface.cpp), so no processor's cache holds a line of it, and the 170,000
			 * lines of a display-sized one were gone through on the way of every frame to the panel.
			 * Boot-arg gpu_inval_scan=1: as before.
			 */
			invalidate = surface->scanPhys == 0 || gInvalScan;
			surface->gpu_written = false;
		}
		IOLockUnlock(gGPULock);
		if (invalidate) {
			/*
			 * (11-19) ... with gGPULock let go of: ~0.5 ms for a display-sized surface, 110-298 of them in 5 s while
			 * Map started (census c26), and every GPU wait of the system took the lock again up to ~3 ms late
			 * meanwhile. The caller (the display's presenter, the only one) holds the surface.
			 */
			uint64_t began = mach_absolute_time();

			hakios_gpu_from_memory(surface->kpixels, surface->info.allocSize);
			__atomic_add_fetch(&gGPUStat.invalidating, mach_absolute_time() - began, __ATOMIC_RELAXED);
			__atomic_add_fetch(&gGPUStat.invalidated, 1, __ATOMIC_RELAXED);
		}
	}
	return done;
}

/*
 * Boot-arg touch_lat=1: a line for every wait of a program's for the GPU that took a millisecond or
 * more ("tl: f KIND US at US"), for telling apart what holds a frame up (tools/frames.py).
 */
static TUNABLE(uint32_t, gWaitLines, "touch_lat", 0);

static void
slowWait(const char * kind, uint64_t began)
{
	uint64_t now = mach_absolute_time(), ns, at;

	if (!gWaitLines) {
		return;
	}
	absolutetime_to_nanoseconds(now - began, &ns);
	if (ns >= NSEC_PER_MSEC) {
		absolutetime_to_nanoseconds(now, &at);
		hakios_tl("tl: f %s %llu at %llu\n", kind, ns / 1000, at / 1000);
	}
}

/* How long from now a time of msm's is, in milliseconds; 0: now or past. */
static uint64_t
millisecondsUntil(const struct msm_timespec * when)
{
	uint64_t now;
	int64_t left, end;

	absolutetime_to_nanoseconds(mach_continuous_time(), &now);
	/* (11-16, oosexgang 7822f30) the seconds are the caller's: a number too big to be nanoseconds is a time far
	 * ahead (or behind), not a wrapped one */
	if (__builtin_mul_overflow(when->seconds, (int64_t) NSEC_PER_SEC, &end) ||
	    __builtin_add_overflow(end, when->nanoseconds, &end)) {
		return when->seconds > 0 && when->nanoseconds >= 0 ? GPU_PATIENCE_MS : 0;
	}
	if (end <= 0) {
		return 0;
	}
	left = end - (int64_t) now;
	if (left <= 0) {
		return 0;
	}
	return (uint64_t) left / NSEC_PER_MSEC > GPU_PATIENCE_MS ? GPU_PATIENCE_MS : (uint64_t) left / NSEC_PER_MSEC;
}

/*
 * A wait that was to end at a time that had passed when it was asked for, and the GPU was not
 * done: whoever asked goes on as if it were (a picture is shown half drawn). That is what comes
 * of a caller whose clock is not this one, so the first few are told.
 */
static void
waitOver(const struct msm_timespec * when, uint32_t fence)
{
	static uint32_t told;
	uint64_t now;

	gGPUStat.over++;
	if (told < 4) {
		told++;
		absolutetime_to_nanoseconds(mach_continuous_time(), &now);
		IOLog("HakiosGPU: a wait for submission %u, which is not done, until %lld.%09lld s, asked for at %llu.%09llu s: "
		    "over before it began\n", fence, when->seconds, when->nanoseconds, now / NSEC_PER_SEC, now % NSEC_PER_SEC);
	}
}

/* * * * * * * * * * * * * * * * * * * * * * * * * * * * * * * * * * * * */

class HakiosGPU : public IOService
{
	OSDeclareDefaultStructors(HakiosGPU);

public:
	virtual bool start(IOService * provider) APPLE_KEXT_OVERRIDE;
};

OSDefineMetaClassAndStructors(HakiosGPU, IOService);

bool
HakiosGPU::start(IOService * provider)
{
	if (!IOService::start(provider)) {
		return false;
	}
	setProperty(kIOUserClientClassKey, "HakiosGPUUserClient");
	setProperty("IOClass", "HakiosGPU");
	setName("HakiosGPU");
	registerService();
	IOLog("HakiosGPU: IOServiceMatching(\"HakiosGPU\") will find this service; open it with type 0\n");
	return true;
}

static thread_call_t gGPUSleepCall, gGPUWakeCall;      /* (the GPU asleep while the screen is off: hakios_gpu_screen()) */
static void gpuSleepWork(thread_call_param_t, thread_call_param_t);
static void gpuWakeWork(thread_call_param_t, thread_call_param_t);

/*
 * A hung GPU found and brought back (boot-arg gpu_recover=1; hakios.adreno.c hakios_gpu_recover()): a look every
 * quarter of a second while the screen is on, every two while it is off; after a recovery the waits are waited for
 * again (gGPUReported). Boot-arg gpu_test_hang=S: S seconds after the start, the core is given a wait that never ends.
 */
static thread_call_t gGPUWatchCall, gGPUTestHangCall;

static void
gpuWatchWork(thread_call_param_t, thread_call_param_t)
{
	uint64_t deadline;

	IOLockLock(gGPULock);
	/* (the 5 s park watchdog first: it is cheap and keeps the core's power on; then the 2 s stillness recovery) */
	if (hakios_gpu_watchdog()) {
		gGPUReported = false;
	}
	bool hung = hakios_gpu_hung();
	if (gGPULoud && hung) {
		IOLog("HakiosGPU: loud: watch: a submission is outstanding and the GPU has not moved for 2 s; recovering\n");
	}
	if (hung && hakios_gpu_recover()) {
		gGPUReported = false;
	}
	IOLockUnlock(gGPULock);
	clock_interval_to_deadline(hakios_screen_off ? 2000 : 250, kMillisecondScale, &deadline);
	thread_call_enter_delayed(gGPUWatchCall, deadline);
}

static void
gpuTestHangWork(thread_call_param_t, thread_call_param_t)
{
	IOLockLock(gGPULock);
	hakios_gpu_test_hang();
	IOLockUnlock(gGPULock);
}

static thread_call_t gGPUStartCall;             /* ios-sweet: IOKit is not up yet when the GPU is kept */
static bool gGPUStartDone;

static void
gpuStartServiceWork(thread_call_param_t, thread_call_param_t)
{
	if (IOService::getPlatform() == NULL) {
		uint64_t deadline;

		clock_interval_to_deadline(100, kMillisecondScale, &deadline);
		thread_call_enter_delayed(gGPUStartCall, deadline);
		return;
	}
	HakiosGPUStart();
}

void
HakiosGPUStart(void)
{
	IOService * provider = IOService::getPlatform();
	HakiosGPU * gpu;
	uint32_t cached = 0;

	if (gGPUStartDone) {
		return;
	}
	/*
	 * hakios_adreno_init() runs from sweet_ufs_init() while bsd_init is still
	 * bringing the root up, before IOKitBSDInit() has started the platform
	 * expert. Do the driver-side setup now, but wait (asynchronously) for the
	 * platform expert before publishing HakiosGPU.
	 */
	if (provider == NULL) {
		uint64_t deadline;

		if (gGPUStartCall == NULL) {
			gGPUStartCall = thread_call_allocate_with_options(gpuStartServiceWork, NULL,
			    THREAD_CALL_PRIORITY_KERNEL, 0);
		}
		if (gGPUStartCall != NULL) {
			clock_interval_to_deadline(100, kMillisecondScale, &deadline);
			thread_call_enter_delayed(gGPUStartCall, deadline);
			IOLog("HakiosGPU: IOKit platform not up yet; service start deferred\n");
		} else {
			IOLog("HakiosGPU: no thread_call for the deferred service start\n");
		}
		return;
	}
	gGPUStartDone = true;

	gGPUCached = PE_parse_boot_argn("gpu_cached", &cached, sizeof(cached)) && cached != 0;
	gGPULock = IOLockAlloc();
	gScanGuardLock = IOLockAlloc();
	gReleaseLock = IOLockAlloc();
	gReleaseCall = thread_call_allocate_with_options(releaseWork, NULL, THREAD_CALL_PRIORITY_KERNEL, 0);
	uint32_t sleepWanted = 0;
	if (gGPULock != NULL && PE_parse_boot_argn("gpu_sleep", &sleepWanted, sizeof(sleepWanted)) && sleepWanted != 0) {
		gGPUSleepCall = thread_call_allocate_with_options(gpuSleepWork, NULL, THREAD_CALL_PRIORITY_KERNEL, 0);
		gGPUWakeCall = thread_call_allocate_with_options(gpuWakeWork, NULL, THREAD_CALL_PRIORITY_HIGH, 0);
		IOLog("HakiosGPU: the GPU sleeps while the screen is off (gpu_sleep=1)\n");
	}
	/*
	 * The watch is always on (ios-apollo's xnu 0174): a submission not done after 5 s is reset in place, and a GPU that
	 * has not moved for 2 s is recovered; gpu_recover=0 turns all of it off for an A/B boot.
	 */
	uint32_t recover = 1, testHang = 0;
	PE_parse_boot_argn("gpu_recover", &recover, sizeof(recover));
	if (gGPULock != NULL && recover != 0) {
		uint64_t deadline;

		gGPUWatchCall = thread_call_allocate_with_options(gpuWatchWork, NULL, THREAD_CALL_PRIORITY_KERNEL, 0);
		clock_interval_to_deadline(1000, kMillisecondScale, &deadline);
		thread_call_enter_delayed(gGPUWatchCall, deadline);
		IOLog("HakiosGPU: a hung GPU is brought back (gpu_recover=1; gpu_recover=0 turns this off)\n");
		if (PE_parse_boot_argn("gpu_test_hang", &testHang, sizeof(testHang)) && testHang != 0) {
			gGPUTestHangCall = thread_call_allocate_with_options(gpuTestHangWork, NULL, THREAD_CALL_PRIORITY_KERNEL, 0);
			clock_interval_to_deadline(testHang, kSecondScale, &deadline);
			thread_call_enter_delayed(gGPUTestHangCall, deadline);
		}
	}
	if (provider == NULL) {
		IOLog("HakiosGPU: no platform expert yet; the service is not published (start the GPU later)\n");
		return;
	}
	gpu = OSTypeAlloc(HakiosGPU);
	if (gpu == NULL || !gpu->init() || !gpu->attach(provider)) {
		OSSafeReleaseNULL(gpu);
		IOLog("HakiosGPU: cannot create the service\n");
		return;
	}
	if (!gpu->start(provider)) {
		gpu->detach(provider);
		IOLog("HakiosGPU: the service did not start\n");
		gpu->release();
		return;
	}
	IOLog("HakiosGPU: service published (class HakiosGPU), user client HakiosGPUUserClient\n");
	if (gGPULoud) {
		uint32_t at = 0, sent = 0, rptr = 0, wptr = 0;

		hakios_gpu_ring_snapshot(&at, &sent, &rptr, &wptr);
		IOLog("HakiosGPU: loud: handover: ring_at %u, ring_sent %u, CP_RB_RPTR %u, CP_RB_WPTR %u\n", at, sent, rptr, wptr);
	}
	gpu->release();
}

/* The run is ending (hakios.adreno.c): nobody is in the middle of anything when the GPU goes. */
void
HakiosGPUStop(void)
{
	IOLockLock(gGPULock);
	hakios_gpu_stop();
	IOLockUnlock(gGPULock);
}

/*
 * The GPU asleep while the screen is off (boot-arg gpu_sleep=1; hakios.adreno.c gpu_sleep_core()): two seconds
 * after the display went off, if the 3D core has done all it was given (else once a second after that); awake when
 * the display comes back -- early, the panel itself takes 120 ms -- or at the first submission meanwhile
 * (hakios_gpu_submit(), which wakes it under gGPULock). Called by MiniIOMobileFramebuffer's display power.
 */
static void
gpuSleepWork(thread_call_param_t, thread_call_param_t)
{
	uint64_t deadline;
	int slept;

	IOLockLock(gGPULock);
	slept = hakios_gpu_sleep();
	IOLockUnlock(gGPULock);
	if (slept == 0) {
		clock_interval_to_deadline(1000, kMillisecondScale, &deadline);
		thread_call_enter_delayed(gGPUSleepCall, deadline);
	}
}

static void
gpuWakeWork(thread_call_param_t, thread_call_param_t)
{
	IOLockLock(gGPULock);
	(void) hakios_gpu_wake();
	IOLockUnlock(gGPULock);
}

void
hakios_gpu_screen(bool on)
{
	uint64_t deadline;

	if (gGPUSleepCall == NULL || gGPUWakeCall == NULL) {
		return;                 /* (no GPU kept, or no gpu_sleep=1) */
	}
	if (on) {
		thread_call_cancel(gGPUSleepCall);
		thread_call_enter(gGPUWakeCall);
	} else {
		clock_interval_to_deadline(2000, kMillisecondScale, &deadline);
		thread_call_enter_delayed(gGPUSleepCall, deadline);
	}
}

/* * * * * * * * * * * * * * * * * * * * * * * * * * * * * * * * * * * * */

struct gpu_buffer {
	IOMemoryDescriptor *            memory;         /* NULL: this handle is free */
	uint8_t *                       kernel;         /* where it is in the kernel */
	MiniIOSurface *                 surface;        /* whose memory it is, when not its own */
	uint64_t                        address;        /* the GPU's for it */
	uint64_t                        size;
	uint32_t                        flags;
	uint32_t                        seed;           /* the surface's when it was last pushed out of the cache, */
	uint64_t                        pushed;         /* ... and when that was */
	bool                            seen;           /* by the program: mapped, and from then on written by it */
	uint32_t                        fence;          /* the last submission that names it (0: none has) */
};

/*
 * A buffer given back while the GPU is still at it: its memory and its place in the GPU's
 * address space are kept until the submission is done, and nobody waits for that. (A window
 * server that makes a surface for every frame gives the last frame's back while the GPU draws
 * this one: waiting there, for all the GPU had been given, cost it some five milliseconds a
 * frame.)
 */
struct gpu_left {
	IOMemoryDescriptor *            memory;
	MiniIOSurface *                 surface;
	uint64_t                        address, size;
	uint32_t                        fence, flags;
};
#define GPU_LEFT                64

/*
 * A buffer of the program's own given back, and done with: kept, memory and place in the GPU's
 * address space, for the next one of the same size and kind. CoreAnimation makes a new texture to
 * draw a blur into for every frame of an animation with one (Search: 1082 x 1226, 6 MB with Mesa's
 * rounding), and gives them back only later, a score at a time; Mesa keeps what is given back for
 * a second and then lets it go. Each made afresh here took 2 to 3.5 ms of the window server's frame
 * (memory got, cleared, made write-combined, and entered page by page into the GPU's address
 * space). A buffer kept is given again as it is, not cleared: it was the same program's (Mesa's own
 * cache gives buffers back the same way). At most GPU_KEPT_BYTES are kept (the one kept longest
 * makes way), none for longer than GPU_KEPT_SECONDS. rc.jobs.fps, Search: 8 such textures made
 * slowly instead of 77, the window server's frames drawn in 6.8 ms instead of 9.3-10 (median).
 */
struct gpu_kept {
	IOMemoryDescriptor *            memory;         /* NULL: this place is free */
	uint8_t *                       kernel;
	uint64_t                        address, size, since;
	uint32_t                        flags;
};
#define GPU_KEPT                48
#define GPU_KEPT_BYTES          (160ull << 20)
#define GPU_KEPT_SECONDS        60              /* a buffer not asked for again in so long is let go */
#define GPU_KEEP_FROM           (256u << 10)    /* bytes: smaller ones are not worth it */
static TUNABLE(uint32_t, gGPUKeep, "gpu_keep", 1);      /* boot-arg gpu_keep=0 (a test): none kept; gpu_keep=2: kept ones cleared when given again */
/* boot-arg gpu_test_nomem=S (a test): from second S of the run on, 20 s of buffers refused as if there were no room */
static TUNABLE(uint32_t, gGPUTestNoMem, "gpu_test_nomem", 0);
extern "C" void hakios_data_range(uint32_t *size_mb, uint32_t *used_mb, uint32_t *hole_mb);
/* hakios_gpu_adapter.c: whether a (phys, size) may be entered into the GPU's SMMU */
extern "C" bool hakios_gpu_phys_ok(uint64_t phys, uint64_t size, bool scanout);

class HakiosGPUUserClient : public IOUserClient
{
	OSDeclareDefaultStructors(HakiosGPUUserClient);

	task_t                  fTask;
	struct gpu_buffer *     fBuffers;               /* handle n is fBuffers[n - 1] */
	uint32_t                fNextQueue;
	uint32_t                fNextBuffer;            /* where the search for a free handle starts: one given back is not the next given */
	uint32_t                fBufferCount;
	uint64_t                fBufferBytes;
	uint32_t                fSubmits;
	uint32_t                fLastFence;              /* this client's last submission (clientClose waits for this, not the world's) */
	uint32_t                fStrangers;             /* requests that named a buffer the client does not have */
	struct gpu_left         fLeft[GPU_LEFT];
	uint32_t                fLeftCount;
	struct gpu_kept         fKept[GPU_KEPT];
	uint64_t                fKeptBytes;
	void *                  fSpace;                 /* its own GPU address space; NULL (gpu_spaces=0): the shared one */

	struct gpu_buffer * buffer(uint32_t handle);
	struct gpu_buffer * bufferFor(uint64_t address);
	void cleanForSubmit(void * space, const uint64_t * addresses, const uint32_t * words, uint32_t count,
	    uint32_t * cleaned, uint64_t * bytes, uint32_t * unmapped, uint32_t * shortIbs);
	struct gpu_buffer * newBuffer(IOMemoryDescriptor * memory, uint64_t from, uint64_t size, uint32_t flags,
	    bool scanout, uint32_t * handle);
	void freeBuffer(struct gpu_buffer * b);
	bool keep(IOMemoryDescriptor * memory, uint8_t * kernel, uint64_t address, uint64_t size, uint32_t flags);
	void dropKept(struct gpu_kept * k);
	void reap(void);
	IOReturn gemNew(struct msm_gem_new * request);
	IOReturn surfaceBuffer(struct hakios_surface * request);
	IOReturn gemInfo(struct msm_gem_info * request);
	IOReturn submit(struct msm_gem_submit * request);
	IOReturn show(const struct hakios_show * request);

public:
	virtual bool initWithTask(task_t owningTask, void * securityID, UInt32 type, OSDictionary * properties) APPLE_KEXT_OVERRIDE;
	virtual bool start(IOService * provider) APPLE_KEXT_OVERRIDE;
	virtual IOReturn clientClose(void) APPLE_KEXT_OVERRIDE;
	virtual void free(void) APPLE_KEXT_OVERRIDE;
	virtual IOReturn clientMemoryForType(UInt32 type, IOOptionBits * options, IOMemoryDescriptor ** memory) APPLE_KEXT_OVERRIDE;
	virtual IOReturn externalMethod(uint32_t selector, IOExternalMethodArguments * args,
	    IOExternalMethodDispatch * dispatch, OSObject * target, void * reference) APPLE_KEXT_OVERRIDE;
};

OSDefineMetaClassAndStructors(HakiosGPUUserClient, IOUserClient);

bool
HakiosGPUUserClient::initWithTask(task_t owningTask, void * securityID, UInt32 type, OSDictionary * properties)
{
	if (!IOUserClient::initWithTask(owningTask, securityID, type, properties)) {
		return false;
	}
	fTask = owningTask;
	return true;
}

bool
HakiosGPUUserClient::start(IOService * provider)
{
	if (!hakios_gpu_ready() || !IOUserClient::start(provider)) {
		return false;
	}
	fBuffers = IONewZero(struct gpu_buffer, GPU_BUFFERS);
	IOLockLock(gGPULock);
	fSpace = hakios_gpu_space_new();
	IOLockUnlock(gGPULock);
	return fBuffers != NULL;
}

/*
 * With the lock held, and the GPU done with everything it has been given (`idle`). If it is
 * not -- it has stopped answering -- the buffer's memory stays the GPU's for good: it may yet be
 * written, and must not be somebody else's by then.
 */
void
HakiosGPUUserClient::freeBuffer(struct gpu_buffer * slot)
{
	/*
	 * (11-16, oosexgang 7822f30) gpuWait() below lets go of the lock: the buffer is taken out of its handle FIRST and
	 * worked on as a copy, so that a second close of the same handle (or the client's closing) meanwhile cannot free the
	 * same memory and address twice -- nor find the surface's buffer for an import and get a handle being freed.
	 */
	struct gpu_buffer saved = *slot;
	struct gpu_buffer * b = &saved;
	uint64_t freeBegan = mach_absolute_time();      /* (11-19: the 5-s line's "given back") */

	slot->memory = NULL;
	slot->surface = NULL;
	fBufferCount--;
	fBufferBytes -= b->size;

	bool busy = hakios_gpu_ready() && b->fence != 0 && !hakios_gpu_done(b->fence);

	if (busy && fLeftCount == GPU_LEFT) {
		busy = !gpuWait(b->fence, 1000);        /* (nowhere to keep it: this one is waited for) */
	}
	if (busy && fLeftCount < GPU_LEFT) {
		struct gpu_left * left = &fLeft[fLeftCount++];

		left->memory = b->memory;
		left->surface = b->surface;
		left->address = b->address;
		left->size = b->size;
		left->fence = b->fence;
		left->flags = b->flags;
	} else {
		if (busy) {
			static uint32_t said;

			if (b->surface == NULL) {
				b->memory->retain();
			} else if (b->surface->client != NULL && b->surface->scanPhys == 0) {
				/* (11-19, gpu_wrap=1: the GPU reads a program's memory, held in place by the surface: the surface is kept
				 * for good, so that the memory under it stays held while the GPU may still read it) */
				b->surface = NULL;
			} else {
				b->surface->memory->retain();
			}
			if (said++ < 8) {
				IOLog("HakiosGPU: the GPU is not done with what it was given: a buffer of %llu bytes stays its own\n", b->size);
			}
		} else if (b->surface == NULL && hakios_gpu_ready() && keep(b->memory, b->kernel, b->address, b->size, b->flags)) {
			b->memory = NULL;               /* (now the kept one's) */
		} else if (hakios_gpu_ready()) {
			hakios_gpu_unmap_in(fSpace, b->address, b->size);
			hakios_gpu_address_free(b->address, b->size);
		}
		if (b->memory != NULL) {
			releaseLater(b->memory);                /* (11-19: let go of after gGPULock) */
		}
		if (b->surface != NULL) {
			MiniIOSurfaceDrop(b->surface);
		}
	}
	gGPUStat.freed++;
	gGPUStat.freeing += mach_absolute_time() - freeBegan;
}

/* The buffers that were given back early and that the GPU is done with now: freed. With the lock held. */
void
HakiosGPUUserClient::reap(void)
{
	for (uint32_t i = 0; i < fLeftCount;) {
		struct gpu_left * left = &fLeft[i];

		if (hakios_gpu_ready() && !hakios_gpu_done(left->fence)) {
			i++;
			continue;
		}
		if (left->surface == NULL && hakios_gpu_ready() &&
		    keep(left->memory, NULL, left->address, left->size, left->flags)) {
			left->memory = NULL;
		} else if (hakios_gpu_ready()) {
			hakios_gpu_unmap_in(fSpace, left->address, left->size);
			hakios_gpu_address_free(left->address, left->size);
		}
		if (left->memory != NULL) {
			releaseLater(left->memory);             /* (11-19: let go of after gGPULock) */
		}
		if (left->surface != NULL) {
			MiniIOSurfaceDrop(left->surface);
		}
		*left = fLeft[--fLeftCount];
	}
}

IOReturn
HakiosGPUUserClient::clientClose(void)
{
	if (fBuffers != NULL) {
		IOLockLock(gGPULock);
		/* what THIS client had the GPU do last may still be going on, in these buffers */
		if (hakios_gpu_ready() && fLastFence != 0) {
			gpuWait(fLastFence, 1000);
		}
		for (uint32_t i = 0; i < GPU_BUFFERS; i++) {
			if (fBuffers[i].memory != NULL) {
				freeBuffer(&fBuffers[i]);
			}
		}
		reap();
		for (uint32_t i = 0; i < GPU_KEPT; i++) {
			dropKept(&fKept[i]);
		}
		if (fLeftCount != 0) {
			IOLog("HakiosGPU: the GPU is not done with %u buffers of a program that is gone: they stay its own\n", fLeftCount);
		} else if (fSpace != NULL) {
			hakios_gpu_space_free(fSpace);          /* (the GPU is done with it: waited for above) */
		}
		fSpace = NULL;
		IOLockUnlock(gGPULock);
	}
	if (!isInactive()) {
		terminate();
	}
	return kIOReturnSuccess;
}

void
HakiosGPUUserClient::free(void)
{
	if (fBuffers != NULL) {
		IODelete(fBuffers, struct gpu_buffer, GPU_BUFFERS);
		fBuffers = NULL;
	}
	IOUserClient::free();
}

/* The live buffer of this client whose [address, address + size) lies inside it, or NULL. */
struct gpu_buffer *
HakiosGPUUserClient::bufferFor(uint64_t address)
{
	for (uint32_t i = 0; i < GPU_BUFFERS; i++) {
		struct gpu_buffer * b = &fBuffers[i];

		if (b->memory != NULL && address >= b->address && address < b->address + b->size) {
			return b;
		}
	}
	return NULL;
}

/*
 * The pre-submit pass (2026-11-29: the client IB parks in HLSQ/SP with no fault). Two things can make a buffer the
 * IB names unreadable to the GPU even though the command stream is right: its bytes are still in this processor's
 * cache (the submit only pushed the buffers it named), or its pages are not in the client's tables at all. So every
 * LIVE buffer of this client is cleaned and invalidated here, not only those the submission names, and every page of
 * each is walked. The first 4 KiB of each IB is then read for CP_INDIRECT_BUFFER: a target that is not inside a
 * buffer of this client, or that runs past its end, is printed -- that is the "the IB touches more than the buffer
 * holds" case. Loud: one summary line, and at most 8 of each finding.
 */
void
HakiosGPUUserClient::cleanForSubmit(void * space, const uint64_t * addresses, const uint32_t * words, uint32_t count,
    uint32_t * cleaned, uint64_t * bytes, uint32_t * unmapped, uint32_t * shortIbs)
{
	*cleaned = 0;
	*bytes = 0;
	*unmapped = 0;
	*shortIbs = 0;
	for (uint32_t i = 0; i < GPU_BUFFERS; i++) {
		struct gpu_buffer * b = &fBuffers[i];
		uint64_t missing = 0;

		if (b->memory == NULL || b->size == 0) {
			continue;
		}
		if (b->kernel != NULL) {
			/* (dc civac over the kernel view: the same physical lines the GPU reads, then a barrier) */
			hakios_gpu_to_memory(b->kernel, b->size);
			(*cleaned)++;
			*bytes += b->size;
		}
		if (!hakios_gpu_space_covers(space, b->address, b->size, &missing)) {
			if (*unmapped < 8) {
				GPU_LOUD("HakiosGPU: loud: buffer %u at 0x%llx, %llu bytes: page 0x%llx is NOT mapped in this "
				    "client's space\n", i + 1, (unsigned long long) b->address, (unsigned long long) b->size,
				    (unsigned long long) missing);
			}
			(*unmapped)++;
		}
	}
	for (uint32_t c = 0; c < count; c++) {
		uint64_t span = (uint64_t) words[c] * 4, atEnd;
		struct gpu_buffer * host = bufferFor(addresses[c]);
		uint32_t dwords = MIN(words[c], 1024u);
		const uint32_t * ib;
		uint64_t missing = 0;

		if (host == NULL) {
			GPU_LOUD("HakiosGPU: loud: IB %u at 0x%llx, %u words: not inside any of this client's buffers\n", c,
			    (unsigned long long) addresses[c], words[c]);
			continue;
		}
		atEnd = addresses[c] + span;
		if (atEnd > host->address + host->size) {
			if (*shortIbs < 8) {
				GPU_LOUD("HakiosGPU: loud: IB touches 0x%llx beyond buffer end 0x%llx (buffer at 0x%llx, %llu "
				    "bytes)\n", (unsigned long long) atEnd,
				    (unsigned long long) (host->address + host->size), (unsigned long long) host->address,
				    (unsigned long long) host->size);
			}
			(*shortIbs)++;
		}
		if (!hakios_gpu_space_covers(space, addresses[c], span, &missing)) {
			GPU_LOUD("HakiosGPU: loud: IB at 0x%llx: page 0x%llx is NOT mapped in this client's space\n",
			    (unsigned long long) addresses[c], (unsigned long long) missing);
		}
		if (host->kernel == NULL) {
			continue;
		}
		/* (only dwords that are inside the buffer: a short IB is reported above, never read past its memory) */
		dwords = MIN(dwords, (uint32_t)((host->address + host->size - addresses[c]) / 4));
		ib = (const uint32_t *)(host->kernel + (addresses[c] - host->address));
		for (uint32_t k = 0; k + 3 < dwords; k++) {
			uint32_t hdr = ib[k];

			if ((hdr >> 28) != 7 || ((hdr >> 16) & 0x7f) != 0x3f || (hdr & 0x3fff) != 3) {
				continue;
			}
			{
				uint64_t target = (uint64_t) ib[k + 1] | (uint64_t) ib[k + 2] << 32;
				uint32_t twords = ib[k + 3];
				struct gpu_buffer * home = bufferFor(target);

				if (home == NULL) {
					GPU_LOUD("HakiosGPU: loud: IB %u +0x%x: CP_INDIRECT_BUFFER to 0x%llx, %u words: not inside any "
					    "of this client's buffers\n", c, k * 4, (unsigned long long) target, twords);
				} else if (target + (uint64_t) twords * 4 > home->address + home->size) {
					if (*shortIbs < 8) {
						GPU_LOUD("HakiosGPU: loud: IB touches 0x%llx beyond buffer end 0x%llx (chained "
						    "CP_INDIRECT_BUFFER at IB %u +0x%x)\n",
						    (unsigned long long) (target + (uint64_t) twords * 4),
						    (unsigned long long) (home->address + home->size), c, k * 4);
					}
					(*shortIbs)++;
				}
			}
			k += 3;
		}
	}
}

/*
 * One client IB as chunks of at most `max` dwords (a 1 KiB CP fetch), each starting on a PM4 packet boundary so every
 * chunk is a valid command buffer on its own. A packet longer than the target is a chunk by itself. Returns how many
 * dwords were covered (the caller falls back to the whole IB if that is not all of them).
 */
static uint32_t
chunkIb(struct gpu_buffer * host, uint64_t address, uint32_t dwords, uint64_t * xa, uint32_t * xw, uint32_t * n,
    uint32_t maxChunks, uint32_t * largest)
{
	const uint32_t * ib = host != NULL && host->kernel != NULL ?
	    (const uint32_t *)(host->kernel + (address - host->address)) : NULL;
	uint32_t start = 0;

	if (dwords == 0) {
		return 0;
	}
	if (ib == NULL) {
		if (*n < maxChunks) {
			xa[*n] = address;
			xw[*n] = dwords;
			(*n)++;
		}
		return dwords;
	}
	while (start < dwords) {
		uint32_t pc = start, end = start;

		if (*n == maxChunks) {
			break;                  /* (the caller sees start < dwords and uses the whole IB) */
		}
		while (pc < dwords) {
			uint32_t hdr = ib[pc], size;

			if ((hdr >> 28) == 7) {
				size = (hdr & 0x3fff) + 1;
			} else if ((hdr >> 28) == 4) {
				size = (hdr & 0x7f) + 1;
			} else {
				size = 1;
			}
			if (size > dwords - pc) {
				size = dwords - pc;     /* (a truncated last packet: take what is there) */
			}
			if (end != start && pc + size > start + 256) {
				break;                  /* (the 1 KiB target; whole packets only) */
			}
			pc += size;
			end = pc;
		}
		if (end == start) {
			end = MIN(start + 256, dwords); /* (one packet longer than the target) */
		}
		xa[*n] = address + (uint64_t) start * 4;
		xw[*n] = end - start;
		if (end - start > *largest) {
			*largest = end - start;
		}
		(*n)++;
		start = end;
	}
	return start;
}

struct gpu_buffer *
HakiosGPUUserClient::buffer(uint32_t handle)
{
	if (handle == 0 || handle > GPU_BUFFERS || fBuffers[handle - 1].memory == NULL) {
		/* (a program that names a buffer it has given back draws into somebody else's next: worth knowing) */
		if (handle != 0 && fStrangers++ < 16) {
			IOLog("HakiosGPU: buffer %u is asked for and is not there\n", handle);
		}
		return NULL;
	}
	return &fBuffers[handle - 1];
}

/*
 * A handle and addresses of the GPU's for `size` bytes of a memory descriptor, from byte `from`
 * of it on (wired memory; both in whole pages). With the lock held; NULL: there is no room.
 */
struct gpu_buffer *
HakiosGPUUserClient::newBuffer(IOMemoryDescriptor * memory, uint64_t from, uint64_t size, uint32_t flags,
    bool scanout, uint32_t * handle)
{
	struct gpu_buffer * b = NULL;
	bool mapped = true;
	static uint32_t refused;

	/*
	 * The range asked for must be inside the descriptor before its physical
	 * segments are asked for: a surface request names its own offsets, and a
	 * descriptor's getPhysicalSegment() past its end is not a physical
	 * address at all.
	 */
	if (memory == NULL || size == 0 || from > memory->getLength() || size > memory->getLength() - from) {
		if (refused++ < 16) {
			hakios_tl("HakiosGPU: buffer of %llu bytes from %llu in a descriptor of %llu: refused\n", size, from,
			    memory != NULL ? (unsigned long long) memory->getLength() : 0ULL);
		}
		return NULL;
	}
	for (uint32_t n = 0; n < GPU_BUFFERS; n++) {
		uint32_t i = (fNextBuffer + n) % GPU_BUFFERS;

		if (fBuffers[i].memory == NULL) {
			b = &fBuffers[i];
			*handle = i + 1;
			fNextBuffer = i + 1;
			break;
		}
	}
	if (b == NULL || (b->address = hakios_gpu_address(size)) == 0) {
		hakios_tl("HakiosGPU: no %s left for a buffer of %llu bytes\n", b ? "addresses" : "handles", size);
		return NULL;
	}
	/*
	 * (11-19) Each physically contiguous run once, its 4 KB pages entered from it -- the segment was asked for again at
	 * every 4 KB, with gGPULock held: buffers made in 1.8-3.2 ms each while Map started (census c26), the GPU's waits
	 * taking the lock again up to ~3 ms late meanwhile.
	 *
	 * Every run is checked first (hakios_gpu_phys_ok): only kernel-managed
	 * DRAM, or the framebuffer for a scan-out surface, may be entered into
	 * the SMMU. A value in the GPU address window (0x20000000..0x1_00000000)
	 * or in the reserved region below 0x80000000 -- 0x50304000 was one --
	 * used to be entered, and the next IOKit cache flush of that "physical"
	 * range called phystokv_range() and panicked the kernel. Refuse it here,
	 * while it is still a request.
	 */
	uint64_t mapBegan = mach_absolute_time(), mapBudget, pages = 0;

	nanoseconds_to_absolutetime((uint64_t) GPU_MAP_BUDGET_MS * NSEC_PER_MSEC, &mapBudget);
	for (uint64_t offset = 0; offset < size && mapped;) {
		IOByteCount length = 0;
		addr64_t phys = memory->getPhysicalSegment(from + offset, &length, kIOMemoryMapperNone);
		uint64_t run = length >= 4096 ? MIN((uint64_t) length & ~4095ULL, size - offset) : 4096;

		if (phys == 0 || length == 0 || !hakios_gpu_phys_ok(phys, run, scanout)) {
			if (refused++ < 16 || gGPULoud) {
				hakios_tl("HakiosGPU: %s 0x%llx is not kernel memory; refused (buffer %llu bytes, %llu from its "
				    "start, run %llu%s)\n", scanout ? "a scan-out surface's physical address" : "a buffer's physical address",
				    (unsigned long long) phys, size, offset, run, scanout ? ", nor the framebuffer" : "");
			}
			mapped = false;
			break;
		}
		for (uint64_t k = 0; k < run && mapped; k += 4096) {
			if ((++pages & 0xff) == 0 && mach_absolute_time() - mapBegan >= mapBudget) {
				/* A client's buffer taking longer than any real one must not hold gGPULock (and every
				 * GPU wait) for as long as it likes: refuse the rest and let the mapping roll back. */
				static uint32_t slow;

				if (slow++ < 8 || gGPULoud) {
					IOLog("HakiosGPU: a buffer of %llu bytes did not enter the GPU's address space in %u ms "
					    "(%llu pages so far): refused\n", size, GPU_MAP_BUDGET_MS, pages);
				}
				mapped = false;
				break;
			}
			mapped = hakios_gpu_map_in(fSpace, b->address + offset + k, phys + k, flags & MSM_BO_GPU_READONLY);
		}
		offset += run;
	}
	hakios_gpu_mapped_in(fSpace);
	if (!mapped) {
		hakios_gpu_unmap_in(fSpace, b->address, size);
		hakios_gpu_address_free(b->address, size);
		hakios_tl("HakiosGPU: a buffer of %llu bytes cannot be entered into the GPU's address space\n", size);
		return NULL;
	}
	b->size = size;
	b->flags = flags;
	b->seed = 0;
	b->pushed = 0;
	b->seen = false;
	b->fence = 0;
	b->surface = NULL;
	fBufferCount++;
	fBufferBytes += size;
	return b;
}

/* With the lock held. */
void
HakiosGPUUserClient::dropKept(struct gpu_kept * k)
{
	if (k->memory == NULL) {
		return;
	}
	if (hakios_gpu_ready()) {
		hakios_gpu_unmap_in(fSpace, k->address, k->size);
		hakios_gpu_address_free(k->address, k->size);
	}
	releaseLater(k->memory);                        /* (11-19: let go of after gGPULock) */
	k->memory = NULL;
	fKeptBytes -= k->size;
}

/* With the lock held, the GPU done with the buffer: kept if it is worth it (those kept longest make way). */
bool
HakiosGPUUserClient::keep(IOMemoryDescriptor * memory, uint8_t * kernel, uint64_t address, uint64_t size, uint32_t flags)
{
	struct gpu_kept * place = NULL;

	if (gGPUKeep == 0 || size < GPU_KEEP_FROM || size > GPU_KEPT_BYTES / 4 || memory == NULL ||
	    (kernel == NULL && OSDynamicCast(IOBufferMemoryDescriptor, memory) == NULL)) {
		return false;
	}
	for (;;) {
		struct gpu_kept * oldest = NULL;

		place = NULL;
		for (uint32_t i = 0; i < GPU_KEPT; i++) {
			if (fKept[i].memory == NULL) {
				place = place != NULL ? place : &fKept[i];
			} else if (oldest == NULL || fKept[i].since < oldest->since) {
				oldest = &fKept[i];
			}
		}
		if (place != NULL && fKeptBytes + size <= GPU_KEPT_BYTES) {
			break;
		}
		dropKept(oldest);
	}
	place->memory = memory;
	place->kernel = kernel != NULL ? kernel : (uint8_t *) OSDynamicCast(IOBufferMemoryDescriptor, memory)->getBytesNoCopy();
	place->address = address;
	place->size = size;
	place->flags = flags;
	place->since = mach_absolute_time();
	fKeptBytes += size;
	return true;
}

IOReturn
HakiosGPUUserClient::gemNew(struct msm_gem_new * request)
{
	uint64_t size = round_page_64(request->size), began = mach_absolute_time();
	struct gpu_buffer * b;
	IOBufferMemoryDescriptor * memory;

	if (size == 0 || size > GPU_BUFFER_MAX) {
		return kIOReturnBadArgument;
	}
	/* one kept of this size and kind, if there is one (the one kept last: likeliest still in the caches' way) */
	IOLockLock(gGPULock);
	struct gpu_kept * found = NULL;
	uint64_t old;

	nanoseconds_to_absolutetime(GPU_KEPT_SECONDS * NSEC_PER_SEC, &old);
	for (uint32_t i = 0; i < GPU_KEPT; i++) {
		struct gpu_kept * k = &fKept[i];

		if (k->memory != NULL && began - k->since > old) {
			dropKept(k);
		}

		if (k->memory != NULL && k->size == size && k->flags == request->flags && (found == NULL || k->since > found->since)) {
			found = k;
		}
	}
	for (uint32_t n = 0; found != NULL && n < GPU_BUFFERS; n++) {
		uint32_t h = (fNextBuffer + n) % GPU_BUFFERS;

		if (fBuffers[h].memory == NULL) {
			b = &fBuffers[h];
			bzero(b, sizeof(*b));
			b->memory = found->memory;
			b->kernel = found->kernel;
			b->address = found->address;
			b->size = found->size;
			b->flags = found->flags;
			fNextBuffer = h + 1;
			fBufferCount++;
			fBufferBytes += size;
			request->handle = h + 1;
			found->memory = NULL;
			fKeptBytes -= size;
			gGPUStat.given_again++;
			IOLockUnlock(gGPULock);
			if (gGPUKeep == 2) {
				bzero(b->kernel, (size_t) b->size);
			}
			return kIOReturnSuccess;
		}
	}
	IOLockUnlock(gGPULock);
	if (gGPUTestNoMem != 0) {
		uint64_t ns;

		absolutetime_to_nanoseconds(began, &ns);
		if (ns / NSEC_PER_SEC >= gGPUTestNoMem && ns / NSEC_PER_SEC < gGPUTestNoMem + 20ull) {
			hakios_tl("HakiosGPU: gpu_test_nomem: a buffer of %llu bytes refused, as if there were no room for it\n", size);
			return kIOReturnNoMemory;
		}
	}
	/* (the memory comes zeroed, and making it write-combined pushes the zeroes out of the cache) */
	memory = IOBufferMemoryDescriptor::inTaskWithOptions(kernel_task, kIODirectionInOut | kIOMemoryKernelUserShared |
	    (gGPUCached || !gGPUWC ? 0 : kIOMapWriteCombineCache), (vm_size_t) size, PAGE_SIZE);
	if (memory == NULL) {
		/*
		 * No room in the kernel's range for big data buffers (not no memory: 2026-11-03 00:01 it was refused with 3 GB
		 * free). This client's kept buffers are in that range too: they are let go, and it is tried once more.
		 */
		static uint32_t refused;
		uint32_t range = 0, taken = 0, hole = 0;
		uint64_t kept;

		IOLockLock(gGPULock);
		kept = fKeptBytes;
		for (uint32_t i = 0; i < GPU_KEPT; i++) {
			dropKept(&fKept[i]);
		}
		IOLockUnlock(gGPULock);
		if (kept != 0) {
			memory = IOBufferMemoryDescriptor::inTaskWithOptions(kernel_task, kIODirectionInOut | kIOMemoryKernelUserShared |
			    (gGPUCached || !gGPUWC ? 0 : kIOMapWriteCombineCache), (vm_size_t) size, PAGE_SIZE);
		}
		if (refused < 8 || refused % 100 == 0) {
			hakios_data_range(&range, &taken, &hole);
			hakios_tl("HakiosGPU: no room for a buffer of %llu bytes (%u buffers, %llu MB with this client): %s %llu MB kept "
			    "were let go; the kernel's range for big data buffers %u MB, %u taken, the biggest hole %u MB\n", size,
			    fBufferCount, fBufferBytes >> 20, memory != NULL ? "made once this client's" : "refused although its",
			    kept >> 20, range, taken, hole);
		}
		refused++;
		if (memory == NULL) {
			return kIOReturnNoMemory;
		}
	}
	if (gGPUCached) {
		hakios_gpu_to_memory(memory->getBytesNoCopy(), size);
	}

	IOLockLock(gGPULock);
	b = newBuffer(memory, 0, size, request->flags, false, &request->handle);
	if (b != NULL) {
		b->memory = memory;
		b->kernel = (uint8_t *) memory->getBytesNoCopy();
		{
			static bool saidMode;

			if (!saidMode) {
				saidMode = true;
				GPU_LOUD("HakiosGPU: loud: client buffers are %s (gpu_wc=%u, gpu_cached=%u)\n",
				    gGPUCached || !gGPUWC ? "cacheable" : "write-combined", (unsigned)gGPUWC, gGPUCached ? 1 : 0);
			}
		}
		GPU_LOUD("HakiosGPU: loud: GEM buffer %u: %llu bytes, descriptor flags %#x, direction %#x, length %llu, %s\n",
		    request->handle, (unsigned long long) size, memory->getFlags(), memory->getDirection(),
		    (unsigned long long) memory->getLength(), b->kernel != NULL ? "kernel view present" : "NO KERNEL VIEW");
		gGPUStat.made++;
		gGPUStat.making += mach_absolute_time() - began;
	}
	IOLockUnlock(gGPULock);
	if (b == NULL) {
		memory->release();
		return kIOReturnNoMemory;
	}
	return kIOReturnSuccess;
}

/*
 * The memory of an IOSurface as a buffer: its pixels, from the page after the surface's shared
 * state on (MiniIOSurface.h). The surface is held for as long as the buffer is there. A surface
 * that is a buffer of this client's already is that buffer again, as with Linux's handles: so
 * the client must not be giving that buffer back at the same moment (freedreno asks under the
 * lock it gives buffers back under). Asked only to describe (kHakiosDescribe), no buffer is made.
 */
IOReturn
HakiosGPUUserClient::surfaceBuffer(struct hakios_surface * request)
{
	MiniIOSurface * s = MiniIOSurfaceCopy(request->surface);
	struct gpu_buffer * b = NULL;
	IOMemoryDescriptor * memory;
	uint64_t size, began = mach_absolute_time();

	if (s == NULL) {
		return kIOReturnNotFound;
	}
	/*
	 * (11-19, boot-arg gpu_wrap=1) ... unless it begins on a 4 KB boundary (the GPU's pages: this kernel's are 16 KB,
	 * so a 16 KB page's 4, 8 and 12 KB marks are boundaries too) and its rows are a multiple of 64 bytes (what freedreno
	 * takes): census c4 found 13 of the 22 refused so -- the home screen's 87x87 icons, and the 1326 x 1160 / 1326 x 1326
	 * pictures of the app switcher, which the compositor copied and hashed every frame. The GPU then reads the program's
	 * memory in place (held by the surface for its life, prepare()d where it was made, MiniIOSurface.cpp), read-only
	 * if that is how it was held; submit()'s cache pass pushes it like any other surface (the seed, the interval).
	 */
	if (s->client != NULL && s->scanPhys == 0 && gWrapImport && (s->clientAddress & 4095) == 0 &&
	    s->info.bytesPerRow % 64 == 0 && s->info.planeCount == 0) {
		uint64_t wsize = ((uint64_t) s->info.allocSize + 4095) & ~4095ULL;
		uint32_t wflags = s->client->getDirection() == kIODirectionOut ? MSM_BO_GPU_READONLY : 0;

		request->size = wsize;
		request->offset = s->info.offset;
		request->rowBytes = s->info.bytesPerRow;
		request->width = s->info.width;
		request->height = s->info.height;
		request->pixelFormat = s->info.pixelFormat;
		request->planes = s->info.planeCount;
		if (request->handle == kHakiosDescribe) {
			request->handle = 0;
			MiniIOSurfaceDrop(s);
			return kIOReturnSuccess;
		}
		IOLockLock(gGPULock);
		for (uint32_t i = 0; i < GPU_BUFFERS; i++) {
			if (fBuffers[i].memory != NULL && fBuffers[i].surface == s) {
				b = &fBuffers[i];
				request->handle = i + 1;
				break;
			}
		}
		if (b != NULL) {
			MiniIOSurfaceDrop(s);
		} else if ((memory = IOSubMemoryDescriptor::withSubRange(s->client, 0, s->info.allocSize,
		    s->client->getDirection())) != NULL && (b = newBuffer(s->client, 0, wsize, wflags, false,
		    &request->handle)) != NULL) {
			b->memory = memory;
			b->kernel = s->kpixels;
			b->surface = s;
			gGPUStat.surfaces++;
			gGPUStat.wrapped++;
		}
		gGPUStat.taking += mach_absolute_time() - began;
		IOLockUnlock(gGPULock);
		if (b == NULL) {
			OSSafeReleaseNULL(memory);
			MiniIOSurfaceDrop(s);
			return kIOReturnNoMemory;
		}
		return kIOReturnSuccess;
	}
	if (s->client != NULL && s->scanPhys == 0) {
		/*
		 * (memory of a program's own with a surface made around it: not in whole pages, and seldom in rows the GPU takes)
		 * (11-19) said, the first 16 and then one every 30 s: the compositor copies and hashes every such surface with
		 * the processor (eagl.c surface_to_texture / surface_changed: 18% of CA's display thread in the app switcher,
		 * 13% in home flicks, census c1) -- how many of them the GPU could take in place, rows of a multiple of 64 bytes
		 * from wherever in a page they begin, is what this is for.
		 */
		static uint32_t told;
		static uint64_t told_at;
		uint64_t now = mach_absolute_time(), thirty;

		nanoseconds_to_absolutetime(30 * NSEC_PER_SEC, &thirty);
		if (told < 16 || now - told_at >= thirty) {
			told++;
			told_at = now;
			IOLog("HakiosGPU: surface %u (%u x %u, format %#x) wraps a program's memory, %u bytes from a page's start, "
			    "%u bytes a row (%s 64; %u for its pixels): no GPU buffer of it (%u asked so far)\n", s->sid,
			    s->info.width, s->info.height, s->info.pixelFormat, (uint32_t) (s->clientAddress & PAGE_MASK),
			    s->info.bytesPerRow, s->info.bytesPerRow % 64 == 0 ? "a multiple of" : "NOT a multiple of",
			    s->info.width * 4, told);
		}
		MiniIOSurfaceDrop(s);
		return kIOReturnUnsupported;
	}
	/* (a scan-out surface's pixels are a piece of the display's memory of their own, from its start: MiniIOSurface.cpp) */
	IOMemoryDescriptor * pixels = s->scanPhys != 0 ? s->client : s->memory;
	uint64_t from = s->scanPhys != 0 ? 0 : PAGE_SIZE;
	size = round_page_64(s->info.allocSize);
	memory = IOSubMemoryDescriptor::withSubRange(pixels, from, size, kIODirectionInOut);
	if (memory == NULL || size == 0 || size > GPU_BUFFER_MAX) {
		OSSafeReleaseNULL(memory);
		MiniIOSurfaceDrop(s);
		return kIOReturnNoMemory;
	}
	request->size = size;
	request->offset = s->info.offset;
	request->rowBytes = s->info.bytesPerRow;
	request->width = s->info.width;
	request->height = s->info.height;
	request->pixelFormat = s->info.pixelFormat;
	request->planes = s->info.planeCount;
	if (request->handle == kHakiosDescribe) {
		request->handle = 0;
		memory->release();
		MiniIOSurfaceDrop(s);
		return kIOReturnSuccess;
	}

	IOLockLock(gGPULock);
	for (uint32_t i = 0; i < GPU_BUFFERS; i++) {
		if (fBuffers[i].memory != NULL && fBuffers[i].surface == s) {
			b = &fBuffers[i];
			request->handle = i + 1;
			break;
		}
	}
	if (b != NULL) {
		memory->release();
		MiniIOSurfaceDrop(s);
	} else if ((b = newBuffer(pixels, from, size, 0, s->scanPhys != 0, &request->handle)) != NULL) {
		b->memory = memory;
		b->kernel = s->kpixels;
		b->surface = s;
		gGPUStat.surfaces++;
	}
	gGPUStat.taking += mach_absolute_time() - began;
	IOLockUnlock(gGPULock);
	if (b == NULL) {
		memory->release();
		MiniIOSurfaceDrop(s);
		return kIOReturnNoMemory;
	}
	return kIOReturnSuccess;
}

IOReturn
HakiosGPUUserClient::gemInfo(struct msm_gem_info * request)
{
	struct gpu_buffer * b;
	IOReturn ret = kIOReturnSuccess;

	IOLockLock(gGPULock);
	b = buffer(request->handle);
	if (b == NULL) {
		ret = kIOReturnBadArgument;
	} else if (request->info == MSM_INFO_GET_OFFSET) {
		request->value = (uint64_t) request->handle << 32;      /* nobody maps by it here */
	} else if (request->info == MSM_INFO_GET_IOVA) {
		request->value = b->address;
	} else if (request->info == MSM_INFO_GET_FLAGS) {
		request->value = b->flags;
	} else if (request->info != MSM_INFO_SET_NAME) {            /* a name for somebody's debugger: not kept */
		ret = kIOReturnUnsupported;
	}
	IOLockUnlock(gGPULock);
	return ret;
}

IOReturn
HakiosGPUUserClient::submit(struct msm_gem_submit * request)
{
	struct msm_gem_submit_bo * bos = NULL;
	struct msm_gem_submit_cmd * cmds = NULL;
	uint64_t addresses[GPU_SUBMIT_CMDS];
	uint32_t words[GPU_SUBMIT_CMDS], count = 0, histFirst = 0, histAdded = 0;
	uint64_t began, nanos, again, pushed = 0;
	IOReturn ret = kIOReturnBadArgument;

	if (request->nr_cmds == 0 || request->nr_cmds > GPU_SUBMIT_CMDS || request->nr_bos == 0 || request->nr_bos > GPU_SUBMIT_BOS) {
		IOLog("HakiosGPU: a submission of %u command buffers in %u buffers: not taken\n", request->nr_cmds, request->nr_bos);
		return kIOReturnBadArgument;
	}
	bos = IONew(struct msm_gem_submit_bo, request->nr_bos);
	cmds = IONew(struct msm_gem_submit_cmd, request->nr_cmds);
	if (bos == NULL || cmds == NULL) {
		ret = kIOReturnNoMemory;
		goto out;
	}
	if (copyin((user_addr_t) request->bos, bos, request->nr_bos * sizeof(*bos)) != 0 ||
	    copyin((user_addr_t) request->cmds, cmds, request->nr_cmds * sizeof(*cmds)) != 0) {
		hakios_tl("HakiosGPU: submission pointers 0x%llx/0x%llx are not the client's memory; refused\n",
		    (unsigned long long) request->bos, (unsigned long long) request->cmds);
		ret = kIOReturnVMError;
		goto out;
	}
	IOLockLock(gGPULock);
	if (hakios_gpu_space_faulted(fSpace)) {
		/* (this client's work hung the GPU, which was brought back without it: hakios_gpu_recover()) */
		IOLockUnlock(gGPULock);
		ret = kIOReturnNotResponding;
		goto out;
	}
	if (__atomic_load_n(&gScanGuard, __ATOMIC_ACQUIRE) != 0) {
		/* (fb_swap_async) not into the surface on the panel while a newer frame is on its way: see gScanGuard */
		uint32_t guard = __atomic_load_n(&gScanGuard, __ATOMIC_ACQUIRE);
		bool names = false;

		for (uint32_t i = 0; guard != 0 && !names && i < request->nr_bos; i++) {
			struct gpu_buffer * b = buffer(bos[i].handle);

			names = b != NULL && b->surface != NULL && b->surface->sid == guard;
		}
		if (names) {
			uint64_t held = mach_absolute_time();
			AbsoluteTime until;
			bool gaveUp = false;

			IOLockUnlock(gGPULock);
			clock_interval_to_deadline(SCAN_GUARD_MS, kMillisecondScale, &until);
			IOLockLock(gScanGuardLock);
			while (__atomic_load_n(&gScanGuard, __ATOMIC_ACQUIRE) == guard) {
				if (IOLockSleepDeadline(gScanGuardLock, &gScanGuard, until, THREAD_UNINT) == THREAD_TIMED_OUT) {
					gaveUp = __atomic_load_n(&gScanGuard, __ATOMIC_ACQUIRE) == guard;
					break;
				}
			}
			IOLockUnlock(gScanGuardLock);
			IOLockLock(gGPULock);
			gGPUStat.scan_held++;
			gGPUStat.scan_gave_up += gaveUp;
			gGPUStat.scan_holding += mach_absolute_time() - held;
			if (hakios_gpu_space_faulted(fSpace)) {
				IOLockUnlock(gGPULock);
				ret = kIOReturnNotResponding;
				goto out;
			}
		}
	}
	/*
	 * The GPU reads memory and writes memory. What this processor's cache holds of an IOSurface
	 * (somebody has written it, or has read it, as the display's driver does, and the GPU is to
	 * draw into it again) goes out of the cache now: when the surface is said to have changed
	 * (its seed: who writes one is to lock it, and so does a program that has had the GPU draw
	 * into one: userland/src/eagl.c), and in any case once in a few milliseconds, which is once
	 * a frame and not once a submission: not everybody who draws into a surface says so (an
	 * application drawing a picture that is on the screen meanwhile). A surface this program
	 * has mapped, every time. The buffers made here need none of that, unless they are
	 * ordinary memory (gpu_cached=1).
	 */
	began = mach_absolute_time();
	nanoseconds_to_absolutetime((uint64_t) gPushAgainMs * NSEC_PER_MSEC, &again);
	uint64_t wrapAgain;                     /* (no initializer: the gotos to `out` above jump past it) */

	wrapAgain = 0;
	if (gWrapAgainMs != 0) {
		nanoseconds_to_absolutetime((uint64_t) gWrapAgainMs * NSEC_PER_MSEC, &wrapAgain);
	}
	for (uint32_t i = 0; i < request->nr_bos; i++) {
		struct gpu_buffer * b = buffer(bos[i].handle);

		if (b == NULL) {
			continue;
		}
		if (b->surface != NULL && b->surface->scanPhys != 0) {
			/*
			 * A surface in a scan-out slot (CoreAnimation's frames, the display's engine scans them out
			 * as they are) is write-combined wherever it is mapped (MiniIOSurface addRef()): nothing of
			 * it is ever in this processor's cache, and pushing its 11 MB out line by line on every
			 * submission was the most of the render server's time in the kernel (prof=1).
			 */
			continue;
		}
		if (b->surface != NULL) {
			/* (11-19) less the moves that said a GPU drew the pixels (MiniIOSurface.h drawn_moves, eagl.c gl_drawn_seed):
			 * no processor wrote those, nothing of them is in a cache. (Read apart, a move between the two reads only
			 * pushes once too often.) */
			uint32_t seed = b->surface->shared()->seed - b->surface->drawn_moves;
			/* (11-19) a surface around a program's memory, a GPU buffer since gpu_wrap=1: gpu_wrap_ms's interval */
			uint64_t again_here = b->surface->client != NULL && wrapAgain != 0 ? wrapAgain : again;

			if (seed == b->seed && !b->seen && began - b->pushed < again_here &&
			    (!gPushWrite || !(bos[i].flags & MSM_SUBMIT_BO_WRITE))) {
				continue;
			}
			/*
			 * (11-19, boot-arg gpu_push_gpuonly=1) A surface said to be touched by GPUs alone (MiniIOSurface.h gpu_only: a
			 * CAMetalLayer drawable, said by libhakios.metal) has no writer that keeps quiet: the interval is for those,
			 * and is not its reason. Its seed moving and this program mapping it still are.
			 */
			if (gPushGPUOnly && b->surface->gpu_only && seed == b->seed && !b->seen &&
			    (!gPushWrite || !(bos[i].flags & MSM_SUBMIT_BO_WRITE))) {
				gGPUStat.gpuonly_skips++;
				gGPUStat.gpuonly_bytes += b->size;
				continue;
			}
			/* (11-19) why, the first reason that holds: the seed moved, mapped by this program, the interval, named for
			 * writing -- for the 5-s line, to know which rule the pushes that are left come from */
			unsigned why = seed != b->seed ? 0 : b->seen ? 1 : began - b->pushed >= again_here ? 3 : 2;

			gGPUStat.push_n[why]++;
			gGPUStat.push_bytes[why] += b->size;
			b->seed = seed;
			b->pushed = began;
			gGPUStat.pushes++;
			if (b->size > gGPUStat.biggest_push) {
				gGPUStat.biggest_push = b->size;
			}
		} else if (!b->seen || !gGPUCached) {
			continue;
		}
		hakios_gpu_to_memory(b->kernel, b->size);
		gGPUStat.flushed += b->size;
	}
	/*
	 * What the program wrote through its mapping must be in memory before the core
	 * reads it: a submission is not the place to trust a cache mode. Command buffers
	 * above all -- the core follows them, and a stale one hangs it before it can
	 * write this submission's fence (the client then waits out its patience).
	 */
	for (uint32_t i = 0; i < request->nr_bos; i++) {
		struct gpu_buffer * b = buffer(bos[i].handle);

		if (b == NULL || b->kernel == NULL || b->size == 0) {
			continue;
		}
		hakios_gpu_to_memory(b->kernel, b->size);
		pushed += b->size;
	}
	GPU_LOUD("HakiosGPU: loud: submit: pushed %llu bytes of %u buffers to memory before the core reads them\n",
	    (unsigned long long) pushed, request->nr_bos);
	hakios_gpu_to_memory(NULL, 0);                 /* (and what was written last is in memory: a barrier) */
	gGPUStat.flushing += mach_absolute_time() - began;
	gGPUStat.buffers += request->nr_bos;
	/*
	 * For the hang dump: THIS submission's first command buffer with words in it (a zero-length one is a
	 * fence-only submit and has nothing to read). Cleared here so a later hang cannot dump a buffer from an
	 * earlier submission -- which is exactly what the second submission of a boot needs named.
	 */
	gLastIb = NULL;
	gLastIbWords = 0;
	gLastIbAddress = 0;
	histFirst = gIbNext;
	histAdded = 0;
	for (uint32_t i = 0; i < request->nr_cmds; i++) {
		struct gpu_buffer * b = cmds[i].submit_idx < request->nr_bos ? buffer(bos[cmds[i].submit_idx].handle) : NULL;

		if (cmds[i].type != MSM_SUBMIT_CMD_BUF) {
			continue;                               /* the other kinds are for a GPU shared between address spaces */
		}
		/* (a zero-length command buffer is emitted as Build A did: the core takes a 0-length indirect buffer as a no-op) */
		GPU_LOUD("HakiosGPU: loud: cmd %u: buffer %u, offset %u, size %u bytes (%u words), type %u, relocs %u\n",
		    i, cmds[i].submit_idx, cmds[i].submit_offset, cmds[i].size, cmds[i].size / 4, cmds[i].type,
		    cmds[i].nr_relocs);
		if (b == NULL || cmds[i].nr_relocs != 0 || (cmds[i].size & 3) || (cmds[i].submit_offset & 3) ||
		    (uint64_t) cmds[i].submit_offset + cmds[i].size > b->size) {
			IOLog("HakiosGPU: command buffer %u of a submission: buffer %u, offset %u, %u bytes, %u relocations: not taken\n",
			    i, cmds[i].submit_idx, cmds[i].submit_offset, cmds[i].size, cmds[i].nr_relocs);
			IOLockUnlock(gGPULock);
			goto out;
		}
		addresses[count] = b->address + cmds[i].submit_offset;
		words[count++] = cmds[i].size / 4;
		if (gLastIb == NULL && b->kernel != NULL && cmds[i].size != 0) {
			gLastIb = b->kernel + cmds[i].submit_offset;
			gLastIbWords = cmds[i].size / 4;
			gLastIbAddress = b->address + cmds[i].submit_offset;
		}
		/* (the bytes, for the stall's comparison with the last IB that completed) */
		if (b->kernel != NULL && cmds[i].size != 0) {
			uint32_t keep = MIN((uint32_t) cmds[i].size, (uint32_t) IB_KEEP);
			struct ib_history_entry * h = &gIbHistory[gIbNext];

			h->address = b->address + cmds[i].submit_offset;
			h->words = cmds[i].size / 4;
			h->fence = 0;
			h->bytes = keep;
			memcpy(h->copy, b->kernel + cmds[i].submit_offset, keep);
			gIbNext = (gIbNext + 1) % IB_HISTORY;
			histAdded++;
		}
	}
	GPU_LOUD("HakiosGPU: loud: submit: client fence field %u, %u command buffers at", request->fence, count);
	if (gGPULoud && count != 0) {
		for (uint32_t i = 0; i < count; i++) {
			IOLog(" %#llx:%u", addresses[i], words[i]);
		}
		IOLog("\n");
	}
	GPU_LOUD("HakiosGPU: loud: submit: this client's space %p, context %u, root %#llx; %u IBs; the core will run it in "
	    "the space the line below names\n", fSpace, hakios_gpu_space_context(fSpace),
	    (unsigned long long) hakios_gpu_space_root(fSpace), count);
	if (gGPULoud) {
		for (uint32_t i = 0; i < request->nr_bos; i++) {
			struct gpu_buffer * b = buffer(bos[i].handle);

			if (b != NULL) {
				IOLog("HakiosGPU: loud: BO %u: handle %u, GPU 0x%llx, %llu bytes, flags %#x\n", i,
				    bos[i].handle, b->address, (unsigned long long) b->size, bos[i].flags);
			}
		}
		for (uint32_t i = 0; i < count; i++) {
			struct gpu_buffer * b = cmds[i].submit_idx < request->nr_bos ? buffer(bos[cmds[i].submit_idx].handle) : NULL;
			const uint32_t * cmd = b != NULL && b->kernel != NULL ?
			    (const uint32_t *)(b->kernel + cmds[i].submit_offset) : NULL;
			uint32_t show = MIN(words[i], 64u);

			/*
			 * 64 dwords, not 16: a CP IB1 prefetch is 256 dwords, so a stop "256 dwords in" can hide
			 * its cause in the first 1 KiB (DIFF-SUBMIT.md, #6). Then every indirect buffer the walk
			 * finds in that window and where it points -- freedreno chains the gmem ring to its
			 * restore and draw rings, and an address that is not mapped is read as zero (SERVE_AFTER_FAULT).
			 */
			IOLog("HakiosGPU: loud: IB %u at 0x%llx, %u words:", i, addresses[i], words[i]);
			for (uint32_t k = 0; cmd != NULL && k < show; k++) {
				IOLog(" %08x", cmd[k]);
			}
			IOLog("%s\n", words[i] > show ? " ..." : "");
			for (uint32_t k = 0; cmd != NULL && k + 3 < MIN(words[i], 256u); k++) {
				uint32_t header = cmd[k];

				if ((header >> 28) == 7 && ((header >> 16) & 0x7f) == 0x3f &&
				    (header & 0x3fff) == 3) {
					IOLog("HakiosGPU: loud: IB %u: CP_INDIRECT_BUFFER at +%u -> 0x%llx, %u words\n", i, k,
					    (unsigned long long) cmd[k + 1] | (unsigned long long) cmd[k + 2] << 32,
					    cmd[k + 3]);
					k += 3;
				}
			}
		}
	}
	{
		uint32_t cCleaned = 0, cUnmapped = 0, cShort = 0;
		uint64_t cBytes = 0;
		const uint64_t * useAddr = addresses;
		const uint32_t * useWords = words;
		uint32_t useCount = count, chunks = 0, largest = 0;
		bool chunked = false;

		/* (every live buffer of this client, not only the ones this submission names) */
		cleanForSubmit(fSpace, addresses, words, count, &cCleaned, &cBytes, &cUnmapped, &cShort);
		if (gGPUChunks != 0 && count != 0) {
			/*
			 * gpu_ib_chunks=1 (the chunk experiment): the same command buffers as N CP_INDIRECT_BUFFER packets of at
			 * most 256 dwords each, cut on PM4 packet boundaries. If a slice of the CP's 1 KiB fetch is what parks
			 * the front end, these all run; if the first one parks too, chunking is not the cause.
			 */
			static uint64_t xAddr[64];        /* (the experiment's bound) */
			static uint32_t xWords[64];
			bool whole = true;

			for (uint32_t i = 0; i < count && whole; i++) {
				struct gpu_buffer * host = bufferFor(addresses[i]);
				uint32_t before = chunks;

				whole = chunkIb(host, addresses[i], words[i], xAddr, xWords, &chunks, 64,
				    &largest) == words[i] && chunks != before;
			}
			if (whole && chunks != 0) {
				useAddr = xAddr;
				useWords = xWords;
				useCount = chunks;
				chunked = true;
			}
		}
		request->fence = hakios_gpu_submit_in(fSpace, useAddr, useWords, useCount);
		GPU_LOUD("HakiosGPU: loud: submission %u: cleaned %u buffers (%llu KiB) and invalidated them before the ring; "
		    "%u with an unmapped page, %u IB(s) past a buffer's end\n", request->fence, cCleaned,
		    (unsigned long long)(cBytes >> 10), cUnmapped, cShort);
		if (gGPUChunks != 0) {
			IOLog("adreno: loud: submission %u: %u chunk(s) of <=256 dwords (%u command buffer(s), largest %u "
			    "dwords)%s\n", request->fence, useCount, count, largest,
			    chunked ? "" : ": NOT chunked (would not fit 64)");
		}
	}
	for (uint32_t k = 0; k < histAdded; k++) {
		gIbHistory[(histFirst + k) % IB_HISTORY].fence = request->fence;
	}
	if (request->fence != 0) {
		fLastFence = request->fence;
	}
	GPU_LOUD("HakiosGPU: loud: submit -> fence %u, fence word %u (wanted %u)\n", request->fence,
	    hakios_gpu_fence_word(), request->fence);
	if (gpu_log && request->fence != 0) {
		/* "tl: Q FENCE at US: N buffers, B of 4 MB or more, W words of commands": what was given (tl: q: what it took) */
		uint32_t big = 0, all_words = 0;
		uint64_t ns;

		for (uint32_t i = 0; i < request->nr_bos; i++) {
			struct gpu_buffer * b = buffer(bos[i].handle);

			big += b != NULL && b->size >= (4u << 20);
		}
		for (uint32_t i = 0; i < count; i++) {
			all_words += words[i];
		}
		absolutetime_to_nanoseconds(mach_absolute_time(), &ns);
		hakios_tl("tl: Q %u at %llu: %u buffers, %u big, %u words\n", request->fence, ns / 1000, request->nr_bos, big, all_words);
	}
	if (request->flags & MSM_SUBMIT_FENCE_FD_OUT) {
		request->fence_fd = -1;
	}
	/*
	 * The surfaces named are being drawn into, or read, until this submission is done: the
	 * display's driver waits for that before it puts one on the panel (MiniIOSurfaceDrawn()).
	 * (freedreno names every buffer for reading and writing alike, so which it is cannot be
	 * told; the last submission of a frame names the surface the frame is drawn into.)
	 */
	for (uint32_t i = 0; request->fence != 0 && i < request->nr_bos; i++) {
		struct gpu_buffer * b = buffer(bos[i].handle);

		if (b != NULL) {
			b->fence = request->fence;
			if (b->surface != NULL) {
				b->surface->drawn = request->fence;
				if (bos[i].flags & MSM_SUBMIT_BO_WRITE) {
					b->surface->gpu_written = true;
				}
			}
		}
	}
	reap();
	if (request->fence == 0 && !gGPUReported) {
		gGPUReported = true;
		hakios_gpu_report("the ring is full");
	}
	if (fSubmits++ < 4) {
		/* (addresses and words are only set up to `count`: with no command buffer, the first would be stack garbage) */
		IOLog("HakiosGPU: submission %u: %u command buffers, the first at %#llx, %u words\n", request->fence, count,
		    count != 0 ? addresses[0] : 0ull, count != 0 ? words[0] : 0u);
	}
	/* every five seconds in which something was submitted: how much, and what it cost here */
	gGPUStat.submissions++;
	gGPUStat.commands += count;
	if (gGPUStat.since == 0) {
		gGPUStat.since = began;
	}
	absolutetime_to_nanoseconds(mach_absolute_time() - gGPUStat.since, &nanos);
	if (nanos >= 5 * NSEC_PER_SEC) {
		uint64_t flushing, waiting, taking, worked;
		uint32_t timed, by[7];

		absolutetime_to_nanoseconds(gGPUStat.flushing, &flushing);
		absolutetime_to_nanoseconds(gGPUStat.waiting, &waiting);
		absolutetime_to_nanoseconds(gGPUStat.taking, &taking);
		hakios_gpu_worked(&worked, &timed, by);
		uint64_t making;

		absolutetime_to_nanoseconds(gGPUStat.making, &making);
		uint64_t invalidating;

		absolutetime_to_nanoseconds(gGPUStat.invalidating, &invalidating);
		IOLog("HakiosGPU: buffers: %u made in %llu us each, %u kept ones given again (%llu MB kept); %u surfaces out of the "
		    "cache before they were shown, in %llu us each; %u surfaces pushed for submissions, the biggest %llu KB\n",
		    gGPUStat.made, gGPUStat.made ? making / NSEC_PER_USEC / gGPUStat.made : 0, gGPUStat.given_again,
		    fKeptBytes >> 20, gGPUStat.invalidated,
		    gGPUStat.invalidated ? invalidating / NSEC_PER_USEC / gGPUStat.invalidated : 0, gGPUStat.pushes,
		    gGPUStat.biggest_push >> 10);
		/* (11-19) which rule pushed them: the seed moved / mapped by the program / gpu_push_ms's interval / named for writing */
		IOLog("HakiosGPU: surfaces pushed for: the seed moved %u (%llu MB), mapped by the program %u (%llu MB), the %u ms "
		    "interval %u (%llu MB), named for writing %u (%llu MB); interval pushes left out, GPU-only: %u (%llu MB); "
		    "surfaces around a program's memory taken as buffers: %u\n",
		    gGPUStat.push_n[0], gGPUStat.push_bytes[0] >> 20, gGPUStat.push_n[1], gGPUStat.push_bytes[1] >> 20, gPushAgainMs,
		    gGPUStat.push_n[3], gGPUStat.push_bytes[3] >> 20, gGPUStat.push_n[2], gGPUStat.push_bytes[2] >> 20,
		    gGPUStat.gpuonly_skips, gGPUStat.gpuonly_bytes >> 20, gGPUStat.wrapped);
		if (gGPUStat.freed != 0) {
			uint64_t freeing;

			absolutetime_to_nanoseconds(gGPUStat.freeing, &freeing);
			IOLog("HakiosGPU: %u buffers given back, %llu us each with the lock held (their memory let go of after it)\n",
			    gGPUStat.freed, freeing / NSEC_PER_USEC / gGPUStat.freed);
		}
		if (gGPUStat.scan_held != 0) {
			uint64_t holding;

			absolutetime_to_nanoseconds(gGPUStat.scan_holding, &holding);
			IOLog("HakiosGPU: %u submissions waited for the surface on the panel to be replaced (fb_swap_async), %llu us "
			    "each; %u gave up after %u ms\n", gGPUStat.scan_held, holding / NSEC_PER_USEC / gGPUStat.scan_held,
			    gGPUStat.scan_gave_up, SCAN_GUARD_MS);
		}
		IOLog("HakiosGPU: %u submissions in %llu ms: %u command buffers and %u buffers named, %llu KB out of the cache "
		    "in %llu us a submission; the GPU worked %llu us on each of %u (%u under 0.1 ms, %u under 0.25, %u under 0.5, "
		    "%u under 1, %u under 2, %u under 4, %u longer; %llu ms in all); %u waits of %llu us, %u over before they "
		    "began; %u IOSurfaces taken as buffers in %llu us each; %u buffers, %llu MB\n",
		    gGPUStat.submissions, nanos / NSEC_PER_MSEC, gGPUStat.commands, gGPUStat.buffers,
		    (gGPUStat.flushed >> 10) / gGPUStat.submissions, flushing / NSEC_PER_USEC / gGPUStat.submissions,
		    timed ? worked / timed : 0, timed, by[0], by[1], by[2], by[3], by[4], by[5], by[6], worked / 1000,
		    gGPUStat.waits, gGPUStat.waits ? waiting / NSEC_PER_USEC / gGPUStat.waits : 0, gGPUStat.over,
		    gGPUStat.surfaces, gGPUStat.surfaces ? taking / NSEC_PER_USEC / gGPUStat.surfaces : 0, fBufferCount,
		    fBufferBytes >> 20);
		uint64_t irqs, empty;

		hakios_gpu_irq_counts(&irqs, &empty);
		uint64_t missedLate;

		absolutetime_to_nanoseconds(gGPUStat.irq_missed_late, &missedLate);
		if (irqs != gIrqSeen || gGPUStat.irq_woken != 0 || gGPUStat.irq_timed != 0) {
			IOLog("HakiosGPU: the 3D core's interrupt: %llu arrived (%llu without a submission's end); the waits slept %u times "
			    "until it and %u times until their 2 ms look (%u of those found the fence done: interrupts lost); %u looks "
			    "0.3 ms on, for waits begun just after an interrupt, %u of them found the fence; of the lost: %u slept "
			    "through an interrupt, %u had one after the deadline (the look %llu us after it on average), %u found "
			    "the core's bit set (raised, not taken), %u neither%s\n",
			    irqs - gIrqSeen, empty - gIrqEmptySeen, gGPUStat.irq_woken, gGPUStat.irq_timed, gGPUStat.irq_missed,
			    gGPUStat.irq_soon, gGPUStat.irq_soon_done, gGPUStat.irq_missed_woke, gGPUStat.irq_missed_after,
			    gGPUStat.irq_missed ? missedLate / NSEC_PER_USEC / gGPUStat.irq_missed : 0, gGPUStat.irq_missed_raised,
			    gGPUStat.irq_missed - gGPUStat.irq_missed_woke - gGPUStat.irq_missed_after - gGPUStat.irq_missed_raised,
			    hakios_gpu_irq_ready() ? "" : "; NOW LOOKING AS BEFORE (the line was let go of)");
			gIrqSeen = irqs;
			gIrqEmptySeen = empty;
		}
		uint32_t lateN;
		uint64_t lateSched, lateLock;

		hakios_gpu_irq_late(&lateN, &lateSched, &lateLock);
		if (lateN != 0) {
			/* (11-19, census c24: those looks 1.1-3.4 ms after their deadlines) a core, or the lock? */
			absolutetime_to_nanoseconds(lateSched, &lateSched);
			absolutetime_to_nanoseconds(lateLock, &lateLock);
			IOLog("HakiosGPU: %u sleeps of the waits ran out: back on a core %llu us after the deadline, then %llu us for "
			    "the lock, on average\n", lateN, lateSched / NSEC_PER_USEC / lateN, lateLock / NSEC_PER_USEC / lateN);
		}
		bzero(&gGPUStat, sizeof(gGPUStat));
	}
	IOLockUnlock(gGPULock);
	ret = request->fence != 0 ? kIOReturnSuccess : kIOReturnTimeout;
out:
	if (bos != NULL) {
		IODelete(bos, struct msm_gem_submit_bo, request->nr_bos);
	}
	if (cmds != NULL) {
		IODelete(cmds, struct msm_gem_submit_cmd, request->nr_cmds);
	}
	return ret;
}

/* Pixels of the caller's (32 bits each, blue first) copied to the panel: for a test to show what it has drawn. */
IOReturn
HakiosGPUUserClient::show(const struct hakios_show * request)
{
	uint64_t size = (uint64_t) request->rowBytes * request->height;
	uint8_t * pixels;
	uint32_t flags = request->pad;
	IOReturn ret = kIOReturnSuccess;

	if (request->width == 0 || request->width > 4096 || request->height == 0 || request->height > 4096 ||
	    request->rowBytes < 4 * request->width) {
		return kIOReturnBadArgument;
	}
	/* (11-16, oosexgang 7822f30) rowBytes is the caller's own number: no more than a buffer may be */
	if (size > GPU_BUFFER_MAX) {
		return kIOReturnBadArgument;
	}
	if ((flags & ~1u) != 0) {
		GPU_LOUD("HakiosGPU: loud: panel copy flags %#x: only bit 0 (a bottom-up source) is used\n", flags);
		flags &= 1u;
	}
	/*
	 * The surface's own pitch and height, not a guess from its width: a GPU surface aligned to 64 bytes has
	 * rowBytes 4352 for 1080 pixels (see TARGET_ROW in hakios.adreno.c), a packed CPU image 4320. show() hands
	 * both through verbatim, and `flags & 1` says the rows are bottom-up (a GL render target as it lies).
	 */
	GPU_LOUD("HakiosGPU: loud: panel copy %ux%u, %u bytes a row%s (%llu bytes)\n", request->width, request->height,
	    request->rowBytes, (flags & 1u) ? ", bottom-up" : ", top-down", (unsigned long long) size);
	pixels = (uint8_t *) IOMallocData(size);
	if (pixels == NULL) {
		return kIOReturnNoMemory;
	}
	if (copyin((user_addr_t) request->pixels, pixels, size) != 0) {
		hakios_tl("HakiosGPU: panel pixels 0x%llx are not the client's memory; refused\n",
		    (unsigned long long) request->pixels);
		ret = kIOReturnVMError;
	} else {
		MiniIOMobileFramebufferShow(pixels, request->width, request->height, request->rowBytes, flags);
	}
	IOFreeData(pixels, size);
	gPanelShows++;
	return ret;
}

/*
 * Every page of a buffer must have its own physical memory before the client's
 * mapping can be backed for the whole length: a mapping with a hole faults with
 * SIGBUS on the client's first touch. (A short map is what a 4 MB GEM buffer
 * showed after the first success: the ioctls were fine, the user mapping was
 * not.) With gGPULock held.
 */
static bool
gpuBufferMappable(struct gpu_buffer * b, uint64_t * bad)
{
	for (uint64_t offset = 0; offset < b->size;) {
		IOByteCount length = 0;
		addr64_t phys = b->memory->getPhysicalSegment(offset, &length, kIOMemoryMapperNone);

		if (phys == 0 || length == 0) {
			*bad = offset;
			return false;
		}
		offset += length;
	}
	return true;
}

IOReturn
HakiosGPUUserClient::clientMemoryForType(UInt32 type, IOOptionBits * options, IOMemoryDescriptor ** memory)
{
	struct gpu_buffer * b;
	IOReturn ret = kIOReturnBadArgument;
	uint64_t length = 0, bad = 0;

	if (memory == NULL || options == NULL) {
		return kIOReturnBadArgument;
	}
	IOLockLock(gGPULock);
	b = buffer(type);
	if (b == NULL) {
		GPU_LOUD("HakiosGPU: loud: map type %u -> no such buffer\n", type);
	} else if (b->memory == NULL || b->size == 0) {
		GPU_LOUD("HakiosGPU: loud: map type %u -> buffer has no memory (%llu bytes)\n", type,
		    (unsigned long long) b->size);
		ret = kIOReturnNoSpace;
	} else if ((length = b->memory->getLength()) < b->size) {
		GPU_LOUD("HakiosGPU: loud: map type %u -> descriptor %llu bytes, buffer %llu: refused\n", type,
		    (unsigned long long) length, (unsigned long long) b->size);
		ret = kIOReturnNoSpace;
	} else if (!gpuBufferMappable(b, &bad)) {
		GPU_LOUD("HakiosGPU: loud: map type %u -> page at offset %llu has no memory: refused\n", type,
		    (unsigned long long) bad);
		ret = kIOReturnNoSpace;
	} else {
		b->memory->retain();
		b->seen = true;
		*memory = b->memory;
		*options = 0;
		ret = kIOReturnSuccess;
		GPU_LOUD("HakiosGPU: loud: map type %u -> %llu bytes (buffer %llu), descriptor flags %#x, direction %#x\n",
		    type, (unsigned long long) b->size, (unsigned long long) length, b->memory->getFlags(),
		    b->memory->getDirection());
	}
	IOLockUnlock(gGPULock);
	if (ret != kIOReturnSuccess) {
		hakios_tl("HakiosGPU: map of buffer %u refused (%#x): %s\n", type, ret,
		    b == NULL ? "no such buffer" : "not backed for the whole length");
	}
	return ret;
}

IOReturn
HakiosGPUUserClient::externalMethod(uint32_t selector, IOExternalMethodArguments * args,
    IOExternalMethodDispatch * dispatch, OSObject * target, void * reference)
{
	union {
		struct msm_param param;
		struct msm_gem_new gemNew;
		struct msm_gem_info gemInfo;
		struct msm_gem_cpu_prep cpuPrep;
		struct msm_gem_submit submit;
		struct msm_wait_fence waitFence;
		struct msm_gem_madvise madvise;
		struct msm_submitqueue queue;
		struct msm_submitqueue_query query;
		struct drm_gem_close close;
		struct hakios_surface surface;
		struct hakios_show show;
	} r;
	size_t size = args->structureInputSize;
	struct gpu_buffer * b;
	IOReturn ret = kIOReturnSuccess;
	uint64_t zero = 0, patience, waitBegan;
	uint32_t waitFence;

	if (args->structureInput == NULL || size > sizeof(r) || fBuffers == NULL) {
		return kIOReturnBadArgument;
	}
	if (!hakios_gpu_ready() && selector != kHakiosShow) {
		static uint32_t unready;

		if (unready++ < 8) {
			hakios_tl("HakiosGPU: request %#x while the GPU is not ready: refused\n", selector);
		}
		return kIOReturnNotReady;                       /* given back: the run is ending */
	}
	bzero(&r, sizeof(r));
	memcpy(&r, args->structureInput, size);
	uint64_t loudBegan = gGPULoud ? mach_absolute_time() : 0;

	if (gGPULoud) {
		switch (selector) {
		case kMsmGetParam:
			IOLog("HakiosGPU: loud: request 0x40 GET_PARAM %u (pipe %u), %zu bytes\n", r.param.param, r.param.pipe, size);
			break;
		case kMsmSetParam:
			IOLog("HakiosGPU: loud: request 0x41 SET_PARAM %u, %zu bytes\n", r.param.param, size);
			break;
		case kMsmGemNew:
			IOLog("HakiosGPU: loud: request 0x42 GEM_NEW %llu bytes, flags %#x\n",
			    (unsigned long long) r.gemNew.size, r.gemNew.flags);
			break;
		case kMsmGemInfo:
			IOLog("HakiosGPU: loud: request 0x43 GEM_INFO handle %u, info %u\n", r.gemInfo.handle, r.gemInfo.info);
			break;
		case kMsmGemCpuPrep:
			IOLog("HakiosGPU: loud: request 0x44 GEM_CPU_PREP handle %u, op %#x, timeout %lld.%09lld\n", r.cpuPrep.handle,
			    r.cpuPrep.op, r.cpuPrep.timeout.seconds, r.cpuPrep.timeout.nanoseconds);
			break;
		case kMsmGemSubmit:
			IOLog("HakiosGPU: loud: request 0x46 GEM_SUBMIT %u buffers, %u commands, flags %#x, queue %u\n",
			    r.submit.nr_bos, r.submit.nr_cmds, r.submit.flags, r.submit.queueid);
			break;
		case kMsmWaitFence:
			IOLog("HakiosGPU: loud: request 0x47 WAIT_FENCE %u, flags %#x, timeout %lld.%09lld\n", r.waitFence.fence,
			    r.waitFence.flags, r.waitFence.timeout.seconds, r.waitFence.timeout.nanoseconds);
			break;
		case kMsmGemMadvise:
			IOLog("HakiosGPU: loud: request 0x48 GEM_MADVISE handle %u, madv %u\n", r.madvise.handle, r.madvise.madv);
			break;
		case kDrmGemClose:
			IOLog("HakiosGPU: loud: request 0x09 GEM_CLOSE handle %u\n", r.close.handle);
			break;
		case kHakiosSurface:
			IOLog("HakiosGPU: loud: request 0x7e SURFACE %u, handle %#x\n", r.surface.surface, r.surface.handle);
			break;
		case kHakiosShow:
			if (gPanelShows < 2) {
				IOLog("HakiosGPU: loud: request 0x7f SHOW %u x %u, %u bytes a row, flags %#x\n", r.show.width,
				    r.show.height, r.show.rowBytes, r.show.pad);
			}
			break;
		default:
			IOLog("HakiosGPU: loud: request %#x, %zu bytes\n", selector, size);
			break;
		}
	}

	switch (selector) {
	case kMsmGetParam:
		ret = hakios_gpu_parameter(r.param.param, &r.param.value) ? kIOReturnSuccess : kIOReturnBadArgument;
		break;
	case kMsmSetParam:                              /* the program's name, for Linux's lists of who uses the GPU */
	case kMsmGemCpuFini:
	case kMsmSubmitQueueClose:
		break;
	case kMsmGemNew:
		ret = gemNew(&r.gemNew);
		break;
	case kMsmGemInfo:
		ret = gemInfo(&r.gemInfo);
		break;
	case kMsmGemCpuPrep:                            /* is the GPU done with a buffer: with all it has been given, here */
		waitBegan = mach_absolute_time();
		IOLockLock(gGPULock);
		patience = (r.cpuPrep.op & MSM_PREP_NOSYNC) ? 0 : millisecondsUntil(&r.cpuPrep.timeout);
		if (patience > GPU_CLIENT_PATIENCE_MS) {
			GPU_LOUD("HakiosGPU: loud: CPU_PREP handle %u asked to wait %llu ms: bounded to %u\n", r.cpuPrep.handle,
			    patience, GPU_CLIENT_PATIENCE_MS);
			patience = GPU_CLIENT_PATIENCE_MS;
		}
		/*
		 * Wait for the fence of THIS buffer, not for whatever the GPU was given last: one client's
		 * hung submission must not make another client's first map wait (and then fail) at all.
		 * A buffer that has never been submitted has fence 0, which is done.
		 */
		b = buffer(r.cpuPrep.handle);
		if (b == NULL) {
			IOLockUnlock(gGPULock);
			ret = kIOReturnBadArgument;
			break;
		}
		/*
		 * A buffer that has never been submitted has fence 0, which the primitive
		 * reports as done -- so a read of a surface whose draw has not completed
		 * would return at once (the "0 ms glFinish, zeros" we measured). The
		 * reference waits on the last submission the GPU was given
		 * (hakios_gpu_last()) in exactly this case; so do we.
		 */
		waitFence = b->fence != 0 ? b->fence : hakios_gpu_last();
		if (!gpuWait(waitFence, patience)) {
			/* (a blocking prep that timed out is ETIMEDOUT, as Linux's msm; only NOSYNC says EBUSY) */
			ret = (r.cpuPrep.op & MSM_PREP_NOSYNC) ? kIOReturnBusy : kIOReturnTimeout;
			if (patience == 0 && !(r.cpuPrep.op & MSM_PREP_NOSYNC)) {
				waitOver(&r.cpuPrep.timeout, waitFence);
			}
		}
		IOLockUnlock(gGPULock);
		slowWait("cpu-prep", waitBegan);
		break;
	case kMsmGemSubmit:
		ret = submit(&r.submit);
		break;
	case kMsmWaitFence:
		waitBegan = mach_absolute_time();
		IOLockLock(gGPULock);
		/* (a fence not yet given out is never reached: refused, not waited for -- the wait would end in a report) */
		if ((int32_t)(r.waitFence.fence - hakios_gpu_last()) > 0) {
			IOLockUnlock(gGPULock);
			ret = kIOReturnBadArgument;
			break;
		}
		patience = millisecondsUntil(&r.waitFence.timeout);
		if (patience > GPU_CLIENT_PATIENCE_MS) {
			GPU_LOUD("HakiosGPU: loud: WAIT_FENCE %u asked to wait %llu ms: bounded to %u\n", r.waitFence.fence,
			    patience, GPU_CLIENT_PATIENCE_MS);
			patience = GPU_CLIENT_PATIENCE_MS;
		}
		if (!gpuWait(r.waitFence.fence, patience)) {
			ret = kIOReturnTimeout;
			if (patience == 0) {
				waitOver(&r.waitFence.timeout, r.waitFence.fence);
			}
		} else if (hakios_gpu_fence_failed(r.waitFence.fence)) {
			ret = kIOReturnNotResponding;   /* (lost when the hung GPU was brought back) */
		}
		IOLockUnlock(gGPULock);
		slowWait("fence", waitBegan);
		break;
	case kMsmGemMadvise:
		r.madvise.retained = 1;
		break;
	case kMsmSubmitQueueNew:
		r.queue.id = ++fNextQueue;
		break;
	case kMsmSubmitQueueQuery:                      /* how often the GPU has faulted on this client's commands */
		if (r.query.data != 0 && r.query.len >= sizeof(zero)) {
			copyout(&zero, (user_addr_t) r.query.data, sizeof(zero));
		}
		break;
	case kDrmGemClose:
		IOLockLock(gGPULock);
		b = buffer(r.close.handle);
		if (b == NULL) {
			ret = kIOReturnBadArgument;
		} else {
			freeBuffer(b);
			reap();
		}
		IOLockUnlock(gGPULock);
		break;
	case kHakiosSurface:
		ret = surfaceBuffer(&r.surface);
		break;
	case kHakiosShow:
		ret = show(&r.show);
		break;
	default:
		IOLog("HakiosGPU: request %#x (%zu bytes) is not known here\n", selector, size);
		ret = kIOReturnUnsupported;
		break;
	}
	if (ret != kIOReturnSuccess && selector != kMsmGemCpuPrep && selector != kMsmWaitFence) {
		static uint32_t refusals;

		/* (a refusal freedreno does not expect is a crash in the program: backboardd's fd_bo_ref(NULL), 2026-10-30) */
		if (refusals++ < 32) {
			char name[32];

			proc_selfname(name, sizeof(name));
			hakios_tl("HakiosGPU: %s: request %#x refused (%#x)%s%llu bytes, flags %#x; %u buffers, %llu MB\n", name, selector, ret,
			    selector == kMsmGemNew ? ": a new buffer of " : ": ", selector == kMsmGemNew ? (unsigned long long) r.gemNew.size : 0ULL,
			    selector == kMsmGemNew ? r.gemNew.flags : 0, fBufferCount, fBufferBytes >> 20);
		}
	}
	if (ret == kIOReturnSuccess && args->structureOutput != NULL) {
		if (args->structureOutputSize > size) {
			args->structureOutputSize = (uint32_t) size;
		}
		memcpy(args->structureOutput, &r, args->structureOutputSize);
	}
	if (gGPULoud) {
		uint64_t ns;

		absolutetime_to_nanoseconds(mach_absolute_time() - loudBegan, &ns);
		if (selector == kMsmGemSubmit) {
			IOLog("HakiosGPU: loud: request 0x46 -> %#x in %llu us: fence %u\n", ret, ns / NSEC_PER_USEC,
			    r.submit.fence);
		} else if (selector == kMsmGemNew) {
			IOLog("HakiosGPU: loud: request 0x42 -> %#x in %llu us: handle %u\n", ret, ns / NSEC_PER_USEC,
			    r.gemNew.handle);
		} else if (selector == kHakiosSurface) {
			IOLog("HakiosGPU: loud: request 0x7e -> %#x in %llu us: handle %u, %llu bytes\n", ret, ns / NSEC_PER_USEC,
			    r.surface.handle, (unsigned long long) r.surface.size);
		} else if (selector == kHakiosShow) {
			/*
			 * (a line printed after the copy is text the console draws ON the picture: the show loop repeats
			 * five times a second, so the first two are enough to see the request and the result)
			 */
			if (gPanelShows < 2) {
				IOLog("HakiosGPU: loud: request 0x7f -> %#x in %llu us\n", ret, ns / NSEC_PER_USEC);
			}
		} else {
			IOLog("HakiosGPU: loud: request %#x -> %#x in %llu us\n", selector, ret, ns / NSEC_PER_USEC);
		}
	}
	return ret;
}
