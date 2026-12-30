// Do all triangle functions give the very same pixels and depths?  Applications
// draw a surface again in another state with GL_LEQUAL and count on it.
//
// Random triangles, many of them clipped or thin, each drawn in states that
// select different functions; what is in the depth buffer has to be the same
// each time.  See build.sh.
//
//   out/depth [count]
//
// The set-up is one function for that reason (_swrast_setup_triangle()).  This
// test finds a mistake in it or around it, but not one that depends on Emu68
// keeping FPU registers as doubles; that is why it is one function, not inlined.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "libraries/Picasso96.h"
#include <GL/gl.h>
#include <GL/amiga_mesa.h>
#include "amiga_mesa_def.h"
#include "context.h"
#include "swrast/s_context.h"

#define W 96
#define H 72

unsigned swap_sink;

static unsigned rnd_state = 12345;
static int irand(int lo, int hi) { rnd_state = rnd_state * 1103515245u + 12345u; return lo + (int) ((rnd_state >> 8) % (unsigned) (hi - lo + 1)); }
static float frand(float lo, float hi) { return lo + (hi - lo) * irand(0, 65535) / 65535.0f; }

static GLuint tex_rgb, tex_rgba, tex_grey, tex_colour;

static GLuint texture(int size, int comps, int grey, GLenum min, GLenum mag) {
	static GLubyte data[64 * 64 * 4];
	GLuint id; int i, level;
	glGenTextures(1, &id); glBindTexture(GL_TEXTURE_2D, id);
	for (i = 0; i < size * size * comps; i++) data[i] = (grey && i % comps) ? data[i - 1] : irand(0, 255);
	for (level = 0; size; level++, size >>= 1)
		glTexImage2D(GL_TEXTURE_2D, level, comps == 4 ? GL_RGBA : GL_RGB, size, size, 0, comps == 4 ? GL_RGBA : GL_RGB, GL_UNSIGNED_BYTE, data);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, min); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, mag);
	return id;
}

static void unit(int u, GLuint tex, GLenum env) {
	glActiveTextureARB(GL_TEXTURE0_ARB + u);
	if (tex) { glEnable(GL_TEXTURE_2D); glBindTexture(GL_TEXTURE_2D, tex); glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, env); }
	else glDisable(GL_TEXTURE_2D);
}

static const char *names[] = {
	"flat", "smooth", "one texture", "... and blended", "... and fog", "GL_FASTEST, REPLACE", "GL_FASTEST, MODULATE", "trilinear",
	"texture x grey lightmap", "texture x coloured lightmap", "... and blended", "decal", "two trilinear textures", "lightmap, REPLACE by alpha test"
};
#define STATES ((int) (sizeof names / sizeof names[0]))

static void state(int s) {
	int mip = (s != 5 && s != 6), tri = (s == 7 || s == 12);
	unit(1, 0, 0); unit(0, 0, 0);
	glDisable(GL_BLEND); glDisable(GL_FOG); glDisable(GL_ALPHA_TEST);
	glShadeModel(s == 0 ? GL_FLAT : GL_SMOOTH);
	glHint(GL_PERSPECTIVE_CORRECTION_HINT, (s == 5 || s == 6) ? GL_FASTEST : GL_NICEST);
	if (s >= 2 && s <= 7) unit(0, tex_rgb, s == 5 ? GL_REPLACE : GL_MODULATE);
	if (s == 3 || s == 10) { glEnable(GL_BLEND); glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA); }
	if (s == 4) glEnable(GL_FOG);
	if (s >= 8) unit(0, tex_rgb, GL_REPLACE);
	if (s == 8 || s == 10 || s == 13) unit(1, tex_grey, GL_MODULATE);
	if (s == 9 || s == 12) unit(1, tex_colour, GL_MODULATE);
	if (s == 11) unit(1, tex_rgba, GL_DECAL);
	if (s == 13) { glEnable(GL_ALPHA_TEST); glAlphaFunc(GL_GEQUAL, 0.0f); }
	glActiveTextureARB(GL_TEXTURE0_ARB);
	if (s >= 2) glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, tri ? GL_LINEAR_MIPMAP_LINEAR : mip ? GL_NEAREST_MIPMAP_NEAREST : GL_NEAREST);
	if (s >= 2) glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, tri ? GL_LINEAR : GL_NEAREST);
}

