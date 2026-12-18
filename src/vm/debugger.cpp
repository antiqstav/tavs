#include "vm/debugger.hpp"

#include "bytecode/disassembler.hpp"

#include <iomanip>
#include <sstream>
#include <string>

namespace tavs {

Debugger::Debugger(const Module& module, const SourceFile* source)
    : module_(module), source_(source) {}

void Debugger::add_line_breakpoint(std::size_t line) {
    line_breakpoints_.insert(line);
}

void Debugger::remove_line_breakpoint(std::size_t line) {
    line_breakpoints_.erase(line);
}

void Debugger::add_offset_breakpoint(std::size_t fn_index, std::size_t byte_offset) {
    offset_breakpoints_.emplace(fn_index, byte_offset);
}

std::optional<std::size_t> Debugger::line_of(std::size_t fn_index, std::size_t offset) const {
    if (source_ == nullptr || fn_index >= module_.functions.size()) {
        return std::nullopt;
    }
    const auto span = module_.functions[fn_index].chunk.lookup_span(offset);
    if (!span.has_value()) {
        return std::nullopt;
    }
    return source_->location_of(span->offset).line;
}

void Debugger::print_where(const DebugSnapshot& snap, std::ostream& out) const {
    const Function& fn = snap.module.functions[snap.current_function_index];
    std::size_t next_off = snap.current_offset;
    const std::string instr =
        disassemble_instruction(fn.chunk, snap.current_offset, next_off, &snap.module);

    out << "=> [" << fn.name << "] " << instr;
    if (const auto line = line_of(snap.current_function_index, snap.current_offset);
        line.has_value()) {
        out << "  (" << source_->name() << ':' << *line << ")\n";
        out << "   " << *line << " | " << source_->line_text(*line) << '\n';
    } else {
        out << '\n';
    }
}

void Debugger::print_locals(const DebugSnapshot& snap, std::ostream& out) const {
    const auto& frame = snap.frames.back();
    const Function& fn = snap.module.functions[frame.function_index];
    if (frame.local_count == 0) {
        out << "locals: (none)\n";
        return;
    }
    out << "locals (" << frame.local_count << "):\n";
    for (std::size_t slot = 0; slot < frame.local_count; ++slot) {
        const std::size_t abs = frame.locals_base + slot;
        const std::string tname =
            (slot < fn.local_types.size()) ? type_name(fn.local_types[slot]) : "?";
        out << "  [" << slot << "] (" << tname << ") = ";
        if (abs < snap.locals_init.size() && snap.locals_init[abs] != 0) {
            out << format_value(snap.locals_values[abs]);
        } else {
            out << "<uninitialized>";
        }
        out << '\n';
    }
}

void Debugger::print_stack(const DebugSnapshot& snap, std::ostream& out) const {
    const auto& frame = snap.frames.back();
    out << "stack: [";
    for (std::size_t i = frame.stack_base; i < snap.stack.size(); ++i) {
        if (i > frame.stack_base) {
            out << ", ";
        }
        out << format_value(snap.stack[i]);
    }
    out << "]\n";
}

void Debugger::print_backtrace(const DebugSnapshot& snap, std::ostream& out) const {
    out << "backtrace (" << snap.frames.size() << " frame(s)):\n";
    std::size_t depth = 0;
    for (auto it = snap.frames.rbegin(); it != snap.frames.rend(); ++it, ++depth) {
        const Function& fn = snap.module.functions[it->function_index];
        out << "  #" << depth << ' ' << fn.name << " @ offset " << it->current_inst_offset;
        if (const auto line = line_of(it->function_index, it->current_inst_offset);
            line.has_value()) {
            out << " (" << source_->name() << ':' << *line << ')';
        }
        out << '\n';
    }
}

void Debugger::print_heap(const DebugSnapshot& snap, std::ostream& out) const {
    out << "heap: live_objects=" << snap.gc_stats.live_objects
        << " live_bytes=" << snap.gc_stats.live_bytes
        << " peak_bytes=" << snap.gc_stats.peak_live_bytes
        << " collections=" << snap.gc_stats.total_collections << '\n';
}

Status Debugger::run_session(std::istream& cmd_in,
                             std::ostream& dbg_out,
                             std::ostream& prog_out,
                             VmOptions vm_options) {
    Mode mode = Mode::PauseNext;
    std::optional<std::pair<std::size_t, std::size_t>> step_origin_line;
    std::optional<std::pair<std::size_t, std::size_t>> last_seen_line;

    dbg_out << "Tavs debugger ready. Type 'help' for commands.\n";

    VM vm;
    auto hook = [&](const DebugSnapshot& snap) -> DebugAction {
        const auto cur_line = line_of(snap.current_function_index, snap.current_offset);
        const std::optional<std::pair<std::size_t, std::size_t>> cur_fn_line =
            cur_line.has_value()
                ? std::optional<std::pair<std::size_t, std::size_t>>{
                      {snap.current_function_index, *cur_line}}
                : std::nullopt;

        const bool hit_offset_bp =
            offset_breakpoints_.contains({snap.current_function_index, snap.current_offset});
        const bool hit_line_bp =
            cur_line.has_value() &&
            line_breakpoints_.contains(*cur_line) &&
            cur_fn_line != last_seen_line;

        bool should_pause = false;
        if (hit_offset_bp || hit_line_bp) {
            should_pause = true;
            dbg_out << "Breakpoint hit.\n";
        } else if (mode == Mode::PauseNext) {
            should_pause = true;
        } else if (mode == Mode::StepLine) {
            // Multiple instructions may share one source line: stop only once
            // execution moves to a different (function, line) with a source mapping.
            if (cur_fn_line.has_value() && cur_fn_line != step_origin_line) {
                should_pause = true;
            }
        }

        last_seen_line = cur_fn_line;
        if (!should_pause) {
            return DebugAction::Continue;
        }

        print_where(snap, dbg_out);

        while (true) {
            dbg_out << "(tavs-dbg) " << std::flush;
            std::string line_input;
            if (!std::getline(cmd_in, line_input)) {
                return DebugAction::Abort;
            }
            std::istringstream iss(line_input);
            std::string cmd;
            iss >> cmd;
            if (cmd.empty()) {
                continue;
            }

            if (cmd == "help" || cmd == "h") {
                dbg_out << "Commands:\n"
                        << "  step | s                 Step to next source line\n"
                        << "  stepi | si               Step one bytecode instruction\n"
                        << "  continue | c             Continue until next breakpoint or exit\n"
                        << "  break <line> | b <line>  Set source-line breakpoint\n"
                        << "  del <line>               Remove source-line breakpoint\n"
                        << "  baddr <fn> <offset>      Set bytecode-offset breakpoint\n"
                        << "  where | w                Show current instruction & source line\n"
                        << "  locals | l               Show local variable slots\n"
                        << "  stack | st               Show current frame operand stack\n"
                        << "  backtrace | bt           Show call stack\n"
                        << "  heap                     Show GC heap statistics\n"
                        << "  quit | q                 Abort debugging session\n";
            } else if (cmd == "stepi" || cmd == "si") {
                mode = Mode::PauseNext;
                return DebugAction::Continue;
            } else if (cmd == "step" || cmd == "s") {
                mode = Mode::StepLine;
                step_origin_line = cur_fn_line;
                return DebugAction::Continue;
            } else if (cmd == "continue" || cmd == "c") {
                mode = Mode::Continue;
                return DebugAction::Continue;
            } else if (cmd == "break" || cmd == "b") {
                std::size_t bp_line = 0;
                if (iss >> bp_line && bp_line > 0) {
                    add_line_breakpoint(bp_line);
                    dbg_out << "Breakpoint set at line " << bp_line << ".\n";
                } else {
                    dbg_out << "Usage: break <line_number>\n";
                }
            } else if (cmd == "del") {
                std::size_t bp_line = 0;
                if (iss >> bp_line) {
                    remove_line_breakpoint(bp_line);
                    dbg_out << "Removed breakpoint at line " << bp_line << ".\n";
                } else {
                    dbg_out << "Usage: del <line_number>\n";
                }
            } else if (cmd == "baddr") {
                std::size_t fn_idx = 0;
                std::size_t off = 0;
                if (iss >> fn_idx >> off) {
                    add_offset_breakpoint(fn_idx, off);
                    dbg_out << "Breakpoint set at fn[" << fn_idx << "]:" << off << ".\n";
                } else {
                    dbg_out << "Usage: baddr <fn_index> <byte_offset>\n";
                }
            } else if (cmd == "where" || cmd == "w") {
                print_where(snap, dbg_out);
            } else if (cmd == "locals" || cmd == "l") {
                print_locals(snap, dbg_out);
            } else if (cmd == "stack" || cmd == "st") {
                print_stack(snap, dbg_out);
            } else if (cmd == "backtrace" || cmd == "bt") {
                print_backtrace(snap, dbg_out);
            } else if (cmd == "heap") {
                print_heap(snap, dbg_out);
            } else if (cmd == "quit" || cmd == "q") {
                return DebugAction::Abort;
            } else {
                dbg_out << "Unknown command '" << cmd << "'. Type 'help'.\n";
            }
        }
    };

    return vm.run(module_, prog_out, nullptr, vm_options, hook);
}

} // namespace tavs
