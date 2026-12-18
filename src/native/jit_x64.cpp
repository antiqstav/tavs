#include "native/jit_x64.hpp"

#include "bytecode/opcode.hpp"
#include "bytecode/verifier.hpp"
#include "vm/decimal_math.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <deque>
#include <limits>
#include <optional>
#include <string>
#include <vector>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#ifdef CONST
#undef CONST
#endif
#elif defined(__x86_64__)
#include <sys/mman.h>
#include <unistd.h>
#endif

namespace tavs {

namespace {

#if defined(_M_X64) || defined(__x86_64__)
constexpr bool kPlatformX64 = true;
#else
constexpr bool kPlatformX64 = false;
#endif

enum class JitTrap : std::int32_t {
    None = 0,
    IntOverflow = 1,
    DivByZero = 2,
    DecOverflow = 3,
    DecInvalidScale = 4,
    FloatToIntRange = 5,
    FloatToDecRange = 6,
    ViewOutOfBounds = 7,
    StackOverflow = 8,
    BudgetExhausted = 9,
};

struct JitViewDesc {
    const void* data = nullptr;
    std::uint64_t length = 0;
};
static_assert(sizeof(JitViewDesc) == 16);
static_assert(offsetof(JitViewDesc, data) == 0);
static_assert(offsetof(JitViewDesc, length) == 8);

struct JitExecContext {
    const JitViewDesc* views = nullptr;
    void* const* fn_table = nullptr;
    std::int64_t ret_bits = 0;
    std::uint64_t budget_remaining = std::numeric_limits<std::uint64_t>::max();
    std::uint32_t frame_depth = 0;
    std::uint32_t max_frame_depth = 1024;
    std::uint32_t error_fn_index = 0;
    std::uint32_t error_bc_offset = 0;
};

using JitFnPtr = std::int32_t (*)(JitExecContext* ctx, const std::int64_t* args);

#if defined(_M_X64) || defined(__x86_64__)

// Exact C ABI helper callbacks reusing Tavs's checked portable 128-bit decimal
// and float conversion math so Native JIT and Bytecode VM agree bit-for-bit.
extern "C" {

std::int32_t tavs_jit_dec_mul(std::int64_t a, std::int64_t b, std::int64_t* out) noexcept {
    const MathResult r = dec_mul(a, b);
    if (!r.ok()) return static_cast<std::int32_t>(JitTrap::DecOverflow);
    *out = r.value;
    return 0;
}

std::int32_t tavs_jit_dec_div(std::int64_t a, std::int64_t b, std::int64_t* out) noexcept {
    const MathResult r = dec_div(a, b);
    if (!r.ok()) {
        return static_cast<std::int32_t>(
            r.error == MathError::DivisionByZero ? JitTrap::DivByZero : JitTrap::DecOverflow);
    }
    *out = r.value;
    return 0;
}

std::int32_t tavs_jit_dec_round(std::int64_t a, std::int64_t places, std::int64_t* out) noexcept {
    if (places < 0 || places > static_cast<std::int64_t>(kDecScaleDigits)) {
        return static_cast<std::int32_t>(JitTrap::DecInvalidScale);
    }
    const MathResult r = dec_round(a, places);
    if (!r.ok()) {
        return static_cast<std::int32_t>(JitTrap::DecOverflow);
    }
    *out = r.value;
    return 0;
}

std::int32_t tavs_jit_f64_to_dec(std::uint64_t f_bits, std::int64_t* out) noexcept {
    const MathResult r = f64_to_dec(std::bit_cast<double>(f_bits));
    if (!r.ok()) return static_cast<std::int32_t>(JitTrap::FloatToDecRange);
    *out = r.value;
    return 0;
}

std::int32_t tavs_jit_f64_to_int(std::uint64_t f_bits, std::int64_t* out) noexcept {
    const MathResult r = f64_to_int(std::bit_cast<double>(f_bits));
    if (!r.ok()) return static_cast<std::int32_t>(JitTrap::FloatToIntRange);
    *out = r.value;
    return 0;
}

} // extern "C"

constexpr std::uint8_t RAX = 0;
constexpr std::uint8_t RCX = 1;
constexpr std::uint8_t RDX = 2;
constexpr std::uint8_t RBX = 3;
constexpr std::uint8_t RSP = 4;
constexpr std::uint8_t RBP = 5;
constexpr std::uint8_t RSI = 6;
constexpr std::uint8_t RDI = 7;
constexpr std::uint8_t R8  = 8;
constexpr std::uint8_t R9  = 9;
constexpr std::uint8_t R10 = 10;
constexpr std::uint8_t R11 = 11;
constexpr std::uint8_t R12 = 12;
constexpr std::uint8_t R13 = 13;
constexpr std::uint8_t R14 = 14;
constexpr std::uint8_t R15 = 15;

constexpr std::uint8_t XMM0 = 0;
constexpr std::uint8_t XMM1 = 1;

#if defined(_WIN32)
constexpr std::uint8_t ARG0 = RCX;
constexpr std::uint8_t ARG1 = RDX;
constexpr std::uint8_t ARG2 = R8;
#else
constexpr std::uint8_t ARG0 = RDI;
constexpr std::uint8_t ARG1 = RSI;
constexpr std::uint8_t ARG2 = RDX;
#endif

constexpr std::uint8_t CC_O  = 0x0;
constexpr std::uint8_t CC_B  = 0x2; // carry / unsigned <
constexpr std::uint8_t CC_AE = 0x3; // unsigned >=
constexpr std::uint8_t CC_E  = 0x4;
constexpr std::uint8_t CC_NE = 0x5;
constexpr std::uint8_t CC_A  = 0x7; // unsigned >
constexpr std::uint8_t CC_NS = 0x9; // >= 0
constexpr std::uint8_t CC_P  = 0xA; // parity / NaN
constexpr std::uint8_t CC_NP = 0xB; // not parity / ordered
constexpr std::uint8_t CC_L  = 0xC; // signed <
constexpr std::uint8_t CC_GE = 0xD; // signed >=
constexpr std::uint8_t CC_LE = 0xE; // signed <=
constexpr std::uint8_t CC_G  = 0xF; // signed >

class X64Emitter {
public:
    [[nodiscard]] std::size_t pos() const noexcept { return buf_.size(); }
    [[nodiscard]] const std::vector<std::uint8_t>& bytes() const noexcept { return buf_; }

    void align16_int3() {
        while ((buf_.size() & 15u) != 0u) {
            emit_u8(0xCC);
        }
    }

    void emit_u8(std::uint8_t b) { buf_.push_back(b); }

    void emit_u32(std::uint32_t v) {
        buf_.push_back(static_cast<std::uint8_t>(v & 0xFFu));
        buf_.push_back(static_cast<std::uint8_t>((v >> 8u) & 0xFFu));
        buf_.push_back(static_cast<std::uint8_t>((v >> 16u) & 0xFFu));
        buf_.push_back(static_cast<std::uint8_t>((v >> 24u) & 0xFFu));
    }

    void emit_i32(std::int32_t v) { emit_u32(static_cast<std::uint32_t>(v)); }

    void emit_u64(std::uint64_t v) {
        for (unsigned shift = 0; shift < 64; shift += 8) {
            buf_.push_back(static_cast<std::uint8_t>((v >> shift) & 0xFFu));
        }
    }

    void patch_rel32(std::size_t patch_off, std::size_t target_off) {
        const std::ptrdiff_t rel =
            static_cast<std::ptrdiff_t>(target_off) - static_cast<std::ptrdiff_t>(patch_off + 4);
        const auto v = static_cast<std::uint32_t>(static_cast<std::int32_t>(rel));
        buf_[patch_off + 0] = static_cast<std::uint8_t>(v & 0xFFu);
        buf_[patch_off + 1] = static_cast<std::uint8_t>((v >> 8u) & 0xFFu);
        buf_[patch_off + 2] = static_cast<std::uint8_t>((v >> 16u) & 0xFFu);
        buf_[patch_off + 3] = static_cast<std::uint8_t>((v >> 24u) & 0xFFu);
    }

    void push_r(std::uint8_t r) {
        if (r >= 8) emit_u8(0x41);
        emit_u8(static_cast<std::uint8_t>(0x50 + (r & 7)));
    }

    void pop_r(std::uint8_t r) {
        if (r >= 8) emit_u8(0x41);
        emit_u8(static_cast<std::uint8_t>(0x58 + (r & 7)));
    }

    void ret() { emit_u8(0xC3); }

    void mov_rr(std::uint8_t dst, std::uint8_t src) {
        emit_rex(true, src, 0, dst);
        emit_u8(0x89);
        emit_modrm(3, src, dst);
    }

