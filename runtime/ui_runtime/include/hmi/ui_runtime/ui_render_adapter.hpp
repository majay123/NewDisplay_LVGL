#pragma once

#include "hmi/core/binding_engine.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace hmi::ui_runtime {

struct UiRenderColor {
    std::uint8_t red{0};
    std::uint8_t green{0};
    std::uint8_t blue{0};
};

struct UiRenderTheme {
    UiRenderColor background;
    UiRenderColor surface;
    UiRenderColor surface_disabled;
    UiRenderColor foreground;
    UiRenderColor primary;
    UiRenderColor pending;
    UiRenderColor warning;
    UiRenderColor error;
};

struct UiRenderNormalizedRect {
    std::uint16_t x_percent{0};
    std::uint16_t y_percent{0};
    std::uint16_t width_percent{0};
    std::uint16_t height_percent{0};
};

struct UiRenderWidgetVisual {
    std::string normal_resource_id;
    std::string pressed_resource_id;
    std::string selected_resource_id;
    std::string disabled_resource_id;
};

struct UiRenderWidgetDefinition {
    UiRenderWidgetDefinition() = default;
    UiRenderWidgetDefinition(std::string id, std::string type)
        : widget_id(std::move(id)), component_type(std::move(type)) {}
    UiRenderWidgetDefinition(std::string id, std::string type,
                             UiRenderNormalizedRect value_layout)
        : widget_id(std::move(id)), component_type(std::move(type)),
          layout(value_layout) {}

    std::string widget_id;
    std::string component_type;
    std::optional<UiRenderNormalizedRect> layout;
    std::string label_resource_id;
    std::optional<UiRenderWidgetVisual> visual;
};

struct UiRenderTextResource {
    std::string resource_id;
    std::string text;
};

struct UiRenderBitmapGlyph {
    std::uint32_t codepoint{0};
    std::uint16_t advance{0};
    std::vector<std::uint8_t> bitmap;
};

struct UiRenderBitmapFont {
    std::string resource_id;
    std::uint16_t cell_width{0};
    std::uint16_t cell_height{0};
    std::uint16_t baseline{0};
    std::vector<UiRenderBitmapGlyph> glyphs;
};

// 渲染层只得到页面结构、已解析文案、主题、归一化布局和已校验资源语义 ID。
// Bundle offset、文件路径、Profile 映射和协议字节不会进入该模型。
struct UiRenderPage {
    std::string page_id;
    std::string display_profile;
    std::string title_resource_id;
    std::string artwork_resource_id;
    std::optional<UiRenderTheme> theme;
    std::optional<UiRenderBitmapFont> font;
    std::vector<UiRenderWidgetDefinition> widgets;
    std::vector<UiRenderTextResource> texts;
    std::vector<std::string> verified_binary_resource_ids;
};

class IUiRenderAdapter {
public:
    virtual ~IUiRenderAdapter() = default;

    // Prepare 可以建立不可见的候选页面，但不得改变当前可见页。
    virtual bool prepare_page(const UiRenderPage& page, std::string& error) = 0;
    virtual void leave_page(const std::string& from_page_id,
                            const std::string& to_page_id) = 0;
    // prepare_page 已完成全部可能失败的创建和校验；enter 只是提交可见页切换。
    virtual void enter_page(const std::string& page_id) = 0;
    virtual void update_widget(const core::WidgetRenderState& state) = 0;
};

}  // namespace hmi::ui_runtime
