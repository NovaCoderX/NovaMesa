/*
 * sftest: src/amiga/softfloat.c against the host's own floats, bit for bit.
 *
 *   gcc -O2 -fsanitize=undefined -fno-sanitize=shift -Dsf_test -o out/sftest sftest.c && out/sftest [millions]
 *
 * x86-64 rounds single precision as the 68k's FPU does with single precision
 * instructions.  Operands are random bits, random sizes, and every pair of a
 * list of awkward ones.
 *
 * That tests the integer code.  The paths through the FPU need a 68k build:
 *
 *   m68k-linux-gnu-gcc -static -m68060 -O2 -Dsf_test -o out/sftest_m68k sftest.c
 *   qemu-m68k-static out/sftest_m68k 5       (and with -DNOVA_SOFTFLOAT_INTEGER)
 *
 * They calculate with more bits and round twice, in extended precision on a
 * real FPU and in double precision under Emu68; the latter is checked here.
 */
#include <stdio.h>
#include <stdlib.h>
#include <math.h>
#define NOVA_SOFTFLOAT 1
#define __mulsf3 t_mul
#define __divsf3 t_div
#define __addsf3 t_add
#define __subsf3 t_sub
#define __negsf2 t_neg
#define __cmpsf2 t_cmp
#define __eqsf2 t_eq
#define __nesf2 t_ne
#define __ltsf2 t_lt
#define __lesf2 t_le
#define __gtsf2 t_gt
#define __gesf2 t_ge
#define __floatsisf t_fromint
#define __floatunsisf t_fromuint
#define __fixsfsi t_toint
#define __extendsfdf2 t_ext
#define __truncdfsf2 t_trunc
#include "../../src/amiga/softfloat.c"

typedef union { float f; u32 u; } F;
typedef union { double d; u64 u; } D;
static unsigned long long bad, n;
static u64 seed = 88172645463325252ull;
static u64 rnd(void) { seed ^= seed << 13; seed ^= seed >> 7; seed ^= seed << 17; return seed; }
static int nan_(u32 u) { return (u & 0x7fffffff) > 0x7f800000; }

static void check(const char *op, u32 a, u32 b, u32 got, u32 want)
{
   n++;
   if (got == want || (nan_(got) && nan_(want)))
      return;
   if (bad++ < 20)
      printf("%s %08x %08x: %08x, should be %08x\n", op, a, b, got, want);
}

static void both(u32 a, u32 b)
{
   volatile F x, y, r;
   x.u = a; y.u = b;
#ifndef __m68k__
   r.f = x.f + y.f; check("add", a, b, t_add(a, b), r.u);
   r.f = x.f - y.f; check("sub", a, b, t_sub(a, b), r.u);
   r.f = x.f * y.f; check("mul", a, b, t_mul(a, b), r.u);
   r.f = x.f / y.f; check("div", a, b, t_div(a, b), r.u);
   r.f = (float) ((double) x.f + y.f); check("add twice rounded", a, b, t_add(a, b), r.u);
   r.f = (float) ((double) x.f - y.f); check("sub twice rounded", a, b, t_sub(a, b), r.u);
   r.f = (float) ((double) x.f * y.f); check("mul twice rounded", a, b, t_mul(a, b), r.u);
   r.f = (float) ((double) x.f / y.f); check("div twice rounded", a, b, t_div(a, b), r.u);
#else
   /* Not against gcc's floats here: its fsmul and the like round to 24 bits
    * and the store then rounds a denormal again, so those are not exact.  The
    * integer code is, by the test on the PC.
    */
   check("add", a, b, t_add(a, b), add_int(a, b));
   check("sub", a, b, t_sub(a, b), add_int(a, b ^ SIGN));
   check("mul", a, b, t_mul(a, b), mul_int(a, b));
   check("div", a, b, t_div(a, b), div_int(a, b));
#endif
   check("lt", a, b, t_lt(a, b) < 0, x.f < y.f);
   check("le", a, b, t_le(a, b) <= 0, x.f <= y.f);
   check("gt", a, b, t_gt(a, b) > 0, x.f > y.f);
   check("ge", a, b, t_ge(a, b) >= 0, x.f >= y.f);
   check("eq", a, b, t_eq(a, b) == 0, x.f == y.f);
   check("ne", a, b, t_ne(a, b) != 0, x.f != y.f);
}

