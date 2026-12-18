#pragma once

#include <functional>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace tavs::test {

struct TestFailure : std::runtime_error {
    using std::runtime_error::runtime_error;
};

// Injects an in-memory stream so VM/CLI formatting tests never touch global std::cout.
class OutputCapture {
public:
    std::ostream& stream() noexcept { return buffer_; }
    [[nodiscard]] std::string str() const { return buffer_.str(); }
    void clear() {
        buffer_.str("");
        buffer_.clear();
    }

private:
    std::ostringstream buffer_;
};

struct TestCase {
    std::string name;
    std::function<void()> body;
};

class TestRunner {
public:
    void add(std::string name, std::function<void()> body) {
        cases_.push_back(TestCase{std::move(name), std::move(body)});
    }

    int run_all() const {
        int passed = 0;
        int failed = 0;

        for (const auto& tc : cases_) {
            try {
                tc.body();
                std::cout << "[PASS] " << tc.name << '\n';
                ++passed;
            } catch (const TestFailure& err) {
                std::cerr << "[FAIL] " << tc.name << ": " << err.what() << '\n';
                ++failed;
            } catch (const std::exception& err) {
                std::cerr << "[FAIL] " << tc.name << " (unexpected exception): " << err.what() << '\n';
                ++failed;
            }
        }

        std::cout << "\nSummary: " << passed << " passed, " << failed << " failed.\n";
        return failed == 0 ? 0 : 1;
    }

private:
    std::vector<TestCase> cases_;
};

template <typename A, typename B>
void expect_eq(const A& actual, const B& expected, const char* file, int line) {
    if (!(actual == expected)) {
        std::ostringstream msg;
        msg << file << ':' << line << ": expected equality failed (actual=\""
            << actual << "\", expected=\"" << expected << "\")";
        throw TestFailure(msg.str());
    }
}

inline void expect_true(bool condition, const char* expr, const char* file, int line) {
    if (!condition) {
        std::ostringstream msg;
        msg << file << ':' << line << ": condition failed: " << expr;
        throw TestFailure(msg.str());
    }
}

} // namespace tavs::test

#define TAVS_EXPECT_TRUE(cond) ::tavs::test::expect_true((cond), #cond, __FILE__, __LINE__)
#define TAVS_EXPECT_EQ(actual, expected) ::tavs::test::expect_eq((actual), (expected), __FILE__, __LINE__)
