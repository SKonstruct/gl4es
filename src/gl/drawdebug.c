// Per-draw debugger: lists, dumps, hides or redraws the draws of chosen programs while the game runs.
//
// Build with -DDRAW_DEBUG=ON and set LIBGL_DRAWDEBUG to a file path. The file is read again every 400 draws, one command a line:
//   list              one line for each new combination of program, blend, depth, cull and textures
//   dump ID...        shaders, attributes as the driver has them, uniforms, vertices, indices and textures, once per ID
//   hide ID...        do not draw them
//   nocull ID...      draw them without face culling
//   nodepth ID...     draw them without the depth test
//   split ID...       draw their triangles one call at a time
// A changed file (a new word on a line of its own is enough) makes list and dump report everything again.
// ID is the driver program from `list`; it changes from launch to launch. Output lines start with DRAWDBG.
#ifdef DRAW_DEBUG

#include "drawdebug.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../glx/hardext.h"
#include "debug.h"
#include "gl4es.h"
#include "glstate.h"
#include "init.h"
#include "loader.h"
#include "logs.h"
#include "program.h"

#define OUT(...) LogPrintf("DRAWDBG " __VA_ARGS__)

enum { HIDE = 1, NOCULL = 2, NODEPTH = 4, SPLIT = 8, DUMP = 16 };
#define MAX_IDS 128
static struct { GLuint id; unsigned what; } rules[MAX_IDS];
static int nrules, listing;
static GLuint dumped[MAX_IDS];
static int ndumped, nlisted;

static void read_commands(void) {
    static const char *path; static unsigned long tick;
    if(tick++ % 400) return;
    if(!path) { path = getenv("LIBGL_DRAWDEBUG"); if(!path) path = ""; if(*path) OUT("on, commands from %s\n", path); }
    nrules = listing = 0;
    FILE *f = *path ? fopen(path, "r") : NULL;
    if(!f) return;
    char line[1024];
    static unsigned seen; unsigned hash = 5381;
    while(fgets(line, sizeof(line), f)) {
        for(char *c = line; *c; ++c) hash = hash * 33 + (unsigned char)*c;
        char *save = NULL, *word = strtok_r(line, " \t\r\n", &save);
        if(!word) continue;
        if(!strcmp(word, "list")) { listing = 1; continue; }
        unsigned what = !strcmp(word, "hide") ? HIDE : !strcmp(word, "nocull") ? NOCULL : !strcmp(word, "nodepth") ? NODEPTH
            : !strcmp(word, "split") ? SPLIT : !strcmp(word, "dump") ? DUMP : 0;
        while(what && nrules < MAX_IDS && (word = strtok_r(NULL, " \t\r\n", &save))) {
            rules[nrules].id = (GLuint)strtoul(word, NULL, 10);
            rules[nrules++].what = what;
        }
    }
    fclose(f);
    if(hash != seen) ndumped = nlisted = 0;
    seen = hash;
}

static gltexture_t *texture_of(int unit) {
    int type = glstate->fpe_state->texture[unit].textype;
    return type ? glstate->texture.bound[unit][ENABLED_TEX2D] : NULL;
}

static void list_draw(GLuint id, GLenum mode, GLsizei count) {
    static struct { GLuint id, tex0; unsigned state; } seen[2048];
    gltexture_t *t0 = texture_of(0), *t1 = texture_of(1);
    unsigned state = (glstate->enable.blend ? glstate->blendsfactorrgb*31u + glstate->blenddfactorrgb*37u + 1u : 0u)
        ^ (glstate->enable.cull_face ? 0x10000000u : 0u) ^ (glstate->enable.depth_test ? 0x20000000u : 0u) ^ (glstate->depth.mask ? 0x40000000u : 0u);
    for(int i = 0; i < nlisted; i++) if(seen[i].id == id && seen[i].state == state && seen[i].tex0 == (t0 ? t0->texture : 0)) return;
    if(nlisted == sizeof(seen)/sizeof(*seen)) return;
    seen[nlisted].id = id; seen[nlisted].state = state; seen[nlisted++].tex0 = t0 ? t0->texture : 0;
    OUT("draw prog %u (game's %u) %s count %d | blend %d %s/%s | cull %d depth %d write %d | tex0 %u %dx%d | tex1 %u %dx%d\n",
        id, glstate->glsl->program, PrintEnum(mode), count, glstate->enable.blend, PrintEnum(glstate->blendsfactorrgb), PrintEnum(glstate->blenddfactorrgb),
        glstate->enable.cull_face, glstate->enable.depth_test, glstate->depth.mask,
        t0 ? t0->texture : 0, t0 ? t0->width : 0, t0 ? t0->height : 0, t1 ? t1->texture : 0, t1 ? t1->width : 0, t1 ? t1->height : 0);
}

