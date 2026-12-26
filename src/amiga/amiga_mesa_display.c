/* $Id: $ */

/*
 * Mesa 3-D graphics library
 * Copyright (C) 1995  Brian Paul  (brianp@ssec.wisc.edu)
 *
 * This library is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Library General Public
 * License as published by the Free Software Foundation; either
 * version 2 of the License, or (at your option) any later version.
 *
 * This library is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the GNU
 * Library General Public License for more details.
 *
 * You should have received a copy of the GNU Library General Public
 * License along with this library; if not, write to the Free
 * Software Foundation, Inc., 675 Mass Ave, Cambridge, MA 02139, USA.
 */

#include <stdlib.h>
#include <stdio.h>

#include <GL/amiga_mesa.h>
#include "amiga_mesa_def.h"
#include "amiga_mesa_display.h"
#include <proto/Picasso96.h>
#include <libraries/Picasso96.h>

#include "glheader.h"
#include "context.h"
#include "colormac.h"
#include "dd.h"
#include "depth.h"
#include "extensions.h"
#include "matrix.h"
#include "texformat.h"
#include "teximage.h"
#include "texstore.h"
#include "array_cache/acache.h"
#include "swrast/swrast.h"
#include "swrast_setup/swrast_setup.h"
#include "swrast/s_context.h"
#include "swrast/s_depth.h"
#include "swrast/s_lines.h"
#include "swrast/s_points.h"
#include "swrast/s_triangle.h"
#include "swrast/s_trispan.h"
#include "tnl/tnl.h"
#include "tnl/t_context.h"
#include "tnl/t_pipeline.h"

#define TC_ARGB32(r, g, b, a) (((a) << 24) | ((r) << 16) | ((g) << 8) | (b))

// NOVA: whole-pixel conversion between Mesa's GLchan[4] (R,G,B,A in memory) and
// the ARGB32 back buffer. On a big-endian CPU an RGBA quad read as one 32-bit
// word is 0xRRGGBBAA and the pixel we want is 0xAARRGGBB, i.e. a rotate by 8.
// GCC does not spot that in the byte-wise TC_ARGB32() form: it emits four byte
// loads plus shifts and ORs (14 instructions per pixel on 68k) where this is
// move.l / ror.l #8 / move.l. These loops run for every pixel drawn.
#if defined(__BYTE_ORDER__) && (__BYTE_ORDER__ == __ORDER_BIG_ENDIAN__)
#define RGBA_WORD_TO_ARGB32(v)	(((v) >> 8) | ((v) << 24))
#define ARGB32_TO_RGBA_WORD(v)	(((v) << 8) | ((v) >> 24))
#else
// Little-endian (only used for host-side test builds): word is 0xAABBGGRR.
#define RGBA_WORD_TO_ARGB32(v)	(((v) & 0xff00ff00u) | (((v) & 0xff) << 16) | (((v) >> 16) & 0xff))
#define ARGB32_TO_RGBA_WORD(v)	(((v) & 0xff00ff00u) | (((v) & 0xff) << 16) | (((v) >> 16) & 0xff))
#endif

static const GLubyte* get_string(GLcontext* ctx, GLenum name) {
	if (name == GL_RENDERER) {
		return (GLubyte*) "NovaMesa";
	} else {
		return NULL;
	}
}

void amesa_display_update_state(GLcontext* gl_ctx, GLuint new_state) {
	// Propagate state change information to swrast and swrast_setup
	// modules.  The Amiga driver has no internal GL-dependent state.
	_swrast_InvalidateState(gl_ctx, new_state);
	_swsetup_InvalidateState(gl_ctx, new_state);
	_ac_InvalidateState(gl_ctx, new_state);
	_tnl_InvalidateState(gl_ctx, new_state);
}

static void get_buffer_size(GLframebuffer* buffer, GLuint* width, GLuint* height) {
	GET_CURRENT_CONTEXT(ctx);
	AMesaContext* a_ctx = (AMesaContext*) ctx->DriverCtx;

	if (a_ctx) {
		*width = a_ctx->width;
		*height = a_ctx->height;
	} else {
		*width = 0;
		*height = 0;
	}
}

static void set_buffer(GLcontext* gl_ctx, GLframebuffer* buffer, GLuint bufferBit) {
#ifdef DEBUG
	_mesa_debug(NULL, "set_buffer()....\n");
#endif
	// Note - Not needed as we only use the back buffer for rendering.
}

static void enable(GLcontext* gl_ctx, GLenum pname, GLboolean enable) {
#ifdef DEBUG
	_mesa_debug(NULL, "enable()....\n");
#endif
	// Note - Nothing currently supported.
}

static void flush(GLcontext* gl_ctx) {
#ifdef DEBUG
	_mesa_debug(NULL, "flush()....\n");
#endif
	// Note - Nothing to flush.
}

/*
 * Set the color used to clear the color buffer.
 */
static void clear_color(GLcontext* gl_ctx, const GLfloat color[4]) {
	AMesaContext* a_ctx = (AMesaContext*) gl_ctx->DriverCtx;
	GLubyte r, g, b, a;
	GLuint oldClearColor = a_ctx->clear_color;

	CLAMPED_FLOAT_TO_UBYTE(r, color[RCOMP]);
	CLAMPED_FLOAT_TO_UBYTE(g, color[GCOMP]);
	CLAMPED_FLOAT_TO_UBYTE(b, color[BCOMP]);
	CLAMPED_FLOAT_TO_UBYTE(a, color[ACOMP]);

	a_ctx->clear_color = TC_ARGB32(r, g, b, a);

	// We only do this if the clear color actually changes.
	if (a_ctx->clear_color != oldClearColor) {
		// Total pixels in a non-padded buffer is simply width * height
		GLuint* buffer = (GLuint*) a_ctx->clear_buffer;
		GLuint clr = a_ctx->clear_color;
		GLint total_pixels = a_ctx->width * a_ctx->height;

		for (GLint i = 0; i < total_pixels; i++) {
			buffer[i] = clr;
		}
	}
}

/*
 * Clear the specified region of the color buffer using the clear color
 * or index as specified by one of the two functions above.
 *
 * This procedure clears either the front and/or the back COLOR buffers.
 * Only the "left" buffer is cleared since we are not stereo.
 * Clearing of the other non-color buffers is left to the swrast.
 */
static void clear(GLcontext* gl_ctx, GLbitfield mask, GLboolean all, GLint x, GLint y, GLint width, GLint height) {
	AMesaContext* a_ctx = (AMesaContext*) gl_ctx->DriverCtx;
	const GLuint colorMask = *((GLuint*) &gl_ctx->Color.ColorMask);

	// Only proceed if color masking is off (standard behavior)
	if (colorMask == 0xffffffff) {
		if (mask & DD_BACK_LEFT_BIT) {
			if (all) {
				// Bulk copy the pre-filled clear_buffer into the back_buffer
				// In 32-bit non-padded mode, pitch is exactly width * 4
				CopyMemQuick(a_ctx->clear_buffer, a_ctx->back_buffer, (a_ctx->height * a_ctx->pitch));
			} else {
				// Use 32-bit pointers for ARGB pixels
				GLuint* buffer = (GLuint*)a_ctx->back_buffer;

				// NEW APPROACH: Stride in pixels is just the width
				const GLint stride = a_ctx->width;
				const GLint ymax = a_ctx->height - 1;
				const GLuint clr = a_ctx->clear_color; // Now a 32-bit value

				for (GLint row = 0; row < height; row++) {
					GLint py = ymax - (y + row);
					if ((unsigned) py < (unsigned) a_ctx->height) {
						// Offset into the 32-bit buffer
						GLuint* dst = buffer + (py * stride) + x;

						// Fill the row with 32-bit ARGB values
						for (GLint col = 0; col < width; col++) {
							dst[col] = clr;
						}
					}
				}
			}

			mask &= ~DD_BACK_LEFT_BIT;
		}
	}

	// Pass remaining buffers (like Depth/Stencil) to the software rasterizer
	if (mask) {
		_swrast_Clear(gl_ctx, mask, all, x, y, width, height);
	}
}

