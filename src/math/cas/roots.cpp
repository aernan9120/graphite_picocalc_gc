#include "math/cas/roots.hpp"

#include <cmath>
#include <cstdlib>

#include "math/cas/expr.hpp"

namespace math::cas {

namespace {

// Largest denominator accepted when turning decimal coefficients into
// rationals (x^3/2 - x/3 scales by 6).
constexpr long kRootsMaxScale = 10000;
// Integer coefficients must stay well inside a double's exact-integer range
// (2^53) so the exact divisions below cannot round.
constexpr double kMaxExactInt = 1e12;
constexpr double kMaxIntermediate = 4503599627370496.0;  // 2^52
// Divisors of the leading coefficient are tried up to this (sqrt) bound.
constexpr long long kMaxDivisorScan = 1000000;

long long llgcd(long long a, long long b) {
    a = std::llabs(a);
    b = std::llabs(b);
    while (b != 0) {
        const long long t = a % b;
        a = b;
        b = t;
    }
    return a;
}

bool is_int(double v) {
    return std::fabs(v) < kMaxIntermediate && v == std::floor(v);
}

// Scale c[0..n] by the smallest d <= kRootsMaxScale that makes every
// coefficient an integer (within rounding). Writes the integers to out.
bool to_integers(const double* c, int n, double* out, double* d_out) {
    for (long d = 1; d <= kRootsMaxScale; ++d) {
        bool ok = true;
        for (int i = 0; i <= n && ok; ++i) {
            const double v = c[i] * static_cast<double>(d);
            const double r = std::round(v);
            if (std::fabs(r) > kMaxExactInt ||
                std::fabs(v - r) > 1e-9 * (std::fabs(v) > 1.0 ? std::fabs(v) : 1.0)) {
                ok = false;
            }
            out[i] = r;
        }
        if (ok) {
            *d_out = static_cast<double>(d);
            return true;
        }
    }
    return false;
}

// Call fn(d) for each positive divisor d of |n| (n != 0), small ones
// first, until fn returns true. No divisor table: this runs inside solve()
// on core 0's 4 KB stack (D45).
template <typename Fn>
bool for_each_divisor(double n, Fn fn) {
    const long long v = std::llabs(static_cast<long long>(n));
    for (long long d = 1; d * d <= v && d <= kMaxDivisorScan; ++d) {
        if (v % d != 0) {
            continue;
        }
        if (fn(static_cast<double>(d))) {
            return true;
        }
        if (d * d != v && fn(static_cast<double>(v / d))) {
            return true;
        }
    }
    return false;
}

// The helpers below are noinline so their frames stay out of
// factor_rational()'s: inlined, they summed to ~500 B on core 0's 4 KB stack
// (D45); separately only one chain of them is live at a time.

// Exact division of integer poly a[0..*n] by (q*x - p). On success the
// quotient replaces a and *n drops by one; on failure a is untouched.
__attribute__((noinline)) bool div_linear(double* a, int* n, double p, double q) {
    const int d = *n;
    double b[kRootsMaxDeg];
    double top = a[d] / q;
    if (!is_int(top)) {
        return false;
    }
    b[d - 1] = top;
    for (int i = d - 1; i >= 1; --i) {
        const double num = a[i] + p * b[i];
        if (std::fabs(num) > kMaxIntermediate) {
            return false;
        }
        const double v = num / q;
        if (!is_int(v)) {
            return false;
        }
        b[i - 1] = v;
    }
    if (std::fabs(p * b[0]) > kMaxIntermediate || a[0] != -p * b[0]) {
        return false;
    }
    for (int i = 0; i < d; ++i) {
        a[i] = b[i];
    }
    a[d] = 0.0;
    *n = d - 1;
    return true;
}

// Exact division of integer poly a[0..*n] by (A*x^2 + B*x + C).
__attribute__((noinline)) bool div_quadratic(double* a, int* n, double A, double B, double C) {
    const int d = *n;
    double r[kRootsMaxDeg + 1];
    double q[kRootsMaxDeg + 1];
    for (int i = 0; i <= d; ++i) {
        r[i] = a[i];
    }
    for (int i = d; i >= 2; --i) {
        const double coef = r[i] / A;
        if (!is_int(coef)) {
            return false;
        }
        q[i - 2] = coef;
        r[i] -= coef * A;
        r[i - 1] -= coef * B;
        r[i - 2] -= coef * C;
        if (std::fabs(r[i - 1]) > kMaxIntermediate || std::fabs(r[i - 2]) > kMaxIntermediate) {
            return false;
        }
    }
    if (r[1] != 0.0 || r[0] != 0.0) {
        return false;
    }
    for (int i = 0; i <= d - 2; ++i) {
        a[i] = q[i];
    }
    a[d] = 0.0;
    a[d - 1] = 0.0;
    *n = d - 2;
    return true;
}

__attribute__((noinline)) int real_roots_of(const double* a, int n, cplx* roots) {
    ScratchScope scope;
    auto* c = static_cast<cplx*>(scope.alloc(sizeof(cplx) * (kRootsMaxDeg + 1), alignof(cplx)));
    if (c == nullptr) {
        return 0;
    }
    for (int i = 0; i <= n; ++i) {
        c[i] = cplx(a[i], 0.0);
    }
    return numeric_roots(c, n, roots);
}

void add_lin(RationalFactors* out, double p, double q) {
    for (int i = 0; i < out->nlin; ++i) {
        if (out->lin[i].p == p && out->lin[i].q == q) {
            ++out->lin[i].mult;
            return;
        }
    }
    out->lin[out->nlin++] = {p, q, 1};
}

void add_quad(RationalFactors* out, double A, double B, double C) {
    for (int i = 0; i < out->nquad; ++i) {
        const auto& f = out->quad[i];
        if (f.a == A && f.b == B && f.c == C) {
            ++out->quad[i].mult;
            return;
        }
    }
    out->quad[out->nquad++] = {A, B, C, 1};
}

// Find one rational root p/q of integer poly a[0..*n] and divide it out.
__attribute__((noinline)) bool extract_linear(double* a, int* n, RationalFactors* out, cplx* z) {
    if (real_roots_of(a, *n, z) != *n) {
        return false;
    }
    for (int k = 0; k < *n; ++k) {
        // Exact division confirms every candidate, so a loose filter on the
        // numeric root is safe (multiple roots are only accurate to ~1e-4).
        if (std::fabs(z[k].imag()) > 1e-2 * (1.0 + std::abs(z[k]))) {
            continue;
        }
        const double re = z[k].real();
        const bool found = for_each_divisor(a[*n], [&](double q) {
            const double p = std::round(re * q);
            if (p == 0.0 || std::fabs(p) > kMaxExactInt ||
                llgcd(static_cast<long long>(p), static_cast<long long>(q)) != 1) {
                return false;
            }
            if (div_linear(a, n, p, q)) {
                add_lin(out, p, q);
                return true;
            }
            return false;
        });
        if (found) {
            return true;
        }
    }
    return false;
}

// Find one rational quadratic factor of integer poly a[0..*n] (*n >= 4)
// from a pair of its numeric roots, and divide it out.
__attribute__((noinline)) bool extract_quadratic(double* a, int* n, RationalFactors* out, cplx* z) {
    if (real_roots_of(a, *n, z) != *n) {
        return false;
    }
    for (int i = 0; i < *n; ++i) {
        for (int j = i + 1; j < *n; ++j) {
            const cplx s = z[i] + z[j];
            const cplx pr = z[i] * z[j];
            if (std::fabs(s.imag()) > 1e-6 * (1.0 + std::abs(s)) ||
                std::fabs(pr.imag()) > 1e-6 * (1.0 + std::abs(pr))) {
                continue;
            }
            const bool found = for_each_divisor(a[*n], [&](double A) {
                const double B = std::round(-A * s.real());
                const double C = std::round(A * pr.real());
                if (C == 0.0 || std::fabs(B) > kMaxExactInt || std::fabs(C) > kMaxExactInt) {
                    return false;
                }
                const auto ia = static_cast<long long>(A);
                const auto ib = static_cast<long long>(B);
                const long long g = llgcd(llgcd(ia, ib), static_cast<long long>(C));
                if (g != 1 || !div_quadratic(a, n, A, B, C)) {
                    return false;
                }
                add_quad(out, A, B, C);
                return true;
            });
            if (found) {
                return true;
            }
        }
    }
    return false;
}

// Exact division of integer poly a[0..*n] by the integer poly f[0..4].
__attribute__((noinline)) bool div_quartic(double* a, int* n, const double* f) {
    const int d = *n;
    double r[kRootsMaxDeg + 1];
    double q[kRootsMaxDeg + 1];
    for (int i = 0; i <= d; ++i) {
        r[i] = a[i];
    }
    for (int i = d; i >= 4; --i) {
        const double coef = r[i] / f[4];
        if (!is_int(coef)) {
            return false;
        }
        q[i - 4] = coef;
        for (int k = 0; k <= 4; ++k) {
            r[i - 4 + k] -= coef * f[k];
            if (std::fabs(r[i - 4 + k]) > kMaxIntermediate) {
                return false;
            }
        }
    }
    for (int i = 0; i < 4; ++i) {
        if (r[i] != 0.0) {
            return false;
        }
    }
    for (int i = 0; i <= d; ++i) {
        a[i] = i <= d - 4 ? q[i] : 0.0;
    }
    *n = d - 4;
    return true;
}

void add_quart(RationalFactors* out, const double* f) {
    for (int i = 0; i < out->nquart; ++i) {
        auto& g = out->quart[i];
        if (g.c[0] == f[0] && g.c[1] == f[1] && g.c[2] == f[2] && g.c[3] == f[3] &&
            g.c[4] == f[4]) {
            ++g.mult;
            return;
        }
    }
    if (out->nquart < kRootsMaxDeg / 4) {
        auto& g = out->quart[out->nquart++];
        for (int k = 0; k <= 4; ++k) {
            g.c[k] = f[k];
        }
        g.mult = 1;
    }
}

// A rational quartic factor of a[0..*n] (no linear or quadratic ones left):
// every group of four roots whose monic product has real coefficients is
// scaled by each divisor of the leading coefficient, rounded, and tried by
// exact division. C(16,4) = 1820 groups at most.
__attribute__((noinline)) bool extract_quartic(double* a, int* n, RationalFactors* out, cplx* z) {
    if (real_roots_of(a, *n, z) != *n) {
        return false;
    }
    const int m = *n;
    auto near_real = [](cplx v) { return std::fabs(v.imag()) <= 1e-6 * (1.0 + std::abs(v)); };
    for (int i = 0; i < m; ++i) {
        for (int j = i + 1; j < m; ++j) {
            for (int k = j + 1; k < m; ++k) {
                for (int l = k + 1; l < m; ++l) {
                    // Monic (x-zi)(x-zj)(x-zk)(x-zl), low-first.
                    cplx p[5] = {1.0, 0.0, 0.0, 0.0, 0.0};
                    int deg = 0;
                    for (const cplx r : {z[i], z[j], z[k], z[l]}) {
                        for (int t = deg + 1; t >= 1; --t) {
                            p[t] = p[t - 1] - r * p[t];
                        }
                        p[0] = -r * p[0];
                        ++deg;
                    }
                    if (!near_real(p[0]) || !near_real(p[1]) || !near_real(p[2]) ||
                        !near_real(p[3])) {
                        continue;
                    }
                    const bool found = for_each_divisor(a[m], [&](double A) {
                        double f[5];
                        long long g = 0;
                        for (int t = 0; t <= 4; ++t) {
                            const double v = A * p[t].real();
                            f[t] = std::round(v);
                            if (std::fabs(v - f[t]) > 1e-6 * (1.0 + std::fabs(v)) ||
                                std::fabs(f[t]) > kMaxExactInt) {
                                return false;
                            }
                            g = llgcd(g, static_cast<long long>(f[t]));
                        }
                        if (f[0] == 0.0 || g != 1 || !div_quartic(a, n, f)) {
                            return false;
                        }
                        add_quart(out, f);
                        return true;
                    });
                    if (found) {
                        return true;
                    }
                }
            }
        }
    }
    return false;
}

cplx horner(const cplx* a, int n, cplx x, cplx* deriv) {
    cplx p = a[n];
    cplx dp = 0.0;
    for (int i = n - 1; i >= 0; --i) {
        dp = dp * x + p;
        p = p * x + a[i];
    }
    *deriv = dp;
    return p;
}

}  // namespace

int numeric_roots(const cplx* c, int deg, cplx* roots) {
    if (deg < 1 || c[deg] == 0.0) {
        return 0;
    }
    if (deg == 1) {
        roots[0] = -c[0] / c[1];
        return 1;
    }
    // Working copy in pool scratch, not on core 0's 4 KB stack (D45).
    ScratchScope scope;
    auto* a = static_cast<cplx*>(scope.alloc(sizeof(cplx) * (kRootsMaxDeg + 1), alignof(cplx)));
    if (a == nullptr) {
        return 0;
    }
    bool real_coeffs = true;
    for (int i = 0; i <= deg; ++i) {
        a[i] = c[i] / c[deg];
        if (c[i].imag() != 0.0) {
            real_coeffs = false;
        }
    }

    // Start on a circle whose radius is the geometric mean of the root
    // moduli (|a0|^(1/n)), at angles offset so no start is on the real
    // axis or symmetric under conjugation (Aberth stalls on symmetric
    // starts for real polynomials).
    double radius = std::pow(std::abs(a[0]), 1.0 / deg);
    if (!(radius > 1e-12) || !std::isfinite(radius)) {
        radius = 1.0;
    }
    constexpr double kTwoPi = 6.283185307179586;
    for (int k = 0; k < deg; ++k) {
        const double ang = kTwoPi * k / deg + 0.4;
        roots[k] = std::polar(radius, ang);
    }

    // Aberth-Ehrlich iteration: Newton step corrected by the other roots'
    // repulsion; converges cubically to simple roots, all at once.
    bool converged = false;
    for (int iter = 0; iter < 500 && !converged; ++iter) {
        double max_step = 0.0;
        for (int k = 0; k < deg; ++k) {
            cplx dp;
            const cplx p = horner(a, deg, roots[k], &dp);
            if (p == 0.0) {
                continue;
            }
            cplx sum = 0.0;
            for (int j = 0; j < deg; ++j) {
                if (j != k) {
                    const cplx diff = roots[k] - roots[j];
                    if (diff != 0.0) {
                        sum += 1.0 / diff;
                    }
                }
            }
            const cplx ratio = (dp == 0.0) ? cplx(1e-3, 1e-3) : p / dp;
            const cplx denom = 1.0 - ratio * sum;
            const cplx w = (denom == 0.0) ? ratio : ratio / denom;
            roots[k] -= w;
            const double step = std::abs(w) / (1.0 + std::abs(roots[k]));
            if (step > max_step) {
                max_step = step;
            }
        }
        if (!std::isfinite(max_step)) {
            return 0;
        }
        converged = max_step < 1e-15;
    }

    // A couple of Newton polishing steps, kept only when they improve |p|.
    for (int k = 0; k < deg; ++k) {
        for (int s = 0; s < 2; ++s) {
            cplx dp;
            const cplx p = horner(a, deg, roots[k], &dp);
            if (dp == 0.0) {
                break;
            }
            const cplx cand = roots[k] - p / dp;
            cplx dp2;
            if (std::abs(horner(a, deg, cand, &dp2)) < std::abs(p)) {
                roots[k] = cand;
            }
        }
    }

    if (real_coeffs) {
        // Snap near-real roots onto the axis (repeated real roots of an
        // irreducible remainder are only accurate to ~sqrt(eps)), and make
        // conjugate pairs exact so the display shows a +/- b*i.
        for (int k = 0; k < deg; ++k) {
            if (std::fabs(roots[k].imag()) < 1e-6 * (1.0 + std::abs(roots[k]))) {
                roots[k] = cplx(roots[k].real(), 0.0);
            }
        }
        bool paired[kRootsMaxDeg] = {};
        for (int k = 0; k < deg; ++k) {
            if (paired[k] || roots[k].imag() <= 0.0) {
                continue;
            }
            int best = -1;
            double best_d = 0.0;
            for (int j = 0; j < deg; ++j) {
                if (j == k || paired[j] || roots[j].imag() >= 0.0) {
                    continue;
                }
                const double dist = std::abs(roots[j] - std::conj(roots[k]));
                if (best < 0 || dist < best_d) {
                    best = j;
                    best_d = dist;
                }
            }
            if (best >= 0) {
                const cplx avg = (roots[k] + std::conj(roots[best])) * 0.5;
                roots[k] = avg;
                roots[best] = std::conj(avg);
                paired[k] = true;
                paired[best] = true;
            }
        }
    }
    return deg;
}

void factor_rational(const double* c, int deg, RationalFactors* out) {
    // Reset in place: `*out = RationalFactors{}` would build a ~400 B
    // temporary on core 0's 4 KB stack.
    out->scale = 1.0;
    out->nlin = 0;
    out->nquad = 0;
    out->nquart = 0;
    out->rest_deg = 0;
    out->rational = false;
    for (double& v : out->rest) {
        v = 0.0;
    }
    out->rest[0] = 1.0;

    int k = 0;
    while (k < deg && c[k] == 0.0) {
        ++k;
    }
    out->var_pow = k;
    int m = deg - k;

    // Working arrays in pool scratch rather than on core 0's 4 KB stack:
    // this runs under evaluate_home() -> solve()/factor() (D45).
    struct Work {
        double r[kRootsMaxDeg + 1];
        double a[kRootsMaxDeg + 1];
        cplx z[kRootsMaxDeg];
    };
    ScratchScope scope;
    auto* w = static_cast<Work*>(scope.alloc(sizeof(Work), alignof(Work)));
    if (w == nullptr) {
        // Arena full: leave the polynomial whole (the caller sees no
        // factors, and evaluate_home() reports "Too complex").
        for (int i = 0; i <= m; ++i) {
            out->rest[i] = c[k + i];
        }
        out->rest_deg = m;
        return;
    }
    double* r = w->r;
    double* a = w->a;
    for (int i = 0; i <= kRootsMaxDeg; ++i) {
        r[i] = 0.0;
        a[i] = 0.0;
    }
    for (int i = 0; i <= m; ++i) {
        r[i] = c[k + i];
    }

    double d = 1.0;
    if (!to_integers(r, m, a, &d)) {
        // Irrational coefficients: only var^k comes out; the rest is numeric.
        for (int i = 0; i <= m; ++i) {
            out->rest[i] = r[i];
        }
        out->rest_deg = m;
        out->rational = false;
        return;
    }
    out->rational = true;

    // Content and sign: make the polynomial primitive with a positive
    // leading coefficient, so every factor found is too (Gauss's lemma).
    long long g = 0;
    for (int i = 0; i <= m; ++i) {
        g = llgcd(g, static_cast<long long>(a[i]));
    }
    const double sign = a[m] < 0.0 ? -1.0 : 1.0;
    const double content = sign * static_cast<double>(g);
    for (int i = 0; i <= m; ++i) {
        a[i] /= content;
    }
    out->scale = content / d;

    while (m >= 1 && extract_linear(a, &m, out, w->z)) {
    }
    while (m >= 4 && extract_quadratic(a, &m, out, w->z)) {
    }
    while (m >= 8 && extract_quartic(a, &m, out, w->z)) {
    }
    if (m == 2) {
        // No rational root, so this quadratic is irreducible over Q.
        add_quad(out, a[2], a[1], a[0]);
        m = 0;
        a[0] = 1.0;
    }

    // Order linear factors by root value for a stable display.
    auto root_of = [&](int i) { return out->lin[i].p / out->lin[i].q; };
    for (int i = 1; i < out->nlin; ++i) {
        for (int j = i; j > 0 && root_of(j) < root_of(j - 1); --j) {
            const auto t = out->lin[j];
            out->lin[j] = out->lin[j - 1];
            out->lin[j - 1] = t;
        }
    }

    for (int i = 0; i <= m; ++i) {
        out->rest[i] = a[i];
    }
    out->rest_deg = m;
}

}  // namespace math::cas
