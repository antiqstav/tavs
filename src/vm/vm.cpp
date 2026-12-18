#include "vm/vm.hpp"

#include "bytecode/disassembler.hpp"
#include "bytecode/opcode.hpp"
#include "vm/checked_math.hpp"

#include <algorithm>
#include <iomanip>
#include <sstream>
#include <string>

namespace tavs {

namespace {

bool value_matches_type(const Value& value, Type type) noexcept {
    if (type.is_int()) return value.is_int();
    if (type.is_bool()) return value.is_bool();
    if (type.is_string()) return value.is_string();
    if (type.is_array()) return value.is_array();
    return false;
}

std::string format_stack(const std::vector<Value>& stack, std::size_t base) {
    std::ostringstream out;
    out << '[';
    for (std::size_t i = base; i < stack.size(); ++i) {
        if (i > base) {
            out << ", ";
        }
        out << format_value(stack[i]);
    }
    out << ']';
    return out.str();
}

} // namespace

VM::VM() {
    // Pre-reserve hot runtime stacks/pools so ordinary calls do zero heap allocations.
    stack_.reserve(1024);
    frames_.reserve(256);
    locals_values_.reserve(4096);
    locals_init_.reserve(4096);
}

void VM::trace_roots(Heap& heap) {
    for (const Value& v : stack_) {
        heap.mark_value(v);
    }
    const std::size_t local_top = locals_values_.size();
    for (std::size_t i = 0; i < local_top; ++i) {
        if (locals_init_[i] != 0) {
            heap.mark_value(locals_values_[i]);
        }
    }
}

Status VM::run(const Chunk& chunk, std::ostream& out, std::ostream* trace, VmOptions options) {
    Module single;
    single.entry_function = 0;
    Function entry;
    entry.name = "<entry>";
    entry.return_type = Type::Unit();
    entry.chunk = chunk;
    single.functions.push_back(std::move(entry));
    return run(single, out, trace, options, nullptr);
}

Status VM::run(const Module& module,
               std::ostream& out,
               std::ostream* trace,
               VmOptions options,
               DebugHook debug_hook) {
    stack_.clear();
    frames_.clear();
    locals_values_.clear();
    locals_init_.clear();
    heap_.clear();
    heap_.set_stress_mode(options.gc_stress_mode);

    peak_stack_depth_ = 0;
    peak_frame_depth_ = 0;
    instructions_executed_ = 0;

    if (module.functions.empty() || module.entry_function >= module.functions.size()) {
        return Status::fail(
            ErrorCategory::BytecodeValidation,
            "module entry function index is out of bounds",
            0);
    }

    const Function& entry_fn = module.functions[module.entry_function];
    if (!entry_fn.param_types.empty()) {
        return Status::fail(
            ErrorCategory::BytecodeValidation,
            "entry function cannot declare parameters",
            0);
    }
    if (entry_fn.chunk.local_count() > Chunk::kMaxLocals) {
        return Status::fail(
            ErrorCategory::BytecodeValidation,
            "local slot count exceeds limit: " + std::to_string(entry_fn.chunk.local_count()),
            0);
    }
    if (options.max_frame_depth == 0) {
        return Status::fail(
            ErrorCategory::Runtime,
            "maximum call stack depth exceeded",
            0);
    }

    const std::size_t entry_locals = entry_fn.chunk.local_count();
    locals_values_.resize(entry_locals);
    locals_init_.assign(entry_locals, 0u);

    DebugFrameView root_frame;
    root_frame.function_index = module.entry_function;
    root_frame.ip = 0;
    root_frame.current_inst_offset = 0;
    root_frame.stack_base = 0;
    root_frame.locals_base = 0;
    root_frame.local_count = entry_locals;
    frames_.push_back(root_frame);
    peak_frame_depth_ = 1;

    const Heap::RootTracer tracer = [this](Heap& h) { trace_roots(h); };

    auto build_trace = [&]() -> std::vector<StackFrameTrace> {
        std::vector<StackFrameTrace> trace_frames;
        trace_frames.reserve(frames_.size());
        for (auto it = frames_.rbegin(); it != frames_.rend(); ++it) {
            const Function& fn = module.functions[it->function_index];
            trace_frames.push_back(StackFrameTrace{
                fn.name.empty() ? "<anonymous>" : fn.name,
                it->current_inst_offset,
                fn.chunk.lookup_span(it->current_inst_offset),
            });
        }
        return trace_frames;
    };

    auto fail_current = [&](ErrorCategory cat, std::string msg, std::size_t off) {
        const Function& fn = module.functions[frames_.back().function_index];
        return Status::fail(
            cat,
            std::move(msg),
            off,
            fn.chunk.lookup_span(off),
            build_trace());
    };

    auto fail_math = [&](MathError err, std::string_view label, std::size_t off) {
        if (err == MathError::DivisionByZero) {
            return fail_current(ErrorCategory::Runtime, std::string(label) + " by zero", off);
        }
        return fail_current(
            ErrorCategory::Runtime,
            "signed 64-bit integer overflow in " + std::string(label),
            off);
    };

    auto push = [&](Value v) {
        stack_.push_back(v);
        peak_stack_depth_ = std::max(peak_stack_depth_, stack_.size());
    };

    const bool has_budget = options.max_instructions.has_value();
    const std::uint64_t budget_limit = has_budget ? *options.max_instructions : 0u;
    const bool has_debug_hook = static_cast<bool>(debug_hook);

    while (true) {
        const std::size_t fidx = frames_.size() - 1;
        const std::uint16_t fn_index = frames_[fidx].function_index;
        const Function& fn = module.functions[fn_index];
        const Chunk& chunk = fn.chunk;
        const auto& code = chunk.code();
        const auto& constants = chunk.constants();

        if (frames_[fidx].ip >= code.size()) {
            frames_[fidx].current_inst_offset = frames_[fidx].ip;
            const std::string missing =
                (fn_index == module.entry_function)
                    ? "unexpected end of bytecode (missing HALT)"
                    : "unexpected end of bytecode (missing return)";
            return fail_current(ErrorCategory::Runtime, missing, frames_[fidx].ip);
        }

        const std::size_t inst_offset = frames_[fidx].ip;
        frames_[fidx].current_inst_offset = inst_offset;

        if (has_budget && instructions_executed_ >= budget_limit) {
            return fail_current(
                ErrorCategory::Runtime,
                "execution instruction budget exceeded",
                inst_offset);
        }
        ++instructions_executed_;

        if (has_debug_hook) {
            const DebugSnapshot snap{
                module,
                frames_,
                stack_,
                locals_values_,
                locals_init_,
                heap_.stats(),
                fn_index,
                inst_offset,
            };
            if (debug_hook(snap) == DebugAction::Abort) {
                return Status::success();
            }
        }

        if (trace != nullptr) {
            std::size_t ignored_next = inst_offset;
            const std::string instr =
                disassemble_instruction(chunk, inst_offset, ignored_next, &module);
            *trace << '[' << fn.name << "] "
                   << std::left << std::setw(34) << instr
                   << " | stack: " << format_stack(stack_, frames_[fidx].stack_base) << '\n';
        }

        const std::size_t frame_avail = stack_.size() - frames_[fidx].stack_base;
        const std::uint8_t raw_op = code[frames_[fidx].ip++];
        const auto op = decode_opcode(raw_op);
        if (!op.has_value()) {
            std::ostringstream msg;
            msg << "unknown opcode 0x"
                << std::hex << std::uppercase << std::setw(2) << std::setfill('0')
                << static_cast<unsigned>(raw_op);
            return fail_current(ErrorCategory::BytecodeValidation, msg.str(), inst_offset);
        }

        switch (*op) {
            case OpCode::CONST: {
                const auto index = chunk.read_u16(frames_[fidx].ip);
                if (!index.has_value()) {
                    return fail_current(
                        ErrorCategory::BytecodeValidation,
                        "truncated CONST operand",
                        inst_offset);
                }
                frames_[fidx].ip += 2;

                if (*index >= constants.size()) {
                    return fail_current(
                        ErrorCategory::BytecodeValidation,
                        "constant index out of bounds: " + std::to_string(*index),
                        inst_offset);
                }
                const Constant& c = constants[*index];
                if (c.is_int()) {
                    push(Value::from_int(c.as_int()));
                } else if (c.is_bool()) {
                    push(Value::from_bool(c.as_bool()));
                } else {
                    ObjString* str_obj = heap_.alloc_string(c.as_string(), tracer);
                    push(Value::from_object(str_obj));
                }
                break;
            }

            case OpCode::LOAD_LOCAL: {
                const auto slot = chunk.read_u16(frames_[fidx].ip);
                if (!slot.has_value()) {
                    return fail_current(
                        ErrorCategory::BytecodeValidation,
                        "truncated LOAD_LOCAL operand",
                        inst_offset);
                }
                frames_[fidx].ip += 2;

                if (*slot >= frames_[fidx].local_count) {
                    return fail_current(
                        ErrorCategory::BytecodeValidation,
                        "local slot index out of bounds: " + std::to_string(*slot),
                        inst_offset);
                }
                const std::size_t abs_slot = frames_[fidx].locals_base + *slot;
                if (locals_init_[abs_slot] == 0) {
                    return fail_current(
                        ErrorCategory::Runtime,
                        "read of uninitialized local slot " + std::to_string(*slot),
                        inst_offset);
                }
                push(locals_values_[abs_slot]);
                break;
            }

            case OpCode::STORE_LOCAL: {
                const auto slot = chunk.read_u16(frames_[fidx].ip);
                if (!slot.has_value()) {
                    return fail_current(
                        ErrorCategory::BytecodeValidation,
                        "truncated STORE_LOCAL operand",
                        inst_offset);
                }
                frames_[fidx].ip += 2;

                if (*slot >= frames_[fidx].local_count) {
                    return fail_current(
                        ErrorCategory::BytecodeValidation,
                        "local slot index out of bounds: " + std::to_string(*slot),
                        inst_offset);
                }
                if (frame_avail < 1) {
                    return fail_current(
                        ErrorCategory::Runtime,
                        "stack underflow in STORE_LOCAL",
                        inst_offset);
                }
                const std::size_t abs_slot = frames_[fidx].locals_base + *slot;
                locals_values_[abs_slot] = stack_.back();
                locals_init_[abs_slot] = 1u;
                stack_.pop_back();
                break;
            }

            case OpCode::ADD:
            case OpCode::SUB:
            case OpCode::MUL:
            case OpCode::DIV:
            case OpCode::MOD: {
                if (frame_avail < 2) {
                    return fail_current(
                        ErrorCategory::Runtime,
                        "stack underflow in " + std::string(opcode_name(*op)),
                        inst_offset);
                }
                const Value right_val = stack_.back();
                stack_.pop_back();
                const Value left_val = stack_.back();
                stack_.pop_back();

                if (!left_val.is_int() || !right_val.is_int()) {
                    return fail_current(
                        ErrorCategory::Runtime,
                        std::string(opcode_name(*op)) + " requires two int operands",
                        inst_offset);
                }

                const std::int64_t left = left_val.as_int();
                const std::int64_t right = right_val.as_int();

                MathResult res{};
                std::string_view label = opcode_name(*op);
                switch (*op) {
                    case OpCode::ADD: res = checked_add(left, right); break;
                    case OpCode::SUB: res = checked_sub(left, right); break;
                    case OpCode::MUL: res = checked_mul(left, right); break;
                    case OpCode::DIV: res = checked_div(left, right); label = "division"; break;
                    case OpCode::MOD: res = checked_mod(left, right); label = "remainder"; break;
                    default: break;
                }

                if (!res.ok()) {
                    return fail_math(res.error, label, inst_offset);
                }
                push(Value::from_int(res.value));
                break;
            }

            case OpCode::CONCAT: {
                if (frame_avail < 2) {
                    return fail_current(
                        ErrorCategory::Runtime,
                        "stack underflow in CONCAT",
                        inst_offset);
                }
                // Keep operands rooted on stack until after heap allocation!
                const Value& right_val = stack_[stack_.size() - 1];
                const Value& left_val = stack_[stack_.size() - 2];
                if (!left_val.is_string() || !right_val.is_string()) {
                    return fail_current(
                        ErrorCategory::Runtime,
                        "CONCAT requires two string operands",
                        inst_offset);
                }
                std::string combined;
                combined.reserve(left_val.as_string()->chars.size() +
                                 right_val.as_string()->chars.size());
                combined += left_val.as_string()->chars;
                combined += right_val.as_string()->chars;

                ObjString* result = heap_.alloc_string(std::move(combined), tracer);
                stack_.pop_back();
                stack_.pop_back();
                push(Value::from_object(result));
                break;
            }

            case OpCode::NEW_ARRAY: {
                const auto count = chunk.read_u16(frames_[fidx].ip);
                if (!count.has_value()) {
                    return fail_current(
                        ErrorCategory::BytecodeValidation,
                        "truncated NEW_ARRAY operand",
                        inst_offset);
                }
                frames_[fidx].ip += 2;

                if (frame_avail < *count) {
                    return fail_current(
                        ErrorCategory::Runtime,
                        "stack underflow in NEW_ARRAY",
                        inst_offset);
                }
                // Copy elements while still rooted on the operand stack; allocate before popping.
                const std::size_t start = stack_.size() - *count;
                std::vector<Value> elems(
                    stack_.begin() + static_cast<std::ptrdiff_t>(start),
                    stack_.end());
                ObjArray* arr = heap_.alloc_array(std::move(elems), tracer);
                stack_.resize(start);
                push(Value::from_object(arr));
                break;
            }

            case OpCode::ARRAY_GET: {
                if (frame_avail < 2) {
                    return fail_current(
                        ErrorCategory::Runtime,
                        "stack underflow in ARRAY_GET",
                        inst_offset);
                }
                const Value idx_val = stack_.back();
                stack_.pop_back();
                const Value arr_val = stack_.back();
                stack_.pop_back();

                if (!arr_val.is_array() || !idx_val.is_int()) {
                    return fail_current(
                        ErrorCategory::Runtime,
                        "ARRAY_GET requires an array and an int index",
                        inst_offset);
                }
                const std::int64_t idx = idx_val.as_int();
                const ObjArray* arr = arr_val.as_array();
                if (idx < 0 || static_cast<std::size_t>(idx) >= arr->elements.size()) {
                    return fail_current(
                        ErrorCategory::Runtime,
                        "array index out of bounds: " + std::to_string(idx) +
                            " (length " + std::to_string(arr->elements.size()) + ")",
                        inst_offset);
                }
                push(arr->elements[static_cast<std::size_t>(idx)]);
                break;
            }

            case OpCode::ARRAY_SET: {
                if (frame_avail < 3) {
                    return fail_current(
                        ErrorCategory::Runtime,
                        "stack underflow in ARRAY_SET",
                        inst_offset);
                }
                const Value elem_val = stack_.back();
                stack_.pop_back();
                const Value idx_val = stack_.back();
                stack_.pop_back();
                const Value arr_val = stack_.back();
                stack_.pop_back();

                if (!arr_val.is_array() || !idx_val.is_int()) {
                    return fail_current(
                        ErrorCategory::Runtime,
                        "ARRAY_SET requires an array, int index, and value",
                        inst_offset);
                }
                const std::int64_t idx = idx_val.as_int();
                ObjArray* arr = arr_val.as_array();
                if (idx < 0 || static_cast<std::size_t>(idx) >= arr->elements.size()) {
                    return fail_current(
                        ErrorCategory::Runtime,
                        "array index out of bounds: " + std::to_string(idx) +
                            " (length " + std::to_string(arr->elements.size()) + ")",
                        inst_offset);
                }
                arr->elements[static_cast<std::size_t>(idx)] = elem_val;
                break;
            }

            case OpCode::ARRAY_PUSH: {
                if (frame_avail < 2) {
                    return fail_current(
                        ErrorCategory::Runtime,
                        "stack underflow in ARRAY_PUSH",
                        inst_offset);
                }
                const Value elem_val = stack_.back();
                stack_.pop_back();
                const Value arr_val = stack_.back();
                stack_.pop_back();

                if (!arr_val.is_array()) {
                    return fail_current(
                        ErrorCategory::Runtime,
                        "ARRAY_PUSH requires an array target",
                        inst_offset);
                }
                ObjArray* arr = arr_val.as_array();
                const std::size_t old_cap = arr->elements.capacity();
                arr->elements.push_back(elem_val);
                heap_.notify_array_growth(arr, old_cap);
                break;
            }

            case OpCode::ARRAY_POP: {
                if (frame_avail < 1) {
                    return fail_current(
                        ErrorCategory::Runtime,
                        "stack underflow in ARRAY_POP",
                        inst_offset);
                }
                const Value arr_val = stack_.back();
                stack_.pop_back();

                if (!arr_val.is_array()) {
                    return fail_current(
                        ErrorCategory::Runtime,
                        "ARRAY_POP requires an array operand",
                        inst_offset);
                }
                ObjArray* arr = arr_val.as_array();
                if (arr->elements.empty()) {
                    return fail_current(
                        ErrorCategory::Runtime,
                        "cannot pop from an empty array",
                        inst_offset);
                }
                const Value popped = arr->elements.back();
                arr->elements.pop_back();
                push(popped);
                break;
            }

            case OpCode::LEN: {
                if (frame_avail < 1) {
                    return fail_current(
                        ErrorCategory::Runtime,
                        "stack underflow in LEN",
                        inst_offset);
                }
                const Value target = stack_.back();
                stack_.pop_back();

                if (target.is_string()) {
                    push(Value::from_int(static_cast<std::int64_t>(target.as_string()->chars.size())));
                } else if (target.is_array()) {
                    push(Value::from_int(static_cast<std::int64_t>(target.as_array()->elements.size())));
                } else {
                    return fail_current(
                        ErrorCategory::Runtime,
                        "LEN requires a string or array operand",
                        inst_offset);
                }
                break;
            }

            case OpCode::NEG: {
                if (frame_avail < 1) {
                    return fail_current(
                        ErrorCategory::Runtime,
                        "stack underflow in NEG",
                        inst_offset);
                }
                const Value operand_val = stack_.back();
                stack_.pop_back();

                if (!operand_val.is_int()) {
                    return fail_current(
                        ErrorCategory::Runtime,
                        "NEG requires an int operand",
                        inst_offset);
                }

                const MathResult res = checked_neg(operand_val.as_int());
                if (!res.ok()) {
                    return fail_math(res.error, "NEG", inst_offset);
                }
                push(Value::from_int(res.value));
                break;
            }

            case OpCode::NOT: {
                if (frame_avail < 1) {
                    return fail_current(
                        ErrorCategory::Runtime,
                        "stack underflow in NOT",
                        inst_offset);
                }
                const Value operand_val = stack_.back();
                stack_.pop_back();

                if (!operand_val.is_bool()) {
                    return fail_current(
                        ErrorCategory::Runtime,
                        "NOT requires a bool operand",
                        inst_offset);
                }
                push(Value::from_bool(!operand_val.as_bool()));
                break;
            }

            case OpCode::EQ:
            case OpCode::NE: {
                if (frame_avail < 2) {
                    return fail_current(
                        ErrorCategory::Runtime,
                        "stack underflow in " + std::string(opcode_name(*op)),
                        inst_offset);
                }
                const Value right_val = stack_.back();
                stack_.pop_back();
                const Value left_val = stack_.back();
                stack_.pop_back();

                if (left_val.kind() != right_val.kind()) {
                    return fail_current(
                        ErrorCategory::Runtime,
                        std::string(opcode_name(*op)) + " requires operands of the same type",
                        inst_offset);
                }
                const bool equal = (left_val == right_val);
                push(Value::from_bool(*op == OpCode::EQ ? equal : !equal));
                break;
            }

            case OpCode::LT:
            case OpCode::LE:
            case OpCode::GT:
            case OpCode::GE: {
                if (frame_avail < 2) {
                    return fail_current(
                        ErrorCategory::Runtime,
                        "stack underflow in " + std::string(opcode_name(*op)),
                        inst_offset);
                }
                const Value right_val = stack_.back();
                stack_.pop_back();
                const Value left_val = stack_.back();
                stack_.pop_back();

                if (!left_val.is_int() || !right_val.is_int()) {
                    return fail_current(
                        ErrorCategory::Runtime,
                        std::string(opcode_name(*op)) + " requires two int operands",
                        inst_offset);
                }

                const std::int64_t left = left_val.as_int();
                const std::int64_t right = right_val.as_int();
                bool result = false;
                switch (*op) {
                    case OpCode::LT: result = (left < right); break;
                    case OpCode::LE: result = (left <= right); break;
                    case OpCode::GT: result = (left > right); break;
                    case OpCode::GE: result = (left >= right); break;
                    default: break;
                }
                push(Value::from_bool(result));
                break;
            }

            case OpCode::JUMP: {
                const auto target = chunk.read_u32(frames_[fidx].ip);
                if (!target.has_value()) {
                    return fail_current(
                        ErrorCategory::BytecodeValidation,
                        "truncated JUMP operand",
                        inst_offset);
                }
                if (*target >= code.size()) {
                    return fail_current(
                        ErrorCategory::BytecodeValidation,
                        "JUMP target out of bounds: " + std::to_string(*target),
                        inst_offset);
                }
                frames_[fidx].ip = *target;
                break;
            }

            case OpCode::JUMP_IF_FALSE: {
                const auto target = chunk.read_u32(frames_[fidx].ip);
                if (!target.has_value()) {
                    return fail_current(
                        ErrorCategory::BytecodeValidation,
                        "truncated JUMP_IF_FALSE operand",
                        inst_offset);
                }
                frames_[fidx].ip += 4;

                if (*target >= code.size()) {
                    return fail_current(
                        ErrorCategory::BytecodeValidation,
                        "JUMP_IF_FALSE target out of bounds: " + std::to_string(*target),
                        inst_offset);
                }
                if (frame_avail < 1) {
                    return fail_current(
                        ErrorCategory::Runtime,
                        "stack underflow in JUMP_IF_FALSE",
                        inst_offset);
                }
                const Value cond = stack_.back();
                stack_.pop_back();
                if (!cond.is_bool()) {
                    return fail_current(
                        ErrorCategory::Runtime,
                        "JUMP_IF_FALSE requires a bool condition",
                        inst_offset);
                }
                if (!cond.as_bool()) {
                    frames_[fidx].ip = *target;
                }
                break;
            }

            case OpCode::CALL: {
                const auto func_id = chunk.read_u16(frames_[fidx].ip);
                if (!func_id.has_value()) {
                    return fail_current(
                        ErrorCategory::BytecodeValidation,
                        "truncated CALL operand",
                        inst_offset);
                }
                frames_[fidx].ip += 2;

                if (*func_id >= module.functions.size()) {
                    return fail_current(
                        ErrorCategory::BytecodeValidation,
                        "function index out of bounds: " + std::to_string(*func_id),
                        inst_offset);
                }
                if (*func_id == module.entry_function) {
                    return fail_current(
                        ErrorCategory::BytecodeValidation,
                        "cannot call entry function directly",
                        inst_offset);
                }
                if (frames_.size() >= options.max_frame_depth) {
                    return fail_current(
                        ErrorCategory::Runtime,
                        "maximum call stack depth exceeded (" +
                            std::to_string(options.max_frame_depth) + ")",
                        inst_offset);
                }

                const Function& callee = module.functions[*func_id];
                const std::size_t arity = callee.param_types.size();
                const std::size_t callee_locals = callee.chunk.local_count();
                if (callee_locals < arity || callee_locals > Chunk::kMaxLocals) {
                    return fail_current(
                        ErrorCategory::BytecodeValidation,
                        "invalid callee local slot count",
                        inst_offset);
                }
                if (frame_avail < arity) {
                    return fail_current(
                        ErrorCategory::Runtime,
                        "stack underflow in CALL (missing arguments)",
                        inst_offset);
                }

                // Allocate callee local slice inside the flat pool (zero heap allocations).
                const std::size_t locals_base = locals_values_.size();
                const std::size_t new_locals_size = locals_base + callee_locals;
                locals_values_.resize(new_locals_size);
                locals_init_.resize(new_locals_size, 0u);

                const std::size_t arg_start = stack_.size() - arity;
                for (std::size_t a = 0; a < arity; ++a) {
                    const Value& arg = stack_[arg_start + a];
                    if (!value_matches_type(arg, callee.param_types[a])) {
                        locals_values_.resize(locals_base);
                        locals_init_.resize(locals_base);
                        return fail_current(
                            ErrorCategory::Runtime,
                            "argument type mismatch in CALL to '" + callee.name + "'",
                            inst_offset);
                    }
                    locals_values_[locals_base + a] = arg;
                    locals_init_[locals_base + a] = 1u;
                }
                stack_.resize(arg_start);

                DebugFrameView callee_frame;
                callee_frame.function_index = *func_id;
                callee_frame.ip = 0;
                callee_frame.current_inst_offset = 0;
                callee_frame.stack_base = stack_.size();
                callee_frame.locals_base = locals_base;
                callee_frame.local_count = callee_locals;

                frames_.push_back(callee_frame);
                peak_frame_depth_ = std::max(peak_frame_depth_, frames_.size());
                break;
            }

            case OpCode::RET_VALUE: {
                if (frames_.size() <= 1 || fn_index == module.entry_function) {
                    return fail_current(
                        ErrorCategory::Runtime,
                        "RET_VALUE is not allowed in the entry function",
                        inst_offset);
                }
                if (fn.return_type.is_unit()) {
                    return fail_current(
                        ErrorCategory::Runtime,
                        "RET_VALUE executed in a unit function",
                        inst_offset);
                }
                if (frame_avail != 1) {
                    return fail_current(
                        ErrorCategory::Runtime,
                        "RET_VALUE requires exactly one value on the frame operand stack",
                        inst_offset);
                }
                const Value ret = stack_.back();
                if (!value_matches_type(ret, fn.return_type)) {
                    return fail_current(
                        ErrorCategory::Runtime,
                        "return value type mismatch in '" + fn.name + "'",
                        inst_offset);
                }
                stack_.pop_back();
                // Release callee locals slice immediately so dead heap roots are reclaimable.
                const std::size_t pop_locals_base = frames_[fidx].locals_base;
                locals_values_.resize(pop_locals_base);
                locals_init_.resize(pop_locals_base);
                frames_.pop_back();
                push(ret);
                break;
            }

            case OpCode::RET_VOID: {
                if (frames_.size() <= 1 || fn_index == module.entry_function) {
                    return fail_current(
                        ErrorCategory::Runtime,
                        "RET_VOID is not allowed in the entry function",
                        inst_offset);
                }
                if (!fn.return_type.is_unit()) {
                    return fail_current(
                        ErrorCategory::Runtime,
                        "RET_VOID executed in a non-unit function",
                        inst_offset);
                }
                if (frame_avail != 0) {
                    return fail_current(
                        ErrorCategory::Runtime,
                        "RET_VOID executed with leftover operand stack values",
                        inst_offset);
                }
                const std::size_t pop_locals_base = frames_[fidx].locals_base;
                locals_values_.resize(pop_locals_base);
                locals_init_.resize(pop_locals_base);
                frames_.pop_back();
                break;
            }

            case OpCode::POP: {
                if (frame_avail < 1) {
                    return fail_current(
                        ErrorCategory::Runtime,
                        "stack underflow in POP",
                        inst_offset);
                }
                stack_.pop_back();
                break;
            }

            case OpCode::PRINT: {
                if (frame_avail < 1) {
                    return fail_current(
                        ErrorCategory::Runtime,
                        "stack underflow in PRINT",
                        inst_offset);
                }
                const Value val = stack_.back();
                stack_.pop_back();
                out << format_value(val) << '\n';
                break;
            }

            case OpCode::HALT: {
                if (frames_.size() != 1 || fn_index != module.entry_function) {
                    return fail_current(
                        ErrorCategory::Runtime,
                        "HALT is only allowed in the root entry frame",
                        inst_offset);
                }
                if (frame_avail != 0) {
                    return fail_current(
                        ErrorCategory::Runtime,
                        "HALT executed with non-empty operand stack",
                        inst_offset);
                }
                return Status::success();
            }
        }
    }
}

} // namespace tavs
