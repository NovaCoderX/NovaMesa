/*
 * NOVA: the compiler's software float routines, without libraries.
 *
 * m68k-amigaos-gcc does not use the FPU unless told to (-mhard-float), so in a
 * plain -m68060 build each float operation is a call to one of the functions
 * below.  The ones it gets from libnix and libgcc are slow for what they do:
 * + - * / are stubs that call mathieeesingbas.library through its jump table,
 * and int <-> float goes through double and back, in nested calls.  Under
 * Emu68 each of those calls, jumps and returns costs a trip through its
 * dispatcher, about as much as 40 instructions, and FitzQuake makes well over
 * a million of them a frame.
 *
 * These do the work in place: one call, one return, and no branch in the
 * usual case that Emu68 guesses wrong (test/emu68model/).
 *
 * + - * / and int to float have the FPU do it if there is one, with
 * instructions that all of them have, 68881 to 68060.  That needs no compiler
 * flag: how the functions are called and what they return is the same, only
 * their insides differ, and mathieeesingbas.library uses the FPU too.  What it
 * asks for is what that library asks for: fp0 is not kept, so no floats in
 * interrupt code.  Without an FPU (68LC060, 68EC020...), and for everything
 * else here, there is integer code that uses only what every 68020 to 68060
 * has in hardware, no 64-bit multiply or divide.  Both give the same results.
 * -DNOVA_SOFTFLOAT_INTEGER leaves the FPU out.
 *
 * Results are IEEE 754 single precision, rounded to nearest or even, bit for
 * bit, denormals, infinities and signed zeros included
 * (test/hostbench/sftest.c).  Which NaN comes out of a NaN is not kept.
 *
 * Linked before -lm and libgcc, as a library of its own objects is, they
 * replace theirs for the whole program.  With -mhard-float nothing calls
 * them and this file is empty.
 *
 * The functions take and return the bits.  That is the software float calling
 * convention: a float is passed on the stack and returned in d0, a double
 * returned in d0 and d1, as an unsigned long and an unsigned long long are.
 */

#if (defined(__amigaos__) && !defined(__HAVE_68881__)) || defined(NOVA_SOFTFLOAT)

typedef unsigned int u32;
typedef int s32;
typedef unsigned long long u64;

#define UNLIKELY(x)  __builtin_expect(!!(x), 0)
#define LIKELY(x)    __builtin_expect(!!(x), 1)

#define SIGN      0x80000000u
#define INF       0x7f800000u
#define QNAN      0x7fc00000u
#define IMPLICIT  0x00800000u
#define FRAC      0x007fffffu

/* not a normal number: zero, denormal, infinity or NaN */
#define ODD(u)  ((u32) ((((u) >> 23) & 255) - 1) >= 254)

#if (defined(__mc68020__) || defined(__mc68030__) || defined(__mc68040__) \
     || defined(__mc68060__)) && !defined(NOVA_SOFTFLOAT_INTEGER)

/* 1 if there is an FPU, -1 if not, 0 as long as nobody has looked */
static s32 have_fpu;

/*
 * Asks exec, once: AttnFlags says 68881, 68882 or the FPU of a 68040 or 68060.
 * Not from a constructor, others of those may use floats before it.
 */
static __attribute__((noinline)) void
look_for_fpu(void)
{
#ifdef __amigaos__
   const unsigned char *const *volatile execbase
      = (const unsigned char *const *) 4;
   const unsigned short attnflags
      = *(const unsigned short *) (*execbase + 296);
   have_fpu = (attnflags & 0x70) ? 1 : -1;
#else
   have_fpu = 1;                        /* the test builds */
#endif
}

/*
 * The usual way out of a function.  The operands are where the caller put
 * them, on the stack.  The FPU calculates with more bits than a float has, and
 * with at least 50 rounding twice makes no difference for these four.
 */
#define ON_FPU(OP, A, B)						\
   if (LIKELY(have_fpu > 0)) {						\
      u32 r_;								\
      __asm__ ("fmove.s %1,%%fp0\n\t"					\
               OP ".s %2,%%fp0\n\t"					\
               "fmove.s %%fp0,%0"					\
               : "=d" (r_) : "m" (A), "m" (B) : "fp0");			\
      return r_;							\
   }
#define INT_ON_FPU(I)							\
   if (LIKELY(have_fpu > 0)) {						\
      u32 r_;								\
      __asm__ ("fmove.l %1,%%fp0\n\t"					\
               "fmove.s %%fp0,%0"					\
               : "=d" (r_) : "m" (I) : "fp0");				\
      return r_;							\
   }
/* and the other way out begins with this */
#define LOOK_FOR_FPU							\
   if (UNLIKELY(have_fpu == 0))						\
      look_for_fpu();

