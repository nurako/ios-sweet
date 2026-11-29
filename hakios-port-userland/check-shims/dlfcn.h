/* Host-only syntax-check stand-in for <dlfcn.h> (Darwin's Dl_info is here). */
#ifndef HAKIOS_CHECK_DLFCN_H
#define HAKIOS_CHECK_DLFCN_H
#define RTLD_LAZY 1
#define RTLD_NOW 2
#define RTLD_GLOBAL 4
#define RTLD_DEFAULT ((void *)0)
typedef struct { const char *dli_fname; void *dli_fbase; const char *dli_sname; void *dli_saddr; } Dl_info;
void *dlopen(const char *path, int mode);
void *dlsym(void *handle, const char *name);
char *dlerror(void);
int dladdr(const void *address, Dl_info *info);
#endif
