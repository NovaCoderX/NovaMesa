/* $Id: s_tritemp.h,v 1.40 2002/10/17 15:26:39 brianp Exp $ */

/*
 * Mesa 3-D graphics library
 * Version:  3.5
 *
 * Copyright (C) 1999-2001  Brian Paul   All Rights Reserved.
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
/* $XFree86: xc/extras/Mesa/src/swrast/s_tritemp.h,v 1.2 2002/02/27 21:07:54 tsi Exp $ */

/*
 * Triangle Rasterizer Template
 *
 * This file is #include'd to generate custom triangle rasterizers.
 *
 * The following macros may be defined to indicate what auxillary information
 * must be interplated across the triangle:
 *    INTERP_Z        - if defined, interpolate Z values
 *    INTERP_FOG      - if defined, interpolate fog values
 *    INTERP_RGB      - if defined, interpolate RGB values
 *    INTERP_ALPHA    - if defined, interpolate Alpha values (req's INTERP_RGB)
 *    INTERP_SPEC     - if defined, interpolate specular RGB values
 *    INTERP_INDEX    - if defined, interpolate color index values
 *    INTERP_INT_TEX  - if defined, interpolate integer ST texcoords
 *                         (fast, simple 2-D texture mapping)
 *    INTERP_TEX      - if defined, interpolate set 0 float STRQ texcoords
 *                         NOTE:  OpenGL STRQ = Mesa STUV (R was taken for red)
 *    INTERP_MULTITEX - if defined, interpolate N units of STRQ texcoords
 *    INTERP_DUALTEX  - NOVA: if defined, interpolate the five floats that
 *                      DUALTEX_VERTEX(array, vertex) works out for a vertex
 *                      (see dualtex_triangle())
 *    INTERP_FLOAT_RGBA - if defined, interpolate RGBA with floating point
 *    INTERP_FLOAT_SPEC - if defined, interpolate specular with floating point
 *
 * When one can directly address pixels in the color buffer the following
 * macros can be defined and used to compute pixel addresses during
 * rasterization (see pRow):
 *    PIXEL_TYPE          - the datatype of a pixel (GLubyte, GLushort, GLuint)
 *    BYTES_PER_ROW       - number of bytes per row in the color buffer
 *    PIXEL_ADDRESS(X,Y)  - returns the address of pixel at (X,Y) where
 *                          Y==0 at bottom of screen and increases upward.
 *
 * Similarly, for direct depth buffer access, this type is used for depth
 * buffer addressing:
 *    DEPTH_TYPE          - either GLushort or GLuint
 *                          (NOVA: only for functions that use zRow; it
 *                          costs a function call per edge)
 *
 * Optionally, one may provide one-time setup code per triangle:
 *    SETUP_CODE    - code which is to be executed once per triangle
 *    GRADIENT_CODE - NOVA: the same, once the gradients are known
 *    CLEANUP_CODE    - code to execute at end of triangle
 *    TRIANGLE_SETUP  - NOVA: a const nova_tri * if the function has already
 *                      called _swrast_setup_triangle()
 *
 * The following macro MUST be defined:
 *    RENDER_SPAN(span) - code to write a span of pixels.
 *
 * This code was designed for the origin to be in the lower-left corner.
 *
 * Inspired by triangle rasterizer code written by Allen Akin.  Thanks Allen!
 */


/*
 * This is a bit of a hack, but it's a centralized place to enable floating-
 * point color interpolation when GLchan is actually floating point.
 */
#if CHAN_TYPE == GL_FLOAT

#if defined(INTERP_RGB)
#undef INTERP_RGB
#undef INTERP_ALPHA
#define INTERP_FLOAT_RGBA
#endif

#if defined(INTERP_SPEC)
#undef INTERP_SPEC
#define INTERP_FLOAT_SPEC
#endif

#endif


/* NOVA: per triangle, everything about its shape and its depth comes from
 * _swrast_setup_triangle(), a function that is not inlined.  It is one piece of
 * code for all of them so that a surface drawn again in another state (GL_LEQUAL)
 * gets the very same pixels and depths.  With floats that is not a matter of
 * course: Emu68 keeps FPU registers as doubles and rounds to single precision
 * only when they are stored, so the result of an expression depends on what
 * gcc happened to keep in registers, and that differs between functions.
 */
/* What is stepped with a mask from line to line, see below.  The general paths,
 * with all their texture coordinates, branch.
 */
#if defined(INTERP_TEX) || defined(INTERP_MULTITEX) || defined(INTERP_SPEC) || \
    defined(INTERP_INDEX) || defined(INTERP_FLOAT_RGBA) || defined(INTERP_FLOAT_SPEC)
#define TRI_STEP_BRANCH 1
#endif

