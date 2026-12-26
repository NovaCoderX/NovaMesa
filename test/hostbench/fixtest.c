/*
 * fixtest: src/nova_fixed.h and the conversions in src/mmath.h against doubles.
 *
 *   gcc -O2 -w -include stub/libraries/Picasso96.h -Istub -I../../src -o out/fixtest fixtest.c -lm && out/fixtest
 */
#include <stdio.h>
#include <stdlib.h>
#include <math.h>
#define NOVA_SOFT_FLOAT 1
#include "glheader.h"
#include "nova_fixed.h"

static unsigned long long seed = 88172645463325252ull;
static unsigned long long rnd(void) { seed ^= seed << 13; seed ^= seed >> 7; seed ^= seed << 17; return seed; }
static int bad;
static void worst(const char *what, double got, double limit)
{
   printf("%-44s worst %-12.4g allowed %.4g%s\n", what, got, limit, got > limit ? "   WRONG" : "");
   if (got > limit) bad = 1;
}
static float rf(int lo, int hi) { fi_type u; u.i = (int) ((rnd() & 0x807fffff) | ((unsigned) (127 + lo + (int) (rnd() % (hi - lo + 1))) << 23)); return u.f; }

int main(void)
{
   const int N = 3000000;
   double w, v; int i;

   for (w = 0, i = 0; i < N; i++) { int a = (int) rnd(), b = (int) rnd(); if (i & 1) a >>= rnd() & 31; if (i & 2) b >>= rnd() & 31;
      v = floor((double) ((long long) a * b) / 4294967296.0) - nova_mulhi(a, b); if (v < 0) v = 1e9; if (v > w) w = v; }
   worst("mulhi, too small by", w, 2);
   for (w = 0, i = 0; i < N; i++) { int n = 0x40000000 | (int) (rnd() & 0x3fffffff); if (i < 100000) n = 0x40000000 + i; else if (i < 200000) n = 0x7fffffff - (i - 100000);
      { double t = 2305843009213693952.0 / n; int r = nova_recip(n); if (r <= 0) v = 1; else v = fabs((unsigned) r - t) / t; if (v > w) w = v; } }
   worst("recip, relative error * 2^26", w * 67108864.0, 1);
   for (w = 0, i = 0; i < N; i++) { int g = (int) rnd() >> (rnd() & 15), a = (int) (rnd() & 0x3fffff) - 0x200000; if (g > 0x3ffff || g < -0x3ffff) a &= 2047;
      { long long t = ((long long) g * a) >> 11; v = (unsigned) t != (unsigned) nova_mul_fixed(g, a); if (v > w) w = v; } }
   worst("mul_fixed, not exact", w, 0);
   for (w = 0, i = 0; i < N; i++) { float a = rf(-12, 12), b = rf(-12, 3); int sc = 28 - 2 - (ilogbf(a) + ilogbf(b)); 
      v = fabs((double) a * b * ldexp(1, sc) - nova_product(a, b, sc)); if (v > w) w = v; }
   worst("product, units of 2^-28", w, 4);
   for (w = 0, i = 0; i < N; i++) { float a = rf(-14, 17); int sc = rnd() % 12; double t = (double) a * (1 << sc); long long r = (long long) floor(fabs(t) + 0.5); if (t < 0) r = -r;
      v = llabs(r - nova_round_scaled(a, sc)); if (v > w) w = v; v = fabs(floor(t) - nova_floor_fixed(a, sc)); if (v > w) w = v; }
   worst("round_scaled and floor_fixed, not exact", w, 0);

   /* sums of products, against the largest term: a float has 2^-24 */
   for (w = 0, i = 0; i < N; i++) { float a[7]; int j; double t, big; for (j = 0; j < 7; j++) a[j] = (rnd() & 15) ? rf(-12, 12) : 0.0f;
      t = (double) a[0] * a[1] + (double) a[2] * a[3] + (double) a[4] * a[5] + a[6];
      big = fabs((double) a[0] * a[1]); if (fabs((double) a[2] * a[3]) > big) big = fabs((double) a[2] * a[3]); if (fabs((double) a[4] * a[5]) > big) big = fabs((double) a[4] * a[5]); if (fabs(a[6]) > big) big = fabs(a[6]);
      v = fabs(nova_madd3(nova_unpack(a[0]), nova_unpack(a[1]), nova_unpack(a[2]), nova_unpack(a[3]), nova_unpack(a[4]), nova_unpack(a[5]), nova_unpack(a[6])) - t); if (big > 0) v /= big; if (v > w) w = v; }
   worst("madd3, of its largest term * 2^24", w * 16777216.0, 1.5);
   for (w = 0, i = 0; i < N; i++) { float a[4], o[4]; int j; a[3] = fabsf(rf(-10, 14)); if (i < 1000) a[3] = ldexpf(1, i % 20 - 5); for (j = 0; j < 3; j++) a[j] = (rnd() & 15) ? rf(-20, 14) : 0.0f; nova_project(o, a[0], a[1], a[2], a[3]);
      for (j = 0; j < 4; j++) { double t = (j < 3 ? (double) a[j] : 1.0) / a[3]; v = t ? fabs(o[j] - t) / fabs(t) : fabs(o[j]); if (v > w) w = v; } }
   worst("project, relative error * 2^24", w * 16777216.0, 1.5);
   /* 2D: whole and half pixels through an orthographic projection must arrive exactly */
   for (w = 0, i = 0; i < N; i++) { const int size = 2 + rnd() % 1500; const float x = (rnd() % (2 * size + 1)) * 0.5f; float o[4], clip, win;
      clip = nova_madd3(nova_unpack(2.0f / size), nova_unpack(x), nova_unpack(0.0f), nova_unpack(7.0f), nova_unpack(0.0f), nova_unpack(0.0f), nova_unpack(-1.0f));
      nova_project(o, clip, clip, 0.0f, 1.0f); win = nova_madd(nova_unpack(size * 0.5f), nova_unpack(o[0]), nova_unpack(size * 0.5f));
      v = fabs(win - x) * 65536; if (v > w) w = v; }
   worst("2D position, 1/65536 pixels", w, 12);
   for (w = 0, i = 0; i < N; i++) { float a = (rnd() & 7) ? rf(-14, 0) : rf(-60, 10); union { float r; unsigned i; } u; int want; if (i < 256) a = i / 255.0f; u.r = a;
      want = (u.i >= IEEE_0996) ? ((int) u.i < 0 ? 0 : 255) : (u.r = u.r * (255.0F / 256.0F) + 32768.0F, (int) (u.i & 255)); v = abs(want - nova_float_to_ubyte(a)); if (v > w) w = v; }
   worst("float to ubyte, against the float version", w, 0);
   for (w = 0, i = 0; i < N; i++) { float a = rf(-3, 3), b = (i & 1) ? rf(-3, 3) : (i & 2) ? -a : a; if (i < 64) { a = (i & 1) ? 0.0f : -0.0f; if (i & 2) b = (i & 4) ? 0.0f : -0.0f; }
      v = ((a > b) - (a < b)) != ((nova_order(a) > nova_order(b)) - (nova_order(a) < nova_order(b))) || nova_order(-a) != -nova_order(a); if (v > w) w = v; }
   worst("order, not as the floats", w, 0);

   /* gradients: random triangles on the 1/16 pixel grid, a quantity known at
    * the vertices; the error is what it adds up to across the triangle, as a
    * share of the quantity's range
    */
   {
      double wc = 0, ws = 0, fc = 0, fs = 0; int n = 0;   /* f: what floats give, as s_tritemp.h had it */
      for (i = 0; i < N; i++) {
         const int size = 1 << (4 + rnd() % 10);
         const int x0 = 0, y0 = 0, x1 = (int) (rnd() % (2 * size)) - size, y1 = 1 + rnd() % size,
                   x2 = (int) (rnd() % (2 * size)) - size, y2 = rnd() % (y1 + 1);
         const long long area = (long long) x1 * y2 - (long long) x2 * y1;
         const double A = area / 256.0;
         const int ext = (abs(x1) > abs(x2) ? abs(x1) : abs(x2)) / 16 + 1, tall = y1 / 16 + 1;
         nova_plane p; int dx, dy;
         if (llabs(area) < 16 * (size >> 4)) continue;     /* thinner than about 1/16 pixel */
         n++;
         nova_plane_setup(&p, x1, y1, x2, y2, (int) area, 0);
         {
            const int bits = 6 + rnd() % 24, dM = (int) (rnd() % (2u << bits)) - (1 << bits), dB = (int) (rnd() % (2u << bits)) - (1 << bits);
            const double range = fabs(dM) > fabs(dB) ? fabs(dM) + 1 : fabs(dB) + 1;
            const double gx = (dM * (y2 / 16.0) - (y1 / 16.0) * dB) / A, gy = ((x1 / 16.0) * dB - dM * (x2 / 16.0)) / A;
            if (fabs(gx) > 1e9 || fabs(gy) > 1e9) continue;
            nova_gradient(&p, dM, dB, 0, &dx, &dy);
            /* half a unit a pixel is the rounding; the rest is precision */
            v = ((fabs(gx - dx) - 0.51) * ext + (fabs(gy - dy) - 0.51) * tall) / range; if (v > ws) ws = v;
            {
               volatile float ooa = 1.0f / (float) A, M = dM, B = dB, X1 = x1 / 16.0f, Y1 = y1 / 16.0f, X2 = x2 / 16.0f, Y2 = y2 / 16.0f, t1, t2;
               t1 = M * Y2; t2 = Y1 * B; t1 = t1 - t2; t1 = ooa * t1; v = fabs(gx - t1) * ext;
               t1 = X1 * B; t2 = M * X2; t1 = t1 - t2; t1 = ooa * t1; v = (v + fabs(gy - t1) * tall) / range; if (v > fs) fs = v;
            }
         }
         {
            const int dM = (int) (rnd() % 511) - 255, dB = (int) (rnd() % 511) - 255;
            const double gx = (dM * (y2 / 16.0) - (y1 / 16.0) * dB) / A * 2048, gy = ((x1 / 16.0) * dB - dM * (x2 / 16.0)) / A * 2048;
            if (fabs(gx) > 1e9 || fabs(gy) > 1e9) continue;
            nova_gradient8(&p, dM, dB, &dx, &dy);
            v = ((fabs(gx - dx) - 0.51) * ext + (fabs(gy - dy) - 0.51) * tall) / 2048; if (v > wc) wc = v;
            {
               volatile float ooa = 1.0f / (float) A, M = dM, B = dB, X1 = x1 / 16.0f, Y1 = y1 / 16.0f, X2 = x2 / 16.0f, Y2 = y2 / 16.0f, t1, t2;
               t1 = M * Y2; t2 = Y1 * B; t1 = t1 - t2; t1 = ooa * t1; v = fabs(gx / 2048 - t1) * ext;
               t1 = X1 * B; t2 = M * X2; t1 = t1 - t2; t1 = ooa * t1; v += fabs(gy / 2048 - t1) * tall; if (v > fc) fc = v;
            }
         }
      }
      printf("%d triangles\n", n);
      worst("gradient across a triangle, of the range *1e6", ws * 1e6, 400);
      printf("%-44s worst %.4g\n", "   as floats", fs * 1e6);
      worst("colour gradient across a triangle, levels", wc, 0.5);
      printf("%-44s worst %.4g\n", "   as floats", fc);
   }
   puts(bad ? "FAILED" : "all good");
   return bad;
}