/* Write a horizontal span of RGB color pixels with a boolean mask. */
static void write_rgb_span(const GLcontext* gl_ctx, GLuint n, GLint x, GLint y, const GLubyte rgba[][3], const GLubyte mask[]) {
	AMesaContext* a_ctx = (AMesaContext*) gl_ctx->DriverCtx;

	// NOVA: row table removes the per-span multiply
	GLuint* buffer = a_ctx->row[y] + x;

	if (mask) {
		for (GLuint i = 0; i < n; i++) {
			if (mask[i]) {
				// Convert 3-component RGB to 32-bit ARGB (Alpha set to 255/Opaque)
				buffer[i] = TC_ARGB32(rgba[i][RCOMP], rgba[i][GCOMP], rgba[i][BCOMP], 255);
			}
		}
	} else {
		for (GLuint i = 0; i < n; i++) {
			buffer[i] = TC_ARGB32(rgba[i][RCOMP], rgba[i][GCOMP], rgba[i][BCOMP], 255);
		}
	}
}

/* Write a horizontal span of RGBA color pixels with a boolean mask. */
static void write_rgba_span(const GLcontext* gl_ctx, GLuint n, GLint x, GLint y, const GLubyte rgba[][4], const GLubyte mask[]) {
	AMesaContext* a_ctx = (AMesaContext*) gl_ctx->DriverCtx;

	// NOVA: row table removes the multiply that used to run on every span call
	GLuint* buffer = a_ctx->row[y] + x;
	const GLuint* src = (const GLuint*) rgba;	// NOVA: one 32-bit load per pixel

	if (mask) {
		for (GLuint i = 0; i < n; i++) {
			if (mask[i]) {
				const GLuint v = src[i];
				buffer[i] = RGBA_WORD_TO_ARGB32(v);
			}
		}
	} else {
		for (GLuint i = 0; i < n; i++) {
			const GLuint v = src[i];
			buffer[i] = RGBA_WORD_TO_ARGB32(v);
		}
	}
}

/*
 * NOVA: depth test and write in one loop, for swrast's textured fast paths
 * (see WriteRGBASpanDepth in swrast.h).  The depth values and the pixel
 * conversion are exactly those of _mesa_span_interpolate_z(),
 * depth_test_span16() and write_rgba_span() above.
 */
static GLint write_rgba_span_depth(const GLcontext* gl_ctx, GLuint n, GLint x, GLint y, const GLubyte rgba[][4], GLfixed z, GLfixed zStep) {
	AMesaContext* a_ctx = (AMesaContext*) gl_ctx->DriverCtx;
	GLuint* buffer;
	GLushort* zRow;
	const GLuint* src = (const GLuint*) rgba;
	GLint passed = 0;
	GLuint i;

	if (gl_ctx->Visual.depthBits != DEFAULT_SOFTWARE_DEPTH_BITS
			|| DEFAULT_SOFTWARE_DEPTH_BITS != 16
			|| !gl_ctx->DrawBuffer->DepthBuffer
			|| gl_ctx->Color._DrawDestMask != BACK_LEFT_BIT) {
		return -1;
	}

	buffer = a_ctx->row[y] + x;
	zRow = (GLushort*) gl_ctx->DrawBuffer->DepthBuffer + gl_ctx->DrawBuffer->Width * y + x;

	if (gl_ctx->Depth.Func == GL_LESS) {
		for (i = 0; i < n; i++) {
			const GLdepth zv = (GLdepth) FixedToInt(z);
			if (zv < (GLdepth) zRow[i]) {
				const GLuint v = src[i];
				zRow[i] = (GLushort) zv;
				buffer[i] = RGBA_WORD_TO_ARGB32(v);
				passed = 1;
			}
			z += zStep;
		}
	} else if (gl_ctx->Depth.Func == GL_LEQUAL) {
		for (i = 0; i < n; i++) {
			const GLdepth zv = (GLdepth) FixedToInt(z);
			if (zv <= (GLdepth) zRow[i]) {
				const GLuint v = src[i];
				zRow[i] = (GLushort) zv;
				buffer[i] = RGBA_WORD_TO_ARGB32(v);
				passed = 1;
			}
			z += zStep;
		}
	} else {
		return -1;
	}

	return passed;
}

/*
 * Write a horizontal span of pixels with a boolean mask.  The current color
 * is used for all pixels.
 */
static void write_mono_rgba_span(const GLcontext* gl_ctx, GLuint n, GLint x, GLint y, const GLchan color[4], const GLubyte mask[]) {
	AMesaContext* a_ctx = (AMesaContext*) gl_ctx->DriverCtx;

	GLuint hicolor = TC_ARGB32(color[RCOMP], color[GCOMP], color[BCOMP], color[ACOMP]);
	GLuint* buffer = a_ctx->row[y] + x;	// NOVA: row table

	if (mask) {
		for (GLuint i = 0; i < n; i++) {
			if (mask[i]) {
				buffer[i] = hicolor;
			}
		}
	} else {
		for (GLuint i = 0; i < n; i++) {
			buffer[i] = hicolor;
		}
	}
}

/* Write an array of RGBA pixels with a boolean mask. */
static void write_rgba_pixels(const GLcontext* gl_ctx, GLuint n, const GLint x[], const GLint y[], const GLubyte rgba[][4],
		const GLubyte mask[]) {
	AMesaContext* a_ctx = (AMesaContext*) gl_ctx->DriverCtx;
	if (mask) {
		for (GLuint i = 0; i < n; i++) {
			if (mask[i]) {
				// Straightforward 32-bit array indexing
				a_ctx->row[y[i]][x[i]] = TC_ARGB32(rgba[i][0], rgba[i][1], rgba[i][2], rgba[i][3]);	// NOVA
			}
		}
	} else {
		for (GLuint i = 0; i < n; i++) {
			a_ctx->row[y[i]][x[i]] = TC_ARGB32(rgba[i][0], rgba[i][1], rgba[i][2], rgba[i][3]);	// NOVA
		}
	}
}

/*
 * Write an array of pixels with a boolean mask.  The current color
 * is used for all pixels.
 */
static void write_mono_rgba_pixels(const GLcontext* gl_ctx, GLuint n, const GLint x[], const GLint y[], const GLchan color[4],
		const GLubyte mask[]) {
	AMesaContext* a_ctx = (AMesaContext*) gl_ctx->DriverCtx;

	// Convert the single mono color to 32-bit ARGB [cite: 13, 22]
	GLuint hicolor = TC_ARGB32(color[RCOMP], color[GCOMP], color[BCOMP], color[ACOMP]);

	if (mask) {
		for (GLuint i = 0; i < n; i++) {
			if (mask[i]) {
				// Accessing 32-bit pixels using the simplified width stride [cite: 19, 24, 39]
				a_ctx->row[y[i]][x[i]] = hicolor;	// NOVA
			}
		}
	} else {
		for (GLuint i = 0; i < n; i++) {
			a_ctx->row[y[i]][x[i]] = hicolor;	// NOVA
		}
	}
}

/* Read a horizontal span of color pixels. */
static void read_rgba_span(const GLcontext* gl_ctx, GLuint n, GLint x, GLint y, GLubyte rgba[][4]) {
	AMesaContext* a_ctx = (AMesaContext*) gl_ctx->DriverCtx;

	// NOVA: row table, and 32-bit fetches
	const GLuint* src = a_ctx->row[y] + x;

	GLuint* dst = (GLuint*) rgba;	// NOVA: one 32-bit store per pixel

	for (GLuint i = 0; i < n; i++) {
		const GLuint pixel = src[i];
		dst[i] = ARGB32_TO_RGBA_WORD(pixel);
	}
}

