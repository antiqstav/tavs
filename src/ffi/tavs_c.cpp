#include "tavs_c.h"

#include "bytecode/module.hpp"
#include "bytecode/serializer.hpp"
#include "bytecode/verifier.hpp"
#include "common/diagnostic.hpp"
#include "common/source.hpp"
#include "frontend/compiler.hpp"
#include "native/jit_x64.hpp"
#include "vm/decimal_math.hpp"
#include "vm/vm.hpp"

#include <cstring>
#include <exception>
#include <sstream>
#include <string>
#include <unordered_map>
#include <vector>

struct tavs_runtime {
    tavs::VM vm;
    tavs::VmOptions options{};
    std::string last_error;
    tavs_profile last_profile{};

    // Reusable call scratch buffers to avoid per-call C++ heap churn in hot loops
    std::vector<tavs::Value> call_args;
    std::vector<tavs::BorrowedViewDescriptor> call_views;
    std::ostringstream null_out;
};

struct tavs_module {
    tavs::Module module;
    tavs::NativeEngine native;
    bool native_compiled = false;
    std::unordered_map<std::string, std::uint16_t> exports_by_name;
    std::vector<std::uint16_t> export_indices;
};

namespace {

tavs_status set_error(tavs_runtime* rt, tavs_status code, std::string msg) noexcept {
    if (rt != nullptr) {
        try {
            rt->last_error = std::move(msg);
        } catch (...) {
        }
    }
    return code;
}

void clear_error(tavs_runtime* rt) noexcept {
    if (rt != nullptr) {
        rt->last_error.clear();
    }
}

uint32_t type_to_c_kind(tavs::Type t) noexcept {
    if (t.is_unit()) return TAVS_VAL_UNIT;
    if (t.is_int()) return TAVS_VAL_INT;
    if (t.is_bool()) return TAVS_VAL_BOOL;
    if (t.is_dec()) return TAVS_VAL_DEC;
    if (t.is_f64()) return TAVS_VAL_F64;
    if (t.is_view()) {
        if (t.base == tavs::BaseType::Int) return TAVS_VAL_VIEW_INT;
        if (t.base == tavs::BaseType::Dec) return TAVS_VAL_VIEW_DEC;
        if (t.base == tavs::BaseType::F64) return TAVS_VAL_VIEW_F64;
    }
    return TAVS_VAL_UNIT;
}

std::string format_compile_errors(const tavs::CompileResult& res,
                                  const tavs::SourceFile* src) {
    std::ostringstream oss;
    if (!res.errors.empty()) {
        for (std::size_t i = 0; i < res.errors.size(); ++i) {
            if (i > 0) oss << '\n';
            oss << (src ? tavs::format_diagnostic(res.errors[i], *src)
                        : tavs::format_diagnostic(res.errors[i]));
        }
    } else if (res.error.has_value()) {
        oss << (src ? tavs::format_diagnostic(*res.error, *src)
                    : tavs::format_diagnostic(*res.error));
    } else {
        oss << "compilation failed";
    }
    return oss.str();
}

tavs_status finalize_module(tavs_runtime* rt,
                            tavs::Module mod,
                            const tavs::SourceFile* src,
                            tavs_module** out_mod) {
    const tavs::Status v = tavs::verify_module(mod);
    if (!v.ok()) {
        return set_error(
            rt,
            TAVS_ERR_BYTECODE,
            src ? tavs::format_diagnostic(*v.error, *src)
                : tavs::format_diagnostic(*v.error));
    }

    auto* handle = new tavs_module{};
    handle->module = std::move(mod);
    for (std::size_t i = 0; i < handle->module.functions.size(); ++i) {
        const auto& fn = handle->module.functions[i];
        if (fn.is_exported) {
            handle->exports_by_name[fn.name] = static_cast<std::uint16_t>(i);
            handle->export_indices.push_back(static_cast<std::uint16_t>(i));
        }
    }
    *out_mod = handle;
    return TAVS_OK;
}

void copy_profile(const tavs::VmProfile& src, bool native, tavs_profile& dst) noexcept {
    dst.instructions_executed = src.instructions_executed;
    dst.vm_heap_allocations = src.vm_heap_allocations;
    dst.vm_heap_bytes_allocated = src.vm_heap_bytes_allocated;
    dst.vm_peak_live_bytes = static_cast<uint64_t>(src.vm_peak_live_bytes);
    dst.gc_collections = src.gc_collections;
    dst.gc_total_pause_ms = src.gc_total_pause_ms;
    dst.gc_max_pause_ms = src.gc_max_pause_ms;
    dst.borrowed_views_bound = static_cast<uint64_t>(src.borrowed_views_bound);
    dst.executed_native = native ? 1u : 0u;
    dst.reserved = 0u;
}

} // namespace

