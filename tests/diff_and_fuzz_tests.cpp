#include "bytecode/disassembler.hpp"
#include "bytecode/serializer.hpp"
#include "bytecode/verifier.hpp"
#include "common/source.hpp"
#include "frontend/ast.hpp"
#include "frontend/compiler.hpp"
#include "frontend/lexer.hpp"
#include "frontend/literal_util.hpp"
#include "frontend/parser.hpp"
#include "test_harness.hpp"
#include "vm/vm.hpp"

#include <cstdint>
#include <limits>
#include <optional>
#include <random>
#include <sstream>
#include <string>
#include <unordered_map>
#include <variant>
#include <vector>

namespace {

// =============================================================================
// Independent AST Tree-Walking Oracle (for differential testing vs Bytecode VM)
// Does NOT share VM execution or checked_math.hpp.
// =============================================================================
class AstOracle {
public:
    struct OracleVal {
        std::variant<std::monostate, std::int64_t, bool> v;
    };

    struct RunResult {
        bool ok = true;
        std::string output;
    };

    RunResult eval_program(const tavs::Program& prog) {
        functions_.clear();
        for (const auto& fn : prog.functions) {
            functions_[fn.name] = &fn;
        }
        out_.str("");
        out_.clear();
        failed_ = false;
        steps_ = 0;

        Env env;
        env.emplace_back();
        for (const auto& stmt : prog.statements) {
            bool returned = false;
            OracleVal ret_val{};
            exec_stmt(*stmt, env, returned, ret_val);
            if (failed_) {
                return RunResult{false, out_.str()};
            }
        }
        return RunResult{true, out_.str()};
    }

private:
    using Env = std::vector<std::unordered_map<std::string, OracleVal>>;

    // Independent double-width signed check using uint64_t sign+magnitude arithmetic.
    static std::optional<std::int64_t> oracle_add(std::int64_t a, std::int64_t b) {
        // Use double-precision check via unsigned wrapping + sign-bit overflow detection.
        const std::uint64_t ua = static_cast<std::uint64_t>(a);
        const std::uint64_t ub = static_cast<std::uint64_t>(b);
        const std::uint64_t usum = ua + ub;
        const std::int64_t sum = static_cast<std::int64_t>(usum);
        // Signed addition overflows iff operands share a sign and result flips it.
        if (((a ^ sum) & (b ^ sum)) < 0) {
            return std::nullopt;
        }
        return sum;
    }

    static std::optional<std::int64_t> oracle_sub(std::int64_t a, std::int64_t b) {
        const std::uint64_t ua = static_cast<std::uint64_t>(a);
        const std::uint64_t ub = static_cast<std::uint64_t>(b);
        const std::int64_t diff = static_cast<std::int64_t>(ua - ub);
        // Signed subtraction overflows iff operands differ in sign and result sign != a's sign.
        if (((a ^ b) & (a ^ diff)) < 0) {
            return std::nullopt;
        }
        return diff;
    }

    static std::optional<std::int64_t> oracle_mul(std::int64_t a, std::int64_t b) {
        if (a == 0 || b == 0) return 0;
        const bool neg = (a < 0) != (b < 0);
        const auto abs_u64 = [](std::int64_t x) -> std::uint64_t {
            if (x >= 0) return static_cast<std::uint64_t>(x);
            return ~static_cast<std::uint64_t>(x) + 1ULL;
        };
        const std::uint64_t ua = abs_u64(a);
        const std::uint64_t ub = abs_u64(b);
        constexpr std::uint64_t kMaxPos = static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max());
        constexpr std::uint64_t kMaxNeg = kMaxPos + 1ULL;
        const std::uint64_t limit = neg ? kMaxNeg : kMaxPos;
        if (ua > limit / ub) {
            return std::nullopt;
        }
        const std::uint64_t prod = ua * ub;
        if (!neg) return static_cast<std::int64_t>(prod);
        if (prod == kMaxNeg) return std::numeric_limits<std::int64_t>::min();
        return -static_cast<std::int64_t>(prod);
    }

    void tick() {
        if (++steps_ > 50000) {
            failed_ = true;
        }
    }

