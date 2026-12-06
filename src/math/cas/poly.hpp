#pragma once

#include "math/cas/expr.hpp"
#include "math/cas/roots.hpp"

// Shared polynomial helpers for solve/factor (Phase 5). Operate on numeric
// (constant-coefficient) univariate polynomials in a chosen variable.
namespace math::cas {

// Extract numeric coefficients of `f` in `var` into coeffs[0..*degree]
// (coeffs[k] is the coefficient of var^k). `f` should be expand()ed first.
// Returns false if `f` is not a polynomial in `var` with purely numeric
// coefficients, or its degree exceeds maxdeg. coeffs must hold maxdeg+1
// entries. maxdeg <= kRootsMaxDeg. The imaginary unit i is accepted only
// where it cancels to a real coefficient (e.g. i^2).
bool poly_coeffs(const Expr* f, char var, double* coeffs, int maxdeg, int* degree);
// As poly_coeffs, but coefficients may be complex: the symbol i (unless it
// is var itself) is the imaginary unit. maxdeg <= kRootsMaxDeg.
bool poly_coeffs_complex(const Expr* f, char var, cplx* coeffs, int maxdeg, int* degree);

// Coefficients of an arbitrary (unexpanded) tree in var, computed directly
// with no pool allocation: sums, products, non-negative integer powers,
// negation, constants (including i, pi, sqrt(c) and c^r). Returns false for
// anything that is not a polynomial of degree <= maxdeg (<= kRootsMaxDeg).
// Unlike expand() + poly_coeffs(), this cannot run out of CAS pool on
// products such as (x^2+x-4)*(x^3-2x^2+x+1).
bool poly_from_tree(const Expr* e, char var, cplx* coeffs, int maxdeg, int* degree);

}  // namespace math::cas
