#pragma once

#include "common/source.hpp"

#include <string>
#include <string_view>

namespace tavs {

enum class TokenKind {
    // Literals & identifiers
    Integer,
    DecimalLiteral, // e.g. 12.34d, 0.0005d, 100d
    FloatLiteral,   // e.g. 3.14, 1e-5
    StringLiteral,
    Identifier,

    // Keywords & attributes
    KwFn,
    KwLet,
    KwPrint,
    KwReturn,
    KwTrue,
    KwFalse,
    KwIf,
    KwElse,
    KwWhile,
    KwBreak,
    KwContinue,
    KwInt,
    KwBool,
    KwString,
    KwDec,
    KwF64,
    KwView,
    KwUnit,
    KwExport,
    KwImport,
    AttrNoAlloc, // @noalloc

    // Delimiters
    LParen,
    RParen,
    LBrace,
    RBrace,
    LBracket,
    RBracket,
    Comma,
    Colon,
    Semicolon,
    Arrow,

    // Operators
    Plus,
    Minus,
    Star,
    Slash,
    Percent,
    Equal,
    EqualEqual,
    Bang,
    BangEqual,
    Less,
    LessEqual,
    Greater,
    GreaterEqual,
    AmpAmp,
    PipePipe,

    Eof,
};

struct Token {
    TokenKind kind = TokenKind::Eof;
    std::string lexeme;
    SourceSpan span{};
};

[[nodiscard]] constexpr std::string_view token_kind_name(TokenKind kind) noexcept {
    switch (kind) {
        case TokenKind::Integer:        return "integer";
        case TokenKind::DecimalLiteral: return "decimal literal";
        case TokenKind::FloatLiteral:   return "float literal";
        case TokenKind::StringLiteral:  return "string";
        case TokenKind::Identifier:     return "identifier";
        case TokenKind::KwFn:           return "'fn'";
        case TokenKind::KwLet:          return "'let'";
        case TokenKind::KwPrint:        return "'print'";
        case TokenKind::KwReturn:       return "'return'";
        case TokenKind::KwTrue:         return "'true'";
        case TokenKind::KwFalse:        return "'false'";
        case TokenKind::KwIf:           return "'if'";
        case TokenKind::KwElse:         return "'else'";
        case TokenKind::KwWhile:        return "'while'";
        case TokenKind::KwBreak:        return "'break'";
        case TokenKind::KwContinue:     return "'continue'";
        case TokenKind::KwInt:          return "'int'";
        case TokenKind::KwBool:         return "'bool'";
        case TokenKind::KwString:       return "'string'";
        case TokenKind::KwDec:          return "'dec'";
        case TokenKind::KwF64:          return "'f64'";
        case TokenKind::KwView:         return "'view'";
        case TokenKind::KwUnit:         return "'unit'";
        case TokenKind::KwExport:       return "'export'";
        case TokenKind::KwImport:       return "'import'";
        case TokenKind::AttrNoAlloc:    return "'@noalloc'";
        case TokenKind::LParen:         return "'('";
        case TokenKind::RParen:         return "')'";
        case TokenKind::LBrace:         return "'{'";
        case TokenKind::RBrace:         return "'}'";
        case TokenKind::LBracket:       return "'['";
        case TokenKind::RBracket:       return "']'";
        case TokenKind::Comma:          return "','";
        case TokenKind::Colon:          return "':'";
        case TokenKind::Semicolon:      return "';'";
        case TokenKind::Arrow:          return "'->'";
        case TokenKind::Plus:           return "'+'";
        case TokenKind::Minus:          return "'-'";
        case TokenKind::Star:           return "'*'";
        case TokenKind::Slash:          return "'/'";
        case TokenKind::Percent:        return "'%'";
        case TokenKind::Equal:          return "'='";
        case TokenKind::EqualEqual:     return "'=='";
        case TokenKind::Bang:           return "'!'";
        case TokenKind::BangEqual:      return "'!='";
        case TokenKind::Less:           return "'<'";
        case TokenKind::LessEqual:      return "'<='";
        case TokenKind::Greater:        return "'>'";
        case TokenKind::GreaterEqual:   return "'>='";
        case TokenKind::AmpAmp:         return "'&&'";
        case TokenKind::PipePipe:       return "'||'";
        case TokenKind::Eof:            return "end of file";
    }
    return "<unknown token>";
}

} // namespace tavs
