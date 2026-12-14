#include "math/cas/factor.hpp"

#include <cmath>
#include <cstdlib>
#include <numeric>
#include <new>
#include <utility>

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

// Divide n[0..*nd] by f[0..fd] if it leaves no remainder (to rounding):
// the quotient replaces n. Coefficients are small rationals from the user,
// so the tolerance only has to absorb floating-point division noise.
bool divide_exact(double* n, int* nd, const double* f, int fd) {
    if (fd > *nd || fd < 1) {
        return false;
    }
    double r[kRootsMaxDeg + 1];
    double q[kRootsMaxDeg + 1] = {};
    double scale = 0.0;
    for (int i = 0; i <= *nd; ++i) {
        r[i] = n[i];
        scale = std::fmax(scale, std::fabs(n[i]));
    }
    for (int i = *nd; i >= fd; --i) {
        const double coef = r[i] / f[fd];
        q[i - fd] = coef;
        for (int k = 0; k <= fd; ++k) {
            r[i - fd + k] -= coef * f[k];
        }
    }
    for (int i = 0; i < fd; ++i) {
        if (std::fabs(r[i]) > 1e-9 * (1.0 + scale)) {
            return false;
        }
    }
    *nd -= fd;
    for (int i = 0; i <= *nd; ++i) {
        // Snap the noise off whole numbers, so 2.0000000000000004 shows as 2.
        n[i] = std::fabs(q[i] - std::round(q[i])) < 1e-9 ? std::round(q[i]) : q[i];
    }
    return true;
}

}  // namespace

namespace {

// A factor below the bar: b^-k, k a positive whole number, b not a number.
bool denominator_factor(const Expr* f, const Expr** base, double* k) {
    if (!f->is_pow() || f->child->is_num() || !f->child->next->is_num()) {
        return false;
    }
    const double e = f->child->next->num_val;
    if (e >= 0.0 || e != std::floor(e)) {
        return false;
    }
    *base = f->child;
    *k = -e;
    return true;
}

// The power of `base` below the bar in one term (0 when it has none).
double denominator_power(const Expr* term, const Expr* base) {
    const Expr* b = nullptr;
    double k = 0.0;
    for (const Expr* f = term->is_mul() ? term->child : term; f != nullptr;
         f = term->is_mul() ? f->next : nullptr) {
        if (denominator_factor(f, &b, &k) && b->equals(base)) {
            return k;
        }
    }
    return 0.0;
}

constexpr int kMaxDenominators = 16;

}  // namespace

Expr* comdenom(const Expr* expr) {
    if (expr == nullptr || !expr->is_add()) {
        return nullptr;
    }
    // The least common multiple: each base at its highest power.
    const Expr* bases[kMaxDenominators];
    double powers[kMaxDenominators];
    int nb = 0;
    for (const Expr* t = expr->child; t != nullptr; t = t->next) {
        for (const Expr* f = t->is_mul() ? t->child : t; f != nullptr;
             f = t->is_mul() ? f->next : nullptr) {
            const Expr* b = nullptr;
            double k = 0.0;
            if (!denominator_factor(f, &b, &k)) {
                continue;
            }
            int i = 0;
            while (i < nb && !bases[i]->equals(b)) {
                ++i;
            }
            if (i == nb) {
                if (nb == kMaxDenominators) {
                    return nullptr;
                }
                bases[nb] = b;
                powers[nb++] = k;
            } else if (k > powers[i]) {
                powers[i] = k;
            }
        }
    }
    if (nb == 0) {
        return nullptr;
    }
    // Each term times what its own denominator lacks of the multiple.
    Expr* num = nullptr;
    for (const Expr* t = expr->child; t != nullptr; t = t->next) {
        Expr* term = nullptr;
        for (const Expr* f = t->is_mul() ? t->child : t; f != nullptr;
             f = t->is_mul() ? f->next : nullptr) {
            const Expr* b = nullptr;
            double k = 0.0;
            if (!denominator_factor(f, &b, &k)) {
                term = term == nullptr ? f->clone() : Expr::mul(term, f->clone());
            }
        }
        if (term == nullptr) {
            term = Expr::num(1.0);
        }
        for (int i = 0; i < nb; ++i) {
            const double lack = powers[i] - denominator_power(t, bases[i]);
            if (lack > 0.0) {
                Expr* b = bases[i]->clone();
                term = Expr::mul(term, lack == 1.0 ? b : Expr::pow(b, Expr::num(lack)));
            }
        }
        num = num == nullptr ? term : Expr::add(num, term);
    }
    Expr* den = nullptr;
    for (int i = 0; i < nb; ++i) {
        Expr* b = bases[i]->clone();
        Expr* p = powers[i] == 1.0 ? b : Expr::pow(b, Expr::num(powers[i]));
        den = den == nullptr ? p : Expr::mul(den, p);
    }
    Expr* top = expand(num);
    if (top == nullptr || den == nullptr) {
        return nullptr;
    }
    return simplify(Expr::mul(top, Expr::pow(den, Expr::num(-1.0))));
}

