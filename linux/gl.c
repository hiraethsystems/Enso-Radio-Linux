#define ENSO_GL_NO_ALIASES
#include "gl.h"

#include <SDL3/SDL.h>

#include "log.h"

#define ENSO_GL_DEFINE(name, ret, args) ret(APIENTRY *enso_##name) args;
ENSO_GL_FUNCS(ENSO_GL_DEFINE)
#undef ENSO_GL_DEFINE

int gl_load(const char **missing)
{
#define ENSO_GL_LOAD(name, ret, args)                                                           \
    enso_##name = (ret(APIENTRY *) args)SDL_GL_GetProcAddress(#name);                           \
    if (!enso_##name) {                                                                         \
        *missing = #name;                                                                      \
        return -1;                                                                             \
    }
    ENSO_GL_FUNCS(ENSO_GL_LOAD)
#undef ENSO_GL_LOAD
    return 0;
}

GLuint gl_build(const char *vs_src, const char *fs_src, const char *what)
{
    GLuint vs = enso_glCreateShader(GL_VERTEX_SHADER), fs = enso_glCreateShader(GL_FRAGMENT_SHADER), p;
    GLint ok = 0;
    char log[1024];
    enso_glShaderSource(vs, 1, &vs_src, NULL);
    enso_glCompileShader(vs);
    enso_glGetShaderiv(vs, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        enso_glGetShaderInfoLog(vs, sizeof(log), NULL, log);
        LOG("%s: vertex shader: %s", what, log);
        return 0;
    }
    enso_glShaderSource(fs, 1, &fs_src, NULL);
    enso_glCompileShader(fs);
    enso_glGetShaderiv(fs, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        enso_glGetShaderInfoLog(fs, sizeof(log), NULL, log);
        LOG("%s: fragment shader: %s", what, log);
        return 0;
    }
    p = enso_glCreateProgram();
    enso_glAttachShader(p, vs);
    enso_glAttachShader(p, fs);
    enso_glLinkProgram(p);
    enso_glDeleteShader(vs);
    enso_glDeleteShader(fs);
    enso_glGetProgramiv(p, GL_LINK_STATUS, &ok);
    if (!ok) {
        enso_glGetProgramInfoLog(p, sizeof(log), NULL, log);
        LOG("%s: link: %s", what, log);
        return 0;
    }
    return p;
}
