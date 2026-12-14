/* See maplines.h. The whole file goes into one vertex buffer; each piece
 * of line is an instance of a quad whose ends are two neighbouring points,
 * widened on screen by the vertex shader. */
#include "maplines.h"

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "gl.h"
#include "log.h"

/* Keep in step with tools/make_map.py. */
enum { LINE_COAST, LINE_BORDER, LINE_DISPUTED, LINE_NATION, LINE_LAKE, LINE_RIVER, LINE_KINDS };
#define LODS 3
#define POINT_BYTES 12
#define CHUNK_BYTES 28

typedef struct {
    int kind, lod;
    float south, north, west, east;
    uint32_t first, count;
} chunk;

typedef struct {
    float width;      /* px at 100%, without the dark edge */
    float r, g, b, a;
    float edge;       /* how dark the edge is, 0-1 */
    float from_km_px; /* fades in below this scale (0: always there) */
    float to_km_px;   /* and is gone again here: closer than the data is good for */
    int dashed;
} line_style;

static const line_style STYLES[LINE_KINDS] = {
    [LINE_COAST] = { 1.0f, 0.80f, 0.90f, 0.95f, 0.55f, 0.25f, 0, 0.12f, 0 },
    [LINE_BORDER] = { 1.2f, 1.00f, 0.93f, 0.72f, 0.80f, 0.45f, 0, 0, 0 },
    [LINE_DISPUTED] = { 1.2f, 1.00f, 0.93f, 0.72f, 0.80f, 0.45f, 0, 0, 1 },
    [LINE_NATION] = { 1.0f, 1.00f, 0.93f, 0.72f, 0.55f, 0.35f, 4.0f, 0, 0 },
    [LINE_LAKE] = { 1.0f, 0.55f, 0.78f, 0.95f, 0.55f, 0.15f, 6.0f, 0.12f, 0 },
    [LINE_RIVER] = { 1.1f, 0.38f, 0.66f, 0.95f, 0.65f, 0.15f, 3.5f, 0.06f, 0 },
};
/* Bottom to top. */
static const int ORDER[LINE_KINDS] = { LINE_RIVER, LINE_LAKE, LINE_COAST,
                                       LINE_NATION, LINE_DISPUTED, LINE_BORDER };

static chunk *chunks;
static int n_chunks;
static GLuint prog, vao, vbo;
static GLint u_vp, u_cam, u_size, u_half, u_col, u_edge, u_dash;

static const char *LINE_VS =
    "#version 330 core\n"
    "layout(location = 0) in vec3 a;\n" /* lat, lon (degrees), km along */
    "layout(location = 1) in vec3 b;\n"
    "uniform mat4 vp;\n"
    "uniform vec3 cam;\n"
    "uniform vec2 size;\n"
    "uniform float half_w;\n" /* px, dark edge and smoothing included */
    "out float v_d;\n"
    "out float v_km;\n"
    "vec3 unit(vec3 p) {\n"
    "    float la = radians(p.x), lo = radians(p.y);\n"
    "    return vec3(cos(la) * sin(lo), sin(la), cos(la) * cos(lo));\n"
    "}\n"
    "void main() {\n"
    "    gl_Position = vec4(2.0, 2.0, 2.0, 1.0);\n" /* off screen: not drawn */
    "    v_d = 0.0;\n"
    "    v_km = 0.0;\n"
    "    if (a.x > 900.0 || b.x > 900.0)\n"
    "        return;\n"
    "    vec3 na = unit(a), nb = unit(b);\n"
    "    if (dot(na, cam) <= 6371.0 || dot(nb, cam) <= 6371.0)\n"
    "        return;\n" /* past the horizon */
    "    vec4 ca = vp * vec4(na * 6371.0 - cam, 1.0);\n"
    "    vec4 cb = vp * vec4(nb * 6371.0 - cam, 1.0);\n"
    "    if (ca.w <= 0.0 || cb.w <= 0.0)\n"
    "        return;\n"
    "    vec2 sa = ca.xy / ca.w * size * 0.5, sb = cb.xy / cb.w * size * 0.5;\n"
    "    vec2 d = sb - sa;\n"
    "    float l = length(d);\n"
    "    d = l > 1e-4 ? d / l : vec2(1.0, 0.0);\n"
    "    float end = float(gl_VertexID & 1), side = float((gl_VertexID >> 1) & 1) * 2.0 - 1.0;\n"
    "    vec2 p = mix(sa, sb, end) + vec2(-d.y, d.x) * side * half_w;\n"
    "    v_d = side * half_w;\n"
    "    v_km = mix(a.z, b.z, end);\n"
    "    gl_Position = vec4(p / (size * 0.5), 0.0, 1.0);\n"
    "}\n";

