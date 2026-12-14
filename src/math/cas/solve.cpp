#include "math/cas/solve.hpp"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <new>
#include <utility>

#include "math/cas/expand.hpp"
#include "math/cas/integrate.hpp"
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

// ---- Isolation: the variable occurs once ---------------------------------
//
// g(x) = c, undone one operation at a time from the outside in:
// e^x = 5 -> ln(5); 2^(x+1) = 8 -> 2; sin(2x) = 1/2 -> pi/12, 5pi/12;
// x^2 + y = 3 solved for y -> 3 - x^2. Trig equations give the solutions in
// one period, as the principal value and its partner.

Expr* surd_root(double re, double sign, double abs_disc, double inv2a, bool imag);

int count_var(const Expr* e, char var) {
    if (e->is_var()) {
        return e->var_name == var ? 1 : 0;
    }
    int n = 0;
    for (const Expr* c = e->child; c != nullptr; c = c->next) {
        n += count_var(c, var);
    }
    return n;
}

struct Branches {
    Expr* v[8];
    int n = 0;
    bool complex = false;  // a branch had only non-real solutions
    void add(Expr* e) {
        if (e != nullptr && n < 8) {
            v[n++] = e;
        }
    }
};

Expr* minus(Expr* a, Expr* b) {
    return Expr::add(a, Expr::mul(Expr::num(-1.0), b));
}

Expr* over(Expr* a, Expr* b) {
    return Expr::mul(a, Expr::pow(b, Expr::num(-1.0)));
}

bool is_e(const Expr* e) {
    return e->is_var() && e->var_name == 'e';
}

bool isolate(const Expr* g, Expr* c, char var, Branches* out, bool allow_complex);

// c^(1/n), the real n-th root when c is a number; both signs for even n.
bool isolate_root(const Expr* base, Expr* c, double n, char var, Branches* out,
                  bool allow_complex) {
    c = simplify(c);
    if (c == nullptr) {
        return false;
    }
    const bool even = n == std::floor(n) && std::fmod(n, 2.0) == 0.0;
    if (n == 2.0 && c->is_num() && c->num_val == std::floor(c->num_val) &&
        std::fabs(c->num_val) < 1e12) {
        // Integers: simplest surd form, 2*sqrt(2) rather than sqrt(8).
        const double v = c->num_val;
        if (v < 0.0 && !allow_complex) {
            out->complex = true;
            return true;
        }
        if (v == 0.0) {
            return isolate(base, Expr::num(0.0), var, out, allow_complex);
        }
        bool ok = isolate(base, surd_root(0.0, 1.0, std::fabs(v), 1.0, v < 0.0), var, out,
                          allow_complex);
        return isolate(base, surd_root(0.0, -1.0, std::fabs(v), 1.0, v < 0.0), var, out,
                       allow_complex) &&
               ok;
    }
    if (c->is_num()) {
        const double v = c->num_val;
        if (even && v < 0.0) {
            out->complex = true;  // no real root (complex ones only for squares)
            return true;
        }
        const double r = v < 0.0 ? -std::pow(-v, 1.0 / n) : std::pow(v, 1.0 / n);
        const double rr = std::round(r);
        Expr* root = std::fabs(r - rr) < 1e-12 * (1.0 + std::fabs(r))
                         ? Expr::num(rr)
                         : Expr::pow(Expr::num(v), Expr::num(1.0 / n));
        bool ok = isolate(base, root, var, out, allow_complex);
        if (even && v > 0.0) {
            ok = isolate(base, Expr::mul(Expr::num(-1.0), root->clone()), var, out,
                         allow_complex) &&
                 ok;
        }
        return ok;
    }
    Expr* root = n == 2.0 ? Expr::func("sqrt", c) : Expr::pow(c, Expr::num(1.0 / n));
    bool ok = isolate(base, root, var, out, allow_complex);
    if (even) {
        ok = isolate(base, Expr::mul(Expr::num(-1.0), root->clone()), var, out,
                     allow_complex) &&
             ok;
    }
    return ok;
}

