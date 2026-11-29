/*
 * The panel copy of the last step: one IOSurface, its memory handed to HakiosGPU with
 * selector 0x7f (kHakiosShow), which copies it to the display's framebuffer
 * (iokit/Kernel/hakios.gpu.cpp show() -> MiniIOMobileFramebufferShow()).
 *
 * The surface is the frame the GPU has just drawn into (present_now() in eagl.c blits the
 * application's renderbuffer into it, turned over, so row 0 is the top of the picture).
 * show() takes a user pointer, its width, height and pitch, and a flag: bit 0 says the rows
 * are bottom-up. Ours are top-down, so flags are 0.
 */
#include <IOSurface/IOSurfaceRef.h>
#include <IOKit/IOKitLib.h>
#include <libkern/OSCacheControl.h>
#include <mach/mach.h>
#include <stdio.h>
#include <stdint.h>

#include "hakios_show.h"

/* The kernel's struct hakios_show and selector (hakios-port/kernel/iokit/Kernel/hakios.gpu.cpp). */
struct hakios_show {
	uint64_t pixels;
	uint32_t width, height, rowBytes, pad;
};
#define kHakiosShow     0x7f

static io_connect_t gConnection;
static int gOpened;                     /* (0: not tried, 1: tried) */
static uint32_t gShows;
static uint32_t gRefusals;

static int
open_service(void)
{
	io_service_t service;

	if (gOpened) {
		return gConnection != 0;
	}
	gOpened = 1;
	service = IOServiceGetMatchingService(kIOMasterPortDefault, IOServiceMatching("HakiosGPU"));
	if (service == 0) {
		fprintf(stderr, "hakios-show: no HakiosGPU service (is the GPU up: gpu=1 adreno_keep=1?)\n");
		return 0;
	}
	if (IOServiceOpen(service, mach_task_self(), 0, &gConnection) != KERN_SUCCESS) {
		gConnection = 0;
		fprintf(stderr, "hakios-show: HakiosGPU would not open\n");
	}
	IOObjectRelease(service);
	return gConnection != 0;
}

int
hakios_show_surface(void *surfacePointer)
{
	IOSurfaceRef surface = (IOSurfaceRef)surfacePointer;
	struct hakios_show show;
	kern_return_t result;
	uint8_t *base;

	if (surface == NULL || !open_service()) {
		return -1;
	}
	if (IOSurfaceLock(surface, kIOSurfaceLockReadOnly, NULL) != 0) {
		return -2;
	}
	base = (uint8_t *)IOSurfaceGetBaseAddress(surface);
	if (base == NULL || IOSurfaceGetWidth(surface) == 0 || IOSurfaceGetHeight(surface) == 0) {
		IOSurfaceUnlock(surface, kIOSurfaceLockReadOnly, NULL);
		return -2;
	}
	show.pixels = (uint64_t)(uintptr_t)base;
	show.width = IOSurfaceGetWidth(surface);
	show.height = IOSurfaceGetHeight(surface);
	show.rowBytes = IOSurfaceGetBytesPerRow(surface);
	show.pad = 0;                       /* top-down: present_now() blitted with the flip */
	/*
	 * The GPU wrote this memory; the processor's view of it is only clean after an invalidate
	 * (the kernel does this for a surface it pushes for a submission, but 0x7f copyins the
	 * client's mapping directly). sys_dcache_flush is the reference's own use for a surface it
	 * reads back (eagl.c app_sum), so the same call here.
	 */
	sys_dcache_flush(base, (size_t)show.rowBytes * show.height);
	result = IOConnectCallStructMethod(gConnection, kHakiosShow, &show, sizeof(show), NULL, NULL);
	IOSurfaceUnlock(surface, kIOSurfaceLockReadOnly, NULL);
	if (result != KERN_SUCCESS) {
		if (gRefusals++ < 4) {
			fprintf(stderr, "hakios-show: 0x7f refused %#x for surface %u (%ux%u, %u bytes a row)\n",
			    result, IOSurfaceGetID(surface), show.width, show.height, show.rowBytes);
		}
		return -3;
	}
	if (gShows++ == 0) {
		fprintf(stderr, "hakios-show: frame 1 on the panel: surface %u, %ux%u, %u bytes a row (0x7f)\n",
		    IOSurfaceGetID(surface), show.width, show.height, show.rowBytes);
	}
	return 0;
}