    void mov_r_imm64(std::uint8_t dst, std::uint64_t imm) {
        emit_rex(true, 0, 0, dst);
        emit_u8(static_cast<std::uint8_t>(0xB8 + (dst & 7)));
        emit_u64(imm);
    }

    void mov_r32_imm32(std::uint8_t dst, std::uint32_t imm) {
        if (dst >= 8) emit_u8(0x41);
        emit_u8(static_cast<std::uint8_t>(0xB8 + (dst & 7)));
        emit_u32(imm);
    }

    void sub_rsp_imm32(std::int32_t imm) {
        emit_u8(0x48);
        emit_u8(0x81);
        emit_u8(0xEC);
        emit_i32(imm);
    }

    void mov_r_mem(std::uint8_t dst, std::uint8_t base, std::int32_t disp) {
        emit_rex(true, dst, 0, base);
        emit_u8(0x8B);
        emit_modrm_disp32(dst, base, disp);
    }

    void mov_mem_r(std::uint8_t base, std::int32_t disp, std::uint8_t src) {
        emit_rex(true, src, 0, base);
        emit_u8(0x89);
        emit_modrm_disp32(src, base, disp);
    }

    void mov_r32_mem(std::uint8_t dst, std::uint8_t base, std::int32_t disp) {
        if (dst >= 8 || base >= 8) emit_rex(false, dst, 0, base);
        emit_u8(0x8B);
        emit_modrm_disp32(dst, base, disp);
    }

    void mov_mem32_imm32(std::uint8_t base, std::int32_t disp, std::uint32_t imm) {
        if (base >= 8) emit_u8(0x41);
        emit_u8(0xC7);
        emit_modrm_disp32(0, base, disp);
        emit_u32(imm);
    }

    void lea_r_mem(std::uint8_t dst, std::uint8_t base, std::int32_t disp) {
        emit_rex(true, dst, 0, base);
        emit_u8(0x8D);
        emit_modrm_disp32(dst, base, disp);
    }

    // mov dst, qword ptr [base + index*(1<<scale_log2) + disp] (index must != RSP)
    void mov_r_mem_sib(std::uint8_t dst,
                       std::uint8_t base,
                       std::uint8_t index,
                       std::uint8_t scale_log2,
                       std::int32_t disp) {
        emit_rex(true, dst, index, base);
        emit_u8(0x8B);
        emit_modrm(2, dst, 4); // rm=4 => SIB, mod=2 => disp32
        emit_u8(static_cast<std::uint8_t>(((scale_log2 & 3u) << 6u) |
                                          ((index & 7u) << 3u) |
                                          (base & 7u)));
        emit_i32(disp);
    }

    void add_rr(std::uint8_t dst, std::uint8_t src) {
        emit_rex(true, src, 0, dst);
        emit_u8(0x01);
        emit_modrm(3, src, dst);
    }

    void sub_rr(std::uint8_t dst, std::uint8_t src) {
        emit_rex(true, src, 0, dst);
        emit_u8(0x29);
        emit_modrm(3, src, dst);
    }

    void imul_rr(std::uint8_t dst, std::uint8_t src) {
        emit_rex(true, dst, 0, src);
        emit_u8(0x0F);
        emit_u8(0xAF);
        emit_modrm(3, dst, src);
    }

    void imul_rri32(std::uint8_t dst, std::uint8_t src, std::int32_t imm) {
        emit_rex(true, dst, 0, src);
        emit_u8(0x69);
        emit_modrm(3, dst, src);
        emit_i32(imm);
    }

    void neg_r(std::uint8_t r) {
        emit_rex(true, 0, 0, r);
        emit_u8(0xF7);
        emit_modrm(3, 3, r);
    }

    void xor_rr(std::uint8_t dst, std::uint8_t src) {
        emit_rex(true, src, 0, dst);
        emit_u8(0x31);
        emit_modrm(3, src, dst);
    }

    void xor_r_imm8(std::uint8_t dst, std::int8_t imm) {
        emit_rex(true, 0, 0, dst);
        emit_u8(0x83);
        emit_modrm(3, 6, dst);
        emit_u8(static_cast<std::uint8_t>(imm));
    }

    void shl_r_imm8(std::uint8_t dst, std::uint8_t shift) {
        emit_rex(true, 0, 0, dst);
        emit_u8(0xC1);
        emit_modrm(3, 4, dst);
        emit_u8(shift);
    }

    void cmp_rr(std::uint8_t lhs, std::uint8_t rhs) {
        emit_rex(true, rhs, 0, lhs);
        emit_u8(0x39);
        emit_modrm(3, rhs, lhs);
    }

    void cmp_r_imm8(std::uint8_t r, std::int8_t imm) {
        emit_rex(true, 0, 0, r);
        emit_u8(0x83);
        emit_modrm(3, 7, r);
        emit_u8(static_cast<std::uint8_t>(imm));
    }

    void cmp_r32_mem32(std::uint8_t reg, std::uint8_t base, std::int32_t disp) {
        if (reg >= 8 || base >= 8) emit_rex(false, reg, 0, base);
        emit_u8(0x3B);
        emit_modrm_disp32(reg, base, disp);
    }

    void test_rr(std::uint8_t a, std::uint8_t b) {
        emit_rex(true, b, 0, a);
        emit_u8(0x85);
        emit_modrm(3, b, a);
    }

    void test_r32_r32(std::uint8_t a, std::uint8_t b) {
        if (a >= 8 || b >= 8) emit_rex(false, b, 0, a);
        emit_u8(0x85);
        emit_modrm(3, b, a);
    }

    void cqo() {
        emit_u8(0x48);
        emit_u8(0x99);
    }

    void idiv_r(std::uint8_t r) {
        emit_rex(true, 0, 0, r);
        emit_u8(0xF7);
        emit_modrm(3, 7, r);
    }

    void setcc_al(std::uint8_t cc) {
        emit_u8(0x0F);
        emit_u8(static_cast<std::uint8_t>(0x90 + cc));
        emit_u8(0xC0);
    }

    void setcc_dl(std::uint8_t cc) {
        emit_u8(0x0F);
        emit_u8(static_cast<std::uint8_t>(0x90 + cc));
        emit_u8(0xC2);
    }

    void and_al_dl() {
        emit_u8(0x20);
        emit_u8(0xD0);
    }

    void or_al_dl() {
        emit_u8(0x08);
        emit_u8(0xD0);
    }

    void movzx_rax_al() {
        emit_u8(0x48);
        emit_u8(0x0F);
        emit_u8(0xB6);
        emit_u8(0xC0);
    }

    void sub_mem64_imm32(std::uint8_t base, std::int32_t disp, std::int32_t imm) {
        emit_rex(true, 0, 0, base);
        emit_u8(0x81);
        emit_modrm_disp32(5, base, disp);
        emit_i32(imm);
    }

    void inc_mem32(std::uint8_t base, std::int32_t disp) {
        if (base >= 8) emit_u8(0x41);
        emit_u8(0xFF);
        emit_modrm_disp32(0, base, disp);
    }

    void dec_mem32(std::uint8_t base, std::int32_t disp) {
        if (base >= 8) emit_u8(0x41);
        emit_u8(0xFF);
        emit_modrm_disp32(1, base, disp);
    }

    void call_r(std::uint8_t r) {
        if (r >= 8) emit_u8(0x41);
        emit_u8(0xFF);
        emit_modrm(3, 2, r);
    }

    void call_mem(std::uint8_t base, std::int32_t disp) {
        if (base >= 8) emit_u8(0x41);
        emit_u8(0xFF);
        emit_modrm_disp32(2, base, disp);
    }

    [[nodiscard]] std::size_t jmp_rel32() {
        emit_u8(0xE9);
        const std::size_t patch = buf_.size();
        emit_i32(0);
        return patch;
    }

    [[nodiscard]] std::size_t jcc_rel32(std::uint8_t cc) {
        emit_u8(0x0F);
        emit_u8(static_cast<std::uint8_t>(0x80 + cc));
        const std::size_t patch = buf_.size();
        emit_i32(0);
        return patch;
    }

    // SSE2 scalar double instructions (xmm0..xmm7)
    void movq_xmm_r(std::uint8_t xmm, std::uint8_t r) {
        emit_u8(0x66);
        emit_rex(true, xmm, 0, r);
        emit_u8(0x0F);
        emit_u8(0x6E);
        emit_modrm(3, xmm, r);
    }

    void movq_r_xmm(std::uint8_t r, std::uint8_t xmm) {
        emit_u8(0x66);
        emit_rex(true, xmm, 0, r);
        emit_u8(0x0F);
        emit_u8(0x7E);
        emit_modrm(3, xmm, r);
    }

