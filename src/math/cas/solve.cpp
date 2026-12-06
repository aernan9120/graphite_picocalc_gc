#include "math/cas/solve.hpp"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <new>
#include <utility>

#include "math/cas/expand.hpp"
#include "math/cas/poly.hpp"
#include "math/cas/roots.hpp"
#include "math/cas/simplify.hpp"

namespace math::cas {

namespace {

// (p/q)*pi as an expression (q != 0). p/q == 0 collapses to 0.
Expr* pi_multiple(double p, double q) {
    if (p == 0.0) {
        return Expr::num(0.0);
    }
    return Expr::mul(Expr::num(p / q), Expr::func("pi", nullptr));
}

// A known trig value and its principal inverse as a pi-multiple (p/q)*pi.
struct TrigEntry {
    double value;
    double p;
    double q;
};

// If v matches a table entry, return (p/q)*pi; otherwise the plain inverse
// call finv(c).
Expr* trig_inverse(const TrigEntry* table, int n, const char* finv, const Expr* c, double v) {
    for (int i = 0; i < n; ++i) {
        if (v == table[i].value) {
            return pi_multiple(table[i].p, table[i].q);
        }
    }
    return Expr::func(finv, c->clone());
}

// Inverse of a one-argument function applied to constant c (already simplified).
// Returns an exact pi-multiple for common trig values, else the plain inverse
// call; nullptr if the function is not invertible here.
Expr* apply_inverse(const char* name, const Expr* c) {
    const double v = c->is_num() ? c->num_val : NAN;
    if (std::strcmp(name, "sin") == 0) {
        static const TrigEntry sin_tbl[] = {
            {0, 0, 1}, {0.5, 1, 6}, {-0.5, -1, 6}, {1, 1, 2}, {-1, -1, 2}};
        return trig_inverse(sin_tbl, 5, "asin", c, v);
    }
    if (std::strcmp(name, "cos") == 0) {
        static const TrigEntry cos_tbl[] = {{1, 0, 1}, {0.5, 1, 3}, {0, 1, 2}, {-1, 1, 1}};
        return trig_inverse(cos_tbl, 4, "acos", c, v);
    }
    if (std::strcmp(name, "tan") == 0) {
        static const TrigEntry tan_tbl[] = {{0, 0, 1}, {1, 1, 4}, {-1, -1, 4}};
        return trig_inverse(tan_tbl, 3, "atan", c, v);
    }
    if (std::strcmp(name, "exp") == 0) {
        return Expr::func("ln", c->clone());
    }
    if (std::strcmp(name, "ln") == 0) {
        return Expr::func("exp", c->clone());
    }
    if (std::strcmp(name, "sqrt") == 0) {
        return Expr::pow(c->clone(), Expr::num(2.0));
    }
    return nullptr;
}

// f(x) = c with f a single invertible function of exactly `var`.
bool try_inverse(const Expr* eq, char var, SolveResult* res) {
    if (!eq->is_eq()) {
        return false;
    }
    const Expr* lhs = eq->child;
    const Expr* rhs = eq->child->next;
    const Expr* g = nullptr;
    const Expr* cst = nullptr;
    if (lhs->contains(var) && !rhs->contains(var)) {
        g = lhs;
        cst = rhs;
    } else if (rhs->contains(var) && !lhs->contains(var)) {
        g = rhs;
        cst = lhs;
    } else {
        return false;
    }
    if (!g->is_func() || g->child == nullptr || !g->child->is_var() || g->child->var_name != var) {
        return false;
    }
    Expr* c = simplify(cst);
    Expr* sol = (c != nullptr) ? apply_inverse(g->func_name, c) : nullptr;
    if (sol == nullptr) {
        return false;
    }
    res->solutions[0] = simplify(sol);
    res->count = 1;
    res->exact = true;
    return true;
}

// Collects solutions with their numeric values so they can be ordered
// (real roots ascending, then complex) and de-duplicated.
struct RootList {
    Expr* expr[8];
    double re[8];
    double im[8];
    int n = 0;
    bool numeric = false;   // any root only known approximately
    bool complex = false;   // any non-real root (shown or suppressed)
    bool allow_complex = true;

    void add(Expr* e, double r, double i) {
        if (i != 0.0) {
            complex = true;
            if (!allow_complex) {
                return;
            }
        }
        for (int k = 0; k < n; ++k) {
            const double scale = 1.0 + std::fabs(r) + std::fabs(i);
            if (std::fabs(re[k] - r) < 1e-9 * scale && std::fabs(im[k] - i) < 1e-9 * scale) {
                return;  // repeated root: list once
            }
        }
        if (n < 8 && e != nullptr) {
            expr[n] = e;
            re[n] = r;
            im[n] = i;
            ++n;
        }
    }