/* Read an array of color pixels. */
static void read_rgba_pixels(const GLcontext* gl_ctx, GLuint n, const GLint x[], const GLint y[], GLubyte rgba[][4], const GLubyte mask[]) {
	AMesaContext* a_ctx = (AMesaContext*) gl_ctx->DriverCtx;

	if (mask) {
		for (GLuint i = 0; i < n; i++) {
			if (mask[i]) {
				GLuint color = a_ctx->row[y[i]][x[i]];

				rgba[i][RCOMP] = (GLubyte) ((color >> 16) & 0xff); // Red
				rgba[i][GCOMP] = (GLubyte) ((color >> 8) & 0xff); // Green
				rgba[i][BCOMP] = (GLubyte) (color & 0xff); // Blue
				rgba[i][ACOMP] = (GLubyte) ((color >> 24) & 0xff); // Alpha
			}
		}
	} else {
		for (GLuint i = 0; i < n; i++) {
			GLuint color = a_ctx->row[y[i]][x[i]];

			rgba[i][RCOMP] = (GLubyte) ((color >> 16) & 0xff); // Red
			rgba[i][GCOMP] = (GLubyte) ((color >> 8) & 0xff); // Green
			rgba[i][BCOMP] = (GLubyte) (color & 0xff); // Blue
			rgba[i][ACOMP] = (GLubyte) ((color >> 24) & 0xff); // Alpha
		}
	}
}

/**********************************************************************/
/* NOVA: blending straight into the back buffer                        */
/**********************************************************************/

/*
 * swrast blends by reading the destination span into a GLchan array (through
 * read_rgba_span above), combining it with the source array, and then writing
 * the result back (through write_rgba_span): three loops over the pixels and
 * a pixel-format conversion each way.  These do the same arithmetic in one
 * loop against the ARGB32 words in the buffer.
 *
 * Only the blend modes swrast itself special-cases are handled; anything else
 * returns GL_FALSE and swrast carries on as before.  The per-channel formulas
 * are copied from swrast/s_blend.c so the results are bit-for-bit the same.
 */
enum {
	AMESA_BLEND_NONE = 0,
	AMESA_BLEND_TRANSPARENCY,	/* SRC_ALPHA, ONE_MINUS_SRC_ALPHA */
	AMESA_BLEND_ADD,		/* ONE, ONE */
	AMESA_BLEND_MODULATE,		/* ZERO, SRC_COLOR  or  DST_COLOR, ZERO */
	AMESA_BLEND_MODULATE2X		/* DST_COLOR, SRC_COLOR */
};

/* Mirrors the tests in _swrast_choose_blend_func(). */
static GLint amesa_blend_mode(const GLcontext* ctx) {
	const GLenum srcRGB = ctx->Color.BlendSrcRGB;
	const GLenum dstRGB = ctx->Color.BlendDstRGB;

	if (ctx->Color.BlendEquation != GL_FUNC_ADD_EXT || srcRGB != ctx->Color.BlendSrcA || dstRGB != ctx->Color.BlendDstA) {
		return AMESA_BLEND_NONE;
	}
	if (srcRGB == GL_SRC_ALPHA && dstRGB == GL_ONE_MINUS_SRC_ALPHA) {
		return AMESA_BLEND_TRANSPARENCY;
	}
	if (srcRGB == GL_ONE && dstRGB == GL_ONE) {
		return AMESA_BLEND_ADD;
	}
	if ((srcRGB == GL_ZERO && dstRGB == GL_SRC_COLOR) || (srcRGB == GL_DST_COLOR && dstRGB == GL_ZERO)) {
		return AMESA_BLEND_MODULATE;
	}
	if (srcRGB == GL_DST_COLOR && dstRGB == GL_SRC_COLOR) {
		return AMESA_BLEND_MODULATE2X;
	}
	return AMESA_BLEND_NONE;
}

/* (X) / 255 the way blend_transparency() does it; X may be negative. */
#define AMESA_DIV255(X)	(((X) * 257 + 256) >> 16)

#define AMESA_DST_A(d)	((GLint) ((d) >> 24))
#define AMESA_DST_R(d)	((GLint) (((d) >> 16) & 0xff))
#define AMESA_DST_G(d)	((GLint) (((d) >> 8) & 0xff))
#define AMESA_DST_B(d)	((GLint) ((d) & 0xff))

static INLINE GLuint amesa_blend_transparency(const GLubyte* src, GLuint d) {
	const GLint t = src[ACOMP];

	if (t == 0) {
		return d;
	}
	if (t == 255) {
		return TC_ARGB32((GLuint) src[RCOMP], (GLuint) src[GCOMP], (GLuint) src[BCOMP], 255u);
	}
	{
		const GLint dr = AMESA_DST_R(d), dg = AMESA_DST_G(d), db = AMESA_DST_B(d), da = AMESA_DST_A(d);
		const GLint r = AMESA_DIV255((src[RCOMP] - dr) * t) + dr;
		const GLint g = AMESA_DIV255((src[GCOMP] - dg) * t) + dg;
		const GLint b = AMESA_DIV255((src[BCOMP] - db) * t) + db;
		const GLint a = AMESA_DIV255((t - da) * t) + da;
		return TC_ARGB32((GLuint) (GLubyte) r, (GLuint) (GLubyte) g, (GLuint) (GLubyte) b, (GLuint) (GLubyte) a);
	}
}

static INLINE GLuint amesa_blend_add(const GLubyte* src, GLuint d) {
	GLint r = src[RCOMP] + AMESA_DST_R(d);
	GLint g = src[GCOMP] + AMESA_DST_G(d);
	GLint b = src[BCOMP] + AMESA_DST_B(d);
	GLint a = src[ACOMP] + AMESA_DST_A(d);
	if (r > 255) r = 255;
	if (g > 255) g = 255;
	if (b > 255) b = 255;
	if (a > 255) a = 255;
	return TC_ARGB32((GLuint) r, (GLuint) g, (GLuint) b, (GLuint) a);
}

static INLINE GLuint amesa_blend_modulate(const GLubyte* src, GLuint d) {
	const GLint r = (src[RCOMP] * AMESA_DST_R(d) + 255) >> 8;
	const GLint g = (src[GCOMP] * AMESA_DST_G(d) + 255) >> 8;
	const GLint b = (src[BCOMP] * AMESA_DST_B(d) + 255) >> 8;
	const GLint a = (src[ACOMP] * AMESA_DST_A(d) + 255) >> 8;
	return TC_ARGB32((GLuint) r, (GLuint) g, (GLuint) b, (GLuint) a);
}

static INLINE GLuint amesa_blend_modulate2x(const GLubyte* src, GLuint d) {
	GLint r = (src[RCOMP] * AMESA_DST_R(d) * 2 + 255) >> 8;
	GLint g = (src[GCOMP] * AMESA_DST_G(d) * 2 + 255) >> 8;
	GLint b = (src[BCOMP] * AMESA_DST_B(d) * 2 + 255) >> 8;
	GLint a = (src[ACOMP] * AMESA_DST_A(d) * 2 + 255) >> 8;
	if (r > 255) r = 255;
	if (g > 255) g = 255;
	if (b > 255) b = 255;
	if (a > 255) a = 255;
	return TC_ARGB32((GLuint) r, (GLuint) g, (GLuint) b, (GLuint) a);
}

#define AMESA_BLEND_SPAN_LOOP(FUNC) \
	for (GLuint i = 0; i < n; i++) { \
		if (mask[i]) { \
			buffer[i] = FUNC(rgba[i], buffer[i]); \
		} \
	}

#define AMESA_BLEND_PIXELS_LOOP(FUNC) \
	for (GLuint i = 0; i < n; i++) { \
		if (mask[i]) { \
			GLuint* p = a_ctx->row[y[i]] + x[i]; \
			*p = FUNC(rgba[i], *p); \
		} \
	}