namespace {
// Split a (common-denominator) expression at the bar.
void split_bar(const Expr* expr, Expr** num, Expr** den) {
    *num = nullptr;
    *den = nullptr;
    const Expr* e = expr;
    Expr* combined = comdenom(expr);
    if (combined != nullptr) {
        e = combined;
    }
    for (const Expr* f = e->is_mul() ? e->child : e; f != nullptr;
         f = e->is_mul() ? f->next : nullptr) {
        const Expr* b = nullptr;
        double k = 0.0;
        if (denominator_factor(f, &b, &k)) {
            Expr* p = k == 1.0 ? b->clone() : Expr::pow(b->clone(), Expr::num(k));
            *den = *den == nullptr ? p : Expr::mul(*den, p);
        } else {
            *num = *num == nullptr ? f->clone() : Expr::mul(*num, f->clone());
        }
    }
    if (*num == nullptr) {
        *num = Expr::num(1.0);
    }
    if (*den == nullptr) {
        *den = Expr::num(1.0);
    }
}
}  // namespace

Expr* numer(const Expr* expr) {
    Expr* n = nullptr;
    Expr* d = nullptr;
    split_bar(expr, &n, &d);
    return simplify(n);
}

Expr* denom(const Expr* expr) {
    Expr* n = nullptr;
    Expr* d = nullptr;
    split_bar(expr, &n, &d);
    return simplify(d);
}

