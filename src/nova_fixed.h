/*
 * NOVA: integer arithmetic for the rasteriser's set-up.
 *
 * In a software float build every float operation is a function call, some 50
 * to 100 instructions and two trips through Emu68's dispatcher (CLAUDE.md,
 * "What a float operation costs"), and triangles need a few hundred of them.
 * These replace them with 10 to 30 instructions in line.  Nothing here uses a
 * 64-bit multiply or divide, which a 68060 leaves to software.
 *
 * test/hostbench/fixtest.c checks them against doubles.
 */
#ifndef NOVA_FIXED_H
#define NOVA_FIXED_H

#include "mmath.h"

#if FIXED_SHIFT != 11
#error "nova_fixed.h is written for FIXED_SHIFT 11"
#endif

#ifdef __GNUC__
#define NOVA_CLZ(x)  __builtin_clz(x)           /* x is not 0; bfffo */
#else
static INLINE int nova_clz(unsigned int x)
{
   int n = 0;
   while (!(x & 0x80000000)) { x <<= 1; n++; }
   return n;
}
#define NOVA_CLZ(x)  nova_clz(x)
#endif

/* (a * b) >> 32, or up to 2 less */
static INLINE int nova_mulhi(int a, int b)
{
   const int ah = a >> 16, bh = b >> 16;
   const int al = a & 0xffff, bl = b & 0xffff;
   return ah * bh + ((ah * bl) >> 16) + ((al * bh) >> 16);
}

/*
 * 2^61 / n for n from 2^30 to 2^31 - 1, so about 2^30 to 2^31 - 1 itself, good
 * to about 28 bits.  A 16-bit estimate from one divide and a Newton step.
 */
static INLINE int nova_recip(int n)
{
   /* 2^47 / n, 16 to 17 bits, never too large by more than its last bit */
   const int r = (int) (0xffffffffu / ((unsigned int) n >> 15) >> 1) << 14;
   /* r is now half of 2^61 / n; the error of it times 2^29 */
   const int e = (1 << 28) - nova_mulhi(n, r);
   int h = r + nova_mulhi(r, e << 4);
   h -= h >> 30;                                /* 2^31 itself does not fit */
   return h << 1;
}

/* v / 2^s, rounded, or v * 2^-s, or 0 if that does not fit */
static INLINE int nova_shift(int v, int s)
{
   if (NOVA_RARELY(s <= 0)) {
      const int a = v < 0 ? ~v : v;
      s = -s;
      if (s > 30 || (a >> (30 - s)) != 0)
         return 0;
      return v << s;
   }
   if (NOVA_RARELY(s > 31))
      return 0;
   return ((v >> (s - 1)) + 1) >> 1;
}

/* floor(g * a / 2^FIXED_SHIFT) modulo 2^32, a being fixed point pixels */
static INLINE int nova_mul_fixed(int g, int a)
{
   const int ai = a >> 11, af = a & 2047;
   return (int) ((unsigned int) g * (unsigned int) ai
                 + (unsigned int) ((g >> 11) * af)
                 + (unsigned int) (((g & 2047) * af) >> 11));
}

/* a * b * 2^scale for two floats, rounded down, if it is below 2^30 */
static INLINE int nova_product(float a, float b, int scale)
{
   fi_type ua, ub;
   int s, sh, p;
   ua.f = a;
   ub.f = b;
   s = (ua.i ^ ub.i) >> 31;
   sh = 282 - scale - ((ua.i >> 23) & 255) - ((ub.i >> 23) & 255);
   if (NOVA_RARELY((unsigned int) sh > 31))
      return 0;                                 /* (sh < 0: too large) */
   p = nova_mulhi((int) (((unsigned int) ua.i & 0x007fffff) | 0x00800000) << 7,
                  (int) (((unsigned int) ub.i & 0x007fffff) | 0x00800000) << 7);
   p >>= sh;
   return (p ^ s) - s;
}

/* exponent of a float, unbiased: |f| < 2^(result + 1); -127 for zero */
#define NOVA_EXPONENT(BITS)  ((((BITS) >> 23) & 255) - 127)


/*
 * The plane equations of one triangle.
 *
 * For a quantity whose value at the bottom, middle and top vertex differ by
 * dBot (middle - bottom) and dMaj (top - bottom), its change per pixel is
 *
 *    d/dx = dMaj * a - dBot * b       a = eBot.dy / area,  b = eMaj.dy / area
 *    d/dy = dBot * c - dMaj * d       c = eMaj.dx / area,  d = eBot.dx / area
 *
 * a to d are kept as integers below 2^28, times 2^k.
 */
typedef struct {
   int a, b, c, d;
   int k;
} nova_plane;

/*
 * Edge deltas in 1/16 pixels, |delta| < 2^(15 + extra), area their cross
 * product after >> extra (below 2^31, not 0).
 */