static GLboolean blend_rgba_span(const GLcontext* gl_ctx, GLuint n, GLint x, GLint y, const GLubyte rgba[][4], const GLubyte mask[]) {
	AMesaContext* a_ctx = (AMesaContext*) gl_ctx->DriverCtx;
	GLuint* buffer = a_ctx->row[y] + x;

	switch (amesa_blend_mode(gl_ctx)) {
		case AMESA_BLEND_TRANSPARENCY:
			AMESA_BLEND_SPAN_LOOP(amesa_blend_transparency)
			return GL_TRUE;
		case AMESA_BLEND_ADD:
			AMESA_BLEND_SPAN_LOOP(amesa_blend_add)
			return GL_TRUE;
		case AMESA_BLEND_MODULATE:
			AMESA_BLEND_SPAN_LOOP(amesa_blend_modulate)
			return GL_TRUE;
		case AMESA_BLEND_MODULATE2X:
			AMESA_BLEND_SPAN_LOOP(amesa_blend_modulate2x)
			return GL_TRUE;
		default:
			return GL_FALSE;
	}
}

static GLboolean blend_rgba_pixels(const GLcontext* gl_ctx, GLuint n, const GLint x[], const GLint y[], const GLubyte rgba[][4],
		const GLubyte mask[]) {
	AMesaContext* a_ctx = (AMesaContext*) gl_ctx->DriverCtx;

	switch (amesa_blend_mode(gl_ctx)) {
		case AMESA_BLEND_TRANSPARENCY:
			AMESA_BLEND_PIXELS_LOOP(amesa_blend_transparency)
			return GL_TRUE;
		case AMESA_BLEND_ADD:
			AMESA_BLEND_PIXELS_LOOP(amesa_blend_add)
			return GL_TRUE;
		case AMESA_BLEND_MODULATE:
			AMESA_BLEND_PIXELS_LOOP(amesa_blend_modulate)
			return GL_TRUE;
		case AMESA_BLEND_MODULATE2X:
			AMESA_BLEND_PIXELS_LOOP(amesa_blend_modulate2x)
			return GL_TRUE;
		default:
			return GL_FALSE;
	}
}

/**********************************************************************/
/* NOVA: untextured triangles drawn straight into the back buffer      */
/**********************************************************************/

/*
 * swrast's flat_rgba_triangle / smooth_rgba_triangle push every span through
 * the general span pipeline: fill a mask, interpolate colour and Z into
 * arrays, depth test the arrays, then call the driver to copy the survivors
 * into the buffer.  For big spans that overhead is spread thin, but for small
 * triangles (a span or two each) it is most of the cost.
 *
 * When the state is simple enough -- no texture, blending, fog, stencil,
 * masking, stipple or scissor -- these do the depth test and the pixel write
 * inline instead.  This is the same thing Mesa's own OSMesa and X11 drivers
 * do.  amesa_choose_triangle() picks one of them when it can and otherwise
 * defers to swrast.
 */

#define FIXED_TO_ARGB32(r, g, b, a) \
	TC_ARGB32((GLuint) FixedToInt(r), (GLuint) FixedToInt(g), (GLuint) FixedToInt(b), (GLuint) FixedToInt(a))

#define AMESA_TRI_COMMON \
	AMesaContext* a_ctx = (AMesaContext*) ctx->DriverCtx;

/* Smooth shaded, depth tested with ZTEST. */
#define AMESA_SMOOTH_Z_SPAN(ZTEST) \
	GLuint i; \
	for (i = 0; i < span.end; i++) { \
		const GLdepth z = FixedToDepth(span.z); \
		if (z ZTEST zRow[i]) { \
			pRow[i] = FIXED_TO_ARGB32(span.red, span.green, span.blue, span.alpha); \
			zRow[i] = z; \
		} \
		span.red += span.redStep; \
		span.green += span.greenStep; \
		span.blue += span.blueStep; \
		span.alpha += span.alphaStep; \
		span.z += span.zStep; \
	}

static void smooth_z_less_triangle(GLcontext* ctx, const SWvertex* v0, const SWvertex* v1, const SWvertex* v2) {
	AMESA_TRI_COMMON
#define INTERP_Z 1
#define DEPTH_TYPE DEFAULT_SOFTWARE_DEPTH_TYPE
#define INTERP_RGB 1
#define INTERP_ALPHA 1
#define PIXEL_TYPE GLuint
#define BYTES_PER_ROW (a_ctx->pitch)
#define PIXEL_ADDRESS(X, Y) (a_ctx->row[Y] + (X))
#define RENDER_SPAN(span) AMESA_SMOOTH_Z_SPAN(<)
#include "swrast/s_tritemp.h"
}

static void smooth_z_lequal_triangle(GLcontext* ctx, const SWvertex* v0, const SWvertex* v1, const SWvertex* v2) {
	AMESA_TRI_COMMON
#define INTERP_Z 1
#define DEPTH_TYPE DEFAULT_SOFTWARE_DEPTH_TYPE
#define INTERP_RGB 1
#define INTERP_ALPHA 1
#define PIXEL_TYPE GLuint
#define BYTES_PER_ROW (a_ctx->pitch)
#define PIXEL_ADDRESS(X, Y) (a_ctx->row[Y] + (X))
#define RENDER_SPAN(span) AMESA_SMOOTH_Z_SPAN(<=)
#include "swrast/s_tritemp.h"
}

/* Flat shaded, depth tested. The colour comes from the provoking vertex. */
#define AMESA_FLAT_Z_SPAN(ZTEST) \
	GLuint i; \
	for (i = 0; i < span.end; i++) { \
		const GLdepth z = FixedToDepth(span.z); \
		if (z ZTEST zRow[i]) { \
			pRow[i] = pixel; \
			zRow[i] = z; \
		} \
		span.z += span.zStep; \
	}

static void flat_z_less_triangle(GLcontext* ctx, const SWvertex* v0, const SWvertex* v1, const SWvertex* v2) {
	AMESA_TRI_COMMON
#define INTERP_Z 1
#define DEPTH_TYPE DEFAULT_SOFTWARE_DEPTH_TYPE
#define PIXEL_TYPE GLuint
#define BYTES_PER_ROW (a_ctx->pitch)
#define PIXEL_ADDRESS(X, Y) (a_ctx->row[Y] + (X))
#define SETUP_CODE \
	const GLuint pixel = TC_ARGB32(v2->color[RCOMP], v2->color[GCOMP], v2->color[BCOMP], v2->color[ACOMP]);
#define RENDER_SPAN(span) AMESA_FLAT_Z_SPAN(<)
#include "swrast/s_tritemp.h"
}

static void flat_z_lequal_triangle(GLcontext* ctx, const SWvertex* v0, const SWvertex* v1, const SWvertex* v2) {
	AMESA_TRI_COMMON
#define INTERP_Z 1
#define DEPTH_TYPE DEFAULT_SOFTWARE_DEPTH_TYPE
#define PIXEL_TYPE GLuint
#define BYTES_PER_ROW (a_ctx->pitch)
#define PIXEL_ADDRESS(X, Y) (a_ctx->row[Y] + (X))
#define SETUP_CODE \
	const GLuint pixel = TC_ARGB32(v2->color[RCOMP], v2->color[GCOMP], v2->color[BCOMP], v2->color[ACOMP]);
#define RENDER_SPAN(span) AMESA_FLAT_Z_SPAN(<=)
#include "swrast/s_tritemp.h"
}

/* No depth test at all (2D drawing). */
static void smooth_triangle(GLcontext* ctx, const SWvertex* v0, const SWvertex* v1, const SWvertex* v2) {
	AMESA_TRI_COMMON
#define INTERP_RGB 1
#define INTERP_ALPHA 1
#define PIXEL_TYPE GLuint
#define BYTES_PER_ROW (a_ctx->pitch)
#define PIXEL_ADDRESS(X, Y) (a_ctx->row[Y] + (X))
#define RENDER_SPAN(span) \
	GLuint i; \
	for (i = 0; i < span.end; i++) { \
		pRow[i] = FIXED_TO_ARGB32(span.red, span.green, span.blue, span.alpha); \
		span.red += span.redStep; \
		span.green += span.greenStep; \
		span.blue += span.blueStep; \
		span.alpha += span.alphaStep; \
	}
#include "swrast/s_tritemp.h"
}

