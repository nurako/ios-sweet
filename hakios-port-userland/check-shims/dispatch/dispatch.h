/* Host-only syntax-check stand-in for <dispatch/dispatch.h>. */
#ifndef HAKIOS_CHECK_DISPATCH_H
#define HAKIOS_CHECK_DISPATCH_H
#include <stdint.h>
typedef struct dispatch_queue_s *dispatch_queue_t;
typedef uint64_t dispatch_time_t;
#define DISPATCH_TIME_NOW 0ull
#define NSEC_PER_SEC 1000000000ull
dispatch_queue_t dispatch_get_main_queue(void);
dispatch_time_t dispatch_time(dispatch_time_t when, int64_t delta);
void dispatch_async(dispatch_queue_t queue, void (^block)(void));
void dispatch_after(dispatch_time_t when, dispatch_queue_t queue, void (^block)(void));
void dispatch_async_f(dispatch_queue_t queue, void *context, void (*work)(void *));
#endif
