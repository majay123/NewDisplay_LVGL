#pragma once

#include "hmi/core/ui_model.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace hmi::core {

enum class ConditionKind {
    BoolField,
    FieldValid,
    All,
    Any,
    Not,
    EnumEquals,
    IntegerRange,
};

struct ConditionExpr {
    ConditionKind kind{ConditionKind::BoolField};
    std::string field_path;
    std::string enum_value;
    std::int64_t range_min{0};
    std::int64_t range_max{0};
    std::vector<ConditionExpr> children;
};

// UI IR v1 使用受限后缀表达式：
// b:<field>、v:<field>、e:<field>:<enum>、r:<field>:<min>:<max>、n、a:<count>、o:<count>。
bool parse_condition_postfix(const std::string& encoded,
                             ConditionExpr& condition,
                             std::string& error);

bool validate_condition(const ConditionExpr& condition,
                        const UiModel& model,
                        std::string& error);

// 条件读取 reported_value 和 quality，不修改 UiModel，也不替代 CommandArbiter 安全检查。
bool evaluate_condition(const ConditionExpr& condition, const UiModel& model);

void collect_condition_fields(const ConditionExpr& condition,
                              std::vector<std::string>& fields);

}  // namespace hmi::core