    void exec_stmt(const tavs::Stmt& stmt, Env& env, bool& returned, OracleVal& ret_val) {
        tick();
        if (failed_) return;

        std::visit(
            [&](const auto& s) {
                using T = std::decay_t<decltype(s)>;
                if constexpr (std::is_same_v<T, tavs::LetStmt>) {
                    const OracleVal val = eval_expr(*s.initializer, env);
                    if (failed_) return;
                    env.back()[s.name] = val;
                } else if constexpr (std::is_same_v<T, tavs::AssignStmt>) {
                    const OracleVal val = eval_expr(*s.value, env);
                    if (failed_) return;
                    for (auto it = env.rbegin(); it != env.rend(); ++it) {
                        auto found = it->find(s.name);
                        if (found != it->end()) {
                            found->second = val;
                            return;
                        }
                    }
                    failed_ = true;
                } else if constexpr (std::is_same_v<T, tavs::IndexAssignStmt> ||
                                     std::is_same_v<T, tavs::BreakStmt> ||
                                     std::is_same_v<T, tavs::ContinueStmt>) {
                    // Not generated by the scalar differential generator.
                } else if constexpr (std::is_same_v<T, tavs::PrintStmt>) {
                    const OracleVal val = eval_expr(*s.expression, env);
                    if (failed_) return;
                    if (std::holds_alternative<std::int64_t>(val.v)) {
                        out_ << std::get<std::int64_t>(val.v) << '\n';
                    } else if (std::holds_alternative<bool>(val.v)) {
                        out_ << (std::get<bool>(val.v) ? "true" : "false") << '\n';
                    }
                } else if constexpr (std::is_same_v<T, tavs::ExprStmt>) {
                    (void)eval_expr(*s.expression, env);
                } else if constexpr (std::is_same_v<T, tavs::ReturnStmt>) {
                    if (s.value != nullptr) {
                        ret_val = eval_expr(*s.value, env);
                        if (failed_) return;
                    } else {
                        ret_val = OracleVal{std::monostate{}};
                    }
                    returned = true;
                } else if constexpr (std::is_same_v<T, tavs::BlockStmt>) {
                    env.emplace_back();
                    for (const auto& inner : s.statements) {
                        exec_stmt(*inner, env, returned, ret_val);
                        if (failed_ || returned) break;
                    }
                    env.pop_back();
                } else if constexpr (std::is_same_v<T, tavs::IfStmt>) {
                    const OracleVal cond = eval_expr(*s.condition, env);
                    if (failed_) return;
                    if (std::get<bool>(cond.v)) {
                        exec_stmt(*s.then_branch, env, returned, ret_val);
                    } else if (s.else_branch != nullptr) {
                        exec_stmt(*s.else_branch, env, returned, ret_val);
                    }
                } else if constexpr (std::is_same_v<T, tavs::WhileStmt>) {
                    while (!failed_ && !returned) {
                        const OracleVal cond = eval_expr(*s.condition, env);
                        if (failed_ || !std::get<bool>(cond.v)) break;
                        exec_stmt(*s.body, env, returned, ret_val);
                    }
                }
            },
            stmt.node);
    }

