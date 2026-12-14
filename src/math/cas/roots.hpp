#pragma once

#include <complex>

// Polynomial root finding and factoring over the rationals, shared by
// solve() and factor() (Phase 5 Stage 2d: cubic and higher).
//
// Pipeline for a real-coefficient polynomial:
//   1. Pull out var^k (roots at 0).
//   2. Scale to integer coefficients (rationals with denominators up to
//      kRootsMaxScale) and divide out the integer content. If the
//      coefficients are not rational, the polynomial stays in the numeric
//      "rest" and only steps 1 and 5 apply.
//   3. Rational-root theorem: every root p/q has p | a0 and q | an. Each
//      candidate is confirmed by exact integer division by (q*x - p),
//      repeated so multiple roots are found with their multiplicity.
//   4. Rational quadratic factors (degree >= 4 remainders, e.g.
//      x^4+5x^2+4 = (x^2+1)(x^2+4)): pair up numeric roots, round the
//      pair's quadratic to integers, and confirm by exact division.
//   4b. Rational quartic factors, the same way from groups of four roots,
//      for remainders of degree >= 8 (x^10-1 has two: x^4 +- x^3 + x^2 +- x + 1).
//   5. Whatever is left has no rational factor of degree 1, 2 or 4; its
//      roots are found numerically (Aberth-Ehrlich, then Newton-polished).
namespace math::cas {

constexpr int kRootsMaxDeg = 16;

using cplx = std::complex<double>;

struct RationalFactors {
    // poly == scale * var^var_pow * prod(lin[i]^mult) * prod(quad[i]^mult) * rest
    double scale = 1.0;
    int var_pow = 0;

    struct Lin {  // q*var - p, q > 0, gcd(p, q) == 1
        double p;
        double q;
        int mult;
    };
    Lin lin[kRootsMaxDeg];
    int nlin = 0;

    struct Quad {  // a*var^2 + b*var + c, a > 0, no rational root
        double a;
        double b;
        double c;
        int mult;
    };
    Quad quad[kRootsMaxDeg / 2];
    int nquad = 0;

    struct Quart {  // c[4]*var^4 + ... + c[0], c[4] > 0, no smaller factor
        double c[5];
        int mult;
    };
    Quart quart[kRootsMaxDeg / 4];
    int nquart = 0;

    // Remaining factor, low-first, degree rest_deg (0 means the constant 1).
    // Integer coefficients when `rational` is true, else the scaled input.
    double rest[kRootsMaxDeg + 1] = {};
    int rest_deg = 0;

    // False when the input coefficients were not (small-denominator)
    // rationals, so steps 2-4 were skipped.
    bool rational = false;
};

// Factor a real polynomial c[0..deg] (low-first, c[deg] != 0, deg >= 1,
// deg <= kRootsMaxDeg) over the rationals as described above.
void factor_rational(const double* c, int deg, RationalFactors* out);

// All `deg` complex roots of c[0..deg] (low-first, c[deg] != 0), written to
// roots[0..deg-1]. Returns the number of roots found (deg on success, 0 if
// the iteration failed to converge). When every coefficient is real, roots
// within rounding of the real axis are snapped onto it and conjugate pairs
// are made exact conjugates.
int numeric_roots(const cplx* c, int deg, cplx* roots);

}  // namespace math::cas
