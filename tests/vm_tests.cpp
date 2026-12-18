#include "bytecode/chunk.hpp"
#include "bytecode/disassembler.hpp"
#include "bytecode/opcode.hpp"
#include "common/diagnostic.hpp"
#include "test_harness.hpp"
#include "vm/value.hpp"
#include "vm/vm.hpp"

#include <cstdint>
#include <limits>
#include <string>

namespace {

constexpr auto kMinInt = std::numeric_limits<std::int64_t>::min();
constexpr auto kMaxInt = std::numeric_limits<std::int64_t>::max();

tavs::Chunk make_binary_chunk(std::int64_t lhs, std::int64_t rhs, tavs::OpCode op) {
    tavs::Chunk chunk;
    const auto c_lhs = chunk.add_constant(tavs::Value::from_int(lhs));
    const auto c_rhs = chunk.add_constant(tavs::Value::from_int(rhs));
    TAVS_EXPECT_TRUE(c_lhs.has_value());
    TAVS_EXPECT_TRUE(c_rhs.has_value());
    chunk.emit_const(*c_lhs);
    chunk.emit_const(*c_rhs);
    chunk.emit_op(op);
    chunk.emit_op(tavs::OpCode::PRINT);
    chunk.emit_op(tavs::OpCode::HALT);
    return chunk;
}

tavs::Chunk make_demo_2_plus_3_times_4() {
    tavs::Chunk chunk;
    const auto c2 = chunk.add_constant(tavs::Value::from_int(2));
    const auto c3 = chunk.add_constant(tavs::Value::from_int(3));
    const auto c4 = chunk.add_constant(tavs::Value::from_int(4));
    chunk.emit_const(*c2);
    chunk.emit_const(*c3);
    chunk.emit_const(*c4);
    chunk.emit_op(tavs::OpCode::MUL);
    chunk.emit_op(tavs::OpCode::ADD);
    chunk.emit_op(tavs::OpCode::PRINT);
    chunk.emit_op(tavs::OpCode::HALT);
    return chunk;
}

void expect_binary_output(std::int64_t lhs,
                          std::int64_t rhs,
                          tavs::OpCode op,
                          const std::string& expected_line) {
    const tavs::Chunk chunk = make_binary_chunk(lhs, rhs, op);
    tavs::VM vm;
    tavs::test::OutputCapture out;
    const tavs::Status status = vm.run(chunk, out.stream());
    TAVS_EXPECT_TRUE(status.ok());
    TAVS_EXPECT_EQ(out.str(), expected_line + "\n");
}

void expect_binary_runtime_error(std::int64_t lhs,
                                 std::int64_t rhs,
                                 tavs::OpCode op,
                                 const std::string& message_substr) {
    const tavs::Chunk chunk = make_binary_chunk(lhs, rhs, op);
    tavs::VM vm;
    tavs::test::OutputCapture out;
    const tavs::Status status = vm.run(chunk, out.stream());
    TAVS_EXPECT_TRUE(!status.ok());
    TAVS_EXPECT_TRUE(status.error.has_value());
    TAVS_EXPECT_TRUE(status.error->category == tavs::ErrorCategory::Runtime);
    TAVS_EXPECT_EQ(status.error->bytecode_offset.value_or(999), std::size_t{6});
    TAVS_EXPECT_TRUE(status.error->message.find(message_substr) != std::string::npos);
    TAVS_EXPECT_EQ(out.str(), std::string(""));
}

void test_demo_two_plus_three_times_four() {
    const tavs::Chunk chunk = make_demo_2_plus_3_times_4();
    tavs::VM vm;
    tavs::test::OutputCapture out;
    const tavs::Status status = vm.run(chunk, out.stream());
    TAVS_EXPECT_TRUE(status.ok());
    TAVS_EXPECT_EQ(out.str(), std::string("14\n"));
}

void test_operand_order_sub_and_div() {
    expect_binary_output(8, 3, tavs::OpCode::SUB, "5");
    expect_binary_output(3, 8, tavs::OpCode::SUB, "-5");
    expect_binary_output(8, 2, tavs::OpCode::DIV, "4");
    expect_binary_output(2, 8, tavs::OpCode::DIV, "0");
}

void test_negative_division_and_remainder_truncate_toward_zero() {
    expect_binary_output(-7, 2, tavs::OpCode::DIV, "-3");
    expect_binary_output(-7, 2, tavs::OpCode::MOD, "-1");
    expect_binary_output(7, -2, tavs::OpCode::DIV, "-3");
    expect_binary_output(7, -2, tavs::OpCode::MOD, "1");
    expect_binary_output(-7, -2, tavs::OpCode::DIV, "3");
    expect_binary_output(-7, -2, tavs::OpCode::MOD, "-1");
}

void test_neg_and_pop_and_multiple_prints() {
    tavs::Chunk chunk;
    const auto c42 = chunk.add_constant(tavs::Value::from_int(42));
    const auto c99 = chunk.add_constant(tavs::Value::from_int(99));
    const auto c0 = chunk.add_constant(tavs::Value::from_int(0));

    chunk.emit_const(*c42);
    chunk.emit_op(tavs::OpCode::NEG);
    chunk.emit_op(tavs::OpCode::PRINT);

    chunk.emit_const(*c99);
    chunk.emit_op(tavs::OpCode::POP); // discard 99

    chunk.emit_const(*c0);
    chunk.emit_op(tavs::OpCode::NEG);
    chunk.emit_op(tavs::OpCode::PRINT);
    chunk.emit_op(tavs::OpCode::HALT);

    tavs::VM vm;
    tavs::test::OutputCapture out;
    const tavs::Status status = vm.run(chunk, out.stream());
    TAVS_EXPECT_TRUE(status.ok());
    TAVS_EXPECT_EQ(out.str(), std::string("-42\n0\n"));
}

void test_arithmetic_valid_boundaries() {
    expect_binary_output(kMaxInt, 0, tavs::OpCode::ADD, std::to_string(kMaxInt));
    expect_binary_output(kMinInt, 0, tavs::OpCode::ADD, std::to_string(kMinInt));
    expect_binary_output(kMaxInt, -1, tavs::OpCode::ADD, std::to_string(kMaxInt - 1));
    expect_binary_output(kMinInt, kMinInt, tavs::OpCode::SUB, "0");
    expect_binary_output(kMinInt, 0, tavs::OpCode::MUL, "0");
    expect_binary_output(0, kMinInt, tavs::OpCode::MUL, "0");
    expect_binary_output(kMinInt, 1, tavs::OpCode::MUL, std::to_string(kMinInt));
    expect_binary_output(1, kMinInt, tavs::OpCode::MUL, std::to_string(kMinInt));
    expect_binary_output(kMaxInt, -1, tavs::OpCode::MUL, std::to_string(kMinInt + 1));
    expect_binary_output(kMinInt, 1, tavs::OpCode::DIV, std::to_string(kMinInt));
    expect_binary_output(kMinInt, 2, tavs::OpCode::DIV, std::to_string(kMinInt / 2));

    // -(MIN_INT + 1) == MAX_INT is valid
    tavs::Chunk chunk;
    const auto c = chunk.add_constant(tavs::Value::from_int(kMinInt + 1));
    chunk.emit_const(*c);
    chunk.emit_op(tavs::OpCode::NEG);
    chunk.emit_op(tavs::OpCode::PRINT);
    chunk.emit_op(tavs::OpCode::HALT);

    tavs::VM vm;
    tavs::test::OutputCapture out;
    const tavs::Status status = vm.run(chunk, out.stream());
    TAVS_EXPECT_TRUE(status.ok());
    TAVS_EXPECT_EQ(out.str(), std::to_string(kMaxInt) + "\n");
}

void test_division_and_remainder_by_zero() {
    expect_binary_runtime_error(10, 0, tavs::OpCode::DIV, "by zero");
    expect_binary_runtime_error(10, 0, tavs::OpCode::MOD, "by zero");
}

void test_overflow_boundaries() {
    expect_binary_runtime_error(kMaxInt, 1, tavs::OpCode::ADD, "overflow");
    expect_binary_runtime_error(kMinInt, -1, tavs::OpCode::ADD, "overflow");
    expect_binary_runtime_error(kMinInt, 1, tavs::OpCode::SUB, "overflow");
    expect_binary_runtime_error(kMaxInt, -1, tavs::OpCode::SUB, "overflow");
    expect_binary_runtime_error(0, kMinInt, tavs::OpCode::SUB, "overflow");
    expect_binary_runtime_error(kMaxInt, 2, tavs::OpCode::MUL, "overflow");
    expect_binary_runtime_error(kMinInt, 2, tavs::OpCode::MUL, "overflow");
    expect_binary_runtime_error(2, kMinInt, tavs::OpCode::MUL, "overflow");
    expect_binary_runtime_error(kMinInt, -1, tavs::OpCode::MUL, "overflow");
    expect_binary_runtime_error(-1, kMinInt, tavs::OpCode::MUL, "overflow");
    expect_binary_runtime_error(kMinInt, -2, tavs::OpCode::MUL, "overflow");
    expect_binary_runtime_error(kMinInt, -1, tavs::OpCode::DIV, "overflow");
    expect_binary_runtime_error(kMinInt, -1, tavs::OpCode::MOD, "overflow");

    // NEG(MIN_INT) overflows
    tavs::Chunk chunk;
    const auto c = chunk.add_constant(tavs::Value::from_int(kMinInt));
    chunk.emit_const(*c);
    chunk.emit_op(tavs::OpCode::NEG);
    chunk.emit_op(tavs::OpCode::HALT);

    tavs::VM vm;
    tavs::test::OutputCapture out;
    const tavs::Status status = vm.run(chunk, out.stream());
    TAVS_EXPECT_TRUE(!status.ok());
    TAVS_EXPECT_TRUE(status.error.has_value());
    TAVS_EXPECT_TRUE(status.error->category == tavs::ErrorCategory::Runtime);
    TAVS_EXPECT_EQ(status.error->bytecode_offset.value_or(999), std::size_t{3});
    TAVS_EXPECT_TRUE(status.error->message.find("overflow") != std::string::npos);
}

void test_stack_underflow_cases() {
    // Empty stack binary op
    {
        tavs::Chunk chunk;
        chunk.emit_op(tavs::OpCode::ADD);
        chunk.emit_op(tavs::OpCode::HALT);
        tavs::VM vm;
        tavs::test::OutputCapture out;
        const tavs::Status status = vm.run(chunk, out.stream());
        TAVS_EXPECT_TRUE(!status.ok());
        TAVS_EXPECT_EQ(status.error->bytecode_offset.value_or(999), std::size_t{0});
        TAVS_EXPECT_TRUE(status.error->message.find("underflow") != std::string::npos);
    }

    // Single value binary op
    {
        tavs::Chunk chunk;
        const auto c = chunk.add_constant(tavs::Value::from_int(5));
        chunk.emit_const(*c);
        chunk.emit_op(tavs::OpCode::SUB);
        chunk.emit_op(tavs::OpCode::HALT);
        tavs::VM vm;
        tavs::test::OutputCapture out;
        const tavs::Status status = vm.run(chunk, out.stream());
        TAVS_EXPECT_TRUE(!status.ok());
        TAVS_EXPECT_EQ(status.error->bytecode_offset.value_or(999), std::size_t{3});
        TAVS_EXPECT_TRUE(status.error->message.find("underflow") != std::string::npos);
    }

    // Unary / stack ops on empty stack
    for (tavs::OpCode op : {tavs::OpCode::NEG, tavs::OpCode::POP, tavs::OpCode::PRINT}) {
        tavs::Chunk chunk;
        chunk.emit_op(op);
        chunk.emit_op(tavs::OpCode::HALT);
        tavs::VM vm;
        tavs::test::OutputCapture out;
        const tavs::Status status = vm.run(chunk, out.stream());
        TAVS_EXPECT_TRUE(!status.ok());
        TAVS_EXPECT_TRUE(status.error->message.find("underflow") != std::string::npos);
    }
}

void test_malformed_bytecode_decoding() {
    // Unknown opcode
    {
        tavs::Chunk chunk;
        chunk.emit_raw_byte(0xFF);
        tavs::VM vm;
        tavs::test::OutputCapture out;
        const tavs::Status status = vm.run(chunk, out.stream());
        TAVS_EXPECT_TRUE(!status.ok());
        TAVS_EXPECT_TRUE(status.error->category == tavs::ErrorCategory::BytecodeValidation);
        TAVS_EXPECT_EQ(status.error->bytecode_offset.value_or(999), std::size_t{0});
        TAVS_EXPECT_TRUE(status.error->message.find("unknown opcode") != std::string::npos);
    }

    // Truncated CONST (0 operand bytes)
    {
        tavs::Chunk chunk;
        chunk.emit_op(tavs::OpCode::CONST);
        tavs::VM vm;
        tavs::test::OutputCapture out;
        const tavs::Status status = vm.run(chunk, out.stream());
        TAVS_EXPECT_TRUE(!status.ok());
        TAVS_EXPECT_TRUE(status.error->category == tavs::ErrorCategory::BytecodeValidation);
        TAVS_EXPECT_EQ(status.error->bytecode_offset.value_or(999), std::size_t{0});
        TAVS_EXPECT_TRUE(status.error->message.find("truncated") != std::string::npos);
    }

    // Truncated CONST (only 1 operand byte)
    {
        tavs::Chunk chunk;
        chunk.emit_op(tavs::OpCode::CONST);
        chunk.emit_raw_byte(0x00);
        tavs::VM vm;
        tavs::test::OutputCapture out;
        const tavs::Status status = vm.run(chunk, out.stream());
        TAVS_EXPECT_TRUE(!status.ok());
        TAVS_EXPECT_TRUE(status.error->category == tavs::ErrorCategory::BytecodeValidation);
        TAVS_EXPECT_TRUE(status.error->message.find("truncated") != std::string::npos);
    }

    // Out-of-bounds constant index
    {
        tavs::Chunk chunk;
        (void)chunk.add_constant(tavs::Value::from_int(7));
        chunk.emit_const(1); // valid indices are only [0]
        chunk.emit_op(tavs::OpCode::HALT);
        tavs::VM vm;
        tavs::test::OutputCapture out;
        const tavs::Status status = vm.run(chunk, out.stream());
        TAVS_EXPECT_TRUE(!status.ok());
        TAVS_EXPECT_TRUE(status.error->category == tavs::ErrorCategory::BytecodeValidation);
        TAVS_EXPECT_EQ(status.error->bytecode_offset.value_or(999), std::size_t{0});
        TAVS_EXPECT_TRUE(status.error->message.find("out of bounds") != std::string::npos);
    }

    // Missing HALT (empty chunk)
    {
        tavs::Chunk chunk;
        tavs::VM vm;
        tavs::test::OutputCapture out;
        const tavs::Status status = vm.run(chunk, out.stream());
        TAVS_EXPECT_TRUE(!status.ok());
        TAVS_EXPECT_TRUE(status.error->message.find("missing HALT") != std::string::npos);
    }

    // HALT with non-empty stack
    {
        tavs::Chunk chunk;
        const auto c = chunk.add_constant(tavs::Value::from_int(1));
        chunk.emit_const(*c);
        chunk.emit_op(tavs::OpCode::HALT);
        tavs::VM vm;
        tavs::test::OutputCapture out;
        const tavs::Status status = vm.run(chunk, out.stream());
        TAVS_EXPECT_TRUE(!status.ok());
        TAVS_EXPECT_EQ(status.error->bytecode_offset.value_or(999), std::size_t{3});
        TAVS_EXPECT_TRUE(status.error->message.find("non-empty") != std::string::npos);
    }
}

void test_constant_table_capacity_limit() {
    tavs::Chunk chunk;
    for (std::size_t i = 0; i < tavs::Chunk::kMaxConstants; ++i) {
        const auto idx = chunk.add_constant(tavs::Value::from_int(static_cast<std::int64_t>(i)));
        TAVS_EXPECT_TRUE(idx.has_value());
    }
    const auto overflow_idx = chunk.add_constant(tavs::Value::from_int(999));
    TAVS_EXPECT_TRUE(!overflow_idx.has_value());
}

void test_little_endian_u16_encoding_for_large_index() {
    tavs::Chunk chunk;
    // Populate 300 constants so index 258 (0x0102) tests both bytes of uint16_t.
    std::uint16_t target_idx = 0;
    for (int i = 0; i < 300; ++i) {
        const auto idx = chunk.add_constant(tavs::Value::from_int(i * 10));
        if (i == 258) {
            target_idx = *idx;
        }
    }
    chunk.emit_const(target_idx);
    chunk.emit_op(tavs::OpCode::PRINT);
    chunk.emit_op(tavs::OpCode::HALT);

    // 258 == 0x0102 -> little-endian bytes [0x02, 0x01] at offsets 1 and 2.
    TAVS_EXPECT_EQ(chunk.code()[1], std::uint8_t{0x02});
    TAVS_EXPECT_EQ(chunk.code()[2], std::uint8_t{0x01});

    tavs::VM vm;
    tavs::test::OutputCapture out;
    const tavs::Status status = vm.run(chunk, out.stream());
    TAVS_EXPECT_TRUE(status.ok());
    TAVS_EXPECT_EQ(out.str(), std::string("2580\n"));
}

void test_disassembler_valid_and_malformed() {
    const tavs::Chunk demo = make_demo_2_plus_3_times_4();
    const std::string text = tavs::disassemble(demo, "demo");
    TAVS_EXPECT_TRUE(text.find("== demo ==") != std::string::npos);
    TAVS_EXPECT_TRUE(text.find("0000  CONST        0  ; 2") != std::string::npos);
    TAVS_EXPECT_TRUE(text.find("0003  CONST        1  ; 3") != std::string::npos);
    TAVS_EXPECT_TRUE(text.find("0006  CONST        2  ; 4") != std::string::npos);
    TAVS_EXPECT_TRUE(text.find("0009  MUL") != std::string::npos);
    TAVS_EXPECT_TRUE(text.find("0010  ADD") != std::string::npos);
    TAVS_EXPECT_TRUE(text.find("0011  PRINT") != std::string::npos);
    TAVS_EXPECT_TRUE(text.find("0012  HALT") != std::string::npos);

    // Malformed bytecode must disassemble cleanly without crashing or OOB reads.
    tavs::Chunk bad;
    bad.emit_raw_byte(0xFE);
    bad.emit_const(42);
    bad.emit_op(tavs::OpCode::CONST); // truncated at end
    const std::string bad_text = tavs::disassemble(bad);
    TAVS_EXPECT_TRUE(bad_text.find("<UNKNOWN 0xFE>") != std::string::npos);
    TAVS_EXPECT_TRUE(bad_text.find("<INVALID CONSTANT>") != std::string::npos);
    TAVS_EXPECT_TRUE(bad_text.find("<TRUNCATED>") != std::string::npos);
}

void test_execution_trace_and_vm_reuse_after_error() {
    tavs::VM vm;

    // First run triggers a runtime error with a value left on the stack.
    {
        tavs::Chunk failing;
        const auto c1 = failing.add_constant(tavs::Value::from_int(10));
        const auto c0 = failing.add_constant(tavs::Value::from_int(0));
        failing.emit_const(*c1);
        failing.emit_const(*c0);
        failing.emit_op(tavs::OpCode::DIV);
        failing.emit_op(tavs::OpCode::HALT);

        tavs::test::OutputCapture out;
        const tavs::Status err = vm.run(failing, out.stream());
        TAVS_EXPECT_TRUE(!err.ok());
    }

    // Reusing the same VM instance must start with a clean stack and trace properly.
    {
        const tavs::Chunk demo = make_demo_2_plus_3_times_4();
        tavs::test::OutputCapture out;
        tavs::test::OutputCapture trace;
        const tavs::Status status = vm.run(demo, out.stream(), &trace.stream());
        TAVS_EXPECT_TRUE(status.ok());
        TAVS_EXPECT_EQ(out.str(), std::string("14\n"));
        TAVS_EXPECT_TRUE(trace.str().find("stack: [2, 3, 4]") != std::string::npos);
        TAVS_EXPECT_TRUE(trace.str().find("stack: [2, 12]") != std::string::npos);
        TAVS_EXPECT_TRUE(trace.str().find("stack: [14]") != std::string::npos);
    }
}

void test_locals_bools_and_comparisons_in_vm() {
    tavs::Chunk chunk;
    chunk.set_local_count(2);
    const auto c10 = chunk.add_constant(tavs::Value::from_int(10));
    const auto c20 = chunk.add_constant(tavs::Value::from_int(20));
    const auto ctrue = chunk.add_constant(tavs::Value::from_bool(true));

    chunk.emit_const(*c10);
    chunk.emit_store_local(0);
    chunk.emit_const(*c20);
    chunk.emit_store_local(1);

    chunk.emit_load_local(0);
    chunk.emit_load_local(1);
    chunk.emit_op(tavs::OpCode::LT);
    chunk.emit_op(tavs::OpCode::PRINT); // true

    chunk.emit_load_local(0);
    chunk.emit_load_local(1);
    chunk.emit_op(tavs::OpCode::EQ);
    chunk.emit_op(tavs::OpCode::PRINT); // false

    chunk.emit_const(*ctrue);
    chunk.emit_const(*ctrue);
    chunk.emit_op(tavs::OpCode::EQ);
    chunk.emit_op(tavs::OpCode::PRINT); // true

    chunk.emit_op(tavs::OpCode::HALT);

    tavs::VM vm;
    tavs::test::OutputCapture out;
    const tavs::Status status = vm.run(chunk, out.stream());
    TAVS_EXPECT_TRUE(status.ok());
    TAVS_EXPECT_EQ(out.str(), std::string("true\nfalse\ntrue\n"));
}

void test_vm_local_and_type_error_guards() {
    // Uninitialized local read
    {
        tavs::Chunk chunk;
        chunk.set_local_count(1);
        chunk.emit_load_local(0);
        chunk.emit_op(tavs::OpCode::HALT);
        tavs::VM vm;
        tavs::test::OutputCapture out;
        const tavs::Status status = vm.run(chunk, out.stream());
        TAVS_EXPECT_TRUE(!status.ok());
        TAVS_EXPECT_TRUE(status.error->message.find("uninitialized local") != std::string::npos);
    }

    // Out-of-bounds local slot
    {
        tavs::Chunk chunk;
        chunk.set_local_count(1);
        chunk.emit_load_local(1);
        chunk.emit_op(tavs::OpCode::HALT);
        tavs::VM vm;
        tavs::test::OutputCapture out;
        const tavs::Status status = vm.run(chunk, out.stream());
        TAVS_EXPECT_TRUE(!status.ok());
        TAVS_EXPECT_TRUE(status.error->category == tavs::ErrorCategory::BytecodeValidation);
        TAVS_EXPECT_TRUE(status.error->message.find("out of bounds") != std::string::npos);
    }

    // Truncated LOAD_LOCAL operand
    {
        tavs::Chunk chunk;
        chunk.set_local_count(1);
        chunk.emit_op(tavs::OpCode::LOAD_LOCAL);
        chunk.emit_raw_byte(0x00);
        tavs::VM vm;
        tavs::test::OutputCapture out;
        const tavs::Status status = vm.run(chunk, out.stream());
        TAVS_EXPECT_TRUE(!status.ok());
        TAVS_EXPECT_TRUE(status.error->message.find("truncated") != std::string::npos);
    }

    // Hand-constructed type mismatch: int + bool must fail cleanly without throwing
    {
        tavs::Chunk chunk;
        const auto c1 = chunk.add_constant(tavs::Value::from_int(1));
        const auto ct = chunk.add_constant(tavs::Value::from_bool(true));
        chunk.emit_const(*c1);
        chunk.emit_const(*ct);
        chunk.emit_op(tavs::OpCode::ADD);
        chunk.emit_op(tavs::OpCode::HALT);
        tavs::VM vm;
        tavs::test::OutputCapture out;
        const tavs::Status status = vm.run(chunk, out.stream());
        TAVS_EXPECT_TRUE(!status.ok());
        TAVS_EXPECT_TRUE(status.error->category == tavs::ErrorCategory::Runtime);
        TAVS_EXPECT_TRUE(status.error->message.find("requires two int") != std::string::npos);
    }

    // Hand-constructed equality mismatch: int == bool
    {
        tavs::Chunk chunk;
        const auto c1 = chunk.add_constant(tavs::Value::from_int(1));
        const auto ct = chunk.add_constant(tavs::Value::from_bool(true));
        chunk.emit_const(*c1);
        chunk.emit_const(*ct);
        chunk.emit_op(tavs::OpCode::EQ);
        chunk.emit_op(tavs::OpCode::HALT);
        tavs::VM vm;
        tavs::test::OutputCapture out;
        const tavs::Status status = vm.run(chunk, out.stream());
        TAVS_EXPECT_TRUE(!status.ok());
        TAVS_EXPECT_TRUE(status.error->message.find("same type") != std::string::npos);
    }
}

} // namespace

