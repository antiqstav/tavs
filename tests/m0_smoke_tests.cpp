#include "common/diagnostic.hpp"
#include "test_harness.hpp"

namespace {

void test_status_success_and_failure() {
    const auto ok = tavs::Status::success();
    TAVS_EXPECT_TRUE(ok.ok());

    const auto err = tavs::Status::fail(
        tavs::ErrorCategory::Runtime,
        "stack underflow",
        4);
    TAVS_EXPECT_TRUE(!err.ok());
    TAVS_EXPECT_TRUE(err.error.has_value());
    TAVS_EXPECT_EQ(
        tavs::format_diagnostic(*err.error),
        std::string("runtime error at offset 4: stack underflow"));
}

void test_diagnostic_without_offset() {
    const tavs::Diagnostic diag{
        tavs::ErrorCategory::BytecodeValidation,
        "truncated CONST operand",
        std::nullopt,
    };
    TAVS_EXPECT_EQ(
        tavs::format_diagnostic(diag),
        std::string("bytecode validation error: truncated CONST operand"));
}

void test_output_capture_helper() {
    tavs::test::OutputCapture capture;
    capture.stream() << 14 << '\n';
    TAVS_EXPECT_EQ(capture.str(), std::string("14\n"));
}

} // namespace

int main() {
    tavs::test::TestRunner runner;
    runner.add("status_success_and_failure", test_status_success_and_failure);
    runner.add("diagnostic_without_offset", test_diagnostic_without_offset);
    runner.add("output_capture_helper", test_output_capture_helper);
    return runner.run_all();
}
