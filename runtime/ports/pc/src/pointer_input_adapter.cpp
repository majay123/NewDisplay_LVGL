#include "hmi/ports/pc/pointer_input_adapter.hpp"

#include <utility>

namespace hmi::ports::pc {

PointerInputAdapter::PointerInputAdapter(
    const SoftwareRasterUiRenderAdapter& renderer,
    std::vector<PointerComponentPolicy> policies,
    Dispatch dispatch)
    : renderer_(renderer), dispatch_(std::move(dispatch)) {
    for (auto& policy : policies) {
        if (policy.component_type.empty()) {
            configuration_error_ = "pointer component policy requires component type";
            return;
        }
        const auto component_type = policy.component_type;
        if (!policies_.emplace(component_type, std::move(policy)).second) {
            configuration_error_ =
                "duplicate pointer component policy: " + component_type;
            return;
        }
    }
    if (!dispatch_) {
        configuration_error_ = "pointer input adapter requires dispatch callback";
    }
}

const std::string* PointerInputAdapter::captured_widget_id() const {
    return capture_.has_value() ? &capture_->region.widget_id : nullptr;
}

const PointerComponentPolicy* PointerInputAdapter::find_policy(
    const std::string& component_type) const {
    const auto found = policies_.find(component_type);
    return found == policies_.end() ? nullptr : &found->second;
}

bool PointerInputAdapter::capture_is_interactive() const {
    if (!capture_.has_value()) {
        return false;
    }
    const auto* state = renderer_.state_store().widget_state(capture_->region.widget_id);
    return state != nullptr && state->visible && state->enabled;
}

bool PointerInputAdapter::dispatch_capture(
    const ui_runtime::UiInputEventType type,
    std::optional<core::Value> value,
    const bool retain_on_failure,
    std::string& error) {
    if (!capture_.has_value()) {
        return true;
    }
    const ui_runtime::UiInputEvent input{
        capture_->region.widget_id,
        type,
        std::move(value),
    };
    if (!dispatch_(input, error)) {
        if (!retain_on_failure) {
            capture_.reset();
        }
        return false;
    }
    capture_.reset();
    return true;
}

bool PointerInputAdapter::synchronize(std::string& error) {
    if (!configuration_error_.empty()) {
        error = configuration_error_;
        return false;
    }
    if (!capture_.has_value()) {
        return true;
    }

    const auto* active_page = renderer_.state_store().active_page();
    if (active_page == nullptr || active_page->page_id != capture_->page_id) {
        // UiPageRuntime 的页面离开路径已经先 release_all_holds()，这里不得向新页面
        // 发送旧 Widget ID 的 Cancelled。
        capture_.reset();
        return true;
    }
    if (renderer_.widget_region(capture_->region.widget_id) == nullptr ||
        !capture_is_interactive()) {
        if (capture_->gesture == PointerGesture::HoldWhilePressed) {
            return dispatch_capture(ui_runtime::UiInputEventType::Cancelled,
                                    std::nullopt, true, error);
        }
        capture_.reset();
    }
    return true;
}

bool PointerInputAdapter::cancel(std::string& error) {
    if (!synchronize(error) || !capture_.has_value()) {
        return error.empty();
    }
    if (capture_->gesture == PointerGesture::HoldWhilePressed) {
        return dispatch_capture(ui_runtime::UiInputEventType::Cancelled,
                                std::nullopt, true, error);
    }
    capture_.reset();
    return true;
}

bool PointerInputAdapter::handle(const RawPointerEvent& event, std::string& error) {
    error.clear();
    if (!synchronize(error)) {
        return false;
    }

    if (event.type == RawPointerEventType::Cancel) {
        return cancel(error);
    }

    if (event.type == RawPointerEventType::Down) {
        if (capture_.has_value()) {
            error = "pointer down received while another widget owns capture";
            return false;
        }
        const auto* region = renderer_.hit_test(event.x, event.y);
        if (region == nullptr) {
            return true;
        }
        const auto* state = renderer_.state_store().widget_state(region->widget_id);
        if (state == nullptr || !state->visible || !state->enabled) {
            return true;
        }
        const auto* policy = find_policy(region->component_type);
        if (policy == nullptr) {
            error = "no pointer policy for component: " + region->component_type;
            return false;
        }
        const auto* active_page = renderer_.state_store().active_page();
        if (active_page == nullptr) {
            error = "pointer target has no active render page";
            return false;
        }
        capture_ = Capture{*region, policy->gesture, active_page->page_id};
        if (policy->gesture == PointerGesture::HoldWhilePressed) {
            const ui_runtime::UiInputEvent input{
                region->widget_id,
                ui_runtime::UiInputEventType::Pressed,
                event.control_value,
            };
            if (!dispatch_(input, error)) {
                capture_.reset();
                return false;
            }
        }
        return true;
    }

    if (!capture_.has_value()) {
        return true;
    }

    const bool inside = capture_->region.contains(event.x, event.y);
    if (event.type == RawPointerEventType::Move) {
        if (!inside && capture_->gesture == PointerGesture::HoldWhilePressed) {
            return dispatch_capture(ui_runtime::UiInputEventType::Cancelled,
                                    std::nullopt, true, error);
        }
        return true;
    }

    if (event.type != RawPointerEventType::Up) {
        error = "unknown raw pointer event";
        return false;
    }

    if (capture_->gesture == PointerGesture::HoldWhilePressed) {
        return dispatch_capture(inside ? ui_runtime::UiInputEventType::Released
                                       : ui_runtime::UiInputEventType::Cancelled,
                                std::nullopt, true, error);
    }
    if (!inside) {
        capture_.reset();
        return true;
    }

    const auto input_type =
        capture_->gesture == PointerGesture::ValueChangedOnRelease
            ? ui_runtime::UiInputEventType::ValueChanged
            : ui_runtime::UiInputEventType::Activate;
    return dispatch_capture(input_type, event.control_value, false, error);
}

}  // namespace hmi::ports::pc
