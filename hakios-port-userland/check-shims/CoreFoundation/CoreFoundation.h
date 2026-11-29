/* Host-only syntax-check stand-in: gl_test includes this but uses no CF symbol. */
#ifndef HAKIOS_CHECK_COREFOUNDATION_H
#define HAKIOS_CHECK_COREFOUNDATION_H
typedef double CFAbsoluteTime;
CFAbsoluteTime CFAbsoluteTimeGetCurrent(void);
#endif
