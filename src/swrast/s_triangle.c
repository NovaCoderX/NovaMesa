/* $Id: s_triangle.c,v 1.63 2002/10/24 23:57:24 brianp Exp $ */

/*
 * Mesa 3-D graphics library
 * Version:  4.1
 *
 * Copyright (C) 1999-2002  Brian Paul   All Rights Reserved.
 *
 * Permission is hereby granted, free of charge, to any person obtaining a
 * copy of this software and associated documentation files (the "Software"),
 * to deal in the Software without restriction, including without limitation
 * the rights to use, copy, modify, merge, publish, distribute, sublicense,
 * and/or sell copies of the Software, and to permit persons to whom the
 * Software is furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included
 * in all copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS
 * OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT.  IN NO EVENT SHALL
 * BRIAN PAUL BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN
 * AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN
 * CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.
 */


/*
 * When the device driver doesn't implement triangle rasterization it
 * can hook in _swrast_Triangle, which eventually calls one of these
 * functions to draw triangles.
 */

#include "glheader.h"
#include "context.h"
#include "colormac.h"
#include "imports.h"
#include "macros.h"
#include "mmath.h"
#include "texformat.h"
#include "teximage.h"
#include "texstate.h"

#include "s_aatriangle.h"
#include "s_context.h"
#include "s_depth.h"
#include "s_feedback.h"
#include "s_span.h"
#include "s_triangle.h"


/*
 * NOVA: the shape of a triangle and its depth, for all triangle functions; see
 * nova_tri in s_triangle.h.  Returns GL_FALSE if there is nothing to draw.
 *
 * Not inlined, and not to be: s_tritemp.h says why.
 */
static INLINE void
setup_edge( nova_edge *e, GLfixed fx0, GLfixed fy0, GLfixed fx1, GLfixed fy1 )
{
   const GLfixed fsy = FixedCeil(fy0);
   const GLint lines = FixedToInt(FixedCeil(fy1) - fsy);
   e->lines = lines;
   if (lines > 0) {
      const GLfixed fdxdy = IROUND((GLfloat) (fx1 - fx0) / (GLfloat) (fy1 - fy0)
                                   * FIXED_SCALE);
      const GLfixed adjy = fsy - fy0;               /* below one pixel */
      e->fdxdy = fdxdy;
      e->fsy = fsy;
      e->adjy = adjy;
      e->fx0 = fx0;
      e->fsx = fx0 + (fdxdy >> FIXED_SHIFT) * adjy
             + (((fdxdy & FIXED_FRAC_MASK) * adjy) >> FIXED_SHIFT);
   }
}

NOVA_NOINLINE GLboolean
_swrast_setup_triangle( const GLcontext *ctx, const SWvertex *v0,
                        const SWvertex *v1, const SWvertex *v2,
                        nova_tri *t, GLboolean depth )
{
   /* Which vertex is the lowest, the middle and the highest one, from three
    * comparisons, and the sign bit if that is an odd permutation.  A table,
    * because Emu68 guesses the branches of a sort wrong (see DUALTEX_LERP).
    */
   static const GLuint order[8][4] = {
      { 0, 1, 2, 0 },            /* y0 <= y1 <= y2 */
      { 1, 0, 2, 0x80000000u },  /* y1 < y0 <= y2 */
      { 0, 2, 1, 0x80000000u },  /* y0 <= y2 < y1 */
      { 2, 1, 0, 0x80000000u },  /* (cannot be) */
      { 0, 1, 2, 0 },            /* (cannot be) */
      { 1, 2, 0, 0 },            /* y1 <= y2 < y0 */
      { 2, 0, 1, 0 },            /* y2 < y0 <= y1 */
      { 2, 1, 0, 0x80000000u }   /* y2 < y1 < y0 */
   };
   /* To the nearest 1/16 pixel.  Cutting to it, as Mesa does, moves everything
    * 1/32 pixel left and down on average.  Measured against exact positions, a
    * third of the wrong texels in Quake came from that.
    */
   const GLint snapMask = ~((FIXED_ONE / (1 << SUB_PIXEL_BITS)) - 1);
   const GLint snapHalf = (FIXED_ONE / (1 << SUB_PIXEL_BITS)) >> 1;
   const SWvertex *v[3];
   GLfixed fx[3], fy[3];
   GLfixed vMin_fx, vMin_fy, vMid_fx, vMid_fy, vMax_fx, vMax_fy;
   const GLuint *o;
   fi_type area, sign;
   GLfloat scale;

   /* fixed point coordinates with half-pixel offsets */
   fx[0] = (FloatToFixed(v0->win[0]) + FIXED_HALF + snapHalf) & snapMask;
   fy[0] = (FloatToFixed(v0->win[1]) - FIXED_HALF + snapHalf) & snapMask;
   fx[1] = (FloatToFixed(v1->win[0]) + FIXED_HALF + snapHalf) & snapMask;
   fy[1] = (FloatToFixed(v1->win[1]) - FIXED_HALF + snapHalf) & snapMask;
   fx[2] = (FloatToFixed(v2->win[0]) + FIXED_HALF + snapHalf) & snapMask;
   fy[2] = (FloatToFixed(v2->win[1]) - FIXED_HALF + snapHalf) & snapMask;

   /* Twice the area; its sign is the winding.  The differences are below 2^24,
    * so the products are exact in doubles.
    */
   area.f = (GLfloat) ((GLdouble) (fx[2] - fx[0]) * (GLdouble) (fy[1] - fy[0])
                       - (GLdouble) (fx[1] - fx[0]) * (GLdouble) (fy[2] - fy[0]));
   if (NOVA_UNLIKELY((area.i << 1) == 0))
      return GL_FALSE;

   /* backface culling: the sign is 0 if there is none */
   sign.f = SWRAST_CONTEXT(ctx)->_backface_sign;
   if ((sign.i << 1) != 0 && (sign.i ^ area.i) < 0)
      return GL_FALSE;

   o = order[((GLuint) (fy[1] - fy[0]) >> 31)
             | (((GLuint) (fy[2] - fy[1]) >> 31) << 1)
             | (((GLuint) (fy[2] - fy[0]) >> 31) << 2)];
   vMin_fy = fy[o[0]];
   vMax_fy = fy[o[2]];
   if (FixedCeil(vMin_fy) >= FixedCeil(vMax_fy))
      return GL_FALSE;                  /* between two scanlines */
   vMid_fy = fy[o[1]];
   vMin_fx = fx[o[0]];
   vMid_fx = fx[o[1]];
   vMax_fx = fx[o[2]];

   area.i ^= o[3];                      /* that of min, mid, max */
   t->scan_from_left_to_right = area.i >> 31;
   t->area = area.f;

   setup_edge(&t->eMaj, vMin_fx, vMin_fy, vMax_fx, vMax_fy);
   setup_edge(&t->eTop, vMid_fx, vMid_fy, vMax_fx, vMax_fy);
   setup_edge(&t->eBot, vMin_fx, vMin_fy, vMid_fx, vMid_fy);

   scale = FIXED_SCALE / area.f;
   t->a = scale * (vMid_fy - vMin_fy);
   t->b = scale * (vMax_fy - vMin_fy);
   t->c = scale * (vMax_fx - vMin_fx);
   t->d = scale * (vMid_fx - vMin_fx);

   v[0] = v0;
   v[1] = v1;
   v[2] = v2;
   {
      const SWvertex *vMin = v[o[0]], *vMid = v[o[1]], *vMax = v[o[2]];
      t->vMin = vMin;
      t->vMid = vMid;
      t->vMax = vMax;
      t->xMin = vMin_fx;
      t->xMid = vMid_fx;
      t->xMax = vMax_fx;
      t->height = vMax_fy - vMin_fy;
      if (depth) {
         /* fixed point with 4 bits more, which just fits */
         const GLfloat zMin = vMin->win[2] * (FIXED_SCALE * 16.0F);
         const GLfloat zMid = vMid->win[2] * (FIXED_SCALE * 16.0F);
         const GLfloat dMaj = vMax->win[2] * (FIXED_SCALE * 16.0F) - zMin;
         const GLfloat dBot = zMid - zMin;
         const GLint izdx = IROUND(NOVA_DDX(t, dMaj, dBot));
         const GLint izdy = IROUND(NOVA_DDY(t, dMaj, dBot));
         t->izMin = (IROUND(zMin) + 8) >> 4;
         t->izMid = (IROUND(zMid) + 8) >> 4;
         t->izdx = izdx;
         t->izdy = izdy;
         if (NOVA_UNLIKELY((GLint) (((GLuint) izdx + (1u << 30))
                                    | ((GLuint) izdy + (1u << 30))) < 0)) {
            /* too steep, probably a sliver triangle */
            t->izdx = t->izdy = 0;
         }
      }
   }
   return GL_TRUE;
}


/*
 * Just used for feedback mode.
 */
GLboolean _mesa_cull_triangle( GLcontext *ctx,
			    const SWvertex *v0,
			    const SWvertex *v1,
			    const SWvertex *v2 )
{
   GLfloat ex = v1->win[0] - v0->win[0];
   GLfloat ey = v1->win[1] - v0->win[1];
   GLfloat fx = v2->win[0] - v0->win[0];
   GLfloat fy = v2->win[1] - v0->win[1];
   GLfloat c = ex*fy-ey*fx;

   if (c * SWRAST_CONTEXT(ctx)->_backface_sign > 0)
      return 0;

   return 1;
}



/*
 * Render a flat-shaded color index triangle.
 */
static void flat_ci_triangle( GLcontext *ctx,
			      const SWvertex *v0,
			      const SWvertex *v1,
			      const SWvertex *v2 )
{
#define INTERP_Z 1
#define INTERP_FOG 1

#define SETUP_CODE					\
   span.interpMask |= SPAN_INDEX;			\
   span.index = IntToFixed(v2->index);			\
   span.indexStep = 0;

#define RENDER_SPAN( span )  _mesa_write_index_span(ctx, &span);

#include "s_tritemp.h"
}



/*
 * Render a smooth-shaded color index triangle.
 */
static void smooth_ci_triangle( GLcontext *ctx,
				const SWvertex *v0,
				const SWvertex *v1,
				const SWvertex *v2 )
{
#define INTERP_Z 1
#define INTERP_FOG 1
#define INTERP_INDEX 1

#define RENDER_SPAN( span )  _mesa_write_index_span(ctx, &span);

#include "s_tritemp.h"
}



/*
 * Render a flat-shaded RGBA triangle.
 */
static void flat_rgba_triangle( GLcontext *ctx,
				const SWvertex *v0,
				const SWvertex *v1,
				const SWvertex *v2 )
{
#define INTERP_Z 1
#define INTERP_FOG 1

#define SETUP_CODE				\
   ASSERT(ctx->Texture._EnabledUnits == 0);	\
   ASSERT(ctx->Light.ShadeModel==GL_FLAT);	\
   span.interpMask |= SPAN_RGBA;		\
   span.red = ChanToFixed(v2->color[0]);	\
   span.green = ChanToFixed(v2->color[1]);	\
   span.blue = ChanToFixed(v2->color[2]);	\
   span.alpha = ChanToFixed(v2->color[3]);	\
   span.redStep = 0;				\
   span.greenStep = 0;				\
   span.blueStep = 0;				\
   span.alphaStep = 0;

#define RENDER_SPAN( span )  _mesa_write_rgba_span(ctx, &span);

#include "s_tritemp.h"
}



/*
 * Render a smooth-shaded RGBA triangle.
 */
static void smooth_rgba_triangle( GLcontext *ctx,
				  const SWvertex *v0,
				  const SWvertex *v1,
				  const SWvertex *v2 )
{

#define INTERP_Z 1
#define INTERP_FOG 1
#define INTERP_RGB 1
#define INTERP_ALPHA 1

#define SETUP_CODE				\
   {						\
      /* texturing must be off */		\
      ASSERT(ctx->Texture._EnabledUnits == 0);	\
      ASSERT(ctx->Light.ShadeModel==GL_SMOOTH);	\
   }

#define RENDER_SPAN( span )  _mesa_write_rgba_span(ctx, &span);

#include "s_tritemp.h"

}


/*
 * Render an RGB, GL_DECAL, textured triangle.
 * Interpolate S,T only w/out mipmapping or perspective correction.
 *
 * No fog.
 */
static void simple_textured_triangle( GLcontext *ctx,
				      const SWvertex *v0,
				      const SWvertex *v1,
				      const SWvertex *v2 )
{
#define INTERP_INT_TEX 1
#define S_SCALE ((GLfloat) IntToFixed(obj->Image[b]->Width))
#define T_SCALE ((GLfloat) IntToFixed(obj->Image[b]->Height))

#define SETUP_CODE							\
   SWcontext *swrast = SWRAST_CONTEXT(ctx);                             \
   struct gl_texture_object *obj = ctx->Texture.Unit[0].Current2D;	\
   const GLint b = obj->BaseLevel;					\
   const GLint twidth_log2 = obj->Image[b]->WidthLog2;			\
   const GLchan *texture = (const GLchan *) obj->Image[b]->Data;	\
   const GLint smask = obj->Image[b]->Width - 1;			\
   const GLint tmask = obj->Image[b]->Height - 1;			\
   if (!texture) {							\
      /* this shouldn't happen */					\
      return;								\
   }

#define RENDER_SPAN( span  )						\
   GLuint i;								\
   span.intTex[0] -= FIXED_HALF; /* off-by-one error? */		\
   span.intTex[1] -= FIXED_HALF;					\
   for (i = 0; i < span.end; i++) {					\
      GLint s = FixedToInt(span.intTex[0]) & smask;			\
      GLint t = FixedToInt(span.intTex[1]) & tmask;			\
      GLint pos = (t << twidth_log2) + s;				\
      pos = pos + pos + pos;  /* multiply by 3 */			\
      span.array->rgb[i][RCOMP] = texture[pos];				\
      span.array->rgb[i][GCOMP] = texture[pos+1];			\
      span.array->rgb[i][BCOMP] = texture[pos+2];			\
      span.intTex[0] += span.intTexStep[0];				\
      span.intTex[1] += span.intTexStep[1];				\
   }									\
   (*swrast->Driver.WriteRGBSpan)(ctx, span.end, span.x, span.y,	\
                                  (CONST GLchan (*)[3]) span.array->rgb,\
                                  NULL );

#include "s_tritemp.h"
}


/*
 * Render an RGB, GL_DECAL, textured triangle.
 * Interpolate S,T, GL_LESS depth test, w/out mipmapping or
 * perspective correction.
 *
 * No fog.
 */
static void simple_z_textured_triangle( GLcontext *ctx,
					const SWvertex *v0,
					const SWvertex *v1,
					const SWvertex *v2 )
{
#define INTERP_Z 1
#define DEPTH_TYPE DEFAULT_SOFTWARE_DEPTH_TYPE
#define INTERP_INT_TEX 1
#define S_SCALE ((GLfloat) IntToFixed(obj->Image[b]->Width))
#define T_SCALE ((GLfloat) IntToFixed(obj->Image[b]->Height))

#define SETUP_CODE							\
   SWcontext *swrast = SWRAST_CONTEXT(ctx);                             \
   struct gl_texture_object *obj = ctx->Texture.Unit[0].Current2D;	\
   const GLint b = obj->BaseLevel;					\
   const GLint twidth_log2 = obj->Image[b]->WidthLog2;			\
   const GLchan *texture = (const GLchan *) obj->Image[b]->Data;	\
   const GLint smask = obj->Image[b]->Width - 1;			\
   const GLint tmask = obj->Image[b]->Height - 1;			\
   if (!texture) {							\
      /* this shouldn't happen */					\
      return;								\
   }

#define RENDER_SPAN( span )						\
   GLuint i;				    				\
   span.intTex[0] -= FIXED_HALF; /* off-by-one error? */		\
   span.intTex[1] -= FIXED_HALF;					\
   for (i = 0; i < span.end; i++) {					\
      const GLdepth z = FixedToDepth(span.z);				\
      if (z < zRow[i]) {						\
         GLint s = FixedToInt(span.intTex[0]) & smask;			\
         GLint t = FixedToInt(span.intTex[1]) & tmask;			\
         GLint pos = (t << twidth_log2) + s;				\
         pos = pos + pos + pos;  /* multiply by 3 */			\
         span.array->rgb[i][RCOMP] = texture[pos];			\
         span.array->rgb[i][GCOMP] = texture[pos+1];			\
         span.array->rgb[i][BCOMP] = texture[pos+2];			\
         zRow[i] = z;							\
         span.array->mask[i] = 1;					\
      }									\
      else {								\
         span.array->mask[i] = 0;					\
      }									\
      span.intTex[0] += span.intTexStep[0];				\
      span.intTex[1] += span.intTexStep[1];				\
      span.z += span.zStep;						\
   }									\
   (*swrast->Driver.WriteRGBSpan)(ctx, span.end, span.x, span.y,	\
                                  (CONST GLchan (*)[3]) span.array->rgb,\
                                  span.array->mask );

#include "s_tritemp.h"
}