/*void triangle( GLcontext *ctx, SWvertex *v0, SWvertex *v1, SWvertex *v2 )*/
{
#ifdef INTERP_Z
   const GLint depthBits = ctx->Visual.depthBits;
   const GLint fixedToDepthShift = depthBits <= 16 ? FIXED_SHIFT : 0;
   const GLfloat maxDepth = ctx->DepthMaxF;
#define FixedToDepth(F)  ((F) >> fixedToDepthShift)
#endif
#ifdef TRIANGLE_SETUP
   const nova_tri *const tri = (TRIANGLE_SETUP);
#else
   nova_tri triSetup;
   const nova_tri *const tri = &triSetup;
#endif
   const SWvertex *vMin, *vMid, *vMax;  /* Y(vMin)<=Y(vMid)<=Y(vMax) */
   struct sw_span span;
#ifdef INTERP_FOG
   const GLboolean fogOn = ctx->Fog.Enabled;
#endif

#ifdef INTERP_RGB
   /* NOVA: smooth shading is the GL default, so plenty of geometry is "smooth"
    * with the same colour at all three vertices (anything drawn after a single
    * glColor call: textured polygons, 2D quads, ...).  Its colour gradients are
    * zero, yet working that out costs dozens of float operations per triangle.
    * Spot it up front and treat the colour as constant.  The result is
    * identical: smoothBias keeps the half-unit rounding the smooth path adds.
    */
   const GLboolean smoothRGBA =
      (ctx->Light.ShadeModel == GL_SMOOTH
       && !(v0->color[0] == v1->color[0] && v0->color[0] == v2->color[0] &&
            v0->color[1] == v1->color[1] && v0->color[1] == v2->color[1] &&
            v0->color[2] == v1->color[2] && v0->color[2] == v2->color[2] &&
            v0->color[3] == v1->color[3] && v0->color[3] == v2->color[3]));
   const GLfixed smoothBias =
      (ctx->Light.ShadeModel == GL_SMOOTH) ? FIXED_HALF : 0;
#endif

#ifndef TRIANGLE_SETUP
#ifdef INTERP_Z
   if (!_swrast_setup_triangle(ctx, v0, v1, v2, &triSetup, GL_TRUE))
      return;
#else
   if (!_swrast_setup_triangle(ctx, v0, v1, v2, &triSetup, GL_FALSE))
      return;
#endif
#endif
   vMin = tri->vMin;
   vMid = tri->vMid;
   vMax = tri->vMax;
   (void) vMin;  (void) vMid;  (void) vMax;

   INIT_SPAN(span, GL_POLYGON, 0, 0, 0);

#ifdef INTERP_Z
   (void) fixedToDepthShift;
#endif

#ifndef DO_OCCLUSION_TEST
   ctx->OcclusionResult = GL_TRUE;
#endif
   span.facing = ctx->_Facing; /* for 2-sided stencil test */

   /*
    * Conceptually, we view a triangle as two subtriangles
    * separated by a perfectly horizontal line.  The edge that is
    * intersected by this line is one with maximal absolute dy; we
    * call it a ``major'' edge.  The other two edges are the
    * ``top'' edge (for the upper subtriangle) and the ``bottom''
    * edge (for the lower subtriangle).  If either of these two
    * edges is horizontal or very close to horizontal, the
    * corresponding subtriangle might cover zero sample points;
    * we take care to handle such cases, for performance as well
    * as correctness.
    *
    * By stepping rasterization parameters along the major edge,
    * we can avoid recomputing them at the discontinuity where
    * the top and bottom edges meet.  However, this forces us to
    * be able to scan both left-to-right and right-to-left.
    * Also, we must determine whether the major edge is at the
    * left or right side of the triangle.  We do this by
    * computing the magnitude of the cross-product of the major
    * and top edges.  Since this magnitude depends on the sine of
    * the angle between the two edges, its sign tells us whether
    * we turn to the left or to the right when travelling along
    * the major edge to the top edge, and from this we infer
    * whether the major edge is on the left or the right.
    *
    * Serendipitously, this cross-product magnitude is also a
    * value we need to compute the iteration parameter
    * derivatives for the triangle, and it can be used to perform
    * backface culling because its sign tells us whether the
    * triangle is clockwise or counterclockwise.  In this code we
    * refer to it as ``area'' because it's also proportional to
    * the pixel area of the triangle.
    */

   {
      const GLint scan_from_left_to_right = tri->scan_from_left_to_right;
#ifdef INTERP_Z
      GLfloat dzdx = 0.0F, dzdy = 0.0F;      /* depth buffers over 16 bits */
      GLint izdx = 0, izdy = 0;              /* 16 bits and less, see nova_tri */
#endif
#ifdef INTERP_FOG
      GLfloat dfogdy = 0.0F;
#endif
#if defined(INTERP_RGB)
      GLfloat drdx = 0.0F, drdy = 0.0F;     /* in fixed point units */
      GLfloat dgdx = 0.0F, dgdy = 0.0F;
      GLfloat dbdx = 0.0F, dbdy = 0.0F;
#endif
#if defined(INTERP_ALPHA)
      GLfloat dadx = 0.0F, dady = 0.0F;
#endif
#if defined(INTERP_FLOAT_RGBA)
      GLfloat drdx, drdy;
      GLfloat dgdx, dgdy;
      GLfloat dbdx, dbdy;
      GLfloat dadx, dady;
#endif
#if defined(INTERP_SPEC) || defined(INTERP_FLOAT_SPEC)
      GLfloat dsrdx, dsrdy;
      GLfloat dsgdx, dsgdy;
      GLfloat dsbdx, dsbdy;
#endif
#ifdef INTERP_INDEX
      GLfloat didx, didy;
#endif
#ifdef INTERP_INT_TEX
      GLfloat dsdx, dsdy;                   /* in fixed point units */
      GLfloat dtdx, dtdy;
      GLfloat sMin, sMid, tMin, tMid;
#endif
#ifdef INTERP_TEX
      GLfloat dsdy, dtdy, dudy, dvdy;       /* the d?/dx are span.texStepX */
#endif
#ifdef INTERP_DUALTEX
      GLfloat dtdx[5], dtdy[5];             /* s0, t0, s1, t1, q */
      GLfloat dtMin[5], dtMid[5];
#endif
#ifdef INTERP_MULTITEX
      GLfloat dsdy[MAX_TEXTURE_UNITS], dtdy[MAX_TEXTURE_UNITS];
      GLfloat dudy[MAX_TEXTURE_UNITS], dvdy[MAX_TEXTURE_UNITS];
#endif

      /*
       * Execute user-supplied setup code
       */
#ifdef SETUP_CODE
      SETUP_CODE
#endif

      /* compute d?/dx and d?/dy derivatives */

/* NOVA: the gradients of a value given at the three vertices */
#define TRI_GRADIENT(DX, DY, VMAX, VMID, VMIN)				\
      {									\
         const GLfloat vMin_ = (VMIN);					\
         const GLfloat dMaj_ = (VMAX) - vMin_, dBot_ = (VMID) - vMin_;	\
         DX = NOVA_DDX(tri, dMaj_, dBot_);				\
         DY = NOVA_DDY(tri, dMaj_, dBot_);				\
      }
/* the same for one given as integers */
#define TRI_GRADIENT_INT(DX, DY, VMAX, VMID, VMIN)			\
      {									\
         const GLint vMin_ = (VMIN);					\
         const GLfloat dMaj_ = (GLfloat) ((VMAX) - vMin_);		\
         const GLfloat dBot_ = (GLfloat) ((VMID) - vMin_);		\
         DX = NOVA_DDX(tri, dMaj_, dBot_);				\
         DY = NOVA_DDY(tri, dMaj_, dBot_);				\
      }

#ifdef INTERP_Z
      span.interpMask |= SPAN_Z;
      if (depthBits <= 16) {
         izdx = tri->izdx;
         izdy = tri->izdy;
         span.zStep = (izdx + 8) >> 4;
      }
      else {
         TRI_GRADIENT(dzdx, dzdy, vMax->win[2], vMid->win[2], vMin->win[2])
         if (dzdx > maxDepth || dzdx < -maxDepth) {
            /* probably a sliver triangle */
            dzdx = 0.0;
            dzdy = 0.0;
         }
         span.zStep = (GLint) dzdx;
      }
#endif
#ifdef INTERP_FOG
      span.interpMask |= SPAN_FOG;
      span.fogStep = 0.0F;
      if (NOVA_UNLIKELY(fogOn))
         TRI_GRADIENT(span.fogStep, dfogdy, vMax->fog, vMid->fog, vMin->fog)
#endif
#ifdef INTERP_RGB
      span.interpMask |= SPAN_RGBA;
      if (smoothRGBA) {
#define TRI_COLOR(C, STEP, DX, DY)					\
         TRI_GRADIENT_INT(DX, DY, ChanToFixed(vMax->color[C]),		\
                          ChanToFixed(vMid->color[C]),			\
                          ChanToFixed(vMin->color[C]))			\
         STEP = IROUND(DX);
         TRI_COLOR(RCOMP, span.redStep, drdx, drdy)
         TRI_COLOR(GCOMP, span.greenStep, dgdx, dgdy)
         TRI_COLOR(BCOMP, span.blueStep, dbdx, dbdy)
#  ifdef INTERP_ALPHA
         TRI_COLOR(ACOMP, span.alphaStep, dadx, dady)
#  endif
#undef TRI_COLOR
      }
      else {
         span.interpMask |= SPAN_FLAT;
         span.redStep = 0;
         span.greenStep = 0;
         span.blueStep = 0;
#  ifdef INTERP_ALPHA
         span.alphaStep = 0;
#  endif
      }
#endif
#ifdef INTERP_FLOAT_RGBA
      span.interpMask |= SPAN_RGBA;
      if (ctx->Light.ShadeModel == GL_SMOOTH) {
#define TRI_COLOR(C, STEP, DX, DY)					\
         TRI_GRADIENT(DX, DY, vMax->color[C], vMid->color[C], vMin->color[C])\
         STEP = DX;
         TRI_COLOR(RCOMP, span.redStep, drdx, drdy)
         TRI_COLOR(GCOMP, span.greenStep, dgdx, dgdy)
         TRI_COLOR(BCOMP, span.blueStep, dbdx, dbdy)
         TRI_COLOR(ACOMP, span.alphaStep, dadx, dady)
#undef TRI_COLOR
      }
      else {
         drdx = drdy = span.redStep = 0.0F;
         dgdx = dgdy = span.greenStep = 0.0F;
         dbdx = dbdy = span.blueStep = 0.0F;
         dadx = dady = span.alphaStep = 0.0F;
      }
#endif
#ifdef INTERP_SPEC
      span.interpMask |= SPAN_SPEC;
      if (ctx->Light.ShadeModel == GL_SMOOTH) {
#define TRI_COLOR(C, STEP, DX, DY)					\
         TRI_GRADIENT_INT(DX, DY, ChanToFixed(vMax->specular[C]),	\
                          ChanToFixed(vMid->specular[C]),		\
                          ChanToFixed(vMin->specular[C]))		\
         STEP = IROUND(DX);
         TRI_COLOR(RCOMP, span.specRedStep, dsrdx, dsrdy)
         TRI_COLOR(GCOMP, span.specGreenStep, dsgdx, dsgdy)
         TRI_COLOR(BCOMP, span.specBlueStep, dsbdx, dsbdy)
#undef TRI_COLOR
      }
      else {
         dsrdx = dsrdy = 0.0F;
         dsgdx = dsgdy = 0.0F;
         dsbdx = dsbdy = 0.0F;
         span.specRedStep = 0;
         span.specGreenStep = 0;
         span.specBlueStep = 0;
      }
#endif
#ifdef INTERP_FLOAT_SPEC
      span.interpMask |= SPAN_SPEC;
      if (ctx->Light.ShadeModel == GL_SMOOTH) {
#define TRI_COLOR(C, STEP, DX, DY)					\
         TRI_GRADIENT(DX, DY, vMax->specular[C], vMid->specular[C],	\
                      vMin->specular[C])				\
         STEP = DX;
         TRI_COLOR(RCOMP, span.specRedStep, dsrdx, dsrdy)
         TRI_COLOR(GCOMP, span.specGreenStep, dsgdx, dsgdy)
         TRI_COLOR(BCOMP, span.specBlueStep, dsbdx, dsbdy)
#undef TRI_COLOR
      }
      else {
         dsrdx = dsrdy = span.specRedStep = 0;
         dsgdx = dsgdy = span.specGreenStep = 0;
         dsbdx = dsbdy = span.specBlueStep = 0;
      }
#endif
#ifdef INTERP_INDEX
      span.interpMask |= SPAN_INDEX;
      if (ctx->Light.ShadeModel == GL_SMOOTH) {
         TRI_GRADIENT_INT(didx, didy, IntToFixed((GLint) vMax->index),
                          IntToFixed((GLint) vMid->index),
                          IntToFixed((GLint) vMin->index))
         span.indexStep = IROUND(didx);
      }
      else {
         span.interpMask |= SPAN_FLAT;
         didx = didy = 0.0F;
         span.indexStep = 0;
      }
#endif
#ifdef INTERP_INT_TEX
      span.interpMask |= SPAN_INT_TEXTURE;
      {
         /* S_SCALE and T_SCALE: the texture's size in texels, as GLfixed */
         const GLfloat sScale = S_SCALE;
         const GLfloat tScale = T_SCALE;
         sMin = vMin->texcoord[0][0] * sScale;
         sMid = vMid->texcoord[0][0] * sScale;
         TRI_GRADIENT(dsdx, dsdy, vMax->texcoord[0][0] * sScale, sMid, sMin)
         tMin = vMin->texcoord[0][1] * tScale;
         tMid = vMid->texcoord[0][1] * tScale;
         TRI_GRADIENT(dtdx, dtdy, vMax->texcoord[0][1] * tScale, tMid, tMin)
         span.intTexStep[0] = IROUND(dsdx);
         span.intTexStep[1] = IROUND(dtdx);
      }
#endif
#ifdef INTERP_TEX
      span.interpMask |= SPAN_TEXTURE;
      {
         const GLfloat wMax = vMax->win[3];
         const GLfloat wMin = vMin->win[3];
         const GLfloat wMid = vMid->win[3];
#define TRI_TEXCOORD(I, DY)						\
         TRI_GRADIENT(span.texStepX[0][I], DY,				\
                      vMax->texcoord[0][I] * wMax,			\
                      vMid->texcoord[0][I] * wMid,			\
                      vMin->texcoord[0][I] * wMin)			\
         span.texStepY[0][I] = DY;
         TRI_TEXCOORD(0, dsdy)
         TRI_TEXCOORD(1, dtdy)
         TRI_TEXCOORD(2, dudy)
         TRI_TEXCOORD(3, dvdy)
#undef TRI_TEXCOORD
      }
#endif
#ifdef INTERP_DUALTEX
      span.interpMask |= SPAN_TEXTURE;
      {
         GLfloat dtMax[5];
         DUALTEX_VERTEX(dtMax, vMax)
         DUALTEX_VERTEX(dtMin, vMin)
         DUALTEX_VERTEX(dtMid, vMid)
         TRI_GRADIENT(dtdx[0], dtdy[0], dtMax[0], dtMid[0], dtMin[0])
         TRI_GRADIENT(dtdx[1], dtdy[1], dtMax[1], dtMid[1], dtMin[1])
         TRI_GRADIENT(dtdx[2], dtdy[2], dtMax[2], dtMid[2], dtMin[2])
         TRI_GRADIENT(dtdx[3], dtdy[3], dtMax[3], dtMid[3], dtMin[3])
         TRI_GRADIENT(dtdx[4], dtdy[4], dtMax[4], dtMid[4], dtMin[4])
      }
#endif
#ifdef INTERP_MULTITEX
      span.interpMask |= SPAN_TEXTURE;
      {
         const GLfloat wMax = vMax->win[3];
         const GLfloat wMin = vMin->win[3];
         const GLfloat wMid = vMid->win[3];
         GLuint u;
         for (u = 0; u < ctx->Const.MaxTextureUnits; u++) {
            if (ctx->Texture.Unit[u]._ReallyEnabled) {
#define TRI_TEXCOORD(I, DY)						\
               TRI_GRADIENT(span.texStepX[u][I], DY,			\
                            vMax->texcoord[u][I] * wMax,		\
                            vMid->texcoord[u][I] * wMid,		\
                            vMin->texcoord[u][I] * wMin)		\
               span.texStepY[u][I] = DY;
               TRI_TEXCOORD(0, dsdy[u])
               TRI_TEXCOORD(1, dtdy[u])
               TRI_TEXCOORD(2, dudy[u])
               TRI_TEXCOORD(3, dvdy[u])
#undef TRI_TEXCOORD
            }
         }
      }
#endif
#undef TRI_GRADIENT
#undef TRI_GRADIENT_INT

#ifdef GRADIENT_CODE
      GRADIENT_CODE
#endif

      /*
       * We always sample at pixel centers.  However, we avoid
       * explicit half-pixel offsets in this code by incorporating
       * the proper offset in each of x and y during the
       * transformation to window coordinates.
       *
       * We also apply the usual rasterization rules to prevent
       * cracks and overlaps.  A pixel is considered inside a
       * subtriangle if it meets all of four conditions: it is on or
       * to the right of the left edge, strictly to the left of the
       * right edge, on or below the top edge, and strictly above
       * the bottom edge.  (Some edges may be degenerate.)
       *
       * The following discussion assumes left-to-right scanning
       * (that is, the major edge is on the left); the right-to-left
       * case is a straightforward variation.
       *
       * We start by finding the half-integral y coordinate that is
       * at or below the top of the triangle.  This gives us the
       * first scan line that could possibly contain pixels that are
       * inside the triangle.
       *
       * Next we creep down the major edge until we reach that y,
       * and compute the corresponding x coordinate on the edge.
       * Then we find the half-integral x that lies on or just
       * inside the edge.  This is the first pixel that might lie in
       * the interior of the triangle.  (We won't know for sure
       * until we check the other edges.)
       *
       * As we rasterize the triangle, we'll step down the major
       * edge.  For each step in y, we'll move an integer number
       * of steps in x.  There are two possible x step sizes, which
       * we'll call the ``inner'' step (guaranteed to land on the
       * edge or inside it) and the ``outer'' step (guaranteed to
       * land on the edge or outside it).  The inner and outer steps
       * differ by one.  During rasterization we maintain an error
       * term that indicates our distance from the true edge, and
       * select either the inner step or the outer step, whichever
       * gets us to the first pixel that falls inside the triangle.
       *
       * All parameters (z, red, etc.) as well as the buffer
       * addresses for color and z have inner and outer step values,
       * so that we can increment them appropriately.  This method
       * eliminates the need to adjust parameters by creeping a
       * sub-pixel amount into the triangle at each scanline.
       */

      {
         int subTriangle;
         GLfixed fx;
         GLfixed fxLeftEdge = 0, fxRightEdge = 0;
         GLfixed fdxLeftEdge = 0, fdxRightEdge = 0;
         GLfixed fdxOuter;
         int idxOuter;
         GLfixed fError = 0, fdError = 0;
         GLfixed iadjx, iadjy;
         GLfixed fy;
#ifdef PIXEL_ADDRESS
         PIXEL_TYPE *pRow = NULL;
         int dPRowOuter = 0, dPRowInner;  /* offset in bytes */
#endif
#ifdef INTERP_Z
#  ifdef DEPTH_TYPE
         DEPTH_TYPE *zRow = NULL;
         int dZRowOuter = 0, dZRowInner;  /* offset in bytes */
#  endif
         GLfixed fz = 0, fdzOuter = 0, fdzInner;
#endif
#ifdef INTERP_FOG
         GLfloat fogLeft = 0, dfogOuter = 0, dfogInner;
#endif
#ifdef INTERP_RGB
         GLfixed fr = 0, fdrOuter = 0, fdrInner;
         GLfixed fg = 0, fdgOuter = 0, fdgInner;
         GLfixed fb = 0, fdbOuter = 0, fdbInner;
#endif
#ifdef INTERP_ALPHA
         GLfixed fa = 0, fdaOuter = 0, fdaInner;
#endif
#ifdef INTERP_FLOAT_RGBA
         GLfloat fr, fdrOuter, fdrInner;
         GLfloat fg, fdgOuter, fdgInner;
         GLfloat fb, fdbOuter, fdbInner;
         GLfloat fa, fdaOuter, fdaInner;
#endif
#ifdef INTERP_SPEC
         GLfixed fsr=0, fdsrOuter=0, fdsrInner;
         GLfixed fsg=0, fdsgOuter=0, fdsgInner;
         GLfixed fsb=0, fdsbOuter=0, fdsbInner;
#endif
#ifdef INTERP_FLOAT_SPEC
         GLfloat fsr=0, fdsrOuter=0, fdsrInner;
         GLfloat fsg=0, fdsgOuter=0, fdsgInner;
         GLfloat fsb=0, fdsbOuter=0, fdsbInner;
#endif
#ifdef INTERP_INDEX
         GLfixed fi=0, fdiOuter=0, fdiInner;
#endif
#ifdef INTERP_INT_TEX
         GLfixed fs=0, fdsOuter=0, fdsInner;
         GLfixed ft=0, fdtOuter=0, fdtInner;
#endif
#ifdef INTERP_TEX
         GLfloat sLeft=0, dsOuter=0, dsInner;
         GLfloat tLeft=0, dtOuter=0, dtInner;
         GLfloat uLeft=0, duOuter=0, duInner;
         GLfloat vLeft=0, dvOuter=0, dvInner;
#endif
#ifdef INTERP_DUALTEX
         GLfloat dtLeft[5];
         GLfloat dtSteps[2][5];   /* from line to line: outer, inner */
#endif
#ifdef INTERP_MULTITEX
         GLfloat sLeft[MAX_TEXTURE_UNITS];
         GLfloat tLeft[MAX_TEXTURE_UNITS];
         GLfloat uLeft[MAX_TEXTURE_UNITS];
         GLfloat vLeft[MAX_TEXTURE_UNITS];
         GLfloat dsOuter[MAX_TEXTURE_UNITS], dsInner[MAX_TEXTURE_UNITS];
         GLfloat dtOuter[MAX_TEXTURE_UNITS], dtInner[MAX_TEXTURE_UNITS];
         GLfloat duOuter[MAX_TEXTURE_UNITS], duInner[MAX_TEXTURE_UNITS];
         GLfloat dvOuter[MAX_TEXTURE_UNITS], dvInner[MAX_TEXTURE_UNITS];
#endif

         for (subTriangle=0; subTriangle<=1; subTriangle++) {
            const nova_edge *eLeft, *eRight;
            int setupLeft, setupRight;
            int lines;

            if (subTriangle==0) {
               /* bottom half */
               if (scan_from_left_to_right) {
                  eLeft = &tri->eMaj;
                  eRight = &tri->eBot;
                  lines = eRight->lines;
                  setupLeft = 1;
                  setupRight = 1;
               }
               else {
                  eLeft = &tri->eBot;
                  eRight = &tri->eMaj;
                  lines = eLeft->lines;
                  setupLeft = 1;
                  setupRight = 1;
               }
            }
            else {
               /* top half */
               if (scan_from_left_to_right) {
                  eLeft = &tri->eMaj;
                  eRight = &tri->eTop;
                  lines = eRight->lines;
                  setupLeft = 0;
                  setupRight = 1;
               }
               else {
                  eLeft = &tri->eTop;
                  eRight = &tri->eMaj;
                  lines = eLeft->lines;
                  setupLeft = 1;
                  setupRight = 0;
               }
               if (lines == 0)
                  return;
            }

            if (setupLeft && eLeft->lines > 0) {
               const SWvertex *vLower;
               GLfloat adjx, adjy, dxOuter;       /* in pixels */
               GLfixed fsx = eLeft->fsx;
               fx = FixedCeil(fsx);
               fError = fx - fsx - FIXED_ONE;
               fxLeftEdge = fsx - FIXED_EPSILON;
               fdxLeftEdge = eLeft->fdxdy;
               fdxOuter = FixedFloor(fdxLeftEdge - FIXED_EPSILON);
               fdError = fdxOuter - fdxLeftEdge + FIXED_ONE;
               idxOuter = FixedToInt(fdxOuter);

               fy = eLeft->fsy;
               span.y = FixedToInt(fy);

               iadjx = fx - eLeft->fx0;
               iadjy = eLeft->adjy;
               /* (worked out only where they are used) */
               adjx = FixedToFloat((GLfloat) iadjx);
               adjy = FixedToFloat((GLfloat) iadjy);
               dxOuter = (GLfloat) idxOuter;
               (void) iadjx;  (void) iadjy;
               (void) adjx;  (void) adjy;  (void) dxOuter;

               vLower = eLeft == &tri->eTop ? vMid : vMin;
               (void) vLower;  /* silence compiler warnings */

/* NOVA: a value at the first pixel of the edge, from the value at its lower end */
#define TRI_START(V, DX, DY)  ((V) + (DX) * adjx + (DY) * adjy)
/* and its step from line to line, on the outer side */
#define TRI_OUTER(DX, DY)     ((DY) + dxOuter * (DX))

#ifdef PIXEL_ADDRESS
               {
                  pRow = (PIXEL_TYPE *) PIXEL_ADDRESS(FixedToInt(fxLeftEdge), span.y);
                  dPRowOuter = -((int)BYTES_PER_ROW) + idxOuter * sizeof(PIXEL_TYPE);
                  /* negative because Y=0 at bottom and increases upward */
               }
#endif
               /*
                * Now we need the set of parameter (z, color, etc.) values at
                * the point (fx, fy).  This gives us properly-sampled parameter
                * values that we can step from pixel to pixel.  Furthermore,
                * although we might have intermediate results that overflow
                * the normal parameter range when we step temporarily outside
                * the triangle, we shouldn't overflow or underflow for any
                * pixel that's actually inside the triangle.
                */

#ifdef INTERP_Z
               {
                  if (depthBits <= 16) {
                     /* interpolate fixed-pt values */
                     fz = ((vLower == vMin) ? tri->izMin : tri->izMid) + FIXED_HALF
                        + nova_mul_fixed(span.zStep, iadjx)
                        + nova_mul_fixed((izdy + 8) >> 4, iadjy);
                     fdzOuter = (NOVA_OUTER(izdy, idxOuter, izdx) + 8) >> 4;
                  }
                  else {
                     /* interpolate depth values exactly */
                     fz = (GLint) TRI_START(vLower->win[2], dzdx, dzdy);
                     fdzOuter = (GLint) TRI_OUTER(dzdx, dzdy);
                  }
#  ifdef DEPTH_TYPE
                  zRow = (DEPTH_TYPE *)
                    _mesa_zbuffer_address(ctx, FixedToInt(fxLeftEdge), span.y);
                  dZRowOuter = (ctx->DrawBuffer->Width + idxOuter) * sizeof(DEPTH_TYPE);
#  endif
               }
#endif
#ifdef INTERP_FOG
               if (NOVA_UNLIKELY(fogOn)) {
                  fogLeft = TRI_START(vLower->fog, span.fogStep, dfogdy);
                  dfogOuter = TRI_OUTER(span.fogStep, dfogdy);
               }
#endif
#ifdef INTERP_RGB
               if (smoothRGBA) {
#define TRI_COLOR(F, OUTER, C, DX, DY)					\
                  F = ChanToFixed(vLower->color[C]) + FIXED_HALF	\
                    + IROUND((DX) * adjx + (DY) * adjy);		\
                  OUTER = IROUND(TRI_OUTER(DX, DY));
                  TRI_COLOR(fr, fdrOuter, RCOMP, drdx, drdy)
                  TRI_COLOR(fg, fdgOuter, GCOMP, dgdx, dgdy)
                  TRI_COLOR(fb, fdbOuter, BCOMP, dbdx, dbdy)
#  ifdef INTERP_ALPHA
                  TRI_COLOR(fa, fdaOuter, ACOMP, dadx, dady)
#  endif
#undef TRI_COLOR
               }
               else {
                  fr = ChanToFixed(v2->color[RCOMP]) + smoothBias;
                  fg = ChanToFixed(v2->color[GCOMP]) + smoothBias;
                  fb = ChanToFixed(v2->color[BCOMP]) + smoothBias;
                  fdrOuter = fdgOuter = fdbOuter = 0;
#  ifdef INTERP_ALPHA
                  fa =  ChanToFixed(v2->color[ACOMP]) + smoothBias;
                  fdaOuter = 0;
#  endif
               }
#endif
#ifdef INTERP_FLOAT_RGBA
               if (ctx->Light.ShadeModel == GL_SMOOTH) {
                  fr = TRI_START(vLower->color[RCOMP], drdx, drdy);
                  fdrOuter = TRI_OUTER(drdx, drdy);
                  fg = TRI_START(vLower->color[GCOMP], dgdx, dgdy);
                  fdgOuter = TRI_OUTER(dgdx, dgdy);
                  fb = TRI_START(vLower->color[BCOMP], dbdx, dbdy);
                  fdbOuter = TRI_OUTER(dbdx, dbdy);
                  fa = TRI_START(vLower->color[ACOMP], dadx, dady);
                  fdaOuter = TRI_OUTER(dadx, dady);
               }
               else {
                  fr = v2->color[RCOMP];
                  fg = v2->color[GCOMP];
                  fb = v2->color[BCOMP];
                  fa = v2->color[ACOMP];
                  fdrOuter = fdgOuter = fdbOuter = fdaOuter = 0.0F;
               }
#endif
#ifdef INTERP_SPEC
               if (ctx->Light.ShadeModel == GL_SMOOTH) {
#define TRI_COLOR(F, OUTER, C, DX, DY)					\
                  F = ChanToFixed(vLower->specular[C]) + FIXED_HALF	\
                    + IROUND((DX) * adjx + (DY) * adjy);		\
                  OUTER = IROUND(TRI_OUTER(DX, DY));
                  TRI_COLOR(fsr, fdsrOuter, RCOMP, dsrdx, dsrdy)
                  TRI_COLOR(fsg, fdsgOuter, GCOMP, dsgdx, dsgdy)
                  TRI_COLOR(fsb, fdsbOuter, BCOMP, dsbdx, dsbdy)
#undef TRI_COLOR
               }
               else {
                  fsr = ChanToFixed(v2->specular[RCOMP]);
                  fsg = ChanToFixed(v2->specular[GCOMP]);
                  fsb = ChanToFixed(v2->specular[BCOMP]);
                  fdsrOuter = fdsgOuter = fdsbOuter = 0;
               }
#endif
#ifdef INTERP_FLOAT_SPEC
               if (ctx->Light.ShadeModel == GL_SMOOTH) {
                  fsr = TRI_START(vLower->specular[RCOMP], dsrdx, dsrdy);
                  fdsrOuter = TRI_OUTER(dsrdx, dsrdy);
                  fsg = TRI_START(vLower->specular[GCOMP], dsgdx, dsgdy);
                  fdsgOuter = TRI_OUTER(dsgdx, dsgdy);
                  fsb = TRI_START(vLower->specular[BCOMP], dsbdx, dsbdy);
                  fdsbOuter = TRI_OUTER(dsbdx, dsbdy);
               }
               else {
                  fsr = v2->specular[RCOMP];
                  fsg = v2->specular[GCOMP];
                  fsb = v2->specular[BCOMP];
                  fdsrOuter = fdsgOuter = fdsbOuter = 0.0F;
               }
#endif
#ifdef INTERP_INDEX
               if (ctx->Light.ShadeModel == GL_SMOOTH) {
                  fi = IntToFixed((GLint) vLower->index) + FIXED_HALF
                     + IROUND(didx * adjx + didy * adjy);
                  fdiOuter = IROUND(TRI_OUTER(didx, didy));
               }
               else {
                  fi = (GLfixed) (v2->index * FIXED_SCALE);
                  fdiOuter = 0;
               }
#endif
#ifdef INTERP_INT_TEX
               {
                  const GLfloat s0 = (vLower == vMin) ? sMin : sMid;
                  const GLfloat t0 = (vLower == vMin) ? tMin : tMid;
                  fs = IROUND(TRI_START(s0, dsdx, dsdy)) + FIXED_HALF;
                  fdsOuter = IROUND(TRI_OUTER(dsdx, dsdy));
                  ft = IROUND(TRI_START(t0, dtdx, dtdy)) + FIXED_HALF;
                  fdtOuter = IROUND(TRI_OUTER(dtdx, dtdy));
               }
#endif
#ifdef INTERP_TEX
               {
                  const GLfloat invW = vLower->win[3];
#define TRI_TEXCOORD(LEFT, OUTER, I, DY)				\
                  LEFT = TRI_START(vLower->texcoord[0][I] * invW,	\
                                   span.texStepX[0][I], DY);		\
                  OUTER = TRI_OUTER(span.texStepX[0][I], DY);
                  TRI_TEXCOORD(sLeft, dsOuter, 0, dsdy)
                  TRI_TEXCOORD(tLeft, dtOuter, 1, dtdy)
                  TRI_TEXCOORD(uLeft, duOuter, 2, dudy)
                  TRI_TEXCOORD(vLeft, dvOuter, 3, dvdy)
#undef TRI_TEXCOORD
               }
#endif
#ifdef INTERP_DUALTEX
               {
                  const GLfloat *dtLow = (vLower == vMin) ? dtMin : dtMid;
#define DT_LEFT(I)							\
                  dtLeft[I] = TRI_START(dtLow[I], dtdx[I], dtdy[I]);	\
                  dtSteps[0][I] = TRI_OUTER(dtdx[I], dtdy[I]);
                  DT_LEFT(0) DT_LEFT(1) DT_LEFT(2) DT_LEFT(3) DT_LEFT(4)
#undef DT_LEFT
               }
#endif
#ifdef INTERP_MULTITEX
               {
                  const GLfloat invW = vLower->win[3];
                  GLuint u;
                  for (u = 0; u < ctx->Const.MaxTextureUnits; u++) {
                     if (ctx->Texture.Unit[u]._ReallyEnabled) {
#define TRI_TEXCOORD(LEFT, OUTER, I, DY)				\
                        LEFT[u] = TRI_START(vLower->texcoord[u][I] * invW,\
                                            span.texStepX[u][I], DY[u]);\
                        OUTER[u] = TRI_OUTER(span.texStepX[u][I], DY[u]);
                        TRI_TEXCOORD(sLeft, dsOuter, 0, dsdy)
                        TRI_TEXCOORD(tLeft, dtOuter, 1, dtdy)
                        TRI_TEXCOORD(uLeft, duOuter, 2, dudy)
                        TRI_TEXCOORD(vLeft, dvOuter, 3, dvdy)
#undef TRI_TEXCOORD
                     }
                  }
               }
#endif
#undef TRI_START
#undef TRI_OUTER

            } /*if setupLeft*/


            if (setupRight && eRight->lines>0) {
               fxRightEdge = eRight->fsx - FIXED_EPSILON;
               fdxRightEdge = eRight->fdxdy;
            }

            if (lines==0) {
               continue;
            }


            /* Rasterize setup */
#ifdef PIXEL_ADDRESS
            dPRowInner = dPRowOuter + sizeof(PIXEL_TYPE);
#endif
#ifdef INTERP_Z
#  ifdef DEPTH_TYPE
            dZRowInner = dZRowOuter + sizeof(DEPTH_TYPE);
#  endif
            fdzInner = fdzOuter + span.zStep;
#endif
#ifdef INTERP_FOG
            dfogInner = dfogOuter + span.fogStep;
#endif
#if defined(INTERP_RGB) || defined(INTERP_FLOAT_RGBA)
            fdrInner = fdrOuter + span.redStep;
            fdgInner = fdgOuter + span.greenStep;
            fdbInner = fdbOuter + span.blueStep;
#endif
#if defined(INTERP_ALPHA) || defined(INTERP_FLOAT_RGBA)
            fdaInner = fdaOuter + span.alphaStep;
#endif
#if defined(INTERP_SPEC) || defined(INTERP_FLOAT_SPEC)
            fdsrInner = fdsrOuter + span.specRedStep;
            fdsgInner = fdsgOuter + span.specGreenStep;
            fdsbInner = fdsbOuter + span.specBlueStep;
#endif
#ifdef INTERP_INDEX
            fdiInner = fdiOuter + span.indexStep;
#endif
#ifdef INTERP_INT_TEX
            fdsInner = fdsOuter + span.intTexStep[0];
            fdtInner = fdtOuter + span.intTexStep[1];
#endif
#ifdef INTERP_TEX
            dsInner = dsOuter + span.texStepX[0][0];
            dtInner = dtOuter + span.texStepX[0][1];
            duInner = duOuter + span.texStepX[0][2];
            dvInner = dvOuter + span.texStepX[0][3];
#endif
#ifdef INTERP_DUALTEX
            dtSteps[1][0] = dtSteps[0][0] + dtdx[0];
            dtSteps[1][1] = dtSteps[0][1] + dtdx[1];
            dtSteps[1][2] = dtSteps[0][2] + dtdx[2];
            dtSteps[1][3] = dtSteps[0][3] + dtdx[3];
            dtSteps[1][4] = dtSteps[0][4] + dtdx[4];
#endif
#ifdef INTERP_MULTITEX
            {
               GLuint u;
               for (u = 0; u < ctx->Const.MaxTextureUnits; u++) {
                  if (ctx->Texture.Unit[u]._ReallyEnabled) {
                     dsInner[u] = dsOuter[u] + span.texStepX[u][0];
                     dtInner[u] = dtOuter[u] + span.texStepX[u][1];
                     duInner[u] = duOuter[u] + span.texStepX[u][2];
                     dvInner[u] = dvOuter[u] + span.texStepX[u][3];
                  }
               }
            }
#endif

            next_line: {
               /* initialize the span interpolants to the leftmost value */
               /* ff = fixed-pt fragment */
               const GLint left = FixedToInt(fxLeftEdge);
               const GLint right = FixedToInt(fxRightEdge);

               /* NOVA: nothing to do for an empty span, one in three on small
                * triangles
                */
               if (NOVA_LIKELY(left < right)) {
               span.x = left;
               span.end = right - left;

#ifdef INTERP_Z
               span.z = fz;
#endif
#ifdef INTERP_FOG
               span.fog = fogLeft;
#endif
#if defined(INTERP_RGB) || defined(INTERP_FLOAT_RGBA)
               span.red = fr;
               span.green = fg;
               span.blue = fb;
#endif
#if defined(INTERP_ALPHA) || defined(INTERP_FLOAT_RGBA)
               span.alpha = fa;
#endif
#if defined(INTERP_SPEC) || defined(INTERP_FLOAT_SPEC)
               span.specRed = fsr;
               span.specGreen = fsg;
               span.specBlue = fsb;
#endif
#ifdef INTERP_INDEX
               span.index = fi;
#endif
#ifdef INTERP_INT_TEX
               span.intTex[0] = fs;
               span.intTex[1] = ft;
#endif

#ifdef INTERP_TEX
               span.tex[0][0] = sLeft;
               span.tex[0][1] = tLeft;
               span.tex[0][2] = uLeft;
               span.tex[0][3] = vLeft;
#endif

#ifdef INTERP_MULTITEX
               {
                  GLuint u;
                  for (u = 0; u < ctx->Const.MaxTextureUnits; u++) {
                     if (ctx->Texture.Unit[u]._ReallyEnabled) {
                        span.tex[u][0] = sLeft[u];
                        span.tex[u][1] = tLeft[u];
                        span.tex[u][2] = uLeft[u];
                        span.tex[u][3] = vLeft[u];
                     }
                  }
               }
#endif

#ifdef INTERP_RGB
               {
                  /* need this to accomodate round-off errors */
                  const GLint len = right - left - 1;
                  GLfixed ffrend = span.red + len * span.redStep;
                  GLfixed ffgend = span.green + len * span.greenStep;
                  GLfixed ffbend = span.blue + len * span.blueStep;
                  if (NOVA_UNLIKELY(ffrend < 0)) {
                     span.red -= ffrend;
                     if (span.red < 0)
                        span.red = 0;
                  }
                  if (NOVA_UNLIKELY(ffgend < 0)) {
                     span.green -= ffgend;
                     if (span.green < 0)
                        span.green = 0;
                  }
                  if (NOVA_UNLIKELY(ffbend < 0)) {
                     span.blue -= ffbend;
                     if (span.blue < 0)
                        span.blue = 0;
                  }
               }
#endif
#ifdef INTERP_ALPHA
               {
                  const GLint len = right - left - 1;
                  GLfixed ffaend = span.alpha + len * span.alphaStep;
                  if (NOVA_UNLIKELY(ffaend < 0)) {
                     span.alpha -= ffaend;
                     if (span.alpha < 0)
                        span.alpha = 0;
                  }
               }
#endif
#ifdef INTERP_SPEC
               {
                  /* need this to accomodate round-off errors */
                  const GLint len = right - left - 1;
                  GLfixed ffsrend = span.specRed + len * span.specRedStep;
                  GLfixed ffsgend = span.specGreen + len * span.specGreenStep;
                  GLfixed ffsbend = span.specBlue + len * span.specBlueStep;
                  if (NOVA_UNLIKELY(ffsrend < 0)) {
                     span.specRed -= ffsrend;
                     if (span.specRed < 0)
                        span.specRed = 0;
                  }
                  if (NOVA_UNLIKELY(ffsgend < 0)) {
                     span.specGreen -= ffsgend;
                     if (span.specGreen < 0)
                        span.specGreen = 0;
                  }
                  if (NOVA_UNLIKELY(ffsbend < 0)) {
                     span.specBlue -= ffsbend;
                     if (span.specBlue < 0)
                        span.specBlue = 0;
                  }
               }
#endif
#ifdef INTERP_INDEX
               if (span.index < 0)  span.index = 0;
#endif

               /* This is where we actually generate fragments */
               RENDER_SPAN( span );
               }

               /*
                * Advance to the next scan line.  Compute the
                * new edge coordinates, and adjust the
                * pixel-center x coordinate so that it stays
                * on or inside the major edge.
                */
               (span.y)++;
               lines--;

               fxLeftEdge += fdxLeftEdge;
               fxRightEdge += fdxRightEdge;


               fError += fdError;
#ifndef TRI_STEP_BRANCH
               {
                  /* NOVA: whether the step is the outer or the inner one, which
                   * is one more pixel across, changes from line to line.  No
                   * branch prediction gets that right, so it is a mask: -1 for
                   * the inner step.
                   */
                  const GLint in = fError >> 31;
                  fError -= FIXED_ONE & ~in;
#ifdef PIXEL_ADDRESS
                  pRow = (PIXEL_TYPE *) ((GLubyte *) pRow + dPRowOuter
                                         + (in & (GLint) sizeof(PIXEL_TYPE)));
#endif
#ifdef INTERP_Z
#  ifdef DEPTH_TYPE
                  zRow = (DEPTH_TYPE *) ((GLubyte *) zRow + dZRowOuter
                                         + (in & (GLint) sizeof(DEPTH_TYPE)));
#  endif
                  fz += fdzOuter + (in & span.zStep);
#endif
#ifdef INTERP_FOG
                  if (NOVA_UNLIKELY(fogOn))
                     fogLeft += in ? dfogInner : dfogOuter;
#endif
#ifdef INTERP_RGB
                  fr += fdrOuter + (in & span.redStep);
                  fg += fdgOuter + (in & span.greenStep);
                  fb += fdbOuter + (in & span.blueStep);
#endif
#ifdef INTERP_ALPHA
                  fa += fdaOuter + (in & span.alphaStep);
#endif
#ifdef INTERP_INT_TEX
                  fs += fdsOuter + (in & span.intTexStep[0]);
                  ft += fdtOuter + (in & span.intTexStep[1]);
#endif
#ifdef INTERP_DUALTEX
                  {
                     const GLfloat *dtStep = dtSteps[-in];
                     dtLeft[0] += dtStep[0];
                     dtLeft[1] += dtStep[1];
                     dtLeft[2] += dtStep[2];
                     dtLeft[3] += dtStep[3];
                     dtLeft[4] += dtStep[4];
                  }
#endif
               }
#else
               if (fError >= 0) {
                  fError -= FIXED_ONE;
#ifdef PIXEL_ADDRESS
                  pRow = (PIXEL_TYPE *) ((GLubyte *) pRow + dPRowOuter);
#endif
#ifdef INTERP_Z
#  ifdef DEPTH_TYPE
                  zRow = (DEPTH_TYPE *) ((GLubyte *) zRow + dZRowOuter);
#  endif
                  fz += fdzOuter;
#endif
#ifdef INTERP_FOG
                  if (NOVA_UNLIKELY(fogOn))
                     fogLeft += dfogOuter;
#endif
#if defined(INTERP_RGB) || defined(INTERP_FLOAT_RGBA)
                  fr += fdrOuter;
                  fg += fdgOuter;
                  fb += fdbOuter;
#endif
#if defined(INTERP_ALPHA) || defined(INTERP_FLOAT_RGBA)
                  fa += fdaOuter;
#endif
#if defined(INTERP_SPEC) || defined(INTERP_FLOAT_SPEC)
                  fsr += fdsrOuter;
                  fsg += fdsgOuter;
                  fsb += fdsbOuter;
#endif
#ifdef INTERP_INDEX
                  fi += fdiOuter;
#endif
#ifdef INTERP_INT_TEX
                  fs += fdsOuter;
                  ft += fdtOuter;
#endif
#ifdef INTERP_TEX
                  sLeft += dsOuter;
                  tLeft += dtOuter;
                  uLeft += duOuter;
                  vLeft += dvOuter;
#endif
#ifdef INTERP_MULTITEX
                  {
                     GLuint u;
                     for (u = 0; u < ctx->Const.MaxTextureUnits; u++) {
                        if (ctx->Texture.Unit[u]._ReallyEnabled) {
                           sLeft[u] += dsOuter[u];
                           tLeft[u] += dtOuter[u];
                           uLeft[u] += duOuter[u];
                           vLeft[u] += dvOuter[u];
                        }
                     }
                  }
#endif
               }
               else {
#ifdef PIXEL_ADDRESS
                  pRow = (PIXEL_TYPE *) ((GLubyte *) pRow + dPRowInner);
#endif
#ifdef INTERP_Z
#  ifdef DEPTH_TYPE
                  zRow = (DEPTH_TYPE *) ((GLubyte *) zRow + dZRowInner);
#  endif
                  fz += fdzInner;
#endif
#ifdef INTERP_FOG
                  if (NOVA_UNLIKELY(fogOn))
                     fogLeft += dfogInner;
#endif
#if defined(INTERP_RGB) || defined(INTERP_FLOAT_RGBA)
                  fr += fdrInner;
                  fg += fdgInner;
                  fb += fdbInner;
#endif
#if defined(INTERP_ALPHA) || defined(INTERP_FLOAT_RGBA)
                  fa += fdaInner;
#endif
#if defined(INTERP_SPEC) || defined(INTERP_FLOAT_SPEC)
                  fsr += fdsrInner;
                  fsg += fdsgInner;
                  fsb += fdsbInner;
#endif
#ifdef INTERP_INDEX
                  fi += fdiInner;
#endif
#ifdef INTERP_INT_TEX
                  fs += fdsInner;
                  ft += fdtInner;
#endif
#ifdef INTERP_TEX
                  sLeft += dsInner;
                  tLeft += dtInner;
                  uLeft += duInner;
                  vLeft += dvInner;
#endif
#ifdef INTERP_MULTITEX
                  {
                     GLuint u;
                     for (u = 0; u < ctx->Const.MaxTextureUnits; u++) {
                        if (ctx->Texture.Unit[u]._ReallyEnabled) {
                           sLeft[u] += dsInner[u];
                           tLeft[u] += dtInner[u];
                           uLeft[u] += duInner[u];
                           vLeft[u] += dvInner[u];
                        }
                     }
                  }
#endif
               }
#endif
               if (NOVA_UNLIKELY(lines <= 0))
                  goto lines_done;
               NOVA_LOOP_TO(next_line)
            }
            lines_done: ;

         } /* for subTriangle */

      }
#ifdef CLEANUP_CODE
      CLEANUP_CODE
#endif
   }
}

#undef SETUP_CODE
#undef GRADIENT_CODE
#undef CLEANUP_CODE
#undef RENDER_SPAN

#undef PIXEL_TYPE
#undef BYTES_PER_ROW
#undef PIXEL_ADDRESS
#undef DEPTH_TYPE

#undef INTERP_Z
#undef INTERP_FOG
#undef INTERP_RGB
#undef INTERP_ALPHA
#undef INTERP_SPEC
#undef INTERP_INDEX
#undef INTERP_INT_TEX
#undef INTERP_TEX
#undef INTERP_MULTITEX
#undef INTERP_DUALTEX
#undef TRI_STEP_BRANCH
#undef INTERP_FLOAT_RGBA
#undef INTERP_FLOAT_SPEC

#undef TRIANGLE_SETUP

#undef S_SCALE
#undef T_SCALE

#undef FixedToDepth

#undef DO_OCCLUSION_TEST
