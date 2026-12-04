/*
 * eagl_test: the client half of the EAGL path, runnable from a shell (usbsh) with no
 * LaunchServices, UIApplication or window server of its own.
 *
 *   - loads OpenGLES.framework (for EAGLContext) and then /usr/local/lib/libhakios.gl.dylib,
 *     whose constructor puts our Mesa/freedreno context behind EAGLContext;
 *   - makes a CAEAGLLayer (the simplest layer host the reference uses: it is handed to
 *     -renderbufferStorage:fromDrawable: on the layer, no UIWindow),
 *   - creates an EAGLContext, binds a renderbuffer and gives it the layer's storage: our
 *     library makes a ring of IOSurfaces and a texture over each surface's own memory,
 *   - draws four coloured quadrants and a moving triangle with GLES2, and calls
 *     -presentRenderbuffer:, which blits the frame into the next IOSurface and (with
 *     EAGL_SHOW_PANEL set, below) has the kernel copy it to the panel through
 *     MiniIOMobileFramebufferShow (HakiosGPU 0x7f).
 *
 *   eagl_test [SECONDS] [FPS]  keep presenting for so long (default 6), at most FPS a second
 *                              (default 62; 60/30 make the test independent of the panel rate)
 *
 * Environment:
 *   EAGL_SHOW_PANEL=1          present also copies the frame to the panel (0x7f). Set here
 *                              unless the caller set EAGL_SHOW_PANEL=0.
 *   HAKIOS_GL=PATH             the library to load (default /usr/local/lib/libhakios.gl.dylib)
 *
 * The GL calls below go straight to libOSMesa (the test links it), not through
 * OpenGLES.framework's dispatch: the EAGLContext methods are what this exercises.
 */
#include <CoreFoundation/CoreFoundation.h>
#include <dlfcn.h>
#include <objc/message.h>
#include <objc/runtime.h>
#include <stdint.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

/* ---- the few OpenGL ES 2 names used here (as gl_test.c declares them) ---------------------------- */

typedef unsigned GLenum, GLuint, GLbitfield;
typedef int GLint, GLsizei;
typedef unsigned char GLboolean, GLubyte;
typedef float GLfloat;
typedef char GLchar;

extern const GLubyte *glGetString(GLenum name);
extern GLenum glGetError(void);
extern void glViewport(GLint x, GLint y, GLsizei width, GLsizei height);
extern void glClearColor(GLfloat red, GLfloat green, GLfloat blue, GLfloat alpha);
extern void glClear(GLbitfield mask);
extern GLuint glCreateShader(GLenum type);
extern void glShaderSource(GLuint shader, GLsizei count, const GLchar *const *strings, const GLint *lengths);
extern void glCompileShader(GLuint shader);
extern void glGetShaderiv(GLuint shader, GLenum name, GLint *value);
extern void glGetShaderInfoLog(GLuint shader, GLsizei size, GLsizei *length, GLchar *log);
extern GLuint glCreateProgram(void);
extern void glAttachShader(GLuint program, GLuint shader);
extern void glBindAttribLocation(GLuint program, GLuint index, const GLchar *name);
extern void glLinkProgram(GLuint program);
extern void glGetProgramiv(GLuint program, GLenum name, GLint *value);
extern void glGetProgramInfoLog(GLuint program, GLsizei size, GLsizei *length, GLchar *log);
extern void glUseProgram(GLuint program);
extern GLint glGetUniformLocation(GLuint program, const GLchar *name);
extern void glUniform2f(GLint location, GLfloat x, GLfloat y);
extern void glVertexAttribPointer(GLuint index, GLint size, GLenum type, GLboolean normalized, GLsizei stride,
    const void *pointer);
extern void glEnableVertexAttribArray(GLuint index);
extern void glDrawArrays(GLenum mode, GLint first, GLsizei count);
extern void glFinish(void);
extern void glGenRenderbuffers(GLsizei n, GLuint *names);
extern void glBindRenderbuffer(GLenum target, GLuint renderbuffer);
extern void glGenFramebuffers(GLsizei n, GLuint *names);
extern void glBindFramebuffer(GLenum target, GLuint framebuffer);
extern void glFramebufferRenderbuffer(GLenum target, GLenum attachment, GLenum renderbuffertarget, GLuint renderbuffer);
extern GLenum glCheckFramebufferStatus(GLenum target);
extern void glReadPixels(GLint x, GLint y, GLsizei width, GLsizei height, GLenum format, GLenum type, void *pixels);
extern void glDeleteRenderbuffers(GLsizei n, const GLuint *names);
extern void glDeleteFramebuffers(GLsizei n, const GLuint *names);
extern void glDeleteProgram(GLuint program);
extern void glDeleteShader(GLuint shader);

