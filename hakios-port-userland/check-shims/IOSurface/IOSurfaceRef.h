/* Host-only syntax-check stand-in for <IOSurface/IOSurfaceRef.h>. */
#ifndef HAKIOS_CHECK_IOSURFACE_H
#define HAKIOS_CHECK_IOSURFACE_H
#include <stdint.h>
#include <stddef.h>
typedef struct __IOSurface *IOSurfaceRef;
typedef uint32_t IOSurfaceID;
enum { kIOSurfaceLockReadOnly = 1 };
int IOSurfaceLock(IOSurfaceRef surface, uint32_t options, uint32_t *seed);
int IOSurfaceUnlock(IOSurfaceRef surface, uint32_t options, uint32_t *seed);
void *IOSurfaceGetBaseAddress(IOSurfaceRef surface);
size_t IOSurfaceGetWidth(IOSurfaceRef surface);
size_t IOSurfaceGetHeight(IOSurfaceRef surface);
size_t IOSurfaceGetBytesPerRow(IOSurfaceRef surface);
IOSurfaceID IOSurfaceGetID(IOSurfaceRef surface);
#endif
