/* For amiga.sh: the maths functions NovaMesa and bench call, without the 68881's
 * FSIN, FETOX, FLOGN and the like, which vamos' emulator does not have.  Linked
 * in front of -lm.  Plain series, good to a few units in the last place of a
 * double; the PC build it is compared with uses the same file. */
static double half_powers(double x, int n) { for (; n > 0; n--) x *= 2.0; for (; n < 0; n++) x *= 0.5; return x; }

double sin(double x)
{
	const double pi = 3.14159265358979323846;
	int k = (int) (x / pi + (x < 0 ? -0.5 : 0.5)), i;
	double t, s, y;
	x = (x - k * 3.140625) - k * (pi - 3.140625);
	y = x * x; t = s = x;
	for (i = 2; i < 24; i += 2) { t *= -y / (i * (i + 1)); s += t; }
	return (k & 1) ? -s : s;
}

double cos(double x) { return sin(x + 1.57079632679489661923); }

double exp(double x)
{
	int n = (int) (x / 0.693147180559945309417 + (x < 0 ? -0.5 : 0.5)), i;
	double r = (x - n * 0.693145751953125) - n * 1.42860682030941723212e-6, t = 1.0, s = 1.0;
	for (i = 1; i < 18; i++) { t *= r / i; s += t; }
	return half_powers(s, n);
}

double log(double x)
{
	int n = 0, i;
	double y, z, s = 0.0;
	if (!(x > 0.0)) return -1e300;
	while (x > 1.41421356237309504880) { x *= 0.5; n++; }
	while (x < 0.70710678118654752440) { x *= 2.0; n--; }
	y = (x - 1.0) / (x + 1.0); z = y * y;
	for (i = 41; i > 0; i -= 2) s = s * z + 1.0 / i;
	return 2.0 * y * s + n * 0.693147180559945309417;
}

double pow(double x, double y)
{
	double r = 1.0;
	int n = (int) y, i;
	if (y == 0.0) return 1.0;
	if (x == 0.0) return 0.0;
	if (y == n && n > 0 && n < 64) { for (i = 0; i < n; i++) r *= x; return r; }
	return exp(y * log(x));
}
