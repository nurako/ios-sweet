/* Host-only syntax-check stand-in for <objc/runtime.h>. */
#ifndef HAKIOS_CHECK_OBJC_RUNTIME_H
#define HAKIOS_CHECK_OBJC_RUNTIME_H
#include <objc/objc.h>
struct objc_super { id receiver; Class super_class; };
id objc_getClass(const char *name);
Class object_getClass(id object);
const char *class_getName(Class cls);
const char *object_getClassName(id object);
Class class_getSuperclass(Class cls);
id class_createInstance(Class cls, unsigned extraBytes);
BOOL class_respondsToSelector(Class cls, SEL selector);
int class_addMethod(Class cls, SEL name, void *imp, const char *types);
struct objc_method;
typedef struct objc_method *Method;
Method class_getInstanceMethod(Class cls, SEL name);
const char *method_getTypeEncoding(Method method);
void *method_setImplementation(Method method, void *imp);
struct objc_ivar;
typedef struct objc_ivar *Ivar;
Ivar class_getInstanceVariable(Class cls, const char *name);
ptrdiff_t ivar_getOffset(Ivar ivar);
id objc_msgSendSuper(struct objc_super *super, SEL op, ...);
#endif