#if CHAN_TYPE != GL_FLOAT

/*
 * NOVA: the textured fast paths below fill in the colour array and only then
 * hand the span to _mesa_write_rgba_span() for the depth test, so hidden
 * fragments used to be textured and then thrown away.  With Quake-style
 * unsorted geometry that is a large share of all fragments.  These two helpers
 * let a span function discard a fully hidden span before doing any work.
 *
 * It is only safe when nothing else depends on the span being processed
 * (stencil, clipping) and the depth buffer is our own 16-bit software one.
 */
static INLINE GLboolean
span_zreject_ok( const GLcontext *ctx )
{
   const SWcontext *swrast = SWRAST_CONTEXT(ctx);
   return (GLboolean) (ctx->Depth.Test
                       && (ctx->Depth.Func == GL_LESS
                           || ctx->Depth.Func == GL_LEQUAL)
                       && ctx->Visual.depthBits <= 16
                       && ctx->DrawBuffer->DepthBuffer
                       && !swrast->Driver.ReadDepthSpan
                       && !ctx->Stencil.Enabled
                       && !(swrast->_RasterMask & CLIP_BIT));
}

/*
 * Would every fragment of this span fail the depth test?
 * Mirrors _mesa_span_interpolate_z() + depth_test_span16(), without writing.
 */
static INLINE GLboolean
span_hidden( const GLcontext *ctx, const struct sw_span *span )
{
   const GLushort *zbuf = (const GLushort *) ctx->DrawBuffer->DepthBuffer
                        + ctx->DrawBuffer->Width * span->y + span->x;
   const GLfixed zStep = span->zStep;
   GLfixed z = span->z;
   GLuint i;

   if (ctx->Depth.Func == GL_LESS) {
      for (i = 0; i < span->end; i++) {
         if ((GLdepth) FixedToInt(z) < (GLdepth) zbuf[i])
            return GL_FALSE;
         z += zStep;
      }
   }
   else {
      for (i = 0; i < span->end; i++) {
         if ((GLdepth) FixedToInt(z) <= (GLdepth) zbuf[i])
            return GL_FALSE;
         z += zStep;
      }
   }
   return GL_TRUE;
}


/*
 * NOVA: the textured fast paths finish by handing an array of colours to
 * _mesa_write_rgba_span().  In the plainest state -- depth test LESS or
 * LEQUAL with depth writes, and nothing else enabled -- all that is left to
 * do is the depth test and the write, and the driver can do both in one loop
 * (Driver.WriteRGBASpanDepth).  span_direct_ok() says whether the current
 * state is that plain; write_textured_span() takes the short cut if so.
 */
static INLINE GLboolean
span_direct_ok( const GLcontext *ctx )
{
   const SWcontext *swrast = SWRAST_CONTEXT(ctx);
   return (GLboolean) (swrast->Driver.WriteRGBASpanDepth
                       && swrast->_RasterMask == (DEPTH_BIT | TEXTURE_BIT)
                       && ctx->Depth.Mask
                       && !ctx->Polygon.StippleFlag
                       && span_zreject_ok(ctx));
}

static INLINE void
write_textured_span( GLcontext *ctx, struct sw_span *span, GLboolean direct )
{
   if (direct) {
      const GLint passed = (*SWRAST_CONTEXT(ctx)->Driver.WriteRGBASpanDepth)
         (ctx, span->end, span->x, span->y,
          (const GLchan (*)[4]) span->array->rgba, span->z, span->zStep);
      if (passed >= 0) {
         if (passed)
            ctx->OcclusionResult = GL_TRUE;   /* as _mesa_write_rgba_span() */
         return;
      }
   }
   _mesa_write_rgba_span(ctx, span);
}


/* M = max(M, V) and M = min(M, V), if their difference fits, with no branch */
#define NOVA_IMAX(M, V)							\
   { const GLint d_ = (M) - (V); (M) -= d_ & (d_ >> 31); }
#define NOVA_IMIN(M, V)							\
   { const GLint d_ = (V) - (M); (M) += d_ & (d_ >> 31); }


/*
 * NOVA: perspective.
 *
 * Texture coordinates are exact at the ends of a run of up to PERSP_SUBDIV
 * pixels and linear in between, which is what Quake's own software renderer
 * does.  Over a run of n pixels in which q goes from q0 to q1, that misplaces
 * texels by up to about n * (q1/q0 - 1) / 4 pixels, in the middle of the run.
 * Runs are as long as keeps this within a quarter of a pixel: 16 pixels nearly
 * everywhere, shorter on surfaces close up and at a glancing angle.  With fixed
 * 16-pixel runs those were off by up to several pixels, and since the error
 * moves with the view, the texture visibly swam.
 *
 * So n is the largest power of two with n * n <= q / |dq|, for q growing, or with
 * n * n + n <= q / |dq| for q shrinking, where the far end counts.  The table
 * has it for each eighth of a power of two of that quotient (from entry 64 on,
 * a quotient of 256, it is always 16), and the difference of the two floats'
 * bits is close enough to its logarithm.
 *
 * Any n would do for the arithmetic, not only powers of two, and saves 1 run in
 * 10.  But then every run uses up the error it is allowed, and the pictures were
 * worse for it (1.19% of the pixels wrong against 0.88%, test/hostbench/exact).
 */
#define PERSP_SUBDIV   16

#define PERSP_RUN_8(N) N, N, N, N, N, N, N, N
static const GLubyte persp_run_table[2][64 + 72] = {
   {  PERSP_RUN_8(1), PERSP_RUN_8(1), PERSP_RUN_8(2), PERSP_RUN_8(2),
      PERSP_RUN_8(4), PERSP_RUN_8(4), PERSP_RUN_8(8), PERSP_RUN_8(8),
      PERSP_RUN_8(16), PERSP_RUN_8(16), PERSP_RUN_8(16), PERSP_RUN_8(16),
      PERSP_RUN_8(16), PERSP_RUN_8(16), PERSP_RUN_8(16), PERSP_RUN_8(16),
      PERSP_RUN_8(16) },
   {  PERSP_RUN_8(1), PERSP_RUN_8(1), 1, 1, 1, 1, 2, 2, 2, 2, PERSP_RUN_8(2),
      2, 2, 4, 4, 4, 4, 4, 4, PERSP_RUN_8(4), 4, 8, 8, 8, 8, 8, 8, 8, PERSP_RUN_8(8),
      PERSP_RUN_8(16), PERSP_RUN_8(16), PERSP_RUN_8(16), PERSP_RUN_8(16),
      PERSP_RUN_8(16), PERSP_RUN_8(16), PERSP_RUN_8(16), PERSP_RUN_8(16),
      PERSP_RUN_8(16) }
};

/* For persp_run_length(), given the triangle's dq/dx and the largest q in it:
 * which of the two tables, and the bits of |dq|, but not so small that a q can
 * be off the end of the table: the largest one goes to entry 128, those down to
 * a 256th of it still to 64 or more, for 16 pixels.  Pixel centres a little
 * outside of the vertices are in the 8 entries after 128.
 */
#define PERSP_RUN_SETUP(DQDX, QMAX)					\
   fi_type dq_, qMax_;							\
   const GLubyte *runTable;						\
   GLint runBias;							\
   dq_.f = (DQDX);							\
   qMax_.f = (QMAX);							\
   runTable = persp_run_table[(GLuint) dq_.i >> 31];			\
   runBias = dq_.i & 0x7fffffff;					\
   qMax_.i -= 128 << 20;						\
   NOVA_IMAX(runBias, qMax_.i)

/* The number of pixels to do in one go, at most left (which is not 0) */
static INLINE GLint
persp_run_length( GLfloat q, const GLubyte *runTable, GLint runBias, GLint left )
{
   fi_type u;
   GLint i, n;
   u.f = q;
   i = (u.i - runBias) >> 20;
   i &= ~(i >> 31);
   n = runTable[i];
   NOVA_IMIN(n, left)
   return n;
}

/* the numbers a run length can be, as floats */
static const GLfloat persp_float[PERSP_SUBDIV + 1] = {
   0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16
};

/*
 * The mip level for a texel footprint, given as the bits of rho, positive, and
 * of unit, what one texel is times sqrt(2): level k is rho in
 * (2^(k-0.5), 2^(k+0.5)] texels.  That is the number of thresholds unit * 2^k,
 * k >= 0, below rho, which is in the difference of the bits.
 */
static INLINE GLint
nova_mip_level( GLint rho, GLint unit, GLint maxLevel )
{
   GLint level = ((rho - unit - 1) >> 23) + 1;
   level &= ~(level >> 31);
   NOVA_IMIN(level, maxLevel)
   return level;
}

/* largest of three positive floats */
static INLINE GLfloat
nova_max3( GLfloat a, GLfloat b, GLfloat c )
{
   fi_type m, n;
   m.f = a;
   n.f = b;  NOVA_IMAX(m.i, n.i)
   n.f = c;  NOVA_IMAX(m.i, n.i)
   return m.f;
}

/* largest of four floats, absolute, as bits */
static INLINE GLint
nova_absmax4( GLfloat a, GLfloat b, GLfloat c, GLfloat d )
{
   fi_type u;
   GLint m, n;
   u.f = a;  m = u.i & 0x7fffffff;
   u.f = b;  n = u.i & 0x7fffffff;  NOVA_IMAX(m, n)
   u.f = c;  n = u.i & 0x7fffffff;  NOVA_IMAX(m, n)
   u.f = d;  n = u.i & 0x7fffffff;  NOVA_IMAX(m, n)
   return m;
}


/*
 * NOVA: is perspective correction worth doing for this triangle?
 *
 * It only matters when 1/w differs noticeably between the vertices.  For
 * 2D/orthographic drawing it is constant, and for small or distant triangles
 * it barely changes; in both cases plain linear interpolation lands within a
 * fraction of a pixel of the correct result.  The error is at most about
 * (wMax/wMin - 1) * extent / 4 pixels, and this allows a quarter, as the runs
 * above do.  (When it was half a pixel, two triangles of a quad could disagree
 * by a pixel along their diagonal.)
 */
static INLINE GLboolean
triangle_is_near_affine( const nova_tri *t )
{
   /* positive floats compare as their bits do */
   const GLint w0 = ((const fi_type *) t->vMin->win)[3].i;
   const GLint w1 = ((const fi_type *) t->vMid->win)[3].i;
   const GLint w2 = ((const fi_type *) t->vMax->win)[3].i;
   fi_type wMin, wMax;
   GLfixed left = t->xMin, right = t->xMin, extent;

   if (NOVA_UNLIKELY((w0 | w1 | w2) < 0))
      return GL_FALSE;
   wMin.i = w0;  NOVA_IMIN(wMin.i, w1)  NOVA_IMIN(wMin.i, w2)
   wMax.i = w0;  NOVA_IMAX(wMax.i, w1)  NOVA_IMAX(wMax.i, w2)

   /* largest extent of the triangle on screen */
   NOVA_IMIN(left, t->xMid)   NOVA_IMIN(left, t->xMax)
   NOVA_IMAX(right, t->xMid)  NOVA_IMAX(right, t->xMax)
   extent = right - left;
   NOVA_IMAX(extent, t->height)
   return (GLboolean) ((wMax.f - wMin.f) * FixedToFloat((GLfloat) extent)
                       < wMin.f);
}


/*
 * NOVA: GL_COMBINE on a single unit normally means the general float path.
 * One combine setting is just GL_MODULATE followed by a shift, and is what
 * applications use to get overbright vertex lighting on a texture:
 *
 *    RGB   = TEXTURE * PRIMARY_COLOR * scale    (scale 1, 2 or 4)
 *    alpha = TEXTURE * PRIMARY_COLOR            (the default alpha combine)
 *
 * The integer paths handle that as an env mode of their own.  These two
 * values stand for it in affine_info.envmode; they are not GL enums.
 */
#define AFFINE_ENV_MODULATE_2X  0x7fff0001
#define AFFINE_ENV_MODULATE_4X  0x7fff0002

static GLboolean
combine_is_scaled_modulate( const struct gl_texture_unit *unit )
{
#define IS_TEX(S)   ((S) == GL_TEXTURE)
#define IS_PRIM(S)  ((S) == GL_PRIMARY_COLOR_EXT || (S) == GL_PREVIOUS_EXT)
   if (unit->EnvMode != GL_COMBINE_EXT
       || unit->CombineModeRGB != GL_MODULATE
       || unit->CombineModeA != GL_MODULATE
       || unit->CombineOperandRGB[0] != GL_SRC_COLOR
       || unit->CombineOperandRGB[1] != GL_SRC_COLOR
       || unit->CombineOperandA[0] != GL_SRC_ALPHA
       || unit->CombineOperandA[1] != GL_SRC_ALPHA
       || unit->CombineScaleShiftRGB > 2
       || unit->CombineScaleShiftA != 0)
      return GL_FALSE;
   /* on unit 0 "previous" is the primary colour */
   if (!((IS_TEX(unit->CombineSourceRGB[0]) && IS_PRIM(unit->CombineSourceRGB[1])) ||
         (IS_PRIM(unit->CombineSourceRGB[0]) && IS_TEX(unit->CombineSourceRGB[1]))))
      return GL_FALSE;
   if (!((IS_TEX(unit->CombineSourceA[0]) && IS_PRIM(unit->CombineSourceA[1])) ||
         (IS_PRIM(unit->CombineSourceA[0]) && IS_TEX(unit->CombineSourceA[1]))))
      return GL_FALSE;
   return GL_TRUE;
#undef IS_TEX
#undef IS_PRIM
}

/* The env mode affine_fill() should use for this unit. */
static GLenum
affine_envmode( const struct gl_texture_unit *unit )
{
   if (unit->EnvMode == GL_COMBINE_EXT) {
      /* only reached when combine_is_scaled_modulate() said yes */
      switch (unit->CombineScaleShiftRGB) {
      case 1:  return AFFINE_ENV_MODULATE_2X;
      case 2:  return AFFINE_ENV_MODULATE_4X;
      default: return GL_MODULATE;
      }
   }
   return unit->EnvMode;
}


/* struct affine_info is in s_context.h */

/*
 * NOVA: describe the state to the affine and perspective functions.  Called when
 * the triangle function is chosen, as dualtex_setup() is, instead of for each
 * triangle.
 */
