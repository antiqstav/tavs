#include "bytecode/disassembler.hpp"
#include "bytecode/module.hpp"
#include "bytecode/opcode.hpp"
#include "bytecode/serializer.hpp"
#include "bytecode/verifier.hpp"
#include "common/source.hpp"
#include "frontend/compiler.hpp"
#include "test_harness.hpp"
#include "vm/vm.hpp"

#include <cstdint>
#include <limits>
#include <string>
#include <vector>

namespace {

tavs::Module make_single_entry_module(tavs::Chunk chunk, std::vector<tavs::Type> local_types = {}) {
    chunk.set_local_count(local_types.size());
    tavs::Module m;
    m.entry_function = 0;
    tavs::Function entry;
    entry.name = "<entry>";
    entry.return_type = tavs::Type::Unit();
    entry.local_types = std::move(local_types);
    entry.chunk = std::move(chunk);
    m.functions.push_back(std::move(entry));
    return m;
}

void test_round_trip_preserves_constants_functions_and_behavior() {
    const tavs::SourceFile source(
        "examples/roundtrip.tavs",
        "fn factorial(n: int) -> int {\n"
        "    if n <= 1 { return 1; }\n"
        "    return n * factorial(n - 1);\n"
        "}\n"
        "print(-9223372036854775808);\n"
        "print(9223372036854775807);\n"
        "print(true);\n"
        "print(false);\n"
        "print(factorial(6));\n");

    const tavs::CompileResult compiled = tavs::compile_source(source);
    TAVS_EXPECT_TRUE(compiled.ok());
    TAVS_EXPECT_TRUE(tavs::verify_module(*compiled.module).ok());

    // Round-trip WITH debug section and WITHOUT debug section
    for (bool debug : {true, false}) {
        const tavs::SerializeResult encoded =
            tavs::serialize_module(*compiled.module, tavs::SerializeOptions{debug});
        TAVS_EXPECT_TRUE(encoded.ok());

        const tavs::DeserializeResult decoded = tavs::deserialize_module(*encoded.bytes);
        TAVS_EXPECT_TRUE(decoded.ok());
        TAVS_EXPECT_TRUE(tavs::verify_module(*decoded.module).ok());

        tavs::VM vm_mem;
        tavs::test::OutputCapture out_mem;
        TAVS_EXPECT_TRUE(vm_mem.run(*compiled.module, out_mem.stream()).ok());

        tavs::VM vm_disk;
        tavs::test::OutputCapture out_disk;
        TAVS_EXPECT_TRUE(vm_disk.run(*decoded.module, out_disk.stream()).ok());

        TAVS_EXPECT_EQ(out_disk.str(), out_mem.str());
        TAVS_EXPECT_EQ(
            out_disk.str(),
            std::string("-9223372036854775808\n9223372036854775807\ntrue\nfalse\n720\n"));
    }
}

void test_malformed_tbc_files_rejected() {
    // Compile a valid baseline module to mutate systematically
    const tavs::SourceFile src("ok.tavs", "print(true); print(42);");
    const tavs::CompileResult compiled = tavs::compile_source(src);
    TAVS_EXPECT_TRUE(compiled.ok());
    const tavs::SerializeResult baseline = tavs::serialize_module(*compiled.module);
    TAVS_EXPECT_TRUE(baseline.ok());
    const std::vector<std::uint8_t>& valid = *baseline.bytes;

    // Empty and truncated headers
    TAVS_EXPECT_TRUE(!tavs::deserialize_module({}).ok());
    TAVS_EXPECT_TRUE(!tavs::deserialize_module({0x54, 0x42, 0x43}).ok());

    // Bad magic
    {
        auto bad = valid;
        bad[0] = 'X';
        const auto res = tavs::deserialize_module(bad);
        TAVS_EXPECT_TRUE(!res.ok());
        TAVS_EXPECT_TRUE(res.error->message.find("magic") != std::string::npos);
    }

    // Unsupported major & minor versions (v3.0 is current; v1.0, v2.0, and v4.0 must fail)
    {
        auto bad = valid;
        bad[4] = 1; // major = 1 (older incompatible format)
        const auto res = tavs::deserialize_module(bad);
        TAVS_EXPECT_TRUE(!res.ok());
        TAVS_EXPECT_TRUE(res.error->message.find("version") != std::string::npos);
    }
    {
        auto bad = valid;
        bad[4] = 2; // major = 2 (older incompatible format)
        const auto res = tavs::deserialize_module(bad);
        TAVS_EXPECT_TRUE(!res.ok());
        TAVS_EXPECT_TRUE(res.error->message.find("version") != std::string::npos);
    }
    {
        auto bad = valid;
        bad[4] = 4; // major = 4
        const auto res = tavs::deserialize_module(bad);
        TAVS_EXPECT_TRUE(!res.ok());
        TAVS_EXPECT_TRUE(res.error->message.find("version") != std::string::npos);
    }
    {
        auto bad = valid;
        bad[6] = 1; // minor = 1
        const auto res = tavs::deserialize_module(bad);
        TAVS_EXPECT_TRUE(!res.ok());
        TAVS_EXPECT_TRUE(res.error->message.find("version") != std::string::npos);
    }

    // Unknown header flag bit
    {
        auto bad = valid;
        bad[8] |= 0x02u;
        const auto res = tavs::deserialize_module(bad);
        TAVS_EXPECT_TRUE(!res.ok());
        TAVS_EXPECT_TRUE(res.error->message.find("flags") != std::string::npos);
    }

    // Non-zero reserved field
    {
        auto bad = valid;
        bad[14] = 1;
        const auto res = tavs::deserialize_module(bad);
        TAVS_EXPECT_TRUE(!res.ok());
        TAVS_EXPECT_TRUE(res.error->message.find("reserved") != std::string::npos);
    }

    // Malicious huge function count (must reject before allocating!)
    // Header(16) + compiler_version("3.0.0": 4+5=9) + dec_scale(4) + rmode(1) + dep_count(4) = 34
    {
        auto bad = valid;
        bad[34] = 0xFF;
        bad[35] = 0xFF;
        bad[36] = 0xFF;
        bad[37] = 0xFF;
        const auto res = tavs::deserialize_module(bad);
        TAVS_EXPECT_TRUE(!res.ok());
    }

    // Trailing garbage bytes rejected
    {
        auto bad = valid;
        bad.push_back(0x00);
        const auto res = tavs::deserialize_module(bad);
        TAVS_EXPECT_TRUE(!res.ok());
        TAVS_EXPECT_TRUE(res.error->message.find("trailing") != std::string::npos);
    }

    // Invalid boolean constant encoding (value byte 0x02 instead of 0x00/0x01)
    {
        // Build a stripped module with 1 bool constant to mutate deterministically
        const tavs::SourceFile bsrc("b.tavs", "print(true);");
        const auto bc = tavs::compile_source(bsrc);
        const auto bser = tavs::serialize_module(*bc.module, tavs::SerializeOptions{false});
        auto bad = *bser.bytes;
        // Header(16) + metadata(18) + fn_count(4) + fn_flags(1) + ret_type(3) +
        // param(4) + local(4) + const_count(4) = offset 54 -> tag(1) at 54, value at 55
        TAVS_EXPECT_EQ(bad[54], std::uint8_t{0x01}); // kConstTagBool
        TAVS_EXPECT_EQ(bad[55], std::uint8_t{0x01}); // true
        bad[55] = 0x02;                              // invalid bool byte
        const auto res = tavs::deserialize_module(bad);
        TAVS_EXPECT_TRUE(!res.ok());
        TAVS_EXPECT_TRUE(res.error->message.find("bool") != std::string::npos);
    }

    // Every prefix truncation of valid file fails safely without crashing
    for (std::size_t len = 0; len < valid.size(); ++len) {
        std::vector<std::uint8_t> prefix(valid.begin(), valid.begin() + static_cast<std::ptrdiff_t>(len));
        const auto res = tavs::deserialize_module(prefix);
        TAVS_EXPECT_TRUE(!res.ok());
    }
}

void test_verifier_structural_and_unreachable_checks() {
    // Jump landing inside CONST operand (offset 1 instead of 0 or 3)
    {
        tavs::Chunk c;
        const auto k = c.add_constant(tavs::Value::from_int(1));
        c.emit_const(*k);                           // offsets 0..2
        (void)c.emit_jump_to(tavs::OpCode::JUMP, 1); // offset 3 -> jumps into operand at 1!
        c.emit_op(tavs::OpCode::HALT);
        const tavs::Module m = make_single_entry_module(std::move(c));
        const auto s = tavs::verify_module(m);
        TAVS_EXPECT_TRUE(!s.ok());
        TAVS_EXPECT_TRUE(s.error->message.find("operand") != std::string::npos);
    }

    // Unknown opcode in UNREACHABLE code after HALT must still be rejected!
    {
        tavs::Chunk c;
        c.emit_op(tavs::OpCode::HALT);
        c.emit_raw_byte(0xFE);
        const tavs::Module m = make_single_entry_module(std::move(c));
        const auto s = tavs::verify_module(m);
        TAVS_EXPECT_TRUE(!s.ok());
        TAVS_EXPECT_TRUE(s.error->message.find("unknown opcode") != std::string::npos);
    }

    // Falling off end without HALT
    {
        tavs::Chunk c;
        const auto k = c.add_constant(tavs::Value::from_int(1));
        c.emit_const(*k);
        c.emit_op(tavs::OpCode::POP);
        const tavs::Module m = make_single_entry_module(std::move(c));
        const auto s = tavs::verify_module(m);
        TAVS_EXPECT_TRUE(!s.ok());
        TAVS_EXPECT_TRUE(s.error->message.find("falls off") != std::string::npos);
    }
}

void test_verifier_cfg_stack_types_and_definite_init() {
    // Stack height mismatch at merge point (if branch pushes int without popping)
    {
        tavs::Chunk c;
        const auto ct = c.add_constant(tavs::Value::from_bool(true));
        const auto c1 = c.add_constant(tavs::Value::from_int(1));
        c.emit_const(*ct);
        const auto j = c.emit_jump(tavs::OpCode::JUMP_IF_FALSE);
        c.emit_const(*c1); // pushes 1 on then-path only!
        (void)c.patch_jump(j, c.code().size());
        c.emit_op(tavs::OpCode::HALT);
        const tavs::Module m = make_single_entry_module(std::move(c));
        const auto s = tavs::verify_module(m);
        TAVS_EXPECT_TRUE(!s.ok());
        TAVS_EXPECT_TRUE(s.error->message.find("inconsistent operand stack") != std::string::npos);
    }

    // Conditionally initialized local read after merge must be rejected
    {
        tavs::Chunk c;
        const auto ct = c.add_constant(tavs::Value::from_bool(true));
        const auto c1 = c.add_constant(tavs::Value::from_int(1));
        c.emit_const(*ct);
        const auto j = c.emit_jump(tavs::OpCode::JUMP_IF_FALSE);
        c.emit_const(*c1);
        c.emit_store_local(0); // initialized ONLY on then-branch
        (void)c.patch_jump(j, c.code().size());
        c.emit_load_local(0);  // NOT definitely initialized at join!
        c.emit_op(tavs::OpCode::PRINT);
        c.emit_op(tavs::OpCode::HALT);
        const tavs::Module m = make_single_entry_module(std::move(c), {tavs::Type::Int()});
        const auto s = tavs::verify_module(m);
        TAVS_EXPECT_TRUE(!s.ok());
        TAVS_EXPECT_TRUE(s.error->message.find("definitely initialized") != std::string::npos);
    }

    // Unbounded stack growth in loop must fail verification cleanly
    {
        tavs::Chunk c;
        const auto c1 = c.add_constant(tavs::Value::from_int(1));
        c.emit_const(*c1);
        (void)c.emit_jump_to(tavs::OpCode::JUMP, 0);
        const tavs::Module m = make_single_entry_module(std::move(c));
        const auto s = tavs::verify_module(m);
        TAVS_EXPECT_TRUE(!s.ok());
        TAVS_EXPECT_TRUE(s.error->message.find("inconsistent operand stack") != std::string::npos);
    }

    // Type mismatch: ADD on bools
    {
        tavs::Chunk c;
        const auto ct = c.add_constant(tavs::Value::from_bool(true));
        c.emit_const(*ct);
        c.emit_const(*ct);
        c.emit_op(tavs::OpCode::ADD);
        c.emit_op(tavs::OpCode::POP);
        c.emit_op(tavs::OpCode::HALT);
        const tavs::Module m = make_single_entry_module(std::move(c));
        const auto s = tavs::verify_module(m);
        TAVS_EXPECT_TRUE(!s.ok());
        TAVS_EXPECT_TRUE(s.error->message.find("expects int") != std::string::npos);
    }

    // HALT inside non-entry function must be rejected
    {
        tavs::Module m;
        m.entry_function = 0;

        tavs::Function entry;
        entry.name = "<entry>";
        entry.return_type = tavs::Type::Unit();
        entry.chunk.emit_op(tavs::OpCode::HALT);

        tavs::Function helper;
        helper.name = "bad_helper";
        helper.return_type = tavs::Type::Unit();
        helper.chunk.emit_op(tavs::OpCode::HALT);

        m.functions.push_back(std::move(entry));
        m.functions.push_back(std::move(helper));
        const auto s = tavs::verify_module(m);
        TAVS_EXPECT_TRUE(!s.ok());
        TAVS_EXPECT_TRUE(s.error->message.find("only allowed in the entry") != std::string::npos);
    }
}

void test_disassembler_safe_on_unverified_malformed_module() {
    tavs::Module m;
    m.entry_function = 0;
    tavs::Function entry;
    entry.name = "corrupt";
    entry.return_type = tavs::Type::Unit();
    entry.chunk.emit_raw_byte(0xAA);
    entry.chunk.emit_call(99);
    entry.chunk.emit_op(tavs::OpCode::JUMP); // truncated 4-byte target
    m.functions.push_back(std::move(entry));

    const std::string text = tavs::disassemble(m);
    TAVS_EXPECT_TRUE(text.find("<UNKNOWN 0xAA>") != std::string::npos);
    TAVS_EXPECT_TRUE(text.find("<INVALID FUNCTION>") != std::string::npos);
    TAVS_EXPECT_TRUE(text.find("<TRUNCATED>") != std::string::npos);
}

} // namespace

int main() {
    tavs::test::TestRunner runner;
    runner.add("round_trip_preserves_constants_functions_and_behavior",
               test_round_trip_preserves_constants_functions_and_behavior);
    runner.add("malformed_tbc_files_rejected", test_malformed_tbc_files_rejected);
    runner.add("verifier_structural_and_unreachable_checks",
               test_verifier_structural_and_unreachable_checks);
    runner.add("verifier_cfg_stack_types_and_definite_init",
               test_verifier_cfg_stack_types_and_definite_init);
    runner.add("disassembler_safe_on_unverified_malformed_module",
               test_disassembler_safe_on_unverified_malformed_module);
    return runner.run_all();
}