    void cvtsi2sd_xmm_r(std::uint8_t xmm, std::uint8_t r) {
        emit_u8(0xF2);
        emit_rex(true, xmm, 0, r);
        emit_u8(0x0F);
        emit_u8(0x2A);
        emit_modrm(3, xmm, r);
    }

    void addsd(std::uint8_t dst, std::uint8_t src) {
        emit_u8(0xF2);
        emit_u8(0x0F);
        emit_u8(0x58);
        emit_modrm(3, dst, src);
    }

    void subsd(std::uint8_t dst, std::uint8_t src) {
        emit_u8(0xF2);
        emit_u8(0x0F);
        emit_u8(0x5C);
        emit_modrm(3, dst, src);
    }

    void mulsd(std::uint8_t dst, std::uint8_t src) {
        emit_u8(0xF2);
        emit_u8(0x0F);
        emit_u8(0x59);
        emit_modrm(3, dst, src);
    }

    void divsd(std::uint8_t dst, std::uint8_t src) {
        emit_u8(0xF2);
        emit_u8(0x0F);
        emit_u8(0x5E);
        emit_modrm(3, dst, src);
    }

    void sqrtsd(std::uint8_t dst, std::uint8_t src) {
        emit_u8(0xF2);
        emit_u8(0x0F);
        emit_u8(0x51);
        emit_modrm(3, dst, src);
    }

    void ucomisd(std::uint8_t a, std::uint8_t b) {
        emit_u8(0x66);
        emit_u8(0x0F);
        emit_u8(0x2E);
        emit_modrm(3, a, b);
    }

private:
    void emit_rex(bool w, std::uint8_t reg, std::uint8_t index, std::uint8_t rm) {
        const std::uint8_t b = static_cast<std::uint8_t>(
            0x40u | (w ? 0x08u : 0u) | (((reg >> 3u) & 1u) << 2u) |
            (((index >> 3u) & 1u) << 1u) | ((rm >> 3u) & 1u));
        emit_u8(b);
    }

    void emit_modrm(std::uint8_t mod, std::uint8_t reg, std::uint8_t rm) {
        emit_u8(static_cast<std::uint8_t>(((mod & 3u) << 6u) |
                                          ((reg & 7u) << 3u) |
                                          (rm & 7u)));
    }

    void emit_modrm_disp32(std::uint8_t reg, std::uint8_t base, std::int32_t disp) {
        emit_modrm(2, reg, base);
        if ((base & 7u) == 4u) {
            emit_u8(0x24); // SIB for RSP/R12 base with no index
        }
        emit_i32(disp);
    }

