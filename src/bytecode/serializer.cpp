#include "bytecode/serializer.hpp"

#include <bit>
#include <filesystem>
#include <fstream>
#include <limits>
#include <string>

namespace tavs {

namespace {

constexpr std::uint8_t kBaseTagInt = 0x00;
constexpr std::uint8_t kBaseTagBool = 0x01;
constexpr std::uint8_t kBaseTagUnit = 0x02;
constexpr std::uint8_t kBaseTagString = 0x03;

constexpr std::uint8_t kConstTagInt = 0x00;
constexpr std::uint8_t kConstTagBool = 0x01;
constexpr std::uint8_t kConstTagString = 0x02;

std::string sanitize_source_name(const std::string& raw) {
    if (raw.empty()) {
        return {};
    }
    std::filesystem::path p(raw);
    if (p.is_absolute()) {
        return p.filename().string();
    }
    return p.generic_string();
}

std::uint8_t encode_base_tag(BaseType b) noexcept {
    switch (b) {
        case BaseType::Int:    return kBaseTagInt;
        case BaseType::Bool:   return kBaseTagBool;
        case BaseType::Unit:   return kBaseTagUnit;
        case BaseType::String: return kBaseTagString;
    }
    return 0xFF;
}

std::optional<Type> decode_type(std::uint8_t base_tag,
                                std::uint8_t array_depth,
                                bool allow_unit) noexcept {
    if (array_depth > Type::kMaxArrayDepth) {
        return std::nullopt;
    }
    BaseType base = BaseType::Int;
    switch (base_tag) {
        case kBaseTagInt:    base = BaseType::Int; break;
        case kBaseTagBool:   base = BaseType::Bool; break;
        case kBaseTagString: base = BaseType::String; break;
        case kBaseTagUnit:
            if (!allow_unit || array_depth != 0) {
                return std::nullopt;
            }
            base = BaseType::Unit;
            break;
        default:
            return std::nullopt;
    }
    return Type{base, array_depth};
}

class ByteWriter {
public:
    void write_u8(std::uint8_t v) { bytes_.push_back(v); }

    void write_u16(std::uint16_t v) {
        bytes_.push_back(static_cast<std::uint8_t>(v & 0xFFu));
        bytes_.push_back(static_cast<std::uint8_t>((v >> 8u) & 0xFFu));
    }

    void write_u32(std::uint32_t v) {
        bytes_.push_back(static_cast<std::uint8_t>(v & 0xFFu));
        bytes_.push_back(static_cast<std::uint8_t>((v >> 8u) & 0xFFu));
        bytes_.push_back(static_cast<std::uint8_t>((v >> 16u) & 0xFFu));
        bytes_.push_back(static_cast<std::uint8_t>((v >> 24u) & 0xFFu));
    }

    void write_i64(std::int64_t v) {
        const auto bits = std::bit_cast<std::uint64_t>(v);
        for (unsigned shift = 0; shift < 64; shift += 8) {
            bytes_.push_back(static_cast<std::uint8_t>((bits >> shift) & 0xFFu));
        }
    }

    void write_type(Type t) {
        write_u8(encode_base_tag(t.base));
        write_u8(t.array_depth);
    }

    void write_bytes(const std::uint8_t* data, std::size_t len) {
        bytes_.insert(bytes_.end(), data, data + len);
    }

    void write_string(const std::string& s) {
        write_u32(static_cast<std::uint32_t>(s.size()));
        for (char ch : s) {
            bytes_.push_back(static_cast<std::uint8_t>(static_cast<unsigned char>(ch)));
        }
    }

    std::vector<std::uint8_t> take() noexcept { return std::move(bytes_); }

private:
    std::vector<std::uint8_t> bytes_;
};

class ByteReader {
public:
    explicit ByteReader(const std::vector<std::uint8_t>& bytes) : bytes_(bytes) {}

    [[nodiscard]] std::size_t pos() const noexcept { return pos_; }
    [[nodiscard]] std::size_t remaining() const noexcept { return bytes_.size() - pos_; }
    [[nodiscard]] bool has(std::size_t count) const noexcept { return count <= remaining(); }

    [[nodiscard]] std::optional<std::uint8_t> read_u8() noexcept {
        if (!has(1)) return std::nullopt;
        return bytes_[pos_++];
    }

    [[nodiscard]] std::optional<std::uint16_t> read_u16() noexcept {
        if (!has(2)) return std::nullopt;
        const auto b0 = static_cast<std::uint16_t>(bytes_[pos_++]);
        const auto b1 = static_cast<std::uint16_t>(bytes_[pos_++]);
        return static_cast<std::uint16_t>(b0 | static_cast<std::uint16_t>(b1 << 8u));
    }

