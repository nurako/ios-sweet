/* Host-only syntax-check stand-in for <mach/mach.h> (enough for eagl.c). */
#ifndef HAKIOS_CHECK_MACH_MACH_H
#define HAKIOS_CHECK_MACH_MACH_H
#include <stdint.h>
typedef int kern_return_t;
typedef uint32_t mach_port_t;
typedef mach_port_t thread_t;
typedef unsigned int mach_msg_type_number_t;
typedef mach_port_t *thread_act_array_t;
typedef uint64_t mach_vm_address_t;
typedef uint64_t mach_vm_size_t;
typedef uint64_t vm_address_t;
typedef uintptr_t vm_size_t;
typedef unsigned int *thread_state_t;
#define KERN_SUCCESS 0
#define MACH_PORT_NULL 0u
#define THREAD_BASIC_INFO 3
#define TH_STATE_WAITING 1
#define THREAD_BASIC_INFO_COUNT 10
#define ARM_THREAD_STATE64 6
#define ARM_THREAD_STATE64_COUNT 68
typedef struct { uint64_t x[29], fp, lr, sp, pc; uint32_t cpsr, pad; } arm_thread_state64_t;
mach_port_t mach_task_self(void);
kern_return_t task_threads(mach_port_t task, thread_act_array_t *threads, mach_msg_type_number_t *count);
kern_return_t mach_port_deallocate(mach_port_t task, mach_port_t port);
kern_return_t vm_deallocate(mach_port_t task, mach_vm_address_t address, mach_vm_size_t size);
kern_return_t vm_read_overwrite(mach_port_t target, uint64_t address, uint64_t size, uint64_t data, uint64_t *outsize);
uint64_t mach_absolute_time(void);
kern_return_t thread_suspend(thread_t thread);
kern_return_t thread_resume(thread_t thread);
typedef struct { int seconds, microseconds; } check_time_value_t;
typedef struct { int suspend_count, run_state; check_time_value_t user_time, system_time; } thread_basic_info_data_t;
typedef int *thread_info_t;
kern_return_t thread_info(thread_t thread, int flavor, thread_info_t info, mach_msg_type_number_t *count);
kern_return_t thread_get_state(thread_t thread, int flavor, thread_state_t state, mach_msg_type_number_t *count);
uint64_t arm_thread_state64_get_fp(arm_thread_state64_t state);
uint64_t arm_thread_state64_get_pc(arm_thread_state64_t state);
uint64_t arm_thread_state64_get_lr(arm_thread_state64_t state);
uint64_t arm_thread_state64_get_sp(arm_thread_state64_t state);
#endif
