#pragma once

#include "hmi/core/binding_engine.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace hmi::ui_ir {

struct UiColor {
    std::uint8_t red{0};
    std::uint8_t green{0};
    std::uint8_t blue{0};
};

inline bool operator==(const UiColor& lhs, const UiColor& rhs) {
    return lhs.red == rhs.red && lhs.green == rhs.green && lhs.blue == rhs.blue;
}

struct UiVisualTheme {
    UiColor background;
    UiColor surface;
    UiColor surface_disabled;
    UiColor foreground;
    UiColor primary;
    UiColor pending;
    UiColor warning;
    UiColor error;
};

struct UiNormalizedRect {
    std::uint16_t x_percent{0};
    std::uint16_t y_percent{0};
    std::uint16_t width_percent{0};
    std::uint16_t height_percent{0};
};

inline bool operator==(const UiNormalizedRect& lhs, const UiNormalizedRect& rhs) {
    return lhs.x_percent == rhs.x_percent && lhs.y_percent == rhs.y_percent &&
           lhs.width_percent == rhs.width_percent &&
           lhs.height_percent == rhs.height_percent;
}

struct UiWidgetVisual {
    std::string normal_resource_id;
    std::string pressed_resource_id;
    std::string selected_resource_id;
    std::string disabled_resource_id;
};

struct UiPageSwipeNavigation {
    std::string left_target_page_id;
    std::string right_target_page_id;
    std::uint16_t transition_ms{260};
};

struct UiWidget {
    UiWidget() = default;
    UiWidget(core::WidgetBinding value) : binding(std::move(value)) {}
    UiWidget(core::WidgetBinding value, UiNormalizedRect value_layout)
        : binding(std::move(value)), layout(value_layout) {}

    core::WidgetBinding binding;
    std::optional<UiNormalizedRect> layout;
    std::string label_resource_id;
    std::optional<UiWidgetVisual> visual;
};

struct UiPage {
    std::string id;
    std::string display_profile;
    std::string title_resource_id;
    // 可选页面视觉稿/背景资源。Runtime 只验证资源并传递语义 ID，
    // 具体 PNG/JPEG 解码由平台渲染端决定。
    std::string artwork_resource_id;
    // 页面级手势只携带目标页面语义 ID 和视觉过渡时长，不包含动作或协议数据。
    std::optional<UiPageSwipeNavigation> swipe_navigation;
    std::vector<std::string> resource_ids;
    std::vector<UiWidget> widgets;
};

struct UiDocument {
    std::uint32_t ir_version{0};
    std::optional<UiVisualTheme> visual_theme;
    std::string font_resource_id;
    std::string entry_page_id;
    std::vector<UiPage> pages;
};

}  // namespace hmi::ui_ir