static INLINE void
nova_plane_setup(nova_plane *p, int majdx, int majdy, int botdx, int botdy,
                 int area, int extra)
{
   const int s = area >> 31;
   const unsigned int ua = (unsigned int) ((area ^ s) - s);
   int n = NOVA_CLZ(ua) - 1;                    /* ua < 2^31 */
   const int r = nova_recip((int) (ua << n)) >> 1;   /* 2^(60 - n) / ua */
   unsigned int m = (majdx ^ (majdx >> 31)) | (majdy ^ (majdy >> 31))
                  | (botdx ^ (botdx >> 31)) | (botdy ^ (botdy >> 31)) | 1;
   const int sn = NOVA_CLZ(m) - 2;              /* delta << sn < 2^30 */
   /* delta / 16 / (area / 256) = delta * 16 / area, each short of its true
    * size by 2^extra and area by 2^(2 * extra)
    */
   const int rs = (r ^ s) - s;
   p->a = nova_mulhi(botdy << sn, rs);
   p->b = nova_mulhi(majdy << sn, rs);
   p->c = nova_mulhi(majdx << sn, rs);
   p->d = nova_mulhi(botdx << sn, rs);
   p->k = 60 - n + sn - 36 + 2 * extra;
}

/* The gradients of a quantity given as integers, in its own unit / 2^more.
 * One that is too large is 0: a sliver, of which hardly a pixel shows.
 */
static INLINE void
nova_gradient(const nova_plane *p, int dMaj, int dBot, int more,
              int *dx, int *dy)
{
   const unsigned int m = (dMaj ^ (dMaj >> 31)) | (dBot ^ (dBot >> 31)) | 1;
   const int kn = NOVA_CLZ(m) - 2;              /* |d| << kn < 2^30 */
   const int s = p->k + kn - 32 - more;
   int gx, gy;
   if (NOVA_RARELY(kn < 0)) {
      *dx = *dy = 0;
      return;
   }
   dMaj <<= kn;
   dBot <<= kn;
   gx = nova_mulhi(dMaj, p->a) - nova_mulhi(dBot, p->b);
   gy = nova_mulhi(dBot, p->c) - nova_mulhi(dMaj, p->d);
   *dx = nova_shift(gx, s);
   *dy = nova_shift(gy, s);
}

/* (d * c) >> 8 exactly, |d| < 2^9 and |c| < 2^29 */
static INLINE int nova_mul8(int d, int c)
{
   return d * (c >> 8) + ((d * (c & 255)) >> 8);
}

/* The same for a colour channel, |d| <= 255, in fixed point */
static INLINE void
nova_gradient8(const nova_plane *p, int dMaj, int dBot, int *dx, int *dy)
{
   const int s = p->k - 8 - 11;
   *dx = nova_shift(nova_mul8(dMaj, p->a) - nova_mul8(dBot, p->b), s);
   *dy = nova_shift(nova_mul8(dBot, p->c) - nova_mul8(dMaj, p->d), s);
}

/*
 * An edge of dx by dy (dy > 0) in 1/16 pixels whose first scanline is adjy
 * (fixed point, below a pixel) above its lower end: its slope in fixed point,
 * rounded, and how far across it is there, rounded towards zero.
 */
static INLINE void
nova_edge(int dx, int dy, int adjy, int *slope, int *across)
{
   const int s = dx >> 31;
   int n = (dx ^ s) - s;
   while (NOVA_RARELY(n >= (1 << 19))) {        /* 32768 pixels */
      n >>= 1;
      dy = (dy >> 1) | 1;
   }
   *slope = ((((n << 11) + (dy >> 1)) / dy) ^ s) - s;
   *across = (((n * adjy) / dy) ^ s) - s;
}

/* outer step of a value: one line up and "x" pixels across, may wrap */
#define NOVA_OUTER(DY, X, DX)  \
   ((int) ((unsigned int) (DY) + (unsigned int) (X) * (unsigned int) (DX)))


/*
 * Floats taken apart, for sums of products and quotients that come back as
 * floats: m * 2^e, with 2^30 <= |m| < 2^31, or m = 0.  Results are good to the
 * last bit or so of a float, better than one operation after the other where
 * terms cancel, but not the same bits.
 */
typedef struct {
   int m, e;
} nova_num;

static INLINE nova_num nova_unpack(float f)
{
   fi_type u;
   nova_num r;
   int s;
   u.f = f;
   s = u.i >> 31;
   r.e = ((u.i >> 23) & 255) - 157;
   r.m = ((int) (((unsigned int) u.i & 0x007fffff) | 0x00800000) << 7);
   if (NOVA_RARELY(r.e == -157)) {              /* zero, or as good as */
      r.m = 0;
      r.e = -1000;
   }
   r.m = (r.m ^ s) - s;
   return r;
}