int main() {
    tavs::test::TestRunner runner;
    runner.add("demo_two_plus_three_times_four", test_demo_two_plus_three_times_four);
    runner.add("operand_order_sub_and_div", test_operand_order_sub_and_div);
    runner.add("negative_division_and_remainder_truncate_toward_zero",
               test_negative_division_and_remainder_truncate_toward_zero);
    runner.add("neg_and_pop_and_multiple_prints", test_neg_and_pop_and_multiple_prints);
    runner.add("arithmetic_valid_boundaries", test_arithmetic_valid_boundaries);
    runner.add("division_and_remainder_by_zero", test_division_and_remainder_by_zero);
    runner.add("overflow_boundaries", test_overflow_boundaries);
    runner.add("stack_underflow_cases", test_stack_underflow_cases);
    runner.add("malformed_bytecode_decoding", test_malformed_bytecode_decoding);
    runner.add("constant_table_capacity_limit", test_constant_table_capacity_limit);
    runner.add("little_endian_u16_encoding_for_large_index",
               test_little_endian_u16_encoding_for_large_index);
    runner.add("disassembler_valid_and_malformed", test_disassembler_valid_and_malformed);
    runner.add("execution_trace_and_vm_reuse_after_error",
               test_execution_trace_and_vm_reuse_after_error);
    runner.add("locals_bools_and_comparisons_in_vm", test_locals_bools_and_comparisons_in_vm);
    runner.add("vm_local_and_type_error_guards", test_vm_local_and_type_error_guards);
    return runner.run_all();
}