    [[nodiscard]] std::optional<std::uint32_t> read_u32() noexcept {
        if (!has(4)) return std::nullopt;
        const auto b0 = static_cast<std::uint32_t>(bytes_[pos_++]);
        const auto b1 = static_cast<std::uint32_t>(bytes_[pos_++]);
        const auto b2 = static_cast<std::uint32_t>(bytes_[pos_++]);
        const auto b3 = static_cast<std::uint32_t>(bytes_[pos_++]);
        return b0 | (b1 << 8u) | (b2 << 16u) | (b3 << 24u);
    }

    [[nodiscard]] std::optional<std::int64_t> read_i64() noexcept {
        if (!has(8)) return std::nullopt;
        std::uint64_t bits = 0;
        for (unsigned shift = 0; shift < 64; shift += 8) {
            bits |= static_cast<std::uint64_t>(bytes_[pos_++]) << shift;
        }
        return std::bit_cast<std::int64_t>(bits);
    }

    [[nodiscard]] std::optional<Type> read_type(bool allow_unit) noexcept {
        const auto base_tag = read_u8();
        const auto depth = read_u8();
        if (!base_tag.has_value() || !depth.has_value()) {
            return std::nullopt;
        }
        return decode_type(*base_tag, *depth, allow_unit);
    }

    [[nodiscard]] std::optional<std::vector<std::uint8_t>> read_bytes(std::size_t count) {
        if (!has(count)) return std::nullopt;
        std::vector<std::uint8_t> out(bytes_.begin() + static_cast<std::ptrdiff_t>(pos_),
                                      bytes_.begin() + static_cast<std::ptrdiff_t>(pos_ + count));
        pos_ += count;
        return out;
    }