bool isolate_func(const Expr* g, Expr* c, char var, Branches* out, bool allow_complex) {
    const char* name = g->func_name;
    const Expr* arg = g->child;
    c = simplify(c);
    if (c == nullptr || arg == nullptr) {
        return false;
    }
    const double v = eval_numeric(c, var, 0.0);
    const bool known = !std::isnan(v);
    if (std::strcmp(name, "sin") == 0 || std::strcmp(name, "cos") == 0) {
        if (known && std::fabs(v) > 1.0) {
            out->complex = true;
            return true;
        }
        Expr* s = apply_inverse(name, c);
        if (s == nullptr) {
            return false;
        }
        s = simplify(s);
        // The partner in the same period: pi - s for sin, -s for cos.
        Expr* t = std::strcmp(name, "sin") == 0
                      ? minus(Expr::func("pi", nullptr), s->clone())
                      : Expr::mul(Expr::num(-1.0), s->clone());
        t = simplify(t);
        bool ok = isolate(arg, s, var, out, allow_complex);
        if (t != nullptr && !t->equals(s)) {
            ok = isolate(arg, t, var, out, allow_complex) && ok;
        }
        return ok;
    }
    if (std::strcmp(name, "tan") == 0) {
        return isolate(arg, apply_inverse(name, c), var, out, allow_complex);
    }
    if (std::strcmp(name, "ln") == 0) {
        return isolate(arg, Expr::pow(Expr::var('e'), c), var, out, allow_complex);
    }
    if (std::strcmp(name, "log") == 0) {
        return isolate(arg, Expr::pow(Expr::num(10.0), c), var, out, allow_complex);
    }
    if (std::strcmp(name, "exp") == 0) {
        if (known && v <= 0.0) {
            out->complex = true;
            return true;
        }
        return isolate(arg, Expr::func("ln", c), var, out, allow_complex);
    }
    if (std::strcmp(name, "sqrt") == 0) {
        if (known && v < 0.0) {
            return true;  // a square root is never negative
        }
        return isolate(arg, Expr::pow(c, Expr::num(2.0)), var, out, allow_complex);
    }
    if (std::strcmp(name, "abs") == 0) {
        if (known && v < 0.0) {
            return true;
        }
        bool ok = isolate(arg, c, var, out, allow_complex);
        if (!(known && v == 0.0)) {
            ok = isolate(arg, Expr::mul(Expr::num(-1.0), c->clone()), var, out,
                         allow_complex) &&
                 ok;
        }
        return ok;
    }
    struct Inv {
        const char* f;
        const char* inv;
    };
    static const Inv kInverses[] = {{"asin", "sin"}, {"acos", "cos"}, {"atan", "tan"},
                                    {"sinh", nullptr}, {"cosh", nullptr}, {"tanh", nullptr}};
    for (const Inv& iv : kInverses) {
        if (std::strcmp(name, iv.f) == 0 && iv.inv != nullptr) {
            return isolate(arg, Expr::func(iv.inv, c), var, out, allow_complex);
        }
    }
    return false;
}

bool isolate(const Expr* g, Expr* c, char var, Branches* out, bool allow_complex) {
    if (c == nullptr) {
        return false;
    }
    switch (g->type) {
        case ExprType::kVar:
            out->add(simplify(c));
            return true;
        case ExprType::kNeg:
            return isolate(g->child, Expr::mul(Expr::num(-1.0), c), var, out, allow_complex);
        case ExprType::kAdd:
        case ExprType::kMul: {
            const Expr* inner = nullptr;
            Expr* rest = nullptr;
            for (const Expr* k = g->child; k != nullptr; k = k->next) {
                if (k->contains(var)) {
                    inner = k;
                } else if (g->is_add()) {
                    rest = rest == nullptr ? k->clone() : Expr::add(rest, k->clone());
                } else {
                    rest = rest == nullptr ? k->clone() : Expr::mul(rest, k->clone());
                }
            }
            if (inner == nullptr) {
                return false;
            }
            if (rest == nullptr) {
                return isolate(inner, c, var, out, allow_complex);
            }
            if (g->is_mul()) {
                const double r = eval_numeric(rest, var, 0.0);
                if (r == 0.0) {
                    return false;
                }
            }
            return isolate(inner, g->is_add() ? minus(c, rest) : over(c, rest), var, out,
                           allow_complex);
        }
        case ExprType::kPow: {
            const Expr* base = g->child;
            const Expr* ex = g->child->next;
            if (base->contains(var)) {
                if (!ex->is_num() || ex->num_val == 0.0) {
                    return false;
                }
                if (ex->num_val == -1.0) {
                    return isolate(base, Expr::pow(c, Expr::num(-1.0)), var, out,
                                   allow_complex);
                }
                return isolate_root(base, c, ex->num_val, var, out, allow_complex);
            }
            // a^u = c  ->  u = ln(c) / ln(a)
            Expr* cs = simplify(c);
            const double cv = cs == nullptr ? NAN : eval_numeric(cs, var, 0.0);
            if (!std::isnan(cv) && cv <= 0.0) {
                out->complex = true;
                return true;
            }
            Expr* lnc = Expr::func("ln", cs);
            return isolate(ex, is_e(base) ? lnc : over(lnc, Expr::func("ln", base->clone())), var,
                           out, allow_complex);
        }
        case ExprType::kFunc:
            return isolate_func(g, c, var, out, allow_complex);
        default:
            return false;
    }
}