    OracleVal eval_expr(const tavs::Expr& expr, Env& env) {
        tick();
        if (failed_) return {};

        return std::visit(
            [&](const auto& e) -> OracleVal {
                using T = std::decay_t<decltype(e)>;
                if constexpr (std::is_same_v<T, tavs::IntLiteralExpr>) {
                    const auto parsed = tavs::parse_int64_literal(e.digits, false);
                    if (!parsed.has_value()) {
                        failed_ = true;
                        return {};
                    }
                    return OracleVal{*parsed};
                } else if constexpr (std::is_same_v<T, tavs::BoolLiteralExpr>) {
                    return OracleVal{e.value};
                } else if constexpr (std::is_same_v<T, tavs::StringLiteralExpr> ||
                                     std::is_same_v<T, tavs::DecLiteralExpr> ||
                                     std::is_same_v<T, tavs::F64LiteralExpr> ||
                                     std::is_same_v<T, tavs::ArrayLiteralExpr> ||
                                     std::is_same_v<T, tavs::IndexExpr>) {
                    return {};
                } else if constexpr (std::is_same_v<T, tavs::VarExpr>) {
                    for (auto it = env.rbegin(); it != env.rend(); ++it) {
                        auto found = it->find(e.name);
                        if (found != it->end()) return found->second;
                    }
                    failed_ = true;
                    return {};
                } else if constexpr (std::is_same_v<T, tavs::GroupingExpr>) {
                    return eval_expr(*e.inner, env);
                } else if constexpr (std::is_same_v<T, tavs::UnaryExpr>) {
                    if (e.op == tavs::UnaryOp::Negate) {
                        if (const auto* lit = std::get_if<tavs::IntLiteralExpr>(&e.operand->node)) {
                            const auto parsed = tavs::parse_int64_literal(lit->digits, true);
                            if (!parsed.has_value()) {
                                failed_ = true;
                                return {};
                            }
                            return OracleVal{*parsed};
                        }
                        const OracleVal op = eval_expr(*e.operand, env);
                        if (failed_) return {};
                        const std::int64_t x = std::get<std::int64_t>(op.v);
                        if (x == std::numeric_limits<std::int64_t>::min()) {
                            failed_ = true;
                            return {};
                        }
                        return OracleVal{-x};
                    }
                    const OracleVal op = eval_expr(*e.operand, env);
                    if (failed_) return {};
                    return OracleVal{!std::get<bool>(op.v)};
                } else if constexpr (std::is_same_v<T, tavs::BinaryExpr>) {
                    if (e.op == tavs::BinaryOp::LogicalAnd) {
                        const OracleVal l = eval_expr(*e.left, env);
                        if (failed_) return {};
                        if (!std::get<bool>(l.v)) return OracleVal{false};
                        return eval_expr(*e.right, env);
                    }
                    if (e.op == tavs::BinaryOp::LogicalOr) {
                        const OracleVal l = eval_expr(*e.left, env);
                        if (failed_) return {};
                        if (std::get<bool>(l.v)) return OracleVal{true};
                        return eval_expr(*e.right, env);
                    }

                    const OracleVal l = eval_expr(*e.left, env);
                    if (failed_) return {};
                    const OracleVal r = eval_expr(*e.right, env);
                    if (failed_) return {};

                    if (e.op == tavs::BinaryOp::Equal) return OracleVal{l.v == r.v};
                    if (e.op == tavs::BinaryOp::NotEqual) return OracleVal{l.v != r.v};

                    const std::int64_t li = std::get<std::int64_t>(l.v);
                    const std::int64_t ri = std::get<std::int64_t>(r.v);
                    switch (e.op) {
                        case tavs::BinaryOp::Add: {
                            auto res = oracle_add(li, ri);
                            if (!res) { failed_ = true; return {}; }
                            return OracleVal{*res};
                        }
                        case tavs::BinaryOp::Sub: {
                            auto res = oracle_sub(li, ri);
                            if (!res) { failed_ = true; return {}; }
                            return OracleVal{*res};
                        }
                        case tavs::BinaryOp::Mul: {
                            auto res = oracle_mul(li, ri);
                            if (!res) { failed_ = true; return {}; }
                            return OracleVal{*res};
                        }
                        case tavs::BinaryOp::Div:
                            if (ri == 0 || (li == std::numeric_limits<std::int64_t>::min() && ri == -1)) {
                                failed_ = true;
                                return {};
                            }
                            return OracleVal{li / ri};
                        case tavs::BinaryOp::Mod:
                            if (ri == 0 || (li == std::numeric_limits<std::int64_t>::min() && ri == -1)) {
                                failed_ = true;
                                return {};
                            }
                            return OracleVal{li % ri};
                        case tavs::BinaryOp::Less:         return OracleVal{li < ri};
                        case tavs::BinaryOp::LessEqual:    return OracleVal{li <= ri};
                        case tavs::BinaryOp::Greater:      return OracleVal{li > ri};
                        case tavs::BinaryOp::GreaterEqual: return OracleVal{li >= ri};
                        default: break;
                    }
                    return {};
                } else if constexpr (std::is_same_v<T, tavs::CallExpr>) {
                    const tavs::FunctionDecl* fn = functions_.at(e.callee);
                    std::vector<OracleVal> args;
                    for (const auto& a : e.arguments) {
                        args.push_back(eval_expr(*a, env));
                        if (failed_) return {};
                    }
                    Env fn_env;
                    fn_env.emplace_back();
                    for (std::size_t i = 0; i < fn->params.size(); ++i) {
                        fn_env.back()[fn->params[i].name] = args[i];
                    }
                    bool returned = false;
                    OracleVal ret_val{std::monostate{}};
                    const auto& body_block = std::get<tavs::BlockStmt>(fn->body->node);
                    for (const auto& st : body_block.statements) {
                        exec_stmt(*st, fn_env, returned, ret_val);
                        if (failed_ || returned) break;
                    }
                    return ret_val;
                }
            },
            expr.node);
    }

    std::unordered_map<std::string, const tavs::FunctionDecl*> functions_;
    std::ostringstream out_;
    bool failed_ = false;
    std::size_t steps_ = 0;
};