static const char *LINE_FS =
    "#version 330 core\n"
    "in float v_d;\n"
    "in float v_km;\n"
    "uniform float half_w;\n"
    "uniform vec4 col;\n"
    "uniform float edge;\n"
    "uniform float dash;\n" /* km for a dash and its gap, or 0 */
    "out vec4 frag;\n"
    "void main() {\n"
    "    if (dash > 0.0 && fract(v_km / dash) > 0.6)\n"
    "        discard;\n"
    /* The line, then a dark edge 1 px wide outside it. */
    "    float d = abs(v_d), core = half_w - 1.5;\n"
    "    float in_line = 1.0 - smoothstep(core - 0.5, core + 0.5, d);\n"
    "    float in_edge = (1.0 - smoothstep(half_w - 1.0, half_w, d)) * edge;\n"
    "    float alpha = max(in_line, in_edge) * col.a;\n"
    "    frag = vec4(col.rgb * in_line * col.a, alpha);\n"
    "}\n";

static int read_chunks(FILE *f, uint32_t n)
{
    uint32_t i;
    chunks = calloc(n ? n : 1, sizeof(*chunks));
    if (!chunks)
        return -1;
    for (i = 0; i < n; i++) {
        unsigned char e[CHUNK_BYTES];
        chunk *c = &chunks[i];
        if (fread(e, 1, sizeof(e), f) != sizeof(e))
            return -1;
        c->kind = e[0];
        c->lod = e[1];
        memcpy(&c->south, e + 4, 4);
        memcpy(&c->north, e + 8, 4);
        memcpy(&c->west, e + 12, 4);
        memcpy(&c->east, e + 16, 4);
        memcpy(&c->first, e + 20, 4);
        memcpy(&c->count, e + 24, 4);
    }
    n_chunks = (int)n;
    return 0;
}

int maplines_init(const char *path)
{
    FILE *f = fopen(path, "rb");
    unsigned char head[16];
    uint32_t version = 0, nc = 0, np = 0;
    void *points = NULL;
    long at;
    int i, ok = 0;

    if (!f) {
        LOG("globe: no map lines at %s", path);
        return -1;
    }
    if (fread(head, 1, 16, f) == 16 && memcmp(head, "ENSL", 4) == 0) {
        memcpy(&version, head + 4, 4);
        memcpy(&nc, head + 8, 4);
        memcpy(&np, head + 12, 4);
        at = 16 + (long)nc * CHUNK_BYTES;
        /* The sizes must match the file before anything is allocated. */
        if (version == 1 && fseek(f, 0, SEEK_END) == 0 &&
            ftell(f) == at + (long)np * POINT_BYTES && fseek(f, 16, SEEK_SET) == 0 &&
            read_chunks(f, nc) == 0 && (points = malloc((size_t)np * POINT_BYTES + 1)) != NULL)
            ok = fread(points, POINT_BYTES, np, f) == np;
    }
    fclose(f);
    for (i = 0; ok && i < n_chunks; i++)
        if (chunks[i].kind >= LINE_KINDS || chunks[i].lod >= LODS || chunks[i].first > np ||
            chunks[i].count > np - chunks[i].first)
            ok = 0;
    if (ok)
        prog = gl_build(LINE_VS, LINE_FS, "map lines");
    if (!ok || !prog) {
        LOG("globe: could not use the map lines in %s", path);
        free(points);
        free(chunks);
        chunks = NULL;
        n_chunks = 0;
        return -1;
    }
    u_vp = glGetUniformLocation(prog, "vp");
    u_cam = glGetUniformLocation(prog, "cam");
    u_size = glGetUniformLocation(prog, "size");
    u_half = glGetUniformLocation(prog, "half_w");
    u_col = glGetUniformLocation(prog, "col");
    u_edge = glGetUniformLocation(prog, "edge");
    u_dash = glGetUniformLocation(prog, "dash");
    glGenVertexArrays(1, &vao);
    glBindVertexArray(vao);
    glGenBuffers(1, &vbo);
    glBindBuffer(GL_ARRAY_BUFFER, vbo);
    glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)np * POINT_BYTES, points, GL_STATIC_DRAW);
    for (i = 0; i < 2; i++) {
        glEnableVertexAttribArray((GLuint)i);
        glVertexAttribDivisor((GLuint)i, 1);
    }
    glBindVertexArray(0);
    free(points);
    LOG("globe: map lines, %d pieces, %u points", n_chunks, (unsigned)np);
    return 0;
}

