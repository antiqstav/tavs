#include "bytecode/constant.hpp"

#include <sstream>

namespace tavs {

std::string format_constant(const Constant& constant) {
    if (constant.is_int()) {
        return std::to_string(constant.as_int());
    }
    if (constant.is_bool()) {
        return constant.as_bool() ? "true" : "false";
    }
    if (constant.is_string()) {
        std::ostringstream out;
        out << '"';
        for (char ch : constant.as_string()) {
            switch (ch) {
                case '\n': out << "\\n"; break;
                case '\r': out << "\\r"; break;
                case '\t': out << "\\t"; break;
                case '\\': out << "\\\\"; break;
                case '"':  out << "\\\""; break;
                default:   out << ch; break;
            }
        }
        out << '"';
        return out.str();
    }
    return "<unknown constant>";
}

} // namespace tavs
