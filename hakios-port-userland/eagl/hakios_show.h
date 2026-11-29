/*
 * hakios_show.h: put an IOSurface on the panel through our kernel's MiniIOMobileFramebuffer
 * path (HakiosGPU selector 0x7f, kHakiosShow -> MiniIOMobileFramebufferShow()).
 *
 * This is the presentation the Alios EAGL path has here: the reference hands the frame's
 * IOSurface to CoreAnimation (-[CALayer setContents:]) and lets backboardd composite it; on
 * this port the panel is drawn by the kernel, so eagl_test asks for the surface to be copied
 * to it directly. The hook is off unless EAGL_SHOW_PANEL is in the environment, so a library
 * loaded into an application does not step on the window server.
 */
#ifndef HAKIOS_SHOW_H
#define HAKIOS_SHOW_H

/* `surface' is an IOSurfaceRef. The caller must have waited for the GPU (glFinish).
 * Returns 0 when the kernel took the pixels; -1 no HakiosGPU service, -2 the surface is
 * locked or has no base address, -3 the kernel refused the copy. */
int hakios_show_surface(void *surface);

#endif