void maplines_shutdown(void)
{
    if (vbo)
        glDeleteBuffers(1, &vbo);
    if (vao)
        glDeleteVertexArrays(1, &vao);
    if (prog)
        glDeleteProgram(prog);
    free(chunks);
    chunks = NULL;
    n_chunks = 0;
    vbo = vao = prog = 0;
}

void maplines_draw(const maplines_view *v)
{
    /* Simplified lines, as long as what they leave out is under a pixel. */
    int lod = v->km_per_px > 3.0 ? 0 : v->km_per_px > 0.6 ? 1 : 2, k, i;
    /* A dash and its gap are 8 to 16 px, in steps so they don't crawl
     * while zooming. */
    double dash = exp2(ceil(log2(v->km_per_px * 8.0 * v->scale)));

    if (!n_chunks)
        return;
    glUseProgram(prog);
    glUniformMatrix4fv(u_vp, 1, GL_FALSE, v->vp);
    glUniform3f(u_cam, (float)v->cam[0], (float)v->cam[1], (float)v->cam[2]);
    glUniform2f(u_size, (float)v->w, (float)v->h);
    glBindVertexArray(vao);
    glBindBuffer(GL_ARRAY_BUFFER, vbo);
    glEnable(GL_BLEND);
    glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    for (k = 0; k < LINE_KINDS; k++) {
        int kind = ORDER[k];
        const line_style *s = &STYLES[kind];
        double fade = 1.0;
        if (s->from_km_px > 0)
            fade = (s->from_km_px - v->km_per_px) / (s->from_km_px * 0.4);
        if (s->to_km_px > 0)
            fade = fmin(fade, (v->km_per_px - s->to_km_px) / s->to_km_px);
        if (fade <= 0)
            continue;
        if (fade > 1)
            fade = 1;
        glUniform1f(u_half, s->width * v->scale * 0.5f + 1.5f);
        glUniform4f(u_col, s->r, s->g, s->b, s->a * (float)fade);
        glUniform1f(u_edge, s->edge);
        glUniform1f(u_dash, s->dashed ? (float)dash : 0.0f);
        for (i = 0; i < n_chunks; i++) {
            const chunk *c = &chunks[i];
            size_t at = (size_t)c->first * POINT_BYTES;
            if (c->kind != kind || c->lod != lod || c->count < 2 ||
                !v->visible(c->north, c->south, c->west, c->east))
                continue;
            glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, POINT_BYTES, (void *)at);
            glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, POINT_BYTES,
                                  (void *)(at + POINT_BYTES));
            glDrawArraysInstanced(GL_TRIANGLE_STRIP, 0, 4, (GLsizei)c->count - 1);
        }
    }
    glBindVertexArray(0);
}