int main(int argc, char **argv) {
	static struct BitMap bm; static struct RastPort rp = { &bm }; static struct Screen scr; static struct Window win;
	static GLushort first[W * H];
	int count = (argc > 1) ? atoi(argv[1]) : 20000, i, k, s, bad = 0, pixels = 0;
	int differ[STATES] = { 0 }, functions = 0;
	swrast_tri_func seen[STATES];
	AMesaContext *actx;
	GLcontext *ctx;

	win.Width = W; win.Height = H; win.RPort = &rp; win.WScreen = &scr;
	actx = amesa_create_context(&win);
	if (!actx) { printf("no ctx\n"); return 1; }
	amesa_make_current(actx);
	ctx = _mesa_get_current_context();
	glMatrixMode(GL_PROJECTION); glLoadIdentity(); glFrustum(-4, 4, -3, 3, 4, 4096);
	glEnable(GL_DEPTH_TEST); glDepthFunc(GL_LEQUAL);
	tex_rgb = texture(64, 3, 0, GL_NEAREST_MIPMAP_NEAREST, GL_NEAREST);
	tex_rgba = texture(32, 4, 0, GL_NEAREST, GL_NEAREST);
	tex_grey = texture(16, 3, 1, GL_LINEAR, GL_LINEAR);
	tex_colour = texture(16, 3, 0, GL_LINEAR, GL_LINEAR);

	for (i = 0; i < count; i++) {
		float v[3][3], t[3][4], c[3][4], z = (i & 1) ? frand(5, 60) : frand(5, 4000);
		for (k = 0; k < 3; k++) {
			int j;
			v[k][2] = -((i & 6) == 6 ? frand(2, 5000) : z * frand(0.7f, 1.4f));
			v[k][0] = frand(-1.3f, 1.3f) * -v[k][2]; v[k][1] = frand(-1, 1) * -v[k][2];
			for (j = 0; j < 4; j++) { t[k][j] = frand(-8, 8); c[k][j] = irand(0, 255) / 255.0f; }
		}
		if ((i & 24) == 8) for (k = 0; k < 3; k++) v[2][k] = v[1][k] + (v[1][k] - v[0][k]) * 0.4f + frand(-0.2f, 0.2f);  // a sliver
		if ((i & 24) == 16) for (k = 0; k < 3; k++) { v[1][k] = v[0][k] + frand(-0.05f, 0.05f) * z; v[2][k] = v[0][k] + frand(-0.05f, 0.05f) * z; }  // small
		for (s = 0; s < STATES; s++) {
			const GLushort *buf;
			state(s);
			glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
			glBegin(GL_TRIANGLES);
			for (k = 0; k < 3; k++) {
				glColor4fv(c[k]);
				glMultiTexCoord2fARB(GL_TEXTURE0_ARB, t[k][0], t[k][1]);
				glMultiTexCoord2fARB(GL_TEXTURE1_ARB, t[k][2], t[k][3]);
				glVertex3fv(v[k]);
			}
			glEnd();
			glFlush();
			if (i == 0) {
				for (k = 0; k < functions && seen[k] != SWRAST_CONTEXT(ctx)->Triangle; k++) ;
				if (k == functions) seen[functions++] = SWRAST_CONTEXT(ctx)->Triangle;
			}
			buf = (const GLushort *) ctx->DrawBuffer->DepthBuffer;
			if (s == 0) {
				memcpy(first, buf, sizeof first);
				for (k = 0; k < W * H; k++) pixels += buf[k] != 0xffff;
			}
			else if (memcmp(first, buf, sizeof first)) {
				if (bad++ < 5) {
					for (k = 0; first[k] == buf[k]; k++) ;
					printf("triangle %d, %s: at %d,%d %d instead of %d\n", i, names[s], k % W, k / W, buf[k], first[k]);
				}
				differ[s]++;
			}
		}
	}
	printf("%d triangles, %.0f pixels each, %d states, %d functions\n", count, (double) pixels / count, STATES, functions);
	for (s = 0; s < STATES; s++) if (differ[s]) printf("  %-32s %d differ\n", names[s], differ[s]);
	printf(bad ? "%d DIFFER\n" : "all the same\n", bad);
	return bad != 0;
}
