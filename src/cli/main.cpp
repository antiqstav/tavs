#include "bytecode/chunk.hpp"
#include "bytecode/disassembler.hpp"
#include "bytecode/opcode.hpp"
#include "bytecode/serializer.hpp"
#include "bytecode/verifier.hpp"
#include "common/diagnostic.hpp"
#include "common/source.hpp"
#include "frontend/compiler.hpp"
#include "vm/debugger.hpp"
#include "vm/value.hpp"
#include "vm/vm.hpp"

#include <filesystem>
#include <fstream>
#include <iostream>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>

namespace {

tavs::Chunk build_demo_chunk() {
    tavs::Chunk chunk;
    const auto c2 = chunk.add_constant(tavs::Constant::from_int(2));
    const auto c3 = chunk.add_constant(tavs::Constant::from_int(3));
    const auto c4 = chunk.add_constant(tavs::Constant::from_int(4));

    chunk.emit_const(*c2);
    chunk.emit_const(*c3);
    chunk.emit_const(*c4);
    chunk.emit_op(tavs::OpCode::MUL);
    chunk.emit_op(tavs::OpCode::ADD);
    chunk.emit_op(tavs::OpCode::PRINT);
    chunk.emit_op(tavs::OpCode::HALT);
    return chunk;
}

std::optional<tavs::SourceFile> read_source_file(const std::string& path, std::string& io_error) {
    std::ifstream file(path, std::ios::binary);
    if (!file) {
        io_error = "could not open file '" + path + "'";
        return std::nullopt;
    }
    std::ostringstream buffer;
    buffer << file.rdbuf();
    if (!file.eof() && file.fail()) {
        io_error = "failed while reading file '" + path + "'";
        return std::nullopt;
    }
    return tavs::SourceFile(path, buffer.str());
}

void print_diagnostics(const std::vector<tavs::Diagnostic>& errors,
                       const std::optional<tavs::Diagnostic>& fallback,
                       const tavs::SourceFile& source) {
    if (!errors.empty()) {
        for (const auto& diag : errors) {
            std::cerr << tavs::format_diagnostic(diag, source) << '\n';
        }
    } else if (fallback.has_value()) {
        std::cerr << tavs::format_diagnostic(*fallback, source) << '\n';
    }
}

bool has_tbc_extension(const std::string& path) {
    return std::filesystem::path(path).extension() == ".tbc";
}

void print_usage(std::ostream& out) {
    out << "Tavs Language & Virtual Machine (v3.0 — Financial Computing)\n\n"
        << "Usage:\n"
        << "  tavs run <file.tavs> [--trace] [--no-opt] [--gc-stress]\n"
        << "                                                  Compile, verify, and execute\n"
        << "  tavs check <file.tavs>                          Lex, parse, resolve, and type-check\n"
        << "  tavs compile <file.tavs> -o <out.tbc> [--strip-debug] [--no-opt]\n"
        << "                                                  Compile and write verified .tbc v3.0 bytecode\n"
        << "  tavs disassemble <file.tbc|file.tavs> [--no-opt]\n"
        << "                                                  Inspect bytecode without executing\n"
        << "  tavs exec <file.tbc> [--trace] [--gc-stress]    Load, verify, and execute a .tbc file\n"
        << "  tavs debug <file.tavs> [--opt]                  Start interactive source/bytecode debugger\n"
        << "  tavs demo [--disasm] [--trace]                  Run the hand-constructed 2 + 3 * 4 demo\n"
        << "  tavs --help                                     Show this help message\n";
}

int cmd_demo(int argc, char** argv, int start_index) {
    bool show_disasm = false;
    bool show_trace = false;

    for (int i = start_index; i < argc; ++i) {
        const std::string_view arg(argv[i]);
        if (arg == "--disasm") {
            show_disasm = true;
        } else if (arg == "--trace") {
            show_trace = true;
        } else {
            std::cerr << "error: unknown option '" << arg << "' for demo\n";
            print_usage(std::cerr);
            return 2;
        }
    }

    const tavs::Chunk chunk = build_demo_chunk();
    if (show_disasm) {
        std::cout << tavs::disassemble(chunk, "demo: 2 + 3 * 4");
    }

    tavs::VM vm;
    const tavs::Status status = vm.run(chunk, std::cout, show_trace ? &std::cerr : nullptr);
    if (!status.ok()) {
        std::cerr << tavs::format_diagnostic(*status.error) << '\n';
        return 1;
    }
    return 0;
}

int cmd_check(int argc, char** argv) {
    if (argc != 3) {
        std::cerr << "error: 'check' expects exactly one source file path\n";
        print_usage(std::cerr);
        return 2;
    }

    const std::string path(argv[2]);
    std::string io_error;
    const auto source = read_source_file(path, io_error);
    if (!source.has_value()) {
        std::cerr << "error: " << io_error << '\n';
        return 1;
    }

    const tavs::CompileResult compiled = tavs::compile_file(path, tavs::CompileOptions{});
    if (!compiled.ok()) {
        print_diagnostics(compiled.errors, compiled.error, *source);
        return 1;
    }

    const auto& entry_fn = compiled.module->functions[compiled.module->entry_function];
    std::cout << "OK (" << compiled.module->functions.size() - 1
              << " function(s), " << entry_fn.local_types.size()
              << " entry local slot(s))\n";
    return 0;
}

int cmd_run(int argc, char** argv) {
    std::string path;
    bool show_trace = false;
    tavs::CompileOptions compile_opts;
    tavs::VmOptions vm_opts;

    for (int i = 2; i < argc; ++i) {
        const std::string_view arg(argv[i]);
        if (arg == "--trace") {
            show_trace = true;
        } else if (arg == "--no-opt") {
            compile_opts.optimize = false;
        } else if (arg == "--gc-stress") {
            vm_opts.gc_stress_mode = true;
        } else if (!arg.empty() && arg[0] == '-') {
            std::cerr << "error: unknown option '" << arg << "' for run\n";
            print_usage(std::cerr);
            return 2;
        } else if (path.empty()) {
            path = std::string(arg);
        } else {
            std::cerr << "error: unexpected extra argument '" << arg << "'\n";
            print_usage(std::cerr);
            return 2;
        }
    }

    if (path.empty()) {
        std::cerr << "error: 'run' requires a source file path\n";
        print_usage(std::cerr);
        return 2;
    }

    std::string io_error;
    const auto source = read_source_file(path, io_error);
    if (!source.has_value()) {
        std::cerr << "error: " << io_error << '\n';
        return 1;
    }

    const tavs::CompileResult compiled = tavs::compile_file(path, compile_opts);
    if (!compiled.ok()) {
        print_diagnostics(compiled.errors, compiled.error, *source);
        return 1;
    }

    const tavs::Status verified = tavs::verify_module(*compiled.module);
    if (!verified.ok()) {
        std::cerr << tavs::format_diagnostic(*verified.error, *source) << '\n';
        return 1;
    }

    tavs::VM vm;
    const tavs::Status status = vm.run(
        *compiled.module,
        std::cout,
        show_trace ? &std::cerr : nullptr,
        vm_opts);
    if (!status.ok()) {
        std::cerr << tavs::format_diagnostic(*status.error, *source) << '\n';
        return 1;
    }
    return 0;
}

int cmd_compile(int argc, char** argv) {
    std::string input_path;
    std::string output_path;
    bool include_debug = true;
    tavs::CompileOptions compile_opts;

    for (int i = 2; i < argc; ++i) {
        const std::string_view arg(argv[i]);
        if (arg == "-o") {
            if (i + 1 >= argc) {
                std::cerr << "error: '-o' requires an output file path\n";
                return 2;
            }
            output_path = argv[++i];
        } else if (arg == "--strip-debug") {
            include_debug = false;
        } else if (arg == "--no-opt") {
            compile_opts.optimize = false;
        } else if (!arg.empty() && arg[0] == '-') {
            std::cerr << "error: unknown option '" << arg << "' for compile\n";
            print_usage(std::cerr);
            return 2;
        } else if (input_path.empty()) {
            input_path = std::string(arg);
        } else {
            std::cerr << "error: unexpected extra argument '" << arg << "'\n";
            print_usage(std::cerr);
            return 2;
        }
    }

    if (input_path.empty()) {
        std::cerr << "error: 'compile' requires an input .tavs file path\n";
        print_usage(std::cerr);
        return 2;
    }
    if (output_path.empty()) {
        std::filesystem::path out(input_path);
        out.replace_extension(".tbc");
        output_path = out.string();
    }

    std::string io_error;
    const auto source = read_source_file(input_path, io_error);
    if (!source.has_value()) {
        std::cerr << "error: " << io_error << '\n';
        return 1;
    }

    const tavs::CompileResult compiled = tavs::compile_file(input_path, compile_opts);
    if (!compiled.ok()) {
        print_diagnostics(compiled.errors, compiled.error, *source);
        return 1;
    }

    const tavs::Status verified = tavs::verify_module(*compiled.module);
    if (!verified.ok()) {
        std::cerr << tavs::format_diagnostic(*verified.error, *source) << '\n';
        return 1;
    }

    const tavs::SerializeResult encoded =
        tavs::serialize_module(*compiled.module, tavs::SerializeOptions{include_debug});
    if (!encoded.ok()) {
        std::cerr << tavs::format_diagnostic(*encoded.error) << '\n';
        return 1;
    }

    const tavs::Status written = tavs::write_binary_file(output_path, *encoded.bytes);
    if (!written.ok()) {
        std::cerr << tavs::format_diagnostic(*written.error) << '\n';
        return 1;
    }

    return 0;
}

int cmd_exec(int argc, char** argv) {
    std::string path;
    bool show_trace = false;
    tavs::VmOptions vm_opts;

    for (int i = 2; i < argc; ++i) {
        const std::string_view arg(argv[i]);
        if (arg == "--trace") {
            show_trace = true;
        } else if (arg == "--gc-stress") {
            vm_opts.gc_stress_mode = true;
        } else if (!arg.empty() && arg[0] == '-') {
            std::cerr << "error: unknown option '" << arg << "' for exec\n";
            print_usage(std::cerr);
            return 2;
        } else if (path.empty()) {
            path = std::string(arg);
        } else {
            std::cerr << "error: unexpected extra argument '" << arg << "'\n";
            print_usage(std::cerr);
            return 2;
        }
    }

    if (path.empty()) {
        std::cerr << "error: 'exec' requires a .tbc file path\n";
        print_usage(std::cerr);
        return 2;
    }

    std::string io_error;
    const auto bytes = tavs::read_binary_file(path, io_error);
    if (!bytes.has_value()) {
        std::cerr << "error: " << io_error << '\n';
        return 1;
    }

    const tavs::DeserializeResult decoded = tavs::deserialize_module(*bytes);
    if (!decoded.ok()) {
        std::cerr << tavs::format_diagnostic(*decoded.error) << '\n';
        return 1;
    }

    const tavs::Status verified = tavs::verify_module(*decoded.module);
    if (!verified.ok()) {
        std::cerr << tavs::format_diagnostic(*verified.error) << '\n';
        return 1;
    }

    tavs::VM vm;
    const tavs::Status status = vm.run(
        *decoded.module,
        std::cout,
        show_trace ? &std::cerr : nullptr,
        vm_opts);
    if (!status.ok()) {
        std::cerr << tavs::format_diagnostic(*status.error) << '\n';
        return 1;
    }
    return 0;
}

int cmd_disassemble(int argc, char** argv) {
    std::string path;
    tavs::CompileOptions compile_opts;

    for (int i = 2; i < argc; ++i) {
        const std::string_view arg(argv[i]);
        if (arg == "--no-opt") {
            compile_opts.optimize = false;
        } else if (!arg.empty() && arg[0] == '-') {
            std::cerr << "error: unknown option '" << arg << "' for disassemble\n";
            print_usage(std::cerr);
            return 2;
        } else if (path.empty()) {
            path = std::string(arg);
        } else {
            std::cerr << "error: unexpected extra argument '" << arg << "'\n";
            print_usage(std::cerr);
            return 2;
        }
    }

    if (path.empty()) {
        std::cerr << "error: 'disassemble' expects a file path\n";
        print_usage(std::cerr);
        return 2;
    }

    if (has_tbc_extension(path)) {
        std::string io_error;
        const auto bytes = tavs::read_binary_file(path, io_error);
        if (!bytes.has_value()) {
            std::cerr << "error: " << io_error << '\n';
            return 1;
        }
        const tavs::DeserializeResult decoded = tavs::deserialize_module(*bytes);
        if (!decoded.ok()) {
            std::cerr << tavs::format_diagnostic(*decoded.error) << '\n';
            return 1;
        }
        std::cout << tavs::disassemble(*decoded.module);
        return 0;
    }

    std::string io_error;
    const auto source = read_source_file(path, io_error);
    if (!source.has_value()) {
        std::cerr << "error: " << io_error << '\n';
        return 1;
    }

    const tavs::CompileResult compiled = tavs::compile_file(path, compile_opts);
    if (!compiled.ok()) {
        print_diagnostics(compiled.errors, compiled.error, *source);
        return 1;
    }

    std::cout << tavs::disassemble(*compiled.module);
    return 0;
}

int cmd_debug(int argc, char** argv) {
    std::string path;
    tavs::CompileOptions compile_opts;
    compile_opts.optimize = false; // Unoptimized by default for exact line stepping

    for (int i = 2; i < argc; ++i) {
        const std::string_view arg(argv[i]);
        if (arg == "--opt") {
            compile_opts.optimize = true;
        } else if (!arg.empty() && arg[0] == '-') {
            std::cerr << "error: unknown option '" << arg << "' for debug\n";
            print_usage(std::cerr);
            return 2;
        } else if (path.empty()) {
            path = std::string(arg);
        } else {
            std::cerr << "error: unexpected extra argument '" << arg << "'\n";
            print_usage(std::cerr);
            return 2;
        }
    }

    if (path.empty()) {
        std::cerr << "error: 'debug' requires a .tavs file path\n";
        print_usage(std::cerr);
        return 2;
    }

    std::string io_error;
    const auto source = read_source_file(path, io_error);
    if (!source.has_value()) {
        std::cerr << "error: " << io_error << '\n';
        return 1;
    }

    const tavs::CompileResult compiled = tavs::compile_file(path, compile_opts);
    if (!compiled.ok()) {
        print_diagnostics(compiled.errors, compiled.error, *source);
        return 1;
    }

    const tavs::Status verified = tavs::verify_module(*compiled.module);
    if (!verified.ok()) {
        std::cerr << tavs::format_diagnostic(*verified.error, *source) << '\n';
        return 1;
    }

    tavs::Debugger dbg(*compiled.module, &(*source));
    const tavs::Status status = dbg.run_session(std::cin, std::cout, std::cout);
    if (!status.ok()) {
        std::cerr << tavs::format_diagnostic(*status.error, *source) << '\n';
        return 1;
    }
    return 0;
}

} // namespace

int main(int argc, char** argv) {
    if (argc <= 1) {
        print_usage(std::cout);
        return 0;
    }

    const std::string_view cmd(argv[1]);
    if (cmd == "--help" || cmd == "-h" || cmd == "help") {
        print_usage(std::cout);
        return 0;
    }
    if (cmd == "run") {
        return cmd_run(argc, argv);
    }
    if (cmd == "check") {
        return cmd_check(argc, argv);
    }
    if (cmd == "compile") {
        return cmd_compile(argc, argv);
    }
    if (cmd == "exec") {
        return cmd_exec(argc, argv);
    }
    if (cmd == "disassemble" || cmd == "disasm") {
        return cmd_disassemble(argc, argv);
    }
    if (cmd == "debug") {
        return cmd_debug(argc, argv);
    }
    if (cmd == "demo") {
        return cmd_demo(argc, argv, 2);
    }

    std::cerr << "error: unknown command '" << cmd << "'\n";
    print_usage(std::cerr);
    return 2;
}
