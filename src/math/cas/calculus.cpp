#include "math/cas/calculus.hpp"

#include <cmath>
#include <cstring>
#include <new>
#include <utility>

#include "math/cas/derivative.hpp"
#include "math/cas/factor.hpp"
#include "math/cas/integrate.hpp"
#include "math/cas/poly.hpp"
#include "math/cas/roots.hpp"
#include "math/cas/simplify.hpp"

namespace math::cas {

namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr double kE = 2.71828182845904523536;
constexpr char kPlaceholder = '$';  // a variable no user can type

bool finite(double v) {
    return std::isfinite(v);
}

// p/q for the smallest q <= max_q within tol of v (relative); false if none.
bool as_fraction(double v, int max_q, double tol, double* p, double* q) {
    for (int d = 1; d <= max_q; ++d) {
        const double n = std::round(v * d);
        if (std::fabs(v * d - n) <= tol * (1.0 + std::fabs(v * d))) {
            *p = n;
            *q = d;
            return true;
        }
    }
    return false;
}

// A value found numerically, as the exact number it most likely is:
// a fraction, a rational multiple of pi or e, or a square root; otherwise
// the decimal. `tol` is how close the numeric estimate is trusted to be.
Expr* recognize(double v, double tol) {
    double p = 0.0;
    double q = 0.0;
    // Simple fractions, then the constants, then (only for values known
    // to near full precision) bigger fractions: 1.6449340 is pi^2/6, not
    // 1640/997.
    if (as_fraction(v, 12, tol, &p, &q)) {
        return Expr::num(p / q);
    }
    if (tol <= 1e-10 && as_fraction(v, 1000000, tol, &p, &q)) {
        return Expr::num(p / q);
    }
    if (as_fraction(v / kPi, 12, tol, &p, &q)) {
        return Expr::mul(Expr::num(p / q), Expr::func("pi", nullptr));
    }
    if (as_fraction(v / kE, 12, tol, &p, &q)) {
        return Expr::mul(Expr::num(p / q), Expr::var('e'));
    }
    if (as_fraction(v / (kPi * kPi), 12, tol, &p, &q)) {
        return Expr::mul(Expr::num(p / q), Expr::pow(Expr::func("pi", nullptr), Expr::num(2.0)));
    }
    // ln of a whole number or simple fraction: ln(2) = 0.6931...
    if (std::fabs(v) < 10.0 && as_fraction(std::exp(v), 12, tol * 10.0, &p, &q) && p > 0.0 &&
        !(p == 1.0 && q == 1.0)) {
        return Expr::func("ln", Expr::num(p / q));
    }
    if (as_fraction(v * v, 100, tol, &p, &q) && p != 0.0) {
        Expr* r = Expr::func("sqrt", Expr::num(p / q));
        return v < 0.0 ? Expr::mul(Expr::num(-1.0), r) : r;
    }
    if (as_fraction(v / (kPi * kPi * kPi * kPi), 100, tol, &p, &q)) {
        return Expr::mul(Expr::num(p / q), Expr::pow(Expr::func("pi", nullptr), Expr::num(4.0)));
    }
    if (as_fraction(v, 1000, tol, &p, &q)) {
        return Expr::num(p / q);
    }
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%.10g", v);
    return Expr::num(std::strtod(buf, nullptr));
}

// Above and below the bar (factors b^-k), as expressions.
void split_quotient(const Expr* e, Expr** num, Expr** den) {
    *num = nullptr;
    *den = nullptr;
    for (const Expr* f = e->is_mul() ? e->child : e; f != nullptr;
         f = e->is_mul() ? f->next : nullptr) {
        if (f->is_pow() && f->child->next->is_num() && f->child->next->num_val < 0.0) {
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

double at(const Expr* e, char var, double x) {
    return eval_numeric(e, var, x);
}

// The limit from one side, numerically: f at p + s*h for shrinking h, with
// one Richardson step (the error of a smooth one-sided approach is ~c*h).
// *inf is set (+-1) when the values run off to infinity.
bool one_sided(const Expr* f, char var, double p, double s, double* value, int* inf) {
    *inf = 0;
    double prev = NAN;
    double cur = NAN;
    double big = 0.0;
    int growing = 0;
    int shrinking = 0;  // |f| falling steadily toward 0 (x*ln(x) at 0)
    for (int k = 2; k <= 7; ++k) {
        const double h = std::pow(10.0, -k);
        const double v = at(f, var, p + s * h);
        if (!finite(v)) {
            if (std::isinf(v)) {
                *inf = v > 0 ? 1 : -1;
                return true;
            }
            return false;
        }
        if (!std::isnan(cur) && std::fabs(v) < std::fabs(cur) * 0.5) {
            ++shrinking;
        } else {
            shrinking = 0;
        }
        if (std::fabs(v) > big * 5.0 && std::fabs(v) > 1.0) {
            ++growing;
        } else {
            growing = 0;
        }
        big = std::fmax(big, std::fabs(v));
        prev = cur;
        cur = v;
        if (k == 5 && !std::isnan(prev)) {
            break;  // h = 1e-5 is as far as double precision helps
        }
    }
    if (growing >= 3 && std::fabs(cur) > 1e4) {
        *inf = cur > 0 ? 1 : -1;
        return true;
    }
    if (std::isnan(prev)) {
        *value = cur;
        return true;
    }
    if (shrinking >= 3 && std::fabs(cur) < 1e-3) {
        *value = 0.0;  // slower than h, but plainly heading to 0
        return true;
    }
    *value = (10.0 * cur - prev) / 9.0;
    return true;
}

}  // namespace

Expr* infinity(int sign) {
    Expr* inf = Expr::func("inf", nullptr);
    return sign < 0 ? Expr::mul(Expr::num(-1.0), inf) : inf;
}

bool is_infinity(const Expr* e, int* sign) {
    if (e == nullptr) {
        return false;
    }
    if (e->is_func() && e->child == nullptr && std::strcmp(e->func_name, "inf") == 0) {
        *sign = 1;
        return true;
    }
    if (e->is_mul() && e->child_count() == 2 && e->child->is_num() &&
        is_infinity(e->child->next, sign)) {
        *sign = e->child->num_val < 0.0 ? -*sign : *sign;
        return true;
    }
    if (e->is_neg() && is_infinity(e->child, sign)) {
        *sign = -*sign;
        return true;
    }
    return false;
}

Expr* limit(const Expr* e, char var, const Expr* point, int dir, const char** err) {
    *err = nullptr;
    int inf_sign = 0;
    const bool at_inf = is_infinity(point, &inf_sign);
    const Expr* f = e;
    char v = var;
    double p = 0.0;
    if (at_inf) {
        // x -> +-inf as t -> 0 from one side, with x = 1/t.
        Expr* t_inv = Expr::pow(Expr::var(kPlaceholder), Expr::num(-1.0));
        Expr* x_var = Expr::var(var);
        f = e->replace(x_var, t_inv);
        if (f == nullptr) {
            return nullptr;
        }
        v = kPlaceholder;
        dir = inf_sign;
    } else {
        p = at(point, var, 0.0);
        if (!finite(p)) {
            *err = "Bad point";
            return nullptr;
        }
        // Continuous there: the value itself.
        const double fv = at(e, var, p);
        const double near = at(e, var, p + 1e-7 * (1.0 + std::fabs(p)));
        if (finite(fv) && finite(near) && std::fabs(fv - near) < 1e-4 * (1.0 + std::fabs(fv))) {
            Expr* x_var = Expr::var(var);
            Expr* r = e->replace(x_var, point);
            return r == nullptr ? nullptr : simplify(r);
        }
        // 0/0 or inf/inf: L'Hopital, a few rounds.
        Expr* num = nullptr;
        Expr* den = nullptr;
        split_quotient(e, &num, &den);
        for (int round = 0; den != nullptr && round < 6; ++round) {
            const double n = at(num, var, p);
            const double d = at(den, var, p);
            const bool zeros = std::fabs(n) < 1e-12 && std::fabs(d) < 1e-12;
            const bool infs = std::isinf(n) && std::isinf(d);
            if (finite(n) && finite(d) && std::fabs(d) > 1e-12) {
                Expr* x_var = Expr::var(var);
                Expr* r = Expr::mul(num->replace(x_var, point),
                                    Expr::pow(den->replace(x_var, point), Expr::num(-1.0)));
                r = simplify(r);
                if (r != nullptr && finite(at(r, var, 0.0))) {
                    return r;
                }
                break;
            }
            if (!zeros && !infs) {
                break;
            }
            Expr* dn = differentiate(num, var);
            Expr* dd = differentiate(den, var);
            num = dn == nullptr ? nullptr : simplify(dn);
            den = dd == nullptr ? nullptr : simplify(dd);
            if (num == nullptr || den == nullptr) {
                break;
            }
        }
    }

    // Numerically, from the side(s) asked for.
    double right = NAN;
    double left = NAN;
    int right_inf = 0;
    int left_inf = 0;
    const bool want_right = dir >= 0;
    const bool want_left = dir <= 0;
    if (want_right && !one_sided(f, v, p, 1.0, &right, &right_inf)) {
        *err = "Cannot evaluate";
        return nullptr;
    }
    if (want_left && !one_sided(f, v, p, -1.0, &left, &left_inf)) {
        *err = "Cannot evaluate";
        return nullptr;
    }
    if (want_right && want_left) {
        if (right_inf != 0 || left_inf != 0) {
            if (right_inf == left_inf) {
                return infinity(right_inf);
            }
            *err = "Limit does not exist";
            return nullptr;
        }
        if (std::fabs(right - left) > 1e-5 * (1.0 + std::fabs(right))) {
            *err = "Limit does not exist";
            return nullptr;
        }
        return recognize((right + left) / 2.0, 1e-7);
    }
    const int inf = want_right ? right_inf : left_inf;
    if (inf != 0) {
        return infinity(inf);
    }
    return recognize(want_right ? right : left, 1e-7);
}

Expr* taylor(const Expr* e, char var, int order, const Expr* point, const char** err) {
    *err = nullptr;
    if (order < 0 || order > 12) {
        *err = "Order 0 to 12";
        return nullptr;
    }
    const bool at_zero = point->is_num() && point->num_val == 0.0;
    const std::size_t mark = g_cas_pool.node_mark();
    Expr* d = simplify(e->clone());
    Expr* sum = nullptr;
    double fact = 1.0;
    for (int k = 0; k <= order && d != nullptr; ++k) {
        // Only d and the sum so far survive a round: drop the rest.
        Expr* live[2] = {d, sum};
        if (k > 0 && compact(mark, live, 2)) {
            d = live[0];
            sum = live[1];
        }
        Expr* x_var = Expr::var(var);
        if (k > 0) {
            fact *= k;
        }
        Expr* c = d->replace(x_var, point);
        c = c == nullptr ? nullptr : simplify(c);
        if (c == nullptr) {
            return nullptr;
        }
        if (!finite(at(c, var, 0.0)) && !c->contains('e')) {
            // A letter in the point (taylor about a) is fine; a pole is not.
            bool letters = false;
            for (char l = 'a'; l <= 'z' && !letters; ++l) {
                letters = l != 'e' && l != 'i' && c->contains(l);
            }
            if (!letters) {
                *err = "Not defined at the point";
                return nullptr;
            }
        }
        if (!c->is_zero()) {
            Expr* xa = at_zero ? Expr::var(var)
                               : Expr::add(Expr::var(var), Expr::mul(Expr::num(-1.0), point->clone()));
            Expr* pw = k == 0 ? Expr::num(1.0) : k == 1 ? xa : Expr::pow(xa, Expr::num(k));
            Expr* coef = nullptr;
            if (c->is_num()) {
                // c/k! as one number, rounding noise off whole numbers.
                const double cv = c->num_val / fact;
                const double r = std::round(cv);
                coef = Expr::num(std::fabs(cv - r) < 1e-12 * (1.0 + std::fabs(cv)) ? r : cv);
            } else {
                coef = Expr::mul(Expr::num(1.0 / fact), c);
            }
            Expr* term = Expr::mul(coef, pw);
            sum = sum == nullptr ? term : Expr::add(sum, term);
        }
        if (k < order) {
            Expr* nd = differentiate(d, var);
            d = nd == nullptr ? nullptr : simplify(nd);
        }
    }
    if (d == nullptr) {
        return nullptr;
    }
    return sum == nullptr ? Expr::num(0.0) : simplify(sum);
}

namespace {

// Bernoulli numbers B0..B12 (B1 = +1/2, the convention Faulhaber's formula
// for 1..n wants).
const double kBernoulli[] = {1.0,        0.5, 1.0 / 6.0, 0.0, -1.0 / 30.0, 0.0, 1.0 / 42.0,
                             0.0,        -1.0 / 30.0, 0.0, 5.0 / 66.0,  0.0, -691.0 / 2730.0};

double binom(int n, int k) {
    double r = 1.0;
    for (int i = 1; i <= k; ++i) {
        r = r * (n - k + i) / i;
    }
    return r;
}

// sum_{k=1}^{n} k^p as a polynomial in n: coefficients out[0..p+1].
void faulhaber(int p, double* out) {
    for (int i = 0; i <= p + 1; ++i) {
        out[i] = 0.0;
    }
    for (int j = 0; j <= p; ++j) {
        out[p + 1 - j] += binom(p + 1, j) * kBernoulli[j] / (p + 1.0);
    }
}

double poly_at(const double* c, int deg, double x) {
    double v = 0.0;
    for (int i = deg; i >= 0; --i) {
        v = v * x + c[i];
    }
    return v;
}

bool whole(double v) {
    return finite(v) && std::fabs(v) < 1e9 && v == std::floor(v);
}

}  // namespace

Expr* sum_of(const Expr* e, char var, const Expr* lo, const Expr* hi, const char** err) {
    *err = nullptr;
    const double a = at(lo, var, 0.0);
    if (!whole(a)) {
        *err = "Bad lower bound";
        return nullptr;
    }
    int hi_inf = 0;
    const bool infinite = is_infinity(hi, &hi_inf);
    if (infinite && hi_inf < 0) {
        *err = "Bad upper bound";
        return nullptr;
    }
    const double b = infinite ? NAN : at(hi, var, 0.0);
    Expr* x_var = Expr::var(var);

    // Numeric bounds: add the terms up, exactly as far as the terms allow.
    if (!infinite && finite(b)) {
        if (!whole(b)) {
            *err = "Bad upper bound";
            return nullptr;
        }
        if (b < a) {
            return Expr::num(0.0);
        }
        if (b - a > 100000) {
            *err = "Too many terms";
            return nullptr;
        }
        double total = 0.0;
        bool numeric = true;
        for (double k = a; k <= b && numeric; k += 1.0) {
            const double t = at(e, var, k);
            numeric = finite(t);
            total += t;
        }
        if (numeric) {
            return recognize(total, 1e-12);
        }
        if (b - a > 200) {
            *err = "Too many terms";
            return nullptr;
        }
        Expr* sum = nullptr;
        for (double k = a; k <= b; k += 1.0) {
            Expr* kk = Expr::num(k);
            Expr* t = e->replace(x_var, kk);
            sum = sum == nullptr ? t : Expr::add(sum, t);
        }
        return simplify(sum);
    }

    // Geometric: a constant ratio between consecutive terms, found
    // symbolically, or else numerically (2^(k+1)/2^k stays unsimplified).
    Expr* next = e->replace(x_var, Expr::add(Expr::var(var), Expr::num(1.0)));
    Expr* ratio = next == nullptr ? nullptr
                                  : simplify(Expr::mul(next, Expr::pow(e->clone(), Expr::num(-1.0))));
    if (ratio != nullptr && ratio->contains(var)) {
        const double r1 = at(e, var, a + 1.0) / at(e, var, a);
        const double r2 = at(e, var, a + 2.0) / at(e, var, a + 1.0);
        const double r3 = at(e, var, a + 7.0) / at(e, var, a + 6.0);
        const bool same = finite(r1) && std::fabs(r1 - r2) < 1e-12 * (1.0 + std::fabs(r1)) &&
                          std::fabs(r1 - r3) < 1e-12 * (1.0 + std::fabs(r1));
        ratio = same ? recognize(r1, 1e-12) : nullptr;
    }
    if (ratio != nullptr && !ratio->contains(var)) {
        const double r = at(ratio, var, 0.0);
        Expr* first = simplify(e->replace(x_var, lo));
        if (first == nullptr) {
            return nullptr;
        }
        if (infinite) {
            if (!finite(r) || std::fabs(r) >= 1.0) {
                *err = "Diverges";
                return nullptr;
            }
            return simplify(Expr::mul(first, Expr::pow(Expr::add(Expr::num(1.0),
                                                                 Expr::mul(Expr::num(-1.0), ratio)),
                                                       Expr::num(-1.0))));
        }
        if (r == 1.0) {
            // first * (hi - lo + 1)
            return simplify(Expr::mul(first, Expr::add(hi->clone(), Expr::num(1.0 - a))));
        }
        // first * (1 - r^(hi - lo + 1)) / (1 - r)
        Expr* count = Expr::add(hi->clone(), Expr::num(1.0 - a));
        Expr* top = Expr::add(Expr::num(1.0), Expr::mul(Expr::num(-1.0), Expr::pow(ratio->clone(), count)));
        Expr* bottom = Expr::add(Expr::num(1.0), Expr::mul(Expr::num(-1.0), ratio));
        return spread_numbers(
            simplify(Expr::mul(first, Expr::mul(top, Expr::pow(bottom, Expr::num(-1.0))))));
    }

    // A polynomial in var, up to a letter: Faulhaber's formula.
    cplx cc[kRootsMaxDeg + 1];
    int deg = 0;
    if (!infinite && poly_from_tree(e, var, cc, 11, &deg)) {
        double total[13] = {};
        double s[13];
        double constant = 0.0;
        for (int p = 0; p <= deg; ++p) {
            const double c = cc[p].real();
            if (cc[p].imag() != 0.0) {
                return nullptr;
            }
            if (c == 0.0) {
                continue;
            }
            faulhaber(p, s);
            for (int i = 0; i <= p + 1; ++i) {
                total[i] += c * s[i];
            }
            constant -= c * poly_at(s, p + 1, a - 1.0);  // minus the terms below lo
        }
        total[0] += constant;
        Expr* out = nullptr;
        for (int i = 0; i <= deg + 1; ++i) {
            if (std::fabs(total[i]) < 1e-12) {
                continue;
            }
            Expr* t = i == 0 ? Expr::num(total[i])
                             : Expr::mul(Expr::num(total[i]),
                                         i == 1 ? hi->clone() : Expr::pow(hi->clone(), Expr::num(i)));
            out = out == nullptr ? t : Expr::add(out, t);
        }
        if (out == nullptr) {
            return Expr::num(0.0);
        }
        out = simplify(out);
        // Factored, as a textbook writes it: n*(n+1)*(2n+1)/6.
        if (out != nullptr && hi->is_var()) {
            Expr* f = factor(out, hi->var_name);
            if (f != nullptr && !g_cas_pool.overflowed()) {
                return f;
            }
        }
        return out;
    }
    if (infinite) {
        // Converges? Estimate numerically, then name the value.
        double s1 = 0.0;
        double s2 = 0.0;
        double s4 = 0.0;
        for (double k = a; k < a + 4000.0; k += 1.0) {
            const double t = at(e, var, k);
            if (!finite(t)) {
                *err = "Cannot evaluate";
                return nullptr;
            }
            if (k < a + 1000.0) {
                s1 += t;
            }
            if (k < a + 2000.0) {
                s2 += t;
            }
            s4 += t;
        }
        // Tails ~ c/N: two Richardson steps from N = 1000, 2000, 4000.
        const double r12 = 2.0 * s2 - s1;
        const double r24 = 2.0 * s4 - s2;
        if (std::fabs(r24 - r12) > 1e-4 * (1.0 + std::fabs(r24))) {
            *err = "Diverges";
            return nullptr;
        }
        return recognize((4.0 * r24 - r12) / 3.0, 1e-6);
    }
    *err = "Cannot evaluate";
    return nullptr;
}

Expr* product_of(const Expr* e, char var, const Expr* lo, const Expr* hi, const char** err) {
    *err = nullptr;
    const double a = at(lo, var, 0.0);
    const double b = at(hi, var, 0.0);
    if (!whole(a) || !whole(b)) {
        *err = "Bounds must be numbers";
        return nullptr;
    }
    if (b - a > 200) {
        *err = "Too many terms";
        return nullptr;
    }
    Expr* x_var = Expr::var(var);
    Expr* prod = Expr::num(1.0);
    for (double k = a; k <= b; k += 1.0) {
        prod = simplify(Expr::mul(prod, e->replace(x_var, Expr::num(k))));
        if (prod == nullptr) {
            return nullptr;
        }
    }
    return prod;
}

bool solve_linear(Expr* const* eqs, int n, const char* vars, Expr** out, const char** err) {
    *err = nullptr;
    if (n < 1 || n > 6) {
        *err = "1 to 6 equations";
        return false;
    }
    double m[6][7];
    for (int i = 0; i < n; ++i) {
        const Expr* eq = eqs[i];
        Expr* f = eq->is_eq() ? Expr::add(eq->child->clone(),
                                          Expr::mul(Expr::num(-1.0), eq->child->next->clone()))
                              : eq->clone();
        if (f == nullptr) {
            return false;
        }
        Expr* zero = f;
        for (int j = 0; j < n; ++j) {
            Expr* dj = differentiate(f, vars[j]);
            dj = dj == nullptr ? nullptr : simplify(dj);
            if (dj == nullptr || !dj->is_num()) {
                *err = "Not a linear system";
                return false;
            }
            m[i][j] = dj->num_val;
            Expr* vj = Expr::var(vars[j]);
            zero = zero->replace(vj, Expr::num(0.0));
            if (zero == nullptr) {
                return false;
            }
        }
        zero = simplify(zero);
        if (zero == nullptr || !zero->is_num()) {
            *err = "Not a linear system";
            return false;
        }
        m[i][n] = -zero->num_val;
    }
    for (int c = 0; c < n; ++c) {
        int piv = c;
        for (int r = c + 1; r < n; ++r) {
            if (std::fabs(m[r][c]) > std::fabs(m[piv][c])) {
                piv = r;
            }
        }
        if (std::fabs(m[piv][c]) < 1e-12) {
            *err = "No unique solution";
            return false;
        }
        for (int k = 0; k <= n; ++k) {
            std::swap(m[c][k], m[piv][k]);
        }
        for (int r = 0; r < n; ++r) {
            if (r != c && m[r][c] != 0.0) {
                const double f = m[r][c] / m[c][c];
                for (int k = c; k <= n; ++k) {
                    m[r][k] -= f * m[c][k];
                }
            }
        }
    }
    for (int j = 0; j < n; ++j) {
        out[j] = recognize(m[j][n] / m[j][j], 1e-10);
    }
    return true;
}

}  // namespace math::cas