static void log_source(const char *what, GLuint id, const char *source) {
    OUT("%s %u\n", what, id);
    while(source && *source) {      // the Android log cuts long messages
        const char *end = strchr(source, '\n'); int n = end ? (int)(end - source) : (int)strlen(source);
        OUT("  %.*s\n", n, source);
        source += n + (end ? 1 : 0);
    }
}

#define GLES_CALL(ret, name, ...) ret (*name)(__VA_ARGS__) = (ret (*)(__VA_ARGS__))proc_address(gles, #name)

static void dump_texture(int unit) {
    gltexture_t *t = texture_of(unit);
    if(!t) return;
    OUT(" unit %d: texture %u %dx%d (allocated %dx%d) %s filter %s/%s wrap %s/%s valid %d\n", unit, t->texture, t->width, t->height, t->nwidth, t->nheight,
        PrintEnum(t->format), PrintEnum(t->sampler.min_filter), PrintEnum(t->sampler.mag_filter), PrintEnum(t->sampler.wrap_s), PrintEnum(t->sampler.wrap_t), t->valid);
    const texgen_state_t *g = &glstate->texgen[unit];
    const struct { char name; int on; GLenum mode; const GLfloat *eye, *object; } gen[4] = {
        {'S', glstate->enable.texgen_s[unit], g->S, g->S_E, g->S_O}, {'T', glstate->enable.texgen_t[unit], g->T, g->T_E, g->T_O},
        {'R', glstate->enable.texgen_r[unit], g->R, g->R_E, g->R_O}, {'Q', glstate->enable.texgen_q[unit], g->Q, g->Q_E, g->Q_O}};
    for(int i = 0; i < 4; i++) {
        const GLfloat *v = gen[i].mode == GL_OBJECT_LINEAR ? gen[i].object : gen[i].eye;
        if(gen[i].on) OUT("  texgen %c %s plane %g %g %g %g\n", gen[i].name, PrintEnum(gen[i].mode), v[0], v[1], v[2], v[3]);
    }
    if(!t->nwidth || !t->nheight) return;
    LOAD_GLES2_OR_OES(glGenFramebuffers); LOAD_GLES2_OR_OES(glBindFramebuffer); LOAD_GLES2_OR_OES(glFramebufferTexture2D);
    LOAD_GLES2_OR_OES(glDeleteFramebuffers); LOAD_GLES2_OR_OES(glCheckFramebufferStatus); LOAD_GLES(glReadPixels); LOAD_GLES(glGetIntegerv);
    unsigned char *px = (unsigned char*)calloc((size_t)t->nwidth*t->nheight, 4);
    if(!px) return;
    GLint current = 0; GLuint fbo = 0;
    gles_glGetIntegerv(GL_FRAMEBUFFER_BINDING, &current);
    gles_glGenFramebuffers(1, &fbo);
    gles_glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    gles_glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, t->glname, 0);
    int readable = gles_glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
    if(readable) gles_glReadPixels(0, 0, t->nwidth, t->nheight, GL_RGBA, GL_UNSIGNED_BYTE, px);
    gles_glBindFramebuffer(GL_FRAMEBUFFER, current);
    gles_glDeleteFramebuffers(1, &fbo);
    if(!readable) OUT("  contents cannot be read back\n");
    for(int y = 0; readable && y < 8; y++) {        // an 8x8 grid of samples, first row is v = 0
        char row[8*9 + 1]; int n = 0;
        for(int x = 0; x < 8; x++) {
            const unsigned char *c = px + 4*((size_t)((y*2 + 1)*t->nheight/16)*t->nwidth + (x*2 + 1)*t->nwidth/16);
            n += snprintf(row + n, sizeof(row) - n, "%02x%02x%02x%02x ", c[0], c[1], c[2], c[3]);
        }
        OUT("  %s\n", row);
    }
    free(px);
}

