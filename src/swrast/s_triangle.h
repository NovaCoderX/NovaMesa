/* $Id: s_triangle.h,v 1.7 2001/03/12 00:48:42 gareth Exp $ */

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





#ifndef S_TRIANGLES_H
#define S_TRIANGLES_H


#include "mtypes.h"
#include "mmath.h"
#include "swrast.h"


GLboolean _mesa_cull_triangle( GLcontext *ctx,
			    const SWvertex *v0,
			    const SWvertex *v1,
			    const SWvertex *v2);


/*
 * NOVA: what every triangle function needs to know about its triangle, worked
 * out by _swrast_setup_triangle().  Window coordinates are fixed point, rounded
 * to 1/16 pixel.
 */
typedef struct {
   GLfixed fdxdy;       /* dx/dy */
   GLfixed fsx;         /* x on the first scanline */
   GLfixed fsy;         /* the first scanline */
   GLfixed adjy;        /* how far that is above the lower end */
   GLfixed fx0;         /* x of the lower end */
   GLint lines;         /* number of scanlines; only this one is set if none */
} nova_edge;

typedef struct {
   const SWvertex *vMin, *vMid, *vMax;   /* Y(vMin) <= Y(vMid) <= Y(vMax) */
   GLfixed xMin, xMid, xMax;             /* their x, */
   GLfixed height;                       /* and Y(vMax) - Y(vMin) */
   nova_edge eMaj, eTop, eBot;           /* min-max, mid-max, min-mid */
   /* The plane equations.  With dMaj the difference of a value between vMax and
    * vMin, dBot between vMid and vMin, its change per pixel is
    *    d/dx = dMaj * a - dBot * b
    *    d/dy = dBot * c - dMaj * d
    */
   GLfloat a, b, c, d;
   GLfloat area;        /* twice the area in (1/2048 pixel)^2, signed */
   GLint scan_from_left_to_right;
   /* depth, fixed point; the steps with 4 bits more (depth buffers <= 16 bits) */
   GLint izMin, izMid, izdx, izdy;
} nova_tri;

/* floor(g * a / 2^FIXED_SHIFT) modulo 2^32, a being fixed point pixels */
static INLINE GLint nova_mul_fixed(GLint g, GLfixed a)
{
   const GLint ai = a >> FIXED_SHIFT, af = a & FIXED_FRAC_MASK;
   return (GLint) ((GLuint) g * (GLuint) ai
                   + (GLuint) ((g >> FIXED_SHIFT) * af)
                   + (GLuint) (((g & FIXED_FRAC_MASK) * af) >> FIXED_SHIFT));
}

/* outer step of a value: one line up and "x" pixels across, may wrap */
#define NOVA_OUTER(DY, X, DX)  \
   ((GLint) ((GLuint) (DY) + (GLuint) (X) * (GLuint) (DX)))

#define NOVA_DDX(T, DMAJ, DBOT)  ((DMAJ) * (T)->a - (DBOT) * (T)->b)
#define NOVA_DDY(T, DMAJ, DBOT)  ((DBOT) * (T)->c - (DMAJ) * (T)->d)

GLboolean
_swrast_setup_triangle( const GLcontext *ctx, const SWvertex *v0,
                        const SWvertex *v1, const SWvertex *v2,
                        nova_tri *t, GLboolean depth );


void
_swrast_choose_triangle( GLcontext *ctx );

void
_swrast_add_spec_terms_triangle( GLcontext *ctx,
				 const SWvertex *v0,
				 const SWvertex *v1,
				 const SWvertex *v2 );


#endif