    void sort() {
        for (int a = 1; a < n; ++a) {
            for (int b = a; b > 0 && before(b, b - 1); --b) {
                std::swap(expr[b], expr[b - 1]);
                std::swap(re[b], re[b - 1]);
                std::swap(im[b], im[b - 1]);
            }
        }
    }

    bool before(int a, int b) const {
        const bool ra = im[a] == 0.0;
        const bool rb = im[b] == 0.0;
        if (ra != rb) {
            return ra;
        }
        if (re[a] != re[b]) {
            return re[a] < re[b];
        }
        return im[a] > im[b];
    }
};

// Round to 10 significant digits (the calculator's display precision) so
// numeric roots print without floating-point noise.
double round10(double v) {
    if (v == 0.0 || !std::isfinite(v)) {
        return v;
    }
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%.10g", v);
    return std::strtod(buf, nullptr);
}

Expr* complex_num(double re, double im) {
    if (im == 0.0) {
        return Expr::num(re);
    }
    Expr* imag = Expr::mul(Expr::num(im), Expr::var('i'));
    return simplify(re == 0.0 ? imag : Expr::add(Expr::num(re), imag));
}

// Numeric roots of a polynomial, with each cluster from a repeated root
// (spread by ~eps^(1/m) for multiplicity m) merged into its mean, which is
// accurate even though the individual roots are not.
void add_numeric(RootList* roots, cplx z);

void add_numeric_all(RootList* roots, cplx* z, int n) {
    bool used[kRootsMaxDeg] = {};
    for (int i = 0; i < n; ++i) {
        if (used[i]) {
            continue;
        }
        cplx sum = z[i];
        int count = 1;
        for (int j = i + 1; j < n; ++j) {
            if (!used[j] && std::abs(z[j] - z[i]) < 1e-6 * (1.0 + std::abs(z[i]))) {
                used[j] = true;
                sum += z[j];
                ++count;
            }
        }
        add_numeric(roots, sum / static_cast<double>(count));
    }
}

void add_numeric(RootList* roots, cplx z) {
    const double scale = 1.0 + std::abs(z);
    double re = std::fabs(z.real()) < 1e-12 * scale ? 0.0 : round10(z.real());
    double im = std::fabs(z.imag()) < 1e-12 * scale ? 0.0 : round10(z.imag());
    roots->numeric = true;
    roots->add(complex_num(re, im), re, im);
}

// sqrt(disc) as s*sqrt(rad) with rad square-free, for an integer disc > 0.
// Returns false (leaving s=1, rad=disc) when disc is not a usable integer.
bool split_surd(double disc, double* s, double* rad) {
    *s = 1.0;
    *rad = disc;
    if (disc != std::floor(disc) || disc > 1e12) {
        return false;
    }
    auto v = static_cast<long long>(disc);
    long long out = 1;
    for (long long f = 2; f * f <= v && f <= 1000; ++f) {
        while (v % (f * f) == 0) {
            v /= f * f;
            out *= f;
        }
    }
    *s = static_cast<double>(out);
    *rad = static_cast<double>(v);
    return true;
}

// re + sign * coeff * sqrt(rad) [* i], with coeff = s / (2a).
Expr* surd_root(double re, double sign, double abs_disc, double inv2a, bool imag) {
    double s = 1.0;
    double rad = abs_disc;
    split_surd(abs_disc, &s, &rad);
    double coeff = sign * s * inv2a;
    const double root = std::sqrt(rad);
    const bool rational = rad == 1.0 || std::fabs(root - std::round(root)) < 1e-9;
    if (rational) {
        coeff *= std::round(root);
    }
    Expr* part = Expr::num(coeff);
    if (!rational) {
        part = Expr::mul(part, Expr::func("sqrt", Expr::num(rad)));
    }
    if (imag) {
        part = Expr::mul(part, Expr::var('i'));
    }
    return simplify(re == 0.0 ? part : Expr::add(Expr::num(re), part));
}

void solve_quadratic(double a, double b, double c, RootList* roots) {
    const double disc = b * b - 4.0 * a * c;
    const double inv2a = 1.0 / (2.0 * a);
    const double re = -b * inv2a;
    if (disc == 0.0) {
        roots->add(Expr::num(re), re, 0.0);
        return;
    }
    const double half = std::sqrt(std::fabs(disc)) * std::fabs(inv2a);
    if (disc > 0.0) {
        roots->add(surd_root(re, 1.0, disc, inv2a, false), re + half, 0.0);
        roots->add(surd_root(re, -1.0, disc, inv2a, false), re - half, 0.0);
        return;
    }
    roots->add(surd_root(re, 1.0, -disc, inv2a, true), re, half);
    roots->add(surd_root(re, -1.0, -disc, inv2a, true), re, -half);
}

void solve_numeric_rest(const double* r, int deg, RootList* roots) {
    if (deg == 1) {
        const double x = -r[0] / r[1];
        roots->add(Expr::num(x), x, 0.0);
        return;
    }
    if (deg == 2) {
        solve_quadratic(r[2], r[1], r[0], roots);
        return;
    }
    struct Work {
        cplx c[kRootsMaxDeg + 1];
        cplx z[kRootsMaxDeg];
    };
    ScratchScope scope;
    auto* w = static_cast<Work*>(scope.alloc(sizeof(Work), alignof(Work)));
    if (w == nullptr) {
        return;
    }
    for (int i = 0; i <= deg; ++i) {
        w->c[i] = r[i];
    }
    add_numeric_all(roots, w->z, numeric_roots(w->c, deg, w->z));
}

void solve_real_poly(const double* c, int deg, RootList* roots) {
    ScratchScope scope;
    auto* rfp = static_cast<RationalFactors*>(
        scope.alloc(sizeof(RationalFactors), alignof(RationalFactors)));
    if (rfp == nullptr) {
        return;
    }
    RationalFactors& rf = *new (rfp) RationalFactors();
    factor_rational(c, deg, &rf);
    if (rf.var_pow > 0) {
        roots->add(Expr::num(0.0), 0.0, 0.0);
    }
    for (int i = 0; i < rf.nlin; ++i) {
        const double x = rf.lin[i].p / rf.lin[i].q;
        roots->add(Expr::num(x), x, 0.0);
    }
    for (int i = 0; i < rf.nquad; ++i) {
        solve_quadratic(rf.quad[i].a, rf.quad[i].b, rf.quad[i].c, roots);
    }
    if (rf.rest_deg >= 1) {
        solve_numeric_rest(rf.rest, rf.rest_deg, roots);
    }
}

}  // namespace

SolveResult solve(const Expr* equation, char var, bool allow_complex) {
    SolveResult res;
    if (equation == nullptr) {
        return res;
    }

    // Inverse-function isolation: f(x) = c.
    if (try_inverse(equation, var, &res)) {
        return res;
    }

    // Move everything to one side: f = lhs - rhs (or the bare expression).
    Expr* f = nullptr;
    if (equation->is_eq()) {
        f = Expr::add(equation->child->clone(), Expr::neg(equation->child->next->clone()));
    } else {
        f = equation->clone();
    }
    if (f == nullptr) {
        return res;
    }

    // Working state in pool scratch, not on core 0's 4 KB stack (D45).
    struct Work {
        RootList roots;
        cplx cc[kRootsMaxDeg + 1];
        double c[kRootsMaxDeg + 1];
        cplx z[kRootsMaxDeg];
    };
    ScratchScope scope;
    auto* wp = static_cast<Work*>(scope.alloc(sizeof(Work), alignof(Work)));
    if (wp == nullptr) {
        return res;
    }
    Work& w = *new (wp) Work();
    RootList& roots = w.roots;
    roots.allow_complex = allow_complex;
    int deg = 0;
    // Coefficients straight from the tree first: no pool use, so factored
    // input like (x^2+x-4)(x^3-2x^2+x+1) = 0 cannot hit "Too complex".
    // expand() is the fallback for shapes the tree walk does not take.
    bool ok = poly_from_tree(f, var, w.cc, kRootsMaxDeg, &deg);
    if (!ok) {
        Expr* ex = expand(f);
        ok = ex != nullptr && poly_coeffs_complex(ex, var, w.cc, kRootsMaxDeg, &deg);
    }
    if (!ok) {
        return res;  // not a polynomial (numeric fallback is UI-layer)
    }
    bool real = true;
    for (int i = 0; i <= deg; ++i) {
        real = real && w.cc[i].imag() == 0.0;
    }
    if (deg >= 1 && real) {
        for (int i = 0; i <= deg; ++i) {
            w.c[i] = w.cc[i].real();
        }
        solve_real_poly(w.c, deg, &roots);
    } else if (deg >= 1) {
        // Complex coefficients (an i in the equation): numeric roots only.
        add_numeric_all(&roots, w.z, numeric_roots(w.cc, deg, w.z));
    }
    roots.sort();
    for (int i = 0; i < roots.n; ++i) {
        res.solutions[i] = roots.expr[i];
    }
    res.count = roots.n;
    res.complex = roots.complex;
    res.exact = !roots.numeric;
    return res;
}

}  // namespace math::cas
