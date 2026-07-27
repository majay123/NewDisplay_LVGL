#pragma once

#include "hmi/bundle/bundle_resource_store.hpp"
#include "hmi/core/binding_engine.hpp"
#include "hmi/core/command_arbiter.hpp"
#include "hmi/ui_ir/ui_navigator.hpp"
#include "hmi/ui_runtime/ui_input_event.hpp"
#include "hmi/ui_runtime/ui_render_adapter.hpp"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace hmi::ui_runtime {

struct UiPageRuntimeConfig {
    std::size_t maximum_text_resource_size{16U * 1024U};
    std::size_t maximum_bitmap_font_resource_size{1024U * 1024U};
};

// 集中执行页面资源准备、Binding 切换、离页安全清理和 Render Adapter 生命周期。
// 页面自身无法取得 BundleResourceStore、CommandArbiter 或硬件端口。
class UiPageRuntime {
public:
    using Clock = std::function<std::uint64_t()>;

    UiPageRuntime(const ui_ir::UiDocument& document,
                  bundle::BundleResourceStore& resources,
                  core::BindingEngine& bindings,
                  core::CommandArbiter& arbiter,
                  IUiRenderAdapter& renderer,
                  Clock clock,
                  UiPageRuntimeConfig config = {});

    bool start(std::string& error);
    bool start(const std::string& page_id, std::string& error);
    bool navigate(const std::string& page_id, std::string& error);
    bool dispatch_swipe(UiSwipeDirection direction, std::string& error);
    bool dispatch_input(const UiInputEvent& event, std::string& error);

    const ui_ir::UiPage* current_page() const { return navigator_.current_page(); }

private:
    bool prepare_page(const ui_ir::UiPage& page, std::string& error);
    bool load_bitmap_font(const std::string& resource_id,
                          UiRenderBitmapFont& font,
                          std::string& error) const;
    void leave_page(const ui_ir::UiPage& from, const ui_ir::UiPage& to);
    bool enter_page(const ui_ir::UiPage& page, std::string& error);

    bundle::BundleResourceStore& resources_;
    core::BindingEngine& bindings_;
    core::CommandArbiter& arbiter_;
    IUiRenderAdapter& renderer_;
    Clock clock_;
    UiPageRuntimeConfig config_;
    std::uint32_t ir_version_{0};
    std::optional<ui_ir::UiVisualTheme> visual_theme_;
    std::string font_resource_id_;
    std::vector<core::WidgetBinding> prepared_bindings_;
    std::string prepared_page_id_;
    ui_ir::UiNavigator navigator_;
};

}  // namespace hmi::ui_runtime