static void dump_draw(GLuint id, GLenum mode, GLint first, GLsizei count, GLenum type, const GLvoid *indices) {
    program_t *p = glstate->gleshard->glprogram;
    GLES_CALL(void, glGetVertexAttribiv, GLuint, GLenum, GLint*);
    GLES_CALL(void, glGetVertexAttribPointerv, GLuint, GLenum, void**);
    GLES_CALL(void, glGetActiveAttrib, GLuint, GLuint, GLsizei, GLsizei*, GLint*, GLenum*, char*);
    GLES_CALL(void, glGetActiveUniform, GLuint, GLuint, GLsizei, GLsizei*, GLint*, GLenum*, char*);
    GLES_CALL(GLint, glGetAttribLocation, GLuint, const char*);
    GLES_CALL(GLint, glGetUniformLocation, GLuint, const char*);
    GLES_CALL(void, glGetUniformfv, GLuint, GLint, GLfloat*);
    GLES_CALL(void, glGetUniformiv, GLuint, GLint, GLint*);
    LOAD_GLES(glGetIntegerv);
    GLint bound = 0, face = 0, front = 0;
    gles_glGetIntegerv(GL_CURRENT_PROGRAM, &bound); gles_glGetIntegerv(GL_CULL_FACE_MODE, &face); gles_glGetIntegerv(GL_FRONT_FACE, &front);
    OUT("dump prog %u, driver has %d, game's %u, %s first %d count %d, cull %d %s front %s\n", id, bound, glstate->glsl->program, PrintEnum(mode), first, count,
        glstate->enable.cull_face, PrintEnum(face), PrintEnum(front));
    if(p->last_vert) log_source("vertex shader of", id, p->last_vert->converted);
    if(p->last_frag) log_source("fragment shader of", id, p->last_frag->converted);
    int slots[MAX_VATTRIB]; int nslots = 0;
    for(GLuint i = 0; i < (GLuint)hardext.maxvattrib; i++) {
        char name[128] = ""; GLsizei len = 0; GLint size = 0; GLenum kind = 0;
        GLint attribs = 0; GLES_CALL(void, glGetProgramiv, GLuint, GLenum, GLint*); glGetProgramiv(id, GL_ACTIVE_ATTRIBUTES, &attribs);
        if(i >= (GLuint)attribs) break;
        glGetActiveAttrib(id, i, sizeof(name) - 1, &len, &size, &kind, name);
        GLint loc = glGetAttribLocation(id, name), on = 0, n = 0, stride = 0, at = 0, norm = 0, buffer = 0; void *ptr = NULL;
        if(loc < 0) continue;
        glGetVertexAttribiv(loc, GL_VERTEX_ATTRIB_ARRAY_ENABLED, &on); glGetVertexAttribiv(loc, GL_VERTEX_ATTRIB_ARRAY_SIZE, &n);
        glGetVertexAttribiv(loc, GL_VERTEX_ATTRIB_ARRAY_STRIDE, &stride); glGetVertexAttribiv(loc, GL_VERTEX_ATTRIB_ARRAY_TYPE, &at);
        glGetVertexAttribiv(loc, GL_VERTEX_ATTRIB_ARRAY_NORMALIZED, &norm); glGetVertexAttribiv(loc, GL_VERTEX_ATTRIB_ARRAY_BUFFER_BINDING, &buffer);
        glGetVertexAttribPointerv(loc, GL_VERTEX_ATTRIB_ARRAY_POINTER, &ptr);
        OUT(" attribute %s loc %d slot %d on %d size %d %s norm %d stride %d buffer %d pointer %p\n", name, loc, p->va_slot[loc], on, n, PrintEnum(at), norm, stride, buffer, ptr);
        slots[nslots++] = p->va_slot[loc];
    }
    GLint uniforms = 0; { GLES_CALL(void, glGetProgramiv, GLuint, GLenum, GLint*); glGetProgramiv(id, GL_ACTIVE_UNIFORMS, &uniforms); }
    for(GLint i = 0; i < uniforms; i++) {
        char name[128] = ""; GLsizei len = 0; GLint size = 0; GLenum kind = 0;
        glGetActiveUniform(id, i, sizeof(name) - 1, &len, &size, &kind, name);
        GLint loc = glGetUniformLocation(id, name);
        if(loc < 0) continue;
        GLfloat v[16] = {0}; int n = kind == GL_FLOAT_MAT4 ? 16 : kind == GL_FLOAT_MAT3 ? 9 : kind == GL_FLOAT_VEC4 || kind == GL_FLOAT_MAT2 ? 4 : kind == GL_FLOAT_VEC3 ? 3 : kind == GL_FLOAT_VEC2 ? 2 : 1;
        if(kind == GL_SAMPLER_2D || kind == GL_SAMPLER_CUBE || kind == GL_INT) { GLint k = 0; glGetUniformiv(id, loc, &k); v[0] = k; }
        else glGetUniformfv(id, loc, v);
        char text[16*14 + 1]; int used = 0;
        for(int k = 0; k < n; k++) used += snprintf(text + used, sizeof(text) - used, " %.5g", v[k]);
        OUT(" uniform %s[%d]%s\n", name, size, text);
    }
    for(int s = 0; s < nslots; s++) {
        vertexattrib_t *w = &glstate->vao->vertexattrib[slots[s]];
        const char *base = (const char*)((uintptr_t)w->pointer + (w->buffer ? (uintptr_t)w->buffer->data : 0));
        if(!w->enabled || !base || (w->type != GL_FLOAT && w->type != GL_UNSIGNED_BYTE)) continue;
        int stride = w->stride ? w->stride : (int)(w->size * (w->type == GL_FLOAT ? sizeof(GLfloat) : 1));
        int from = type ? 0 : first, n = type ? 0 : (count < 24 ? count : 24);
        if(type) for(int k = 0; k < count && k < 72; k++) {         // indexed: as many vertices as the first triangles use
            int v = type == GL_UNSIGNED_SHORT ? ((const GLushort*)indices)[k] : type == GL_UNSIGNED_INT ? (int)((const GLuint*)indices)[k] : ((const GLubyte*)indices)[k];
            if(v >= n) n = v + 1;
        }
        if(n > 24) n = 24;
        for(int v = 0; v < n; v++) {
            char text[4*14 + 1]; int used = 0; const char *c = base + (size_t)(from + v)*stride;
            for(int k = 0; k < w->size && k < 4; k++) used += snprintf(text + used, sizeof(text) - used, " %.4g", w->type == GL_FLOAT ? ((const GLfloat*)c)[k] : ((const GLubyte*)c)[k]);
            OUT(" slot %d vertex %d:%s\n", slots[s], from + v, text);
        }
    }
    if(type == GL_UNSIGNED_SHORT) for(int k = 0; k < count && k < 96; k += 24) {
        char text[24*7 + 1] = ""; int used = 0;
        for(int j = k; j < count && j < k + 24; j++) used += snprintf(text + used, sizeof(text) - used, " %d", ((const GLushort*)indices)[j]);
        OUT(" indices%s\n", text);
    }
    for(int u = 0; u < hardext.maxtex && u < 4; u++) dump_texture(u);
    OUT("dump end %u\n", id);
}

