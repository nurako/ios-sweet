/* Host-only syntax-check stand-in for <mach/mach.h>. */
#ifndef HAKIOS_CHECK_MACH_MACH_H
#define HAKIOS_CHECK_MACH_MACH_H
#include <stdint.h>
typedef int kern_return_t;
typedef uint32_t mach_port_t;
#define KERN_SUCCESS 0
mach_port_t mach_task_self(void);
#endif
