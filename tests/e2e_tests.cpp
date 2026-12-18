#include "bytecode/serializer.hpp"
#include "bytecode/verifier.hpp"
#include "common/diagnostic.hpp"
#include "common/source.hpp"
#include "frontend/compiler.hpp"
#include "test_harness.hpp"
#include "vm/vm.hpp"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

namespace {

namespace fs = std::filesystem;

std::string normalize_newlines(std::string s) {
    s.erase(std::remove(s.begin(), s.end(), '\r'), s.end());
    return s;
}

std::string read_text(const fs::path& p) {
    std::ifstream in(p, std::ios::binary);
    TAVS_EXPECT_TRUE(static_cast<bool>(in));
    std::ostringstream buf;
    buf << in.rdbuf();
    return normalize_newlines(buf.str());
}

std::vector<std::string> split_nonempty_lines(const std::string& text) {
    std::vector<std::string> lines;
    std::istringstream in(text);
    std::string line;
    while (std::getline(in, line)) {
        if (!line.empty()) {
            lines.push_back(line);
        }
    }
    return lines;
}

void test_whole_programs_source_and_tbc_parity() {
    const fs::path programs_dir(TAVS_SOURCE_DIR "/tests/programs");
    TAVS_EXPECT_TRUE(fs::exists(programs_dir));

    int checked_positive = 0;
    int checked_negative = 0;

    std::vector<fs::path> files;
    for (const auto& entry : fs::directory_iterator(programs_dir)) {
        if (entry.path().extension() == ".tavs") {
            files.push_back(entry.path());
        }
    }
    std::sort(files.begin(), files.end());

    for (const fs::path& src_path : files) {
        const std::string text = read_text(src_path);
        const tavs::SourceFile source(src_path.filename().string(), text);

        fs::path stdout_path = src_path;
        stdout_path.replace_extension(".stdout");
        fs::path stderr_path = src_path;
        stderr_path.replace_extension(".stderr");

        if (fs::exists(stdout_path)) {
            const std::string expected = read_text(stdout_path);

            // Path 1: in-memory compile -> verify -> execute
            const tavs::CompileResult compiled = tavs::compile_source(source);
            TAVS_EXPECT_TRUE(compiled.ok());
            TAVS_EXPECT_TRUE(tavs::verify_module(*compiled.module).ok());

            tavs::VM vm_mem;
            tavs::test::OutputCapture out_mem;
            TAVS_EXPECT_TRUE(vm_mem.run(*compiled.module, out_mem.stream()).ok());
            TAVS_EXPECT_EQ(out_mem.str(), expected);

            // Path 2: serialize .tbc -> deserialize -> verify -> execute
            const tavs::SerializeResult encoded = tavs::serialize_module(*compiled.module);
            TAVS_EXPECT_TRUE(encoded.ok());
            const tavs::DeserializeResult decoded = tavs::deserialize_module(*encoded.bytes);
            TAVS_EXPECT_TRUE(decoded.ok());
            TAVS_EXPECT_TRUE(tavs::verify_module(*decoded.module).ok());

            tavs::VM vm_tbc;
            tavs::test::OutputCapture out_tbc;
            TAVS_EXPECT_TRUE(vm_tbc.run(*decoded.module, out_tbc.stream()).ok());
            TAVS_EXPECT_EQ(out_tbc.str(), expected);

            ++checked_positive;
        } else if (fs::exists(stderr_path)) {
            const auto expected_fragments = split_nonempty_lines(read_text(stderr_path));
            std::string actual_diag;

            const tavs::CompileResult compiled = tavs::compile_source(source);
            if (!compiled.ok()) {
                actual_diag = tavs::format_diagnostic(*compiled.error, source);
            } else {
                TAVS_EXPECT_TRUE(tavs::verify_module(*compiled.module).ok());
                tavs::VM vm;
                tavs::test::OutputCapture out;
                const tavs::Status run_status = vm.run(*compiled.module, out.stream());
                TAVS_EXPECT_TRUE(!run_status.ok());
                actual_diag = tavs::format_diagnostic(*run_status.error, source);
            }

            for (const std::string& frag : expected_fragments) {
                TAVS_EXPECT_TRUE(actual_diag.find(frag) != std::string::npos);
            }
            ++checked_negative;
        }
    }

    TAVS_EXPECT_TRUE(checked_positive >= 2);
    TAVS_EXPECT_TRUE(checked_negative >= 2);
}

void test_all_examples_compile_verify_and_roundtrip() {
    const fs::path examples_dir(TAVS_SOURCE_DIR "/examples");
    TAVS_EXPECT_TRUE(fs::exists(examples_dir));

    int count = 0;
    for (const auto& entry : fs::directory_iterator(examples_dir)) {
        if (entry.path().extension() != ".tavs") {
            continue;
        }
        const tavs::SourceFile source(entry.path().filename().string(), read_text(entry.path()));
        const tavs::CompileResult compiled = tavs::compile_source(source);
        TAVS_EXPECT_TRUE(compiled.ok());
        TAVS_EXPECT_TRUE(tavs::verify_module(*compiled.module).ok());

        tavs::VM vm1;
        tavs::test::OutputCapture out1;
        TAVS_EXPECT_TRUE(vm1.run(*compiled.module, out1.stream()).ok());

        const auto encoded = tavs::serialize_module(*compiled.module);
        TAVS_EXPECT_TRUE(encoded.ok());
        const auto decoded = tavs::deserialize_module(*encoded.bytes);
        TAVS_EXPECT_TRUE(decoded.ok());
        TAVS_EXPECT_TRUE(tavs::verify_module(*decoded.module).ok());

        tavs::VM vm2;
        tavs::test::OutputCapture out2;
        TAVS_EXPECT_TRUE(vm2.run(*decoded.module, out2.stream()).ok());
        TAVS_EXPECT_EQ(out2.str(), out1.str());
        ++count;
    }

    TAVS_EXPECT_TRUE(count >= 4);
}

} // namespace

int main() {
    tavs::test::TestRunner runner;
    runner.add("whole_programs_source_and_tbc_parity", test_whole_programs_source_and_tbc_parity);
    runner.add("all_examples_compile_verify_and_roundtrip",
               test_all_examples_compile_verify_and_roundtrip);
    return runner.run_all();
}
