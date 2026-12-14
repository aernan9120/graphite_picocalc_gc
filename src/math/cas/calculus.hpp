#pragma once

#include "math/cas/expr.hpp"

// Commands beyond the original six (cas_eval dispatches them): limits,
// Taylor polynomials, symbolic sums and products, and linear systems.
namespace math::cas {

// A named infinity: the nullary function "inf" (serialized "inf"), with a
// sign carried by an ordinary -1 factor. Only ever a result or a bound.
Expr* infinity(int sign);
bool is_infinity(const Expr* e, int* sign);

// limit of e as var -> point (an expression, or infinity()). dir: 0 two-
// sided, +1 from the right, -1 from the left. nullptr when it does not
// exist or cannot be found; *err says which.
Expr* limit(const Expr* e, char var, const Expr* point, int dir, const char** err);

// Taylor polynomial of e in var about `point` up to (var-point)^order.
Expr* taylor(const Expr* e, char var, int order, const Expr* point, const char** err);

// sum / product of e for var = lo..hi. hi may be a letter (n) or infinity:
// closed forms for polynomials in var (Faulhaber) and geometric terms;
// numeric bounds are added up exactly.
Expr* sum_of(const Expr* e, char var, const Expr* lo, const Expr* hi, const char** err);
Expr* product_of(const Expr* e, char var, const Expr* lo, const Expr* hi, const char** err);

// A linear system: n equations in the n letters vars[]. Writes the
// solution values to out[]; false with *err when there is no unique one.
bool solve_linear(Expr* const* eqs, int n, const char* vars, Expr** out, const char** err);

}  // namespace math::cas