static void
affine_setup( const GLcontext *ctx, struct affine_info *info )
{
   const struct gl_texture_unit *unit = ctx->Texture.Unit+0;
   const struct gl_texture_object *obj = unit->Current2D;
   const struct gl_texture_image *img = obj->Image[obj->BaseLevel];

   info->texture = (const GLchan *) img->Data;
   info->twidth_log2 = img->WidthLog2;
   info->smask = img->Width - 1;
   info->tmask = img->Height - 1;
   info->sScale = (GLfloat) IntToFixed(img->Width);
   info->tScale = (GLfloat) IntToFixed(img->Height);
   info->format = img->Format;
   info->filter = obj->MagFilter;
   info->envmode = affine_envmode(unit);
   info->zReject = span_zreject_ok(ctx);
   info->zDirect = span_direct_ok(ctx);
   info->obj = obj;
   info->maxLevel = (obj->MinFilter == obj->MagFilter)
                  ? 0 : (obj->_MaxLevel - obj->BaseLevel);
   info->level = 0;
   /* potential off-by-one error here? (1.0f -> 2048 -> 0) */
   info->er = FloatToFixed(unit->EnvColor[RCOMP] * CHAN_MAXF);
   info->eg = FloatToFixed(unit->EnvColor[GCOMP] * CHAN_MAXF);
   info->eb = FloatToFixed(unit->EnvColor[BCOMP] * CHAN_MAXF);
   info->ea = FloatToFixed(unit->EnvColor[ACOMP] * CHAN_MAXF);
   /* _swrast_choose_triangle() lets RGB and RGBA pass, nothing else */
   info->tbytesline = img->Width * ((info->format == GL_RGBA) ? 4 : 3);
   info->tsize = img->Height * info->tbytesline;
}

/* The same info for a mip level, for affine_fill(). */
static void
affine_set_level( struct affine_info *info, const struct affine_info *base,
                  GLint level )
{
   const struct gl_texture_image *img =
      base->obj->Image[base->obj->BaseLevel + level];
   *info = *base;
   info->texture = (const GLchan *) img->Data;
   info->twidth_log2 = img->WidthLog2;
   info->smask = img->Width - 1;
   info->tmask = img->Height - 1;
   info->tbytesline = img->Width * ((base->format == GL_RGBA) ? 4 : 3);
   info->tsize = img->Height * info->tbytesline;
   info->level = level;
}


/* This function can handle GL_NEAREST or GL_LINEAR sampling of 2D RGB or RGBA
 * textures with GL_REPLACE, GL_MODULATE, GL_BLEND, GL_DECAL or GL_ADD
 * texture env modes.
 */
/* NOVA: this is the body of the original affine_span(), split out so the
 * perspective path can run it over short sub-spans as well.  It textures 'n'
 * fragments into 'dest', stepping span->intTex and the span colours.
 */
static INLINE void
affine_fill(struct sw_span *span, const struct affine_info *info,
            GLchan *dest, const GLuint n)
{
   GLchan sample[4];  /* the filtered texture sample */
   /* NOVA: everything the loops need in locals.  Through the pointers it all
    * went to memory and back for each pixel, since dest might be pointing there.
    */
   GLfixed red = span->red, green = span->green, blue = span->blue;
   GLfixed alpha = span->alpha;
   const GLfixed redStep = span->redStep, greenStep = span->greenStep;
   const GLfixed blueStep = span->blueStep, alphaStep = span->alphaStep;
   GLfixed texS = span->intTex[0] - FIXED_HALF;
   GLfixed texT = span->intTex[1] - FIXED_HALF;
   const GLfixed texSStep = span->intTexStep[0], texTStep = span->intTexStep[1];
   const GLint smask = info->smask, tmask = info->tmask;
   const GLint wlog = info->twidth_log2;
   const GLchan *texture = info->texture;
   GLuint i;

   /* Instead of defining a function for each mode, a test is done
    * between the outer and inner loops. This is to reduce code size
    * and complexity. Observe that an optimizing compiler kills
    * unused variables (for instance tf,sf,ti,si in case of GL_NEAREST).
    */

#define NEAREST_RGB			\
   sample[RCOMP] = tex00[RCOMP];	\
   sample[GCOMP] = tex00[GCOMP];	\
   sample[BCOMP] = tex00[BCOMP];	\
   sample[ACOMP] = CHAN_MAX

#define LINEAR_RGB							\
   sample[RCOMP] = (ti * (si * tex00[0] + sf * tex01[0]) +		\
             tf * (si * tex10[0] + sf * tex11[0])) >> 2 * FIXED_SHIFT;	\
   sample[GCOMP] = (ti * (si * tex00[1] + sf * tex01[1]) +		\
             tf * (si * tex10[1] + sf * tex11[1])) >> 2 * FIXED_SHIFT;	\
   sample[BCOMP] = (ti * (si * tex00[2] + sf * tex01[2]) +		\
             tf * (si * tex10[2] + sf * tex11[2])) >> 2 * FIXED_SHIFT;	\
   sample[ACOMP] = CHAN_MAX

#define NEAREST_RGBA  COPY_CHAN4(sample, tex00)

#define LINEAR_RGBA							\
   sample[RCOMP] = (ti * (si * tex00[0] + sf * tex01[0]) +		\
               tf * (si * tex10[0] + sf * tex11[0])) >> 2 * FIXED_SHIFT;\
   sample[GCOMP] = (ti * (si * tex00[1] + sf * tex01[1]) +		\
               tf * (si * tex10[1] + sf * tex11[1])) >> 2 * FIXED_SHIFT;\
   sample[BCOMP] = (ti * (si * tex00[2] + sf * tex01[2]) +		\
               tf * (si * tex10[2] + sf * tex11[2])) >> 2 * FIXED_SHIFT;\
   sample[ACOMP] = (ti * (si * tex00[3] + sf * tex01[3]) +		\
               tf * (si * tex10[3] + sf * tex11[3])) >> 2 * FIXED_SHIFT

#define MODULATE							  \
   dest[RCOMP] = red   * (sample[RCOMP] + 1u) >> (FIXED_SHIFT + 8); \
   dest[GCOMP] = green * (sample[GCOMP] + 1u) >> (FIXED_SHIFT + 8); \
   dest[BCOMP] = blue  * (sample[BCOMP] + 1u) >> (FIXED_SHIFT + 8); \
   dest[ACOMP] = alpha * (sample[ACOMP] + 1u) >> (FIXED_SHIFT + 8)

/* NOVA: GL_MODULATE times 2 (SH 1) or 4 (SH 2), clamped; alpha unscaled */
#define MODULATE_SCALED(SH)						  \
   {									  \
      GLuint mr = red   * (sample[RCOMP] + 1u) >> (FIXED_SHIFT + 8 - (SH)); \
      GLuint mg = green * (sample[GCOMP] + 1u) >> (FIXED_SHIFT + 8 - (SH)); \
      GLuint mb = blue  * (sample[BCOMP] + 1u) >> (FIXED_SHIFT + 8 - (SH)); \
      dest[RCOMP] = (GLchan) MIN2(mr, CHAN_MAX);			  \
      dest[GCOMP] = (GLchan) MIN2(mg, CHAN_MAX);			  \
      dest[BCOMP] = (GLchan) MIN2(mb, CHAN_MAX);			  \
      dest[ACOMP] = alpha * (sample[ACOMP] + 1u) >> (FIXED_SHIFT + 8); \
   }

#define DECAL								\
   dest[RCOMP] = ((CHAN_MAX - sample[ACOMP]) * red +		\
               ((sample[ACOMP] + 1) * sample[RCOMP] << FIXED_SHIFT))	\
               >> (FIXED_SHIFT + 8);					\
   dest[GCOMP] = ((CHAN_MAX - sample[ACOMP]) * green +		\
               ((sample[ACOMP] + 1) * sample[GCOMP] << FIXED_SHIFT))	\
               >> (FIXED_SHIFT + 8);					\
   dest[BCOMP] = ((CHAN_MAX - sample[ACOMP]) * blue +		\
               ((sample[ACOMP] + 1) * sample[BCOMP] << FIXED_SHIFT))	\
               >> (FIXED_SHIFT + 8);					\
   dest[ACOMP] = FixedToInt(alpha)

#define BLEND								\
   dest[RCOMP] = ((CHAN_MAX - sample[RCOMP]) * red		\
               + (sample[RCOMP] + 1) * info->er) >> (FIXED_SHIFT + 8);	\
   dest[GCOMP] = ((CHAN_MAX - sample[GCOMP]) * green		\
               + (sample[GCOMP] + 1) * info->eg) >> (FIXED_SHIFT + 8);	\
   dest[BCOMP] = ((CHAN_MAX - sample[BCOMP]) * blue		\
               + (sample[BCOMP] + 1) * info->eb) >> (FIXED_SHIFT + 8);	\
   dest[ACOMP] = alpha * (sample[ACOMP] + 1) >> (FIXED_SHIFT + 8)

#define REPLACE  COPY_CHAN4(dest, sample)

#define ADD								\
   {									\
      GLint rSum = FixedToInt(red)   + (GLint) sample[RCOMP];	\
      GLint gSum = FixedToInt(green) + (GLint) sample[GCOMP];	\
      GLint bSum = FixedToInt(blue)  + (GLint) sample[BCOMP];	\
      dest[RCOMP] = MIN2(rSum, CHAN_MAX);				\
      dest[GCOMP] = MIN2(gSum, CHAN_MAX);				\
      dest[BCOMP] = MIN2(bSum, CHAN_MAX);				\
      dest[ACOMP] = alpha * (sample[ACOMP] + 1) >> (FIXED_SHIFT + 8); \
  }

/* shortcuts */

#define NEAREST_RGB_REPLACE		\
   NEAREST_RGB;				\
   dest[0] = sample[0];			\
   dest[1] = sample[1];			\
   dest[2] = sample[2];			\
   dest[3] = FixedToInt(alpha);

#define NEAREST_RGBA_REPLACE  COPY_CHAN4(dest, tex00)

#define SPAN_NEAREST(DO_TEX,COMP)					\
	for (i = 0; i < n; i++)       {				\
           /* Isn't it necessary to use FixedFloor below?? */		\
           GLint s = FixedToInt(texS) & smask;		\
           GLint t = FixedToInt(texT) & tmask;		\
           GLint pos = (t << wlog) + s;			\
           const GLchan *tex00 = texture + COMP * pos;		\
           DO_TEX;							\
           red += redStep;						\
           green += greenStep;						\
           blue += blueStep;						\
           alpha += alphaStep;						\
           texS += texSStep;						\
           texT += texTStep;						\
           dest += 4;							\
	}

#define SPAN_LINEAR(DO_TEX,COMP)					\
	for (i = n; ; ) {					\
           /* Isn't it necessary to use FixedFloor below?? */		\
           GLint s = FixedToInt(texS) & smask;		\
           GLint t = FixedToInt(texT) & tmask;		\
           GLfixed sf = texS & FIXED_FRAC_MASK;		\
           GLfixed tf = texT & FIXED_FRAC_MASK;		\
           GLfixed si = FIXED_FRAC_MASK - sf;				\
           GLfixed ti = FIXED_FRAC_MASK - tf;				\
           GLint pos = (t << wlog) + s;			\
           const GLchan *tex00 = texture + COMP * pos;		\
           const GLchan *tex10 = tex00 + info->tbytesline;		\
           const GLchan *tex01 = tex00 + COMP;				\
           const GLchan *tex11 = tex10 + COMP;				\
           (void) ti;							\
           (void) si;							\
           if (t == tmask) {					\
              tex10 -= info->tsize;					\
              tex11 -= info->tsize;					\
           }								\
           if (s == smask) {					\
              tex01 -= info->tbytesline;				\
              tex11 -= info->tbytesline;				\
           }								\
           DO_TEX;							\
           red += redStep;						\
           green += greenStep;						\
           blue += blueStep;						\
           alpha += alphaStep;						\
           texS += texSStep;						\
           texT += texTStep;						\
           dest += 4;							\
           if (NOVA_UNLIKELY(--i == 0))					\
              break;							\
           NOVA_LOOP_BACK						\
	}


   /* for the next run, if there is one */
   span->red += (GLfixed) n * redStep;
   span->green += (GLfixed) n * greenStep;
   span->blue += (GLfixed) n * blueStep;
   span->alpha += (GLfixed) n * alphaStep;

   switch (info->filter) {
   case GL_NEAREST:
      switch (info->format) {
      case GL_RGB:
         switch (info->envmode) {
         case GL_MODULATE:
            SPAN_NEAREST(NEAREST_RGB;MODULATE,3);
            break;
         case AFFINE_ENV_MODULATE_2X:
            SPAN_NEAREST(NEAREST_RGB;MODULATE_SCALED(1),3);
            break;
         case AFFINE_ENV_MODULATE_4X:
            SPAN_NEAREST(NEAREST_RGB;MODULATE_SCALED(2),3);
            break;
         case GL_DECAL:
         case GL_REPLACE:
            SPAN_NEAREST(NEAREST_RGB_REPLACE,3);
            break;
         case GL_BLEND:
            SPAN_NEAREST(NEAREST_RGB;BLEND,3);
            break;
         case GL_ADD:
            SPAN_NEAREST(NEAREST_RGB;ADD,3);
            break;
         default:
            abort();
         }
         break;
      case GL_RGBA:
         switch(info->envmode) {
         case GL_MODULATE:
            SPAN_NEAREST(NEAREST_RGBA;MODULATE,4);
            break;
         case AFFINE_ENV_MODULATE_2X:
            SPAN_NEAREST(NEAREST_RGBA;MODULATE_SCALED(1),4);
            break;
         case AFFINE_ENV_MODULATE_4X:
            SPAN_NEAREST(NEAREST_RGBA;MODULATE_SCALED(2),4);
            break;
         case GL_DECAL:
            SPAN_NEAREST(NEAREST_RGBA;DECAL,4);
            break;
         case GL_BLEND:
            SPAN_NEAREST(NEAREST_RGBA;BLEND,4);
            break;
         case GL_ADD:
            SPAN_NEAREST(NEAREST_RGBA;ADD,4);
            break;
         case GL_REPLACE:
            SPAN_NEAREST(NEAREST_RGBA_REPLACE,4);
            break;
         default:
            abort();
         }
         break;
      }
      break;

   case GL_LINEAR:
      texS -= FIXED_HALF;
      texT -= FIXED_HALF;
      switch (info->format) {
      case GL_RGB:
         switch (info->envmode) {
         case GL_MODULATE:
            SPAN_LINEAR(LINEAR_RGB;MODULATE,3);
            break;
         case AFFINE_ENV_MODULATE_2X:
            SPAN_LINEAR(LINEAR_RGB;MODULATE_SCALED(1),3);
            break;
         case AFFINE_ENV_MODULATE_4X:
            SPAN_LINEAR(LINEAR_RGB;MODULATE_SCALED(2),3);
            break;
         case GL_DECAL:
         case GL_REPLACE:
            SPAN_LINEAR(LINEAR_RGB;REPLACE,3);
            break;
         case GL_BLEND:
            SPAN_LINEAR(LINEAR_RGB;BLEND,3);
            break;
         case GL_ADD:
            SPAN_LINEAR(LINEAR_RGB;ADD,3);
            break;
         default:
            abort();
         }
         break;
      case GL_RGBA:
         switch (info->envmode) {
         case GL_MODULATE:
            SPAN_LINEAR(LINEAR_RGBA;MODULATE,4);
            break;
         case AFFINE_ENV_MODULATE_2X:
            SPAN_LINEAR(LINEAR_RGBA;MODULATE_SCALED(1),4);
            break;
         case AFFINE_ENV_MODULATE_4X:
            SPAN_LINEAR(LINEAR_RGBA;MODULATE_SCALED(2),4);
            break;
         case GL_DECAL:
            SPAN_LINEAR(LINEAR_RGBA;DECAL,4);
            break;
         case GL_BLEND:
            SPAN_LINEAR(LINEAR_RGBA;BLEND,4);
            break;
         case GL_ADD:
            SPAN_LINEAR(LINEAR_RGBA;ADD,4);
            break;
         case GL_REPLACE:
            SPAN_LINEAR(LINEAR_RGBA;REPLACE,4);
            break;
         default:
            abort();
         }		    break;
      }
      break;
   }

#undef SPAN_NEAREST
#undef SPAN_LINEAR
}


