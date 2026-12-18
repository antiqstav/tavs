#ifndef TAVS_C_H
#define TAVS_C_H

#include <stddef.h>
#include <stdint.h>

#if defined(_WIN32)
#  if defined(TAVS_C_BUILD_DLL)
#    define TAVS_API __declspec(dllexport)
#  elif defined(TAVS_C_STATIC)
#    define TAVS_API
#  else
#    define TAVS_API __declspec(dllimport)
#  endif
#else
#  if defined(TAVS_C_BUILD_DLL)
#    define TAVS_API __attribute__((visibility("default")))
#  else
#    define TAVS_API
#  endif
#endif

#ifdef __cplusplus
extern "C" {
#endif

#define TAVS_ABI_VERSION_MAJOR 1u
#define TAVS_ABI_VERSION_MINOR 0u
#define TAVS_DEC_SCALE 10000
#define TAVS_ROUNDING_HALF_EVEN 1u

typedef struct tavs_runtime tavs_runtime;
typedef struct tavs_module tavs_module;

typedef enum tavs_status {
    TAVS_OK = 0,
    TAVS_ERR_INVALID_ARGUMENT = 1,
    TAVS_ERR_IO = 2,
    TAVS_ERR_COMPILE = 3,
    TAVS_ERR_BYTECODE = 4,
    TAVS_ERR_NOT_FOUND = 5,
    TAVS_ERR_TYPE_MISMATCH = 6,
    TAVS_ERR_RUNTIME = 7,
    TAVS_ERR_NATIVE_UNSUPPORTED = 8,
    TAVS_ERR_INTERNAL = 9
} tavs_status;

typedef enum tavs_exec_mode {
    TAVS_EXEC_VM = 0,
    TAVS_EXEC_NATIVE = 1,
    TAVS_EXEC_AUTO = 2
} tavs_exec_mode;

typedef enum tavs_value_kind {
    TAVS_VAL_UNIT = 0,
    TAVS_VAL_INT = 1,
    TAVS_VAL_BOOL = 2,
    TAVS_VAL_DEC = 3,      /* Fixed-point decimal: scaled int64_t = value * 10000 */
    TAVS_VAL_F64 = 4,      /* IEEE-754 64-bit binary floating-point */
    TAVS_VAL_VIEW_INT = 5, /* Borrowed immutable contiguous const int64_t* (8-byte aligned) */
    TAVS_VAL_VIEW_DEC = 6, /* Borrowed immutable contiguous const int64_t* (scale 4, 8-byte aligned) */
    TAVS_VAL_VIEW_F64 = 7  /* Borrowed immutable contiguous const double* (8-byte aligned) */
} tavs_value_kind;

typedef struct tavs_view {
    const void* data;
    size_t length;
} tavs_view;

typedef struct tavs_value {
    uint32_t kind;     /* tavs_value_kind */
    uint32_t reserved; /* must be 0 */
    union {
        int64_t i64;
        uint8_t b;
        int64_t dec_raw;
        double f64;
        tavs_view view;
    } as;
} tavs_value;

typedef struct tavs_profile {
    uint64_t instructions_executed;
    uint64_t vm_heap_allocations;
    uint64_t vm_heap_bytes_allocated;
    uint64_t vm_peak_live_bytes;
    uint64_t gc_collections;
    double gc_total_pause_ms;
    double gc_max_pause_ms;
    uint64_t borrowed_views_bound;
    uint32_t executed_native; /* 1 if executed via x86-64 native JIT, 0 if bytecode VM */
    uint32_t reserved;
} tavs_profile;

typedef struct tavs_module_info {
    uint32_t dec_scale;
    uint32_t rounding_mode;
    uint32_t function_count;
    uint32_t export_count;
    uint32_t dependency_count;
    uint32_t native_functions_compiled;
    uint64_t native_code_bytes;
    char compiler_version[32];
} tavs_module_info;

typedef struct tavs_export_info {
    const char* name;     /* Valid for the lifetime of tavs_module */
    uint32_t return_kind; /* tavs_value_kind */
    uint32_t param_count;
    uint32_t is_noalloc;  /* 1 if marked @noalloc, else 0 */
    uint32_t has_native;  /* 1 if compiled by native JIT backend, else 0 */
} tavs_export_info;

/* ABI version and host capability queries */
TAVS_API void tavs_abi_version(uint32_t* major_out, uint32_t* minor_out);
TAVS_API int32_t tavs_native_supported(void);

/* Runtime lifecycle, limits, diagnostics, and profiling */
TAVS_API tavs_runtime* tavs_runtime_create(void);
TAVS_API void tavs_runtime_destroy(tavs_runtime* rt);
TAVS_API tavs_status tavs_runtime_set_limits(tavs_runtime* rt,
                                             uint64_t max_instructions,
                                             uint32_t max_frame_depth);
TAVS_API const char* tavs_runtime_last_error(const tavs_runtime* rt);
TAVS_API tavs_status tavs_runtime_last_profile(const tavs_runtime* rt,
                                               tavs_profile* out_profile);

/* Module compilation, serialization (.tbc v3.0), native JIT, and metadata */
TAVS_API tavs_status tavs_module_compile_source(tavs_runtime* rt,
                                                const char* source_name,
                                                const char* source_utf8,
                                                size_t source_len,
                                                int32_t optimize,
                                                tavs_module** out_mod);
TAVS_API tavs_status tavs_module_compile_file(tavs_runtime* rt,
                                              const char* file_path,
                                              int32_t optimize,
                                              tavs_module** out_mod);
TAVS_API tavs_status tavs_module_load_tbc_file(tavs_runtime* rt,
                                               const char* tbc_path,
                                               tavs_module** out_mod);
TAVS_API tavs_status tavs_module_load_tbc_bytes(tavs_runtime* rt,
                                                const uint8_t* data,
                                                size_t len,
                                                tavs_module** out_mod);
TAVS_API tavs_status tavs_module_save_tbc_file(tavs_runtime* rt,
                                               const tavs_module* mod,
                                               const char* tbc_path,
                                               int32_t include_debug);
TAVS_API tavs_status tavs_module_compile_native(tavs_runtime* rt,
                                                tavs_module* mod);
TAVS_API tavs_status tavs_module_get_info(const tavs_module* mod,
                                          tavs_module_info* out_info);
TAVS_API tavs_status tavs_module_get_export(const tavs_module* mod,
                                            uint32_t export_index,
                                            tavs_export_info* out_info);
TAVS_API void tavs_module_destroy(tavs_module* mod);

/* Direct exported function invocation with zero-copy borrowed views */
TAVS_API tavs_status tavs_call(tavs_runtime* rt,
                               const tavs_module* mod,
                               const char* export_name,
                               const tavs_value* args,
                               size_t arg_count,
                               tavs_exec_mode mode,
                               tavs_value* out_result);

/* Deterministic locale-independent decimal helpers (scale 4) */
TAVS_API tavs_status tavs_dec_parse(const char* text, int64_t* out_raw);
TAVS_API tavs_status tavs_dec_format(int64_t raw, char* buf, size_t buf_len);

#ifdef __cplusplus
} /* extern "C" */
#endif

#endif /* TAVS_C_H */
