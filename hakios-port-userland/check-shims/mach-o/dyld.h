/* Host-only syntax-check stand-in for <mach-o/dyld.h>. */
#ifndef HAKIOS_CHECK_DYLD_H
#define HAKIOS_CHECK_DYLD_H
#include <stdint.h>
uint32_t _dyld_image_count(void);
const char *_dyld_get_image_name(uint32_t index);
intptr_t _dyld_get_image_vmaddr_slide(uint32_t index);
#endif