#else
#define ON_FPU(OP, A, B)
#define INT_ON_FPU(I)
#define LOOK_FOR_FPU
#endif


/*
 * Put together sign, exponent e (1..254) and q: the 24-bit mantissa, leading
 * one at bit 30, with 7 more bits below it to round by, the last one sticky.
 * Rounding up to the next power of two, or to infinity, carries into the
 * exponent by itself.
 */
#define PACK(sign, e, q)  \
   ((sign) | ((((u32) (e) - 1) << 23) \
              + (((q) + 0x3f + (((q) >> 7) & 1)) >> 7)))

/* the same for any e and any q > 0 with bit 31 clear, for the odd cases */
static __attribute__((noinline)) u32
pack_any(u32 sign, s32 e, u32 q)
{
   const s32 lz = __builtin_clz(q) - 1;
   q <<= lz;
   e -= lz;
   if (e >= 255)
      return sign | INF;
   if (e < 1) {
      /* denormal: move down to exponent 1, keeping the sticky bit */
      const s32 sh = 1 - e;
      if (sh > 30)
         q = 1;
      else
         q = (q >> sh) | ((q & ((1u << sh) - 1)) != 0);
      return sign | ((q + 0x3f + ((q >> 7) & 1)) >> 7);
   }
   return PACK(sign, e, q);
}

/* mantissa and exponent of a finite number, denormals normalised */
static s32
unpack(u32 u, u32 *m)
{
   s32 e = (u >> 23) & 255;
   u &= FRAC;
   if (e)
      u |= IMPLICIT;
   else {
      const s32 lz = __builtin_clz(u) - 8;
      u <<= lz;
      e = 1 - lz;
   }
   *m = u;
   return e;
}

/* 24 x 24 bits, leading ones at bit 23: the top 31 bits of the 48, sticky */
static inline __attribute__((always_inline)) u32
mul24(u32 ma, u32 mb)
{
   const u32 ah = ma >> 12, al = ma & 0xfff, bh = mb >> 12, bl = mb & 0xfff;
   const u32 mid = ah * bl + al * bh;                   /* < 2^25 */
   const u32 lo = al * bl + ((mid & 0xfff) << 12);      /* < 2^25 */
   const u32 hi = ah * bh + (mid >> 12) + (lo >> 24);   /* bits 24..47 */
   return (hi << 7) | ((lo >> 17) & 0x7f)
        | (((lo & 0x1ffff) + 0x1ffff) >> 17);
}

/* 24 / 24 bits: 31 bits of the quotient, leading one at bit 30 or 29, sticky */
static inline __attribute__((always_inline)) u32
div24(u32 ma, u32 mb)
{
   u32 q, d, r;
   d = (ma << 8) / mb;  r = (ma << 8) - d * mb;  q = d;
   d = (r << 8) / mb;   r = (r << 8) - d * mb;   q = (q << 8) | d;
   d = (r << 8) / mb;   r = (r << 8) - d * mb;   q = (q << 8) | d;
   d = (r << 6) / mb;   r = (r << 6) - d * mb;   q = (q << 6) | d;
   return q | ((0u - r) >> 31);
}


static __attribute__((noinline)) u32
mul_odd(u32 a, u32 b)
{
   const u32 sign = (a ^ b) & SIGN;
   u32 ma, mb;
   s32 e;
   a &= ~SIGN;
   b &= ~SIGN;
   if (a > INF || b > INF)
      return QNAN;
   if (a == INF || b == INF)
      return (a && b) ? sign | INF : QNAN;
   if (!a || !b)
      return sign;
   e = unpack(a, &ma);
   e += unpack(b, &mb);
   return pack_any(sign, e - 126, mul24(ma, mb));
}

static __attribute__((noinline)) u32
mul_int(u32 a, u32 b)
{
   const s32 ea = (a >> 23) & 255, eb = (b >> 23) & 255;
   u32 q, top;
   s32 e;
   LOOK_FOR_FPU
   if (UNLIKELY((u32) (ea - 1) >= 254))
      return mul_odd(a, b);
   if (UNLIKELY((u32) (eb - 1) >= 254))
      return mul_odd(a, b);
   q = mul24((a & FRAC) | IMPLICIT, (b & FRAC) | IMPLICIT);
   top = q >> 30;                       /* 2 <= product < 4? */
   q <<= top ^ 1;
   e = ea + eb - 127 + top;
   if (UNLIKELY((u32) (e - 1) >= 254))
      return mul_odd(a, b);
   return PACK((a ^ b) & SIGN, e, q);
}

u32
__mulsf3(u32 a, u32 b)
{
   ON_FPU("fmul", a, b)
   return mul_int(a, b);
}


