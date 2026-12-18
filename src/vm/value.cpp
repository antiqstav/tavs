#include "vm/value.hpp"

#include "vm/decimal_math.hpp"
#include "vm/heap.hpp"

#include <iomanip>
#include <sstream>
#include <unordered_set>

namespace tavs {

namespace {

void format_value_impl(const Value& value,
                       std::ostringstream& out,
                       std::unordered_set<const HeapObject*>& visiting) {
    if (value.is_int()) {
        out << value.as_int();
        return;
    }
    if (value.is_bool()) {
        out << (value.as_bool() ? "true" : "false");
        return;
    }
    if (value.is_dec()) {
        out << format_dec(value.as_dec_raw());
        return;
    }
    if (value.is_f64()) {
        out << std::setprecision(15) << value.as_f64();
        return;
    }
    if (value.is_view()) {
        const ViewHandle vh = value.as_view();
        out << "<view#" << vh.descriptor_index << '>';
        return;
    }
    if (value.is_object()) {
        const HeapObject* obj = value.as_object();
        if (obj == nullptr) {
            out << "<null>";
            return;
        }
        if (obj->kind == HeapObjKind::String) {
            out << static_cast<const ObjString*>(obj)->chars;
            return;
        }
        if (obj->kind == HeapObjKind::Array) {
            if (!visiting.insert(obj).second) {
                out << "[...]";
                return;
            }
            const auto* arr = static_cast<const ObjArray*>(obj);
            out << '[';
            for (std::size_t i = 0; i < arr->elements.size(); ++i) {
                if (i > 0) {
                    out << ", ";
                }
                const Value& elem = arr->elements[i];
                if (elem.is_string()) {
                    out << '"' << elem.as_string()->chars << '"';
                } else {
                    format_value_impl(elem, out, visiting);
                }
            }
            out << ']';
            visiting.erase(obj);
            return;
        }
    }
    out << "<unknown value>";
}

} // namespace

ValueKind Value::kind() const noexcept {
    if (is_int()) return ValueKind::Int;
    if (is_bool()) return ValueKind::Bool;
    if (is_dec()) return ValueKind::Dec;
    if (is_f64()) return ValueKind::F64;
    if (is_view()) return as_view().kind;
    const HeapObject* obj = as_object();
    if (obj != nullptr && obj->kind == HeapObjKind::Array) {
        return ValueKind::Array;
    }
    return ValueKind::String;
}

bool Value::is_string() const noexcept {
    if (!is_object()) return false;
    const HeapObject* obj = as_object();
    return obj != nullptr && obj->kind == HeapObjKind::String;
}

bool Value::is_array() const noexcept {
    if (!is_object()) return false;
    const HeapObject* obj = as_object();
    return obj != nullptr && obj->kind == HeapObjKind::Array;
}

ObjString* Value::as_string() const {
    return static_cast<ObjString*>(as_object());
}

ObjArray* Value::as_array() const {
    return static_cast<ObjArray*>(as_object());
}

bool operator==(const Value& lhs, const Value& rhs) noexcept {
    if (lhs.kind() != rhs.kind()) {
        return false;
    }
    if (lhs.is_int()) return lhs.as_int() == rhs.as_int();
    if (lhs.is_bool()) return lhs.as_bool() == rhs.as_bool();
    if (lhs.is_dec()) return lhs.as_dec_raw() == rhs.as_dec_raw();
    if (lhs.is_f64()) return lhs.as_f64() == rhs.as_f64();
    if (lhs.is_string()) {
        return lhs.as_string()->chars == rhs.as_string()->chars;
    }
    if (lhs.is_view()) {
        const ViewHandle a = lhs.as_view();
        const ViewHandle b = rhs.as_view();
        return a.kind == b.kind &&
               a.descriptor_index == b.descriptor_index &&
               a.call_epoch == b.call_epoch;
    }
    return lhs.as_object() == rhs.as_object();
}

std::string format_value(const Value& value) {
    std::ostringstream out;
    std::unordered_set<const HeapObject*> visiting;
    format_value_impl(value, out, visiting);
    return out.str();
}

} // namespace tavs
