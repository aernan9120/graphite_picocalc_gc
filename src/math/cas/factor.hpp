#pragma once

#include "math/cas/expr.hpp"

// Polynomial factoring (Phase 5, phase5-spec.md §7, tasks 4D.11-4D.12).
// Handles common-factor (content + lowest power of var) extraction, and
// integer-root factoring via the rational-root theorem + synthetic division
// (covers difference-of-squares and quadratics whose roots are rational, and
// degree 3-4 with rational roots). Returns the factored form, or the
// (expanded) original if no factoring was found. Numeric-coefficient
// univariate polynomials only.
namespace math::cas {

Expr* factor(const Expr* expr, char var);

// The MODE screen's Factor setting: RATIONAL (false, the default) keeps
// factors with rational coefficients, x^2 - 2 staying whole; RADICAL also
// splits quadratics with square roots, (x - sqrt(2))*(x + sqrt(2)), and,
// when complex numbers are on, into complex factors too. cas_eval passes
// the number mode in as `complex` for each evaluation.
void set_factor_radicals(bool on);
bool factor_radicals();
void set_factor_complex(bool complex);

// A quotient of polynomials in `var` with their common factors divided out:
// (x^2-1)/(x-1) -> x+1. nullptr when `expr` is not such a quotient or
// nothing cancels (the caller keeps what it had). Common factors are the
// denominator's rational ones (degree 1, 2 or 4) that divide the numerator.
Expr* cancel(const Expr* expr, char var);

// A sum of fractions over one denominator, their least common multiple
// kept factored: 1/(x-1) + 1/(x+1) -> 2*x / ((x-1)*(x+1)). nullptr when
// `expr` is not a sum with a fraction in it.
Expr* comdenom(const Expr* expr);

// The numerator or denominator of `expr` once over a common denominator
// (1 for an expression with no fraction).
Expr* numer(const Expr* expr);
Expr* denom(const Expr* expr);

// Partial fractions of a quotient of polynomials in `var` whose
// denominator splits over the rationals into linear and quadratic factors:
//   N/D = Q + sum A/(q*x - p)^j + sum (B*x + C)/(a*x^2 + b*x + c)^j
// Pool-allocated; nullptr when `expr` is not such a quotient.
struct PartialFractions {
    double quotient[17];  // Q, low-first
    int quotient_deg = -1;  // -1: no polynomial part
    struct Piece {
        bool quadratic;   // else linear
        double f[3];      // the factor, low-first: q*x - p is {-p, q}
        int power;        // j
        double a;         // A, or B (the x coefficient) for a quadratic
        double b;         // C for a quadratic
    };
    Piece piece[16];
    int n = 0;
};
PartialFractions* partial_fractions(const Expr* expr, char var);

// The same, as an expression: partfrac((x+3)/(x^2-1)) -> 2/(x-1) - 1/(x+1).
Expr* partfrac(const Expr* expr, char var);

}  // namespace math::cas
