#include "bytecode/verifier.hpp"

#include "bytecode/opcode.hpp"
#include "bytecode/serializer.hpp"

#include <algorithm>
#include <deque>
#include <optional>
#include <string>
#include <vector>

namespace tavs {

namespace {

// Verifier stack type: either a concrete Type or a polymorphic empty array
// literal produced by `NEW_ARRAY 0` before narrowing to a concrete `T[]`.
struct VerifyType {
    bool is_empty_array = false;
    Type concrete = Type::Unit();
    std::uint8_t min_depth = 0;

    static constexpr VerifyType from_type(Type t) noexcept {
        return VerifyType{false, t, t.array_depth};
    }

    static constexpr VerifyType empty_array(std::uint8_t depth = 1) noexcept {
        return VerifyType{true, Type::Unit(), depth};
    }

    [[nodiscard]] constexpr bool operator==(const VerifyType&) const noexcept = default;
};

bool matches_expected(VerifyType actual, Type expected) noexcept {
    if (!actual.is_empty_array) {
        return actual.concrete == expected;
    }
    return expected.is_array() && expected.array_depth >= actual.min_depth;
}

std::optional<VerifyType> unify_types(VerifyType a, VerifyType b) noexcept {
    if (!a.is_empty_array && !b.is_empty_array) {
        return (a.concrete == b.concrete) ? std::optional<VerifyType>{a} : std::nullopt;
    }
    if (!a.is_empty_array && b.is_empty_array) {
        return matches_expected(b, a.concrete) ? std::optional<VerifyType>{a} : std::nullopt;
    }
    if (a.is_empty_array && !b.is_empty_array) {
        return matches_expected(a, b.concrete) ? std::optional<VerifyType>{b} : std::nullopt;
    }
    return VerifyType::empty_array(std::max(a.min_depth, b.min_depth));
}

std::string verify_type_name(VerifyType t) {
    if (t.is_empty_array) {
        return "empty[]";
    }
    return type_name(t.concrete);
}

struct AbstractState {
    std::vector<VerifyType> stack;
    std::vector<bool> initialized;
};

Status fail_v(const Function& fn, std::size_t offset, std::string message) {
    const std::string label = fn.name.empty() ? "<anonymous>" : fn.name;
    return Status::fail(
        ErrorCategory::BytecodeValidation,
        "in '" + label + "': " + std::move(message),
        offset,
        fn.chunk.lookup_span(offset));
}

Status verify_function(const Module& module, std::size_t fn_index) {
    const Function& fn = module.functions[fn_index];
    const bool is_entry = (fn_index == module.entry_function);
    const Chunk& chunk = fn.chunk;
    const auto& code = chunk.code();
    const auto& constants = chunk.constants();

    if (fn.local_types.size() != chunk.local_count()) {
        return fail_v(fn, 0, "local_types metadata length disagrees with chunk local_count");
    }
    if (fn.local_types.size() > Chunk::kMaxLocals) {
        return fail_v(fn, 0, "local slot count exceeds 65536");
    }
    if (fn.param_types.size() > fn.local_types.size()) {
        return fail_v(fn, 0, "parameter count exceeds local slot count");
    }
    if (fn.return_type.is_view() || fn.return_type.array_depth > Type::kMaxArrayDepth) {
        return fail_v(fn, 0, "invalid function return type (borrowed views cannot be returned)");
    }
    for (std::size_t i = 0; i < fn.local_types.size(); ++i) {
        const Type lt = fn.local_types[i];
        if (lt.is_unit() || lt.array_depth > Type::kMaxArrayDepth ||
            (lt.is_view() && (lt.array_depth != 0 || !is_valid_view_element(lt.base)))) {
            return fail_v(fn, 0, "invalid local slot type at slot " + std::to_string(i));
        }
        if (i < fn.param_types.size() && fn.param_types[i] != fn.local_types[i]) {
            return fail_v(fn, 0, "parameter type disagrees with local slot type");
        }
    }
    if (is_entry) {
        if (fn.is_exported) {
            return fail_v(fn, 0, "entry function cannot be marked export");
        }
        if (!fn.param_types.empty()) {
            return fail_v(fn, 0, "entry function cannot declare parameters");
        }
        if (!fn.return_type.is_unit()) {
            return fail_v(fn, 0, "entry function must have unit return type");
        }
    }
    if (constants.size() > Chunk::kMaxConstants) {
        return fail_v(fn, 0, "constant table exceeds 65536 entries");
    }
    if (code.empty() || code.size() > tbc::kMaxCodeBytes) {
        return fail_v(fn, 0, "function bytecode length is empty or exceeds limit");
    }

    // Phase 1: Linear structural decode of EVERY byte (including unreachable code).
    std::vector<bool> valid_starts(code.size(), false);
    std::vector<std::pair<std::size_t, std::uint32_t>> jump_sites;

    std::size_t off = 0;
    while (off < code.size()) {
        valid_starts[off] = true;
        const auto op = decode_opcode(code[off]);
        if (!op.has_value()) {
            return fail_v(fn, off, "unknown opcode");
        }
        const std::size_t width = operand_byte_width(*op);
        if (code.size() - off < 1 + width) {
            return fail_v(fn, off, "truncated operand for " + std::string(opcode_name(*op)));
        }

        switch (*op) {
            case OpCode::CONST: {
                const auto idx = chunk.read_u16(off + 1);
                if (!idx.has_value() || *idx >= constants.size()) {
                    return fail_v(fn, off, "constant index out of bounds");
                }
                if (fn.is_noalloc && constants[*idx].is_string()) {
                    return fail_v(fn, off, "string constant allocates on VM heap inside @noalloc function");
                }
                break;
            }
            case OpCode::CONCAT:
            case OpCode::NEW_ARRAY:
            case OpCode::ARRAY_PUSH: {
                if (fn.is_noalloc) {
                    return fail_v(
                        fn,
                        off,
                        std::string(opcode_name(*op)) + " is forbidden inside @noalloc function");
                }
                break;
            }
            case OpCode::LOAD_LOCAL:
            case OpCode::STORE_LOCAL: {
                const auto slot = chunk.read_u16(off + 1);
                if (!slot.has_value() || *slot >= fn.local_types.size()) {
                    return fail_v(fn, off, "local slot index out of bounds");
                }
                break;
            }
            case OpCode::CALL: {
                const auto target_fn = chunk.read_u16(off + 1);
                if (!target_fn.has_value() || *target_fn >= module.functions.size()) {
                    return fail_v(fn, off, "CALL function index out of bounds");
                }
                if (*target_fn == module.entry_function) {
                    return fail_v(fn, off, "CALL cannot target the entry function");
                }
                if (fn.is_noalloc && !module.functions[*target_fn].is_noalloc) {
                    return fail_v(
                        fn,
                        off,
                        "@noalloc function cannot call non-@noalloc function '" +
                            module.functions[*target_fn].name + "'");
                }
                break;
            }
            case OpCode::JUMP:
            case OpCode::JUMP_IF_FALSE: {
                const auto target = chunk.read_u32(off + 1);
                if (!target.has_value()) {
                    return fail_v(fn, off, "truncated jump target");
                }
                jump_sites.emplace_back(off, *target);
                break;
            }
            default:
                break;
        }

        off += 1 + width;
    }

    for (const auto& [site, target] : jump_sites) {
        if (target >= code.size() || !valid_starts[target]) {
            return fail_v(
                fn,
                site,
                "branch target " + std::to_string(target) +
                    " is out of bounds or lands inside an instruction operand");
        }
    }

    // Phase 2: Reachable CFG abstract interpretation (worklist fixed point).
    std::vector<std::optional<AbstractState>> states(code.size());
    std::deque<std::size_t> worklist;
    std::vector<bool> in_queue(code.size(), false);

    AbstractState entry_state;
    entry_state.initialized.assign(fn.local_types.size(), false);
    for (std::size_t p = 0; p < fn.param_types.size(); ++p) {
        entry_state.initialized[p] = true;
    }
    states[0] = std::move(entry_state);
    worklist.push_back(0);
    in_queue[0] = true;

    auto enqueue_edge = [&](std::size_t from_off,
                            std::size_t target,
                            const AbstractState& incoming) -> Status {
        if (target >= code.size()) {
            return fail_v(fn, from_off, "control flow falls off end of function without terminator");
        }
        if (!states[target].has_value()) {
            states[target] = incoming;
            if (!in_queue[target]) {
                worklist.push_back(target);
                in_queue[target] = true;
            }
            return Status::success();
        }

        AbstractState& existing = *states[target];
        if (existing.stack.size() != incoming.stack.size()) {
            return fail_v(
                fn,
                target,
                "inconsistent operand stack height or types at control-flow merge point");
        }

        bool changed = false;
        for (std::size_t i = 0; i < existing.stack.size(); ++i) {
            const auto merged = unify_types(existing.stack[i], incoming.stack[i]);
            if (!merged.has_value()) {
                return fail_v(
                    fn,
                    target,
                    "inconsistent operand stack height or types at control-flow merge point");
            }
            if (*merged != existing.stack[i]) {
                existing.stack[i] = *merged;
                changed = true;
            }
        }

        for (std::size_t i = 0; i < existing.initialized.size(); ++i) {
            const bool merged = existing.initialized[i] && incoming.initialized[i];
            if (merged != existing.initialized[i]) {
                existing.initialized[i] = merged;
                changed = true;
            }
        }
        if (changed && !in_queue[target]) {
            worklist.push_back(target);
            in_queue[target] = true;
        }
        return Status::success();
    };

    while (!worklist.empty()) {
        const std::size_t pc = worklist.front();
        worklist.pop_front();
        in_queue[pc] = false;

        AbstractState st = *states[pc];
        const OpCode op = *decode_opcode(code[pc]);
        const std::size_t next_pc = pc + 1 + operand_byte_width(op);

        auto push_vt = [&](VerifyType t) -> Status {
            if (st.stack.size() >= verify::kMaxVerifyStackHeight) {
                return fail_v(fn, pc, "operand stack exceeds verifier height limit");
            }
            st.stack.push_back(t);
            return Status::success();
        };

        auto pop_expect = [&](Type expected, std::string_view context) -> Status {
            if (st.stack.empty()) {
                return fail_v(fn, pc, "operand stack underflow in " + std::string(context));
            }
            const VerifyType actual = st.stack.back();
            st.stack.pop_back();
            if (!matches_expected(actual, expected)) {
                return fail_v(
                    fn,
                    pc,
                    std::string(context) + " expects " + type_name(expected) +
                        ", found " + verify_type_name(actual));
            }
            return Status::success();
        };

        switch (op) {
            case OpCode::CONST: {
                const std::uint16_t idx = *chunk.read_u16(pc + 1);
                if (const Status s = push_vt(VerifyType::from_type(constants[idx].type())); !s.ok()) return s;
                if (const Status e = enqueue_edge(pc, next_pc, st); !e.ok()) return e;
                break;
            }

            case OpCode::LOAD_LOCAL: {
                const std::uint16_t slot = *chunk.read_u16(pc + 1);
                if (!st.initialized[slot]) {
                    return fail_v(
                        fn,
                        pc,
                        "load from local slot " + std::to_string(slot) +
                            " that is not definitely initialized");
                }
                if (const Status s = push_vt(VerifyType::from_type(fn.local_types[slot])); !s.ok()) return s;
                if (const Status e = enqueue_edge(pc, next_pc, st); !e.ok()) return e;
                break;
            }

            case OpCode::STORE_LOCAL: {
                const std::uint16_t slot = *chunk.read_u16(pc + 1);
                if (const Status s = pop_expect(fn.local_types[slot], "STORE_LOCAL"); !s.ok()) return s;
                st.initialized[slot] = true;
                if (const Status e = enqueue_edge(pc, next_pc, st); !e.ok()) return e;
                break;
            }

            case OpCode::ADD:
            case OpCode::SUB:
            case OpCode::MUL:
            case OpCode::DIV:
            case OpCode::MOD: {
                const std::string_view name = opcode_name(op);
                if (const Status s = pop_expect(Type::Int(), name); !s.ok()) return s;
                if (const Status s = pop_expect(Type::Int(), name); !s.ok()) return s;
                if (const Status s = push_vt(VerifyType::from_type(Type::Int())); !s.ok()) return s;
                if (const Status e = enqueue_edge(pc, next_pc, st); !e.ok()) return e;
                break;
            }

            case OpCode::CONCAT: {
                if (const Status s = pop_expect(Type::String(), "CONCAT"); !s.ok()) return s;
                if (const Status s = pop_expect(Type::String(), "CONCAT"); !s.ok()) return s;
                if (const Status s = push_vt(VerifyType::from_type(Type::String())); !s.ok()) return s;
                if (const Status e = enqueue_edge(pc, next_pc, st); !e.ok()) return e;
                break;
            }

            case OpCode::NEW_ARRAY: {
                const std::uint16_t count = *chunk.read_u16(pc + 1);
                if (st.stack.size() < count) {
                    return fail_v(fn, pc, "operand stack underflow in NEW_ARRAY");
                }
                if (count == 0) {
                    if (const Status s = push_vt(VerifyType::empty_array(1)); !s.ok()) return s;
                } else {
                    const std::size_t base = st.stack.size() - count;
                    VerifyType elem_t = st.stack[base];
                    for (std::size_t i = 1; i < count; ++i) {
                        const auto unified = unify_types(elem_t, st.stack[base + i]);
                        if (!unified.has_value()) {
                            return fail_v(fn, pc, "NEW_ARRAY elements have mismatched types");
                        }
                        elem_t = *unified;
                    }
                    st.stack.resize(base);
                    if (elem_t.is_empty_array) {
                        if (elem_t.min_depth >= Type::kMaxArrayDepth) {
                            return fail_v(fn, pc, "NEW_ARRAY exceeds maximum array nesting depth");
                        }
                        if (const Status s = push_vt(VerifyType::empty_array(elem_t.min_depth + 1)); !s.ok()) return s;
                    } else {
                        if (elem_t.concrete.is_unit() || elem_t.concrete.is_view() ||
                            elem_t.concrete.array_depth >= Type::kMaxArrayDepth) {
                            return fail_v(fn, pc, "invalid element type in NEW_ARRAY");
                        }
                        if (const Status s = push_vt(VerifyType::from_type(Type::ArrayOf(elem_t.concrete))); !s.ok()) {
                            return s;
                        }
                    }
                }
                if (const Status e = enqueue_edge(pc, next_pc, st); !e.ok()) return e;
                break;
            }

            case OpCode::ARRAY_GET: {
                if (const Status s = pop_expect(Type::Int(), "ARRAY_GET index"); !s.ok()) return s;
                if (st.stack.empty()) {
                    return fail_v(fn, pc, "operand stack underflow in ARRAY_GET");
                }
                const VerifyType arr_t = st.stack.back();
                st.stack.pop_back();
                if (arr_t.is_empty_array || !arr_t.concrete.is_array()) {
                    return fail_v(fn, pc, "ARRAY_GET requires a concrete array type");
                }
                if (const Status s = push_vt(VerifyType::from_type(arr_t.concrete.element_type())); !s.ok()) {
                    return s;
                }
                if (const Status e = enqueue_edge(pc, next_pc, st); !e.ok()) return e;
                break;
            }

            case OpCode::ARRAY_SET: {
                if (st.stack.size() < 3) {
                    return fail_v(fn, pc, "operand stack underflow in ARRAY_SET");
                }
                const VerifyType val_t = st.stack.back();
                st.stack.pop_back();
                if (const Status s = pop_expect(Type::Int(), "ARRAY_SET index"); !s.ok()) return s;
                const VerifyType arr_t = st.stack.back();
                st.stack.pop_back();
                if (arr_t.is_empty_array || !arr_t.concrete.is_array()) {
                    return fail_v(fn, pc, "ARRAY_SET requires a concrete array type");
                }
                if (!matches_expected(val_t, arr_t.concrete.element_type())) {
                    return fail_v(fn, pc, "ARRAY_SET value type mismatch");
                }
                if (const Status e = enqueue_edge(pc, next_pc, st); !e.ok()) return e;
                break;
            }

            case OpCode::ARRAY_PUSH: {
                if (st.stack.size() < 2) {
                    return fail_v(fn, pc, "operand stack underflow in ARRAY_PUSH");
                }
                const VerifyType val_t = st.stack.back();
                st.stack.pop_back();
                const VerifyType arr_t = st.stack.back();
                st.stack.pop_back();
                if (arr_t.is_empty_array || !arr_t.concrete.is_array()) {
                    return fail_v(fn, pc, "ARRAY_PUSH requires a concrete array type");
                }
                if (!matches_expected(val_t, arr_t.concrete.element_type())) {
                    return fail_v(fn, pc, "ARRAY_PUSH value type mismatch");
                }
                if (const Status e = enqueue_edge(pc, next_pc, st); !e.ok()) return e;
                break;
            }

            case OpCode::ARRAY_POP: {
                if (st.stack.empty()) {
                    return fail_v(fn, pc, "operand stack underflow in ARRAY_POP");
                }
                const VerifyType arr_t = st.stack.back();
                st.stack.pop_back();
                if (arr_t.is_empty_array || !arr_t.concrete.is_array()) {
                    return fail_v(fn, pc, "ARRAY_POP requires a concrete array type");
                }
                if (const Status s = push_vt(VerifyType::from_type(arr_t.concrete.element_type())); !s.ok()) {
                    return s;
                }
                if (const Status e = enqueue_edge(pc, next_pc, st); !e.ok()) return e;
                break;
            }

            case OpCode::LEN: {
                if (st.stack.empty()) {
                    return fail_v(fn, pc, "operand stack underflow in LEN");
                }
                const VerifyType target = st.stack.back();
                st.stack.pop_back();
                const bool ok = target.is_empty_array || target.concrete.is_string() ||
                                target.concrete.is_array() || target.concrete.is_view();
                if (!ok) {
                    return fail_v(fn, pc, "LEN requires a string, array, or view operand");
                }
                if (const Status s = push_vt(VerifyType::from_type(Type::Int())); !s.ok()) return s;
                if (const Status e = enqueue_edge(pc, next_pc, st); !e.ok()) return e;
                break;
            }

            case OpCode::VIEW_GET: {
                if (const Status s = pop_expect(Type::Int(), "VIEW_GET index"); !s.ok()) return s;
                if (st.stack.empty()) {
                    return fail_v(fn, pc, "operand stack underflow in VIEW_GET");
                }
                const VerifyType view_t = st.stack.back();
                st.stack.pop_back();
                if (view_t.is_empty_array || !view_t.concrete.is_view()) {
                    return fail_v(fn, pc, "VIEW_GET requires a borrowed view<T> operand");
                }
                if (const Status s = push_vt(VerifyType::from_type(view_t.concrete.element_type())); !s.ok()) {
                    return s;
                }
                if (const Status e = enqueue_edge(pc, next_pc, st); !e.ok()) return e;
                break;
            }

            case OpCode::DEC_ADD:
            case OpCode::DEC_SUB:
            case OpCode::DEC_MUL:
            case OpCode::DEC_DIV: {
                const std::string_view name = opcode_name(op);
                if (const Status s = pop_expect(Type::Dec(), name); !s.ok()) return s;
                if (const Status s = pop_expect(Type::Dec(), name); !s.ok()) return s;
                if (const Status s = push_vt(VerifyType::from_type(Type::Dec())); !s.ok()) return s;
                if (const Status e = enqueue_edge(pc, next_pc, st); !e.ok()) return e;
                break;
            }

            case OpCode::DEC_NEG:
            case OpCode::DEC_ABS: {
                const std::string_view name = opcode_name(op);
                if (const Status s = pop_expect(Type::Dec(), name); !s.ok()) return s;
                if (const Status s = push_vt(VerifyType::from_type(Type::Dec())); !s.ok()) return s;
                if (const Status e = enqueue_edge(pc, next_pc, st); !e.ok()) return e;
                break;
            }

            case OpCode::DEC_ROUND: {
                if (const Status s = pop_expect(Type::Int(), "DEC_ROUND places"); !s.ok()) return s;
                if (const Status s = pop_expect(Type::Dec(), "DEC_ROUND value"); !s.ok()) return s;
                if (const Status s = push_vt(VerifyType::from_type(Type::Dec())); !s.ok()) return s;
                if (const Status e = enqueue_edge(pc, next_pc, st); !e.ok()) return e;
                break;
            }

            case OpCode::DEC_LT:
            case OpCode::DEC_LE:
            case OpCode::DEC_GT:
            case OpCode::DEC_GE: {
                const std::string_view name = opcode_name(op);
                if (const Status s = pop_expect(Type::Dec(), name); !s.ok()) return s;
                if (const Status s = pop_expect(Type::Dec(), name); !s.ok()) return s;
                if (const Status s = push_vt(VerifyType::from_type(Type::Bool())); !s.ok()) return s;
                if (const Status e = enqueue_edge(pc, next_pc, st); !e.ok()) return e;
                break;
            }

            case OpCode::INT_TO_DEC: {
                if (const Status s = pop_expect(Type::Int(), "INT_TO_DEC"); !s.ok()) return s;
                if (const Status s = push_vt(VerifyType::from_type(Type::Dec())); !s.ok()) return s;
                if (const Status e = enqueue_edge(pc, next_pc, st); !e.ok()) return e;
                break;
            }

            case OpCode::F64_ADD:
            case OpCode::F64_SUB:
            case OpCode::F64_MUL:
            case OpCode::F64_DIV: {
                const std::string_view name = opcode_name(op);
                if (const Status s = pop_expect(Type::F64(), name); !s.ok()) return s;
                if (const Status s = pop_expect(Type::F64(), name); !s.ok()) return s;
                if (const Status s = push_vt(VerifyType::from_type(Type::F64())); !s.ok()) return s;
                if (const Status e = enqueue_edge(pc, next_pc, st); !e.ok()) return e;
                break;
            }

            case OpCode::F64_NEG:
            case OpCode::F64_SQRT: {
                const std::string_view name = opcode_name(op);
                if (const Status s = pop_expect(Type::F64(), name); !s.ok()) return s;
                if (const Status s = push_vt(VerifyType::from_type(Type::F64())); !s.ok()) return s;
                if (const Status e = enqueue_edge(pc, next_pc, st); !e.ok()) return e;
                break;
            }

            case OpCode::F64_LT:
            case OpCode::F64_LE:
            case OpCode::F64_GT:
            case OpCode::F64_GE: {
                const std::string_view name = opcode_name(op);
                if (const Status s = pop_expect(Type::F64(), name); !s.ok()) return s;
                if (const Status s = pop_expect(Type::F64(), name); !s.ok()) return s;
                if (const Status s = push_vt(VerifyType::from_type(Type::Bool())); !s.ok()) return s;
                if (const Status e = enqueue_edge(pc, next_pc, st); !e.ok()) return e;
                break;
            }

            case OpCode::INT_TO_F64: {
                if (const Status s = pop_expect(Type::Int(), "INT_TO_F64"); !s.ok()) return s;
                if (const Status s = push_vt(VerifyType::from_type(Type::F64())); !s.ok()) return s;
                if (const Status e = enqueue_edge(pc, next_pc, st); !e.ok()) return e;
                break;
            }

            case OpCode::F64_TO_INT: {
                if (const Status s = pop_expect(Type::F64(), "F64_TO_INT"); !s.ok()) return s;
                if (const Status s = push_vt(VerifyType::from_type(Type::Int())); !s.ok()) return s;
                if (const Status e = enqueue_edge(pc, next_pc, st); !e.ok()) return e;
                break;
            }

            case OpCode::DEC_TO_F64: {
                if (const Status s = pop_expect(Type::Dec(), "DEC_TO_F64"); !s.ok()) return s;
                if (const Status s = push_vt(VerifyType::from_type(Type::F64())); !s.ok()) return s;
                if (const Status e = enqueue_edge(pc, next_pc, st); !e.ok()) return e;
                break;
            }

            case OpCode::F64_TO_DEC: {
                if (const Status s = pop_expect(Type::F64(), "F64_TO_DEC"); !s.ok()) return s;
                if (const Status s = push_vt(VerifyType::from_type(Type::Dec())); !s.ok()) return s;
                if (const Status e = enqueue_edge(pc, next_pc, st); !e.ok()) return e;
                break;
            }

            case OpCode::NEG: {
                if (const Status s = pop_expect(Type::Int(), "NEG"); !s.ok()) return s;
                if (const Status s = push_vt(VerifyType::from_type(Type::Int())); !s.ok()) return s;
                if (const Status e = enqueue_edge(pc, next_pc, st); !e.ok()) return e;
                break;
            }

            case OpCode::NOT: {
                if (const Status s = pop_expect(Type::Bool(), "NOT"); !s.ok()) return s;
                if (const Status s = push_vt(VerifyType::from_type(Type::Bool())); !s.ok()) return s;
                if (const Status e = enqueue_edge(pc, next_pc, st); !e.ok()) return e;
                break;
            }

            case OpCode::EQ:
            case OpCode::NE: {
                if (st.stack.size() < 2) {
                    return fail_v(fn, pc, "operand stack underflow in " + std::string(opcode_name(op)));
                }
                const VerifyType right = st.stack.back();
                st.stack.pop_back();
                const VerifyType left = st.stack.back();
                st.stack.pop_back();
                if (!unify_types(left, right).has_value() ||
                    (!left.is_empty_array && (left.concrete.is_unit() || left.concrete.is_view()))) {
                    return fail_v(fn, pc, std::string(opcode_name(op)) + " requires matching value types");
                }
                if (const Status s = push_vt(VerifyType::from_type(Type::Bool())); !s.ok()) return s;
                if (const Status e = enqueue_edge(pc, next_pc, st); !e.ok()) return e;
                break;
            }

            case OpCode::LT:
            case OpCode::LE:
            case OpCode::GT:
            case OpCode::GE: {
                const std::string_view name = opcode_name(op);
                if (const Status s = pop_expect(Type::Int(), name); !s.ok()) return s;
                if (const Status s = pop_expect(Type::Int(), name); !s.ok()) return s;
                if (const Status s = push_vt(VerifyType::from_type(Type::Bool())); !s.ok()) return s;
                if (const Status e = enqueue_edge(pc, next_pc, st); !e.ok()) return e;
                break;
            }

            case OpCode::POP: {
                if (st.stack.empty()) {
                    return fail_v(fn, pc, "operand stack underflow in POP");
                }
                st.stack.pop_back();
                if (const Status e = enqueue_edge(pc, next_pc, st); !e.ok()) return e;
                break;
            }

            case OpCode::PRINT: {
                if (st.stack.empty()) {
                    return fail_v(fn, pc, "operand stack underflow in PRINT");
                }
                const VerifyType top = st.stack.back();
                st.stack.pop_back();
                if (!top.is_empty_array && top.concrete.is_unit()) {
                    return fail_v(fn, pc, "PRINT cannot print unit");
                }
                if (const Status e = enqueue_edge(pc, next_pc, st); !e.ok()) return e;
                break;
            }

            case OpCode::JUMP: {
                const std::uint32_t target = *chunk.read_u32(pc + 1);
                if (const Status e = enqueue_edge(pc, target, st); !e.ok()) return e;
                break;
            }

            case OpCode::JUMP_IF_FALSE: {
                const std::uint32_t target = *chunk.read_u32(pc + 1);
                if (const Status s = pop_expect(Type::Bool(), "JUMP_IF_FALSE"); !s.ok()) return s;
                if (const Status e1 = enqueue_edge(pc, target, st); !e1.ok()) return e1;
                if (const Status e2 = enqueue_edge(pc, next_pc, st); !e2.ok()) return e2;
                break;
            }

            case OpCode::CALL: {
                const std::uint16_t callee_idx = *chunk.read_u16(pc + 1);
                const Function& callee = module.functions[callee_idx];
                const std::size_t arity = callee.param_types.size();
                if (st.stack.size() < arity) {
                    return fail_v(fn, pc, "operand stack underflow in CALL");
                }
                for (std::size_t i = arity; i > 0; --i) {
                    const VerifyType actual = st.stack.back();
                    st.stack.pop_back();
                    if (!matches_expected(actual, callee.param_types[i - 1])) {
                        return fail_v(fn, pc, "CALL argument type mismatch");
                    }
                }
                if (!callee.return_type.is_unit()) {
                    if (const Status s = push_vt(VerifyType::from_type(callee.return_type)); !s.ok()) {
                        return s;
                    }
                }
                if (const Status e = enqueue_edge(pc, next_pc, st); !e.ok()) return e;
                break;
            }

            case OpCode::RET_VALUE: {
                if (is_entry) {
                    return fail_v(fn, pc, "RET_VALUE is forbidden in entry function");
                }
                if (fn.return_type.is_unit()) {
                    return fail_v(fn, pc, "RET_VALUE is forbidden in unit function");
                }
                if (st.stack.size() != 1 || !matches_expected(st.stack[0], fn.return_type)) {
                    return fail_v(
                        fn,
                        pc,
                        "RET_VALUE requires exactly one value matching declared return type");
                }
                break;
            }

            case OpCode::RET_VOID: {
                if (is_entry) {
                    return fail_v(fn, pc, "RET_VOID is forbidden in entry function");
                }
                if (!fn.return_type.is_unit()) {
                    return fail_v(fn, pc, "RET_VOID is forbidden in non-unit function");
                }
                if (!st.stack.empty()) {
                    return fail_v(fn, pc, "RET_VOID executed with non-empty operand stack");
                }
                break;
            }

            case OpCode::HALT: {
                if (!is_entry) {
                    return fail_v(fn, pc, "HALT is only allowed in the entry function");
                }
                if (!st.stack.empty()) {
                    return fail_v(fn, pc, "HALT executed with non-empty operand stack");
                }
                break;
            }
        }
    }

    return Status::success();
}

} // namespace

Status verify_module(const Module& module) {
    if (module.metadata.dec_scale != static_cast<std::uint32_t>(kDecScale)) {
        return Status::fail(
            ErrorCategory::BytecodeValidation,
            "module decimal scale must be 10000 (4 fractional digits)",
            0);
    }
    if (module.metadata.rounding_mode != RoundingMode::HalfEven) {
        return Status::fail(
            ErrorCategory::BytecodeValidation,
            "module rounding mode must be HalfEven",
            0);
    }
    if (module.functions.empty() || module.functions.size() > Module::kMaxFunctions) {
        return Status::fail(
            ErrorCategory::BytecodeValidation,
            "module function count is empty or exceeds limit",
            0);
    }
    if (module.entry_function >= module.functions.size()) {
        return Status::fail(
            ErrorCategory::BytecodeValidation,
            "module entry function index out of bounds",
            0);
    }

    for (std::size_t i = 0; i < module.functions.size(); ++i) {
        const Status s = verify_function(module, i);
        if (!s.ok()) {
            return s;
        }
    }
    return Status::success();
}

} // namespace tavs