int gl4es_drawdebug(GLenum mode, GLint first, GLsizei count, GLenum type, const GLvoid *indices, const GLvoid *client_indices) {
    read_commands();
    if(!listing && !nrules) return 0;
    if(!glstate->gleshard->glprogram) return 0;
    GLuint id = glstate->gleshard->glprogram->id; unsigned what = 0;
    if(listing) list_draw(id, mode, count);
    for(int i = 0; i < nrules; i++) if(rules[i].id == id) what |= rules[i].what;
    if(what & DUMP) {
        int done = ndumped == MAX_IDS;
        for(int i = 0; i < ndumped; i++) if(dumped[i] == id) done = 1;
        if(!done) { dumped[ndumped++] = id; dump_draw(id, mode, first, count, type, client_indices); }
    }
    if(what & HIDE) return 1;
    if(!(what & (NOCULL|NODEPTH|SPLIT))) return 0;
    LOAD_GLES(glEnable); LOAD_GLES(glDisable); LOAD_GLES(glDrawArrays); LOAD_GLES(glDrawElements);
    if(what & NOCULL) gles_glDisable(GL_CULL_FACE);
    if(what & NODEPTH) gles_glDisable(GL_DEPTH_TEST);
    int step = (what & SPLIT) && mode == GL_TRIANGLES ? 3 : count, bytes = type == GL_UNSIGNED_INT ? 4 : type == GL_UNSIGNED_SHORT ? 2 : 1;
    for(int k = 0; k + step <= count && step; k += step) {
        if(type) gles_glDrawElements(mode, step, type, (const char*)indices + (size_t)k*bytes);
        else gles_glDrawArrays(mode, first + k, step);
    }
    if((what & NOCULL) && glstate->enable.cull_face) gles_glEnable(GL_CULL_FACE);
    if((what & NODEPTH) && glstate->enable.depth_test) gles_glEnable(GL_DEPTH_TEST);
    return 1;
}

#endif // DRAW_DEBUG