/* v * 2^e as a float, rounded */
static INLINE float nova_pack(int v, int e)
{
   fi_type u;
   const int s = v >> 31;
   unsigned int a = (unsigned int) ((v ^ s) - s);
   int lz;
   if (NOVA_RARELY(a == 0))
      return 0.0F;
   lz = NOVA_CLZ(a);
   a <<= lz;
   e += 157 - lz;                               /* biased exponent, less 1 */
   if (NOVA_RARELY((unsigned int) e >= 254)) {
      u.i = (e < 0) ? 0 : 0x7f800000;
      u.i |= s & (int) 0x80000000;
      return u.f;
   }
   u.i = (e << 23) + (int) ((a >> 8) + ((a >> 7) & 1));
   u.i |= s & (int) 0x80000000;
   return u.f;
}

#define NOVA_NUM_MAX(M, V)  { const int d_ = (M) - (V); (M) -= d_ & (d_ >> 31); }

/* p / 2^(e - pe + 1) rounded, for e >= pe.  |p| < 2^30, so four of them fit.
 *
 * The rounding is not for show.  What comes out of these sums is good to 28
 * bits of the largest term with it, so a result that is a round number, as
 * the window coordinates of 2D drawing are, is that number once nova_pack()
 * has taken it to 24 bits.  Always a little too small, 100 would become
 * 99.99999, and lines and points cut that to 99.
 */
static INLINE int nova_align(int p, int pe, int e)
{
   int s = e - pe + 1 - 30;
   s = 30 + (s & (s >> 31));
   return (p + (1 << (s - 1))) >> s;
}

/* nova_mulhi() is 0 to 2 too small: make that 1 either way */
#define NOVA_MULHI_MID(A, B)  (nova_mulhi(A, B) + 1)

/* a * x + d */
static INLINE float nova_madd(nova_num a, nova_num x, nova_num d)
{
   const int p = NOVA_MULHI_MID(a.m, x.m), pe = a.e + x.e + 32;
   int e = d.e + 1;
   NOVA_NUM_MAX(e, pe)
   return nova_pack(nova_align(p, pe, e) + nova_align(d.m >> 1, d.e + 1, e), e + 1);
}

/* a * x + b * y + d */
static INLINE float nova_madd2(nova_num a, nova_num x, nova_num b, nova_num y,
                               nova_num d)
{
   const int p = NOVA_MULHI_MID(a.m, x.m), pe = a.e + x.e + 32;
   const int q = NOVA_MULHI_MID(b.m, y.m), qe = b.e + y.e + 32;
   int e = d.e + 1;
   NOVA_NUM_MAX(e, pe)
   NOVA_NUM_MAX(e, qe)
   return nova_pack(nova_align(p, pe, e) + nova_align(q, qe, e)
                    + nova_align(d.m >> 1, d.e + 1, e), e + 1);
}

/* a * x + b * y + c * z + d */
static INLINE float nova_madd3(nova_num a, nova_num x, nova_num b, nova_num y,
                               nova_num c, nova_num z, nova_num d)
{
   const int p = NOVA_MULHI_MID(a.m, x.m), pe = a.e + x.e + 32;
   const int q = NOVA_MULHI_MID(b.m, y.m), qe = b.e + y.e + 32;
   const int r = NOVA_MULHI_MID(c.m, z.m), re = c.e + z.e + 32;
   int e = d.e + 1;
   NOVA_NUM_MAX(e, pe)
   NOVA_NUM_MAX(e, qe)
   NOVA_NUM_MAX(e, re)
   return nova_pack(nova_align(p, pe, e) + nova_align(q, qe, e)
                    + nova_align(r, re, e)
                    + nova_align(d.m >> 1, d.e + 1, e), e + 1);
}

/* x / w, y / w, z / w and 1 / w, for w > 0 */
static INLINE void nova_project(float out[4], float x, float y, float z, float w)
{
   const nova_num nw = nova_unpack(w);
   const int r = nova_recip(nw.m ? nw.m : 1 << 30);     /* 2^61 / nw.m */
   const nova_num nx = nova_unpack(x), ny = nova_unpack(y), nz = nova_unpack(z);
   const int e = -nw.e - 61;
   out[0] = nova_pack(NOVA_MULHI_MID(nx.m, r), nx.e + e + 32);
   out[1] = nova_pack(NOVA_MULHI_MID(ny.m, r), ny.e + e + 32);
   out[2] = nova_pack(NOVA_MULHI_MID(nz.m, r), nz.e + e + 32);
   out[3] = nova_pack(r, e);
}

/* the bits of a float as an int that compares as the float does */
static INLINE int nova_order(float f)
{
   fi_type u;
   int s;
   u.f = f;
   s = u.i >> 31;
   return ((u.i & 0x7fffffff) ^ s) - s;
}

/*
 * The pixel a window coordinate is in, for lines and points.  Rounded to
 * 1/2048 pixel first, as triangles do: applications that draw in 2D give
 * whole numbers, which after three matrices are 99.99999 as often as not, and
 * just cutting that puts the line a pixel off.
 */
#define NOVA_PIXEL(W)  (nova_round_scaled(W, 11) >> 11)

/* negative if the float is an infinity or a NaN; meant to be ORed together */
#define NOVA_NOT_FINITE(F)  \
   ((int) ((((const fi_type *) &(F))->i & 0x7fffffffu) + 0x00800000u))

#endif