#define GL_TRIANGLES                    0x0004
#define GL_VERTEX_SHADER                0x8b31
#define GL_FRAGMENT_SHADER              0x8b30
#define GL_COMPILE_STATUS               0x8b81
#define GL_LINK_STATUS                  0x8b82
#define GL_RENDERBUFFER                 0x8d41
#define GL_FRAMEBUFFER                  0x8d40
#define GL_COLOR_ATTACHMENT0            0x8ce0
#define GL_FRAMEBUFFER_COMPLETE         0x8cd5
#define GL_COLOR_BUFFER_BIT             0x4000
#define GL_RGBA8                        0x8058
#define GL_RGBA                         0x1908
#define GL_FLOAT                        0x1406
#define GL_UNSIGNED_BYTE                0x1401
#define GL_VENDOR                       0x1f00
#define GL_RENDERER                     0x1f01
#define GL_VERSION                      0x1f02

/* ---- Objective-C without a .m file (as ca_probe.c does it) -------------------------------------- */

#if !defined(CGPoint_h) && !defined(CGFLOAT_DEFINED) && !__COREFOUNDATION_CGGEOMETRY__
typedef struct {
	double x, y;
} CGPoint;
typedef struct {
	double width, height;
} CGSize;
typedef struct {
	CGPoint origin;
	CGSize size;
} CGRect;
#endif

static id
send_id(id object, const char *selector)
{
	return ((id (*)(id, SEL))objc_msgSend)(object, sel_registerName(selector));
}

static id
send_id_ulong(id object, const char *selector, unsigned long value)
{
	return ((id (*)(id, SEL, unsigned long))objc_msgSend)(object, sel_registerName(selector), value);
}

static BOOL
send_bool_ulong(id object, const char *selector, unsigned long value)
{
	return ((BOOL (*)(id, SEL, unsigned long))objc_msgSend)(object, sel_registerName(selector), value);
}

static unsigned long
send_ulong(id object, const char *selector)
{
	return ((unsigned long (*)(id, SEL))objc_msgSend)(object, sel_registerName(selector));
}

static BOOL
send_bool_ulong_id(id object, const char *selector, unsigned long value, id other)
{
	return ((BOOL (*)(id, SEL, unsigned long, id))objc_msgSend)(object, sel_registerName(selector), value, other);
}

static void
send_void_rect(id object, const char *selector, CGRect rect)
{
	((void (*)(id, SEL, CGRect))objc_msgSend)(object, sel_registerName(selector), rect);
}

static void
send_void_double(id object, const char *selector, double value)
{
	((void (*)(id, SEL, double))objc_msgSend)(object, sel_registerName(selector), value);
}

static void
send_void_bool(id object, const char *selector, BOOL value)
{
	((void (*)(id, SEL, BOOL))objc_msgSend)(object, sel_registerName(selector), value);
}

static void
send_void_id(id object, const char *selector, id value)
{
	((void (*)(id, SEL, id))objc_msgSend)(object, sel_registerName(selector), value);
}

static uint64_t
now_ms(void)
{
	return (uint64_t)(CFAbsoluteTimeGetCurrent() * 1000.0);
}

/* ---- a program, and the frame --------------------------------------------------------------- */

static const char vertex_shader[] =
    "attribute vec2 a_pos;\n"
    "attribute vec4 a_col;\n"
    "uniform vec2 u_offset;\n"
    "varying vec4 v_col;\n"
    "void main(void)\n"
    "{\n"
    "    gl_Position = vec4(a_pos + u_offset, 0.0, 1.0);\n"
    "    v_col = a_col;\n"
    "}\n";

static const char fragment_shader[] =
    "precision mediump float;\n"
    "varying vec4 v_col;\n"
    "void main(void)\n"
    "{\n"
    "    gl_FragColor = v_col;\n"
    "}\n";