    [[nodiscard]] std::optional<std::string> read_string(std::size_t max_len) {
        const auto len = read_u32();
        if (!len.has_value() || *len > max_len || !has(*len)) {
            return std::nullopt;
        }
        std::string s(reinterpret_cast<const char*>(bytes_.data() + pos_), *len);
        pos_ += *len;
        return s;
    }

private:
    const std::vector<std::uint8_t>& bytes_;
    std::size_t pos_ = 0;
};

DeserializeResult fail_decode(std::string message, std::size_t offset) {
    return DeserializeResult{
        std::nullopt,
        Diagnostic{ErrorCategory::BytecodeValidation, std::move(message), offset, std::nullopt, {}},
    };
}

SerializeResult fail_encode(std::string message) {
    return SerializeResult{
        std::nullopt,
        Diagnostic{ErrorCategory::BytecodeValidation, std::move(message), std::nullopt, std::nullopt, {}},
    };
}

} // namespace

SerializeResult serialize_module(const Module& module, SerializeOptions options) {
    if (module.functions.empty() || module.functions.size() > Module::kMaxFunctions) {
        return fail_encode("invalid function count in module");
    }
    if (module.entry_function >= module.functions.size()) {
        return fail_encode("entry function index out of bounds");
    }

    ByteWriter w;
    // Header (16 bytes)
    w.write_bytes(tbc::kMagic, 4);
    w.write_u16(tbc::kVersionMajor);
    w.write_u16(tbc::kVersionMinor);
    const std::uint32_t flags = options.include_debug ? tbc::kFlagHasDebugInfo : 0u;
    w.write_u32(flags);
    w.write_u16(module.entry_function);
    w.write_u16(0); // reserved

    // Functions
    w.write_u32(static_cast<std::uint32_t>(module.functions.size()));
    for (const Function& fn : module.functions) {
        if (fn.local_types.size() != fn.chunk.local_count()) {
            return fail_encode("function local_types size does not match chunk local_count");
        }
        if (fn.param_types.size() > fn.local_types.size() ||
            fn.local_types.size() > Chunk::kMaxLocals) {
            return fail_encode("invalid function parameter/local slot counts");
        }
        if (fn.chunk.constants().size() > Chunk::kMaxConstants) {
            return fail_encode("function constant count exceeds limit");
        }
        if (fn.chunk.code().empty() || fn.chunk.code().size() > tbc::kMaxCodeBytes) {
            return fail_encode("function bytecode size out of valid range");
        }

        w.write_type(fn.return_type);
        w.write_u32(static_cast<std::uint32_t>(fn.param_types.size()));
        w.write_u32(static_cast<std::uint32_t>(fn.local_types.size()));
        for (Type lt : fn.local_types) {
            if (lt.is_unit()) {
                return fail_encode("local/parameter slot cannot have type unit");
            }
            w.write_type(lt);
        }

        w.write_u32(static_cast<std::uint32_t>(fn.chunk.constants().size()));
        for (const Constant& c : fn.chunk.constants()) {
            if (c.is_int()) {
                w.write_u8(kConstTagInt);
                w.write_i64(c.as_int());
            } else if (c.is_bool()) {
                w.write_u8(kConstTagBool);
                w.write_u8(c.as_bool() ? 0x01u : 0x00u);
            } else if (c.is_string()) {
                if (c.as_string().size() > tbc::kMaxStringConstantBytes) {
                    return fail_encode("string constant exceeds 4 MiB limit");
                }
                w.write_u8(kConstTagString);
                w.write_string(c.as_string());
            } else {
                return fail_encode("unsupported constant value kind");
            }
        }

        const auto& code = fn.chunk.code();
        w.write_u32(static_cast<std::uint32_t>(code.size()));
        w.write_bytes(code.data(), code.size());
    }

    // Optional debug section
    if (options.include_debug) {
        const std::string clean_source = sanitize_source_name(module.source_name);
        if (clean_source.size() > tbc::kMaxSourceNameBytes) {
            return fail_encode("source name exceeds maximum debug string length");
        }
        w.write_string(clean_source);

        for (const Function& fn : module.functions) {
            if (fn.name.size() > tbc::kMaxFunctionNameBytes) {
                return fail_encode("function name exceeds maximum debug string length");
            }
            w.write_string(fn.name);

            const auto& spans = fn.chunk.spans();
            if (spans.size() > fn.chunk.code().size()) {
                return fail_encode("debug span count exceeds code size");
            }
            w.write_u32(static_cast<std::uint32_t>(spans.size()));
            for (const auto& entry : spans) {
                if (entry.offset > std::numeric_limits<std::uint32_t>::max() ||
                    entry.span.offset > std::numeric_limits<std::uint32_t>::max() ||
                    entry.span.length > std::numeric_limits<std::uint32_t>::max()) {
                    return fail_encode("debug span offset exceeds 32-bit encoding");
                }
                w.write_u32(static_cast<std::uint32_t>(entry.offset));
                w.write_u32(static_cast<std::uint32_t>(entry.span.offset));
                w.write_u32(static_cast<std::uint32_t>(entry.span.length));
            }
        }
    }

    std::vector<std::uint8_t> out = w.take();
    if (out.size() > tbc::kMaxFileBytes) {
        return fail_encode("serialized bytecode exceeds maximum file size (32 MiB)");
    }
    return SerializeResult{std::move(out), std::nullopt};
}

DeserializeResult deserialize_module(const std::vector<std::uint8_t>& bytes) {
    if (bytes.size() > tbc::kMaxFileBytes) {
        return fail_decode("bytecode file exceeds maximum size limit (32 MiB)", 0);
    }

    ByteReader r(bytes);
    if (!r.has(16)) {
        return fail_decode("truncated .tbc header (expected at least 16 bytes)", r.pos());
    }

    for (std::size_t i = 0; i < 4; ++i) {
        const auto b = r.read_u8();
        if (!b.has_value() || *b != tbc::kMagic[i]) {
            return fail_decode("invalid .tbc magic signature", i);
        }
    }

    const auto major = r.read_u16();
    const auto minor = r.read_u16();
    if (!major.has_value() || !minor.has_value() ||
        *major != tbc::kVersionMajor || *minor != tbc::kVersionMinor) {
        return fail_decode(
            "unsupported .tbc format version " +
                std::to_string(major.value_or(0)) + "." + std::to_string(minor.value_or(0)) +
                " (expected 2.0)",
            4);
    }

    const auto flags = r.read_u32();
    const auto entry_fn = r.read_u16();
    const auto reserved = r.read_u16();
    if (!flags.has_value() || !entry_fn.has_value() || !reserved.has_value()) {
        return fail_decode("truncated .tbc header", r.pos());
    }
    if ((*flags & ~tbc::kKnownFlagsMask) != 0u) {
        return fail_decode("unknown .tbc header flags", 8);
    }
    if (*reserved != 0u) {
        return fail_decode("non-zero reserved header field", 14);
    }

    const std::size_t fn_count_pos = r.pos();
    const auto fn_count = r.read_u32();
    if (!fn_count.has_value()) {
        return fail_decode("truncated function count", fn_count_pos);
    }
    if (*fn_count == 0u || *fn_count > Module::kMaxFunctions) {
        return fail_decode("invalid function count: " + std::to_string(*fn_count), fn_count_pos);
    }
    if (*entry_fn >= *fn_count) {
        return fail_decode("entry function index out of bounds", 12);
    }

    // Each function requires at least 19 bytes (2-byte ret type + 4 u32 counts + 1 code byte).
    if (!r.has(static_cast<std::size_t>(*fn_count) * 19u)) {
        return fail_decode("claimed function count exceeds remaining file bytes", fn_count_pos);
    }

    Module mod;
    mod.entry_function = *entry_fn;
    mod.functions.reserve(*fn_count);

    for (std::uint32_t fi = 0; fi < *fn_count; ++fi) {
        Function fn;
        fn.name = (fi == *entry_fn) ? "<entry>" : ("fn_" + std::to_string(fi));

        const std::size_t ret_pos = r.pos();
        const auto ret_type = r.read_type(/*allow_unit=*/true);
        if (!ret_type.has_value()) {
            return fail_decode("invalid or truncated function return type", ret_pos);
        }
        fn.return_type = *ret_type;

        const std::size_t counts_pos = r.pos();
        const auto param_count = r.read_u32();
        const auto local_count = r.read_u32();
        if (!param_count.has_value() || !local_count.has_value()) {
            return fail_decode("truncated parameter/local counts", counts_pos);
        }
        if (*local_count > Chunk::kMaxLocals || *param_count > *local_count) {
            return fail_decode("invalid parameter/local slot counts", counts_pos);
        }
        if (!r.has(static_cast<std::size_t>(*local_count) * 2u)) {
            return fail_decode("local type table exceeds remaining bytes", r.pos());
        }

        fn.local_types.reserve(*local_count);
        fn.param_types.reserve(*param_count);
        for (std::uint32_t li = 0; li < *local_count; ++li) {
            const std::size_t lt_pos = r.pos();
            const auto lt = r.read_type(/*allow_unit=*/false);
            if (!lt.has_value()) {
                return fail_decode("invalid local/parameter type tag", lt_pos);
            }
            fn.local_types.push_back(*lt);
            if (li < *param_count) {
                fn.param_types.push_back(*lt);
            }
        }
        fn.chunk.set_local_count(*local_count);

        const std::size_t const_pos = r.pos();
        const auto const_count = r.read_u32();
        if (!const_count.has_value()) {
            return fail_decode("truncated constant count", const_pos);
        }
        if (*const_count > Chunk::kMaxConstants ||
            !r.has(static_cast<std::size_t>(*const_count) * 2u)) {
            return fail_decode("constant count out of bounds or exceeds remaining bytes", const_pos);
        }

        std::vector<Constant> constants;
        constants.reserve(*const_count);
        for (std::uint32_t ci = 0; ci < *const_count; ++ci) {
            const std::size_t tag_pos = r.pos();
            const auto tag = r.read_u8();
            if (!tag.has_value()) {
                return fail_decode("truncated constant tag", tag_pos);
            }
            if (*tag == kConstTagInt) {
                const auto val = r.read_i64();
                if (!val.has_value()) {
                    return fail_decode("truncated int constant", r.pos());
                }
                constants.push_back(Constant::from_int(*val));
            } else if (*tag == kConstTagBool) {
                const std::size_t bpos = r.pos();
                const auto bv = r.read_u8();
                if (!bv.has_value()) {
                    return fail_decode("truncated bool constant", bpos);
                }
                if (*bv != 0x00u && *bv != 0x01u) {
                    return fail_decode("invalid bool constant encoding (must be 0 or 1)", bpos);
                }
                constants.push_back(Constant::from_bool(*bv == 0x01u));
            } else if (*tag == kConstTagString) {
                const std::size_t spos = r.pos();
                auto str = r.read_string(tbc::kMaxStringConstantBytes);
                if (!str.has_value()) {
                    return fail_decode("invalid or truncated string constant", spos);
                }
                constants.push_back(Constant::from_string(std::move(*str)));
            } else {
                return fail_decode("unknown constant type tag", tag_pos);
            }
        }
        fn.chunk.set_constants(std::move(constants));

        const std::size_t code_len_pos = r.pos();
        const auto code_len = r.read_u32();
        if (!code_len.has_value()) {
            return fail_decode("truncated code length", code_len_pos);
        }
        if (*code_len == 0u || *code_len > tbc::kMaxCodeBytes || !r.has(*code_len)) {
            return fail_decode("invalid or truncated code section", code_len_pos);
        }
        auto code_bytes = r.read_bytes(*code_len);
        if (!code_bytes.has_value()) {
            return fail_decode("truncated code bytes", code_len_pos);
        }
        fn.chunk.set_code(std::move(*code_bytes));

        mod.functions.push_back(std::move(fn));
    }

    if ((*flags & tbc::kFlagHasDebugInfo) != 0u) {
        const std::size_t src_pos = r.pos();
        auto src_name = r.read_string(tbc::kMaxSourceNameBytes);
        if (!src_name.has_value()) {
            return fail_decode("invalid or truncated debug source name", src_pos);
        }
        mod.source_name = std::move(*src_name);

        for (Function& fn : mod.functions) {
            const std::size_t name_pos = r.pos();
            auto fn_name = r.read_string(tbc::kMaxFunctionNameBytes);
            if (!fn_name.has_value()) {
                return fail_decode("invalid or truncated debug function name", name_pos);
            }
            if (!fn_name->empty()) {
                fn.name = std::move(*fn_name);
            }

            const std::size_t span_pos = r.pos();
            const auto span_count = r.read_u32();
            if (!span_count.has_value()) {
                return fail_decode("truncated debug span count", span_pos);
            }
            if (*span_count > fn.chunk.code().size() ||
                !r.has(static_cast<std::size_t>(*span_count) * 12u)) {
                return fail_decode("invalid or truncated debug span table", span_pos);
            }

            std::vector<BytecodeSpanEntry> spans;
            spans.reserve(*span_count);
            for (std::uint32_t si = 0; si < *span_count; ++si) {
                const auto bc_off = r.read_u32();
                const auto src_off = r.read_u32();
                const auto src_len = r.read_u32();
                if (!bc_off.has_value() || !src_off.has_value() || !src_len.has_value()) {
                    return fail_decode("truncated debug span entry", r.pos());
                }
                if (*bc_off >= fn.chunk.code().size()) {
                    return fail_decode("debug span bytecode offset out of bounds", r.pos());
                }
                if (!spans.empty() && *bc_off <= spans.back().offset) {
                    return fail_decode("debug span offsets must be strictly increasing", r.pos());
                }
                spans.push_back(BytecodeSpanEntry{
                    *bc_off,
                    SourceSpan{*src_off, *src_len},
                });
            }
            fn.chunk.set_spans(std::move(spans));
        }
    }

    if (r.remaining() != 0) {
        return fail_decode(
            "unexpected trailing bytes at end of .tbc file (" +
                std::to_string(r.remaining()) + " byte(s))",
            r.pos());
    }

    return DeserializeResult{std::move(mod), std::nullopt};
}

Status write_binary_file(const std::string& path, const std::vector<std::uint8_t>& bytes) {
    std::ofstream file(path, std::ios::binary | std::ios::trunc);
    if (!file) {
        return Status::fail(
            ErrorCategory::BytecodeValidation,
            "could not open output file '" + path + "' for writing");
    }
    if (!bytes.empty()) {
        file.write(reinterpret_cast<const char*>(bytes.data()),
                   static_cast<std::streamsize>(bytes.size()));
    }
    if (!file) {
        return Status::fail(
            ErrorCategory::BytecodeValidation,
            "failed while writing output file '" + path + "'");
    }
    return Status::success();
}

std::optional<std::vector<std::uint8_t>> read_binary_file(
    const std::string& path,
    std::string& error_out) {
    std::ifstream file(path, std::ios::binary | std::ios::ate);
    if (!file) {
        error_out = "could not open bytecode file '" + path + "'";
        return std::nullopt;
    }

    const std::streampos end_pos = file.tellg();
    if (end_pos < 0) {
        error_out = "could not determine size of bytecode file '" + path + "'";
        return std::nullopt;
    }

    const auto size = static_cast<std::size_t>(end_pos);
    if (size > tbc::kMaxFileBytes) {
        error_out = "bytecode file '" + path + "' exceeds 32 MiB limit";
        return std::nullopt;
    }

    file.seekg(0, std::ios::beg);
    std::vector<std::uint8_t> buffer(size);
    if (size > 0) {
        file.read(reinterpret_cast<char*>(buffer.data()), static_cast<std::streamsize>(size));
        if (!file) {
            error_out = "failed while reading bytecode file '" + path + "'";
            return std::nullopt;
        }
    }
    return buffer;
}

} // namespace tavs