static void one(u32 a)
{
   volatile F x, r; volatile D d;
   x.u = a;
   if (!nan_(a)) {
      if (x.f > -2147483648.0f && x.f < 2147483648.0f) check("toint", a, 0, t_toint(a), (u32) (s32) x.f);
      d.d = x.f; { const u64 g = t_ext(a); check("extend hi", a, 0, g >> 32, d.u >> 32); check("extend lo", a, 0, (u32) g, (u32) d.u); }
   }
   r.f = (float) (s32) a; check("fromint", a, 0, t_fromint((s32) a), r.u);
   r.f = (float) a; check("fromuint", a, 0, t_fromuint(a), r.u);
}

static void dbl(u64 u)
{
   volatile D d; volatile F r;
   d.u = u;
   r.f = (float) d.d;
#ifndef __m68k__      /* the same: gcc's cast rounds a denormal twice */
   check("trunc", u >> 32, (u32) u, t_trunc(u >> 32, (u32) u), r.u);
#endif
}

int main(int argc, char **argv)
{
   static const u32 odd[] = { 0, 1, 2, 3, 0x7fffff, 0x7ffffe, 0x400000, 0x800000, 0x800001, 0xffffff, 0x1000000,
      0x3f800000, 0x3f800001, 0x3f7fffff, 0x3f7ffffe, 0x40000000, 0x3f000000, 0x3effffff, 0x34000000, 0x33800000, 0x33800001,
      0x33ffffff, 0x4b000000, 0x4b800000, 0x4b7fffff, 0x4effffff, 0x4f000000, 0x4f7fffff, 0x7f7fffff, 0x7f7ffffe, 0x7f000000,
      0x7e800000, 0x7f800000, 0x7fc00000, 0x7f800001, 0x1fffffff, 0x20000000, 0x5f800000, 0x3faaaaab, 0x3fb504f3 };
   const int k = sizeof odd / sizeof odd[0];
   long m = (argc > 1 ? atol(argv[1]) : 100) * 1000000 / 4, i, j;
   for (i = 0; i < k; i++) for (j = 0; j < 4 * k; j++)
      both(odd[i] | (j & 1 ? SIGN : 0), odd[j >> 2] | (j & 2 ? SIGN : 0));
   for (i = 0; i < k; i++) { one(odd[i]); one(odd[i] | SIGN); one(1u << (i & 31)); one((1u << (i & 31)) - 1); }
   for (i = 0; i < m; i++) {
      const u64 r = rnd(), t = rnd();
      const u32 a = r, b = r >> 32;
      const s32 near = (s32) (t % 61) - 30;
      both(a, b);
      /* near in size, and nearly equal, as most sums are */
      both(a, (b & 0x807fffff) | ((u32) (((a >> 23) & 255) + near) & 255) << 23);
      both(a, (a ^ SIGN) + (s32) (t >> 32) % 9 - 4);
      one(a);  one(a >> (t & 31));  one((b & 0x807fffff) | (u32) (127 + t % 33) << 23);
      dbl(t ^ ((u64) b << 32));  dbl(((u64) (0x380u + t % 0x100) << 52) | (r >> 12));
      dbl(((u64) (0x369u + t % 0x20) << 52) | (r >> 12));
      dbl((((u64) (0x380u + t % 0x100) << 52) | ((r >> 12) & ~0x1fffffffull)) + 0x10000000ull + (t >> 32) % 3 - 1);
   }
   printf("%llu results compared, %llu differ\n", n, bad);
   return bad != 0;
}
