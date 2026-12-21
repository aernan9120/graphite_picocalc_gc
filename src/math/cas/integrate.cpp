#include "math/cas/integrate.hpp"

#include <cmath>
#include <cstring>

#include "math/cas/derivative.hpp"
#include "math/cas/expand.hpp"
#include "math/cas/factor.hpp"
#include "math/cas/poly.hpp"
#include "math/cas/simplify.hpp"
#include "math/numeric_solve.hpp"

namespace math::cas {

namespace {

constexpr int kMaxFactors = 32;
constexpr double kPi = 3.14159265358979323846;
constexpr double kE = 2.71828182845904523536;

Expr* integrate_rec(const Expr* e, char var, bool allow_parts);
double eval_const(const Expr* e, char var, double x);

}  // namespace

double eval_numeric(const Expr* e, char var, double x) {
    return eval_const(e, var, x);
}

namespace {

// Numeric evaluation of an Expr with `var` bound to x (constants and the
// standard function set only). Returns NaN on anything unsupported. Used for
// definite integration.
double eval_const(const Expr* e, char var, double x) {
    switch (e->type) {
        case ExprType::kNum:
            return e->num_val;
        case ExprType::kVar:
            return e->var_name == var ? x : e->var_name == 'e' ? 2.71828182845904523536 : NAN;
        case ExprType::kNeg:
            return -eval_const(e->child, var, x);
        case ExprType::kAdd: {
            double s = 0.0;
            for (const Expr* c = e->child; c != nullptr; c = c->next) {
                s += eval_const(c, var, x);
            }
            return s;
        }
        case ExprType::kMul: {
            double p = 1.0;
            for (const Expr* c = e->child; c != nullptr; c = c->next) {
                p *= eval_const(c, var, x);
            }
            return p;
        }
        case ExprType::kPow:
            return std::pow(eval_const(e->child, var, x), eval_const(e->child->next, var, x));
        case ExprType::kFunc: {
            if (e->child == nullptr) {
                if (std::strcmp(e->func_name, "pi") == 0) {
                    return kPi;
                }
                if (std::strcmp(e->func_name, "e") == 0) {
                    return kE;
                }
                return NAN;
            }
            const double a = eval_const(e->child, var, x);
            struct FnEntry {
                const char* name;
                double (*fn)(double);
            };
            static const FnEntry fns[] = {
                {"sin", [](double v) { return std::sin(v); }},
                {"cos", [](double v) { return std::cos(v); }},
                {"tan", [](double v) { return std::tan(v); }},
                {"exp", [](double v) { return std::exp(v); }},
                {"ln", [](double v) { return std::log(v); }},
                {"log", [](double v) { return std::log10(v); }},
                {"sqrt", [](double v) { return std::sqrt(v); }},
                {"asin", [](double v) { return std::asin(v); }},
                {"acos", [](double v) { return std::acos(v); }},
                {"atan", [](double v) { return std::atan(v); }},
                {"sinh", [](double v) { return std::sinh(v); }},
                {"cosh", [](double v) { return std::cosh(v); }},
                {"tanh", [](double v) { return std::tanh(v); }},
                {"abs", [](double v) { return std::fabs(v); }},
            };
            for (const FnEntry& entry : fns) {
                if (std::strcmp(e->func_name, entry.name) == 0) {
                    return entry.fn(a);
                }
            }
            return NAN;
        }
        default:
            return NAN;
    }
}

// If e is linear in var (a*var + b with numeric a,b), return true and set a,b.
bool is_linear(const Expr* e, char var, double* a, double* b) {
    Expr* x = expand(e);
    if (x == nullptr) {
        return false;
    }
    double c[2];
    int deg = 0;
    if (!poly_coeffs(x, var, c, 1, &deg)) {
        return false;
    }
    *a = c[1];
    *b = c[0];
    return true;
}

// Antiderivative log. Uses ln(u) (not ln|u|) so the result stays
// differentiable by our own engine (abs has no derivative rule) and matches
// what the fundamental-theorem check expects; the domain caveat is standard.
Expr* ln_anti(Expr* u) {
    return Expr::func("ln", u);
}

// Integral of a single function application f(u), u linear in var (u = a*var+b).
Expr* integrate_func(const Expr* f, char var) {
    const char* name = f->func_name;
    double a = 0.0;
    double b = 0.0;
    if (f->child == nullptr || !is_linear(f->child, var, &a, &b) || a == 0.0) {
        return nullptr;  // nonlinear argument (e.g. sin(x^2)) is out of scope
    }
    const double inv = 1.0 / a;
    Expr* u = f->child->clone();
    if (std::strcmp(name, "sin") == 0) {
        return Expr::mul(Expr::num(-inv), Expr::func("cos", u));
    }
    if (std::strcmp(name, "cos") == 0) {
        return Expr::mul(Expr::num(inv), Expr::func("sin", u));
    }
    if (std::strcmp(name, "exp") == 0) {
        return Expr::mul(Expr::num(inv), Expr::func("exp", u));
    }
    if (std::strcmp(name, "ln") == 0) {
        // (1/a)*(u*ln(u) - u)
        Expr* body = Expr::add(Expr::mul(u->clone(), Expr::func("ln", u->clone())),
                               Expr::mul(Expr::num(-1.0), u->clone()));
        return Expr::mul(Expr::num(inv), body);
    }
    if (std::strcmp(name, "sqrt") == 0) {
        // (1/a)*(2/3)*u^(3/2)
        return Expr::mul(Expr::num(inv * 2.0 / 3.0), Expr::pow(u, Expr::num(1.5)));
    }
    if (std::strcmp(name, "tan") == 0) {
        // (1/a)*(-ln|cos u|)
        return Expr::mul(Expr::num(-inv), ln_anti(Expr::func("cos", u)));
    }
    return nullptr;
}

Expr* integrate_pow(const Expr* e, char var) {
    const Expr* base = e->child;
    const Expr* exp = e->child->next;

    if (exp->is_num()) {
        const double n = exp->num_val;
        double a = 0.0;
        double b = 0.0;
        if (base->is_var() && base->var_name == var) {
            if (n == -1.0) {
                return ln_anti(Expr::var(var));
            }
            return Expr::mul(Expr::num(1.0 / (n + 1.0)),
                             Expr::pow(Expr::var(var), Expr::num(n + 1.0)));
        }
        if (is_linear(base, var, &a, &b) && a != 0.0 && base->contains(var)) {
            if (n == -1.0) {
                return Expr::mul(Expr::num(1.0 / a), ln_anti(base->clone()));
            }
            return Expr::mul(Expr::num(1.0 / (a * (n + 1.0))),
                             Expr::pow(base->clone(), Expr::num(n + 1.0)));
        }
        return nullptr;  // nonlinear base (power-rule substitution not implemented)
    }

    // a^(kx+b): base constant in var, exponent linear.
    double k = 0.0;
    double b = 0.0;
    if (!base->contains(var) && is_linear(exp, var, &k, &b) && k != 0.0) {
        Expr* recip_ln = Expr::pow(Expr::func("ln", base->clone()), Expr::num(-1.0));
        return Expr::mul(Expr::num(1.0 / k),
                         Expr::mul(Expr::pow(base->clone(), exp->clone()), recip_ln));
    }
    return nullptr;
}

// LIATE priority: lower integrates as u in by-parts (L<I<A<T<E).
int liate_rank(const Expr* f, char var) {
    if (f->is_func()) {
        const char* n = f->func_name;
        if (std::strcmp(n, "ln") == 0 || std::strcmp(n, "log") == 0) {
            return 0;  // L
        }
        if (std::strcmp(n, "asin") == 0 || std::strcmp(n, "acos") == 0 ||
            std::strcmp(n, "atan") == 0) {
            return 1;  // I
        }
        if (std::strcmp(n, "exp") == 0) {
            return 4;  // E
        }
        return 3;  // T (trig/other)
    }
    if (f->is_pow() && !f->child->contains(var)) {
        return 4;  // a^x style, e^x included (e is a VAR, but not this one)
    }
    return 2;  // algebraic (var, x^n, polynomial)
}

// Tabular integration by parts, for a polynomial p times a g that can be
// integrated over and over — sin, cos or an exponential of a linear
// argument: x^3*sin(x), x^2*e^(2x). Repeating the parts step gives
//   ∫ p*g = p*G1 - p'*G2 + p''*G3 - ...,   G(k+1) = ∫ G(k),
// which ends when p's derivative reaches 0. nullptr when p is not a
// polynomial of degree <= kMaxDegree, or g stops integrating.
Expr* integrate_tabular(const Expr* p, const Expr* g, char var) {
    // p's coefficients, differentiated as numbers rather than as trees: the
    // symbolic route cost ~15 KB of the 22 KB pool for x^3*cos(x).
    struct Work {
        cplx cc[kRootsMaxDeg + 1];
    };
    ScratchScope scope;
    auto* w = static_cast<Work*>(scope.alloc(sizeof(Work), alignof(Work)));
    int deg = 0;
    if (w == nullptr || !poly_from_tree(p, var, w->cc, kRootsMaxDeg, &deg)) {
        return nullptr;  // not a polynomial (sqrt(x)*sin(x))
    }
    for (int i = 0; i <= deg; ++i) {
        if (w->cc[i].imag() != 0.0) {
            return nullptr;
        }
    }
    Expr* sum = nullptr;
    Expr* big_g = integrate_rec(g, var, false);
    for (int k = 0; k <= deg; ++k) {
        big_g = big_g == nullptr ? nullptr : simplify(big_g);
        if (big_g == nullptr) {
            return nullptr;
        }
        // The k-th derivative of p, with the sign of the k-th term.
        Expr* dp = nullptr;
        for (int i = deg - k; i >= 0; --i) {
            double c = w->cc[i + k].real();
            for (int j = 1; j <= k; ++j) {
                c *= static_cast<double>(i + j);
            }
            if (c == 0.0) {
                continue;
            }
            if (k % 2 == 1) {
                c = -c;
            }
            Expr* t = i == 0 ? Expr::num(c)
                             : Expr::mul(Expr::num(c), i == 1 ? Expr::var(var)
                                                              : Expr::pow(Expr::var(var),
                                                                          Expr::num(i)));
            dp = dp == nullptr ? t : Expr::add(dp, t);
        }
        if (dp != nullptr) {
            Expr* term = Expr::mul(dp, big_g->clone());
            sum = sum == nullptr ? term : Expr::add(sum, term);
        }
        if (k < deg) {
            big_g = integrate_rec(big_g, var, false);
        }
    }
    return sum != nullptr ? sum : Expr::num(0.0);
}

Expr* integrate_by_parts(const Expr* const* vf, int nvf, char var) {
    // Polynomial times one sin/cos/exponential factor: tabular, any degree.
    int ng = 0;
    int ig = -1;
    for (int i = 0; i < nvf; ++i) {
        const int rank = liate_rank(vf[i], var);
        if (rank >= 3) {
            ++ng;
            ig = i;
        } else if (rank < 2) {
            ng = -1;  // a log or inverse trig: the u = that rule below
            break;
        }
    }
    if (ng == 1) {
        Expr* p = nullptr;
        for (int i = 0; i < nvf; ++i) {
            if (i != ig) {
                p = (p == nullptr) ? vf[i]->clone() : Expr::mul(p, vf[i]->clone());
            }
        }
        if (p != nullptr) {
            Expr* r = integrate_tabular(p, vf[ig], var);
            if (r != nullptr) {
                return r;
            }
        }
    }

    // Pick u = lowest LIATE rank; dv = product of the rest.
    int iu = 0;
    for (int i = 1; i < nvf; ++i) {
        if (liate_rank(vf[i], var) < liate_rank(vf[iu], var)) {
            iu = i;
        }
    }
    const Expr* u = vf[iu];
    Expr* dv = nullptr;
    for (int i = 0; i < nvf; ++i) {
        if (i == iu) {
            continue;
        }
        dv = (dv == nullptr) ? vf[i]->clone() : Expr::mul(dv, vf[i]->clone());
    }
    if (dv == nullptr) {
        return nullptr;
    }
    Expr* v = integrate_rec(dv, var, false);
    if (v == nullptr) {
        return nullptr;
    }
    Expr* du = differentiate(u, var);
    if (du == nullptr) {
        return nullptr;
    }
    // Simplified first: x^2/2 * 1/x must reach the integrator as x/2.
    Expr* vdu = simplify(Expr::mul(v->clone(), du));
    Expr* rest = vdu == nullptr ? nullptr : integrate_rec(vdu, var, false);
    if (rest == nullptr) {
        return nullptr;  // by-parts did not close
    }
    return Expr::add(Expr::mul(u->clone(), v), Expr::mul(Expr::num(-1.0), rest));
}

Expr* integrate_mul(const Expr* e, char var, bool allow_parts) {
    Expr* konst = nullptr;
    const Expr* vf[kMaxFactors];
    int nvf = 0;
    for (const Expr* c = e->child; c != nullptr; c = c->next) {
        if (c->contains(var)) {
            if (nvf >= kMaxFactors) {
                return nullptr;
            }
            vf[nvf++] = c;
        } else {
            konst = (konst == nullptr) ? c->clone() : Expr::mul(konst, c->clone());
        }
    }
    if (konst == nullptr) {
        konst = Expr::num(1.0);
    }
    if (nvf == 0) {
        return Expr::mul(konst, Expr::var(var));  // integral of a constant
    }
    if (nvf == 1) {
        Expr* inner = integrate_rec(vf[0], var, allow_parts);
        return (inner == nullptr) ? nullptr : Expr::mul(konst, inner);
    }
    if (!allow_parts) {
        return nullptr;
    }
    Expr* parts = integrate_by_parts(vf, nvf, var);
    return (parts == nullptr) ? nullptr : Expr::mul(konst, parts);
}

// ---- Techniques beyond the basic rules --------------------------------------
//
// Tried only when the rules above have nothing (integrate_rec, below).

Expr* num_times(double c, Expr* e) {
    return c == 1.0 ? e : Expr::mul(Expr::num(c), e);
}

// sqrt(v) exactly: a whole number when v is a perfect square.
Expr* sqrt_of(double v) {
    // A perfect square, or the square of a simple fraction (9/4 -> 3/2).
    for (int q = 1; q <= 64; ++q) {
        const double r = std::round(std::sqrt(v * q * q));
        if (std::fabs(r * r - v * q * q) < 1e-9 * (1.0 + v * q * q)) {
            return Expr::num(r / q);
        }
    }
    return Expr::func("sqrt", Expr::num(v));
}

// c1*var + c0.
Expr* linear(double c1, double c0, char var) {
    Expr* x = num_times(c1, Expr::var(var));
    return c0 == 0.0 ? x : Expr::add(x, Expr::num(c0));
}

// Partial fractions, each piece integrated:
//   A/(qx-p)^j  -> (A/q) ln(qx-p), or A/(q(1-j)) (qx-p)^(1-j)
//   (Bx+C)/Q    -> B/(2a) ln(Q) + (C - Bb/(2a)) * 2/s * atan((2ax+b)/s),
//                  s = sqrt(4ac - b^2)
Expr* integrate_rational(const Expr* e, char var) {
    PartialFractions* pf = partial_fractions(e, var);
    if (pf == nullptr) {
        return nullptr;
    }
    Expr* sum = nullptr;
    auto add = [&](Expr* t) { sum = sum == nullptr ? t : Expr::add(sum, t); };
    for (int i = 0; i <= pf->quotient_deg; ++i) {
        if (pf->quotient[i] != 0.0) {
            add(num_times(pf->quotient[i] / (i + 1.0),
                          Expr::pow(Expr::var(var), Expr::num(i + 1.0))));
        }
    }
    for (int pi = 0; pi < pf->n; ++pi) {
        const auto& p = pf->piece[pi];
        if (!p.quadratic) {
            if (p.a == 0.0) {
                continue;
            }
            Expr* u = linear(p.f[1], p.f[0], var);
            if (p.power == 1) {
                add(num_times(p.a / p.f[1], ln_anti(u)));
            } else {
                const double j = p.power;
                add(num_times(p.a / (p.f[1] * (1.0 - j)), Expr::pow(u, Expr::num(1.0 - j))));
            }
            continue;
        }
        if (p.power != 1) {
            return nullptr;  // repeated quadratic factors: not done
        }
        const double a = p.f[2];
        const double b = p.f[1];
        const double c = p.f[0];
        const double big_b = p.a;
        const double big_c = p.b;
        if (big_b != 0.0) {
            const double qc[3] = {c, b, a};
            Expr* q = nullptr;
            for (int i = 2; i >= 0; --i) {
                if (qc[i] == 0.0) {
                    continue;
                }
                Expr* t = i == 0 ? Expr::num(qc[i])
                                 : num_times(qc[i], i == 1 ? Expr::var(var)
                                                           : Expr::pow(Expr::var(var),
                                                                       Expr::num(2.0)));
                q = q == nullptr ? t : Expr::add(q, t);
            }
            add(num_times(big_b / (2.0 * a), ln_anti(q)));
        }
        const double rest = big_c - big_b * b / (2.0 * a);
        if (rest != 0.0) {
            // rest/a * 1/((x + h)^2 + r^2) -> rest/(a r) * atan((x + h)/r),
            // h = b/(2a), r^2 = c/a - h^2 > 0 (no real root).
            const double h = b / (2.0 * a);
            Expr* r = sqrt_of(c / a - h * h);
            Expr* arg = r->is_num() ? linear(1.0 / r->num_val, h / r->num_val, var)
                                    : Expr::mul(linear(1.0, h, var),
                                                Expr::pow(r->clone(), Expr::num(-1.0)));
            Expr* coef = r->is_num() ? Expr::num(rest / (a * r->num_val))
                                     : Expr::mul(Expr::num(rest / a), Expr::pow(r, Expr::num(-1.0)));
            add(Expr::mul(coef, Expr::func("atan", arg)));
        }
    }
    return sum == nullptr ? Expr::num(0.0) : sum;
}

// Q^(+-1/2) with Q = c2*x^2 + c0: the arcsine and log forms.
Expr* integrate_sqrt_quadratic(const Expr* q, double power, char var) {
    double c[3] = {};
    int deg = 0;
    Expr* qx = expand(q);
    if (qx == nullptr || !poly_coeffs(qx, var, c, 2, &deg) || deg != 2 || c[1] != 0.0 ||
        c[0] == 0.0) {
        return nullptr;
    }
    const double c2 = c[2];
    const double c0 = c[0];
    if (c2 < 0.0 && c0 < 0.0) {
        return nullptr;  // never real
    }
    Expr* sq = sqrt_of(std::fabs(c2));
    Expr* root_q = Expr::func("sqrt", q->clone());
    // asin(x*sqrt(|c2|/c0)) or ln(sqrt(c2)*x + sqrt(Q))
    Expr* inverse = nullptr;
    if (c2 < 0.0) {
        inverse = Expr::func("asin", Expr::mul(Expr::var(var), sqrt_of(-c2 / c0)));
    } else {
        inverse = ln_anti(Expr::add(Expr::mul(sq->clone(), Expr::var(var)), root_q->clone()));
    }
    Expr* inv_sq = Expr::pow(sq, Expr::num(-1.0));
    if (power == -0.5) {
        return Expr::mul(inv_sq, inverse);
    }
    if (power == 0.5) {
        // x/2*sqrt(Q) + c0/(2 sqrt|c2|) * inverse
        Expr* first = Expr::mul(Expr::num(0.5), Expr::mul(Expr::var(var), root_q));
        return Expr::add(first, Expr::mul(Expr::num(c0 / 2.0), Expr::mul(inv_sq, inverse)));
    }
    return nullptr;
}

long long choose(int n, int k) {
    long long r = 1;
    for (int i = 1; i <= k; ++i) {
        r = r * (n - k + i) / i;
    }
    return r;
}

// fn(u)^n alone, n even, u = a*x + b, by the reduction formula
//   I(n) = -+ fn^(n-1)(u)*co(u)/(n a) + (n-1)/n I(n-2),  I(0) = x.
Expr* trig_power_even(const char* fn, const Expr* u, double a, int n, char var) {
    const bool is_sin = std::strcmp(fn, "sin") == 0;
    const char* co = is_sin ? "cos" : "sin";
    Expr* sum = nullptr;
    double scale = 1.0;  // product of the (n-1)/n factors so far
    for (int k = n; k >= 2; k -= 2) {
        Expr* t = Expr::mul(Expr::pow(Expr::func(fn, u->clone()), Expr::num(k - 1.0)),
                            Expr::func(co, u->clone()));
        const double c = scale * (is_sin ? -1.0 : 1.0) / (k * a);
        sum = sum == nullptr ? num_times(c, t) : Expr::add(sum, num_times(c, t));
        scale *= (k - 1.0) / k;
    }
    Expr* x = num_times(scale, Expr::var(var));
    return sum == nullptr ? x : Expr::add(sum, x);
}

// sin(u)^n * cos(u)^m, u = a*x + b. With an odd power, substitute the
// other function: m odd -> t = sin(u), cos^(m-1) = (1-t^2)^((m-1)/2);
// n odd likewise with t = cos(u). Both even: sin^n = (1-cos^2)^(n/2) and
// each cos power by reduction.
Expr* integrate_sin_cos(const Expr* u, double a, int n, int m, char var) {
    Expr* sum = nullptr;
    auto add = [&](Expr* t) { sum = sum == nullptr ? t : Expr::add(sum, t); };
    if (m % 2 == 1 || n % 2 == 1) {
        const bool use_sin = m % 2 == 1;
        const int keep = use_sin ? n : m;
        const int k = ((use_sin ? m : n) - 1) / 2;
        for (int j = 0; j <= k; ++j) {
            const int pw = keep + 2 * j + 1;
            double c = static_cast<double>(choose(k, j)) * (j % 2 == 0 ? 1.0 : -1.0) / pw / a;
            if (!use_sin) {
                c = -c;
            }
            add(num_times(c, Expr::pow(Expr::func(use_sin ? "sin" : "cos", u->clone()),
                                       Expr::num(pw))));
        }
        return sum;
    }
    if (n == 0) {
        return trig_power_even("cos", u, a, m, var);
    }
    if (m == 0) {
        return trig_power_even("sin", u, a, n, var);
    }
    const int k = n / 2;
    for (int j = 0; j <= k; ++j) {
        const double c = static_cast<double>(choose(k, j)) * (j % 2 == 0 ? 1.0 : -1.0);
        add(num_times(c, trig_power_even("cos", u, a, m + 2 * j, var)));
    }
    return sum;
}

// A product of sin(u)^n and cos(u)^m only (u linear): n, m out; false otherwise.
bool sin_cos_shape(const Expr* e, char var, const Expr** u, int* n, int* m) {
    *u = nullptr;
    *n = 0;
    *m = 0;
    for (const Expr* f = e->is_mul() ? e->child : e; f != nullptr;
         f = e->is_mul() ? f->next : nullptr) {
        if (!f->contains(var)) {
            return false;  // constants were taken out before this is called
        }
        const Expr* fn = f;
        int p = 1;
        if (f->is_pow()) {
            const Expr* ex = f->child->next;
            if (!ex->is_num() || ex->num_val < 1.0 || ex->num_val != std::floor(ex->num_val) ||
                ex->num_val > 32.0) {
                return false;
            }
            fn = f->child;
            p = static_cast<int>(ex->num_val);
        }
        if (!fn->is_func() || fn->child == nullptr) {
            return false;
        }
        const bool s = std::strcmp(fn->func_name, "sin") == 0;
        if (!s && std::strcmp(fn->func_name, "cos") != 0) {
            return false;
        }
        if (*u == nullptr) {
            *u = fn->child;
        } else if (!(*u)->equals(fn->child)) {
            return false;
        }
        (s ? *n : *m) += p;
    }
    return *u != nullptr;
}

Expr* try_sin_cos(const Expr* e, char var) {
    const Expr* u = nullptr;
    int n = 0;
    int m = 0;
    double a = 0.0;
    double b = 0.0;
    if (!sin_cos_shape(e, var, &u, &n, &m) || n + m < 2 || !is_linear(u, var, &a, &b) ||
        a == 0.0) {
        return nullptr;
    }
    return integrate_sin_cos(u, a, n, m, var);
}

// e^(k1 x + c1) times sin or cos(k2 x + c2), which come back after two
// rounds of parts:
//   e^L sin(M) -> e^L (k1 sin M - k2 cos M) / (k1^2 + k2^2)
//   e^L cos(M) -> e^L (k1 cos M + k2 sin M) / (k1^2 + k2^2)
Expr* try_exp_trig(const Expr* e, char var) {
    if (!e->is_mul() || e->child_count() != 2) {
        return nullptr;
    }
    const Expr* ex = nullptr;
    const Expr* tr = nullptr;
    for (const Expr* f = e->child; f != nullptr; f = f->next) {
        if ((f->is_pow() && f->child->is_var() && f->child->var_name == 'e') ||
            (f->is_func() && std::strcmp(f->func_name, "exp") == 0)) {
            ex = f;
        } else if (f->is_func() &&
                   (std::strcmp(f->func_name, "sin") == 0 || std::strcmp(f->func_name, "cos") == 0)) {
            tr = f;
        }
    }
    if (ex == nullptr || tr == nullptr || tr->child == nullptr) {
        return nullptr;
    }
    const Expr* l = ex->is_pow() ? ex->child->next : ex->child;
    double k1 = 0.0;
    double c1 = 0.0;
    double k2 = 0.0;
    double c2 = 0.0;
    if (l == nullptr || !is_linear(l, var, &k1, &c1) || !is_linear(tr->child, var, &k2, &c2) ||
        k1 == 0.0 || k2 == 0.0) {
        return nullptr;
    }
    const bool is_sin = std::strcmp(tr->func_name, "sin") == 0;
    const Expr* mm = tr->child;
    Expr* s = Expr::func("sin", mm->clone());
    Expr* c = Expr::func("cos", mm->clone());
    Expr* inner = is_sin ? Expr::add(num_times(k1, s), num_times(-k2, c))
                         : Expr::add(num_times(k1, c), num_times(k2, s));
    return Expr::mul(Expr::num(1.0 / (k1 * k1 + k2 * k2)), Expr::mul(ex->clone(), inner));
}

// Substitution: the integrand is F(u) * u' times a constant, for some
// inner expression u (a function's argument, a power's base or exponent, or
// a factor itself) — x*(x^2+1)^5, cos(x)*e^sin(x), ln(x)/x. u is replaced
// by a placeholder variable, integrated, and put back.
constexpr char kPlaceholder = '$';
int g_sub_depth = 0;

Expr* try_substitution(const Expr* e, char var) {
    if (g_sub_depth >= 2) {
        return nullptr;
    }
    const Expr* cand[24];
    int nc = 0;
    auto consider = [&](const Expr* u) {
        double a = 0.0;
        double b = 0.0;
        if (u == nullptr || nc >= 24 || !u->contains(var) || u->is_var() ||
            is_linear(u, var, &a, &b)) {
            return;
        }
        for (int i = 0; i < nc; ++i) {
            if (cand[i]->equals(u)) {
                return;
            }
        }
        cand[nc++] = u;
    };
    // Through products and powers, two levels: (x*ln(x))^-1 offers ln(x).
    auto gather = [&](auto&& self, const Expr* f, int depth) -> void {
        if (depth > 2) {
            return;
        }
        if (f->is_func()) {
            consider(f->child);
            consider(f);
        } else if (f->is_pow()) {
            consider(f->child->next->contains(var) ? f->child->next : f->child);
            self(self, f->child, depth + 1);
        } else if (f->is_mul()) {
            for (const Expr* c = f->child; c != nullptr; c = c->next) {
                self(self, c, depth + 1);
            }
        }
    };
    gather(gather, e, 0);
    ++g_sub_depth;
    Expr* result = nullptr;
    for (int i = 0; i < nc && result == nullptr; ++i) {
        const Expr* u = cand[i];
        Expr* du = differentiate(u, var);
        du = du == nullptr ? nullptr : simplify(du);
        if (du == nullptr || du->is_zero()) {
            continue;
        }
        Expr* ratio = simplify(Expr::mul(e->clone(), Expr::pow(du, Expr::num(-1.0))));
        if (ratio == nullptr) {
            continue;
        }
        Expr* placeholder = Expr::var(kPlaceholder);
        Expr* in_t = ratio->replace(u, placeholder);
        if (in_t == nullptr || in_t->contains(var)) {
            continue;
        }
        Expr* it = integrate_rec(in_t, kPlaceholder, true);
        if (it != nullptr) {
            result = it->replace(placeholder, u);
        }
    }
    --g_sub_depth;
    return result;
}

Expr* integrate_more(const Expr* e, char var) {
    if (e->is_mul() || e->is_pow()) {
        // Constants out front first, so the shapes below see the rest.
        Expr* konst = nullptr;
        Expr* rest = nullptr;
        for (const Expr* f = e->is_mul() ? e->child : e; f != nullptr;
             f = e->is_mul() ? f->next : nullptr) {
            if (f->contains(var)) {
                rest = rest == nullptr ? f->clone() : Expr::mul(rest, f->clone());
            } else {
                konst = konst == nullptr ? f->clone() : Expr::mul(konst, f->clone());
            }
        }
        if (konst != nullptr && rest != nullptr) {
            Expr* r = integrate_more(rest, var);
            return r == nullptr ? nullptr : Expr::mul(konst, r);
        }
    }
    if (Expr* r = try_sin_cos(e, var)) {
        return r;
    }
    if (Expr* r = try_exp_trig(e, var)) {
        return r;
    }
    if (e->is_pow() && e->child->next->is_num() &&
        (e->child->next->num_val == 0.5 || e->child->next->num_val == -0.5)) {
        if (Expr* r = integrate_sqrt_quadratic(e->child, e->child->next->num_val, var)) {
            return r;
        }
    }
    if (e->is_func() && std::strcmp(e->func_name, "sqrt") == 0 && e->child != nullptr) {
        if (Expr* r = integrate_sqrt_quadratic(e->child, 0.5, var)) {
            return r;
        }
    }
    if (e->is_pow() && e->child->is_func() && std::strcmp(e->child->func_name, "sqrt") == 0 &&
        e->child->next->is_num() && e->child->next->num_val == -1.0) {
        if (Expr* r = integrate_sqrt_quadratic(e->child->child, -0.5, var)) {
            return r;
        }
    }
    if (Expr* r = integrate_rational(e, var)) {
        return r;
    }
    return try_substitution(e, var);
}

Expr* integrate_basic(const Expr* e, char var, bool allow_parts);

Expr* integrate_rec(const Expr* e, char var, bool allow_parts) {
    if (e == nullptr) {
        return nullptr;
    }
    Expr* r = integrate_basic(e, var, allow_parts);
    if (r == nullptr && !g_cas_pool.overflowed() && allow_parts) {
        r = integrate_more(e, var);
    }
    return r;
}

Expr* integrate_basic(const Expr* e, char var, bool allow_parts) {
    if (e == nullptr) {
        return nullptr;
    }
    if (!e->contains(var)) {
        return Expr::mul(e->clone(), Expr::var(var));  // ∫ c dx = c*x
    }
    switch (e->type) {
        case ExprType::kVar:
            return Expr::mul(Expr::num(0.5), Expr::pow(Expr::var(var), Expr::num(2.0)));
        case ExprType::kNeg: {
            Expr* i = integrate_rec(e->child, var, allow_parts);
            return (i == nullptr) ? nullptr : Expr::mul(Expr::num(-1.0), i);
        }
        case ExprType::kAdd: {
            Expr* sum = nullptr;
            for (const Expr* c = e->child; c != nullptr; c = c->next) {
                Expr* i = integrate_rec(c, var, allow_parts);
                if (i == nullptr) {
                    return nullptr;
                }
                sum = (sum == nullptr) ? i : Expr::add(sum, i);
            }
            return sum;
        }
        case ExprType::kMul:
            return integrate_mul(e, var, allow_parts);
        case ExprType::kPow:
            return integrate_pow(e, var);
        case ExprType::kFunc:
            return integrate_func(e, var);
        default:
            return nullptr;
    }
}

}  // namespace


Expr* integrate(const Expr* expr, char var) {
    Expr* raw = integrate_rec(expr, var, true);
    return (raw == nullptr) ? nullptr : spread_numbers(simplify(raw));
}

namespace {
struct NumIntegrand {
    const Expr* e;
    char var;
};
double num_eval(void* ctx, calc_t x) {
    auto* n = static_cast<NumIntegrand*>(ctx);
    return eval_const(n->e, n->var, x);
}
}  // namespace

DefIntResult definite_integrate(const Expr* expr, char var, const Expr* lower, const Expr* upper) {
    DefIntResult res;
    const double lo = eval_const(lower, var, 0.0);
    const double hi = eval_const(upper, var, 0.0);

    Expr* anti = integrate(expr, var);
    if (anti != nullptr) {
        res.has_symbolic = true;
        res.antideriv = anti;
        if (!std::isnan(lo) && !std::isnan(hi)) {
            const double fv = eval_const(anti, var, hi) - eval_const(anti, var, lo);
            if (!std::isnan(fv)) {
                res.has_numeric = true;
                res.numeric_val = fv;
                return res;
            }
        }
    }
    // Numeric fallback: Gauss-Kronrod (Phase 4B), evaluating the Expr directly.
    if (!std::isnan(lo) && !std::isnan(hi)) {
        NumIntegrand ctx{expr, var};
        const IntegralResult ir = numeric_integral_fn(num_eval, &ctx, lo, hi);
        res.numeric_val = ir.value;
        res.has_numeric = ir.converged;
    }
    return res;
}

}  // namespace math::cas