    std::vector<std::uint8_t> buf_;
};

bool is_jit_type(Type t, bool allow_unit) noexcept {
    if (t.is_int() || t.is_bool() || t.is_dec() || t.is_f64() || t.is_view()) {
        return true;
    }
    return allow_unit && t.is_unit();
}

bool is_jit_opcode_locally_supported(OpCode op) noexcept {
    switch (op) {
        case OpCode::CONST:
        case OpCode::LOAD_LOCAL:
        case OpCode::STORE_LOCAL:
        case OpCode::POP:
        case OpCode::ADD:
        case OpCode::SUB:
        case OpCode::MUL:
        case OpCode::DIV:
        case OpCode::MOD:
        case OpCode::NEG:
        case OpCode::EQ:
        case OpCode::NE:
        case OpCode::LT:
        case OpCode::LE:
        case OpCode::GT:
        case OpCode::GE:
        case OpCode::NOT:
        case OpCode::JUMP:
        case OpCode::JUMP_IF_FALSE:
        case OpCode::CALL:
        case OpCode::RET_VALUE:
        case OpCode::RET_VOID:
        case OpCode::LEN:
        case OpCode::VIEW_GET:
        case OpCode::DEC_ADD:
        case OpCode::DEC_SUB:
        case OpCode::DEC_MUL:
        case OpCode::DEC_DIV:
        case OpCode::DEC_NEG:
        case OpCode::DEC_ABS:
        case OpCode::DEC_ROUND:
        case OpCode::DEC_LT:
        case OpCode::DEC_LE:
        case OpCode::DEC_GT:
        case OpCode::DEC_GE:
        case OpCode::INT_TO_DEC:
        case OpCode::F64_ADD:
        case OpCode::F64_SUB:
        case OpCode::F64_MUL:
        case OpCode::F64_DIV:
        case OpCode::F64_NEG:
        case OpCode::F64_SQRT:
        case OpCode::F64_LT:
        case OpCode::F64_LE:
        case OpCode::F64_GT:
        case OpCode::F64_GE:
        case OpCode::INT_TO_F64:
        case OpCode::F64_TO_INT:
        case OpCode::DEC_TO_F64:
        case OpCode::F64_TO_DEC:
            return true;
        default:
            return false;
    }
}

struct FunctionStackAnalysis {
    std::vector<std::optional<std::vector<Type>>> states;
    std::size_t max_stack = 0;
};

// Reconstructs exact operand stack types at every reachable bytecode offset
// of a previously verified JIT-eligible function.
bool analyze_function_stack(const Module& module,
                            const Function& fn,
                            FunctionStackAnalysis& out) {
    const auto& code = fn.chunk.code();
    const auto& constants = fn.chunk.constants();
    out.states.assign(code.size(), std::nullopt);
    out.max_stack = 0;

    std::deque<std::size_t> worklist;
    out.states[0] = std::vector<Type>{};
    worklist.push_back(0);

    auto push_edge = [&](std::size_t target, const std::vector<Type>& st) {
        if (target >= code.size()) return;
        if (!out.states[target].has_value()) {
            out.states[target] = st;
            worklist.push_back(target);
        }
    };

    while (!worklist.empty()) {
        const std::size_t pc = worklist.front();
        worklist.pop_front();
        std::vector<Type> st = *out.states[pc];
        if (st.size() > out.max_stack) out.max_stack = st.size();

        const auto op_opt = decode_opcode(code[pc]);
        if (!op_opt.has_value()) return false;
        const OpCode op = *op_opt;
        const std::size_t next_pc = pc + 1 + operand_byte_width(op);

        auto pop1 = [&]() -> Type {
            const Type t = st.back();
            st.pop_back();
            return t;
        };
        auto push1 = [&](Type t) {
            st.push_back(t);
            if (st.size() > out.max_stack) out.max_stack = st.size();
        };

        switch (op) {
            case OpCode::CONST: {
                const std::uint16_t idx = *fn.chunk.read_u16(pc + 1);
                push1(constants[idx].type());
                push_edge(next_pc, st);
                break;
            }
            case OpCode::LOAD_LOCAL: {
                const std::uint16_t slot = *fn.chunk.read_u16(pc + 1);
                push1(fn.local_types[slot]);
                push_edge(next_pc, st);
                break;
            }
            case OpCode::STORE_LOCAL:
            case OpCode::POP:
                (void)pop1();
                push_edge(next_pc, st);
                break;

            case OpCode::ADD:
            case OpCode::SUB:
            case OpCode::MUL:
            case OpCode::DIV:
            case OpCode::MOD:
                (void)pop1();
                (void)pop1();
                push1(Type::Int());
                push_edge(next_pc, st);
                break;

            case OpCode::NEG:
                (void)pop1();
                push1(Type::Int());
                push_edge(next_pc, st);
                break;

            case OpCode::DEC_ADD:
            case OpCode::DEC_SUB:
            case OpCode::DEC_MUL:
            case OpCode::DEC_DIV:
            case OpCode::DEC_ROUND:
                (void)pop1();
                (void)pop1();
                push1(Type::Dec());
                push_edge(next_pc, st);
                break;

            case OpCode::DEC_NEG:
            case OpCode::DEC_ABS:
            case OpCode::INT_TO_DEC:
            case OpCode::F64_TO_DEC:
                (void)pop1();
                push1(Type::Dec());
                push_edge(next_pc, st);
                break;

            case OpCode::F64_ADD:
            case OpCode::F64_SUB:
            case OpCode::F64_MUL:
            case OpCode::F64_DIV:
                (void)pop1();
                (void)pop1();
                push1(Type::F64());
                push_edge(next_pc, st);
                break;

            case OpCode::F64_NEG:
            case OpCode::F64_SQRT:
            case OpCode::INT_TO_F64:
            case OpCode::DEC_TO_F64:
                (void)pop1();
                push1(Type::F64());
                push_edge(next_pc, st);
                break;

            case OpCode::F64_TO_INT:
                (void)pop1();
                push1(Type::Int());
                push_edge(next_pc, st);
                break;

            case OpCode::EQ:
            case OpCode::NE:
            case OpCode::LT:
            case OpCode::LE:
            case OpCode::GT:
            case OpCode::GE:
            case OpCode::DEC_LT:
            case OpCode::DEC_LE:
            case OpCode::DEC_GT:
            case OpCode::DEC_GE:
            case OpCode::F64_LT:
            case OpCode::F64_LE:
            case OpCode::F64_GT:
            case OpCode::F64_GE:
                (void)pop1();
                (void)pop1();
                push1(Type::Bool());
                push_edge(next_pc, st);
                break;

            case OpCode::NOT:
                (void)pop1();
                push1(Type::Bool());
                push_edge(next_pc, st);
                break;

            case OpCode::LEN: {
                const Type target = pop1();
                if (!target.is_view()) return false;
                push1(Type::Int());
                push_edge(next_pc, st);
                break;
            }

            case OpCode::VIEW_GET: {
                (void)pop1();
                const Type view_t = pop1();
                if (!view_t.is_view()) return false;
                push1(view_t.element_type());
                push_edge(next_pc, st);
                break;
            }

            case OpCode::JUMP: {
                const std::uint32_t target = *fn.chunk.read_u32(pc + 1);
                push_edge(target, st);
                break;
            }

            case OpCode::JUMP_IF_FALSE: {
                const std::uint32_t target = *fn.chunk.read_u32(pc + 1);
                (void)pop1();
                push_edge(target, st);
                push_edge(next_pc, st);
                break;
            }

            case OpCode::CALL: {
                const std::uint16_t callee_idx = *fn.chunk.read_u16(pc + 1);
                const Function& callee = module.functions[callee_idx];
                for (std::size_t i = 0; i < callee.param_types.size(); ++i) {
                    (void)pop1();
                }
                if (!callee.return_type.is_unit()) {
                    push1(callee.return_type);
                }
                push_edge(next_pc, st);
                break;
            }

            case OpCode::RET_VALUE:
            case OpCode::RET_VOID:
                break;

            default:
                return false;
        }
    }

    return true;
}

struct TrapStubRequest {
    std::size_t jump_patch_off = 0;
    std::uint32_t bc_offset = 0;
    JitTrap trap = JitTrap::None;
    bool keep_eax_trap = false; // true when helper already returned JitTrap in eax
};

bool emit_function_x64(X64Emitter& e,
                       const Module& module,
                       std::size_t fn_index,
                       const FunctionStackAnalysis& analysis) {
    const Function& fn = module.functions[fn_index];
    const auto& code = fn.chunk.code();
    const auto& constants = fn.chunk.constants();

    const std::size_t num_locals = fn.local_types.size();
    const std::size_t max_stack = analysis.max_stack;
    const std::size_t slot_count = std::max<std::size_t>(1, num_locals + max_stack);
    if (slot_count > 8192u) {
        return false; // Avoid giant native stack frames
    }

    const std::size_t slot_bytes = slot_count * 8u;
    const std::size_t slot_base = 40u + slot_bytes; // [rbp - slot_base .. rbp - 40)
    const std::size_t raw_total = slot_base + 32u;  // 32-byte Win64 shadow space
    const std::size_t total_below_rbp = (raw_total + 15u) & ~std::size_t{15u};
    const std::int32_t sub_amt = static_cast<std::int32_t>(total_below_rbp - 40u);

    auto local_disp = [&](std::size_t slot) -> std::int32_t {
        return -static_cast<std::int32_t>(slot_base) + static_cast<std::int32_t>(slot * 8u);
    };
    auto stack_disp = [&](std::size_t height) -> std::int32_t {
        return -static_cast<std::int32_t>(slot_base) +
               static_cast<std::int32_t>((num_locals + height) * 8u);
    };

    constexpr std::int32_t kOffViews      = static_cast<std::int32_t>(offsetof(JitExecContext, views));
    constexpr std::int32_t kOffFnTable    = static_cast<std::int32_t>(offsetof(JitExecContext, fn_table));
    constexpr std::int32_t kOffRetBits    = static_cast<std::int32_t>(offsetof(JitExecContext, ret_bits));
    constexpr std::int32_t kOffBudget     = static_cast<std::int32_t>(offsetof(JitExecContext, budget_remaining));
    constexpr std::int32_t kOffFrameDepth = static_cast<std::int32_t>(offsetof(JitExecContext, frame_depth));
    constexpr std::int32_t kOffMaxDepth   = static_cast<std::int32_t>(offsetof(JitExecContext, max_frame_depth));
    constexpr std::int32_t kOffErrFn      = static_cast<std::int32_t>(offsetof(JitExecContext, error_fn_index));
    constexpr std::int32_t kOffErrBc      = static_cast<std::int32_t>(offsetof(JitExecContext, error_bc_offset));

    // Prologue (maintains 16-byte stack alignment at all times)
    e.push_r(RBP);
    e.mov_rr(RBP, RSP);
    e.push_r(RBX);
    e.push_r(R12);
    e.push_r(R13);
    e.push_r(R14);
    e.push_r(R15);
    e.sub_rsp_imm32(sub_amt);

    // Save ctx in R12, args ptr in R15, cache views in R13 and fn_table in R14.
    e.mov_rr(R12, ARG0);
    e.mov_rr(R15, ARG1);
    e.mov_r_mem(R13, R12, kOffViews);
    e.mov_r_mem(R14, R12, kOffFnTable);

    // Check frame depth before incrementing
    e.mov_r32_mem(RAX, R12, kOffFrameDepth);
    e.cmp_r32_mem32(RAX, R12, kOffMaxDepth);
    const std::size_t j_stack_ovf = e.jcc_rel32(CC_AE);

    // Increment frame_depth
    e.inc_mem32(R12, kOffFrameDepth);

    std::vector<TrapStubRequest> traps;
    std::vector<std::size_t> epilogue_jumps;

    // Function entry budget tick (bounds infinite recursion even if depth limit is huge)
    e.sub_mem64_imm32(R12, kOffBudget, 1);
    traps.push_back(TrapStubRequest{e.jcc_rel32(CC_B), 0u, JitTrap::BudgetExhausted, false});

    // Copy parameters from [r15 + i*8] into local slots
    for (std::size_t p = 0; p < fn.param_types.size(); ++p) {
        e.mov_r_mem(RAX, R15, static_cast<std::int32_t>(p * 8u));
        e.mov_mem_r(RBP, local_disp(p), RAX);
    }

    // Track bytecode pc -> native code offset for branch patching
    std::vector<std::optional<std::size_t>> pc_to_native(code.size(), std::nullopt);
    struct BranchPatch {
        std::size_t patch_off = 0;
        std::size_t target_pc = 0;
    };
    std::vector<BranchPatch> branch_patches;

    // Precompute instruction index per offset to estimate backedge loop cost accurately
    std::vector<std::uint32_t> inst_ordinal(code.size(), 0);
    {
        std::uint32_t ord = 0;
        std::size_t off = 0;
        while (off < code.size()) {
            inst_ordinal[off] = ord++;
            const auto op = decode_opcode(code[off]);
            if (!op.has_value()) return false;
            off += 1 + operand_byte_width(*op);
        }
    }

    auto emit_helper_2 = [&](std::uintptr_t fn_addr, std::uint32_t bc_off, std::size_t out_slot_height) {
        // Expects arg0 in R10. Writes result to stack_disp(out_slot_height).
        e.mov_rr(ARG0, R10);
        e.lea_r_mem(ARG1, R12, kOffRetBits);
        e.mov_r_imm64(RAX, static_cast<std::uint64_t>(fn_addr));
        e.call_r(RAX);
        e.test_r32_r32(RAX, RAX);
        traps.push_back(TrapStubRequest{e.jcc_rel32(CC_NE), bc_off, JitTrap::None, true});
        e.mov_r_mem(RAX, R12, kOffRetBits);
        e.mov_mem_r(RBP, stack_disp(out_slot_height), RAX);
    };

    auto emit_helper_3 = [&](std::uintptr_t fn_addr, std::uint32_t bc_off, std::size_t out_slot_height) {
        // Expects arg0 in R10, arg1 in R11. Writes result to stack_disp(out_slot_height).
        e.mov_rr(ARG0, R10);
        e.mov_rr(ARG1, R11);
        e.lea_r_mem(ARG2, R12, kOffRetBits);
        e.mov_r_imm64(RAX, static_cast<std::uint64_t>(fn_addr));
        e.call_r(RAX);
        e.test_r32_r32(RAX, RAX);
        traps.push_back(TrapStubRequest{e.jcc_rel32(CC_NE), bc_off, JitTrap::None, true});
        e.mov_r_mem(RAX, R12, kOffRetBits);
        e.mov_mem_r(RBP, stack_disp(out_slot_height), RAX);
    };

    std::size_t pc = 0;
    while (pc < code.size()) {
        const auto op_opt = decode_opcode(code[pc]);
        if (!op_opt.has_value()) return false;
        const OpCode op = *op_opt;
        const std::size_t next_pc = pc + 1 + operand_byte_width(op);

        if (!analysis.states[pc].has_value()) {
            pc = next_pc;
            continue;
        }

        pc_to_native[pc] = e.pos();
        const auto& st = *analysis.states[pc];
        const std::size_t h = st.size();
        const auto bc_off = static_cast<std::uint32_t>(pc);

        switch (op) {
            case OpCode::CONST: {
                const std::uint16_t idx = *fn.chunk.read_u16(pc + 1);
                const Constant& c = constants[idx];
                std::uint64_t bits = 0;
                if (c.is_int()) {
                    bits = static_cast<std::uint64_t>(c.as_int());
                } else if (c.is_bool()) {
                    bits = c.as_bool() ? 1ULL : 0ULL;
                } else if (c.is_dec()) {
                    bits = static_cast<std::uint64_t>(c.as_dec_raw());
                } else if (c.is_f64()) {
                    bits = std::bit_cast<std::uint64_t>(c.as_f64());
                } else {
                    return false;
                }
                e.mov_r_imm64(RAX, bits);
                e.mov_mem_r(RBP, stack_disp(h), RAX);
                break;
            }

            case OpCode::LOAD_LOCAL: {
                const std::uint16_t slot = *fn.chunk.read_u16(pc + 1);
                e.mov_r_mem(RAX, RBP, local_disp(slot));
                e.mov_mem_r(RBP, stack_disp(h), RAX);
                break;
            }

            case OpCode::STORE_LOCAL: {
                const std::uint16_t slot = *fn.chunk.read_u16(pc + 1);
                e.mov_r_mem(RAX, RBP, stack_disp(h - 1));
                e.mov_mem_r(RBP, local_disp(slot), RAX);
                break;
            }

            case OpCode::POP:
                // Stack height simply drops statically; nothing to emit!
                break;

            case OpCode::ADD:
            case OpCode::DEC_ADD: {
                const JitTrap trap = (op == OpCode::ADD) ? JitTrap::IntOverflow : JitTrap::DecOverflow;
                e.mov_r_mem(RAX, RBP, stack_disp(h - 2));
                e.mov_r_mem(RCX, RBP, stack_disp(h - 1));
                e.add_rr(RAX, RCX);
                traps.push_back(TrapStubRequest{e.jcc_rel32(CC_O), bc_off, trap, false});
                e.mov_mem_r(RBP, stack_disp(h - 2), RAX);
                break;
            }

            case OpCode::SUB:
            case OpCode::DEC_SUB: {
                const JitTrap trap = (op == OpCode::SUB) ? JitTrap::IntOverflow : JitTrap::DecOverflow;
                e.mov_r_mem(RAX, RBP, stack_disp(h - 2));
                e.mov_r_mem(RCX, RBP, stack_disp(h - 1));
                e.sub_rr(RAX, RCX);
                traps.push_back(TrapStubRequest{e.jcc_rel32(CC_O), bc_off, trap, false});
                e.mov_mem_r(RBP, stack_disp(h - 2), RAX);
                break;
            }

            case OpCode::MUL: {
                e.mov_r_mem(RAX, RBP, stack_disp(h - 2));
                e.mov_r_mem(RCX, RBP, stack_disp(h - 1));
                e.imul_rr(RAX, RCX);
                traps.push_back(TrapStubRequest{e.jcc_rel32(CC_O), bc_off, JitTrap::IntOverflow, false});
                e.mov_mem_r(RBP, stack_disp(h - 2), RAX);
                break;
            }

            case OpCode::DIV:
            case OpCode::MOD: {
                e.mov_r_mem(RAX, RBP, stack_disp(h - 2));
                e.mov_r_mem(RCX, RBP, stack_disp(h - 1));
                e.test_rr(RCX, RCX);
                traps.push_back(TrapStubRequest{e.jcc_rel32(CC_E), bc_off, JitTrap::DivByZero, false});
                e.mov_r_imm64(RDX, 0x8000000000000000ULL);
                e.cmp_rr(RAX, RDX);
                const std::size_t j_not_min = e.jcc_rel32(CC_NE);
                e.cmp_r_imm8(RCX, -1);
                traps.push_back(TrapStubRequest{e.jcc_rel32(CC_E), bc_off, JitTrap::IntOverflow, false});
                e.patch_rel32(j_not_min, e.pos());
                e.cqo();
                e.idiv_r(RCX);
                e.mov_mem_r(RBP, stack_disp(h - 2), (op == OpCode::DIV) ? RAX : RDX);
                break;
            }

            case OpCode::NEG:
            case OpCode::DEC_NEG: {
                const JitTrap trap = (op == OpCode::NEG) ? JitTrap::IntOverflow : JitTrap::DecOverflow;
                e.mov_r_mem(RAX, RBP, stack_disp(h - 1));
                e.neg_r(RAX);
                traps.push_back(TrapStubRequest{e.jcc_rel32(CC_O), bc_off, trap, false});
                e.mov_mem_r(RBP, stack_disp(h - 1), RAX);
                break;
            }

            case OpCode::DEC_ABS: {
                e.mov_r_mem(RAX, RBP, stack_disp(h - 1));
                e.test_rr(RAX, RAX);
                const std::size_t j_nonneg = e.jcc_rel32(CC_NS);
                e.neg_r(RAX);
                traps.push_back(TrapStubRequest{e.jcc_rel32(CC_O), bc_off, JitTrap::DecOverflow, false});
                e.patch_rel32(j_nonneg, e.pos());
                e.mov_mem_r(RBP, stack_disp(h - 1), RAX);
                break;
            }

            case OpCode::INT_TO_DEC: {
                e.mov_r_mem(RAX, RBP, stack_disp(h - 1));
                e.imul_rri32(RAX, RAX, static_cast<std::int32_t>(kDecScale));
                traps.push_back(TrapStubRequest{e.jcc_rel32(CC_O), bc_off, JitTrap::DecOverflow, false});
                e.mov_mem_r(RBP, stack_disp(h - 1), RAX);
                break;
            }

            case OpCode::DEC_MUL: {
                e.mov_r_mem(R10, RBP, stack_disp(h - 2));
                e.mov_r_mem(R11, RBP, stack_disp(h - 1));
                emit_helper_3(reinterpret_cast<std::uintptr_t>(&tavs_jit_dec_mul), bc_off, h - 2);
                break;
            }

            case OpCode::DEC_DIV: {
                e.mov_r_mem(R10, RBP, stack_disp(h - 2));
                e.mov_r_mem(R11, RBP, stack_disp(h - 1));
                emit_helper_3(reinterpret_cast<std::uintptr_t>(&tavs_jit_dec_div), bc_off, h - 2);
                break;
            }

            case OpCode::DEC_ROUND: {
                e.mov_r_mem(R10, RBP, stack_disp(h - 2));
                e.mov_r_mem(R11, RBP, stack_disp(h - 1));
                emit_helper_3(reinterpret_cast<std::uintptr_t>(&tavs_jit_dec_round), bc_off, h - 2);
                break;
            }

            case OpCode::F64_TO_DEC: {
                e.mov_r_mem(R10, RBP, stack_disp(h - 1));
                emit_helper_2(reinterpret_cast<std::uintptr_t>(&tavs_jit_f64_to_dec), bc_off, h - 1);
                break;
            }

            case OpCode::F64_TO_INT: {
                e.mov_r_mem(R10, RBP, stack_disp(h - 1));
                emit_helper_2(reinterpret_cast<std::uintptr_t>(&tavs_jit_f64_to_int), bc_off, h - 1);
                break;
            }

            case OpCode::INT_TO_F64: {
                e.mov_r_mem(RAX, RBP, stack_disp(h - 1));
                e.cvtsi2sd_xmm_r(XMM0, RAX);
                e.movq_r_xmm(RAX, XMM0);
                e.mov_mem_r(RBP, stack_disp(h - 1), RAX);
                break;
            }

            case OpCode::DEC_TO_F64: {
                e.mov_r_mem(RAX, RBP, stack_disp(h - 1));
                e.cvtsi2sd_xmm_r(XMM0, RAX);
                e.mov_r_imm64(RCX, std::bit_cast<std::uint64_t>(static_cast<double>(kDecScale)));
                e.movq_xmm_r(XMM1, RCX);
                e.divsd(XMM0, XMM1);
                e.movq_r_xmm(RAX, XMM0);
                e.mov_mem_r(RBP, stack_disp(h - 1), RAX);
                break;
            }

            case OpCode::F64_ADD:
            case OpCode::F64_SUB:
            case OpCode::F64_MUL:
            case OpCode::F64_DIV: {
                e.mov_r_mem(RAX, RBP, stack_disp(h - 2));
                e.mov_r_mem(RCX, RBP, stack_disp(h - 1));
                e.movq_xmm_r(XMM0, RAX);
                e.movq_xmm_r(XMM1, RCX);
                if (op == OpCode::F64_ADD) e.addsd(XMM0, XMM1);
                else if (op == OpCode::F64_SUB) e.subsd(XMM0, XMM1);
                else if (op == OpCode::F64_MUL) e.mulsd(XMM0, XMM1);
                else e.divsd(XMM0, XMM1);
                e.movq_r_xmm(RAX, XMM0);
                e.mov_mem_r(RBP, stack_disp(h - 2), RAX);
                break;
            }

            case OpCode::F64_NEG: {
                e.mov_r_mem(RAX, RBP, stack_disp(h - 1));
                e.mov_r_imm64(RCX, 0x8000000000000000ULL);
                e.xor_rr(RAX, RCX);
                e.mov_mem_r(RBP, stack_disp(h - 1), RAX);
                break;
            }

            case OpCode::F64_SQRT: {
                e.mov_r_mem(RAX, RBP, stack_disp(h - 1));
                e.movq_xmm_r(XMM0, RAX);
                e.sqrtsd(XMM0, XMM0);
                e.movq_r_xmm(RAX, XMM0);
                e.mov_mem_r(RBP, stack_disp(h - 1), RAX);
                break;
            }

            case OpCode::NOT: {
                e.mov_r_mem(RAX, RBP, stack_disp(h - 1));
                e.xor_r_imm8(RAX, 1);
                e.mov_mem_r(RBP, stack_disp(h - 1), RAX);
                break;
            }

            case OpCode::EQ:
            case OpCode::NE: {
                const Type operand_type = st[h - 1];
                e.mov_r_mem(RAX, RBP, stack_disp(h - 2));
                e.mov_r_mem(RCX, RBP, stack_disp(h - 1));
                if (operand_type.is_f64()) {
                    e.movq_xmm_r(XMM0, RAX);
                    e.movq_xmm_r(XMM1, RCX);
                    e.ucomisd(XMM0, XMM1);
                    if (op == OpCode::EQ) {
                        e.setcc_al(CC_E);
                        e.setcc_dl(CC_NP);
                        e.and_al_dl();
                    } else {
                        e.setcc_al(CC_NE);
                        e.setcc_dl(CC_P);
                        e.or_al_dl();
                    }
                    e.movzx_rax_al();
                } else {
                    e.cmp_rr(RAX, RCX);
                    e.setcc_al(op == OpCode::EQ ? CC_E : CC_NE);
                    e.movzx_rax_al();
                }
                e.mov_mem_r(RBP, stack_disp(h - 2), RAX);
                break;
            }

            case OpCode::LT:
            case OpCode::LE:
            case OpCode::GT:
            case OpCode::GE:
            case OpCode::DEC_LT:
            case OpCode::DEC_LE:
            case OpCode::DEC_GT:
            case OpCode::DEC_GE: {
                e.mov_r_mem(RAX, RBP, stack_disp(h - 2));
                e.mov_r_mem(RCX, RBP, stack_disp(h - 1));
                e.cmp_rr(RAX, RCX);
                std::uint8_t cc = CC_L;
                if (op == OpCode::LE || op == OpCode::DEC_LE) cc = CC_LE;
                else if (op == OpCode::GT || op == OpCode::DEC_GT) cc = CC_G;
                else if (op == OpCode::GE || op == OpCode::DEC_GE) cc = CC_GE;
                e.setcc_al(cc);
                e.movzx_rax_al();
                e.mov_mem_r(RBP, stack_disp(h - 2), RAX);
                break;
            }

            case OpCode::F64_LT:
            case OpCode::F64_LE:
            case OpCode::F64_GT:
            case OpCode::F64_GE: {
                e.mov_r_mem(RAX, RBP, stack_disp(h - 2));
                e.mov_r_mem(RCX, RBP, stack_disp(h - 1));
                e.movq_xmm_r(XMM0, RAX);
                e.movq_xmm_r(XMM1, RCX);
                if (op == OpCode::F64_GT) {
                    e.ucomisd(XMM0, XMM1);
                    e.setcc_al(CC_A);
                } else if (op == OpCode::F64_GE) {
                    e.ucomisd(XMM0, XMM1);
                    e.setcc_al(CC_AE);
                } else if (op == OpCode::F64_LT) {
                    e.ucomisd(XMM1, XMM0);
                    e.setcc_al(CC_A);
                } else {
                    e.ucomisd(XMM1, XMM0);
                    e.setcc_al(CC_AE);
                }
                e.movzx_rax_al();
                e.mov_mem_r(RBP, stack_disp(h - 2), RAX);
                break;
            }

            case OpCode::LEN: {
                e.mov_r_mem(RCX, RBP, stack_disp(h - 1));
                e.shl_r_imm8(RCX, 4);
                e.add_rr(RCX, R13);
                e.mov_r_mem(RAX, RCX, 8);
                e.mov_mem_r(RBP, stack_disp(h - 1), RAX);
                break;
            }

            case OpCode::VIEW_GET: {
                e.mov_r_mem(RCX, RBP, stack_disp(h - 2)); // view desc index
                e.mov_r_mem(RAX, RBP, stack_disp(h - 1)); // element index
                e.shl_r_imm8(RCX, 4);
                e.add_rr(RCX, R13);
                e.mov_r_mem(RDX, RCX, 8); // length
                e.cmp_rr(RAX, RDX);       // unsigned compare catches < 0 and >= length
                traps.push_back(TrapStubRequest{e.jcc_rel32(CC_AE), bc_off, JitTrap::ViewOutOfBounds, false});
                e.mov_r_mem(RDX, RCX, 0); // data ptr
                e.mov_r_mem_sib(RAX, RDX, RAX, 3, 0); // ((const int64_t*)data)[idx]
                e.mov_mem_r(RBP, stack_disp(h - 2), RAX);
                break;
            }

            case OpCode::JUMP: {
                const std::uint32_t target = *fn.chunk.read_u32(pc + 1);
                if (target <= pc) {
                    const std::int32_t loop_cost = static_cast<std::int32_t>(
                        std::max<std::uint32_t>(1u, inst_ordinal[pc] - inst_ordinal[target] + 1u));
                    e.sub_mem64_imm32(R12, kOffBudget, loop_cost);
                    traps.push_back(TrapStubRequest{e.jcc_rel32(CC_B), bc_off, JitTrap::BudgetExhausted, false});
                }
                branch_patches.push_back(BranchPatch{e.jmp_rel32(), target});
                break;
            }

            case OpCode::JUMP_IF_FALSE: {
                const std::uint32_t target = *fn.chunk.read_u32(pc + 1);
                e.mov_r_mem(RAX, RBP, stack_disp(h - 1));
                e.test_rr(RAX, RAX);
                if (target <= pc) {
                    // Rare backward conditional jump: skip budget tick if branch not taken
                    const std::size_t j_skip = e.jcc_rel32(CC_NE);
                    const std::int32_t loop_cost = static_cast<std::int32_t>(
                        std::max<std::uint32_t>(1u, inst_ordinal[pc] - inst_ordinal[target] + 1u));
                    e.sub_mem64_imm32(R12, kOffBudget, loop_cost);
                    traps.push_back(TrapStubRequest{e.jcc_rel32(CC_B), bc_off, JitTrap::BudgetExhausted, false});
                    branch_patches.push_back(BranchPatch{e.jmp_rel32(), target});
                    e.patch_rel32(j_skip, e.pos());
                } else {
                    branch_patches.push_back(BranchPatch{e.jcc_rel32(CC_E), target});
                }
                break;
            }

            case OpCode::CALL: {
                const std::uint16_t callee_idx = *fn.chunk.read_u16(pc + 1);
                const Function& callee = module.functions[callee_idx];
                const std::size_t arity = callee.param_types.size();
                e.mov_rr(ARG0, R12);
                if (arity > 0) {
                    e.lea_r_mem(ARG1, RBP, stack_disp(h - arity));
                } else {
                    e.xor_rr(ARG1, ARG1);
                }
                e.call_mem(R14, static_cast<std::int32_t>(callee_idx * 8u));
                e.test_r32_r32(RAX, RAX);
                // Callee already populated error_fn_index/error_bc_offset; propagate eax directly
                epilogue_jumps.push_back(e.jcc_rel32(CC_NE));
                if (!callee.return_type.is_unit()) {
                    e.mov_r_mem(RAX, R12, kOffRetBits);
                    e.mov_mem_r(RBP, stack_disp(h - arity), RAX);
                }
                break;
            }

            case OpCode::RET_VALUE: {
                e.mov_r_mem(RAX, RBP, stack_disp(0));
                e.mov_mem_r(R12, kOffRetBits, RAX);
                e.xor_rr(RAX, RAX);
                epilogue_jumps.push_back(e.jmp_rel32());
                break;
            }

            case OpCode::RET_VOID: {
                e.xor_rr(RAX, RAX);
                epilogue_jumps.push_back(e.jmp_rel32());
                break;
            }

            default:
                return false;
        }

        pc = next_pc;
    }

    // Patch all bytecode branches
    for (const auto& bp : branch_patches) {
        if (bp.target_pc >= pc_to_native.size() || !pc_to_native[bp.target_pc].has_value()) {
            return false;
        }
        e.patch_rel32(bp.patch_off, *pc_to_native[bp.target_pc]);
    }

    // Shared epilogue (decrements frame_depth and restores callee-saved registers)
    const std::size_t epilogue_off = e.pos();
    for (std::size_t jp : epilogue_jumps) {
        e.patch_rel32(jp, epilogue_off);
    }
    e.dec_mem32(R12, kOffFrameDepth);

    const std::size_t epilogue_no_dec_off = e.pos();
    e.lea_r_mem(RSP, RBP, -40);
    e.pop_r(R15);
    e.pop_r(R14);
    e.pop_r(R13);
    e.pop_r(R12);
    e.pop_r(RBX);
    e.pop_r(RBP);
    e.ret();

    // Cold stack-overflow stub (jumps to epilogue_no_dec since frame_depth wasn't incremented)
    e.patch_rel32(j_stack_ovf, e.pos());
    e.mov_mem32_imm32(R12, kOffErrFn, static_cast<std::uint32_t>(fn_index));
    e.mov_mem32_imm32(R12, kOffErrBc, 0u);
    e.mov_r32_imm32(RAX, static_cast<std::uint32_t>(JitTrap::StackOverflow));
    e.patch_rel32(e.jmp_rel32(), epilogue_no_dec_off);

    // Cold runtime trap stubs
    for (const auto& tr : traps) {
        e.patch_rel32(tr.jump_patch_off, e.pos());
        e.mov_mem32_imm32(R12, kOffErrFn, static_cast<std::uint32_t>(fn_index));
        e.mov_mem32_imm32(R12, kOffErrBc, tr.bc_offset);
        if (!tr.keep_eax_trap) {
            e.mov_r32_imm32(RAX, static_cast<std::uint32_t>(tr.trap));
        }
        e.patch_rel32(e.jmp_rel32(), epilogue_off);
    }

    return true;
}

#endif // _M_X64 || __x86_64__

std::string trap_message(JitTrap trap) {
    switch (trap) {
        case JitTrap::None:            return "ok";
        case JitTrap::IntOverflow:     return "signed 64-bit integer overflow (native)";
        case JitTrap::DivByZero:       return "division by zero (native)";
        case JitTrap::DecOverflow:     return "decimal arithmetic overflow (native)";
        case JitTrap::DecInvalidScale: return "dec_round places must be between 0 and 4 (native)";
        case JitTrap::FloatToIntRange: return "f64_to_int requires a finite value in signed 64-bit range (native)";
        case JitTrap::FloatToDecRange: return "f64_to_dec requires a finite value in fixed-point dec range (native)";
        case JitTrap::ViewOutOfBounds: return "borrowed view index out of bounds (native)";
        case JitTrap::StackOverflow:   return "call stack overflow: maximum frame depth exceeded (native)";
        case JitTrap::BudgetExhausted: return "execution budget exhausted (native)";
    }
    return "unknown native trap";
}

bool value_matches_type(const Value& val, Type expected) noexcept {
    if (expected.is_int()) return val.is_int();
    if (expected.is_bool()) return val.is_bool();
    if (expected.is_dec()) return val.is_dec();
    if (expected.is_f64()) return val.is_f64();
    if (expected.is_view()) {
        if (!val.is_view()) return false;
        const auto vk = val.as_view().kind;
        if (expected.base == BaseType::Int) return vk == ValueKind::ViewInt;
        if (expected.base == BaseType::Dec) return vk == ValueKind::ViewDec;
        if (expected.base == BaseType::F64) return vk == ValueKind::ViewF64;
    }
    return false;
}

std::int64_t encode_arg_bits(const Value& val) noexcept {
    if (val.is_int()) return val.as_int();
    if (val.is_bool()) return val.as_bool() ? 1 : 0;
    if (val.is_dec()) return val.as_dec_raw();
    if (val.is_f64()) return std::bit_cast<std::int64_t>(val.as_f64());
    if (val.is_view()) return static_cast<std::int64_t>(val.as_view().descriptor_index);
    return 0;
}

Value decode_return_value(std::int64_t bits, Type return_type) noexcept {
    if (return_type.is_int()) return Value::from_int(bits);
    if (return_type.is_bool()) return Value::from_bool(bits != 0);
    if (return_type.is_dec()) return Value::from_dec(bits);
    if (return_type.is_f64()) return Value::from_f64(std::bit_cast<double>(bits));
    return Value::from_int(0);
}

} // namespace

struct NativeEngine::Impl {
    void* exec_mem = nullptr;
    std::size_t exec_size = 0;
    std::vector<void*> fn_table;
    std::vector<std::string> fn_names;
    NativeCompileStats stats{};

