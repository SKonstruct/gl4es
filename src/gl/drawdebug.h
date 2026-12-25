#ifndef _GL4ES_DRAWDEBUG_H_
#define _GL4ES_DRAWDEBUG_H_

#include "gles.h"

// Per-draw debugger, compiled in only with -DDRAW_DEBUG=ON (see drawdebug.c). Otherwise the draw paths carry nothing.
#ifdef DRAW_DEBUG
// 1 when the draw was handled here (hidden or redrawn), 0 when the caller must still issue it
int gl4es_drawdebug(GLenum mode, GLint first, GLsizei count, GLenum type, const GLvoid *indices, const GLvoid *client_indices);
#define DRAW_DEBUG_HANDLED(mode, first, count, type, indices, client) gl4es_drawdebug(mode, first, count, type, indices, client)
#else
#define DRAW_DEBUG_HANDLED(mode, first, count, type, indices, client) 0
#endif

#endif // _GL4ES_DRAWDEBUG_H_
