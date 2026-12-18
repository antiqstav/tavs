#include "frontend/lexer.hpp"

#include <iomanip>
#include <sstream>

namespace tavs {

namespace {

constexpr std::size_t kMaxLexErrors = 20;

constexpr bool is_ascii_digit(char ch) noexcept {
    return ch >= '0' && ch <= '9';
}

constexpr bool is_ident_start(char ch) noexcept {
    return (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || ch == '_';
}

constexpr bool is_ident_continue(char ch) noexcept {
    return is_ident_start(ch) || is_ascii_digit(ch);
}

constexpr bool is_whitespace(char ch) noexcept {
    return ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n';
}

TokenKind classify_word(std::string_view word) noexcept {
    if (word == "fn")       return TokenKind::KwFn;
    if (word == "let")      return TokenKind::KwLet;
    if (word == "print")    return TokenKind::KwPrint;
    if (word == "return")   return TokenKind::KwReturn;
    if (word == "true")     return TokenKind::KwTrue;
    if (word == "false")    return TokenKind::KwFalse;
    if (word == "if")       return TokenKind::KwIf;
    if (word == "else")     return TokenKind::KwElse;
    if (word == "while")    return TokenKind::KwWhile;
    if (word == "break")    return TokenKind::KwBreak;
    if (word == "continue") return TokenKind::KwContinue;
    if (word == "int")      return TokenKind::KwInt;
    if (word == "bool")     return TokenKind::KwBool;
    if (word == "string")   return TokenKind::KwString;
    if (word == "dec")      return TokenKind::KwDec;
    if (word == "f64")      return TokenKind::KwF64;
    if (word == "view")     return TokenKind::KwView;
    if (word == "unit")     return TokenKind::KwUnit;
    if (word == "export")   return TokenKind::KwExport;
    if (word == "import")   return TokenKind::KwImport;
    return TokenKind::Identifier;
}

std::string describe_bad_char(char ch) {
    const auto byte = static_cast<unsigned char>(ch);
    std::ostringstream out;
    if (byte >= 0x20 && byte <= 0x7E) {
        out << "unexpected character '" << ch << "'";
    } else {
        out << "unexpected byte 0x"
            << std::hex << std::uppercase << std::setw(2) << std::setfill('0')
            << static_cast<unsigned>(byte);
    }
    return out.str();
}

} // namespace

LexResult lex(const SourceFile& source) {
    LexResult result;
    const std::string& text = source.text();
    const std::size_t n = text.size();
    std::size_t pos = 0;

    auto record_error = [&](SourceSpan span, std::string message) {
        if (result.errors.size() < kMaxLexErrors) {
            result.errors.push_back(Diagnostic{
                ErrorCategory::Lexical,
                std::move(message),
                std::nullopt,
                span,
                {},
            });
            if (!result.error.has_value()) {
                result.error = result.errors.front();
            }
        }
    };

    while (pos < n) {
        const char ch = text[pos];

        if (is_whitespace(ch)) {
            ++pos;
            continue;
        }

        // '//' line comments skip until newline or EOF
        if (ch == '/' && pos + 1 < n && text[pos + 1] == '/') {
            pos += 2;
            while (pos < n && text[pos] != '\n') {
                ++pos;
            }
            continue;
        }

        // Function attribute '@noalloc' (bare '@' remains a lexical error)
        if (ch == '@' && pos + 8 <= n && text.compare(pos, 8, "@noalloc") == 0 &&
            (pos + 8 == n || !is_ident_continue(text[pos + 8]))) {
            result.tokens.push_back(Token{
                TokenKind::AttrNoAlloc,
                "@noalloc",
                SourceSpan{pos, 8},
            });
            pos += 8;
            continue;
        }

        // String literals with standard escapes (\n, \r, \t, \\, \")
        if (ch == '"') {
            const std::size_t start = pos++;
            std::string decoded;
            bool closed = false;
            bool had_bad_escape = false;
            while (pos < n) {
                const char sc = text[pos];
                if (sc == '"') {
                    ++pos;
                    closed = true;
                    break;
                }
                if (sc == '\n') {
                    break;
                }
                if (sc == '\\') {
                    const std::size_t esc_pos = pos++;
                    if (pos >= n || text[pos] == '\n') {
                        break;
                    }
                    const char esc = text[pos++];
                    switch (esc) {
                        case 'n':  decoded.push_back('\n'); break;
                        case 'r':  decoded.push_back('\r'); break;
                        case 't':  decoded.push_back('\t'); break;
                        case '\\': decoded.push_back('\\'); break;
                        case '"':  decoded.push_back('"'); break;
                        default:
                            had_bad_escape = true;
                            record_error(
                                SourceSpan{esc_pos, 2},
                                std::string("unknown escape sequence '\\") + esc + "'");
                            break;
                    }
                } else {
                    decoded.push_back(sc);
                    ++pos;
                }
            }
            if (!closed) {
                record_error(SourceSpan{start, pos - start}, "unterminated string literal");
            } else if (!had_bad_escape) {
                result.tokens.push_back(Token{
                    TokenKind::StringLiteral,
                    std::move(decoded),
                    SourceSpan{start, pos - start},
                });
            }
            continue;
        }

        // Numeric literals: int (`123`), dec (`12.34d` / `100d`), f64 (`12.34` / `1e-5`)
        if (is_ascii_digit(ch)) {
            const std::size_t start = pos;
            while (pos < n && is_ascii_digit(text[pos])) {
                ++pos;
            }
            bool has_dot = false;
            if (pos + 1 < n && text[pos] == '.' && is_ascii_digit(text[pos + 1])) {
                has_dot = true;
                ++pos;
                while (pos < n && is_ascii_digit(text[pos])) {
                    ++pos;
                }
            }

            // Decimal literal suffix 'd' (cannot combine with exponent)
            if (pos < n && text[pos] == 'd' &&
                (pos + 1 == n || !is_ident_continue(text[pos + 1]))) {
                const std::size_t digits_len = pos - start;
                ++pos; // consume 'd'
                result.tokens.push_back(Token{
                    TokenKind::DecimalLiteral,
                    text.substr(start, digits_len),
                    SourceSpan{start, pos - start},
                });
                continue;
            }

            bool has_exp = false;
            if (pos < n && (text[pos] == 'e' || text[pos] == 'E')) {
                std::size_t exp_pos = pos + 1;
                if (exp_pos < n && (text[exp_pos] == '+' || text[exp_pos] == '-')) {
                    ++exp_pos;
                }
                if (exp_pos < n && is_ascii_digit(text[exp_pos])) {
                    has_exp = true;
                    pos = exp_pos;
                    while (pos < n && is_ascii_digit(text[pos])) {
                        ++pos;
                    }
                }
            }

            const TokenKind num_kind =
                (has_dot || has_exp) ? TokenKind::FloatLiteral : TokenKind::Integer;
            result.tokens.push_back(Token{
                num_kind,
                text.substr(start, pos - start),
                SourceSpan{start, pos - start},
            });
            continue;
        }

        // ASCII identifiers and keywords
        if (is_ident_start(ch)) {
            const std::size_t start = pos;
            while (pos < n && is_ident_continue(text[pos])) {
                ++pos;
            }
            std::string word = text.substr(start, pos - start);
            const TokenKind kind = classify_word(word);
            result.tokens.push_back(Token{
                kind,
                std::move(word),
                SourceSpan{start, pos - start},
            });
            continue;
        }

        const std::size_t start = pos;
        const bool has_next = (pos + 1 < n);
        const char next = has_next ? text[pos + 1] : '\0';

        if (ch == '=' && next == '=') {
            pos += 2;
            result.tokens.push_back(Token{TokenKind::EqualEqual, "==", SourceSpan{start, 2}});
            continue;
        }
        if (ch == '!' && next == '=') {
            pos += 2;
            result.tokens.push_back(Token{TokenKind::BangEqual, "!=", SourceSpan{start, 2}});
            continue;
        }
        if (ch == '<' && next == '=') {
            pos += 2;
            result.tokens.push_back(Token{TokenKind::LessEqual, "<=", SourceSpan{start, 2}});
            continue;
        }
        if (ch == '>' && next == '=') {
            pos += 2;
            result.tokens.push_back(Token{TokenKind::GreaterEqual, ">=", SourceSpan{start, 2}});
            continue;
        }
        if (ch == '&' && next == '&') {
            pos += 2;
            result.tokens.push_back(Token{TokenKind::AmpAmp, "&&", SourceSpan{start, 2}});
            continue;
        }
        if (ch == '|' && next == '|') {
            pos += 2;
            result.tokens.push_back(Token{TokenKind::PipePipe, "||", SourceSpan{start, 2}});
            continue;
        }
        if (ch == '-' && next == '>') {
            pos += 2;
            result.tokens.push_back(Token{TokenKind::Arrow, "->", SourceSpan{start, 2}});
            continue;
        }

        std::optional<TokenKind> single_kind;
        switch (ch) {
            case '(': single_kind = TokenKind::LParen; break;
            case ')': single_kind = TokenKind::RParen; break;
            case '{': single_kind = TokenKind::LBrace; break;
            case '}': single_kind = TokenKind::RBrace; break;
            case '[': single_kind = TokenKind::LBracket; break;
            case ']': single_kind = TokenKind::RBracket; break;
            case ',': single_kind = TokenKind::Comma; break;
            case ':': single_kind = TokenKind::Colon; break;
            case ';': single_kind = TokenKind::Semicolon; break;
            case '+': single_kind = TokenKind::Plus; break;
            case '-': single_kind = TokenKind::Minus; break;
            case '*': single_kind = TokenKind::Star; break;
            case '/': single_kind = TokenKind::Slash; break;
            case '%': single_kind = TokenKind::Percent; break;
            case '=': single_kind = TokenKind::Equal; break;
            case '!': single_kind = TokenKind::Bang; break;
            case '<': single_kind = TokenKind::Less; break;
            case '>': single_kind = TokenKind::Greater; break;
            default: break;
        }

        if (single_kind.has_value()) {
            ++pos;
            result.tokens.push_back(Token{
                *single_kind,
                text.substr(start, 1),
                SourceSpan{start, 1},
            });
            continue;
        }

        ++pos;
        record_error(SourceSpan{start, 1}, describe_bad_char(ch));
        if (result.errors.size() >= kMaxLexErrors) {
            break;
        }
    }

    result.tokens.push_back(Token{
        TokenKind::Eof,
        "",
        SourceSpan{n, 0},
    });
    return result;
}

} // namespace tavs