static void flat_triangle(GLcontext* ctx, const SWvertex* v0, const SWvertex* v1, const SWvertex* v2) {
	AMESA_TRI_COMMON
#define PIXEL_TYPE GLuint
#define BYTES_PER_ROW (a_ctx->pitch)
#define PIXEL_ADDRESS(X, Y) (a_ctx->row[Y] + (X))
#define SETUP_CODE \
	const GLuint pixel = TC_ARGB32(v2->color[RCOMP], v2->color[GCOMP], v2->color[BCOMP], v2->color[ACOMP]);
#define RENDER_SPAN(span) \
	GLuint i; \
	for (i = 0; i < span.end; i++) { \
		pRow[i] = pixel; \
	}
#include "swrast/s_tritemp.h"
}

/*
 * NOVA: flat shaded and blended, no depth test.  This is what a full-screen
 * tint is (Quake's damage, pickup and underwater blends): one constant colour
 * blended over every pixel.  Through swrast that meant filling a colour array
 * per span, the generic span code and then the blend hook, about a hundred
 * instructions a pixel for what is one blend with a fixed source.  The blend
 * functions are the ones blend_rgba_span() uses, so the result is the same.
 *
 * For a large triangle the blend is turned into four 256-entry tables first.
 * All four blend modes work on each channel separately, and the source is
 * constant, so each channel of the result depends only on the same channel
 * of the destination.  The tables are filled by calling the blend function
 * itself, so they cannot disagree with it, and they are kept until the
 * colour or mode changes (the two triangles of a quad share them).
 */
#define AMESA_BLEND_LUT_MIN_AREA 8192	/* twice the area in pixels: about 4000 pixels */

static GLuint amesa_blend_lut[4][256];		/* A, R, G, B, each already in its place in the pixel */
static GLint amesa_blend_lut_mode = AMESA_BLEND_NONE;
static GLuint amesa_blend_lut_src;

static void amesa_build_blend_lut(GLint mode, const GLubyte* src) {
	const GLuint key = ((GLuint) src[0] << 24) | ((GLuint) src[1] << 16) | ((GLuint) src[2] << 8) | (GLuint) src[3];
	GLuint v;

	if (mode == amesa_blend_lut_mode && key == amesa_blend_lut_src) {
		return;
	}

	for (v = 0; v < 256; v++) {
		const GLuint d = v * 0x01010101u;	/* destination with v in every channel */
		GLuint p;

		switch (mode) {
			case AMESA_BLEND_TRANSPARENCY:
				p = amesa_blend_transparency(src, d);
				break;
			case AMESA_BLEND_ADD:
				p = amesa_blend_add(src, d);
				break;
			case AMESA_BLEND_MODULATE:
				p = amesa_blend_modulate(src, d);
				break;
			default:
				p = amesa_blend_modulate2x(src, d);
				break;
		}

		amesa_blend_lut[0][v] = p & 0xff000000u;
		amesa_blend_lut[1][v] = p & 0x00ff0000u;
		amesa_blend_lut[2][v] = p & 0x0000ff00u;
		amesa_blend_lut[3][v] = p & 0x000000ffu;
	}

	amesa_blend_lut_mode = mode;
	amesa_blend_lut_src = key;
}

/* iArea comes from s_tritemp.h, in 1/256 pixels; its sign is the winding. */
#define AMESA_FLAT_BLEND_SETUP(MODE) \
	const GLboolean useLut = (GLboolean) (areaExtra > 0 \
			|| iArea > AMESA_BLEND_LUT_MIN_AREA * 256 \
			|| iArea < -AMESA_BLEND_LUT_MIN_AREA * 256); \
	if (useLut) \
		amesa_build_blend_lut(MODE, src);

#define AMESA_FLAT_BLEND_SPAN(FUNC) \
	GLuint i; \
	if (useLut) { \
		for (i = 0; i < span.end; i++) { \
			const GLuint d = pRow[i]; \
			pRow[i] = amesa_blend_lut[0][d >> 24] | amesa_blend_lut[1][(d >> 16) & 0xff] \
				| amesa_blend_lut[2][(d >> 8) & 0xff] | amesa_blend_lut[3][d & 0xff]; \
		} \
	} else { \
		for (i = 0; i < span.end; i++) { \
			pRow[i] = FUNC(src, pRow[i]); \
		} \
	}

static void flat_blend_transparency_triangle(GLcontext* ctx, const SWvertex* v0, const SWvertex* v1, const SWvertex* v2) {
	AMESA_TRI_COMMON
	const GLubyte* const src = v2->color;
#define PIXEL_TYPE GLuint
#define BYTES_PER_ROW (a_ctx->pitch)
#define PIXEL_ADDRESS(X, Y) (a_ctx->row[Y] + (X))
#define SETUP_CODE \
	if (src[ACOMP] == 0) \
		return;		/* fully transparent: nothing changes */ \
	AMESA_FLAT_BLEND_SETUP(AMESA_BLEND_TRANSPARENCY)
#define RENDER_SPAN(span) AMESA_FLAT_BLEND_SPAN(amesa_blend_transparency)
#include "swrast/s_tritemp.h"
}

static void flat_blend_add_triangle(GLcontext* ctx, const SWvertex* v0, const SWvertex* v1, const SWvertex* v2) {
	AMESA_TRI_COMMON
	const GLubyte* const src = v2->color;
#define PIXEL_TYPE GLuint
#define BYTES_PER_ROW (a_ctx->pitch)
#define PIXEL_ADDRESS(X, Y) (a_ctx->row[Y] + (X))
#define SETUP_CODE AMESA_FLAT_BLEND_SETUP(AMESA_BLEND_ADD)
#define RENDER_SPAN(span) AMESA_FLAT_BLEND_SPAN(amesa_blend_add)
#include "swrast/s_tritemp.h"
}

static void flat_blend_modulate_triangle(GLcontext* ctx, const SWvertex* v0, const SWvertex* v1, const SWvertex* v2) {
	AMESA_TRI_COMMON
	const GLubyte* const src = v2->color;
#define PIXEL_TYPE GLuint
#define BYTES_PER_ROW (a_ctx->pitch)
#define PIXEL_ADDRESS(X, Y) (a_ctx->row[Y] + (X))
#define SETUP_CODE AMESA_FLAT_BLEND_SETUP(AMESA_BLEND_MODULATE)
#define RENDER_SPAN(span) AMESA_FLAT_BLEND_SPAN(amesa_blend_modulate)
#include "swrast/s_tritemp.h"
}

static void flat_blend_modulate2x_triangle(GLcontext* ctx, const SWvertex* v0, const SWvertex* v1, const SWvertex* v2) {
	AMESA_TRI_COMMON
	const GLubyte* const src = v2->color;
#define PIXEL_TYPE GLuint
#define BYTES_PER_ROW (a_ctx->pitch)
#define PIXEL_ADDRESS(X, Y) (a_ctx->row[Y] + (X))
#define SETUP_CODE AMESA_FLAT_BLEND_SETUP(AMESA_BLEND_MODULATE2X)
#define RENDER_SPAN(span) AMESA_FLAT_BLEND_SPAN(amesa_blend_modulate2x)
#include "swrast/s_tritemp.h"
}

/**********************************************************************/
/* NOVA: untextured lines and points drawn straight into the buffer    */
/**********************************************************************/

