#include "bytecode/constant.hpp"

#include "vm/decimal_math.hpp"

#include <iomanip>
#include <sstream>

namespace tavs {

std::string format_constant(const Constant& constant) {
    if (constant.is_int()) {
        return std::to_string(constant.as_int());
    }
    if (constant.is_bool()) {
        return constant.as_bool() ? "true" : "false";
    }
    if (constant.is_dec()) {
        return format_dec(constant.as_dec_raw()) + "d";
    }
    if (constant.is_f64()) {
        std::ostringstream out;
        out << std::setprecision(15) << constant.as_f64();
        return out.str();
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