Expr* cancel(const Expr* expr, char var) {
    if (expr == nullptr || !expr->contains(var)) {
        return nullptr;
    }
    // Split into numerator and denominator: factors b^-k go below the bar.
    Expr* num = nullptr;
    Expr* den = nullptr;
    auto take = [&](const Expr* f) {
        if (f->is_pow() && f->child->next->is_num() && f->child->next->num_val < 0.0 &&
            f->child->next->num_val == std::floor(f->child->next->num_val)) {
            Expr* b = f->child->clone();
            const double k = -f->child->next->num_val;
            Expr* piece = k == 1.0 ? b : Expr::pow(b, Expr::num(k));
            den = den == nullptr ? piece : Expr::mul(den, piece);
        } else {
            num = num == nullptr ? f->clone() : Expr::mul(num, f->clone());
        }
    };
    if (expr->is_mul()) {
        for (const Expr* c = expr->child; c != nullptr; c = c->next) {
            take(c);
        }
    } else {
        take(expr);
    }
    if (den == nullptr || !den->contains(var)) {
        return nullptr;
    }
    if (num == nullptr) {
        num = Expr::num(1.0);
    }

    struct Work {
        RationalFactors rf;
        cplx cc[kRootsMaxDeg + 1];
        double n[kRootsMaxDeg + 1];
        double d[kRootsMaxDeg + 1];
    };
    ScratchScope scope;
    auto* wp = static_cast<Work*>(scope.alloc(sizeof(Work), alignof(Work)));
    if (wp == nullptr) {
        return nullptr;
    }
    Work& w = *new (wp) Work();
    int nd = 0;
    int dd = 0;
    auto real_poly = [&](const Expr* e, double* out, int* deg) {
        if (!poly_from_tree(e, var, w.cc, kRootsMaxDeg, deg)) {
            return false;
        }
        for (int i = 0; i <= *deg; ++i) {
            if (w.cc[i].imag() != 0.0) {
                return false;
            }
            out[i] = w.cc[i].real();
        }
        return true;
    };
    if (!real_poly(num, w.n, &nd) || !real_poly(den, w.d, &dd) || dd < 1) {
        return nullptr;
    }

    // Every rational factor of the denominator, tried against the numerator
    // as often as it occurs.
    factor_rational(w.d, dd, &w.rf);
    const RationalFactors& rf = w.rf;
    bool cancelled = false;
    auto try_factor = [&](const double* f, int fd, int mult) {
        for (int m = 0; m < mult; ++m) {
            if (!divide_exact(w.n, &nd, f, fd)) {
                return;
            }
            divide_exact(w.d, &dd, f, fd);  // a factor of d by construction
            cancelled = true;
        }
    };
    for (int i = 0; i < rf.var_pow; ++i) {
        const double f[2] = {0.0, 1.0};
        try_factor(f, 1, 1);
    }
    for (int i = 0; i < rf.nlin; ++i) {
        const double f[2] = {-rf.lin[i].p, rf.lin[i].q};
        try_factor(f, 1, rf.lin[i].mult);
    }
    for (int i = 0; i < rf.nquad; ++i) {
        const double f[3] = {rf.quad[i].c, rf.quad[i].b, rf.quad[i].a};
        try_factor(f, 2, rf.quad[i].mult);
    }
    for (int i = 0; i < rf.nquart; ++i) {
        try_factor(rf.quart[i].c, 4, rf.quart[i].mult);
    }
    if (rf.rest_deg >= 1) {
        try_factor(rf.rest, rf.rest_deg, 1);
    }
    if (!cancelled) {
        return nullptr;
    }
    // Whole-number coefficients: divide out what top and bottom share, so
    // (2x+2)/4 reads (x+1)/2. A negative leading coefficient below moves up.
    long long g = 0;
    bool whole = true;
    for (int i = 0; i <= nd && whole; ++i) {
        whole = w.n[i] == std::round(w.n[i]) && std::fabs(w.n[i]) < 1e15;
        g = whole ? std::gcd(g, std::llabs(static_cast<long long>(w.n[i]))) : g;
    }
    for (int i = 0; i <= dd && whole; ++i) {
        whole = w.d[i] == std::round(w.d[i]) && std::fabs(w.d[i]) < 1e15;
        g = whole ? std::gcd(g, std::llabs(static_cast<long long>(w.d[i]))) : g;
    }
    if (whole && g > 1) {
        for (int i = 0; i <= nd; ++i) {
            w.n[i] /= static_cast<double>(g);
        }
        for (int i = 0; i <= dd; ++i) {
            w.d[i] /= static_cast<double>(g);
        }
    }
    if (w.d[dd] < 0.0) {
        for (int i = 0; i <= nd; ++i) {
            w.n[i] = -w.n[i];
        }
        for (int i = 0; i <= dd; ++i) {
            w.d[i] = -w.d[i];
        }
    }
    Expr* top = build_poly(w.n, nd, var);
    if (dd == 0 && w.d[0] == 1.0) {
        return simplify(top);
    }
    return simplify(Expr::mul(top, Expr::pow(build_poly(w.d, dd, var), Expr::num(-1.0))));
}