// Generates deterministic, well-typed Tavs programs with arithmetic, branches, loops, and calls.
std::string generate_random_int_expr(std::mt19937_64& rng, int depth) {
    if (depth <= 0) {
        const std::int64_t vals[] = {-13, -7, -2, -1, 0, 1, 2, 3, 5, 17, 100};
        const std::size_t pick = static_cast<std::size_t>(rng() % 13);
        if (pick == 11) return "a";
        if (pick == 12) return "b";
        return std::to_string(vals[pick]);
    }
    const unsigned kind = static_cast<unsigned>(rng() % 7);
    if (kind == 0) {
        return "(-" + generate_random_int_expr(rng, depth - 1) + ")";
    }
    if (kind == 1) {
        return "mix(" + generate_random_int_expr(rng, depth - 1) + ", " +
               generate_random_int_expr(rng, depth - 1) + ")";
    }
    const char* ops[] = {"+", "-", "*", "/", "%"};
    const char* op = ops[kind - 2];
    return "(" + generate_random_int_expr(rng, depth - 1) + " " + op + " " +
           generate_random_int_expr(rng, depth - 1) + ")";
}

void test_differential_ast_oracle_vs_bytecode_vm() {
    std::mt19937_64 rng(0x54415653ULL); // deterministic seed ("TAVS")

    for (int trial = 0; trial < 200; ++trial) {
        const std::int64_t init_a = static_cast<std::int64_t>(rng() % 21) - 10;
        const std::int64_t init_b = static_cast<std::int64_t>(rng() % 21) - 10;
        const std::string e1 = generate_random_int_expr(rng, 2);
        const std::string e2 = generate_random_int_expr(rng, 2);

        std::ostringstream src;
        src << "fn mix(x: int, y: int) -> int {\n"
            << "    if x < y {\n"
            << "        return x * 2 + y;\n"
            << "    } else {\n"
            << "        return x - y;\n"
            << "    }\n"
            << "}\n"
            << "let a = " << init_a << ";\n"
            << "let b = " << init_b << ";\n"
            << "let c = " << e1 << ";\n"
            << "print(c);\n"
            << "if (c > 0 && a != 0) || (b < 0 && !(a == b)) {\n"
            << "    let a = c + 1;\n"
            << "    print(a);\n"
            << "} else {\n"
            << "    print(" << e2 << ");\n"
            << "}\n"
            << "let k = 0;\n"
            << "let acc = 0;\n"
            << "while k < 5 {\n"
            << "    acc = acc + k * a;\n"
            << "    k = k + 1;\n"
            << "}\n"
            << "print(acc);\n";

        const tavs::SourceFile sf("diff.tavs", src.str());
        const tavs::LexResult lexed = tavs::lex(sf);
        TAVS_EXPECT_TRUE(lexed.ok());
        const tavs::ParseResult parsed = tavs::parse(lexed.tokens);
        TAVS_EXPECT_TRUE(parsed.ok());

        // Compare AST oracle against BOTH unoptimized and optimized bytecode VM!
        const tavs::CompileResult compiled_opt =
            tavs::compile_source(sf, tavs::CompileOptions{tavs::ParserOptions{}, true});
        const tavs::CompileResult compiled_noopt =
            tavs::compile_source(sf, tavs::CompileOptions{tavs::ParserOptions{}, false});
        TAVS_EXPECT_TRUE(compiled_opt.ok());
        TAVS_EXPECT_TRUE(compiled_noopt.ok());
        TAVS_EXPECT_TRUE(tavs::verify_module(*compiled_opt.module).ok());
        TAVS_EXPECT_TRUE(tavs::verify_module(*compiled_noopt.module).ok());

        AstOracle oracle;
        const auto oracle_res = oracle.eval_program(parsed.program);

        tavs::VmOptions opts;
        opts.max_instructions = 50000;

        tavs::VM vm_opt;
        tavs::test::OutputCapture out_opt;
        const tavs::Status st_opt = vm_opt.run(*compiled_opt.module, out_opt.stream(), nullptr, opts);

        tavs::VM vm_noopt;
        tavs::test::OutputCapture out_noopt;
        const tavs::Status st_noopt =
            vm_noopt.run(*compiled_noopt.module, out_noopt.stream(), nullptr, opts);

        TAVS_EXPECT_EQ(st_opt.ok(), oracle_res.ok);
        TAVS_EXPECT_EQ(out_opt.str(), oracle_res.output);
        TAVS_EXPECT_EQ(st_noopt.ok(), oracle_res.ok);
        TAVS_EXPECT_EQ(out_noopt.str(), oracle_res.output);
    }
}