/*
 * Same idea as the triangles above.  swrast's line functions collect every
 * pixel's x and y into arrays and hand them to the general span pipeline,
 * which then clips, (optionally) depth tests and finally calls the driver's
 * WriteRGBAPixels -- several passes over arrays for what is one store per
 * pixel.  Width-1, unstippled, untextured lines with nothing else enabled
 * are plotted directly instead.
 *
 * A line clipped against the right or top of the view volume ends exactly on
 * x == width or y == height, one pixel outside the buffer.  swrast draws such
 * a line in full and discards the stray pixel; s_linetemp.h's CLIP_HACK
 * instead moves the end point, which shifts the whole line slightly.  To stay
 * pixel-exact those few lines are handed back to swrast's own function, unless
 * amesa_line_stays_inside() can tell that the stray pixel is never plotted.
 */
#define AMESA_LINE_COMMON \
	AMesaContext* a_ctx = (AMesaContext*) ctx->DriverCtx;

/*
 * For a line with an end point outside the buffer: are the pixels it plots all
 * inside?  s_linetemp.h plots every pixel but the last, so a line that ends on
 * x == width or y == height is safe as long as it only gets there with its very
 * last step.  That is so along the axis it steps on every pixel, but not along
 * the other one, where a steep line can round to x == width many pixels early.
 */
static __attribute__((noinline)) GLboolean amesa_line_stays_inside(const AMesaContext* a_ctx, GLint x0, GLint y0, GLint x1, GLint y1) {
	const GLint width = a_ctx->width, height = a_ctx->height;

	// The pixel it starts on is always plotted.
	if ((GLuint) x0 >= (GLuint) width || (GLuint) y0 >= (GLuint) height) {
		return GL_FALSE;
	}

	if (x1 == width) {
		return (GLuint) y1 < (GLuint) height && (x1 - x0) > abs(y1 - y0);
	}

	return y1 == height && (GLuint) x1 < (GLuint) width && (y1 - y0) >= abs(x1 - x0);
}

// Runs as s_linetemp.h's SETUP_CODE, i.e. once the template has the integer
// end points x0,y0,x1,y1 and before it touches the buffer.
#define AMESA_LINE_EDGE_CHECK \
	if (__builtin_expect((GLuint) x0 >= a_ctx->width || (GLuint) x1 >= a_ctx->width \
			|| (GLuint) y0 >= a_ctx->height || (GLuint) y1 >= a_ctx->height, 0) \
			&& !amesa_line_stays_inside(a_ctx, x0, y0, x1, y1)) { \
		((swrast_line_func) a_ctx->swrast_line)(ctx, vert0, vert1); \
		return; \
	}

#define AMESA_SAME_COLOR(v0, v1) \
	((v0)->color[0] == (v1)->color[0] && (v0)->color[1] == (v1)->color[1] && \
	 (v0)->color[2] == (v1)->color[2] && (v0)->color[3] == (v1)->color[3])

static void flat_line(GLcontext* ctx, const SWvertex* vert0, const SWvertex* vert1) {
	AMESA_LINE_COMMON
	const GLuint pixel = TC_ARGB32(vert1->color[RCOMP], vert1->color[GCOMP], vert1->color[BCOMP], vert1->color[ACOMP]);
#define PIXEL_TYPE GLuint
#define BYTES_PER_ROW (a_ctx->pitch)
#define PIXEL_ADDRESS(X, Y) (a_ctx->row[Y] + (X))
#define PLOT(X, Y) *pixelPtr = pixel;
#define SETUP_CODE AMESA_LINE_EDGE_CHECK
#include "swrast/s_linetemp.h"
}

static void smooth_line(GLcontext* ctx, const SWvertex* vert0, const SWvertex* vert1) {
	AMESA_LINE_COMMON
	// Smooth shading is the GL default, so most "smooth" lines are really one colour.
	if (AMESA_SAME_COLOR(vert0, vert1)) {
		flat_line(ctx, vert0, vert1);
		return;
	}
#define INTERP_RGB 1
#define INTERP_ALPHA 1
#define PIXEL_TYPE GLuint
#define BYTES_PER_ROW (a_ctx->pitch)
#define PIXEL_ADDRESS(X, Y) (a_ctx->row[Y] + (X))
#define PLOT(X, Y) *pixelPtr = FIXED_TO_ARGB32(r0, g0, b0, a0);
#define SETUP_CODE AMESA_LINE_EDGE_CHECK
#include "swrast/s_linetemp.h"
}

static void flat_z_less_line(GLcontext* ctx, const SWvertex* vert0, const SWvertex* vert1) {
	AMESA_LINE_COMMON
	const GLuint pixel = TC_ARGB32(vert1->color[RCOMP], vert1->color[GCOMP], vert1->color[BCOMP], vert1->color[ACOMP]);
#define INTERP_Z 1
#define DEPTH_TYPE DEFAULT_SOFTWARE_DEPTH_TYPE
#define PIXEL_TYPE GLuint
#define BYTES_PER_ROW (a_ctx->pitch)
#define PIXEL_ADDRESS(X, Y) (a_ctx->row[Y] + (X))
#define PLOT(X, Y) if (Z < *zPtr) { *zPtr = Z; *pixelPtr = pixel; }
#define SETUP_CODE AMESA_LINE_EDGE_CHECK
#include "swrast/s_linetemp.h"
}

static void flat_z_lequal_line(GLcontext* ctx, const SWvertex* vert0, const SWvertex* vert1) {
	AMESA_LINE_COMMON
	const GLuint pixel = TC_ARGB32(vert1->color[RCOMP], vert1->color[GCOMP], vert1->color[BCOMP], vert1->color[ACOMP]);
#define INTERP_Z 1
#define DEPTH_TYPE DEFAULT_SOFTWARE_DEPTH_TYPE
#define PIXEL_TYPE GLuint
#define BYTES_PER_ROW (a_ctx->pitch)
#define PIXEL_ADDRESS(X, Y) (a_ctx->row[Y] + (X))
#define PLOT(X, Y) if (Z <= *zPtr) { *zPtr = Z; *pixelPtr = pixel; }
#define SETUP_CODE AMESA_LINE_EDGE_CHECK
#include "swrast/s_linetemp.h"
}

static void smooth_z_less_line(GLcontext* ctx, const SWvertex* vert0, const SWvertex* vert1) {
	AMESA_LINE_COMMON
	if (AMESA_SAME_COLOR(vert0, vert1)) {
		flat_z_less_line(ctx, vert0, vert1);
		return;
	}
#define INTERP_Z 1
#define DEPTH_TYPE DEFAULT_SOFTWARE_DEPTH_TYPE
#define INTERP_RGB 1
#define INTERP_ALPHA 1
#define PIXEL_TYPE GLuint
#define BYTES_PER_ROW (a_ctx->pitch)
#define PIXEL_ADDRESS(X, Y) (a_ctx->row[Y] + (X))
#define PLOT(X, Y) if (Z < *zPtr) { *zPtr = Z; *pixelPtr = FIXED_TO_ARGB32(r0, g0, b0, a0); }
#define SETUP_CODE AMESA_LINE_EDGE_CHECK
#include "swrast/s_linetemp.h"
}

static void smooth_z_lequal_line(GLcontext* ctx, const SWvertex* vert0, const SWvertex* vert1) {
	AMESA_LINE_COMMON
	if (AMESA_SAME_COLOR(vert0, vert1)) {
		flat_z_lequal_line(ctx, vert0, vert1);
		return;
	}
#define INTERP_Z 1
#define DEPTH_TYPE DEFAULT_SOFTWARE_DEPTH_TYPE
#define INTERP_RGB 1
#define INTERP_ALPHA 1
#define PIXEL_TYPE GLuint
#define BYTES_PER_ROW (a_ctx->pitch)
#define PIXEL_ADDRESS(X, Y) (a_ctx->row[Y] + (X))
#define PLOT(X, Y) if (Z <= *zPtr) { *zPtr = Z; *pixelPtr = FIXED_TO_ARGB32(r0, g0, b0, a0); }
#define SETUP_CODE AMESA_LINE_EDGE_CHECK
#include "swrast/s_linetemp.h"
}

/*
 * Is the state simple enough for the direct line/point/triangle functions?
 * Returns 0 if not, 1 for "no depth test", 2 for depth LESS, 3 for LEQUAL.
 */
