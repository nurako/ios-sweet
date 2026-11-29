/* Host-only syntax-check stand-in for <objc/runtime.h>. */
#ifndef HAKIOS_CHECK_OBJC_RUNTIME_H
#define HAKIOS_CHECK_OBJC_RUNTIME_H
#include <objc/objc.h>
id objc_getClass(const char *name);
Class object_getClass(id object);
const char *class_getName(Class cls);
#endif