void test_fuzz_source_frontend_and_bounded_vm() {
    std::mt19937_64 rng(0x1337C0DEULL);
    const std::vector<std::string> tokens = {
        "fn", "let", "if", "else", "while", "return", "print", "int", "bool", "unit",
        "true", "false", "a", "b", "f", "0", "1", "9223372036854775808",
        "(", ")", "{", "}", ";", ",", ":", "->", "+", "-", "*", "/", "%",
        "=", "==", "!=", "<", "<=", ">", ">=", "!", "&&", "||", "//c\n", "@", "\n",
    };

    for (int i = 0; i < 500; ++i) {
        std::string text;
        const std::size_t count = static_cast<std::size_t>(rng() % 35);
        for (std::size_t t = 0; t < count; ++t) {
            text += tokens[static_cast<std::size_t>(rng() % tokens.size())];
            text += ' ';
        }

        const tavs::SourceFile sf("fuzz.tavs", text);
        const tavs::CompileResult compiled = tavs::compile_source(sf, tavs::ParserOptions{64});
        if (compiled.ok()) {
            // Every program accepted by the compiler MUST pass the bytecode verifier!
            const tavs::Status v = tavs::verify_module(*compiled.module);
            TAVS_EXPECT_TRUE(v.ok());

            tavs::VM vm;
            tavs::test::OutputCapture out;
            tavs::VmOptions opts;
            opts.max_frame_depth = 32;
            opts.max_instructions = 5000;
            (void)vm.run(*compiled.module, out.stream(), nullptr, opts);
        }
    }
}

void test_fuzz_binary_tbc_loader_verifier_disassembler_and_vm() {
    const tavs::SourceFile base_src(
        "base.tavs",
        "fn f(x: int) -> int { if x <= 0 { return 1; } return x + f(x - 1); }\n"
        "print(f(4));\n");
    const auto compiled = tavs::compile_source(base_src);
    TAVS_EXPECT_TRUE(compiled.ok());
    const auto base_bytes = tavs::serialize_module(*compiled.module);
    TAVS_EXPECT_TRUE(base_bytes.ok());

    std::mt19937_64 rng(0xBADC0FFEULL);

    for (int i = 0; i < 1000; ++i) {
        std::vector<std::uint8_t> blob;
        if (i % 3 == 0) {
            // Pure random binary garbage
            const std::size_t len = static_cast<std::size_t>(rng() % 256);
            blob.resize(len);
            for (auto& b : blob) {
                b = static_cast<std::uint8_t>(rng() & 0xFFu);
            }
        } else {
            // Mutated valid .tbc file (bit flips, random overwrites, truncations, splices)
            blob = *base_bytes.bytes;
            const std::size_t mutations = 1 + static_cast<std::size_t>(rng() % 6);
            for (std::size_t m = 0; m < mutations && !blob.empty(); ++m) {
                const unsigned kind = static_cast<unsigned>(rng() % 4);
                const std::size_t idx = static_cast<std::size_t>(rng() % blob.size());
                if (kind == 0) {
                    blob[idx] ^= static_cast<std::uint8_t>(1u << (rng() % 8));
                } else if (kind == 1) {
                    blob[idx] = static_cast<std::uint8_t>(rng() & 0xFFu);
                } else if (kind == 2 && blob.size() > 1) {
                    blob.resize(idx);
                } else {
                    blob.push_back(static_cast<std::uint8_t>(rng() & 0xFFu));
                }
            }
        }

        const auto decoded = tavs::deserialize_module(blob);
        if (decoded.ok()) {
            // Disassembler must handle ANY decoded module safely without crashing.
            (void)tavs::disassemble(*decoded.module);

            // If verified, resource-bounded VM must also execute cleanly without crashing/hanging.
            if (tavs::verify_module(*decoded.module).ok()) {
                tavs::VM vm;
                tavs::test::OutputCapture out;
                tavs::VmOptions opts;
                opts.max_frame_depth = 32;
                opts.max_instructions = 5000;
                (void)vm.run(*decoded.module, out.stream(), nullptr, opts);
            }
        }
    }
}

} // namespace

int main() {
    tavs::test::TestRunner runner;
    runner.add("differential_ast_oracle_vs_bytecode_vm", test_differential_ast_oracle_vs_bytecode_vm);
    runner.add("fuzz_source_frontend_and_bounded_vm", test_fuzz_source_frontend_and_bounded_vm);
    runner.add("fuzz_binary_tbc_loader_verifier_disassembler_and_vm",
               test_fuzz_binary_tbc_loader_verifier_disassembler_and_vm);
    return runner.run_all();
}