bool try_isolate(const Expr* eq, char var, bool allow_complex, SolveResult* res) {
    const Expr* lhs = eq->is_eq() ? eq->child : eq;
    const Expr* rhs = eq->is_eq() ? eq->child->next : nullptr;
    if (count_var(eq, var) != 1) {
        return false;
    }
    const Expr* g = lhs->contains(var) ? lhs : rhs;
    Expr* c = nullptr;
    if (g == lhs) {
        c = rhs != nullptr ? rhs->clone() : Expr::num(0.0);
    } else {
        c = lhs->clone();
    }
    // Work on the simplified side, so 2x+3x-style shapes are already folded.
    Expr* gs = simplify(g);
    if (gs == nullptr || count_var(gs, var) != 1) {
        return false;
    }
    Branches b;
    if (!isolate(gs, c, var, &b, allow_complex)) {
        return false;
    }
    // De-duplicate, then order by value where there is one.
    double val[8];
    int n = 0;
    for (int i = 0; i < b.n; ++i) {
        const double v = eval_numeric(b.v[i], var, 0.0);
        // ln(8)/ln(2) - 1 is just 2: a whole-number answer is shown as one.
        if (!std::isnan(v) && std::fabs(v) < 1e12 && std::fabs(v - std::round(v)) < 1e-9 &&
            !b.v[i]->is_num()) {
            b.v[i] = Expr::num(std::round(v));
        }
        bool dup = false;
        for (int k = 0; k < n && !dup; ++k) {
            dup = res->solutions[k]->equals(b.v[i]) ||
                  (!std::isnan(v) && std::fabs(val[k] - v) < 1e-12 * (1.0 + std::fabs(v)));
        }
        if (!dup) {
            val[n] = v;
            res->solutions[n++] = b.v[i];
        }
    }
    for (int a = 1; a < n; ++a) {
        for (int k = a; k > 0 && !std::isnan(val[k]) && !std::isnan(val[k - 1]) &&
                        val[k] < val[k - 1];
             --k) {
            std::swap(val[k], val[k - 1]);
            std::swap(res->solutions[k], res->solutions[k - 1]);
        }
    }
    res->count = n;
    res->complex = b.complex;
    res->exact = true;
    return true;
}

// ---- Symbolic coefficients: a*x^2 + b*x + c = 0 with letters in a, b, c ----

// The power of var in one term, and the term without it; false when var
// appears any other way (inside a function, in an exponent, ...).
bool split_power(const Expr* t, char var, int* k, Expr** coef) {
    auto power_of = [&](const Expr* f, int* p) {
        if (f->is_var() && f->var_name == var) {
            *p = 1;
            return true;
        }
        if (f->is_pow() && f->child->is_var() && f->child->var_name == var &&
            f->child->next->is_num() && f->child->next->num_val == std::floor(f->child->next->num_val) &&
            f->child->next->num_val > 0.0) {
            *p = static_cast<int>(f->child->next->num_val);
            return true;
        }
        return false;
    };
    *k = 0;
    *coef = nullptr;
    if (!t->contains(var)) {
        *coef = t->clone();
        return true;
    }
    int p = 0;
    if (power_of(t, &p)) {
        *k = p;
        *coef = Expr::num(1.0);
        return true;
    }
    if (!t->is_mul()) {
        return false;
    }
    for (const Expr* f = t->child; f != nullptr; f = f->next) {
        if (f->contains(var)) {
            if (*k != 0 || !power_of(f, &p)) {
                return false;
            }
            *k = p;
        } else {
            *coef = *coef == nullptr ? f->clone() : Expr::mul(*coef, f->clone());
        }
    }
    if (*coef == nullptr) {
        *coef = Expr::num(1.0);
    }
    return true;
}