static INLINE void
affine_span(GLcontext *ctx, struct sw_span *span,
            const struct affine_info *info)
{
   if (info->zReject && span_hidden(ctx, span))
      return;

   affine_fill(span, info, span->array->rgba[0], span->end);

   span->interpMask &= ~SPAN_RGBA;
   ASSERT(span->arrayMask & SPAN_RGBA);
   write_textured_span(ctx, span, info->zDirect);  /* NOVA */
}



/*
 * Render an RGB/RGBA textured triangle without perspective correction.
 */
static void affine_textured_triangle( GLcontext *ctx,
				      const SWvertex *v0,
				      const SWvertex *v1,
				      const SWvertex *v2 )
{
#define INTERP_Z 1
#define INTERP_FOG 1
#define INTERP_RGB 1
#define INTERP_ALPHA 1
#define INTERP_INT_TEX 1
#define S_SCALE (info->sScale)
#define T_SCALE (info->tScale)

#define SETUP_CODE							\
   const struct affine_info *info = &SWRAST_CONTEXT(ctx)->Affine;	\
   if (!info->texture)							\
      return;           /* this shouldn't happen */			\
   span.arrayMask |= SPAN_RGBA;

#define RENDER_SPAN( span )   affine_span(ctx, &span, info);

#include "s_tritemp.h"

}



/*
 * NOVA: perspective-correct span, rewritten.
 *
 * The original did a double-precision divide and two float->int conversions
 * for every pixel.  This version divides once per run (see PERSP_SUBDIV) and
 * runs the integer affine inner loop in between.  With s, t = S/q, T/q, the step
 * from one end of a run of n pixels to the other, divided by n, comes out as
 *
 *    (s * dq/dx - dS/dx) / -q'      s at the left end, q' at the right one
 *
 * so neither S and T nor any division by n are needed.  The same numerator over
 * the q of the left end is the texel footprint there.  (This way round is an
 * instruction less on the 68k.)
 *
 * It also handles GL_NEAREST_MIPMAP_NEAREST / GL_LINEAR_MIPMAP_NEAREST, with
 * the level picked once per run, so mipmapped textures no longer drop to the
 * general float path.
 */
static INLINE void
fast_persp_span(GLcontext *ctx, struct sw_span *span,
		const struct affine_info *base)
{
   const struct affine_info *info = base;
   struct affine_info mipInfo;
   /* texel coordinates of the base level as GLfixed, times q */
   const GLfloat sScale = base->sScale, tScale = base->tScale;
   const GLfloat dSdx = span->texStepX[0][0] * sScale;
   const GLfloat dTdx = span->texStepX[0][1] * tScale;
   const GLfloat dSdy = span->texStepY[0][0] * sScale;
   const GLfloat dTdy = span->texStepY[0][1] * tScale;
   const GLfloat dqdx = span->texStepX[0][3];
   const GLfloat dqdy = span->texStepY[0][3];
   GLfloat q = span->tex[0][3];
   GLfloat invQ, s, t;
   GLchan *dest = span->array->rgba[0];
   GLint left = span->end;
   /* the largest q is at one of the ends */
   PERSP_RUN_SETUP(dqdx, dqdx > 0.0F ? q + dqdx * (GLfloat) left : q)

   if (base->zReject && span_hidden(ctx, span))
      return;

   invQ = 1.0F / q;
   s = span->tex[0][0] * sScale * invQ;
   t = span->tex[0][1] * tScale * invQ;

   for (;;) {
      /* With no change in q along the span (orthographic projection, or a
       * polygon facing the viewer) the mapping is linear, one run does it.
       */
      const GLint n = (dqdx != 0.0F)
                    ? persp_run_length(q, runTable, runBias, left) : left;
      const GLfloat fn = (GLfloat) n;
      const GLfloat gs = s * dqdx - dSdx, gt = t * dqdx - dTdx;
      GLfloat ds, dt;
      GLint level = 0;

      if (base->maxLevel > 0) {
         fi_type unit;
         unit.f = q * (1.41421356F * FIXED_SCALE);
         level = nova_mip_level(nova_absmax4(gs, gt, s * dqdy - dSdy,
                                             t * dqdy - dTdy),
                                unit.i, base->maxLevel);
         if (level != info->level) {
            info = base;
            if (level > 0) {
               affine_set_level(&mipInfo, base, level);
               info = &mipInfo;
            }
         }
      }

      q += dqdx * fn;
      invQ = -1.0F / q;
      ds = gs * invQ;
      dt = gt * invQ;

      /* affine_fill() expects the half-texel bias s_tritemp.h gives
       * INTERP_INT_TEX coordinates, and removes it again itself.
       */
      span->intTex[0] = (IROUND(s) >> level) + FIXED_HALF;
      span->intTex[1] = (IROUND(t) >> level) + FIXED_HALF;
      span->intTexStep[0] = IROUND(ds) >> level;
      span->intTexStep[1] = IROUND(dt) >> level;
      affine_fill(span, info, dest, n);

      left -= n;
      if (left == 0)
         break;
      dest += 4 * n;
      s += ds * fn;
      t += dt * fn;
   }

   ASSERT(span->arrayMask & SPAN_RGBA);
   write_textured_span(ctx, span, base->zDirect);  /* NOVA */
}


/*
 * Render an perspective corrected RGB/RGBA textured triangle.
 * The Q (aka V in Mesa) coordinate must be zero such that the divide
 * by interpolated Q/W comes out right.
 *
 */
static void persp_textured_triangle_full( GLcontext *ctx,
				     const SWvertex *v0,
				     const SWvertex *v1,
				     const SWvertex *v2,
				     const nova_tri *setup )
{
#define TRIANGLE_SETUP setup
#define INTERP_Z 1
#define INTERP_FOG 1
#define INTERP_RGB 1
#define INTERP_ALPHA 1
#define INTERP_TEX 1

#define SETUP_CODE							\
   const struct affine_info *info = &SWRAST_CONTEXT(ctx)->Affine;	\
   if (!info->texture)							\
      return;           /* this shouldn't happen */			\
   span.arrayMask |= SPAN_RGBA;

#define RENDER_SPAN( span )			\
   span.interpMask &= ~SPAN_RGBA;		\
   fast_persp_span(ctx, &span, info);

#include "s_tritemp.h"

}


/*
 * NOVA: affine span for a triangle that may be mipmapped.  The level is the
 * same for the whole triangle, see affine_mip_level().
 */
static INLINE const struct affine_info *
affine_mip_level(const struct affine_info *base, struct affine_info *mipInfo,
                 GLfloat dsdx, GLfloat dsdy, GLfloat dtdx, GLfloat dtdy)
{
   if (base->maxLevel > 0) {
      fi_type unit;
      GLint level;
      unit.f = 1.41421356F * FIXED_SCALE;
      level = nova_mip_level(nova_absmax4(dsdx, dsdy, dtdx, dtdy), unit.i,
                             base->maxLevel);
      if (level > 0) {
         affine_set_level(mipInfo, base, level);
         return mipInfo;
      }
   }
   return base;
}

static INLINE void
affine_mip_span(GLcontext *ctx, struct sw_span *span,
                const struct affine_info *info)
{
   if (info->zReject && span_hidden(ctx, span))
      return;

   if (info->level > 0) {
      /* s_tritemp.h hands us base-level coordinates with a half-texel bias;
       * move them to the chosen level and put the bias back for affine_fill().
       */
      const GLint level = info->level;
      const GLfixed sStep = span->intTexStep[0], tStep = span->intTexStep[1];
      span->intTex[0] = ((span->intTex[0] - FIXED_HALF) >> level) + FIXED_HALF;
      span->intTex[1] = ((span->intTex[1] - FIXED_HALF) >> level) + FIXED_HALF;
      span->intTexStep[0] = sStep >> level;
      span->intTexStep[1] = tStep >> level;
      affine_fill(span, info, span->array->rgba[0], span->end);
      span->intTexStep[0] = sStep;
      span->intTexStep[1] = tStep;
   }
   else {
      affine_fill(span, info, span->array->rgba[0], span->end);
   }

   span->interpMask &= ~SPAN_RGBA;
   ASSERT(span->arrayMask & SPAN_RGBA);
   write_textured_span(ctx, span, info->zDirect);  /* NOVA */
}


/*
 * As affine_textured_triangle(), but copes with *_MIPMAP_NEAREST.
 */
static void affine_mip_textured_triangle( GLcontext *ctx,
                                          const SWvertex *v0,
                                          const SWvertex *v1,
                                          const SWvertex *v2,
                                          const nova_tri *setup )
{
#define TRIANGLE_SETUP setup
#define INTERP_Z 1
#define INTERP_FOG 1
#define INTERP_RGB 1
#define INTERP_ALPHA 1
#define INTERP_INT_TEX 1
#define S_SCALE (info->sScale)
#define T_SCALE (info->tScale)

#define SETUP_CODE							\
   const struct affine_info *info = &SWRAST_CONTEXT(ctx)->Affine;	\
   struct affine_info mipInfo;						\
   if (!info->texture)							\
      return;           /* this shouldn't happen */			\
   span.arrayMask |= SPAN_RGBA;

#define GRADIENT_CODE							\
   info = affine_mip_level(info, &mipInfo, dsdx, dsdy, dtdx, dtdy);

#define RENDER_SPAN( span )  affine_mip_span(ctx, &span, info);

#include "s_tritemp.h"

}


/*
 * NOVA: perspective-correct textured triangle, front end.  Triangles that do
 * not need perspective correction (see triangle_is_near_affine) take the
 * affine path, whose spans use no floating point at all.
 */
static void persp_textured_triangle( GLcontext *ctx,
				     const SWvertex *v0,
				     const SWvertex *v1,
				     const SWvertex *v2 )
{
#define Q_NOT_ONE(V)  (((const fi_type *) (V)->texcoord[0])[3].i ^ IEEE_ONE)
   nova_tri setup;
   if (!_swrast_setup_triangle(ctx, v0, v1, v2, &setup, GL_TRUE))
      return;
   if ((Q_NOT_ONE(v0) | Q_NOT_ONE(v1) | Q_NOT_ONE(v2)) == 0
       && triangle_is_near_affine(&setup)) {
      affine_mip_textured_triangle(ctx, v0, v1, v2, &setup);
   }
   else {
      persp_textured_triangle_full(ctx, v0, v1, v2, &setup);
   }
#undef Q_NOT_ONE
}


#endif /* CHAN_BITS != GL_FLOAT */

                


#if CHAN_BITS == 8

/*
 * NOVA: integer fast path for the classic "texture x lightmap" case.
 *
 * Stock swrast sends every multitextured triangle down
 * multitextured_triangle() -> _mesa_write_texture_span(), which for each
 * pixel of each unit does a float divide (plus four more and a log2 when
 * mipmapping), converts the texcoords back to integers, and fetches every
 * texel through img->FetchTexel.  A bilinear lightmap alone is four indirect
 * calls and four float->int conversions per pixel.  That is the path Quake
 * engines hit for the whole world, and on a 68k FPU it is brutal.
 *
 * This path handles exactly two enabled 2D units:
 *
 *   unit 0:  RGB or RGBA texture, GL_REPLACE
 *   unit 1:  RGB texture, GL_MODULATE or GL_COMBINE(MODULATE, PREVIOUS,
 *            TEXTURE) with an RGB scale of 1, 2 or 4
 *
 * both GL_REPEAT, no border, filtered GL_NEAREST, GL_LINEAR or the matching
 * *_MIPMAP_NEAREST mode.  Anything else still takes the general path.
 *
 * Texture coordinates are perspective-divided once per run of up to
 * PERSP_SUBDIV pixels and interpolated linearly in fixed point in between, so
 * the per-pixel work is integer only.  The mipmap level is likewise chosen once
 * per run rather than per pixel.
 *
 * Fog, alpha test, depth test, blending and masking are still done by
 * _mesa_write_rgba_span(), so those all keep working.
 */

/* struct dualtex_unit and struct dualtex_info are in s_context.h */


/*
 * Can the given texture object be sampled by dualtex_span()?
 */
static GLboolean
dualtex_texture_ok( const struct gl_texture_unit *unit, GLboolean allowAlpha )
{
   const struct gl_texture_object *obj = unit->_Current;
   const struct gl_texture_image *base;
   GLint format, level, lastLevel;

   if (!obj || !obj->Complete || obj != unit->Current2D)
      return GL_FALSE;
   if (obj->WrapS != GL_REPEAT || obj->WrapT != GL_REPEAT)
      return GL_FALSE;

   lastLevel = obj->BaseLevel;
   if (obj->MinFilter == obj->MagFilter) {
      if (obj->MinFilter != GL_NEAREST && obj->MinFilter != GL_LINEAR)
         return GL_FALSE;
   }
   else if ((obj->MinFilter == GL_NEAREST_MIPMAP_NEAREST
             && obj->MagFilter == GL_NEAREST) ||
            (obj->MinFilter == GL_LINEAR_MIPMAP_NEAREST
             && obj->MagFilter == GL_LINEAR)) {
      if (unit->LodBias != 0.0F
          || obj->MinLod != -1000.0F || obj->MaxLod != 1000.0F)
         return GL_FALSE;
      lastLevel = obj->_MaxLevel;
   }
   else {
      /* trilinear, or min/mag filters that disagree: general path */
      return GL_FALSE;
   }

   base = obj->Image[obj->BaseLevel];
   if (!base)
      return GL_FALSE;
   format = base->TexFormat->MesaFormat;
   if (format != MESA_FORMAT_RGB && !(allowAlpha && format == MESA_FORMAT_RGBA))
      return GL_FALSE;

   for (level = obj->BaseLevel; level <= lastLevel; level++) {
      const struct gl_texture_image *img = obj->Image[level];
      if (!img || !img->Data || img->Border != 0
          || img->Width != img->RowStride
          || img->TexFormat->MesaFormat != format)
         return GL_FALSE;
   }
   return GL_TRUE;
}


/*
 * Is the current state one that dualtex_triangle() can render?
 */
