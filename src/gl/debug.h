#ifndef _GL4ES_DEBUG_H_
#define _GL4ES_DEBUG_H_

#include "gles.h"

// LIBGL_TRACE: logs one line the first time a (kind, call site, code) is seen, then again at 10, 100, 1000... repeats.
void gl4es_trace_event(const char *kind, const char *func, int line, unsigned code, const char *detail);

const char* PrintEnum(GLenum what);

const char* PrintEGLError(int onlyerror);

void CheckGLError(int fwd);

#endif // _GL4ES_DEBUG_H_
