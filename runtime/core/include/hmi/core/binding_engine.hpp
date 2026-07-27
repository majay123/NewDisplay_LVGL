#pragma once

#include "hmi/core/condition.hpp"

#include <functional>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace hmi::core {

enum class UiActionValueSource {
    None,
    ControlValue,
    Literal,
};

// 仅描述 UI 输入到公共语义动作的映射，不包含 ChairModelProfile 或协议数据。
struct UiActionBinding {
    std::string action_id;
    std::string argument_name;
    UiActionValueSource value_source{UiActionValueSource::None};
    Value literal_value{};
};

struct WidgetBinding {
    std::string widget_id;
    std::string component_type;
    std::string field_path;

    // v1-v3 只读兼容字段；v4 同步填充，便于现有渲染诊断保持稳定。
    std::string action_id;
    std::string action_argument;

    std::optional<UiActionBinding> input_action;
    std::string release_action_id;

    // 受限页面导航目标。仅由 UiPageRuntime/UiNavigator 解释，不是业务 Action，
    // 不得携带 Profile、协议或硬件信息。
    std::string navigation_target;
    std::optional<ConditionExpr> visible_if;
    std::optional<ConditionExpr> enabled_if;
};

// Binding Engine 向渲染层输出类型化状态。诊断字符串只是日志视图，
// LVGL/PC Adapter 不得反向解析字符串来恢复语义状态。
struct WidgetRenderState {
    std::string widget_id;
    std::string component_type;
    std::string field_path;
    std::string action_id;
    bool visible{true};
    bool enabled{true};
    std::optional<Value> reported_value;
    Quality quality{Quality::Unknown};
    bool pending{false};
    std::optional<Value> desired_value;
    RequestState request_state{RequestState::None};
    std::string error_text;
};

std::string format_widget_render_state(const WidgetRenderState& state);

class BindingEngine {
public:
    using RenderSink = std::function<void(const WidgetRenderState&)>;

    BindingEngine(UiModel& model,
                  std::function<bool(const std::string&)> customer_action_allowed,
                  RenderSink sink);

    bool add_binding(WidgetBinding binding, std::string& error);
    bool validate_bindings(const std::vector<WidgetBinding>& bindings,
                           std::string& error) const;
    bool replace_bindings(std::vector<WidgetBinding> bindings, std::string& error);
    std::size_t binding_count() const { return bindings_.size(); }
    void render_all() const;
    const WidgetBinding* find_widget(const std::string& widget_id) const;
    bool is_visible(const std::string& widget_id) const;
    bool is_enabled(const std::string& widget_id) const;

private:
    bool validate_binding(const WidgetBinding& binding, std::string& error) const;
    void render_paths(const std::vector<std::string>& changed_paths) const;
    WidgetRenderState render_widget(const WidgetBinding& binding) const;
    bool evaluate_optional(const std::optional<ConditionExpr>& condition) const;

    UiModel& model_;
    std::function<bool(const std::string&)> customer_action_allowed_;
    RenderSink sink_;
    std::vector<WidgetBinding> bindings_;
};

}  // namespace hmi::core