static GLint amesa_direct_mode(const GLcontext* ctx) {
	const SWcontext* swrast = SWRAST_CONTEXT(ctx);

	if (ctx->RenderMode != GL_RENDER
			|| ctx->Texture._EnabledUnits != 0
			|| ctx->Visual.depthBits != DEFAULT_SOFTWARE_DEPTH_BITS
			|| ctx->Color._DrawDestMask != BACK_LEFT_BIT) {
		return 0;
	}

	if (swrast->_RasterMask == 0) {
		return 1;
	}

	if (swrast->_RasterMask == DEPTH_BIT && ctx->Depth.Mask == GL_TRUE && ctx->DrawBuffer->DepthBuffer) {
		if (ctx->Depth.Func == GL_LESS) {
			return 2;
		}
		if (ctx->Depth.Func == GL_LEQUAL) {
			return 3;
		}
	}

	return 0;
}

static void amesa_choose_line(GLcontext* ctx) {
	SWcontext* swrast = SWRAST_CONTEXT(ctx);

	// Let swrast choose first: its function is the fallback for edge lines.
	_swrast_choose_line(ctx);
	((AMesaContext*) ctx->DriverCtx)->swrast_line = (void (*)(void)) swrast->Line;

	if (!ctx->Line.SmoothFlag && !ctx->Line.StippleFlag && ctx->Line.Width == 1.0F) {
		const GLboolean smooth = (ctx->Light.ShadeModel == GL_SMOOTH);

		switch (amesa_direct_mode(ctx)) {
			case 1:
				swrast->Line = smooth ? smooth_line : flat_line;
				return;
			case 2:
				swrast->Line = smooth ? smooth_z_less_line : flat_z_less_line;
				return;
			case 3:
				swrast->Line = smooth ? smooth_z_lequal_line : flat_z_lequal_line;
				return;
			default:
				break;
		}
	}
}

/*
 * Single-pixel points.  swrast batches these into a span and runs the general
 * pipeline over it; this is one bounds check and one store.  The bounds check
 * is needed because a point on the right or top edge of the view volume maps
 * to x == width or y == height.
 */
static void size1_point(GLcontext* ctx, const SWvertex* vert) {
	AMesaContext* a_ctx = (AMesaContext*) ctx->DriverCtx;
	// NOVA: finite, and NOVA_PIXEL() for 2D drawing at whole coordinates.
	if ((NOVA_NOT_FINITE(vert->win[0]) | NOVA_NOT_FINITE(vert->win[1])) >= 0) {
		const GLint x = NOVA_PIXEL(vert->win[0]);
		const GLint y = NOVA_PIXEL(vert->win[1]);

		if ((GLuint) x < a_ctx->width && (GLuint) y < a_ctx->height) {
			a_ctx->row[y][x] = TC_ARGB32(vert->color[RCOMP], vert->color[GCOMP], vert->color[BCOMP], vert->color[ACOMP]);
		}
	}
}

static void size1_z_point(GLcontext* ctx, const SWvertex* vert) {
	AMesaContext* a_ctx = (AMesaContext*) ctx->DriverCtx;
	// NOVA: finite, and NOVA_PIXEL() for 2D drawing at whole coordinates.
	if ((NOVA_NOT_FINITE(vert->win[0]) | NOVA_NOT_FINITE(vert->win[1])) >= 0) {
		const GLint x = NOVA_PIXEL(vert->win[0]);
		const GLint y = NOVA_PIXEL(vert->win[1]);

		if ((GLuint) x < a_ctx->width && (GLuint) y < a_ctx->height) {
			DEFAULT_SOFTWARE_DEPTH_TYPE* zPtr = (DEFAULT_SOFTWARE_DEPTH_TYPE*) ctx->DrawBuffer->DepthBuffer + ctx->DrawBuffer->Width * y + x;
			const GLdepth z = (GLdepth) (GLint) vert->win[2];
			const GLboolean pass = (ctx->Depth.Func == GL_LESS) ? (z < *zPtr) : (z <= *zPtr);

			if (pass) {
				*zPtr = (DEFAULT_SOFTWARE_DEPTH_TYPE) z;
				a_ctx->row[y][x] = TC_ARGB32(vert->color[RCOMP], vert->color[GCOMP], vert->color[BCOMP], vert->color[ACOMP]);
			}
		}
	}
}

static void amesa_choose_point(GLcontext* ctx) {
	SWcontext* swrast = SWRAST_CONTEXT(ctx);

	if (ctx->Point.Size == 1.0F
			&& !ctx->Point.SmoothFlag
			&& !ctx->Point._Attenuated
			&& !ctx->Point.PointSprite
			&& !ctx->VertexProgram.PointSizeEnabled) {
		const GLint mode = amesa_direct_mode(ctx);

		if (mode == 1) {
			swrast->Point = size1_point;
			return;
		}
		if (mode == 2 || mode == 3) {
			swrast->Point = size1_z_point;
			return;
		}
	}

	_swrast_choose_point(ctx);
}

/*
 * Pick a triangle function. Anything not handled above is left to swrast.
 */
static void amesa_choose_triangle(GLcontext* ctx) {
	SWcontext* swrast = SWRAST_CONTEXT(ctx);

	if (ctx->RenderMode == GL_RENDER
			&& !ctx->Polygon.SmoothFlag
			&& !ctx->Polygon.StippleFlag
			&& !(ctx->Polygon.CullFlag && ctx->Polygon.CullFaceMode == GL_FRONT_AND_BACK)
			&& ctx->Texture._EnabledUnits == 0
			&& ctx->Visual.depthBits == DEFAULT_SOFTWARE_DEPTH_BITS
			&& ctx->Color._DrawDestMask == BACK_LEFT_BIT) {
		const GLboolean smooth = (ctx->Light.ShadeModel == GL_SMOOTH);

		if (swrast->_RasterMask == DEPTH_BIT && ctx->Depth.Mask == GL_TRUE && ctx->DrawBuffer->DepthBuffer) {
			if (ctx->Depth.Func == GL_LESS) {
				swrast->Triangle = smooth ? smooth_z_less_triangle : flat_z_less_triangle;
				return;
			}
			if (ctx->Depth.Func == GL_LEQUAL) {
				swrast->Triangle = smooth ? smooth_z_lequal_triangle : flat_z_lequal_triangle;
				return;
			}
		} else if (swrast->_RasterMask == 0) {
			swrast->Triangle = smooth ? smooth_triangle : flat_triangle;
			return;
		} else if (swrast->_RasterMask == BLEND_BIT && !smooth) {
			// NOVA: one constant colour blended over the triangle
			switch (amesa_blend_mode(ctx)) {
				case AMESA_BLEND_TRANSPARENCY:
					swrast->Triangle = flat_blend_transparency_triangle;
					return;
				case AMESA_BLEND_ADD:
					swrast->Triangle = flat_blend_add_triangle;
					return;
				case AMESA_BLEND_MODULATE:
					swrast->Triangle = flat_blend_modulate_triangle;
					return;
				case AMESA_BLEND_MODULATE2X:
					swrast->Triangle = flat_blend_modulate2x_triangle;
					return;
				default:
					break;	// any other blend: swrast
			}
		}
	}

	_swrast_choose_triangle(ctx);
}