/* four quadrants: red, green, blue, yellow; each two triangles, 6 vertices of (x, y, r, g, b, a) */
static const GLfloat quadrants[] = {
	-1,  0, 1, 0, 0, 1,   0,  0, 1, 0, 0, 1,  -1,  1, 1, 0, 0, 1,   /* top left: red */
	 0,  0, 1, 0, 0, 1,   0,  1, 1, 0, 0, 1,  -1,  1, 1, 0, 0, 1,
	 0,  0, 0, 1, 0, 1,   1,  0, 0, 1, 0, 1,   0,  1, 0, 1, 0, 1,   /* top right: green */
	 1,  0, 0, 1, 0, 1,   1,  1, 0, 1, 0, 1,   0,  1, 0, 1, 0, 1,
	-1, -1, 0, 0, 1, 1,   0, -1, 0, 0, 1, 1,  -1,  0, 0, 0, 1, 1,   /* bottom left: blue */
	 0, -1, 0, 0, 1, 1,   0,  0, 0, 0, 1, 1,  -1,  0, 0, 0, 1, 1,
	 0, -1, 1, 1, 0, 1,   1, -1, 1, 1, 0, 1,   0,  0, 1, 1, 0, 1,   /* bottom right: yellow */
	 1, -1, 1, 1, 0, 1,   1,  0, 1, 1, 0, 1,   0,  0, 1, 1, 0, 1,
};

static const GLfloat triangle[] = {
	-0.20f, -0.18f, 1, 0, 1, 1,
	 0.20f, -0.18f, 1, 0, 1, 1,
	 0.00f,  0.22f, 1, 0, 1, 1,
};

static GLuint
make_shader(GLenum type, const char *text, const char *what)
{
	GLuint shader = glCreateShader(type);
	GLint good = 0;

	glShaderSource(shader, 1, &text, NULL);
	glCompileShader(shader);
	glGetShaderiv(shader, GL_COMPILE_STATUS, &good);
	if (!good) {
		char log[1024] = "";

		glGetShaderInfoLog(shader, sizeof(log), NULL, log);
		printf("eagl_test: the %s shader does not compile: %s\n", what, log);
	}
	return shader;
}

static GLuint
make_program(void)
{
	GLuint vertex = make_shader(GL_VERTEX_SHADER, vertex_shader, "vertex");
	GLuint fragment = make_shader(GL_FRAGMENT_SHADER, fragment_shader, "fragment");
	GLuint program = glCreateProgram();
	GLint good = 0;

	glAttachShader(program, vertex);
	glAttachShader(program, fragment);
	glBindAttribLocation(program, 0, "a_pos");
	glBindAttribLocation(program, 1, "a_col");
	glLinkProgram(program);
	glGetProgramiv(program, GL_LINK_STATUS, &good);
	if (!good) {
		char log[1024] = "";

		glGetProgramInfoLog(program, sizeof(log), NULL, log);
		printf("eagl_test: the program does not link: %s\n", log);
	}
	glDeleteShader(vertex);
	glDeleteShader(fragment);
	return program;
}

