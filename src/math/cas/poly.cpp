#include "math/cas/poly.hpp"

#include <cmath>
#include <cstring>

namespace math::cas {

namespace {

// i^n for integer n.
cplx i_pow(int n) {
    switch (((n % 4) + 4) % 4) {
        case 0:
            return {1.0, 0.0};
        case 1:
            return {0.0, 1.0};
        case 2:
            return {-1.0, 0.0};
        default:
            return {0.0, -1.0};
    }
}

bool nonneg_int(const Expr* e, int* out) {
    if (!e->is_num()) {
        return false;
    }
    const double p = e->num_val;
    // The upper bound keeps the cast defined (x^1e30, upstream f1a34ad).
    if (p < 0.0 || p > 1e6 || std::floor(p) != p) {
        return false;
    }
    *out = static_cast<int>(p);
    return true;
}

// Classify one factor as coeff * var^power. The symbol 'i' (when it is not
// the variable being solved for) is the imaginary unit and folds into the
// coefficient. Returns false for anything else (another variable, a
// function of var, a fractional power, ...).
bool factor_term(const Expr* f, char var, cplx* coeff, int* power) {
    const bool imag_unit = var != 'i';
    switch (f->type) {
        case ExprType::kNum:
            *coeff = f->num_val;
            *power = 0;
            return true;
        case ExprType::kVar:
            if (f->var_name == var) {
                *coeff = 1.0;
                *power = 1;
                return true;
            }
            if (imag_unit && f->var_name == 'i') {
                *coeff = cplx(0.0, 1.0);
                *power = 0;
                return true;
            }
            return false;
        case ExprType::kPow: {
            const Expr* base = f->child;
            int p = 0;
            if (!base->is_var() || !nonneg_int(base->next, &p)) {
                return false;
            }
            if (base->var_name == var) {
                *coeff = 1.0;
                *power = p;
                return true;
            }
            if (imag_unit && base->var_name == 'i') {
                *coeff = i_pow(p);
                *power = 0;
                return true;
            }
            return false;
        }
        case ExprType::kNeg: {
            if (!factor_term(f->child, var, coeff, power)) {
                return false;
            }
            *coeff = -*coeff;
            return true;
        }
        default:
            return false;
    }
}

// Classify a single (expanded) term as coeff * var^power.
bool monomial(const Expr* t, char var, cplx* coeff, int* power) {
    if (t->is_mul()) {
        cplx c = 1.0;
        int pw = 0;
        for (const Expr* f = t->child; f != nullptr; f = f->next) {
            cplx fc;
            int fp = 0;
            if (!factor_term(f, var, &fc, &fp)) {
                return false;
            }
            c *= fc;
            pw += fp;
        }
        *coeff = c;
        *power = pw;
        return true;
    }
    if (t->is_neg() && t->child->is_mul()) {
        if (!monomial(t->child, var, coeff, power)) {
            return false;
        }
        *coeff = -*coeff;
        return true;
    }
    return factor_term(t, var, coeff, power);
}

// out[0..*deg] *= b[0..bd] (convolution through scratch prod). False if the
// product would exceed maxdeg.
bool poly_mul_into(cplx* out, int* deg, const cplx* b, int bd, int maxdeg, cplx* prod) {
    if (*deg + bd > maxdeg) {
        return false;
    }
    for (int i = 0; i <= *deg + bd; ++i) {
        prod[i] = 0.0;
    }
    for (int i = 0; i <= *deg; ++i) {
        for (int j = 0; j <= bd; ++j) {
            prod[i + j] += out[i] * b[j];
        }
    }
    *deg += bd;
    for (int i = 0; i <= *deg; ++i) {
        out[i] = prod[i];
    }
    return true;
}

// Per-level temporaries for poly_eval_tree. They live in the CAS pool's
// scratch end, not on the stack: this recurses once per tree level and core
// 0 has a 4 KB stack (D45), so the frame itself must stay small.
struct TreeScratch {
    cplx t[kRootsMaxDeg + 1];
    cplx prod[kRootsMaxDeg + 1];
};

constexpr int kMaxTreeDepth = 16;  // parser caps nesting at 12

// Coefficients of e (low-first) as a polynomial in var, computed straight
// from the tree with no node allocation. *deg is the formal degree (the
// leading coefficient may cancel to 0; poly_from_tree trims).
bool poly_eval_tree(const Expr* e, char var, cplx* out, int maxdeg, int* deg, int depth) {
    for (int i = 0; i <= maxdeg; ++i) {
        out[i] = 0.0;
    }
    *deg = 0;
    if (depth > kMaxTreeDepth) {
        return false;
    }
    switch (e->type) {
        case ExprType::kNum:
            out[0] = e->num_val;
            return true;
        case ExprType::kVar:
            if (e->var_name == var) {
                if (maxdeg < 1) {
                    return false;
                }
                out[1] = 1.0;
                *deg = 1;
                return true;
            }
            if (var != 'i' && e->var_name == 'i') {
                out[0] = cplx(0.0, 1.0);
                return true;
            }
            return false;
        case ExprType::kNeg:
            if (!poly_eval_tree(e->child, var, out, maxdeg, deg, depth + 1)) {
                return false;
            }
            for (int i = 0; i <= *deg; ++i) {
                out[i] = -out[i];
            }
            return true;
        default:
            break;
    }

    ScratchScope scope;
    auto* s = static_cast<TreeScratch*>(scope.alloc(sizeof(TreeScratch), alignof(TreeScratch)));
    if (s == nullptr) {
        return false;
    }
    switch (e->type) {
        case ExprType::kAdd:
            for (const Expr* c = e->child; c != nullptr; c = c->next) {
                int td = 0;
                if (!poly_eval_tree(c, var, s->t, maxdeg, &td, depth + 1)) {
                    return false;
                }
                for (int i = 0; i <= td; ++i) {
                    out[i] += s->t[i];
                }
                if (td > *deg) {
                    *deg = td;
                }
            }
            return true;
        case ExprType::kMul:
            out[0] = 1.0;
            for (const Expr* c = e->child; c != nullptr; c = c->next) {
                int td = 0;
                if (!poly_eval_tree(c, var, s->t, maxdeg, &td, depth + 1) ||
                    !poly_mul_into(out, deg, s->t, td, maxdeg, s->prod)) {
                    return false;
                }
            }
            return true;
        case ExprType::kPow: {
            const Expr* base = e->child;
            const Expr* ex = base->next;
            int bd = 0;
            if (!ex->is_num() || !poly_eval_tree(base, var, s->t, maxdeg, &bd, depth + 1)) {
                return false;
            }
            const double p = ex->num_val;
            if (bd == 0) {
                // Constant base: any real power (x/2 parses as x*2^-1).
                out[0] = std::pow(s->t[0], p);
                return std::isfinite(out[0].real()) && std::isfinite(out[0].imag());
            }
            // A cap on p too: a constant base (bd == 0) passes bd * p, and
            // 2^1e30 would loop that many times (and overflow the cast).
            if (p < 0.0 || p > 1024.0 || std::floor(p) != p || bd * p > maxdeg) {
                return false;
            }
            out[0] = 1.0;
            for (int k = 0; k < static_cast<int>(p); ++k) {
                if (!poly_mul_into(out, deg, s->t, bd, maxdeg, s->prod)) {
                    return false;
                }
            }
            return true;
        }
        case ExprType::kFunc: {
            if (e->child == nullptr) {
                if (std::strcmp(e->func_name, "pi") == 0) {
                    out[0] = 3.141592653589793;
                    return true;
                }
                return false;
            }
            int ad = 0;
            // sqrt of a constant is a numeric coefficient (x^2 = sqrt(2)).
            if (std::strcmp(e->func_name, "sqrt") != 0 ||
                !poly_eval_tree(e->child, var, s->t, maxdeg, &ad, depth + 1) || ad != 0) {
                return false;
            }
            const cplx a = s->t[0];
            out[0] = (a.imag() == 0.0 && a.real() >= 0.0) ? cplx(std::sqrt(a.real()), 0.0)
                                                          : std::sqrt(a);
            return true;
        }
        default:
            return false;
    }
}

}  // namespace

bool poly_from_tree(const Expr* e, char var, cplx* coeffs, int maxdeg, int* degree) {
    if (e == nullptr || maxdeg > kRootsMaxDeg) {
        return false;
    }
    int d = 0;
    if (!poly_eval_tree(e, var, coeffs, maxdeg, &d, 0)) {
        return false;
    }
    // Clean cancellation noise (e.g. (x+0.1)^2 - x^2 - 0.2x leaves ~1e-17).
    double scale = 0.0;
    for (int i = 0; i <= d; ++i) {
        scale = std::fmax(scale, std::abs(coeffs[i]));
    }
    for (int i = 0; i <= d; ++i) {
        if (std::abs(coeffs[i]) <= 1e-13 * scale) {
            coeffs[i] = 0.0;
        }
    }
    *degree = 0;
    for (int i = d; i >= 0; --i) {
        if (coeffs[i] != 0.0) {
            *degree = i;
            break;
        }
    }
    return true;
}

bool poly_coeffs_complex(const Expr* f, char var, cplx* coeffs, int maxdeg, int* degree) {
    for (int i = 0; i <= maxdeg; ++i) {
        coeffs[i] = 0.0;
    }
    *degree = 0;
    if (f == nullptr) {
        return false;  // e.g. expand() ran out of pool
    }

    auto accumulate = [&](const Expr* t) -> bool {
        cplx c = 0.0;
        int p = 0;
        if (!monomial(t, var, &c, &p) || p > maxdeg) {
            return false;
        }
        coeffs[p] += c;
        return true;
    };

    if (f->is_add()) {
        for (const Expr* t = f->child; t != nullptr; t = t->next) {
            if (!accumulate(t)) {
                return false;
            }
        }
    } else if (!accumulate(f)) {
        return false;
    }

    for (int i = maxdeg; i >= 0; --i) {
        if (coeffs[i] != 0.0) {
            *degree = i;
            break;
        }
    }
    return true;
}

bool poly_coeffs(const Expr* f, char var, double* coeffs, int maxdeg, int* degree) {
    cplx c[kRootsMaxDeg + 1];
    if (maxdeg > kRootsMaxDeg || !poly_coeffs_complex(f, var, c, maxdeg, degree)) {
        return false;
    }
    for (int i = 0; i <= maxdeg; ++i) {
        if (c[i].imag() != 0.0) {
            return false;  // genuinely complex coefficient
        }
        coeffs[i] = c[i].real();
    }
    return true;
}

}  // namespace math::cas
