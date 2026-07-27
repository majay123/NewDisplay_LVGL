#include "hmi/core/condition.hpp"

#include <algorithm>
#include <charconv>
#include <sstream>
#include <utility>

namespace hmi::core {
namespace {

bool parse_integer(const std::string& text, std::int64_t& value) {
    if (text.empty()) {
        return false;
    }
    const char* begin = text.data();
    const char* end = begin + text.size();
    const auto result = std::from_chars(begin, end, value);
    return result.ec == std::errc{} && result.ptr == end;
}

bool parse_count(const std::string& text, std::size_t& count) {
    std::uint64_t parsed = 0;
    if (text.empty()) {
        return false;
    }
    const char* begin = text.data();
    const char* end = begin + text.size();
    const auto result = std::from_chars(begin, end, parsed);
    if (result.ec != std::errc{} || result.ptr != end || parsed == 0 ||
        parsed > static_cast<std::uint64_t>(std::numeric_limits<std::size_t>::max())) {
        return false;
    }
    count = static_cast<std::size_t>(parsed);
    return true;
}

std::vector<std::string> split_colons(const std::string& token) {
    std::vector<std::string> parts;
    std::size_t begin = 0;
    while (true) {
        const auto separator = token.find(':', begin);
        if (separator == std::string::npos) {
            parts.push_back(token.substr(begin));
            return parts;
        }
        parts.push_back(token.substr(begin, separator - begin));
        begin = separator + 1;
    }
}

bool validate_recursive(const ConditionExpr& condition,
                        const UiModel& model,
                        std::string& error) {
    const auto require_customer_field = [&](ValueType expected, const char* operation) {
        const auto* spec = model.spec(condition.field_path);
        if (spec == nullptr) {
            error = std::string(operation) + " references unknown field: " + condition.field_path;
            return false;
        }
        if (spec->exposure != Exposure::CustomerUi) {
            error = std::string(operation) + " cannot read non-customer field: " +
                    condition.field_path;
            return false;
        }
        if (spec->type != expected) {
            error = std::string(operation) + " has incompatible field type: " +
                    condition.field_path;
            return false;
        }
        return true;
    };

    switch (condition.kind) {
        case ConditionKind::BoolField:
            return require_customer_field(ValueType::Boolean, "boolean condition");
        case ConditionKind::FieldValid: {
            const auto* spec = model.spec(condition.field_path);
            if (spec == nullptr) {
                error = "field_valid references unknown field: " + condition.field_path;
                return false;
            }
            if (spec->exposure != Exposure::CustomerUi) {
                error = "field_valid cannot read non-customer field: " + condition.field_path;
                return false;
            }
            return true;
        }
        case ConditionKind::EnumEquals: {
            if (!require_customer_field(ValueType::Enum, "enum equality")) {
                return false;
            }
            const auto* spec = model.spec(condition.field_path);
            if (spec == nullptr ||
                (!spec->enum_values.empty() &&
                 std::find(spec->enum_values.begin(), spec->enum_values.end(),
                           condition.enum_value) == spec->enum_values.end())) {
                error = "enum equality uses unregistered value for field: " +
                        condition.field_path;
                return false;
            }
            return true;
        }
        case ConditionKind::IntegerRange:
            if (condition.range_min > condition.range_max) {
                error = "integer range minimum exceeds maximum";
                return false;
            }
            return require_customer_field(ValueType::Integer, "integer range");
        case ConditionKind::Not:
            if (condition.children.size() != 1U) {
                error = "not condition requires exactly one child";
                return false;
            }
            return validate_recursive(condition.children.front(), model, error);
        case ConditionKind::All:
        case ConditionKind::Any:
            if (condition.children.empty()) {
                error = condition.kind == ConditionKind::All
                            ? "all condition requires at least one child"
                            : "any condition requires at least one child";
                return false;
            }
            for (const auto& child : condition.children) {
                if (!validate_recursive(child, model, error)) {
                    return false;
                }
            }
            return true;
    }
    error = "unsupported condition kind";
    return false;
}

bool field_is_valid(const ModelField* field) {
    return field != nullptr && field->quality == Quality::Valid;
}

}  // namespace

bool parse_condition_postfix(const std::string& encoded,
                             ConditionExpr& condition,
                             std::string& error) {
    if (encoded.empty()) {
        error = "condition expression must not be empty";
        return false;
    }

    std::istringstream stream(encoded);
    std::string token;
    std::vector<ConditionExpr> stack;
    while (stream >> token) {
        const auto parts = split_colons(token);
        if (parts.size() == 2U && (parts[0] == "b" || parts[0] == "v") &&
            !parts[1].empty()) {
            ConditionExpr expr;
            expr.kind = parts[0] == "b" ? ConditionKind::BoolField : ConditionKind::FieldValid;
            expr.field_path = parts[1];
            stack.push_back(std::move(expr));
            continue;
        }
        if (parts.size() == 3U && parts[0] == "e" && !parts[1].empty() &&
            !parts[2].empty()) {
            ConditionExpr expr;
            expr.kind = ConditionKind::EnumEquals;
            expr.field_path = parts[1];
            expr.enum_value = parts[2];
            stack.push_back(std::move(expr));
            continue;
        }
        if (parts.size() == 4U && parts[0] == "r" && !parts[1].empty()) {
            ConditionExpr expr;
            expr.kind = ConditionKind::IntegerRange;
            expr.field_path = parts[1];
            if (!parse_integer(parts[2], expr.range_min) ||
                !parse_integer(parts[3], expr.range_max)) {
                error = "invalid integer range token: " + token;
                return false;
            }
            stack.push_back(std::move(expr));
            continue;
        }
        if (token == "n") {
            if (stack.empty()) {
                error = "not token has no operand";
                return false;
            }
            ConditionExpr expr;
            expr.kind = ConditionKind::Not;
            expr.children.push_back(std::move(stack.back()));
            stack.pop_back();
            stack.push_back(std::move(expr));
            continue;
        }
        if (parts.size() == 2U && (parts[0] == "a" || parts[0] == "o")) {
            std::size_t count = 0;
            if (!parse_count(parts[1], count) || stack.size() < count) {
                error = "invalid aggregate condition token: " + token;
                return false;
            }
            ConditionExpr expr;
            expr.kind = parts[0] == "a" ? ConditionKind::All : ConditionKind::Any;
            const auto first = stack.end() - static_cast<std::ptrdiff_t>(count);
            expr.children.assign(std::make_move_iterator(first),
                                 std::make_move_iterator(stack.end()));
            stack.erase(first, stack.end());
            stack.push_back(std::move(expr));
            continue;
        }
        error = "unsupported condition token: " + token;
        return false;
    }

    if (stack.size() != 1U) {
        error = "condition expression does not reduce to one result";
        return false;
    }
    condition = std::move(stack.front());
    return true;
}

bool validate_condition(const ConditionExpr& condition,
                        const UiModel& model,
                        std::string& error) {
    return validate_recursive(condition, model, error);
}

bool evaluate_condition(const ConditionExpr& condition, const UiModel& model) {
    switch (condition.kind) {
        case ConditionKind::BoolField: {
            const auto* field = model.find(condition.field_path);
            return field_is_valid(field) &&
                   std::holds_alternative<bool>(field->reported_value) &&
                   std::get<bool>(field->reported_value);
        }
        case ConditionKind::FieldValid:
            return field_is_valid(model.find(condition.field_path));
        case ConditionKind::EnumEquals: {
            const auto* field = model.find(condition.field_path);
            return field_is_valid(field) &&
                   std::holds_alternative<std::string>(field->reported_value) &&
                   std::get<std::string>(field->reported_value) == condition.enum_value;
        }
        case ConditionKind::IntegerRange: {
            const auto* field = model.find(condition.field_path);
            if (!field_is_valid(field) ||
                !std::holds_alternative<std::int64_t>(field->reported_value)) {
                return false;
            }
            const auto value = std::get<std::int64_t>(field->reported_value);
            return value >= condition.range_min && value <= condition.range_max;
        }
        case ConditionKind::Not:
            return condition.children.size() == 1U &&
                   !evaluate_condition(condition.children.front(), model);
        case ConditionKind::All:
            return !condition.children.empty() &&
                   std::all_of(condition.children.begin(), condition.children.end(),
                               [&](const auto& child) { return evaluate_condition(child, model); });
        case ConditionKind::Any:
            return !condition.children.empty() &&
                   std::any_of(condition.children.begin(), condition.children.end(),
                               [&](const auto& child) { return evaluate_condition(child, model); });
    }
    return false;
}

void collect_condition_fields(const ConditionExpr& condition,
                              std::vector<std::string>& fields) {
    switch (condition.kind) {
        case ConditionKind::BoolField:
        case ConditionKind::FieldValid:
        case ConditionKind::EnumEquals:
        case ConditionKind::IntegerRange:
            fields.push_back(condition.field_path);
            return;
        case ConditionKind::All:
        case ConditionKind::Any:
        case ConditionKind::Not:
            for (const auto& child : condition.children) {
                collect_condition_fields(child, fields);
            }
            return;
    }
}

}  // namespace hmi::core