    ~Impl() { release(); }

    void release() noexcept {
        if (exec_mem != nullptr) {
#if defined(_WIN32)
            VirtualFree(exec_mem, 0, MEM_RELEASE);
#elif defined(__x86_64__)
            munmap(exec_mem, exec_size);
#endif
            exec_mem = nullptr;
            exec_size = 0;
        }
        fn_table.clear();
        fn_names.clear();
        stats = {};
    }
};

NativeEngine::NativeEngine() : impl_(std::make_unique<Impl>()) {}
NativeEngine::~NativeEngine() = default;
NativeEngine::NativeEngine(NativeEngine&&) noexcept = default;
NativeEngine& NativeEngine::operator=(NativeEngine&&) noexcept = default;

bool NativeEngine::is_supported() noexcept {
    return kPlatformX64;
}

const NativeCompileStats& NativeEngine::stats() const noexcept {
    return impl_->stats;
}

bool NativeEngine::has_function(std::size_t fn_index) const noexcept {
    return fn_index < impl_->fn_table.size() && impl_->fn_table[fn_index] != nullptr;
}

bool NativeEngine::has_function(std::string_view name) const noexcept {
    for (std::size_t i = 0; i < impl_->fn_names.size(); ++i) {
        if (impl_->fn_table[i] != nullptr && impl_->fn_names[i] == name) {
            return true;
        }
    }
    return false;
}

Status NativeEngine::compile_module(const Module& module, NativeCompileStats* stats_out) {
    impl_->release();
    impl_->stats.platform_supported = kPlatformX64;

    // Require bytecode verification before native code generation.
    const Status v = verify_module(module);
    if (!v.ok()) {
        if (stats_out != nullptr) *stats_out = impl_->stats;
        return v;
    }

#if !defined(_M_X64) && !defined(__x86_64__)
    impl_->stats.functions_skipped = module.functions.size();
    if (stats_out != nullptr) *stats_out = impl_->stats;
    return Status::success();
#else
    const std::size_t n = module.functions.size();
    std::vector<bool> eligible(n, false);
    std::vector<FunctionStackAnalysis> analyses(n);

    // Step 1: Local eligibility check per function
    for (std::size_t i = 0; i < n; ++i) {
        if (i == module.entry_function) continue;
        const Function& fn = module.functions[i];
        bool ok = is_jit_type(fn.return_type, /*allow_unit=*/true);
        for (Type lt : fn.local_types) {
            if (!is_jit_type(lt, /*allow_unit=*/false)) {
                ok = false;
                break;
            }
        }
        if (ok) {
            for (const Constant& c : fn.chunk.constants()) {
                if (c.is_string()) {
                    ok = false;
                    break;
                }
            }
        }
        if (ok) {
            const auto& code = fn.chunk.code();
            std::size_t off = 0;
            while (off < code.size()) {
                const auto op = decode_opcode(code[off]);
                if (!op.has_value() || !is_jit_opcode_locally_supported(*op)) {
                    ok = false;
                    break;
                }
                off += 1 + operand_byte_width(*op);
            }
        }
        if (ok && !analyze_function_stack(module, fn, analyses[i])) {
            ok = false;
        }
        eligible[i] = ok;
    }

    // Step 2: Fixed-point transitive eligibility for CALL targets
    bool changed = true;
    while (changed) {
        changed = false;
        for (std::size_t i = 0; i < n; ++i) {
            if (!eligible[i]) continue;
            const auto& code = module.functions[i].chunk.code();
            std::size_t off = 0;
            while (off < code.size()) {
                const OpCode op = *decode_opcode(code[off]);
                if (op == OpCode::CALL) {
                    const std::uint16_t target = *module.functions[i].chunk.read_u16(off + 1);
                    if (target >= n || !eligible[target]) {
                        eligible[i] = false;
                        changed = true;
                        break;
                    }
                }
                off += 1 + operand_byte_width(op);
            }
        }
    }

    // Step 3: Emit machine code for all eligible functions into one contiguous buffer
    X64Emitter emitter;
    std::vector<std::optional<std::size_t>> fn_offsets(n, std::nullopt);

    for (std::size_t i = 0; i < n; ++i) {
        if (!eligible[i]) {
            ++impl_->stats.functions_skipped;
            continue;
        }
        emitter.align16_int3();
        const std::size_t start_off = emitter.pos();
        if (!emit_function_x64(emitter, module, i, analyses[i])) {
            ++impl_->stats.functions_skipped;
            continue;
        }
        fn_offsets[i] = start_off;
        ++impl_->stats.functions_compiled;
    }

    impl_->fn_table.assign(n, nullptr);
    impl_->fn_names.resize(n);
    for (std::size_t i = 0; i < n; ++i) {
        impl_->fn_names[i] = module.functions[i].name;
    }

    if (impl_->stats.functions_compiled == 0 || emitter.bytes().empty()) {
        if (stats_out != nullptr) *stats_out = impl_->stats;
        return Status::success();
    }

    // Step 4: Allocate RW page-aligned memory, copy bytes, flip to RX (W^X).
    const std::size_t code_bytes = emitter.bytes().size();
    const std::size_t alloc_size = (code_bytes + 4095u) & ~std::size_t{4095u};

#if defined(_WIN32)
    void* mem = VirtualAlloc(nullptr, alloc_size, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (mem == nullptr) {
        return Status::fail(ErrorCategory::Runtime, "VirtualAlloc failed for native JIT code");
    }
    std::memcpy(mem, emitter.bytes().data(), code_bytes);
    DWORD old_prot = 0;
    if (!VirtualProtect(mem, alloc_size, PAGE_EXECUTE_READ, &old_prot)) {
        VirtualFree(mem, 0, MEM_RELEASE);
        return Status::fail(ErrorCategory::Runtime, "VirtualProtect(PAGE_EXECUTE_READ) failed");
    }
    FlushInstructionCache(GetCurrentProcess(), mem, code_bytes);
#else
    void* mem = mmap(nullptr, alloc_size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (mem == MAP_FAILED) {
        return Status::fail(ErrorCategory::Runtime, "mmap failed for native JIT code");
    }
    std::memcpy(mem, emitter.bytes().data(), code_bytes);
    if (mprotect(mem, alloc_size, PROT_READ | PROT_EXEC) != 0) {
        munmap(mem, alloc_size);
        return Status::fail(ErrorCategory::Runtime, "mprotect(PROT_READ|PROT_EXEC) failed");
    }
#endif

    impl_->exec_mem = mem;
    impl_->exec_size = alloc_size;
    impl_->stats.total_machine_code_bytes = code_bytes;

    auto* base = static_cast<std::uint8_t*>(mem);
    for (std::size_t i = 0; i < n; ++i) {
        if (fn_offsets[i].has_value()) {
            impl_->fn_table[i] = base + *fn_offsets[i];
        }
    }

    if (stats_out != nullptr) *stats_out = impl_->stats;
    return Status::success();
#endif
}

HostCallResult NativeEngine::call_function(
    const Module& module,
    std::size_t fn_index,
    const std::vector<Value>& args,
    const std::vector<BorrowedViewDescriptor>& views,
    const VmOptions& options) const {
    HostCallResult res;
    if (fn_index >= module.functions.size() || !has_function(fn_index)) {
        res.status = Status::fail(
            ErrorCategory::Runtime,
            "requested function is not compiled by the native JIT backend");
        return res;
    }

    const Function& fn = module.functions[fn_index];
    if (args.size() != fn.param_types.size()) {
        res.status = Status::fail(
            ErrorCategory::Runtime,
            "native call argument count mismatch for '" + fn.name + "'");
        return res;
    }

    // Validate all view descriptors (alignment & non-null when length > 0)
    std::array<JitViewDesc, 16> stack_views{};
    std::vector<JitViewDesc> heap_views;
    JitViewDesc* view_ptr = nullptr;
    if (!views.empty()) {
        if (views.size() <= stack_views.size()) {
            view_ptr = stack_views.data();
        } else {
            heap_views.resize(views.size());
            view_ptr = heap_views.data();
        }
        for (std::size_t i = 0; i < views.size(); ++i) {
            if (views[i].length > 0) {
                if (views[i].data == nullptr) {
                    res.status = Status::fail(
                        ErrorCategory::Runtime,
                        "borrowed view has null pointer with non-zero length");
                    return res;
                }
                if ((reinterpret_cast<std::uintptr_t>(views[i].data) & 7u) != 0u) {
                    res.status = Status::fail(
                        ErrorCategory::Runtime,
                        "borrowed view pointer is not 8-byte aligned");
                    return res;
                }
            }
            view_ptr[i] = JitViewDesc{views[i].data, static_cast<std::uint64_t>(views[i].length)};
        }
    }

    // Validate argument types and encode into contiguous int64_t buffer
    std::array<std::int64_t, 16> stack_args{};
    std::vector<std::int64_t> heap_args;
    std::int64_t* arg_ptr = nullptr;
    if (!args.empty()) {
        if (args.size() <= stack_args.size()) {
            arg_ptr = stack_args.data();
        } else {
            heap_args.resize(args.size());
            arg_ptr = heap_args.data();
        }
        for (std::size_t i = 0; i < args.size(); ++i) {
            if (!value_matches_type(args[i], fn.param_types[i])) {
                res.status = Status::fail(
                    ErrorCategory::Runtime,
                    "native call argument " + std::to_string(i + 1) + " type mismatch for '" +
                        fn.name + "'");
                return res;
            }
            if (args[i].is_view()) {
                const auto desc_idx = args[i].as_view().descriptor_index;
                if (desc_idx >= views.size() || views[desc_idx].kind != args[i].as_view().kind) {
                    res.status = Status::fail(
                        ErrorCategory::Runtime,
                        "native call borrowed view descriptor index or kind mismatch");
                    return res;
                }
            }
            arg_ptr[i] = encode_arg_bits(args[i]);
        }
    }

    JitExecContext ctx;
    ctx.views = view_ptr;
    ctx.fn_table = impl_->fn_table.data();
    ctx.ret_bits = 0;
    ctx.budget_remaining = (options.max_instructions.has_value() && *options.max_instructions > 0)
                               ? *options.max_instructions
                               : std::numeric_limits<std::uint64_t>::max();
    ctx.frame_depth = 0;
    ctx.max_frame_depth = static_cast<std::uint32_t>(
        std::min<std::size_t>(options.max_frame_depth, 4096u));

    auto entry_fn = reinterpret_cast<JitFnPtr>(
        reinterpret_cast<std::uintptr_t>(impl_->fn_table[fn_index]));
    const std::int32_t trap_code = entry_fn(&ctx, arg_ptr);

    res.profile.borrowed_views_bound = views.size();
    res.profile.vm_heap_allocations = 0;
    res.profile.vm_heap_bytes_allocated = 0;
    res.profile.vm_peak_live_bytes = 0;
    res.profile.gc_collections = 0;
    res.profile.gc_total_pause_ms = 0.0;
    res.profile.gc_max_pause_ms = 0.0;
    if (options.max_instructions.has_value() && *options.max_instructions > 0) {
        const std::uint64_t start = *options.max_instructions;
        res.profile.instructions_executed =
            (ctx.budget_remaining <= start) ? (start - ctx.budget_remaining) : start;
    }

    if (trap_code != 0) {
        const auto trap = static_cast<JitTrap>(trap_code);
        std::optional<SourceSpan> span;
        std::vector<StackFrameTrace> trace;
        if (ctx.error_fn_index < module.functions.size()) {
            const Function& err_fn = module.functions[ctx.error_fn_index];
            span = err_fn.chunk.lookup_span(ctx.error_bc_offset);
            trace.push_back(StackFrameTrace{err_fn.name, ctx.error_bc_offset, span});
        }
        res.status = Status::fail(
            ErrorCategory::Runtime,
            trap_message(trap),
            ctx.error_bc_offset,
            span,
            std::move(trace));
        return res;
    }

    if (!fn.return_type.is_unit()) {
        res.return_value = decode_return_value(ctx.ret_bits, fn.return_type);
    }
    res.status = Status::success();
    return res;
}

} // namespace tavs