// `ex`: the equation's one side, already expanded.
bool try_symbolic_quadratic(const Expr* ex, char var, SolveResult* res) {
    if (ex == nullptr) {
        return false;
    }
    Expr* a[3] = {nullptr, nullptr, nullptr};
    for (const Expr* t = ex->is_add() ? ex->child : ex; t != nullptr;
         t = ex->is_add() ? t->next : nullptr) {
        int k = 0;
        Expr* coef = nullptr;
        if (!split_power(t, var, &k, &coef) || k > 2) {
            return false;
        }
        a[k] = a[k] == nullptr ? coef : Expr::add(a[k], coef);
    }
    for (Expr*& x : a) {
        x = x == nullptr ? Expr::num(0.0) : simplify(x);
        if (x == nullptr) {
            return false;
        }
    }
    if (!a[2]->is_zero()) {
        // (-b +- sqrt(b^2 - 4ac)) / (2a)
        Expr* disc = simplify(minus(Expr::pow(a[1]->clone(), Expr::num(2.0)),
                                    Expr::mul(Expr::num(4.0), Expr::mul(a[2]->clone(), a[0]->clone()))));
        if (disc == nullptr) {
            return false;
        }
        Expr* den = Expr::mul(Expr::num(2.0), a[2]->clone());
        Expr* r1 = over(Expr::add(Expr::mul(Expr::num(-1.0), a[1]->clone()), Expr::func("sqrt", disc->clone())),
                        den->clone());
        Expr* r2 = over(minus(Expr::mul(Expr::num(-1.0), a[1]->clone()), Expr::func("sqrt", disc->clone())),
                        den);
        res->solutions[0] = simplify(r1);
        res->solutions[1] = simplify(r2);
        res->count = disc->is_zero() ? 1 : 2;
    } else if (!a[1]->is_zero()) {
        res->solutions[0] = simplify(over(Expr::mul(Expr::num(-1.0), a[0]->clone()), a[1]->clone()));
        res->count = 1;
    } else {
        return false;
    }
    res->exact = true;
    return res->solutions[0] != nullptr;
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
    for (int i = 0; i < rf.nquart; ++i) {
        solve_numeric_rest(rf.quart[i].c, 4, roots);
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

    // The variable occurs once: undo what is done to it. Not for
    // polynomials, which the root finder below solves completely (x^3 = 8
    // has two complex roots besides 2).
    bool polynomial = false;
    {
        Expr* side = equation->is_eq() ? Expr::add(equation->child->clone(),
                                                   Expr::neg(equation->child->next->clone()))
                                       : equation->clone();
        ScratchScope probe;
        auto* cc = static_cast<cplx*>(probe.alloc(sizeof(cplx) * (kRootsMaxDeg + 1), alignof(cplx)));
        int d = 0;
        polynomial = side != nullptr && cc != nullptr && poly_from_tree(side, var, cc, kRootsMaxDeg, &d);
    }
    if (!polynomial && try_isolate(equation, var, allow_complex, &res)) {
        if (res.count > 0 || res.complex) {
            return res;
        }
        res = SolveResult{};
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
    Expr* ex = nullptr;
    if (!ok) {
        ex = expand(f);
        ok = ex != nullptr && poly_coeffs_complex(ex, var, w.cc, kRootsMaxDeg, &deg);
    }
    if (!ok) {
        // Letters besides var in the coefficients: the general formulas.
        try_symbolic_quadratic(ex, var, &res);
        return res;  // otherwise not a polynomial (numeric fallback is UI-layer)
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
