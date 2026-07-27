#pragma once

#include "hmi/core/types.hpp"

#include <optional>
#include <string>

namespace hmi::ui_runtime {

enum class UiSwipeDirection {
    Left,
    Right,
};

enum class UiInputEventType {
    Activate,
    ValueChanged,
    Pressed,
    Released,
    Cancelled,
};

// 平台端口只能提交组件级输入事件；不得携带 action_id、Profile 或协议数据。
struct UiInputEvent {
    std::string widget_id;
    UiInputEventType type{UiInputEventType::Activate};
    std::optional<core::Value> value;
};

const char* to_string(UiInputEventType type);

}  // namespace hmi::ui_runtime
