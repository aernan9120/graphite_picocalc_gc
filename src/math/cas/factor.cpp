#include "math/cas/factor.hpp"

#include <cmath>
#include <cstdlib>
#include <new>

#include "math/cas/expand.hpp"
#include "math/cas/poly.hpp"
#include "math/cas/roots.hpp"
#include "math/cas/simplify.hpp"

namespace math::cas {

namespace {

Expr* var_pow(char var, int p) {
    if (p == 0) {
        return Expr::num(1.0);
    }
    if (p == 1) {
        return Expr::var(var);
    }
    return Expr::pow(Expr::var(var), Expr::num(p));
}

// Rebuild an expression sum c[i]*var^i from a low-first coefficient array.
Expr* build_poly(const double* a, int deg, char var) {
    Expr* sum = nullptr;
    for (int i = 0; i <= deg; ++i) {
        if (a[i] == 0.0) {
            continue;
        }
        Expr* term = (i == 0)        ? Expr::num(a[i])
                     : (a[i] == 1.0) ? var_pow(var, i)
                                     : Expr::mul(Expr::num(a[i]), var_pow(var, i));
        sum = (sum == nullptr) ? term : Expr::add(sum, term);
    }
    return (sum == nullptr) ? Expr::num(0.0) : sum;
}

}  // namespace

Expr* factor(const Expr* expr, char var) {
    if (expr == nullptr) {
        return nullptr;
    }
    // Working state in pool scratch, not on core 0's 4 KB stack (D45).
    struct Work {
        RationalFactors rf;
        double c[kRootsMaxDeg + 1];
        cplx cc[kRootsMaxDeg + 1];
    };
    ScratchScope scope;
    auto* wp = static_cast<Work*>(scope.alloc(sizeof(Work), alignof(Work)));
    if (wp == nullptr) {
        return nullptr;
    }
    Work& w = *new (wp) Work();
    double* c = w.c;
    int deg = 0;
    // Coefficients straight from the tree (no pool use, so large factored
    // input cannot run out of arena); expand() only as the fallback.
    bool ok = poly_from_tree(expr, var, w.cc, kRootsMaxDeg, &deg);
    for (int i = 0; ok && i <= deg; ++i) {
        ok = w.cc[i].imag() == 0.0;
        c[i] = w.cc[i].real();
    }
    if (!ok) {
        Expr* f = expand(expr);
        if (f == nullptr) {
            return nullptr;
        }
        if (!poly_coeffs(f, var, c, kRootsMaxDeg, &deg) || deg < 1) {
            return simplify(f);  // not a (>=deg 1) polynomial in var
        }
    }
    if (deg < 1) {
        return simplify(build_poly(c, deg, var));
    }

    RationalFactors& rf = w.rf;
    factor_rational(c, deg, &rf);

    // Nothing to show when the polynomial is a single irreducible factor
    // with no content to pull out: return it in expanded form.
    int pieces = (rf.var_pow > 0 ? 1 : 0) + (rf.rest_deg >= 1 ? 1 : 0);
    for (int i = 0; i < rf.nlin; ++i) {
        pieces += rf.lin[i].mult;
    }
    for (int i = 0; i < rf.nquad; ++i) {
        pieces += rf.quad[i].mult;
    }
    if (pieces <= 1 && rf.scale == 1.0) {
        return simplify(build_poly(c, deg, var));  // the expanded form
    }

    Expr* result = nullptr;
    auto mul_in = [&](Expr* e, int mult) {
        if (mult > 1) {
            e = Expr::pow(e, Expr::num(mult));
        }
        result = (result == nullptr) ? e : Expr::mul(result, e);
    };
    if (rf.scale != 1.0) {
        mul_in(Expr::num(rf.scale), 1);
    }
    if (rf.var_pow > 0) {
        mul_in(var_pow(var, rf.var_pow), 1);
    }
    for (int i = 0; i < rf.nlin; ++i) {
        const auto& l = rf.lin[i];
        Expr* x = (l.q == 1.0) ? Expr::var(var) : Expr::mul(Expr::num(l.q), Expr::var(var));
        mul_in(Expr::add(x, Expr::num(-l.p)), l.mult);
    }
    for (int i = 0; i < rf.nquad; ++i) {
        const auto& q = rf.quad[i];
        const double qc[3] = {q.c, q.b, q.a};
        mul_in(build_poly(qc, 2, var), q.mult);
    }
    if (rf.rest_deg >= 1) {
        mul_in(build_poly(rf.rest, rf.rest_deg, var), 1);
    }
    if (result == nullptr) {
        result = Expr::num(rf.scale);
    }
    return simplify(result);
}

}  // namespace math::cas