static GLboolean
dualtex_usable( const GLcontext *ctx )
{
   const struct gl_texture_unit *unit0 = &ctx->Texture.Unit[0];
   const struct gl_texture_unit *unit1 = &ctx->Texture.Unit[1];

   if (ctx->Texture._EnabledUnits != 0x3
       || unit0->_ReallyEnabled != TEXTURE_2D_BIT
       || unit1->_ReallyEnabled != TEXTURE_2D_BIT
       || ctx->Light.Model.ColorControl != GL_SINGLE_COLOR
       || ctx->Fog.ColorSumEnabled)
      return GL_FALSE;

   /* NOVA: unit 1 laid over unit 0 by its own alpha (GL_DECAL, RGBA).
    * Unit 0 may replace, or modulate the vertex colour with an optional
    * RGB scale.  Quake draws its sky with the first and alias models that
    * have a fullbright mask with the second.
    */
   if (unit1->EnvMode == GL_DECAL) {
      const struct gl_texture_object *obj1 = unit1->_Current;
      if (unit0->EnvMode != GL_REPLACE && unit0->EnvMode != GL_MODULATE
          && !combine_is_scaled_modulate(unit0))
         return GL_FALSE;
      return dualtex_texture_ok(unit0, GL_TRUE)
          && dualtex_texture_ok(unit1, GL_TRUE)
          && obj1->Image[obj1->BaseLevel]->TexFormat->MesaFormat
             == MESA_FORMAT_RGBA;
   }

   if (unit0->EnvMode != GL_REPLACE)
      return GL_FALSE;

   if (unit1->EnvMode == GL_COMBINE_EXT) {
      /* RGB = PREVIOUS * TEXTURE * scale */
      if (unit1->CombineModeRGB != GL_MODULATE
          || unit1->CombineOperandRGB[0] != GL_SRC_COLOR
          || unit1->CombineOperandRGB[1] != GL_SRC_COLOR
          || unit1->CombineScaleShiftRGB > 2)
         return GL_FALSE;
      if (!((unit1->CombineSourceRGB[0] == GL_PREVIOUS_EXT
             && unit1->CombineSourceRGB[1] == GL_TEXTURE) ||
            (unit1->CombineSourceRGB[0] == GL_TEXTURE
             && unit1->CombineSourceRGB[1] == GL_PREVIOUS_EXT)))
         return GL_FALSE;
      /* Alpha must come out as the incoming alpha.  Unit 1 is an RGB
       * texture (alpha = 1), so PREVIOUS * TEXTURE does that too.
       */
      if (unit1->CombineScaleShiftA != 0)
         return GL_FALSE;
      if (unit1->CombineModeA == GL_REPLACE) {
         if (unit1->CombineSourceA[0] != GL_PREVIOUS_EXT
             || unit1->CombineOperandA[0] != GL_SRC_ALPHA)
            return GL_FALSE;
      }
      else if (unit1->CombineModeA == GL_MODULATE) {
         if (unit1->CombineOperandA[0] != GL_SRC_ALPHA
             || unit1->CombineOperandA[1] != GL_SRC_ALPHA)
            return GL_FALSE;
         if (!((unit1->CombineSourceA[0] == GL_PREVIOUS_EXT
                && unit1->CombineSourceA[1] == GL_TEXTURE) ||
               (unit1->CombineSourceA[0] == GL_TEXTURE
                && unit1->CombineSourceA[1] == GL_PREVIOUS_EXT)))
            return GL_FALSE;
      }
      else {
         return GL_FALSE;
      }
   }
   else if (unit1->EnvMode != GL_MODULATE) {
      return GL_FALSE;
   }

   return dualtex_texture_ok(unit0, GL_TRUE)
       && dualtex_texture_ok(unit1, GL_FALSE);
}


static GLboolean dualtex_world_ok( const GLcontext *ctx );   /* below */

/*
 * Describe the state to the span functions, given that dualtex_usable().
 * NOVA: called when the triangle function is chosen.  It used to be called for
 * each triangle; everything read here makes swrast choose again when it
 * changes (_SWRAST_NEW_TRIANGLE), glTexSubImage2D included.
 */
static void
dualtex_setup( const GLcontext *ctx, struct dualtex_info *info )
{
   const struct gl_texture_unit *unit1 = &ctx->Texture.Unit[1];
   GLuint u;

   for (u = 0; u < 2; u++) {
      const struct gl_texture_object *obj = ctx->Texture.Unit[u]._Current;
      const struct gl_texture_image *img = obj->Image[obj->BaseLevel];
      struct dualtex_unit *du = &info->unit[u];
      du->obj = obj;
      du->comps = (img->TexFormat->MesaFormat == MESA_FORMAT_RGBA) ? 4 : 3;
      du->linear = (obj->MagFilter == GL_LINEAR);
      du->maxLevel = (obj->MinFilter == obj->MagFilter)
                   ? 0 : (obj->_MaxLevel - obj->BaseLevel);
      du->sScale = (GLfloat) IntToFixed(img->Width);
      du->tScale = (GLfloat) IntToFixed(img->Height);
   }

   info->rgbShift = (unit1->EnvMode == GL_COMBINE_EXT)
                  ? (GLint) unit1->CombineScaleShiftRGB : 0;

   info->decal = (GLboolean) (unit1->EnvMode == GL_DECAL);
   info->mod0Shift = -1;
   if (info->decal) {
      const struct gl_texture_unit *unit0 = &ctx->Texture.Unit[0];
      if (unit0->EnvMode == GL_MODULATE)
         info->mod0Shift = 0;
      else if (unit0->EnvMode == GL_COMBINE_EXT)
         info->mod0Shift = (GLint) unit0->CombineScaleShiftRGB;
   }

   info->zReject = span_zreject_ok(ctx);
   info->zDirect = span_direct_ok(ctx);
   info->grey1 = info->unit[1].obj->Image[info->unit[1].obj->BaseLevel]->NovaGrey;
   info->world = dualtex_world_ok(ctx);
}


/*
 * NOVA: branches in the per-pixel loops, and the PiStorm.
 *
 * Emu68 translates 68k code in blocks and guesses each conditional branch
 * statically: taken if it jumps backward by less than 256 bytes, otherwise
 * not taken.  Every wrong guess leaves the translated block and goes back
 * through Emu68's dispatcher, which costs about as much as 40 ordinary
 * instructions (test/emu68model/ has the measurements).  So in these loops:
 *
 *  - a clamp to 255 is a table lookup, not "if (x > 255) x = 255": that
 *    skips forward over the store almost every time, a wrong guess per
 *    channel per pixel;
 *  - work done only now and then (a new lightmap texel) is marked unlikely,
 *    so gcc moves it out of the loop, the common case falls through, and
 *    the loop stays short enough for its branch back to be guessed right.
 *
 * Neither changes any result.
 */
/* x in [0, 1023] clamped to [0, 255] */
#define NOVA_CL4(n)    (n), (n) + 1, (n) + 2, (n) + 3
#define NOVA_CL16(n)   NOVA_CL4(n), NOVA_CL4((n) + 4), NOVA_CL4((n) + 8), NOVA_CL4((n) + 12)
#define NOVA_CL64(n)   NOVA_CL16(n), NOVA_CL16((n) + 16), NOVA_CL16((n) + 32), NOVA_CL16((n) + 48)
#define NOVA_SAT16     255, 255, 255, 255, 255, 255, 255, 255, \
                       255, 255, 255, 255, 255, 255, 255, 255
#define NOVA_SAT128    NOVA_SAT16, NOVA_SAT16, NOVA_SAT16, NOVA_SAT16, \
                       NOVA_SAT16, NOVA_SAT16, NOVA_SAT16, NOVA_SAT16
static const GLubyte nova_clamp255[1024] = {
   NOVA_CL64(0), NOVA_CL64(64), NOVA_CL64(128), NOVA_CL64(192),
   NOVA_SAT128, NOVA_SAT128, NOVA_SAT128, NOVA_SAT128, NOVA_SAT128, NOVA_SAT128
};
#define NOVA_CLAMP255(x)  nova_clamp255[x]

/* a + (b - a) * f, with f in [0,255] */
#define DUALTEX_LERP(a, b, f) \
   ((GLint) (a) + ((((GLint) (b) - (GLint) (a)) * (f)) >> 8))

