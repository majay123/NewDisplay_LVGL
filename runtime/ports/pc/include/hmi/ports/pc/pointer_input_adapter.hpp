#pragma once

#include "hmi/ports/pc/software_raster_ui_render_adapter.hpp"
#include "hmi/ui_runtime/ui_input_event.hpp"

#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace hmi::ports::pc {

enum class RawPointerEventType {
    Down,
    Move,
    Up,
    Cancel,
};

// 原始坐标来自鼠标或触摸；可选 control_value 由具体 PC 控件策略产生。
// 它不允许携带 Action ID、Profile 映射或协议数据。
struct RawPointerEvent {
    RawPointerEventType type{RawPointerEventType::Move};
    std::int32_t x{0};
    std::int32_t y{0};
    std::optional<core::Value> control_value;
};

enum class PointerGesture {
    ActivateOnRelease,
    ValueChangedOnRelease,
    HoldWhilePressed,
};

// 组件输入行为必须由应用显式注册；PointerInputAdapter 不根据组件名、
// Widget ID 或 Action ID 猜测事件类型。
struct PointerComponentPolicy {
    std::string component_type;
    PointerGesture gesture{PointerGesture::ActivateOnRelease};
};

class PointerInputAdapter {
public:
    using Dispatch =
        std::function<bool(const ui_runtime::UiInputEvent&, std::string&)>;

    PointerInputAdapter(const SoftwareRasterUiRenderAdapter& renderer,
                        std::vector<PointerComponentPolicy> policies,
                        Dispatch dispatch);

    bool handle(const RawPointerEvent& event, std::string& error);
    bool cancel(std::string& error);

    // 在事件循环每帧调用，可在组件动态隐藏/禁用时安全取消 HOLD。
    // 页面已经由 UiPageRuntime 切换时，只清除过期 capture；页面离开流程本身
    // 已统一执行 release_all_holds()。
    bool synchronize(std::string& error);

    bool has_capture() const { return capture_.has_value(); }
    const std::string* captured_widget_id() const;
    const std::string& configuration_error() const { return configuration_error_; }

private:
    struct Capture {
        RasterWidgetRegion region;
        PointerGesture gesture{PointerGesture::ActivateOnRelease};
        std::string page_id;
    };

    const PointerComponentPolicy* find_policy(const std::string& component_type) const;
    bool dispatch_capture(ui_runtime::UiInputEventType type,
                          std::optional<core::Value> value,
                          bool retain_on_failure,
                          std::string& error);
    bool capture_is_interactive() const;

    const SoftwareRasterUiRenderAdapter& renderer_;
    std::map<std::string, PointerComponentPolicy> policies_;
    Dispatch dispatch_;
    std::optional<Capture> capture_;
    std::string configuration_error_;
};

}  // namespace hmi::ports::pc
