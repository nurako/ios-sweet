#include <stddef.h>
/* Host-only syntax-check stand-in for <objc/objc.h>. */
#ifndef HAKIOS_CHECK_OBJC_OBJC_H
#define HAKIOS_CHECK_OBJC_OBJC_H
typedef signed char BOOL;
typedef struct objc_object *id;
typedef struct objc_selector *SEL;
typedef struct objc_class *Class;
typedef void (*IMP)(void);
#define YES ((BOOL)1)
#define NO ((BOOL)0)
#ifndef nil
#define nil ((id)0)
#endif
#ifndef Nil
#define Nil ((Class)0)
#endif
#endif