/* Point at the nearest texel of unit U. */
#define DUALTEX_NEAREST(U, TEX)						\
   const GLchan *TEX = data##U + comps##U *				\
      (((FixedToInt(t##U) & hmask##U) << wlog##U)			\
       + (FixedToInt(s##U) & wmask##U))

/* Bilinearly filter unit U into a local texel. */
#define DUALTEX_LINEAR(U, TEX)						\
   GLchan TEX[4];							\
   {									\
      const GLint col0 = FixedToInt(s##U) & wmask##U;			\
      const GLint col1 = (col0 + 1) & wmask##U;				\
      const GLint row0 = (FixedToInt(t##U) & hmask##U) << wlog##U;	\
      const GLint row1 = ((FixedToInt(t##U) + 1) & hmask##U) << wlog##U;\
      const GLint fs = (s##U & FIXED_FRAC_MASK) >> (FIXED_SHIFT - 8);	\
      const GLint ft = (t##U & FIXED_FRAC_MASK) >> (FIXED_SHIFT - 8);	\
      const GLchan *t00 = data##U + comps##U * (row0 + col0);		\
      const GLchan *t01 = data##U + comps##U * (row0 + col1);		\
      const GLchan *t10 = data##U + comps##U * (row1 + col0);		\
      const GLchan *t11 = data##U + comps##U * (row1 + col1);		\
      GLint top, bot;							\
      top = DUALTEX_LERP(t00[0], t01[0], fs);				\
      bot = DUALTEX_LERP(t10[0], t11[0], fs);				\
      TEX[0] = (GLchan) DUALTEX_LERP(top, bot, ft);			\
      top = DUALTEX_LERP(t00[1], t01[1], fs);				\
      bot = DUALTEX_LERP(t10[1], t11[1], fs);				\
      TEX[1] = (GLchan) DUALTEX_LERP(top, bot, ft);			\
      top = DUALTEX_LERP(t00[2], t01[2], fs);				\
      bot = DUALTEX_LERP(t10[2], t11[2], fs);				\
      TEX[2] = (GLchan) DUALTEX_LERP(top, bot, ft);			\
      if (comps##U == 4) {						\
         top = DUALTEX_LERP(t00[3], t01[3], fs);			\
         bot = DUALTEX_LERP(t10[3], t11[3], fs);			\
         TEX[3] = (GLchan) DUALTEX_LERP(top, bot, ft);			\
      }									\
   }

/* One sub-span, of at least a pixel: sample both units, modulate, store. */
#define DUALTEX_LOOP(FETCH0, FETCH1)					\
   for (i = n;;) {							\
      FETCH0(0, tex0);							\
      FETCH1(1, tex1);							\
      /* NOVA: at most 1020 (shift >= 6); clamped by table */		\
      const GLuint r = ((GLuint) tex0[0] * ((GLuint) tex1[0] + 1)) >> shift;\
      const GLuint g = ((GLuint) tex0[1] * ((GLuint) tex1[1] + 1)) >> shift;\
      const GLuint b = ((GLuint) tex0[2] * ((GLuint) tex1[2] + 1)) >> shift;\
      dest[RCOMP] = NOVA_CLAMP255(r);					\
      dest[GCOMP] = NOVA_CLAMP255(g);					\
      dest[BCOMP] = NOVA_CLAMP255(b);					\
      dest[ACOMP] = (comps0 == 4) ? tex0[3]				\
                                  : (GLchan) FixedToInt(alpha);		\
      alpha += alphaStep;						\
      s0 += ds0;  t0 += dt0;						\
      s1 += ds1;  t1 += dt1;						\
      dest += 4;							\
      if (NOVA_UNLIKELY(--i == 0))					\
         break;								\
      NOVA_LOOP_BACK							\
   }


/*
 * NOVA: one sub-span where unit 1 (an RGB texture) is bilinear and
 * magnified.
 *
 * A lightmap has one texel per 16 texels of the surface texture, so on
 * screen it is usually stretched over many pixels, and filtering it for
 * every pixel (four fetches and nine lerps) was the largest single cost in
 * the library for Quake-style scenes.
 *
 * While a scanline stays between the same four lightmap texels, the
 * bilinear result is an exact quadratic in the pixel index:
 *
 *    f(k) = c00 + a.u + b.v + c.u.v,   u = u0 + k.du,  v = v0 + k.dv
 *    a = c01 - c00,  b = c10 - c00,  c = c00 - c01 - c10 + c11
 *
 * so it can be stepped with a first and a second difference (two adds per
 * channel) and only needs setting up again when the scanline moves on to
 * another texel.  Nothing is approximated and no texel is read that the
 * per-pixel filter would not read; the result differs from DUALTEX_LINEAR
 * only in rounding, because that truncates after each of its three lerps.
 *
 * Light is kept in 16.16 with the "+ 1" of the modulate folded in.  With
 * FIXED_SHIFT == 11 and steps of at most a quarter texel the products below
 * stay inside 31 bits.
 */
#define DUALTEX_LMCELL_MAXSTEP (FIXED_ONE / 4)

#define DUALTEX_LMCELL_CHAN(C, L, D, DD)				\
   {									\
      const GLint c00 = t00[C];						\
      const GLint a = (GLint) t01[C] - c00;				\
      const GLint b = (GLint) t10[C] - c00;				\
      const GLint c = (GLint) t11[C] - (GLint) t10[C] - a;		\
      const GLint cdd = (c * ds1 * dt1) >> (2 * FIXED_SHIFT - 16);	\
      L = (c00 << 16) + 0x10000						\
        + ((a * u0 + b * v0) << (16 - FIXED_SHIFT))			\
        + ((((c * u0) >> 3) * v0) >> (2 * FIXED_SHIFT - 16 - 3));	\
      D = ((a * ds1 + b * dt1) << (16 - FIXED_SHIFT))			\
        + ((c * (u0 * dt1 + v0 * ds1)) >> (2 * FIXED_SHIFT - 16))	\
        + cdd;								\
      DD = 2 * cdd;							\
   }

#define DUALTEX_LOOP_LMCELL(FETCH0)					\
   {									\
      GLint lr = 0, lg = 0, lb = 0;					\
      GLint dlr = 0, dlg = 0, dlb = 0;					\
      GLint ddr = 0, ddg = 0, ddb = 0;					\
      GLfixed cellS = s1 ^ FIXED_ONE, cellT = t1;  /* not this texel */	\
      for (i = n;;) {							\
         if (NOVA_UNLIKELY(((s1 ^ cellS) | (t1 ^ cellT))		\
                           & ~FIXED_FRAC_MASK)) {			\
            /* a new texel: fetch its four corners, set up the steps */	\
            const GLint col0 = FixedToInt(s1) & wmask1;			\
            const GLint col1 = (col0 + 1) & wmask1;			\
            const GLint row0 = (FixedToInt(t1) & hmask1) << wlog1;	\
            const GLint row1 = ((FixedToInt(t1) + 1) & hmask1) << wlog1;\
            const GLint u0 = s1 & FIXED_FRAC_MASK;			\
            const GLint v0 = t1 & FIXED_FRAC_MASK;			\
            const GLchan *t00 = data1 + 3 * (row0 + col0);		\
            const GLchan *t01 = data1 + 3 * (row0 + col1);		\
            const GLchan *t10 = data1 + 3 * (row1 + col0);		\
            const GLchan *t11 = data1 + 3 * (row1 + col1);		\
            DUALTEX_LMCELL_CHAN(0, lr, dlr, ddr)			\
            DUALTEX_LMCELL_CHAN(1, lg, dlg, ddg)			\
            DUALTEX_LMCELL_CHAN(2, lb, dlb, ddb)			\
            cellS = s1;							\
            cellT = t1;							\
         }								\
         {								\
            FETCH0(0, tex0);						\
            /* NOVA: light is 1..256, so at most 1020; see above */	\
            const GLuint r = ((GLuint) tex0[0] * (GLuint) (lr >> 16)) >> shift;\
            const GLuint g = ((GLuint) tex0[1] * (GLuint) (lg >> 16)) >> shift;\
            const GLuint b = ((GLuint) tex0[2] * (GLuint) (lb >> 16)) >> shift;\
            dest[RCOMP] = NOVA_CLAMP255(r);				\
            dest[GCOMP] = NOVA_CLAMP255(g);				\
            dest[BCOMP] = NOVA_CLAMP255(b);				\
            dest[ACOMP] = (comps0 == 4) ? tex0[3]			\
                                        : (GLchan) FixedToInt(alpha);	\
         }								\
         alpha += alphaStep;						\
         s0 += ds0;  t0 += dt0;						\
         s1 += ds1;  t1 += dt1;						\
         lr += dlr;  lg += dlg;  lb += dlb;				\
         dlr += ddr;  dlg += ddg;  dlb += ddb;				\
         dest += 4;							\
         if (NOVA_UNLIKELY(--i == 0))					\
            break;							\
         NOVA_LOOP_BACK							\
      }									\
   }


/*
 * NOVA: one sub-span in decal mode: unit 1 (RGBA) over the result of unit 0,
 * weighted by unit 1's alpha.  BASE turns the unit 0 texel into r, g, b, a.
 * The arithmetic is the general path's (CHAN_PRODUCT for the decal, and
 * texel * (colour + 1) >> shift for the modulate).
 */
/* (no commas outside brackets in these two: they are passed on as one
 * macro argument after being expanded)
 */
#define DUALTEX_BASE_REPLACE						\
   const GLuint r = tex0[0];						\
   const GLuint g = tex0[1];						\
   const GLuint b = tex0[2];						\
   const GLuint a = (comps0 == 4) ? tex0[3] : (GLuint) FixedToInt(alpha);

#define DUALTEX_BASE_MODULATE						\
   const GLuint r = NOVA_CLAMP255(((GLuint) tex0[0]			\
                       * ((GLuint) FixedToInt(cr) + 1)) >> mshift);	\
   const GLuint g = NOVA_CLAMP255(((GLuint) tex0[1]			\
                       * ((GLuint) FixedToInt(cg) + 1)) >> mshift);	\
   const GLuint b = NOVA_CLAMP255(((GLuint) tex0[2]			\
                       * ((GLuint) FixedToInt(cb) + 1)) >> mshift);	\
   const GLuint a = (comps0 == 4)					\
      ? ((GLuint) tex0[3] * ((GLuint) FixedToInt(alpha) + 1)) >> 8	\
      : (GLuint) FixedToInt(alpha);

#define DUALTEX_LOOP_DECAL(FETCH0, FETCH1, BASE)			\
   for (i = n;;) {							\
      FETCH0(0, tex0);							\
      FETCH1(1, tex1);							\
      BASE								\
      {									\
         const GLuint t = tex1[3], inv = CHAN_MAX - t;			\
         dest[RCOMP] = (GLchan) (CHAN_PRODUCT(r, inv) + CHAN_PRODUCT(tex1[0], t));\
         dest[GCOMP] = (GLchan) (CHAN_PRODUCT(g, inv) + CHAN_PRODUCT(tex1[1], t));\
         dest[BCOMP] = (GLchan) (CHAN_PRODUCT(b, inv) + CHAN_PRODUCT(tex1[2], t));\
         dest[ACOMP] = (GLchan) a;					\
      }									\
      alpha += alphaStep;						\
      cr += crStep;  cg += cgStep;  cb += cbStep;			\
      s0 += ds0;  t0 += dt0;						\
      s1 += ds1;  t1 += dt1;						\
      dest += 4;							\
      if (NOVA_UNLIKELY(--i == 0))					\
         break;								\
      NOVA_LOOP_BACK							\
   }

/* all four filter combinations for one BASE */
#define DUALTEX_DECAL_BY_FILTER(BASE)					\
   if (info->unit[0].linear) {						\
      if (info->unit[1].linear) {					\
         DUALTEX_LOOP_DECAL(DUALTEX_LINEAR, DUALTEX_LINEAR, BASE)	\
      }									\
      else {								\
         DUALTEX_LOOP_DECAL(DUALTEX_LINEAR, DUALTEX_NEAREST, BASE)	\
      }									\
   }									\
   else {								\
      if (info->unit[1].linear) {					\
         DUALTEX_LOOP_DECAL(DUALTEX_NEAREST, DUALTEX_LINEAR, BASE)	\
      }									\
      else {								\
         DUALTEX_LOOP_DECAL(DUALTEX_NEAREST, DUALTEX_NEAREST, BASE)	\
      }									\
   }




/*
 * NOVA: texture times lightmap in its plainest form, which is how Quake-like
 * engines draw the world: unit 0 a nearest-filtered RGB texture, unit 1 a
 * bilinear RGB lightmap without mipmaps, depth tested and written, nothing
 * else enabled, one colour, and the same q for both units.
 *
 * The pixels are exactly those of dualtex_span().  What this saves is mostly
 * what goes on around the texels, which on Quake's short spans (about 18
 * pixels) cost more than the texels did:
 *
 *  - one perspective divide for both units, no loops over texture units, and
 *    the scan conversion steps five values (INTERP_DUALTEX in s_tritemp.h);
 *  - the depth test, texturing and store are one loop, straight into the
 *    ARGB32 back buffer (Driver.ARGB32Rows);
 *  - a grey lightmap (NovaGrey, see texstore.c) is filtered and applied as
 *    one channel, with red and blue multiplied together in one word;
 *  - decisions that go either way from span to span are worked out with
 *    masks, because Emu68 guesses such branches wrong (see DUALTEX_LERP).
 */

/*
 * The five values that are interpolated: s0, t0, s1, t1, texels of the base
 * level as GLfixed, and q; all times 1/w.
 */
#define DUALTEX_VERTEX(D, V)						\
   {									\
      const GLfloat invW = (V)->win[3];					\
      D[0] = (V)->texcoord[0][0] * info->unit[0].sScale * invW;		\
      D[1] = (V)->texcoord[0][1] * info->unit[0].tScale * invW;		\
      D[2] = (V)->texcoord[1][0] * info->unit[1].sScale * invW;		\
      D[3] = (V)->texcoord[1][1] * info->unit[1].tScale * invW;		\
      D[4] = invW;							\
   }

/* An RGB texel as 0x00RRGGBB.  The word read takes in one byte after the
 * texel, texstore.c allocates for that.
 */
#if defined(__mc68000__) || defined(__m68k__)
#define DUALTEX_RGB24(P)  (*(const GLuint *) (P) >> 8)
#else
#define DUALTEX_RGB24(P)  \
   (((GLuint) (P)[0] << 16) | ((GLuint) (P)[1] << 8) | (GLuint) (P)[2])
#endif

/*
 * *DST = texel W times light LUM (1..256) >> SHIFT (8 or 7), clamped to 255.
 * With SHIFT 7 a channel can carry into the bit above it, which then fills
 * the channel; the three bits do not get in each other's way.  With SHIFT 8
 * none can, and that bit is not a carry but a fraction bit of the next channel.
 *
 * BRIGHT says whether to look for a carry.  There is none with light of up to
 * 128, which is all but the brightest spots.
 */
#define DUALTEX_LIGHT_GREY(DST, W, LUM, SHIFT, BRIGHT)			\
   {									\
      GLuint rb_ = (((W) & 0x00ff00ff) * (LUM)) >> (SHIFT);		\
      GLuint g_ = (((W) & 0x0000ff00) * (LUM)) >> (SHIFT);		\
      if ((SHIFT) == 7 && (BRIGHT)) {					\
         const GLuint c_ = (rb_ & 0x01000100) | (g_ & 0x00010000);	\
         DST = (alphaBits | (rb_ & 0x00ff00ff) | (g_ & 0x0000ff00))	\
             | (c_ - (c_ >> 8));					\
      }									\
      else {								\
         DST = alphaBits | (rb_ & 0x00ff00ff) | (g_ & 0x0000ff00);	\
      }									\
   }

/* the halves of a word the other way round, SWAP */
#define NOVA_SWAP(X)  (((GLuint) (X) << 16) | ((GLuint) (X) >> 16))

/* what the pixel loops need: destination, depth, then per unit the image and
 * the coordinates with their steps
 */
#define DUALTEX_RUN_PARAMS						\
   GLuint *dst, GLushort *zb, GLfixed z, const GLfixed dz, GLint n,	\
   const GLchan *data0, const GLint wlog0, const GLint wmask0,		\
   const GLint hmask0, GLfixed s0, GLfixed t0,				\
   const GLfixed ds0, const GLfixed dt0,				\
   const GLchan *data1, const GLint wlog1, const GLint wmask1,		\
   const GLint hmask1, GLfixed s1, GLfixed t1,				\
   const GLfixed ds1, const GLfixed dt1, const GLuint alphaBits
#define DUALTEX_RUN_ARGS						\
   dst, zb, z, dz, n, data0, wlog0, wmask0, hmask0, s0, t0, ds0, dt0,	\
   data1, wlog1, wmask1, hmask1, s1, t1, ds1, dt1, alphaBits

/*
 * In the loops for a grey lightmap depth and unit 0's coordinates are 16.16
 * instead of GLfixed: the integer part is then a SWAP away, where a shift by 11
 * takes two instructions and a register.  They may wrap; the coordinates are
 * masked, and dualtex_depth_ok() has seen to it that depth fits.
 */
#define DUALTEX_FIXED16(X)  ((GLuint) (X) << (16 - FIXED_SHIFT))

#define DUALTEX_RUN16							\
   const GLint tshift0 = 16 - wlog0;					\
   const GLint tmask0 = hmask0 << wlog0;				\
   const GLuint dz16 = DUALTEX_FIXED16(dz);				\
   const GLuint ds16 = DUALTEX_FIXED16(ds0), dt16 = DUALTEX_FIXED16(dt0);\
   GLuint z16 = DUALTEX_FIXED16(z);					\
   GLuint s16 = DUALTEX_FIXED16(s0), t16 = DUALTEX_FIXED16(t0);

/* unit 0's texel, the same as DUALTEX_NEAREST's */
#define DUALTEX_TEXEL16(W)						\
   GLuint W;								\
   {									\
      const GLint o_ = ((t16 >> tshift0) & tmask0) + (NOVA_SWAP(s16) & wmask0);\
      const GLchan *p_ = data0 + 2 * o_;				\
      W = DUALTEX_RGB24(p_ + o_);					\
   }

#define DUALTEX_ZPASS(ZV, ZB)						\
   (less ? (ZV) < (ZB) : (ZV) <= (ZB))

/*
 * The four lightmap texels around (ROW, COL), which are within the masks.  Next
 * to each other in memory unless the texture wraps, which takes the branch.
 */
#define DUALTEX_FOUR_TEXELS(ROW, COL)					\
   GLint c00, c01, c10, c11;						\
   {									\
      const GLint o_ = ((ROW) << wlog1) + (COL);			\
      const GLchan *p_ = data1 + 2 * o_ + o_;				\
      const GLchan *q_ = p_ + rowBytes1;				\
      GLint next_ = 3;							\
      if (NOVA_UNLIKELY((COL) == wmask1))				\
         next_ -= rowBytes1;						\
      if (NOVA_UNLIKELY((ROW) == hmask1))				\
         q_ = data1 + 2 * (COL) + (COL);				\
      c00 = p_[0];  c01 = p_[next_];					\
      c10 = q_[0];  c11 = q_[next_];					\
   }

/*
 * n > 0 pixels under a grey lightmap that is magnified enough to be stepped:
 * DUALTEX_LOOP_LMCELL for one channel.  shift and less are constants where
 * this is inlined.
 */
static NOVA_ALWAYS_INLINE void
dualtex_grey_run( DUALTEX_RUN_PARAMS, const GLint shift, const GLboolean less )
{
   const GLint rowBytes1 = 3 << wlog1;
   /* The lightmap texel, and where in it, both coordinates in one word: 16.16,
    * of which 11 bits are used.  Either going negative or past one shows in the
    * bits above those.  (v negative takes one off u, but then the texel is left
    * and both are worked out again.)
    */
   const GLint duv = (ds1 << 16) + dt1;
   GLint col = FixedToInt(s1), row = FixedToInt(t1);
   GLint uv = ((s1 & FIXED_FRAC_MASK) << 16) | (t1 & FIXED_FRAC_MASK);
   DUALTEX_RUN16

   next_texel: {
      GLint l, dl, ddl, bright;
      {
         /* a new texel: its four corners and the steps, see
          * DUALTEX_LMCELL_CHAN
          */
         const GLint col0 = col & wmask1, row0 = row & hmask1;
         const GLint u = uv >> 16, v = uv & FIXED_FRAC_MASK;
         DUALTEX_FOUR_TEXELS(row0, col0)
         bright = (shift == 7) ? (c00 | c01 | c10 | c11) & 0x80 : 0;
         {
            const GLint a = c01 - c00;
            const GLint b = c10 - c00;
            const GLint c = c11 - c10 - a;
            const GLint cdd = (c * ds1 * dt1) >> (2 * FIXED_SHIFT - 16);
            l = (c00 << 16) + 0x10000
              + ((a * u + b * v) << (16 - FIXED_SHIFT))
              + ((((c * u) >> 3) * v) >> (2 * FIXED_SHIFT - 16 - 3));
            dl = ((a * ds1 + b * dt1) << (16 - FIXED_SHIFT))
               + ((c * (u * dt1 + v * ds1)) >> (2 * FIXED_SHIFT - 16))
               + cdd;
            ddl = 2 * cdd;
         }
      }
#define DUALTEX_GREY_TEXEL(BRIGHT)					\
      do {								\
         const GLushort zv = (GLushort) NOVA_SWAP(z16);			\
         if (NOVA_LIKELY(DUALTEX_ZPASS(zv, *zb))) {			\
            const GLuint lum = (GLuint) l >> 16;			\
            DUALTEX_TEXEL16(w)						\
            *zb = zv;							\
            DUALTEX_LIGHT_GREY(*dst, w, lum, shift, BRIGHT)		\
         }								\
         zb++;								\
         dst++;								\
         if (NOVA_UNLIKELY(--n == 0))					\
            return;							\
         z16 += dz16;							\
         s16 += ds16;  t16 += dt16;					\
         l += dl;							\
         dl += ddl;							\
         uv += duv;							\
      } while (NOVA_LIKELY((uv & ~((FIXED_FRAC_MASK << 16)		\
                                   | FIXED_FRAC_MASK)) == 0));
      if (NOVA_LIKELY(!bright)) {
         DUALTEX_GREY_TEXEL(GL_FALSE)
      }
      else {
         DUALTEX_GREY_TEXEL(GL_TRUE)
      }
#undef DUALTEX_GREY_TEXEL
      {
         const GLint v = (GLshort) uv, u = (uv - v) >> 16;
         col += FixedToInt(u);
         row += FixedToInt(v);
         uv = ((u & FIXED_FRAC_MASK) << 16) | (v & FIXED_FRAC_MASK);
      }
      NOVA_LOOP_TO(next_texel)
   }
}

/*
 * n > 0 pixels under a grey lightmap that moves too fast to be stepped
 * (surfaces far away or at a glancing angle): DUALTEX_LINEAR for one channel.
 */
static NOVA_ALWAYS_INLINE void
dualtex_grey_run_minified( DUALTEX_RUN_PARAMS, const GLint shift,
                           const GLboolean less )
{
   const GLint rowBytes1 = 3 << wlog1;
   DUALTEX_RUN16

   for (;;) {
      const GLushort zv = (GLushort) NOVA_SWAP(z16);
      if (NOVA_LIKELY(DUALTEX_ZPASS(zv, *zb))) {
         const GLint col0 = FixedToInt(s1) & wmask1;
         const GLint row0 = FixedToInt(t1) & hmask1;
         const GLint fs = (s1 & FIXED_FRAC_MASK) >> (FIXED_SHIFT - 8);
         const GLint ft = (t1 & FIXED_FRAC_MASK) >> (FIXED_SHIFT - 8);
         DUALTEX_FOUR_TEXELS(row0, col0)
         {
            const GLint top = DUALTEX_LERP(c00, c01, fs);
            const GLint bot = DUALTEX_LERP(c10, c11, fs);
            const GLuint lum = (GLuint) DUALTEX_LERP(top, bot, ft) + 1;
            DUALTEX_TEXEL16(w)
            *zb = zv;
            if (NOVA_LIKELY(shift != 7 || lum <= 128))
               DUALTEX_LIGHT_GREY(*dst, w, lum, shift, GL_FALSE)
            else
               DUALTEX_LIGHT_GREY(*dst, w, lum, shift, GL_TRUE)
         }
      }
      zb++;
      dst++;
      if (NOVA_UNLIKELY(--n == 0))
         return;
      z16 += dz16;
      s16 += ds16;  t16 += dt16;
      s1 += ds1;  t1 += dt1;
      NOVA_LOOP_BACK
   }
}

/* all but the commonest state (RGB scale 2 and GL_LEQUAL), out of line */
#define DUALTEX_BY_STATE(RUN)						\
   if (shift == 7) {							\
      if (less)								\
         RUN(DUALTEX_RUN_ARGS, 7, GL_TRUE);				\
      else								\
         RUN(DUALTEX_RUN_ARGS, 7, GL_FALSE);				\
   }									\
   else {								\
      if (less)								\
         RUN(DUALTEX_RUN_ARGS, 8, GL_TRUE);				\
      else								\
         RUN(DUALTEX_RUN_ARGS, 8, GL_FALSE);				\
   }

static NOVA_NOINLINE void
dualtex_grey_run_any( DUALTEX_RUN_PARAMS, GLint shift, GLboolean less )
{
   DUALTEX_BY_STATE(dualtex_grey_run)
}

static NOVA_NOINLINE void
dualtex_grey_run_minified_any( DUALTEX_RUN_PARAMS, GLint shift, GLboolean less )
{
   DUALTEX_BY_STATE(dualtex_grey_run_minified)
}
#undef DUALTEX_BY_STATE

/* A coloured light: dualtex_span()'s loops into an array, then depth test and
 * store.
 */
static NOVA_NOINLINE void
dualtex_colour_run( DUALTEX_RUN_PARAMS, const GLint shift, GLboolean less,
                    GLboolean lmCell, GLchan *rgba )
{
   const GLint comps0 = 3, comps1 = 3;
   const GLfixed alphaStep = 0;
   GLfixed alpha = 0;                    /* not used, see alphaBits */
   GLchan *dest = rgba;
   const GLchan *c = rgba;
   GLint i;
   if (lmCell) {
      DUALTEX_LOOP_LMCELL(DUALTEX_NEAREST)
   }
   else {
      DUALTEX_LOOP(DUALTEX_NEAREST, DUALTEX_LINEAR)
   }
   for (i = 0; i < n; i++) {
      const GLuint zv = (GLuint) FixedToInt(z);
      if (NOVA_LIKELY(DUALTEX_ZPASS(zv, (GLuint) zb[i]))) {
         zb[i] = (GLushort) zv;
         dst[i] = alphaBits | ((GLuint) c[RCOMP] << 16)
                | ((GLuint) c[GCOMP] << 8) | (GLuint) c[BCOMP];
      }
      z += dz;
      c += 4;
   }
}

/*
 * One run: the numerators of the steps, and of the footprint in x, for a unit's
 * s and t; fast_persp_span() has the formula.
 */
#define DUALTEX_NUMERATORS(U)						\
   const GLfloat gs##U = fs##U * dx[4] - dx[2 * U];			\
   const GLfloat gt##U = ft##U * dx[4] - dx[2 * U + 1];

/* and the mip level, with q still that of the left end */
#define DUALTEX_LEVEL(LEVEL, U, MAXLEVEL)				\
   {									\
      fi_type unit_;							\
      unit_.f = q * (1.41421356F * FIXED_SCALE);			\
      LEVEL = nova_mip_level(						\
                 nova_absmax4(gs##U, gt##U,				\
                              fs##U * dy[4] - dy[2 * U],		\
                              ft##U * dy[4] - dy[2 * U + 1]),		\
                 unit_.i, MAXLEVEL);					\
   }

static NOVA_ALWAYS_INLINE void
dualtex_world_span( GLcontext *ctx, const struct sw_span *span,
                    const struct dualtex_info *info,
                    const GLubyte *runTable, const GLint runBias,
                    const GLfloat start[5],
                    const GLfloat dx[5], const GLfloat dy[5] )
{
   const struct dualtex_unit *u0 = &info->unit[0], *u1 = &info->unit[1];
   const struct gl_texture_image *img1 = u1->obj->Image[u1->obj->BaseLevel];
   const GLboolean grey = info->grey1;
   const GLboolean less = (GLboolean) (ctx->Depth.Func == GL_LESS);
   const GLint shift = 8 - info->rgbShift;
   const GLuint alphaBits = (GLuint) FixedToInt(span->alpha) << 24;
   const GLfixed dz = span->zStep;
   GLfixed z = span->z;
   GLint left = span->end;
   GLuint *dst;
   GLushort *zb;
   GLfloat q = start[4], invQ;
   GLfloat fs0, ft0, fs1, ft1;    /* texel coordinates at the left end */

   if (NOVA_UNLIKELY(span_hidden(ctx, span)))
      return;

   dst = SWRAST_CONTEXT(ctx)->Driver.ARGB32Rows[span->y] + span->x;
   zb = (GLushort *) ctx->DrawBuffer->DepthBuffer
      + ctx->DrawBuffer->Width * span->y + span->x;

   invQ = 1.0F / q;
   fs0 = start[0] * invQ;  ft0 = start[1] * invQ;
   fs1 = start[2] * invQ;  ft1 = start[3] * invQ;

   for (;;) {
      const GLint n = persp_run_length(q, runTable, runBias, left);
      const GLfloat fn = persp_float[n];
      GLfloat fds0, fdt0, fds1, fdt1;
      GLint level = 0;
      DUALTEX_NUMERATORS(0)
      DUALTEX_NUMERATORS(1)

      if (NOVA_LIKELY(u0->maxLevel > 0))
         DUALTEX_LEVEL(level, 0, u0->maxLevel)

      q += dx[4] * fn;
      invQ = -1.0F / q;
      fds0 = gs0 * invQ;  fdt0 = gt0 * invQ;
      fds1 = gs1 * invQ;  fdt1 = gt1 * invQ;
      left -= n;

      {
         const struct gl_texture_image *img0
            = u0->obj->Image[u0->obj->BaseLevel + level];
         const GLchan *data0 = (const GLchan *) img0->Data;
         const GLchan *data1 = (const GLchan *) img1->Data;
         const GLint wmask0 = img0->Width - 1,  hmask0 = img0->Height - 1;
         const GLint wmask1 = img1->Width - 1,  hmask1 = img1->Height - 1;
         const GLint wlog0 = img0->WidthLog2,   wlog1 = img1->WidthLog2;
         const GLfixed ds0 = IROUND(fds0) >> level, dt0 = IROUND(fdt0) >> level;
         const GLfixed ds1 = IROUND(fds1), dt1 = IROUND(fdt1);
         const GLfixed s0 = IROUND(fs0) >> level, t0 = IROUND(ft0) >> level;
         const GLfixed s1 = IROUND(fs1) - FIXED_HALF, t1 = IROUND(ft1) - FIXED_HALF;
         /* can the light be stepped: ds1 and dt1 within MAXSTEP either way? */
         const GLint x = ds1 + DUALTEX_LMCELL_MAXSTEP;
         const GLint y = dt1 + DUALTEX_LMCELL_MAXSTEP;
         const GLboolean lmCell = (GLboolean)
            ((x | (2 * DUALTEX_LMCELL_MAXSTEP - x)
              | y | (2 * DUALTEX_LMCELL_MAXSTEP - y)) >= 0);

         if (NOVA_LIKELY(grey & lmCell)) {
            if (NOVA_LIKELY(shift == 7 && !less))
               dualtex_grey_run(DUALTEX_RUN_ARGS, 7, GL_FALSE);
            else
               dualtex_grey_run_any(DUALTEX_RUN_ARGS, shift, less);
         }
         else if (grey) {
            if (NOVA_LIKELY(shift == 7 && !less))
               dualtex_grey_run_minified(DUALTEX_RUN_ARGS, 7, GL_FALSE);
            else
               dualtex_grey_run_minified_any(DUALTEX_RUN_ARGS, shift, less);
         }
         else {
            dualtex_colour_run(DUALTEX_RUN_ARGS, shift, less, lmCell,
                               span->array->rgba[0]);
         }
      }

      if (NOVA_LIKELY(left == 0))
         return;
      NOVA_LOOP_BACK
      dst += n;
      zb += n;
      z += dz * n;
      fs0 += fds0 * fn;  ft0 += fdt0 * fn;
      fs1 += fds1 * fn;  ft1 += fdt1 * fn;
   }
}


/*
 * Is the state, already known to suit dualtex_triangle(), one that
 * dualtex_world_triangle() can draw?
 */
static GLboolean
dualtex_world_ok( const GLcontext *ctx )
{
   const struct gl_texture_unit *unit1 = &ctx->Texture.Unit[1];
   const struct gl_texture_object *obj0 = ctx->Texture.Unit[0]._Current;
   const struct gl_texture_object *obj1 = unit1->_Current;
   const struct gl_texture_image *img0 = obj0->Image[obj0->BaseLevel];

   return (GLboolean)
      (FIXED_SHIFT == 11                 /* see DUALTEX_LOOP_LMCELL */
       && unit1->EnvMode != GL_DECAL     /* so unit 0 is GL_REPLACE */
       && (unit1->EnvMode != GL_COMBINE_EXT || unit1->CombineScaleShiftRGB < 2)
       && obj0->MagFilter == GL_NEAREST
       && obj1->MagFilter == GL_LINEAR && obj1->MinFilter == GL_LINEAR
       && img0->TexFormat->MesaFormat == MESA_FORMAT_RGB
       && img0->WidthLog2 <= FIXED_SHIFT
       && span_direct_ok(ctx)
       && SWRAST_CONTEXT(ctx)->Driver.ARGB32Rows
       && ctx->Color._DrawDestMask == BACK_LEFT_BIT);
}

/*
 * And the triangle: one colour?
 */
static INLINE GLboolean
dualtex_one_colour( const SWvertex *v0, const SWvertex *v1,
                    const SWvertex *v2 )
{
#define COLOR_BITS(V)  (*(const GLint *) (V)->color)
   return (GLboolean) (((COLOR_BITS(v0) ^ COLOR_BITS(v1))
                        | (COLOR_BITS(v0) ^ COLOR_BITS(v2))) == 0);
#undef COLOR_BITS
}

/*
 * And is its depth well within 16 bits, so that no pixel's is outside?  A pixel
 * centre can be a little outside of the triangle, hence the 16 less.
 */
static INLINE GLboolean
dualtex_depth_ok( const SWvertex *v0, const SWvertex *v1, const SWvertex *v2 )
{
#define Z_BITS(V)  ((GLint) ((GLuint) ((const fi_type *) (V)->win)[2].i - (GLuint) limit.i))
   fi_type limit;
   limit.f = 65535.0F - 16.0F;
   return (GLboolean) ((Z_BITS(v0) & Z_BITS(v1) & Z_BITS(v2)) < 0);
#undef Z_BITS
}

/*
 * Texture coordinates with q = 1?  The spans take that for granted.
 */
static INLINE GLboolean
dualtex_q_is_one( const SWvertex *v0, const SWvertex *v1, const SWvertex *v2 )
{
#define NOT_ONE(V, U)  (((const fi_type *) (V)->texcoord[U])[3].i ^ IEEE_ONE)
   return (GLboolean) ((NOT_ONE(v0, 0) | NOT_ONE(v0, 1)
                        | NOT_ONE(v1, 0) | NOT_ONE(v1, 1)
                        | NOT_ONE(v2, 0) | NOT_ONE(v2, 1)) == 0);
#undef NOT_ONE
}

static void
dualtex_world_triangle( GLcontext *ctx, const SWvertex *v0,
                        const SWvertex *v1, const SWvertex *v2 )
{
#define INTERP_Z 1
#define INTERP_DUALTEX 1

#define SETUP_CODE							\
   const struct dualtex_info *info = &SWRAST_CONTEXT(ctx)->DualTex;	\
   span.alpha = ChanToFixed(v2->color[ACOMP]);

#define GRADIENT_CODE							\
   PERSP_RUN_SETUP(dtdx[4], nova_max3(vMin->win[3], vMid->win[3], vMax->win[3]))

#define RENDER_SPAN( span )						\
   dualtex_world_span(ctx, &span, info, runTable, runBias,		\
                      dtLeft, dtdx, dtdy);

#include "s_tritemp.h"
}

/*
 * All other states: both units with their own filter and mip levels, vertex
 * colours, and whatever _mesa_write_rgba_span() does after texturing.
 *
 * NOVA: as dualtex_world_span(); both units share q.
 */
static void
dualtex_span( GLcontext *ctx, struct sw_span *span,
              const struct dualtex_info *info,
              const GLubyte *runTable, const GLint runBias,
              const GLfloat start[5],
              const GLfloat dx[5], const GLfloat dy[5] )
{
   GLfloat q = start[4], invQ;
   GLfloat fs0, ft0, fs1, ft1;
   GLchan *dest = span->array->rgba[0];
   const GLint shift = 8 - info->rgbShift;
   const GLfixed alphaStep = span->alphaStep;
   GLfixed alpha = span->alpha;
   /* NOVA: the vertex colour, only used by decal mode with a modulating unit 0 */
   const GLfixed crStep = span->redStep, cgStep = span->greenStep;
   const GLfixed cbStep = span->blueStep;
   GLfixed cr = span->red, cg = span->green, cb = span->blue;
   const GLint mshift = 8 - info->mod0Shift;
   GLint left = span->end;

   if (info->zReject && span_hidden(ctx, span))
      return;

   invQ = 1.0F / q;
   fs0 = start[0] * invQ;  ft0 = start[1] * invQ;
   fs1 = start[2] * invQ;  ft1 = start[3] * invQ;

   for (;;) {
      const GLint n = persp_run_length(q, runTable, runBias, left);
      const GLfloat fn = persp_float[n];
      const struct gl_texture_image *img[2];
      GLfloat fds0, fdt0, fds1, fdt1;
      GLint level[2];
      GLint i;
      DUALTEX_NUMERATORS(0)
      DUALTEX_NUMERATORS(1)

      level[0] = level[1] = 0;
      if (info->unit[0].maxLevel > 0)
         DUALTEX_LEVEL(level[0], 0, info->unit[0].maxLevel)
      if (info->unit[1].maxLevel > 0)
         DUALTEX_LEVEL(level[1], 1, info->unit[1].maxLevel)
      for (i = 0; i < 2; i++) {
         const struct gl_texture_object *obj = info->unit[i].obj;
         img[i] = obj->Image[obj->BaseLevel + level[i]];
      }

      q += dx[4] * fn;
      invQ = -1.0F / q;
      fds0 = gs0 * invQ;  fdt0 = gt0 * invQ;
      fds1 = gs1 * invQ;  fdt1 = gt1 * invQ;

      {
         /* Everything the inner loop needs, in locals.  Coordinates are
          * moved to the chosen mip level, and bilinear sampling is centred
          * by the usual half-texel offset.
          */
         const GLchan *data0 = (const GLchan *) img[0]->Data;
         const GLchan *data1 = (const GLchan *) img[1]->Data;
         const GLint comps0 = info->unit[0].comps;
         const GLint wmask0 = img[0]->Width - 1,  hmask0 = img[0]->Height - 1;
         const GLint wmask1 = img[1]->Width - 1,  hmask1 = img[1]->Height - 1;
         const GLint wlog0 = img[0]->WidthLog2,   wlog1 = img[1]->WidthLog2;
         const GLint half0 = info->unit[0].linear ? FIXED_HALF : 0;
         const GLint half1 = info->unit[1].linear ? FIXED_HALF : 0;
         const GLfixed ds0 = IROUND(fds0) >> level[0], dt0 = IROUND(fdt0) >> level[0];
         const GLfixed ds1 = IROUND(fds1) >> level[1], dt1 = IROUND(fdt1) >> level[1];
         GLfixed s0 = (IROUND(fs0) >> level[0]) - half0;
         GLfixed t0 = (IROUND(ft0) >> level[0]) - half0;
         GLfixed s1 = (IROUND(fs1) >> level[1]) - half1;
         GLfixed t1 = (IROUND(ft1) >> level[1]) - half1;
         if (info->decal) {
            const GLint comps1 = 4;
            if (info->mod0Shift < 0) {
               DUALTEX_DECAL_BY_FILTER(DUALTEX_BASE_REPLACE)
            }
            else {
               DUALTEX_DECAL_BY_FILTER(DUALTEX_BASE_MODULATE)
            }
         }
         else {
            const GLint comps1 = 3;
            /* NOVA: unit 1 bilinear and magnified enough that a scanline stays
             * in one texel for several pixels, see DUALTEX_LOOP_LMCELL
             */
            const GLboolean lmCell = (GLboolean)
               (FIXED_SHIFT == 11      /* the products are sized for this */
                && info->unit[1].linear
                && ds1 >= -DUALTEX_LMCELL_MAXSTEP && ds1 <= DUALTEX_LMCELL_MAXSTEP
                && dt1 >= -DUALTEX_LMCELL_MAXSTEP && dt1 <= DUALTEX_LMCELL_MAXSTEP);

            if (info->unit[0].linear) {
               if (lmCell) {
                  DUALTEX_LOOP_LMCELL(DUALTEX_LINEAR)
               }
               else if (info->unit[1].linear) {
                  DUALTEX_LOOP(DUALTEX_LINEAR, DUALTEX_LINEAR)
               }
               else {
                  DUALTEX_LOOP(DUALTEX_LINEAR, DUALTEX_NEAREST)
               }
            }
            else {
               if (lmCell && comps0 == 3 && alphaStep == 0 && shift == 7) {
                  /* NOVA: Quake's world with overbright lightmaps, with the
                   * state as constants: no multiply by comps0, alpha
                   * hoisted out, fewer live variables and so fewer spills.
                   * Same code, same results; see test/emu68model.
                   */
                  const GLint comps0 = 3;
                  const GLfixed alphaStep = 0;
                  const GLint shift = 7;
                  DUALTEX_LOOP_LMCELL(DUALTEX_NEAREST)
               }
               else if (lmCell) {
                  DUALTEX_LOOP_LMCELL(DUALTEX_NEAREST)
               }
               else if (info->unit[1].linear) {
                  DUALTEX_LOOP(DUALTEX_NEAREST, DUALTEX_LINEAR)
               }
               else {
                  DUALTEX_LOOP(DUALTEX_NEAREST, DUALTEX_NEAREST)
               }
            }
         }
      }

      left -= n;
      if (left == 0)
         break;
      fs0 += fds0 * fn;  ft0 += fdt0 * fn;
      fs1 += fds1 * fn;  ft1 += fdt1 * fn;
   }

   ASSERT(span->arrayMask & SPAN_RGBA);
   write_textured_span(ctx, span, info->zDirect);  /* NOVA */
}


/*
 * Render a perspective corrected, two-unit (texture * lightmap) triangle.
 */
static void multitextured_triangle( GLcontext *ctx, const SWvertex *v0,
                                    const SWvertex *v1, const SWvertex *v2 );

static void dualtex_triangle( GLcontext *ctx,
                              const SWvertex *v0,
                              const SWvertex *v1,
                              const SWvertex *v2 )
{
   const struct dualtex_info *info = &SWRAST_CONTEXT(ctx)->DualTex;

   if (NOVA_UNLIKELY(!dualtex_q_is_one(v0, v1, v2))) {
      /* projective texture coordinates */
      multitextured_triangle(ctx, v0, v1, v2);
      return;
   }
   /* NOVA: most of Quake's screen */
   if (info->world && dualtex_one_colour(v0, v1, v2)
       && dualtex_depth_ok(v0, v1, v2)) {
      dualtex_world_triangle(ctx, v0, v1, v2);
      return;
   }
   {
#define INTERP_Z 1
#define INTERP_FOG 1
#define INTERP_RGB 1
#define INTERP_ALPHA 1
#define INTERP_DUALTEX 1

#define GRADIENT_CODE							\
   PERSP_RUN_SETUP(dtdx[4], nova_max3(vMin->win[3], vMid->win[3], vMax->win[3]))

#define RENDER_SPAN( span )						\
   span.interpMask &= ~SPAN_RGBA;					\
   span.arrayMask |= SPAN_RGBA;						\
   dualtex_span(ctx, &span, info, runTable, runBias, dtLeft, dtdx, dtdy);

#include "s_tritemp.h"
   }
}

#undef DUALTEX_VERTEX
#undef DUALTEX_NUMERATORS
#undef DUALTEX_LEVEL
#undef DUALTEX_RGB24
#undef DUALTEX_LIGHT_GREY
#undef DUALTEX_RUN_PARAMS
#undef DUALTEX_RUN_ARGS
#undef DUALTEX_FIXED16
#undef DUALTEX_RUN16
#undef DUALTEX_TEXEL16
#undef DUALTEX_FOUR_TEXELS
#undef DUALTEX_ZPASS

#undef DUALTEX_LERP
#undef DUALTEX_NEAREST
#undef DUALTEX_LINEAR
#undef DUALTEX_LOOP
#undef DUALTEX_LOOP_LMCELL
#undef DUALTEX_LOOP_DECAL
#undef DUALTEX_DECAL_BY_FILTER
#undef DUALTEX_BASE_REPLACE
#undef DUALTEX_BASE_MODULATE
#undef DUALTEX_LMCELL_CHAN

#endif /* CHAN_BITS == 8 */


/*
 * Render a smooth-shaded, textured, RGBA triangle.
 * Interpolate S,T,R with perspective correction, w/out mipmapping.
 */
static void general_textured_triangle( GLcontext *ctx,
				       const SWvertex *v0,
				       const SWvertex *v1,
				       const SWvertex *v2 )
{
#define INTERP_Z 1
#define INTERP_FOG 1
#define INTERP_RGB 1
#define INTERP_SPEC 1
#define INTERP_ALPHA 1
#define INTERP_TEX 1

#define RENDER_SPAN( span )   _mesa_write_texture_span(ctx, &span);

#include "s_tritemp.h"
}



/*
 * This is the big one!
 * Interpolate Z, RGB, Alpha, specular, fog, and N sets of texture coordinates.
 * Yup, it's slow.
 */
static void
multitextured_triangle( GLcontext *ctx,
                        const SWvertex *v0,
                        const SWvertex *v1,
                        const SWvertex *v2 )
{

#define INTERP_Z 1
#define INTERP_FOG 1
#define INTERP_RGB 1
#define INTERP_ALPHA 1
#define INTERP_SPEC 1
#define INTERP_MULTITEX 1

#define RENDER_SPAN( span )   _mesa_write_texture_span(ctx, &span);

#include "s_tritemp.h"

}


static void occlusion_zless_triangle( GLcontext *ctx,
				      const SWvertex *v0,
				      const SWvertex *v1,
				      const SWvertex *v2 )
{
   if (ctx->OcclusionResult) {
      return;
   }

#define DO_OCCLUSION_TEST
#define INTERP_Z 1
#define DEPTH_TYPE DEFAULT_SOFTWARE_DEPTH_TYPE

#define RENDER_SPAN( span )				\
   GLuint i;						\
   for (i = 0; i < span.end; i++) {			\
      GLdepth z = FixedToDepth(span.z);			\
      if (z < zRow[i]) {				\
         ctx->OcclusionResult = GL_TRUE;		\
         return;					\
      }							\
      span.z += span.zStep;				\
   }

#include "s_tritemp.h"
}

static void nodraw_triangle( GLcontext *ctx,
			     const SWvertex *v0,
			     const SWvertex *v1,
			     const SWvertex *v2 )
{
   (void) (ctx && v0 && v1 && v2);
}


/*
 * This is used when separate specular color is enabled, but not
 * texturing.  We add the specular color to the primary color,
 * draw the triangle, then restore the original primary color.
 * Inefficient, but seldom needed.
 */
void _swrast_add_spec_terms_triangle( GLcontext *ctx,
				      const SWvertex *v0,
				      const SWvertex *v1,
				      const SWvertex *v2 )
{
   SWvertex *ncv0 = (SWvertex *)v0; /* drop const qualifier */
   SWvertex *ncv1 = (SWvertex *)v1;
   SWvertex *ncv2 = (SWvertex *)v2;
#if CHAN_TYPE == GL_FLOAT
   GLfloat rSum, gSum, bSum;
#else
   GLint rSum, gSum, bSum;
#endif
   GLchan c[3][4];
   /* save original colors */
   COPY_CHAN4( c[0], ncv0->color );
   COPY_CHAN4( c[1], ncv1->color );
   COPY_CHAN4( c[2], ncv2->color );
   /* sum v0 */
   rSum = ncv0->color[0] + ncv0->specular[0];
   gSum = ncv0->color[1] + ncv0->specular[1];
   bSum = ncv0->color[2] + ncv0->specular[2];
   ncv0->color[0] = MIN2(rSum, CHAN_MAX);
   ncv0->color[1] = MIN2(gSum, CHAN_MAX);
   ncv0->color[2] = MIN2(bSum, CHAN_MAX);
   /* sum v1 */
   rSum = ncv1->color[0] + ncv1->specular[0];
   gSum = ncv1->color[1] + ncv1->specular[1];
   bSum = ncv1->color[2] + ncv1->specular[2];
   ncv1->color[0] = MIN2(rSum, CHAN_MAX);
   ncv1->color[1] = MIN2(gSum, CHAN_MAX);
   ncv1->color[2] = MIN2(bSum, CHAN_MAX);
   /* sum v2 */
   rSum = ncv2->color[0] + ncv2->specular[0];
   gSum = ncv2->color[1] + ncv2->specular[1];
   bSum = ncv2->color[2] + ncv2->specular[2];
   ncv2->color[0] = MIN2(rSum, CHAN_MAX);
   ncv2->color[1] = MIN2(gSum, CHAN_MAX);
   ncv2->color[2] = MIN2(bSum, CHAN_MAX);
   /* draw */
   SWRAST_CONTEXT(ctx)->SpecTriangle( ctx, ncv0, ncv1, ncv2 );
   /* restore original colors */
   COPY_CHAN4( ncv0->color, c[0] );
   COPY_CHAN4( ncv1->color, c[1] );
   COPY_CHAN4( ncv2->color, c[2] );
}



#ifdef DEBUG

/* record the current triangle function name */
const char *_mesa_triFuncName = NULL;

#define USE(triFunc)				\
do {						\
    _mesa_triFuncName = #triFunc;		\
    /*printf("%s\n", _mesa_triFuncName);*/	\
    swrast->Triangle = triFunc;			\
} while (0)

#else

#define USE(triFunc)  swrast->Triangle = triFunc;

#endif




/*
 * Determine which triangle rendering function to use given the current
 * rendering context.
 *
 * Please update the summary flag _SWRAST_NEW_TRIANGLE if you add or
 * remove tests to this code.
 */
void
_swrast_choose_triangle( GLcontext *ctx )
{
   SWcontext *swrast = SWRAST_CONTEXT(ctx);
   const GLboolean rgbmode = ctx->Visual.rgbMode;

   if (ctx->Polygon.CullFlag &&
       ctx->Polygon.CullFaceMode == GL_FRONT_AND_BACK) {
      USE(nodraw_triangle);
      return;
   }

   if (ctx->RenderMode==GL_RENDER) {

      if (ctx->Polygon.SmoothFlag) {
         _mesa_set_aa_triangle_function(ctx);
         ASSERT(swrast->Triangle);
         return;
      }

      if (ctx->Depth.OcclusionTest &&
          ctx->Depth.Test &&
          ctx->Depth.Mask == GL_FALSE &&
          ctx->Depth.Func == GL_LESS &&
          !ctx->Stencil.Enabled) {
         if ((rgbmode &&
              ctx->Color.ColorMask[0] == 0 &&
              ctx->Color.ColorMask[1] == 0 &&
              ctx->Color.ColorMask[2] == 0 &&
              ctx->Color.ColorMask[3] == 0)
             ||
             (!rgbmode && ctx->Color.IndexMask == 0)) {
            USE(occlusion_zless_triangle);
            return;
         }
      }

      if (ctx->Texture._EnabledUnits) {
         /* Ugh, we do a _lot_ of tests to pick the best textured tri func */
	 const struct gl_texture_object *texObj2D;
         const struct gl_texture_image *texImg;
         GLenum minFilter, magFilter, envMode;
         GLint format;
         texObj2D = ctx->Texture.Unit[0].Current2D;
         texImg = texObj2D ? texObj2D->Image[texObj2D->BaseLevel] : NULL;
         format = texImg ? texImg->TexFormat->MesaFormat : -1;
         minFilter = texObj2D ? texObj2D->MinFilter : (GLenum) 0;
         magFilter = texObj2D ? texObj2D->MagFilter : (GLenum) 0;
         envMode = ctx->Texture.Unit[0].EnvMode;

         /* First see if we can used an optimized 2-D texture function */
         if (ctx->Texture._EnabledUnits == 1
             && ctx->Texture.Unit[0]._ReallyEnabled == TEXTURE_2D_BIT
             && texObj2D->WrapS==GL_REPEAT
	     && texObj2D->WrapT==GL_REPEAT
             && texImg->Border==0
             && texImg->Width == texImg->RowStride
             && (format == MESA_FORMAT_RGB || format == MESA_FORMAT_RGBA)
	     && (minFilter == magFilter
#if CHAN_BITS == 8
                 /* NOVA: *_MIPMAP_NEAREST is handled by fast_persp_span() */
                 || dualtex_texture_ok(&ctx->Texture.Unit[0], GL_TRUE)
#endif
                 )
	     && ctx->Light.Model.ColorControl == GL_SINGLE_COLOR
	     && (ctx->Texture.Unit[0].EnvMode != GL_COMBINE_EXT
#if CHAN_BITS == 8
                 /* NOVA: modulate with an RGB scale, see affine_envmode() */
                 || combine_is_scaled_modulate(&ctx->Texture.Unit[0])
#endif
                 )) {
	    if (ctx->Hint.PerspectiveCorrection==GL_FASTEST
                && minFilter == magFilter) {
	       if (minFilter == GL_NEAREST
		   && format == MESA_FORMAT_RGB
		   && (envMode == GL_REPLACE || envMode == GL_DECAL)
		   && ((swrast->_RasterMask == (DEPTH_BIT | TEXTURE_BIT)
			&& ctx->Depth.Func == GL_LESS
			&& ctx->Depth.Mask == GL_TRUE)
		       || swrast->_RasterMask == TEXTURE_BIT)
		   && ctx->Polygon.StippleFlag == GL_FALSE) {
		  if (swrast->_RasterMask == (DEPTH_BIT | TEXTURE_BIT)) {
		     USE(simple_z_textured_triangle);
		  }
		  else {
		     USE(simple_textured_triangle);
		  }
	       }
	       else {
#if (CHAN_BITS == 16 || CHAN_BITS == 32)
                  USE(general_textured_triangle);
#else
                  affine_setup(ctx, &swrast->Affine);
                  USE(affine_textured_triangle);
#endif
	       }
	    }
	    else {
#if (CHAN_BITS == 16 || CHAN_BITS == 32)
               USE(general_textured_triangle);
#else
               affine_setup(ctx, &swrast->Affine);
               USE(persp_textured_triangle);
#endif
	    }
	 }
         else {
            /* general case textured triangles */
            if (ctx->Texture._EnabledUnits > 1) {
#if CHAN_BITS == 8
               /* NOVA: texture * lightmap in fixed point, if the state fits */
               if (dualtex_usable(ctx)) {
                  dualtex_setup(ctx, &swrast->DualTex);
                  USE(dualtex_triangle);
               }
               else
#endif
               {
                  USE(multitextured_triangle);
               }
            }
            else {
               USE(general_textured_triangle);
            }
         }
      }
      else {
         ASSERT(!ctx->Texture._EnabledUnits);
	 if (ctx->Light.ShadeModel==GL_SMOOTH) {
	    /* smooth shaded, no texturing, stippled or some raster ops */
            if (rgbmode) {
	       USE(smooth_rgba_triangle);
            }
            else {
               USE(smooth_ci_triangle);
            }
	 }
	 else {
	    /* flat shaded, no texturing, stippled or some raster ops */
            if (rgbmode) {
	       USE(flat_rgba_triangle);
            }
            else {
               USE(flat_ci_triangle);
            }
	 }
      }
   }
   else if (ctx->RenderMode==GL_FEEDBACK) {
      USE(_mesa_feedback_triangle);
   }
   else {
      /* GL_SELECT mode */
      USE(_mesa_select_triangle);
   }
}
