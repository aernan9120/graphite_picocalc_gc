#include "math/cas/cas_eval.hpp"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <iterator>

#include "math/cas/calculus.hpp"
#include "math/cas/derivative.hpp"
#include "math/cas/expand.hpp"
#include "math/cas/factor.hpp"
#include "math/cas/integrate.hpp"
#include "math/cas/parser.hpp"
#include "math/cas/serialize.hpp"
#include "math/cas/simplify.hpp"
#include "math/cas/solve.hpp"

namespace math::cas {

namespace {

constexpr int kMaxArgs = 4;


// Trim leading/trailing ASCII spaces; returns a pointer into `s` and writes
// the trimmed length to *len.
const char* trim(const char* s, std::size_t* len) {
    while (*s == ' ') {
        ++s;
    }
    std::size_t n = std::strlen(s);
    while (n > 0 && s[n - 1] == ' ') {
        --n;
    }
    *len = n;
    return s;
}

bool is_known_op(const char* name, std::size_t name_len) {
    return is_command_name(name, name_len);  // one list, in the parser
}

// Split the (already inner) argument string at top-level commas — commas
// inside nested parens are not separators. Writes up to kMaxArgs NUL-terminated
// pieces into arg_buf[i] (each capacity kArgCap) and returns the count, or -1
// if there are too many args or one is too long.
constexpr std::size_t kArgCap = 96;
int split_args(const char* inner, char arg_buf[kMaxArgs][kArgCap]) {
    int count = 0;
    int depth = 0;
    std::size_t out = 0;
    if (count >= kMaxArgs) {
        return -1;
    }
    for (const char* p = inner;; ++p) {
        const char c = *p;
        if (c == '(' || c == '{') {
            ++depth;
        } else if (c == ')' || c == '}') {
            --depth;
        }
        if ((c == ',' && depth == 0) || c == '\0') {
            arg_buf[count][out < kArgCap ? out : kArgCap - 1] = '\0';
            ++count;
            out = 0;
            if (c == '\0') {
                break;
            }
            if (count >= kMaxArgs) {
                return -1;
            }
            continue;
        }
        if (out + 1 >= kArgCap) {
            return -1;
        }
        arg_buf[count][out++] = c;
    }
    return count;
}

// A single-letter (a-z) argument names a variable; anything else is invalid.
bool arg_is_var(const char* arg, char* out_var) {
    std::size_t len = 0;
    const char* t = trim(arg, &len);
    if (len == 1 && std::islower(static_cast<unsigned char>(t[0])) != 0) {
        *out_var = t[0];
        return true;
    }
    return false;
}

// Parse an integer literal argument (for diff's order n). Returns false when
// the argument is not a plain non-negative integer.
bool arg_is_int(const char* arg, int* out_n) {
    std::size_t len = 0;
    const char* t = trim(arg, &len);
    if (len == 0) {
        return false;
    }
    int n = 0;
    for (std::size_t i = 0; i < len; ++i) {
        if (std::isdigit(static_cast<unsigned char>(t[i])) == 0) {
            return false;
        }
        n = n * 10 + (t[i] - '0');
    }
    *out_n = n;
    return true;
}

HomeResult make_error(const char* msg, const char* op, char var) {
    HomeResult r;
    r.kind = HomeKind::kError;
    r.error = msg;
    r.var = var;
    std::snprintf(r.op, sizeof(r.op), "%s", op);
    return r;
}

}  // namespace

namespace {
std::uint8_t* g_fast = nullptr;
std::size_t g_fast_bytes = 0;
std::uint8_t* g_big = nullptr;
std::size_t g_big_bytes = 0;

HomeResult evaluate_once(const char* input, bool allow_complex);
Expr* nested_command(const char* op, const char* inner, int depth, const char** err);
}  // namespace

void set_memory(std::uint8_t* fast, std::size_t fast_bytes, std::uint8_t* big,
                std::size_t big_bytes) {
    g_fast = fast;
    g_fast_bytes = fast != nullptr ? fast_bytes : 0;
    g_big = big;
    g_big_bytes = big != nullptr ? big_bytes : 0;
    g_cas_pool.set_region(g_fast, g_fast_bytes);
}

std::size_t format_solutions(const HomeResult& r, char* buf, std::size_t cap) {
    if (cap == 0) {
        return 0;
    }
    std::size_t w = 0;
    auto put = [&](const char* s) {
        while (*s != '\0' && w + 1 < cap) {
            buf[w++] = *s++;
        }
        buf[w] = '\0';
    };
    char head[8];
    if (r.system) {
        for (int i = 0; i < r.count && w + 1 < cap; ++i) {
            std::snprintf(head, sizeof(head), i == 0 ? "%c = " : ", %c = ", r.vars[i]);
            put(head);
            w += expr_to_string(r.solutions[i], buf + w, cap - w);
        }
        buf[w < cap ? w : cap - 1] = '\0';
        return w;
    }
    std::snprintf(head, sizeof(head), "%c = {", r.var);
    put(head);
    for (int i = 0; i < r.count && w + 1 < cap; ++i) {
        if (i > 0) {
            put(",");
        }
        w += expr_to_string(r.solutions[i], buf + w, cap - w);
    }
    put("}");
    return w;
}

HomeResult evaluate_home(const char* input, bool allow_complex) {
    set_command_hook(&nested_command);
    set_factor_complex(allow_complex);
    g_cas_pool.set_region(g_fast, g_fast_bytes);
    HomeResult r = evaluate_once(input, allow_complex);
    if (g_big != nullptr && g_cas_pool.overflowed()) {
        // Too big for fast memory: run it again with room to spare.
        g_cas_pool.set_region(g_big, g_big_bytes);
        r = evaluate_once(input, allow_complex);
    }
    return r;
}

namespace {

// The expression's first variable other than the constants e and i;
// `fallback` when it has none.
char first_var(const Expr* e, char fallback) {
    if (e == nullptr) {
        return fallback;
    }
    if (e->is_var() && e->var_name != 'e' && e->var_name != 'i') {
        return e->var_name;
    }
    if (e->is_num() || e->is_var()) {
        return fallback;
    }
    for (const Expr* c = e->child; c != nullptr; c = c->next) {
        const char v = first_var(c, 0);
        if (v != 0) {
            return v;
        }
    }
    return fallback;
}

// A term of the sum `e` has `var` below the bar.
bool has_fraction_in(const Expr* e, char var) {
    for (const Expr* t = e->child; t != nullptr; t = t->next) {
        for (const Expr* f = t->is_mul() ? t->child : t; f != nullptr;
             f = t->is_mul() ? f->next : nullptr) {
            if (f->is_pow() && f->child->contains(var) && f->child->next->is_num() &&
                f->child->next->num_val < 0.0) {
                return true;
            }
        }
    }
    return false;
}

// A bound or point: an expression, or inf / -inf / infinity.
Expr* parse_bound(const char* text, int depth, const char** err) {
    std::size_t len = 0;
    const char* t = trim(text, &len);
    int sign = 1;
    if (len > 0 && (t[0] == '-' || t[0] == '+')) {
        sign = t[0] == '-' ? -1 : 1;
        ++t;
        --len;
    }
    if ((len == 3 && std::strncmp(t, "inf", 3) == 0) ||
        (len == 8 && std::strncmp(t, "infinity", 8) == 0)) {
        return infinity(sign);
    }
    return parse_expr(text, err, depth);
}

// sum()/prod() are CAS commands only in the 4-argument form with a letter
// second; sum(L1) and friends stay the list functions.
bool is_series_shape(const char* op, int argc, char args[][kArgCap]) {
    char v = 0;
    return (std::strcmp(op, "sum") != 0 && std::strcmp(op, "prod") != 0) ||
           (argc == 4 && arg_is_var(args[1], &v));
}

// One command on its split arguments, for an expression result: every
// command but solve, whose list of solutions is the top level's alone.
// `depth`: the expression nesting already used around it (parser.hpp).
// nullptr with *err set (or the pool overflowed) on failure.
Expr* run_command(const char* op, char args[][kArgCap], int argc, char var, int depth,
                  const char** err) {
    Expr* e = parse_expr(args[0], err, depth);
    if (e == nullptr) {
        if (*err == nullptr) {
            *err = "Parse error";
        }
        return nullptr;
    }
    if (std::strcmp(op, "limit") == 0) {
        if (argc < 3) {
            *err = "limit(e,x,point)";
            return nullptr;
        }
        Expr* point = parse_bound(args[2], depth, err);
        int dir = 0;
        if (point == nullptr) {
            return nullptr;
        }
        if (argc == 4) {
            std::size_t dl = 0;
            const char* d = trim(args[3], &dl);
            dir = (dl == 2 && d[0] == '-' && d[1] == '1') ? -1 : (dl == 1 && d[0] == '1') ? 1 : 2;
            if (dir == 2) {
                *err = "Direction 1 or -1";
                return nullptr;
            }
        }
        return limit(e, var, point, dir, err);
    }
    if (std::strcmp(op, "taylor") == 0) {
        int n = 0;
        if (argc < 3 || !arg_is_int(args[2], &n)) {
            *err = "taylor(e,x,order)";
            return nullptr;
        }
        Expr* point = argc == 4 ? parse_expr(args[3], err, depth) : Expr::num(0.0);
        return point == nullptr ? nullptr : taylor(e, var, n, point, err);
    }
    if (std::strcmp(op, "sum") == 0 || std::strcmp(op, "prod") == 0) {
        Expr* lo = parse_bound(args[2], depth, err);
        Expr* hi = parse_bound(args[3], depth, err);
        if (lo == nullptr || hi == nullptr) {
            *err = "Bad bounds";
            return nullptr;
        }
        return op[0] == 's' ? sum_of(e, var, lo, hi, err) : product_of(e, var, lo, hi, err);
    }
    if (std::strcmp(op, "partfrac") == 0) {
        Expr* r = partfrac(simplify(e), var);
        if (r == nullptr && !g_cas_pool.overflowed()) {
            *err = "Not a fraction that splits";
        }
        return r;
    }
    if (std::strcmp(op, "comdenom") == 0) {
        Expr* s = simplify(e);
        Expr* r = s == nullptr ? nullptr : comdenom(s);
        return r != nullptr ? r : s;
    }
    if (std::strcmp(op, "numer") == 0 || std::strcmp(op, "denom") == 0) {
        Expr* s = simplify(e);
        if (s == nullptr) {
            return nullptr;
        }
        return op[0] == 'n' ? numer(s) : denom(s);
    }
    if (std::strcmp(op, "simplify") == 0) {
        Expr* r = simplify(e);
        // (x^2-1)/(x-1) -> x+1. With no variable given, in the
        // expression's own (its first letter other than e and i).
        if (argc < 2) {
            var = first_var(r, var);
        }
        // A sum with fractions in it goes over one denominator first:
        // 1/(x-1) - 1/(x+1) -> 2/((x-1)*(x+1)).
        if (r != nullptr && r->is_add() && has_fraction_in(r, var)) {
            Expr* cd = comdenom(r);
            if (cd != nullptr) {
                r = cd;
            }
        }
        Expr* c = cancel(r, var);
        return c != nullptr ? c : r;
    }
    if (std::strcmp(op, "expand") == 0) {
        return expand(e);
    }
    if (std::strcmp(op, "factor") == 0) {
        return factor(e, var);
    }
    if (std::strcmp(op, "diff") == 0) {
        int n = 1;
        if (argc >= 3 && !arg_is_int(args[2], &n)) {
            *err = "Bad order";
            return nullptr;
        }
        return differentiate_n(e, var, n);
    }
    if (std::strcmp(op, "integ") == 0) {
        if (argc == 4) {
            Expr* lo = parse_expr(args[2], err, depth);
            Expr* hi = parse_expr(args[3], err, depth);
            if (lo == nullptr || hi == nullptr) {
                *err = "Bad bounds";
                return nullptr;
            }
            const DefIntResult di = definite_integrate(e, var, lo, hi);
            if (!di.has_numeric) {
                *err = "Cannot integrate";
                return nullptr;
            }
            return Expr::num(di.numeric_val);
        }
        return integrate(e, var);
    }
    *err = "Bad command";
    return nullptr;
}

// The parser's hook for a command inside an expression (parser.hpp):
// simplify(diff(diff(x^3*sin(x)))). Its argument buffers come from the
// pool, not the stack, which nesting would multiply.
Expr* nested_command(const char* op, const char* inner, int depth, const char** err) {
    *err = nullptr;
    if (std::strcmp(op, "solve") == 0) {
        *err = "solve can't be nested";
        return nullptr;
    }
    auto* args = static_cast<char(*)[kArgCap]>(g_cas_pool.alloc_raw(kMaxArgs * kArgCap, 1));
    if (args == nullptr) {
        *err = "Too complex";
        return nullptr;
    }
    const int argc = split_args(inner, args);
    if (!is_series_shape(op, argc, args)) {
        return nullptr;  // *err stays nullptr: not a command (sum(L1))
    }
    if (argc < 1 || args[0][0] == '\0') {
        *err = "Bad arguments";
        return nullptr;
    }
    char var = 'x';
    if (argc >= 2 && !arg_is_var(args[1], &var)) {
        *err = "Bad variable";
        return nullptr;
    }
    return run_command(op, args, argc, var, depth, err);
}

// Top-level pieces of `text` split at `sep` (outside brackets), into
// pool-allocated strings. Returns the count, -1 if more than `max`.
int split_top(const char* text, std::size_t len, char sep, char** out, int max) {
    int n = 0;
    int depth = 0;
    std::size_t start = 0;
    for (std::size_t i = 0; i <= len; ++i) {
        const char c = i < len ? text[i] : '\0';
        if (c == '(' || c == '{') {
            ++depth;
        } else if (c == ')' || c == '}') {
            --depth;
        }
        if (c == '\0' || (c == sep && depth == 0)) {
            if (n >= max) {
                return -1;
            }
            const std::size_t m = i - start;
            auto* piece = static_cast<char*>(g_cas_pool.alloc_raw(m + 1, 1));
            if (piece == nullptr) {
                return -1;
            }
            std::memcpy(piece, text + start, m);
            piece[m] = '\0';
            out[n++] = piece;
            start = i + 1;
        }
    }
    return n;
}

// "{a, b, c}" -> its pieces; false if not braced.
int braced_items(const char* arg, char** out, int max) {
    std::size_t len = 0;
    const char* t = trim(arg, &len);
    if (len < 2 || t[0] != '{' || t[len - 1] != '}') {
        return -1;
    }
    return split_top(t + 1, len - 2, ',', out, max);
}

// solve({x+y=3, x-y=1}, {x, y}): a linear system.
HomeResult solve_system(char args[][kArgCap], int argc, const char* op) {
    g_cas_pool.reset();
    char* eq_text[6];
    const int n = braced_items(args[0], eq_text, 6);
    if (n < 1) {
        return make_error("Up to 6 equations", op, 'x');
    }
    char vars[6] = {};
    int nv = 0;
    Expr* eqs[6];
    const char* perr = nullptr;
    for (int i = 0; i < n; ++i) {
        eqs[i] = parse_expr(eq_text[i], &perr);
        if (eqs[i] == nullptr) {
            return make_error(perr != nullptr ? perr : "Parse error", op, 'x');
        }
    }
    if (argc >= 2) {
        char* var_text[6];
        nv = braced_items(args[1], var_text, 6);
        if (nv != n) {
            return make_error("One variable per equation", op, 'x');
        }
        for (int i = 0; i < nv; ++i) {
            if (!arg_is_var(var_text[i], &vars[i])) {
                return make_error("Bad variable", op, 'x');
            }
        }
    } else {
        // The letters used, alphabetically (not e and i, the constants).
        for (char l = 'a'; l <= 'z'; ++l) {
            bool used = false;
            for (int i = 0; i < n && !used; ++i) {
                used = l != 'e' && l != 'i' && eqs[i]->contains(l);
            }
            if (used) {
                if (nv == 6) {
                    return make_error("Too many variables", op, 'x');
                }
                vars[nv++] = l;
            }
        }
        if (nv != n) {
            return make_error("Give the variables: {x,y}", op, 'x');
        }
    }
    HomeResult r;
    std::snprintf(r.op, sizeof(r.op), "%s", op);
    const char* err = nullptr;
    if (!solve_linear(eqs, n, vars, r.solutions, &err)) {
        return make_error(err != nullptr ? err : "Cannot solve", op, 'x');
    }
    r.kind = HomeKind::kSolutions;
    r.system = true;
    r.count = n;
    r.var = vars[0];
    for (int i = 0; i < n; ++i) {
        r.vars[i] = vars[i];
    }
    return r;
}

// e | x=3 and y=2: e (a command or an expression) with the values put in.
HomeResult evaluate_with(const char* s, std::size_t len, std::size_t bar, bool allow_complex) {
    static char left[kArgCap * kMaxArgs];
    if (bar >= sizeof(left)) {
        return make_error("Too long", "|", 'x');
    }
    std::memcpy(left, s, bar);
    left[bar] = '\0';
    HomeResult r = evaluate_once(left, allow_complex);  // resets the pool
    Expr* value = nullptr;
    if (r.kind == HomeKind::kExpr) {
        value = r.result;
    } else if (r.kind == HomeKind::kNone) {
        g_cas_pool.reset();
        const char* perr = nullptr;
        value = parse_expr(left, &perr);
        if (value == nullptr) {
            return make_error(perr != nullptr ? perr : "Parse error", "|", 'x');
        }
    } else if (r.kind == HomeKind::kError) {
        return r;
    } else {
        return make_error("Use | on one expression", "|", 'x');
    }
    // Conditions: "x=3 and y=2" or "x=3, y=2".
    const char* rest = s + bar + 1;
    std::size_t rest_len = len - bar - 1;
    char* conds[6];
    int nc = 0;
    {
        // "and" -> ',' in a copy, then split at commas.
        auto* copy = static_cast<char*>(g_cas_pool.alloc_raw(rest_len + 1, 1));
        if (copy == nullptr) {
            return make_error("Too complex", "|", 'x');
        }
        std::memcpy(copy, rest, rest_len);
        copy[rest_len] = '\0';
        for (char* a = std::strstr(copy, "and"); a != nullptr; a = std::strstr(a + 3, "and")) {
            a[0] = ',';
            a[1] = ' ';
            a[2] = ' ';
        }
        nc = split_top(copy, std::strlen(copy), ',', conds, 6);
    }
    if (nc < 1) {
        return make_error("e | x=value", "|", 'x');
    }
    for (int i = 0; i < nc; ++i) {
        const char* perr = nullptr;
        Expr* c = parse_expr(conds[i], &perr);
        if (c == nullptr || !c->is_eq() || !c->child->is_var()) {
            return make_error("e | x=value", "|", 'x');
        }
        value = value->replace(c->child, c->child->next);
        if (value == nullptr) {
            return make_error("Too complex", "|", 'x');
        }
    }
    HomeResult out;
    std::snprintf(out.op, sizeof(out.op), "|");
    out.result = simplify(value);
    if (g_cas_pool.overflowed()) {
        return make_error("Too complex", "|", 'x');
    }
    out.kind = out.result != nullptr ? HomeKind::kExpr : HomeKind::kError;
    out.error = out.result != nullptr ? nullptr : "Cannot evaluate";
    return out;
}

HomeResult evaluate_once(const char* input, bool allow_complex) {
    HomeResult none;  // kNone by default

    std::size_t in_len = 0;
    const char* s = trim(input, &in_len);
    if (in_len == 0) {
        return none;
    }

    // "with": the first top-level '|'.
    {
        int depth = 0;
        for (std::size_t i = 0; i < in_len; ++i) {
            const char c = s[i];
            depth += (c == '(' || c == '{') ? 1 : (c == ')' || c == '}') ? -1 : 0;
            if (c == '|' && depth == 0) {
                return evaluate_with(s, in_len, i, allow_complex);
            }
        }
    }

    // Split "<name>(<inner>)": the whole input must be exactly one call.
    const char* open = static_cast<const char*>(std::memchr(s, '(', in_len));
    if (open == nullptr || s[in_len - 1] != ')') {
        return none;
    }
    const auto name_len = static_cast<std::size_t>(open - s);
    if (!is_known_op(s, name_len)) {
        return none;
    }
    char op[10] = {};
    std::memcpy(op, s, name_len < sizeof(op) - 1 ? name_len : sizeof(op) - 1);

    // Inner = between the first '(' and the final ')'.
    const char* inner_start = open + 1;
    const auto inner_len = static_cast<std::size_t>((s + in_len - 1) - inner_start);
    char inner[kArgCap * kMaxArgs];
    if (inner_len >= sizeof(inner)) {
        return make_error("Too long", op, 'x');
    }
    std::memcpy(inner, inner_start, inner_len);
    inner[inner_len] = '\0';

    static char args[kMaxArgs][kArgCap];
    const int argc = split_args(inner, args);
    if (argc < 1 || args[0][0] == '\0') {
        return make_error("Bad arguments", op, 'x');
    }

    // Shape-based solve() split (P5-4): a numeric guess/bounds (>= 3 args) is
    // the numeric solver's job — fall through so math::solveexpr handles it.
    if (std::strcmp(op, "solve") == 0 && argc >= 3) {
        return none;
    }
    if (!is_series_shape(op, argc, args)) {
        return none;  // sum(L1): the list function
    }
    {
        std::size_t l0 = 0;
        const char* a0 = trim(args[0], &l0);
        if (std::strcmp(op, "solve") == 0 && l0 > 0 && a0[0] == '{') {
            return solve_system(args, argc, op);
        }
    }

    // Variable argument (position 2 for most ops).
    char var = 'x';
    if (argc >= 2) {
        char v = 'x';
        if (arg_is_var(args[1], &v)) {
            var = v;
        } else if (std::strcmp(op, "integ") != 0) {
            // integ's 2nd arg is always the variable; for others a non-var
            // 2nd arg is only meaningful where documented (none in v1).
            return make_error("Bad variable", op, var);
        }
    }

    g_cas_pool.reset();

    HomeResult r;
    r.var = var;
    std::snprintf(r.op, sizeof(r.op), "%s", op);

    const char* perr = nullptr;
    if (std::strcmp(op, "solve") != 0) {
        r.result = run_command(op, args, argc, var, 0, &perr);
        if (r.result == nullptr && !g_cas_pool.overflowed()) {
            return make_error(perr != nullptr ? perr : "Cannot evaluate", op, var);
        }
    } else {
        Expr* e = parse_expr(args[0], &perr);
        if (e == nullptr) {
            return make_error(perr != nullptr ? perr : "Parse error", op, var);
        }
        const SolveResult sr = solve(e, var, allow_complex);
        if (g_cas_pool.overflowed()) {
            return make_error("Too complex", op, var);  // see the note below
        }
        if (sr.count == 0) {
            return make_error(sr.complex ? "No real solutions" : "No solution", op, var);
        }
        r.kind = HomeKind::kSolutions;
        r.count = sr.count;
        r.complex = sr.complex;
        for (int i = 0; i < sr.count && i < 8; ++i) {
            r.solutions[i] = sr.solutions[i];
        }
        return r;
    }

    // Risk-2 (spec §13): a failed allocation anywhere in the pass means the
    // result is incomplete — simplify()'s "last good form" fallback returns a
    // tree that looks converged but is not. Report it rather than show it.
    // Checked before the null test so an out-of-memory abort is not reported
    // as an evaluation failure.
    if (g_cas_pool.overflowed()) {
        return make_error("Too complex", op, var);
    }
    if (r.result == nullptr) {
        return make_error("Cannot evaluate", op, var);
    }
    r.kind = HomeKind::kExpr;
    return r;
}
}  // namespace

}  // namespace math::cas