int
main(int argc, char **argv)
{
	const char *library = getenv("HAKIOS_GL") != NULL ? getenv("HAKIOS_GL") : "/usr/local/lib/libhakios.gl.dylib";
	unsigned seconds = argc > 1 ? (unsigned)strtoul(argv[1], NULL, 10) : 6;
	unsigned fps = argc > 2 ? (unsigned)strtoul(argv[2], NULL, 10) : 62;
	unsigned pause_us;
	id contextClass, layerClass, layer, parent, context;
	CGRect bounds = { { 0, 0 }, { 360, 800 } };        /* 1080 x 2400 at scale 3, the panel */
	GLuint renderbuffer = 0, framebuffer = 0, program;
	GLint offset;
	unsigned frames, presented = 0, skipped = 0, frame;
	uint64_t began;
	void *gl;

	setvbuf(stdout, NULL, _IONBF, 0);
	setvbuf(stderr, NULL, _IONBF, 0);
	if (fps == 0) {
		fps = 62;
	}
	pause_us = 1000000u / fps;
	printf("eagl_test: start (pid %d); %u seconds at %u fps\n", (int)getpid(), seconds, fps);
	if (getenv("EAGL_SHOW_PANEL") == NULL) {
		setenv("EAGL_SHOW_PANEL", "1", 1);
	}

	/* OpenGLES.framework has to be in the process before libhakios.gl's constructor replaces
	 * EAGLContext's methods; linking it would also interpose its gl* over Mesa's. */
	gl = dlopen("/System/Library/Frameworks/OpenGLES.framework/OpenGLES", RTLD_NOW | RTLD_GLOBAL);
	contextClass = objc_getClass("EAGLContext");
	if (contextClass == nil) {
		printf("eagl_test: no EAGLContext (%s)\n", gl == NULL && dlerror() != NULL ? dlerror() : "OpenGLES not loaded");
		return 1;
	}
	printf("eagl_test: OpenGLES.framework loaded; EAGLContext is %s\n", class_getName((Class)contextClass));

	gl = dlopen(library, RTLD_NOW | RTLD_GLOBAL);
	if (gl == NULL) {
		printf("eagl_test: %s did not load: %s\n", library, dlerror() != NULL ? dlerror() : "?");
		printf("eagl_test: set DYLD_LIBRARY_PATH=/usr/local/lib (and install libhakios.gl.dylib there)\n");
		return 1;
	}
	printf("eagl_test: %s loaded\n", library);

	layerClass = objc_getClass("CAEAGLLayer");
	if (layerClass == nil) {
		printf("eagl_test: no CAEAGLLayer (QuartzCore not linked?)\n");
		return 1;
	}
	layer = send_id(send_id((id)layerClass, "alloc"), "init");
	if (layer == nil) {
		printf("eagl_test: CAEAGLLayer could not be made\n");
		return 1;
	}
	send_void_rect(layer, "setBounds:", bounds);
	send_void_double(layer, "setContentsScale:", 3.0);
	send_void_bool(layer, "setOpaque:", 1);
	/* the simplest host: a plain CALayer with the EAGL layer in it, no UIWindow/UIApplication */
	parent = send_id((id)objc_getClass("CALayer"), "layer");
	if (parent != nil) {
		send_void_rect(parent, "setBounds:", bounds);
		send_void_id(parent, "addSublayer:", layer);
	}
	printf("eagl_test: CAEAGLLayer %.0fx%.0f pt at 3.0 -> %dx%d px%s\n", bounds.size.width, bounds.size.height,
	    (int)(bounds.size.width * 3), (int)(bounds.size.height * 3),
	    parent != nil ? ", in a CALayer" : ", no CALayer host");

	context = send_id_ulong(send_id((id)contextClass, "alloc"), "initWithAPI:", 2);
	if (context == nil) {
		printf("eagl_test: EAGLContext -initWithAPI: 2 returned nil (is libhakios.gl's constructor running?)\n");
		return 1;
	}
	printf("eagl_test: EAGLContext %s, API %lu, sharegroup %s\n", class_getName(object_getClass(context)),
	    send_ulong(context, "API"), send_id(context, "sharegroup") == nil ? "none" : "set");
	if (!((BOOL (*)(id, SEL, id))objc_msgSend)((id)contextClass, sel_registerName("setCurrentContext:"), context)) {
		printf("eagl_test: +[EAGLContext setCurrentContext:] returned NO\n");
		return 1;
	}
	if (((id (*)(id, SEL))objc_msgSend)((id)contextClass, sel_registerName("currentContext")) != context) {
		printf("eagl_test: the context is not +currentContext after setting it\n");
		return 1;
	}
	printf("eagl_test: renderer \"%s\"; version \"%s\"; vendor \"%s\"\n",
	    glGetString(GL_RENDERER) != NULL ? (const char *)glGetString(GL_RENDERER) : "(none)",
	    glGetString(GL_VERSION) != NULL ? (const char *)glGetString(GL_VERSION) : "(none)",
	    glGetString(GL_VENDOR) != NULL ? (const char *)glGetString(GL_VENDOR) : "(none)");

	glGenRenderbuffers(1, &renderbuffer);
	glBindRenderbuffer(GL_RENDERBUFFER, renderbuffer);
	if (!send_bool_ulong_id(context, "renderbufferStorage:fromDrawable:", GL_RENDERBUFFER, layer)) {
		printf("eagl_test: -renderbufferStorage:fromDrawable: returned NO\n");
		return 1;
	}
	printf("eagl_test: renderbufferStorage:fromDrawable: YES (an IOSurface ring for the layer)\n");

	glGenFramebuffers(1, &framebuffer);
	glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
	glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, renderbuffer);
	if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
		printf("eagl_test: framebuffer incomplete (%#x)\n", glCheckFramebufferStatus(GL_FRAMEBUFFER));
		return 1;
	}
	printf("eagl_test: framebuffer complete (%#x)\n", GL_FRAMEBUFFER_COMPLETE);

	program = make_program();
	glUseProgram(program);
	offset = glGetUniformLocation(program, "u_offset");
	frames = seconds * fps;
	if (frames < 1) {
		frames = 1;
	}
	began = now_ms();
	glViewport(0, 0, (GLsizei)(bounds.size.width * 3), (GLsizei)(bounds.size.height * 3));
	for (frame = 1; frame <= frames; frame++) {
		float move = 0.55f * (float)sin((double)frame * 0.15);
		uint64_t drew;
		BOOL shown;

		glClearColor(0.03f, 0.03f, 0.06f, 1.0f);
		glClear(GL_COLOR_BUFFER_BIT);
		glEnableVertexAttribArray(0);
		glEnableVertexAttribArray(1);
		glVertexAttribPointer(0, 2, GL_FLOAT, 0, 6 * sizeof(GLfloat), quadrants);
		glVertexAttribPointer(1, 4, GL_FLOAT, 0, 6 * sizeof(GLfloat), quadrants + 2);
		glUniform2f(offset, 0.0f, 0.0f);
		glDrawArrays(GL_TRIANGLES, 0, 24);
		glVertexAttribPointer(0, 2, GL_FLOAT, 0, 6 * sizeof(GLfloat), triangle);
		glVertexAttribPointer(1, 4, GL_FLOAT, 0, 6 * sizeof(GLfloat), triangle + 2);
		glUniform2f(offset, move, 0.0f);
		glDrawArrays(GL_TRIANGLES, 0, 3);
		drew = now_ms();
		/*
		 * Apollo's rule (docs/reference-apollo-a650.md): a frame the GPU did not
		 * finish is not presented -- the display keeps the last one that was, and
		 * the UI goes on. The centre pixel is the cheap proof: our background is
		 * 8,8,15,255, so an all-zero centre means the draw never landed.
		 */
		if ((frame % 30) == 1) {       /* (a readback waits on the frame: not every one) */
			GLubyte probe[4] = { 0, 0, 0, 0 };

			glReadPixels((GLint)(bounds.size.width * 3 / 2), (GLint)(bounds.size.height * 3 / 4), 1, 1,
			    GL_RGBA, GL_UNSIGNED_BYTE, probe);
			if (glGetError() != 0 || (probe[0] == 0 && probe[1] == 0 && probe[2] == 0)) {
				skipped++;
				if (skipped <= 3 || skipped % 30 == 0) {
					printf("eagl_test: frame %u/%u skipped (the GPU did not draw this frame; the panel keeps "
					    "the last one): centre %u,%u,%u,%u\n", frame, frames, probe[0], probe[1], probe[2],
					    probe[3]);
				}
				usleep(pause_us);
				continue;
			}
		}
		shown = send_bool_ulong(context, "presentRenderbuffer:", GL_RENDERBUFFER);
		if (shown) {
			presented++;
		}
		if (frame <= 3 || frame % 30 == 0 || frame == frames) {
			GLubyte pixel[4] = { 0, 0, 0, 0 };

			glReadPixels((GLint)(bounds.size.width * 3 / 2), (GLint)(bounds.size.height * 3 / 4), 1, 1, GL_RGBA,
			    GL_UNSIGNED_BYTE, pixel);
			printf("eagl_test: frame %u/%u: %dx%d; drew in %llu ms; present %s; centre pixel %u,%u,%u,%u; "
			    "error %#x\n", frame, frames, (int)(bounds.size.width * 3), (int)(bounds.size.height * 3),
			    (unsigned long long)(now_ms() - drew), shown ? "YES" : "NO", pixel[0], pixel[1], pixel[2],
			    pixel[3], glGetError());
		}
		usleep(pause_us);
	}
	printf("eagl_test: done: %u frames, %u presented, %u skipped in %llu ms; %s\n", frames, presented, skipped,
	    (unsigned long long)(now_ms() - began),
	    getenv("EAGL_SHOW_PANEL") != NULL ? "the last frame went to HakiosGPU 0x7f (see hakios-show: for the kernel's answer)"
	                                      : "no panel copy");

	glDeleteFramebuffers(1, &framebuffer);
	glDeleteRenderbuffers(1, &renderbuffer);
	glDeleteProgram(program);
	((void (*)(id, SEL, id))objc_msgSend)((id)contextClass, sel_registerName("setCurrentContext:"), nil);
	return presented == frames ? 0 : 1;
}