namespace {

bool g_radicals = false;
bool g_complex = false;

// sqrt(disc) = s*sqrt(rad), rad square-free (disc a positive whole number).
void split_root(double disc, double* s, double* rad) {
    *s = 1.0;
    *rad = disc;
    if (disc != std::floor(disc) || disc > 1e12) {
        return;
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
}

// var - (re + sign*k*sqrt(rad)[*i]): one radical linear factor.
Expr* radical_factor(char var, double re, double sign, double k, double rad, bool imag) {
    Expr* part = Expr::mul(Expr::num(-sign * k), Expr::func("sqrt", Expr::num(rad)));
    if (imag) {
        part = Expr::mul(part, Expr::var('i'));
    }
    Expr* f = Expr::add(Expr::var(var), part);
    return re == 0.0 ? f : Expr::add(f, Expr::num(-re));
}

// Letters in e other than var (and the constants e, i).
bool has_other_letters(const Expr* e, char var) {
    for (char l = 'a'; l <= 'z'; ++l) {
        if (l != var && l != 'e' && l != 'i' && e->contains(l)) {
            return true;
        }
    }
    return false;
}

// ---- Several letters ---------------------------------------------------------
//
// A sum of monomials c * a^p * b^q ...: the common factor (number and
// lowest powers) comes out; what is left, when it has two letters and is
// homogeneous (every term of the same total degree), factors like a
// polynomial in one: x^2 + 2xy + y^2 is y^2 * (t^2 + 2t + 1), t = x/y.

struct Monomial {
    double c;
    signed char p[26];
};

bool to_monomial(const Expr* t, Monomial* m) {
    m->c = 1.0;
    for (signed char& v : m->p) {
        v = 0;
    }
    for (const Expr* f = t->is_mul() ? t->child : t; f != nullptr;
         f = t->is_mul() ? f->next : nullptr) {
        if (f->is_num()) {
            m->c *= f->num_val;
            continue;
        }
        const Expr* b = f;
        double k = 1.0;
        if (f->is_pow()) {
            b = f->child;
            if (!f->child->next->is_num()) {
                return false;
            }
            k = f->child->next->num_val;
        }
        if (!b->is_var() || b->var_name < 'a' || b->var_name > 'z' || b->var_name == 'e' ||
            b->var_name == 'i' || k < 0.0 || k != std::floor(k) || k > 60.0) {
            return false;
        }
        m->p[b->var_name - 'a'] += static_cast<signed char>(k);
    }
    return true;
}

Expr* monomial_expr(const signed char* p) {
    Expr* out = nullptr;
    for (int l = 0; l < 26; ++l) {
        if (p[l] == 0) {
            continue;
        }
        Expr* v = Expr::var(static_cast<char>('a' + l));
        Expr* f = p[l] == 1 ? v : Expr::pow(v, Expr::num(p[l]));
        out = out == nullptr ? f : Expr::mul(out, f);
    }
    return out;
}

// Each factor of f (a polynomial in u) of degree m becomes homogeneous in
// u and w: sum c_j u^j w^(m-j).
Expr* homogenize(const Expr* f, char u, char w) {
    if (!f->contains(u)) {
        return f->clone();
    }
    if (f->is_mul()) {
        Expr* out = nullptr;
        for (const Expr* c = f->child; c != nullptr; c = c->next) {
            Expr* h = homogenize(c, u, w);
            if (h == nullptr) {
                return nullptr;
            }
            out = out == nullptr ? h : Expr::mul(out, h);
        }
        return out;
    }
    if (f->is_pow() && f->child->next->is_num() && f->child->contains(u) && !f->child->is_var()) {
        Expr* b = homogenize(f->child, u, w);
        return b == nullptr ? nullptr : Expr::pow(b, f->child->next->clone());
    }
    // In the pool, not on core 0's 4 KB stack (this recurses).
    auto* cc = static_cast<cplx*>(g_cas_pool.alloc_raw(sizeof(cplx) * (kRootsMaxDeg + 1), alignof(cplx)));
    int m = 0;
    if (cc == nullptr || !poly_from_tree(f, u, cc, kRootsMaxDeg, &m)) {
        return nullptr;
    }
    if (m <= 1 && cc[0].real() == 0.0) {
        return f->clone();  // c*u: nothing to fill in
    }
    Expr* sum = nullptr;
    for (int j = m; j >= 0; --j) {
        const double c = cc[j].real();
        if (c == 0.0) {
            continue;
        }
        signed char p[26] = {};
        p[u - 'a'] = static_cast<signed char>(j);
        p[w - 'a'] = static_cast<signed char>(m - j);
        Expr* mono = monomial_expr(p);
        Expr* t = mono == nullptr ? Expr::num(c) : c == 1.0 ? mono : Expr::mul(Expr::num(c), mono);
        sum = sum == nullptr ? t : Expr::add(sum, t);
    }
    return sum;
}

Expr* factor_letters(const Expr* expr, char var) {
    Expr* ex = expand(expr);
    if (ex == nullptr) {
        return nullptr;
    }
    constexpr int kMaxTerms = 48;
    auto* terms = static_cast<Monomial*>(
        g_cas_pool.alloc_raw(sizeof(Monomial) * kMaxTerms, alignof(Monomial)));
    if (terms == nullptr) {
        return nullptr;
    }
    int n = 0;
    for (const Expr* t = ex->is_add() ? ex->child : ex; t != nullptr;
         t = ex->is_add() ? t->next : nullptr) {
        if (n == kMaxTerms || !to_monomial(t, &terms[n])) {
            return nullptr;
        }
        ++n;
    }
    if (n < 2) {
        return nullptr;
    }
    // The common factor.
    signed char low[26];
    for (int l = 0; l < 26; ++l) {
        low[l] = terms[0].p[l];
        for (int i = 1; i < n; ++i) {
            low[l] = terms[i].p[l] < low[l] ? terms[i].p[l] : low[l];
        }
    }
    long long g = 0;
    bool whole = true;
    for (int i = 0; i < n && whole; ++i) {
        whole = terms[i].c == std::floor(terms[i].c) && std::fabs(terms[i].c) < 1e15;
        g = whole ? std::gcd(g, std::llabs(static_cast<long long>(terms[i].c))) : g;
    }
    double content = whole && g > 1 ? static_cast<double>(g) : 1.0;
    if (terms[0].c < 0.0) {
        content = -content;
    }
    int letters = 0;
    char u = 0;
    char w = 0;
    for (int i = 0; i < n; ++i) {
        terms[i].c /= content;
        for (int l = 0; l < 26; ++l) {
            terms[i].p[l] = static_cast<signed char>(terms[i].p[l] - low[l]);
        }
    }
    for (int l = 0; l < 26; ++l) {
        bool used = false;
        for (int i = 0; i < n && !used; ++i) {
            used = terms[i].p[l] != 0;
        }
        if (used) {
            ++letters;
            const char c = static_cast<char>('a' + l);
            // var first, so x^2 + 2xy + y^2 factors in x.
            if (u == 0 || c == var) {
                if (u != 0 && w == 0) {
                    w = u;
                }
                u = c;
            } else if (w == 0) {
                w = c;
            }
        }
    }
    Expr* rest = nullptr;
    if (letters == 2) {
        int deg = -1;
        bool homogeneous = true;
        for (int i = 0; i < n && homogeneous; ++i) {
            int d = 0;
            for (signed char v : terms[i].p) {
                d += v;
            }
            homogeneous = deg < 0 || d == deg;
            deg = d;
        }
        if (homogeneous && deg <= kRootsMaxDeg) {
            double c[kRootsMaxDeg + 1] = {};
            for (int i = 0; i < n; ++i) {
                c[terms[i].p[u - 'a']] += terms[i].c;
            }
            Expr* f = factor(build_poly(c, deg, u), u);
            rest = f == nullptr ? nullptr : homogenize(f, u, w);
        }
    }
    if (rest == nullptr) {
        for (int i = 0; i < n; ++i) {
            Expr* mono = monomial_expr(terms[i].p);
            Expr* t = mono == nullptr ? Expr::num(terms[i].c)
                      : terms[i].c == 1.0 ? mono
                                          : Expr::mul(Expr::num(terms[i].c), mono);
            rest = rest == nullptr ? t : Expr::add(rest, t);
        }
    }
    Expr* out = rest;
    if (Expr* m = monomial_expr(low)) {
        out = Expr::mul(m, out);
    }
    if (content != 1.0) {
        out = Expr::mul(Expr::num(content), out);
    }
    return simplify(out);
}

}  // namespace

void set_factor_radicals(bool on) {
    g_radicals = on;
}

bool factor_radicals() {
    return g_radicals;
}

void set_factor_complex(bool complex) {
    g_complex = complex;
}

Expr* factor(const Expr* expr, char var) {
    if (expr == nullptr) {
        return nullptr;
    }
    if (has_other_letters(expr, var)) {
        if (Expr* r = factor_letters(expr, var)) {
            return r;
        }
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
        const auto& q = rf.quad[i];
        const double disc = q.b * q.b - 4.0 * q.a * q.c;
        // In RADICAL mode a quadratic that splits counts as two pieces.
        const bool splits = g_radicals && (disc > 0.0 || g_complex);
        pieces += q.mult * (splits ? 2 : 1);
    }
    for (int i = 0; i < rf.nquart; ++i) {
        pieces += rf.quart[i].mult;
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
        const double disc = q.b * q.b - 4.0 * q.a * q.c;
        if (g_radicals && (disc > 0.0 || g_complex)) {
            // RADICAL mode: a*(x - r1)*(x - r2), r = (-b +- sqrt(disc)) / (2a).
            double s = 1.0;
            double rad = std::fabs(disc);
            split_root(std::fabs(disc), &s, &rad);
            const double re = -q.b / (2.0 * q.a);
            const double k = s / (2.0 * q.a);
            if (q.a != 1.0) {
                mul_in(Expr::num(std::pow(q.a, q.mult)), 1);
            }
            mul_in(radical_factor(var, re, -1.0, k, rad, disc < 0.0), q.mult);
            mul_in(radical_factor(var, re, 1.0, k, rad, disc < 0.0), q.mult);
            continue;
        }
        const double qc[3] = {q.c, q.b, q.a};
        mul_in(build_poly(qc, 2, var), q.mult);
    }
    for (int i = 0; i < rf.nquart; ++i) {
        mul_in(build_poly(rf.quart[i].c, 4, var), rf.quart[i].mult);
    }
    if (rf.rest_deg >= 1) {
        mul_in(build_poly(rf.rest, rf.rest_deg, var), 1);
    }
    if (result == nullptr) {
        result = Expr::num(rf.scale);
    }
    return simplify(result);
}

namespace {

// Split a product into the part above the bar and the part below
// (b^-k factors, k whole), both as expressions; den nullptr if none.
void split_quotient(const Expr* e, Expr** num, Expr** den) {
    *num = nullptr;
    *den = nullptr;
    for (const Expr* f = e->is_mul() ? e->child : e; f != nullptr;
         f = e->is_mul() ? f->next : nullptr) {
        if (f->is_pow() && f->child->next->is_num() && f->child->next->num_val < 0.0 &&
            f->child->next->num_val == std::floor(f->child->next->num_val)) {
            const double k = -f->child->next->num_val;
            Expr* p = k == 1.0 ? f->child->clone() : Expr::pow(f->child->clone(), Expr::num(k));
            *den = *den == nullptr ? p : Expr::mul(*den, p);
        } else {
            *num = *num == nullptr ? f->clone() : Expr::mul(*num, f->clone());
        }
    }
    if (*num == nullptr) {
        *num = Expr::num(1.0);
    }
}

// Real polynomial coefficients of e in var, low-first.
bool real_coeffs(const Expr* e, char var, double* out, int* deg) {
    cplx cc[kRootsMaxDeg + 1];
    if (!poly_from_tree(e, var, cc, kRootsMaxDeg, deg)) {
        return false;
    }
    for (int i = 0; i <= *deg; ++i) {
        if (cc[i].imag() != 0.0) {
            return false;
        }
        out[i] = cc[i].real();
    }
    return true;
}

double clean(double v) {
    const double r = std::round(v);
    if (std::fabs(v - r) < 1e-9 * (1.0 + std::fabs(v))) {
        return r;
    }
    // Small-denominator rationals (A = 1/3): snap them too.
    for (int q = 2; q <= 1000; ++q) {
        const double p = std::round(v * q);
        if (std::fabs(v * q - p) < 1e-9 * (1.0 + std::fabs(v * q))) {
            return p / q;
        }
    }
    return v;
}

}  // namespace

PartialFractions* partial_fractions(const Expr* expr, char var) {
    if (expr == nullptr) {
        return nullptr;
    }
    Expr* num = nullptr;
    Expr* den = nullptr;
    split_quotient(expr, &num, &den);
    if (den == nullptr || !den->contains(var)) {
        return nullptr;
    }
    struct Work {
        RationalFactors rf;
        double n[kRootsMaxDeg + 1];
        double d[kRootsMaxDeg + 1];
        double m[kRootsMaxDeg][kRootsMaxDeg + 1];  // augmented system
        double t[kRootsMaxDeg + 1];
    };
    ScratchScope scope;
    auto* wp = static_cast<Work*>(scope.alloc(sizeof(Work), alignof(Work)));
    auto* out = static_cast<PartialFractions*>(
        g_cas_pool.alloc_raw(sizeof(PartialFractions), alignof(PartialFractions)));
    if (wp == nullptr || out == nullptr) {
        return nullptr;
    }
    Work& w = *new (wp) Work();
    new (out) PartialFractions();
    int nd = 0;
    int dd = 0;
    if (!real_coeffs(num, var, w.n, &nd) || !real_coeffs(den, var, w.d, &dd) || dd < 1) {
        return nullptr;
    }

    // N = Q*D + R.
    if (nd >= dd) {
        out->quotient_deg = nd - dd;
        for (int i = nd; i >= dd; --i) {
            const double c = w.n[i] / w.d[dd];
            out->quotient[i - dd] = clean(c);
            for (int k = 0; k <= dd; ++k) {
                w.n[i - dd + k] -= c * w.d[k];
            }
        }
        nd = dd - 1;
    }

    factor_rational(w.d, dd, &w.rf);
    const RationalFactors& rf = w.rf;
    if (rf.nquart > 0 || rf.rest_deg >= 1) {
        return nullptr;  // a factor of degree > 2: no simple decomposition
    }
    // One basis term per unknown: A/(f)^j, and B*x/(f)^j, C/(f)^j for
    // quadratics; its column is D/(f)^j (times x for B).
    auto add_factor = [&](const double* f, int fd, int mult) {
        for (int j = 1; j <= mult; ++j) {
            if (out->n >= 16) {
                return false;
            }
            auto& p = out->piece[out->n++];
            p.quadratic = fd == 2;
            p.f[0] = f[0];
            p.f[1] = f[1];
            p.f[2] = fd == 2 ? f[2] : 0.0;
            p.power = j;
        }
        return true;
    };
    if (rf.var_pow > 0) {  // x itself, as a factor of multiplicity var_pow
        const double f[2] = {0.0, 1.0};
        add_factor(f, 1, rf.var_pow);
    }
    for (int i = 0; i < rf.nlin; ++i) {
        const double f[2] = {-rf.lin[i].p, rf.lin[i].q};
        if (!add_factor(f, 1, rf.lin[i].mult)) {
            return nullptr;
        }
    }
    for (int i = 0; i < rf.nquad; ++i) {
        const double f[3] = {rf.quad[i].c, rf.quad[i].b, rf.quad[i].a};
        if (!add_factor(f, 2, rf.quad[i].mult)) {
            return nullptr;
        }
    }
    // Columns.
    int col = 0;
    for (int k = 0; k < out->n; ++k) {
        const auto& p = out->piece[k];
        const int fd = p.quadratic ? 2 : 1;
        // D / f^power, by repeated exact division.
        double q[kRootsMaxDeg + 1];
        int qd = dd;
        for (int i = 0; i <= dd; ++i) {
            q[i] = w.d[i];
        }
        for (int r = 0; r < p.power; ++r) {
            if (!divide_exact(q, &qd, p.f, fd)) {
                return nullptr;
            }
        }
        for (int i = 0; i < dd; ++i) {
            w.m[i][col] = i <= qd ? q[i] : 0.0;
        }
        ++col;
        if (p.quadratic) {
            for (int i = 0; i < dd; ++i) {
                w.m[i][col] = i >= 1 && i - 1 <= qd ? q[i - 1] : 0.0;
            }
            ++col;
        }
    }
    if (col != dd) {
        return nullptr;
    }
    for (int i = 0; i < dd; ++i) {
        w.m[i][dd] = i <= nd ? w.n[i] : 0.0;
    }
    // Gaussian elimination with partial pivoting.
    for (int c = 0; c < dd; ++c) {
        int piv = c;
        for (int r = c + 1; r < dd; ++r) {
            if (std::fabs(w.m[r][c]) > std::fabs(w.m[piv][c])) {
                piv = r;
            }
        }
        if (std::fabs(w.m[piv][c]) < 1e-12) {
            return nullptr;
        }
        for (int k = 0; k <= dd; ++k) {
            std::swap(w.m[c][k], w.m[piv][k]);
        }
        for (int r = 0; r < dd; ++r) {
            if (r == c || w.m[r][c] == 0.0) {
                continue;
            }
            const double f = w.m[r][c] / w.m[c][c];
            for (int k = c; k <= dd; ++k) {
                w.m[r][k] -= f * w.m[c][k];
            }
        }
    }
    col = 0;
    for (int k = 0; k < out->n; ++k) {
        auto& p = out->piece[k];
        p.a = clean(w.m[col][dd] / w.m[col][col]);
        ++col;
        p.b = 0.0;
        if (p.quadratic) {
            // A quadratic's first column is C's (D/f^j), its second B's
            // (x*D/f^j).
            const double c_val = p.a;
            p.a = clean(w.m[col][dd] / w.m[col][col]);
            p.b = c_val;
            ++col;
        }
    }
    return out;
}

Expr* partfrac(const Expr* expr, char var) {
    PartialFractions* pf = partial_fractions(expr, var);
    if (pf == nullptr) {
        return nullptr;
    }
    Expr* sum = nullptr;
    auto add = [&](Expr* t) { sum = sum == nullptr ? t : Expr::add(sum, t); };
    if (pf->quotient_deg >= 0) {
        add(build_poly(pf->quotient, pf->quotient_deg, var));
    }
    for (int k = 0; k < pf->n; ++k) {
        const auto& p = pf->piece[k];
        const double top_c[2] = {p.quadratic ? p.b : p.a, p.quadratic ? p.a : 0.0};
        if (top_c[0] == 0.0 && top_c[1] == 0.0) {
            continue;
        }
        Expr* top = build_poly(top_c, p.quadratic ? 1 : 0, var);
        Expr* f = build_poly(p.f, p.quadratic ? 2 : 1, var);
        Expr* below = p.power == 1 ? f : Expr::pow(f, Expr::num(p.power));
        add(Expr::mul(top, Expr::pow(below, Expr::num(-1.0))));
    }
    return sum == nullptr ? Expr::num(0.0) : simplify(sum);
}

}  // namespace math::cas
