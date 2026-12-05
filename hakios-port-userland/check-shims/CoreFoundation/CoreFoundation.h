/* Host-only syntax-check stand-in: the CoreFoundation names eagl.c uses. */
#ifndef HAKIOS_CHECK_COREFOUNDATION_H
#define HAKIOS_CHECK_COREFOUNDATION_H
#include <stddef.h>
typedef double CFAbsoluteTime;
typedef long CFIndex;
typedef const void *CFTypeRef;
typedef const void *CFStringRef;
typedef const void *CFArrayRef;
typedef const void *CFNumberRef;
typedef const void *CFDictionaryRef;
typedef const void *CFAllocatorRef;
typedef void *CFMutableDictionaryRef;
typedef struct { void *a, *b, *c, *d; } CFDictionaryKeyCallBacks;
typedef struct { void *a, *b, *c, *d; } CFDictionaryValueCallBacks;
#define kCFAllocatorDefault ((CFAllocatorRef)0)
#define kCFBooleanTrue ((CFTypeRef)1)
#define kCFNumberSInt32Type 3
#define kCFTypeDictionaryKeyCallBacks (*(const CFDictionaryKeyCallBacks *)0)
#define kCFTypeDictionaryValueCallBacks (*(const CFDictionaryValueCallBacks *)0)
#define CFSTR(text) ((CFStringRef)(text))
CFAbsoluteTime CFAbsoluteTimeGetCurrent(void);
CFIndex CFArrayGetCount(CFArrayRef array);
const void *CFArrayGetValueAtIndex(CFArrayRef array, CFIndex index);
CFMutableDictionaryRef CFDictionaryCreateMutable(CFAllocatorRef allocator, CFIndex capacity,
    const CFDictionaryKeyCallBacks *keys, const CFDictionaryValueCallBacks *values);
void CFDictionarySetValue(CFMutableDictionaryRef dictionary, const void *key, const void *value);
CFNumberRef CFNumberCreate(CFAllocatorRef allocator, int type, const void *value);
CFTypeRef CFRetain(CFTypeRef object);
void CFRelease(CFTypeRef object);
#endif
