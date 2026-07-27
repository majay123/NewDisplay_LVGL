#pragma once

#include "hmi/ui_runtime/ui_render_adapter.hpp"

#include <cstddef>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace hmi::ports::pc {

// 无图形依赖的确定性 PC Adapter：保存页面、文案和类型化组件状态，
// 用于模拟器、生命周期测试和后续截图渲染器之前的状态快照回归。
class MemoryUiRenderAdapter final : public ui_runtime::IUiRenderAdapter {
public:
    explicit MemoryUiRenderAdapter(std::vector<std::string> supported_components);

    bool prepare_page(const ui_runtime::UiRenderPage& page, std::string& error) override;
    void leave_page(const std::string& from_page_id,
                    const std::string& to_page_id) override;
    void enter_page(const std::string& page_id) override;
    void update_widget(const core::WidgetRenderState& state) override;

    const ui_runtime::UiRenderPage* active_page() const;
    const core::WidgetRenderState* widget_state(const std::string& widget_id) const;
    const std::string* text(const std::string& resource_id) const;
    std::size_t widget_update_count(const std::string& widget_id) const;
    const std::string& last_error() const { return last_error_; }
    const std::vector<std::string>& lifecycle_events() const { return lifecycle_events_; }
    std::string snapshot() const;

private:
    std::set<std::string> supported_components_;
    std::optional<ui_runtime::UiRenderPage> prepared_page_;
    std::optional<ui_runtime::UiRenderPage> active_page_;
    std::map<std::string, core::WidgetRenderState> widget_states_;
    std::map<std::string, std::size_t> widget_update_counts_;
    std::string last_error_;
    std::vector<std::string> lifecycle_events_;
};

}  // namespace hmi::ports::pc
