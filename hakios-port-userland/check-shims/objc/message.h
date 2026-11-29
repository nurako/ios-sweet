/* Host-only syntax-check stand-in for <objc/message.h>. */
#ifndef HAKIOS_CHECK_OBJC_MESSAGE_H
#define HAKIOS_CHECK_OBJC_MESSAGE_H
#include <objc/objc.h>
id objc_msgSend(id self, SEL op, ...);
SEL sel_registerName(const char *name);
#endif
