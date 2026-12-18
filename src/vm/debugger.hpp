#pragma once

#include "bytecode/module.hpp"
#include "common/diagnostic.hpp"
#include "common/source.hpp"
#include "vm/vm.hpp"

#include <istream>
#include <ostream>
#include <set>
#include <utility>

namespace tavs {

// Interactive source-line and bytecode-offset debugger for Tavs.
class Debugger {
public:
    Debugger(const Module& module, const SourceFile* source = nullptr);

    void add_line_breakpoint(std::size_t line);
    void remove_line_breakpoint(std::size_t line);
    void add_offset_breakpoint(std::size_t fn_index, std::size_t byte_offset);

    // Starts an interactive debugging session (paused at the first instruction).
    [[nodiscard]] Status run_session(std::istream& cmd_in,
                                     std::ostream& dbg_out,
                                     std::ostream& prog_out,
                                     VmOptions vm_options = {});

private:
    enum class Mode {
        PauseNext,
        StepLine,
        Continue,
    };

    std::optional<std::size_t> line_of(std::size_t fn_index, std::size_t offset) const;
    void print_where(const DebugSnapshot& snap, std::ostream& out) const;
    void print_locals(const DebugSnapshot& snap, std::ostream& out) const;
    void print_stack(const DebugSnapshot& snap, std::ostream& out) const;
    void print_backtrace(const DebugSnapshot& snap, std::ostream& out) const;
    void print_heap(const DebugSnapshot& snap, std::ostream& out) const;

    const Module& module_;
    const SourceFile* source_ = nullptr;
    std::set<std::size_t> line_breakpoints_;
    std::set<std::pair<std::size_t, std::size_t>> offset_breakpoints_;
};

} // namespace tavs