// Setup pointers and other driver state that is constant for the life of a context.
static void amesa_display_init_pointers(GLcontext* gl_ctx) {
	struct swrast_device_driver* swdd = _swrast_GetDeviceDriverReference(gl_ctx);
	TNLcontext* tnl_ctx = TNL_CONTEXT(gl_ctx);

	gl_ctx->Driver.GetString = get_string;
	gl_ctx->Driver.UpdateState = amesa_display_update_state;
	gl_ctx->Driver.GetBufferSize = get_buffer_size;
	gl_ctx->Driver.Enable = enable;
	gl_ctx->Driver.Flush = flush;
	gl_ctx->Driver.ClearColor = clear_color;
	gl_ctx->Driver.Clear = clear;

	gl_ctx->Driver.ResizeBuffers = _swrast_alloc_buffers;
	gl_ctx->Driver.Accum = _swrast_Accum;
	gl_ctx->Driver.Bitmap = _swrast_Bitmap;

	gl_ctx->Driver.CopyPixels = _swrast_CopyPixels;
	gl_ctx->Driver.DrawPixels = _swrast_DrawPixels;
	gl_ctx->Driver.ReadPixels = _swrast_ReadPixels;
	gl_ctx->Driver.DrawBuffer = _swrast_DrawBuffer;

	gl_ctx->Driver.ChooseTextureFormat = _mesa_choose_tex_format;
	gl_ctx->Driver.TexImage1D = _mesa_store_teximage1d;
	gl_ctx->Driver.TexImage2D = _mesa_store_teximage2d;
	gl_ctx->Driver.TexImage3D = _mesa_store_teximage3d;
	gl_ctx->Driver.TexSubImage1D = _mesa_store_texsubimage1d;
	gl_ctx->Driver.TexSubImage2D = _mesa_store_texsubimage2d;
	gl_ctx->Driver.TexSubImage3D = _mesa_store_texsubimage3d;
	gl_ctx->Driver.TestProxyTexImage = _mesa_test_proxy_teximage;

	gl_ctx->Driver.CompressedTexImage1D = _mesa_store_compressed_teximage1d;
	gl_ctx->Driver.CompressedTexImage2D = _mesa_store_compressed_teximage2d;
	gl_ctx->Driver.CompressedTexImage3D = _mesa_store_compressed_teximage3d;
	gl_ctx->Driver.CompressedTexSubImage1D = _mesa_store_compressed_texsubimage1d;
	gl_ctx->Driver.CompressedTexSubImage2D = _mesa_store_compressed_texsubimage2d;
	gl_ctx->Driver.CompressedTexSubImage3D = _mesa_store_compressed_texsubimage3d;

	gl_ctx->Driver.CopyTexImage1D = _swrast_copy_teximage1d;
	gl_ctx->Driver.CopyTexImage2D = _swrast_copy_teximage2d;
	gl_ctx->Driver.CopyTexSubImage1D = _swrast_copy_texsubimage1d;
	gl_ctx->Driver.CopyTexSubImage2D = _swrast_copy_texsubimage2d;
	gl_ctx->Driver.CopyTexSubImage3D = _swrast_copy_texsubimage3d;
	gl_ctx->Driver.CopyColorTable = _swrast_CopyColorTable;
	gl_ctx->Driver.CopyColorSubTable = _swrast_CopyColorSubTable;
	gl_ctx->Driver.CopyConvolutionFilter1D = _swrast_CopyConvolutionFilter1D;
	gl_ctx->Driver.CopyConvolutionFilter2D = _swrast_CopyConvolutionFilter2D;

	// NOVA: let the driver offer its own direct-to-buffer triangle functions.
	SWRAST_CONTEXT(gl_ctx)->choose_triangle = amesa_choose_triangle;
	SWRAST_CONTEXT(gl_ctx)->choose_line = amesa_choose_line;
	SWRAST_CONTEXT(gl_ctx)->choose_point = amesa_choose_point;

	swdd->SetBuffer = set_buffer;

	/* Pixel/span writing functions: */
	swdd->WriteRGBSpan = write_rgb_span;
	swdd->WriteRGBASpan = write_rgba_span;
	swdd->WriteRGBAPixels = write_rgba_pixels;

	swdd->WriteMonoRGBASpan = write_mono_rgba_span;
	swdd->WriteMonoRGBAPixels = write_mono_rgba_pixels;

	swdd->ReadRGBASpan = read_rgba_span;
	swdd->ReadRGBAPixels = read_rgba_pixels;

	// NOVA: one-pass blending, see blend_rgba_span().
	swdd->BlendRGBASpan = blend_rgba_span;
	swdd->WriteRGBASpanDepth = write_rgba_span_depth;	// NOVA
	swdd->BlendRGBAPixels = blend_rgba_pixels;
	swdd->ARGB32Rows = ((AMesaContext*) gl_ctx->DriverCtx)->row;	// NOVA: for dualtex_world_triangle()

	// Initialize the TNL driver interface...
	tnl_ctx->Driver.RunPipeline = _tnl_run_pipeline;
}

void amesa_display_swap_buffers(AMesaContext* a_ctx) {
	struct RenderInfo renderInfo;

	_mesa_notifySwapBuffers(a_ctx->gl_ctx);

	// The surface is ARGB, P96 converts to whatever the screen is
	// really using on the way out.
	renderInfo.Memory = (APTR)a_ctx->back_buffer;
	renderInfo.BytesPerRow = (WORD)a_ctx->pitch;
	renderInfo.pad = 0;
	renderInfo.RGBFormat = RGBFB_A8R8G8B8;

	p96WritePixelArray(&renderInfo, //RenderInfo
		0, //SrcX
		0, //SrcY
		a_ctx->hardware_window->RPort, //RastPort
		a_ctx->hardware_window->BorderLeft, //DestX
		a_ctx->hardware_window->BorderTop, //DestY
		a_ctx->width, //SizeX
		a_ctx->height); //SizeY
}

GLboolean amesa_display_init(AMesaContext* a_ctx) {
	_mesa_debug(NULL, "amesa_display_init()....\n");

	// Seed the clear color.
	a_ctx->clear_color = TC_ARGB32(0, 0, 0, 255);

	// Create our pixel buffers.
	a_ctx->clear_buffer = AllocVec((a_ctx->height * a_ctx->pitch), MEMF_PUBLIC|MEMF_CLEAR);
	if (!a_ctx->clear_buffer) {
		_mesa_error(NULL, GL_OUT_OF_MEMORY, "Could not allocate a clear buffer");
		return GL_FALSE;
	}

	a_ctx->back_buffer = AllocVec((a_ctx->height * a_ctx->pitch), MEMF_PUBLIC|MEMF_CLEAR);
	if (!a_ctx->back_buffer) {
		_mesa_error(NULL, GL_OUT_OF_MEMORY, "Could not allocate a back buffer buffer");
		return GL_FALSE;
	}

	// NOVA: row pointer table with the y-flip baked in. Every span writer used to
	// compute (height - y - 1) * width + x, i.e. a 32-bit multiply per call --
	// which matters because spans are frequently only a few pixels wide.
	a_ctx->row = AllocVec(a_ctx->height * sizeof(GLuint*), MEMF_PUBLIC|MEMF_CLEAR);
	if (!a_ctx->row) {
		_mesa_error(NULL, GL_OUT_OF_MEMORY, "Could not allocate the row table");
		return GL_FALSE;
	}

	{
		GLuint yy;
		for (yy = 0; yy < a_ctx->height; yy++) {
			a_ctx->row[yy] = (GLuint*) a_ctx->back_buffer + (a_ctx->height - yy - 1) * a_ctx->width;
		}
	}

	amesa_display_init_pointers(a_ctx->gl_ctx);
	return GL_TRUE;
}

void amesa_display_shutdown(AMesaContext* a_ctx) {
	_mesa_debug(NULL, "amesa_display_shutdown()....\n");

	if (a_ctx->row) {
		// NOVA: swrast must not draw through the old table.
		if (a_ctx->gl_ctx) {
			_swrast_GetDeviceDriverReference(a_ctx->gl_ctx)->ARGB32Rows = NULL;
		}
		FreeVec(a_ctx->row);
		a_ctx->row = NULL;
	}

	if (a_ctx->back_buffer) {
		FreeVec(a_ctx->back_buffer);
		a_ctx->back_buffer = NULL;
	}

	if (a_ctx->clear_buffer) {
		FreeVec(a_ctx->clear_buffer);
		a_ctx->clear_buffer = NULL;
	}
}