extern "C" {

void tavs_abi_version(uint32_t* major_out, uint32_t* minor_out) {
    if (major_out != nullptr) *major_out = TAVS_ABI_VERSION_MAJOR;
    if (minor_out != nullptr) *minor_out = TAVS_ABI_VERSION_MINOR;
}

int32_t tavs_native_supported(void) {
    return tavs::NativeEngine::is_supported() ? 1 : 0;
}

tavs_runtime* tavs_runtime_create(void) {
    try {
        return new tavs_runtime{};
    } catch (...) {
        return nullptr;
    }
}

void tavs_runtime_destroy(tavs_runtime* rt) {
    delete rt;
}

tavs_status tavs_runtime_set_limits(tavs_runtime* rt,
                                    uint64_t max_instructions,
                                    uint32_t max_frame_depth) {
    if (rt == nullptr) return TAVS_ERR_INVALID_ARGUMENT;
    clear_error(rt);
    if (max_instructions == 0) {
        rt->options.max_instructions = std::nullopt;
    } else {
        rt->options.max_instructions = max_instructions;
    }
    rt->options.max_frame_depth = (max_frame_depth == 0) ? 1024u : max_frame_depth;
    return TAVS_OK;
}

const char* tavs_runtime_last_error(const tavs_runtime* rt) {
    if (rt == nullptr) return "null runtime handle";
    return rt->last_error.c_str();
}

tavs_status tavs_runtime_last_profile(const tavs_runtime* rt, tavs_profile* out_profile) {
    if (rt == nullptr || out_profile == nullptr) return TAVS_ERR_INVALID_ARGUMENT;
    *out_profile = rt->last_profile;
    return TAVS_OK;
}

tavs_status tavs_module_compile_source(tavs_runtime* rt,
                                       const char* source_name,
                                       const char* source_utf8,
                                       size_t source_len,
                                       int32_t optimize,
                                       tavs_module** out_mod) {
    if (rt == nullptr || source_utf8 == nullptr || out_mod == nullptr) {
        return set_error(rt, TAVS_ERR_INVALID_ARGUMENT, "invalid null argument");
    }
    *out_mod = nullptr;
    clear_error(rt);
    try {
        const std::string name = (source_name != nullptr && source_name[0] != '\0')
                                     ? std::string(source_name)
                                     : std::string("<memory>");
        const tavs::SourceFile sf(name, std::string(source_utf8, source_len));
        tavs::CompileOptions opts;
        opts.optimize = (optimize != 0);
        tavs::CompileResult compiled = tavs::compile_source(sf, opts);
        if (!compiled.ok()) {
            return set_error(rt, TAVS_ERR_COMPILE, format_compile_errors(compiled, &sf));
        }
        return finalize_module(rt, std::move(*compiled.module), &sf, out_mod);
    } catch (const std::exception& ex) {
        return set_error(rt, TAVS_ERR_INTERNAL, ex.what());
    } catch (...) {
        return set_error(rt, TAVS_ERR_INTERNAL, "unknown C++ exception in compile_source");
    }
}

tavs_status tavs_module_compile_file(tavs_runtime* rt,
                                     const char* file_path,
                                     int32_t optimize,
                                     tavs_module** out_mod) {
    if (rt == nullptr || file_path == nullptr || out_mod == nullptr) {
        return set_error(rt, TAVS_ERR_INVALID_ARGUMENT, "invalid null argument");
    }
    *out_mod = nullptr;
    clear_error(rt);
    try {
        tavs::CompileOptions opts;
        opts.optimize = (optimize != 0);
        tavs::CompileResult compiled = tavs::compile_file(std::string(file_path), opts);
        if (!compiled.ok()) {
            return set_error(rt, TAVS_ERR_COMPILE, format_compile_errors(compiled, nullptr));
        }
        return finalize_module(rt, std::move(*compiled.module), nullptr, out_mod);
    } catch (const std::exception& ex) {
        return set_error(rt, TAVS_ERR_INTERNAL, ex.what());
    } catch (...) {
        return set_error(rt, TAVS_ERR_INTERNAL, "unknown C++ exception in compile_file");
    }
}

tavs_status tavs_module_load_tbc_file(tavs_runtime* rt,
                                      const char* tbc_path,
                                      tavs_module** out_mod) {
    if (rt == nullptr || tbc_path == nullptr || out_mod == nullptr) {
        return set_error(rt, TAVS_ERR_INVALID_ARGUMENT, "invalid null argument");
    }
    *out_mod = nullptr;
    clear_error(rt);
    try {
        std::string io_err;
        auto bytes = tavs::read_binary_file(std::string(tbc_path), io_err);
        if (!bytes.has_value()) {
            return set_error(rt, TAVS_ERR_IO, std::move(io_err));
        }
        auto decoded = tavs::deserialize_module(*bytes);
        if (!decoded.ok()) {
            return set_error(rt, TAVS_ERR_BYTECODE, tavs::format_diagnostic(*decoded.error));
        }
        return finalize_module(rt, std::move(*decoded.module), nullptr, out_mod);
    } catch (const std::exception& ex) {
        return set_error(rt, TAVS_ERR_INTERNAL, ex.what());
    } catch (...) {
        return set_error(rt, TAVS_ERR_INTERNAL, "unknown C++ exception in load_tbc_file");
    }
}

tavs_status tavs_module_load_tbc_bytes(tavs_runtime* rt,
                                       const uint8_t* data,
                                       size_t len,
                                       tavs_module** out_mod) {
    if (rt == nullptr || (data == nullptr && len > 0) || out_mod == nullptr) {
        return set_error(rt, TAVS_ERR_INVALID_ARGUMENT, "invalid null argument");
    }
    *out_mod = nullptr;
    clear_error(rt);
    try {
        std::vector<std::uint8_t> bytes;
        if (len > 0) {
            bytes.assign(data, data + len);
        }
        auto decoded = tavs::deserialize_module(bytes);
        if (!decoded.ok()) {
            return set_error(rt, TAVS_ERR_BYTECODE, tavs::format_diagnostic(*decoded.error));
        }
        return finalize_module(rt, std::move(*decoded.module), nullptr, out_mod);
    } catch (const std::exception& ex) {
        return set_error(rt, TAVS_ERR_INTERNAL, ex.what());
    } catch (...) {
        return set_error(rt, TAVS_ERR_INTERNAL, "unknown C++ exception in load_tbc_bytes");
    }
}

tavs_status tavs_module_save_tbc_file(tavs_runtime* rt,
                                      const tavs_module* mod,
                                      const char* tbc_path,
                                      int32_t include_debug) {
    if (rt == nullptr || mod == nullptr || tbc_path == nullptr) {
        return set_error(rt, TAVS_ERR_INVALID_ARGUMENT, "invalid null argument");
    }
    clear_error(rt);
    try {
        const auto encoded =
            tavs::serialize_module(mod->module, tavs::SerializeOptions{include_debug != 0});
        if (!encoded.ok()) {
            return set_error(rt, TAVS_ERR_BYTECODE, tavs::format_diagnostic(*encoded.error));
        }
        const tavs::Status s = tavs::write_binary_file(std::string(tbc_path), *encoded.bytes);
        if (!s.ok()) {
            return set_error(rt, TAVS_ERR_IO, tavs::format_diagnostic(*s.error));
        }
        return TAVS_OK;
    } catch (const std::exception& ex) {
        return set_error(rt, TAVS_ERR_INTERNAL, ex.what());
    } catch (...) {
        return set_error(rt, TAVS_ERR_INTERNAL, "unknown C++ exception in save_tbc_file");
    }
}

tavs_status tavs_module_compile_native(tavs_runtime* rt, tavs_module* mod) {
    if (rt == nullptr || mod == nullptr) {
        return set_error(rt, TAVS_ERR_INVALID_ARGUMENT, "invalid null argument");
    }
    clear_error(rt);
    try {
        if (!tavs::NativeEngine::is_supported()) {
            return set_error(
                rt,
                TAVS_ERR_NATIVE_UNSUPPORTED,
                "native x86-64 JIT backend is not supported on this host architecture");
        }
        const tavs::Status s = mod->native.compile_module(mod->module);
        if (!s.ok()) {
            return set_error(rt, TAVS_ERR_RUNTIME, tavs::format_diagnostic(*s.error));
        }
        mod->native_compiled = true;
        return TAVS_OK;
    } catch (const std::exception& ex) {
        return set_error(rt, TAVS_ERR_INTERNAL, ex.what());
    } catch (...) {
        return set_error(rt, TAVS_ERR_INTERNAL, "unknown C++ exception in compile_native");
    }
}

tavs_status tavs_module_get_info(const tavs_module* mod, tavs_module_info* out_info) {
    if (mod == nullptr || out_info == nullptr) return TAVS_ERR_INVALID_ARGUMENT;
    std::memset(out_info, 0, sizeof(*out_info));
    out_info->dec_scale = mod->module.metadata.dec_scale;
    out_info->rounding_mode = static_cast<uint32_t>(mod->module.metadata.rounding_mode);
    out_info->function_count = static_cast<uint32_t>(mod->module.functions.size());
    out_info->export_count = static_cast<uint32_t>(mod->export_indices.size());
    out_info->dependency_count = static_cast<uint32_t>(mod->module.metadata.dependencies.size());
    out_info->native_functions_compiled =
        static_cast<uint32_t>(mod->native.stats().functions_compiled);
    out_info->native_code_bytes =
        static_cast<uint64_t>(mod->native.stats().total_machine_code_bytes);
    const std::string& ver = mod->module.metadata.compiler_version;
    const std::size_t n = std::min(ver.size(), sizeof(out_info->compiler_version) - 1);
    std::memcpy(out_info->compiler_version, ver.data(), n);
    out_info->compiler_version[n] = '\0';
    return TAVS_OK;
}

tavs_status tavs_module_get_export(const tavs_module* mod,
                                   uint32_t export_index,
                                   tavs_export_info* out_info) {
    if (mod == nullptr || out_info == nullptr || export_index >= mod->export_indices.size()) {
        return TAVS_ERR_INVALID_ARGUMENT;
    }
    const std::uint16_t fn_idx = mod->export_indices[export_index];
    const tavs::Function& fn = mod->module.functions[fn_idx];
    out_info->name = fn.name.c_str();
    out_info->return_kind = type_to_c_kind(fn.return_type);
    out_info->param_count = static_cast<uint32_t>(fn.param_types.size());
    out_info->is_noalloc = fn.is_noalloc ? 1u : 0u;
    out_info->has_native = (mod->native_compiled && mod->native.has_function(fn_idx)) ? 1u : 0u;
    return TAVS_OK;
}

void tavs_module_destroy(tavs_module* mod) {
    delete mod;
}

tavs_status tavs_call(tavs_runtime* rt,
                      const tavs_module* mod,
                      const char* export_name,
                      const tavs_value* args,
                      size_t arg_count,
                      tavs_exec_mode mode,
                      tavs_value* out_result) {
    if (rt == nullptr || mod == nullptr || export_name == nullptr ||
        (args == nullptr && arg_count > 0)) {
        return set_error(rt, TAVS_ERR_INVALID_ARGUMENT, "invalid null argument to tavs_call");
    }
    clear_error(rt);

    try {
        const auto found = mod->exports_by_name.find(std::string(export_name));
        if (found == mod->exports_by_name.end()) {
            return set_error(
                rt,
                TAVS_ERR_NOT_FOUND,
                "exported function '" + std::string(export_name) + "' not found in module");
        }

        const std::uint16_t fn_idx = found->second;
        const tavs::Function& fn = mod->module.functions[fn_idx];

        if (arg_count != fn.param_types.size()) {
            return set_error(
                rt,
                TAVS_ERR_TYPE_MISMATCH,
                "function '" + fn.name + "' expects " + std::to_string(fn.param_types.size()) +
                    " argument(s), got " + std::to_string(arg_count));
        }

        rt->call_args.clear();
        rt->call_views.clear();
        rt->call_args.reserve(arg_count);

        for (size_t i = 0; i < arg_count; ++i) {
            const tavs_value& v = args[i];
            const tavs::Type expected = fn.param_types[i];
            if (v.reserved != 0u) {
                return set_error(rt, TAVS_ERR_INVALID_ARGUMENT, "non-zero reserved field in tavs_value");
            }
            const uint32_t exp_kind = type_to_c_kind(expected);
            if (v.kind != exp_kind) {
                return set_error(
                    rt,
                    TAVS_ERR_TYPE_MISMATCH,
                    "argument " + std::to_string(i + 1) + " of '" + fn.name +
                        "' does not match declared parameter type " + tavs::type_name(expected));
            }

            switch (v.kind) {
                case TAVS_VAL_INT:
                    rt->call_args.push_back(tavs::Value::from_int(v.as.i64));
                    break;
                case TAVS_VAL_BOOL:
                    if (v.as.b > 1u) {
                        return set_error(rt, TAVS_ERR_INVALID_ARGUMENT, "bool argument must be 0 or 1");
                    }
                    rt->call_args.push_back(tavs::Value::from_bool(v.as.b != 0u));
                    break;
                case TAVS_VAL_DEC:
                    rt->call_args.push_back(tavs::Value::from_dec(v.as.dec_raw));
                    break;
                case TAVS_VAL_F64:
                    rt->call_args.push_back(tavs::Value::from_f64(v.as.f64));
                    break;
                case TAVS_VAL_VIEW_INT:
                case TAVS_VAL_VIEW_DEC:
                case TAVS_VAL_VIEW_F64: {
                    const tavs_view& vw = v.as.view;
                    if (vw.length > 0) {
                        if (vw.data == nullptr) {
                            return set_error(
                                rt,
                                TAVS_ERR_INVALID_ARGUMENT,
                                "borrowed view argument has null data pointer with non-zero length");
                        }
                        if ((reinterpret_cast<std::uintptr_t>(vw.data) & 7u) != 0u) {
                            return set_error(
                                rt,
                                TAVS_ERR_INVALID_ARGUMENT,
                                "borrowed view data pointer must be 8-byte aligned");
                        }
                    }
                    tavs::ValueKind vk = tavs::ValueKind::ViewInt;
                    if (v.kind == TAVS_VAL_VIEW_DEC) vk = tavs::ValueKind::ViewDec;
                    else if (v.kind == TAVS_VAL_VIEW_F64) vk = tavs::ValueKind::ViewF64;

                    const auto desc_idx = static_cast<std::uint32_t>(rt->call_views.size());
                    rt->call_views.push_back(tavs::BorrowedViewDescriptor{
                        vk, vw.data, vw.length, 0, true});
                    rt->call_args.push_back(tavs::Value::from_view(tavs::ViewHandle{vk, desc_idx, 0}));
                    break;
                }
                default:
                    return set_error(rt, TAVS_ERR_TYPE_MISMATCH, "unsupported C ABI argument kind");
            }
        }

        const bool has_native = mod->native_compiled && mod->native.has_function(fn_idx);
        bool use_native = false;
        if (mode == TAVS_EXEC_NATIVE) {
            if (!has_native) {
                return set_error(
                    rt,
                    TAVS_ERR_NATIVE_UNSUPPORTED,
                    "function '" + fn.name +
                        "' is not native-compiled (call tavs_module_compile_native first or use VM/AUTO)");
            }
            use_native = true;
        } else if (mode == TAVS_EXEC_AUTO) {
            use_native = has_native;
        } else if (mode != TAVS_EXEC_VM) {
            return set_error(rt, TAVS_ERR_INVALID_ARGUMENT, "unknown execution mode");
        }

        tavs::HostCallResult res;
        if (use_native) {
            res = mod->native.call_function(
                mod->module, fn_idx, rt->call_args, rt->call_views, rt->options);
        } else {
            rt->null_out.str("");
            rt->null_out.clear();
            res = rt->vm.call_function(
                mod->module, fn_idx, rt->call_args, rt->call_views, rt->null_out, nullptr, rt->options);
        }

        copy_profile(res.profile, use_native, rt->last_profile);

        if (!res.status.ok()) {
            return set_error(rt, TAVS_ERR_RUNTIME, tavs::format_diagnostic(*res.status.error));
        }

        if (out_result != nullptr) {
            std::memset(out_result, 0, sizeof(*out_result));
            if (!res.return_value.has_value()) {
                out_result->kind = TAVS_VAL_UNIT;
            } else if (res.return_value->is_int()) {
                out_result->kind = TAVS_VAL_INT;
                out_result->as.i64 = res.return_value->as_int();
            } else if (res.return_value->is_bool()) {
                out_result->kind = TAVS_VAL_BOOL;
                out_result->as.b = res.return_value->as_bool() ? 1u : 0u;
            } else if (res.return_value->is_dec()) {
                out_result->kind = TAVS_VAL_DEC;
                out_result->as.dec_raw = res.return_value->as_dec_raw();
            } else if (res.return_value->is_f64()) {
                out_result->kind = TAVS_VAL_F64;
                out_result->as.f64 = res.return_value->as_f64();
            } else {
                return set_error(
                    rt,
                    TAVS_ERR_TYPE_MISMATCH,
                    "return value type cannot be represented across the scalar C ABI");
            }
        }

        return TAVS_OK;
    } catch (const std::exception& ex) {
        return set_error(rt, TAVS_ERR_INTERNAL, ex.what());
    } catch (...) {
        return set_error(rt, TAVS_ERR_INTERNAL, "unknown C++ exception in tavs_call");
    }
}

tavs_status tavs_dec_parse(const char* text, int64_t* out_raw) {
    if (text == nullptr || out_raw == nullptr) return TAVS_ERR_INVALID_ARGUMENT;
    std::string_view sv(text);
    bool negative = false;
    if (!sv.empty() && sv.front() == '-') {
        negative = true;
        sv.remove_prefix(1);
    }
    if (!sv.empty() && (sv.back() == 'd' || sv.back() == 'D')) {
        sv.remove_suffix(1);
    }
    const auto parsed = tavs::parse_dec_literal(sv, negative);
    if (!parsed.has_value()) return TAVS_ERR_INVALID_ARGUMENT;
    *out_raw = *parsed;
    return TAVS_OK;
}

tavs_status tavs_dec_format(int64_t raw, char* buf, size_t buf_len) {
    if (buf == nullptr || buf_len == 0) return TAVS_ERR_INVALID_ARGUMENT;
    try {
        const std::string formatted = tavs::format_dec(raw);
        if (formatted.size() + 1 > buf_len) return TAVS_ERR_INVALID_ARGUMENT;
        std::memcpy(buf, formatted.c_str(), formatted.size() + 1);
        return TAVS_OK;
    } catch (...) {
        return TAVS_ERR_INTERNAL;
    }
}

} // extern "C"
