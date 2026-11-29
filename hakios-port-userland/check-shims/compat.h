/* Host-only syntax-check extra: Darwin declares getprogname() in <stdlib.h>,
 * glibc does not. Included with -include by the check command. */
#ifndef HAKIOS_CHECK_COMPAT_H
#define HAKIOS_CHECK_COMPAT_H
const char *getprogname(void);

/* Darwin pthread/mach helpers the EAGL sources use (host glibc has no such names). */
#include <pthread.h>
int pthread_main_np(void);
pthread_t pthread_mach_thread_np(unsigned int port);
pthread_t pthread_from_mach_thread_np(unsigned int port);
int pthread_getname_np(pthread_t thread, char *name, size_t size);
int pthread_setschedparam(pthread_t thread, int policy, const struct sched_param *param);
void *pthread_get_stackaddr_np(pthread_t thread);
size_t pthread_get_stacksize_np(pthread_t thread);
int pthread_setname_np(const char *name);
#endif
