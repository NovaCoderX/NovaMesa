// The driver's direct lines (amesa_choose_line) against swrast's own: random
// lines in a small window, most of them clipped by its edges, each drawn both
// ways and compared pixel by pixel, colour and depth.  See build.sh.
//
//   out/lines [count]
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "libraries/Picasso96.h"
#include <GL/gl.h>
#include <GL/amiga_mesa.h>
#include "amiga_mesa_def.h"
#include "context.h"
#include "swrast/s_context.h"
#include "swrast/s_lines.h"

#define W 37
#define H 29

unsigned swap_sink;

typedef void (*choose_func)(GLcontext*);
static AMesaContext *actx;
static choose_func direct_choose;
static int slow, slow_total;
static swrast_line_func real_swrast_line;

static unsigned rnd_state = 12345;
static int irand(int lo, int hi) { rnd_state = rnd_state * 1103515245u + 12345u; return lo + (int) ((rnd_state >> 8) % (unsigned) (hi - lo + 1)); }

// Stands in for swrast's function, to count the lines the driver hands back.
static void counting_line(GLcontext *ctx, const SWvertex *v0, const SWvertex *v1) { slow++; real_swrast_line(ctx, v0, v1); }

static void direct_counted(GLcontext *ctx) {
	direct_choose(ctx);
	real_swrast_line = (swrast_line_func) actx->swrast_line;
	actx->swrast_line = (void (*)(void)) counting_line;
}

struct shot { GLubyte color[W * H * 4]; GLfloat depth[W * H]; };

static void draw(struct shot *s, choose_func choose, const int *p, const float *c, float zclear) {
	GLcontext *ctx = _mesa_get_current_context();
	SWRAST_CONTEXT(ctx)->choose_line = choose;
	_swrast_InvalidateState(ctx, ~0u);
	glClearDepth(zclear);
	glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
	glBegin(GL_LINES);
	glColor3fv(c); glVertex3i(p[0], p[1], p[2]);
	glColor3fv(c + 3); glVertex3i(p[3], p[4], p[5]);
	glEnd();
	glFlush();
	glReadPixels(0, 0, W, H, GL_RGBA, GL_UNSIGNED_BYTE, s->color);
	glReadPixels(0, 0, W, H, GL_DEPTH_COMPONENT, GL_FLOAT, s->depth);
}

int main(int argc, char **argv) {
	static struct BitMap bm; static struct RastPort rp = { &bm }; static struct Screen scr; static struct Window win;
	static struct shot a, b;
	static const char *names[3] = { "no depth", "LESS", "LEQUAL" };
	int count = (argc > 1) ? atoi(argv[1]) : 100000, mode, i, k, bad = 0;

	win.Width = W; win.Height = H; win.RPort = &rp; win.WScreen = &scr;
	actx = amesa_create_context(&win);
	if (!actx) { printf("no ctx\n"); return 1; }
	amesa_make_current(actx);
	glMatrixMode(GL_PROJECTION); glLoadIdentity(); glOrtho(0, W, 0, H, -10, 10);
	direct_choose = SWRAST_CONTEXT(_mesa_get_current_context())->choose_line;

	for (mode = 0; mode < 3; mode++) {
		int drawn = 0;
		if (mode) { glEnable(GL_DEPTH_TEST); glDepthFunc(mode == 1 ? GL_LESS : GL_LEQUAL); } else glDisable(GL_DEPTH_TEST);
		slow = 0;
		for (i = 0; i < count; i++) {
			int p[6]; float c[6];
			p[0] = irand(-15, W + 15); p[1] = irand(-15, H + 15); p[2] = irand(-9, 9);
			p[3] = irand(-15, W + 15); p[4] = irand(-15, H + 15); p[5] = irand(-9, 9);
			switch (i & 7) {
				case 0: p[4] = p[1]; break;                                   // across
				case 1: p[3] = p[0]; break;                                   // up and down
				case 2: p[4] = p[1] + (p[3] - p[0]); break;                   // diagonal
				case 3: p[3] = irand(W - 2, W + 2); p[0] = irand(W - 4, W); break; // steep, along the right edge
				case 4: p[4] = irand(H - 2, H + 2); p[1] = irand(H - 4, H); break; // flat, along the top
			}
			for (k = 0; k < 6; k++) c[k] = irand(0, 255) / 255.0f;
			if (i & 8) memcpy(c + 3, c, 3 * sizeof(float));
			draw(&a, direct_counted, p, c, 0.75f);
			draw(&b, _swrast_choose_line, p, c, 0.75f);
			for (k = 0; k < W * H * 4 && !b.color[k]; k++) ;
			drawn += k < W * H * 4;
			if (memcmp(&a, &b, sizeof a)) {
				if (bad++ < 10) printf("%s: (%d,%d,%d)-(%d,%d,%d) differs\n", names[mode], p[0], p[1], p[2], p[3], p[4], p[5]);
			}
		}
		printf("%-9s %d lines, %d with pixels, %d handed back to swrast\n", names[mode], count, drawn, slow);
	}
	printf(bad ? "%d DIFFER\n" : "all the same\n", bad);
	return bad != 0;
}