static __attribute__((noinline)) u32
div_odd(u32 a, u32 b)
{
   const u32 sign = (a ^ b) & SIGN;
   u32 ma, mb;
   s32 e;
   a &= ~SIGN;
   b &= ~SIGN;
   if (a > INF || b > INF)
      return QNAN;
   if (a == INF)
      return (b == INF) ? QNAN : sign | INF;
   if (b == INF)
      return sign;
   if (!b)
      return a ? sign | INF : QNAN;
   if (!a)
      return sign;
   e = unpack(a, &ma);
   e -= unpack(b, &mb);
   return pack_any(sign, e + 127, div24(ma, mb));
}

static __attribute__((noinline)) u32
div_int(u32 a, u32 b)
{
   const s32 ea = (a >> 23) & 255, eb = (b >> 23) & 255;
   u32 q, top;
   s32 e;
   LOOK_FOR_FPU
   if (UNLIKELY((u32) (ea - 1) >= 254))
      return div_odd(a, b);
   if (UNLIKELY((u32) (eb - 1) >= 254))
      return div_odd(a, b);
   q = div24((a & FRAC) | IMPLICIT, (b & FRAC) | IMPLICIT);
   top = q >> 30;                       /* mantissa of a >= that of b? */
   q <<= top ^ 1;
   e = ea - eb + 126 + top;
   if (UNLIKELY((u32) (e - 1) >= 254))
      return div_odd(a, b);
   return PACK((a ^ b) & SIGN, e, q);
}

u32
__divsf3(u32 a, u32 b)
{
   ON_FPU("fdiv", a, b)
   return div_int(a, b);
}


/* a + b where one is not a normal number, or the sum is not */
static __attribute__((noinline)) u32
add_odd(u32 a, u32 b)
{
   const u32 ua = a & ~SIGN, ub = b & ~SIGN;
   u32 ma, mb, sign = a & SIGN;
   s32 ea, eb, sh;
   if (ua > INF || ub > INF)
      return QNAN;
   if (ua == INF)
      return (ub == INF && a != b) ? QNAN : a;
   if (ub == INF)
      return b;
   if (!ub)
      return ua ? a : (a & b);          /* -0 only from -0 + -0 */
   if (!ua)
      return b;
   if (ua < ub)
      return add_odd(b, a);
   ea = unpack(ua, &ma);
   eb = unpack(ub, &mb);
   ma <<= 6;
   mb <<= 6;
   sh = ea - eb;
   if (sh > 30)
      mb = 1;
   else
      mb = (mb >> sh) | ((mb & ((1u << sh) - 1)) != 0);
   ma = ((a ^ b) & SIGN) ? ma - mb : ma + mb;
   if (!ma)
      return 0;
   return pack_any(sign, ea + 1, ma);
}

static __attribute__((noinline)) u32
add_int(u32 a, u32 b)
{
   s32 ea, eb, sh, lz, e;
   u32 x, m, sub;
   LOOK_FOR_FPU
   {
      /* the one further from zero into a */
      const s32 d = (s32) (a & ~SIGN) - (s32) (b & ~SIGN);
      x = (a ^ b) & (u32) (d >> 31);
      a ^= x;
      b ^= x;
   }
   ea = (a >> 23) & 255;
   eb = (b >> 23) & 255;
   if (UNLIKELY(ea == 255))
      return add_odd(a, b);
   if (UNLIKELY(eb == 0)) {             /* so ea is not zero, below */
      if (ea && !(b & FRAC))
         return a;                      /* a + 0, which is common */
      return add_odd(a, b);
   }

   /* b's mantissa moved down to a's exponent, what falls off kept as the
    * sticky bit; both leading ones at bit 29 to begin with
    */
   sh = ea - eb - 31;
   sh = 31 + (sh & (sh >> 31));         /* at most 31 */
   m = ((b & FRAC) | IMPLICIT) << 6;
   x = m >> sh;
   x |= (0u - (m - (x << sh))) >> 31;
   sub = (u32) ((s32) (a ^ b) >> 31);
   m = (((a & FRAC) | IMPLICIT) << 6) + ((x ^ sub) - sub);
   if (UNLIKELY(m == 0))
      return 0;
   lz = __builtin_clz(m);               /* 1 if it carried, 2 as it was */
   e = ea + 2 - lz;
   if (UNLIKELY((u32) (e - 1) >= 254))
      return add_odd(a, b);
   m <<= lz - 1;
   return PACK(a & SIGN, e, m);
}

u32
__addsf3(u32 a, u32 b)
{
   ON_FPU("fadd", a, b)
   return add_int(a, b);
}

u32
__subsf3(u32 a, u32 b)
{
   ON_FPU("fsub", a, b)
   return add_int(a, b ^ SIGN);
}

u32
__negsf2(u32 a)
{
   return a ^ SIGN;
}


/*
 * The compares: less than, equal to or greater than zero as a is to b.
 * Unordered (a NaN) has to come out as "no" of the compare asked for.
 */
#define COMPARE(a, b, UNORDERED)					\
   const u32 ua = (a) & ~SIGN, ub = (b) & ~SIGN;			\
   const s32 sa = (s32) (a) >> 31, sb = (s32) (b) >> 31;		\
   const s32 x = ((s32) ua ^ sa) - sa, y = ((s32) ub ^ sb) - sb;	\
   if (UNLIKELY(ua > INF))						\
      return UNORDERED;							\
   if (UNLIKELY(ub > INF))						\
      return UNORDERED;							\
   return (x > y) - (x < y);

s32 __cmpsf2(u32 a, u32 b) { COMPARE(a, b, 1) }
s32 __eqsf2(u32 a, u32 b) { COMPARE(a, b, 1) }
s32 __nesf2(u32 a, u32 b) { COMPARE(a, b, 1) }
s32 __ltsf2(u32 a, u32 b) { COMPARE(a, b, 1) }
s32 __lesf2(u32 a, u32 b) { COMPARE(a, b, 1) }
s32 __gtsf2(u32 a, u32 b) { COMPARE(a, b, -1) }
s32 __gesf2(u32 a, u32 b) { COMPARE(a, b, -1) }


static inline __attribute__((always_inline)) u32
from_u32(u32 sign, u32 u)
{
   const s32 lz = __builtin_clz(u);
   u <<= lz;
   u = (u >> 1) | (u & 1);
   return PACK(sign, 158 - lz, u);
}

static __attribute__((noinline)) u32
from_int(s32 i)
{
   const s32 s = i >> 31;
   LOOK_FOR_FPU
   if (UNLIKELY(i == 0))
      return 0;
   return from_u32((u32) s & SIGN, ((u32) i ^ (u32) s) - (u32) s);
}

u32
__floatsisf(s32 i)
{
   INT_ON_FPU(i)
   return from_int(i);
}

u32
__floatunsisf(u32 u)
{
   if (UNLIKELY(u == 0))
      return 0;
   return from_u32(0, u);
}

/* towards zero; what does not fit, and NaN, as the FPU's fmove.l does it */
s32
__fixsfsi(u32 a)
{
   const s32 s = (s32) a >> 31;
   s32 sh = 157 - (s32) ((a >> 23) & 255);
   u32 m = ((a & FRAC) | IMPLICIT) << 7;
   if (UNLIKELY(sh < 0))
      return (a & ~SIGN) > INF ? 0x7fffffff : (s < 0 ? (s32) SIGN : 0x7fffffff);
   sh -= 31;
   sh = 31 + (sh & (sh >> 31));         /* at most 31, which leaves 0 */
   m >>= sh;
   return ((s32) m ^ s) - s;
}

u64
__extendsfdf2(u32 a)
{
   u32 hi, lo;
   if (UNLIKELY(ODD(a))) {
      const u32 sign = a & SIGN;
      u32 u = a & ~SIGN;
      s32 e;
      if (!u)
         return (u64) sign << 32;
      if (u >= INF)
         return ((u64) (sign | 0x7ff00000u | (u > INF ? 0x80000u : 0)) << 32);
      e = unpack(u, &u);
      hi = sign | ((u32) (e + 896) << 20) | ((u & FRAC) >> 3);
      lo = u << 29;
      return ((u64) hi << 32) | lo;
   }
   hi = (a & SIGN) | (((a & ~SIGN) >> 3) + (896u << 20));
   lo = a << 29;
   return ((u64) hi << 32) | lo;
}

u32
__truncdfsf2(u32 hi, u32 lo)
{
   const u32 sign = hi & SIGN;
   const s32 e = (s32) ((hi >> 20) & 0x7ff) - 896;
   /* 24 bits of mantissa and 7 more: 21 from hi, 10 from lo */
   u32 q = (((hi & 0xfffff) | 0x100000) << 10) | (lo >> 22);
   q |= (0u - ((lo & 0x3fffff) != 0)) & 1;
   if (UNLIKELY((u32) (e - 1) >= 254)) {
      const u32 h = hi & ~SIGN;
      if (h >= 0x7ff00000u)
         return (h > 0x7ff00000u || lo) ? QNAN : sign | INF;
      if (h < 0x100000u)
         return sign;                   /* a double's denormals are nothing */
      return pack_any(sign, e, q);
   }
   return PACK(sign, e, q);
}

#endif
