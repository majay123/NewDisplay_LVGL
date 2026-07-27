#include "hmi/core/binding_engine.hpp"

#include <algorithm>
#include <set>
#include <sstream>
#include <utility>

namespace hmi::core {
namespace {

bool condition_affected(const std::optional<ConditionExpr>& condition,
                        const std::vector<std::string>& changed_paths) {
    if (!condition.has_value()) {
        return false;
    }
    std::vector<std::string> dependencies;
    collect_condition_fields(*condition, dependencies);
    return std::any_of(dependencies.begin(), dependencies.end(), [&](const auto& dependency) {
        return std::find(changed_paths.begin(), changed_paths.end(), dependency) !=
               changed_paths.end();
    });
}

}  // namespace

std::string format_widget_render_state(const WidgetRenderState& state) {
    std::ostringstream out;
    out << state.component_type;
    if (state.reported_value.has_value()) {
        out << " field=" << state.field_path
            << " reported=" << to_string(*state.reported_value)
            << " quality=" << to_string(state.quality);
    }
    if (!state.action_id.empty()) {
        out << " action=" << state.action_id;
    }
    out << " visible=" << (state.visible ? "true" : "false")
        << " enabled=" << (state.enabled ? "true" : "false");
    if (state.pending && state.desired_value.has_value()) {
        out << " desired=" << to_string(*state.desired_value)
            << " request=" << to_string(state.request_state);
    } else if (state.request_state != RequestState::None) {
        out << " request=" << to_string(state.request_state);
    }
    if (!state.error_text.empty()) {
        out << " error=" << state.error_text;
    }
    return out.str();
}

BindingEngine::BindingEngine(UiModel& model,
                             std::function<bool(const std::string&)> customer_action_allowed,
                             RenderSink sink)
    : model_(model),
      customer_action_allowed_(std::move(customer_action_allowed)),
      sink_(std::move(sink)) {
    model_.subscribe([this](const std::vector<std::string>& paths, std::uint64_t) {
        render_paths(paths);
    });
}

bool BindingEngine::add_binding(WidgetBinding binding, std::string& error) {
    if (find_widget(binding.widget_id) != nullptr) {
        error = "duplicate widget id: " + binding.widget_id;
        return false;
    }
    if (!validate_binding(binding, error)) {
        return false;
    }
    bindings_.push_back(std::move(binding));
    return true;
}

bool BindingEngine::validate_bindings(const std::vector<WidgetBinding>& bindings,
                                      std::string& error) const {
    std::set<std::string> widget_ids;
    for (const auto& binding : bindings) {
        if (!widget_ids.insert(binding.widget_id).second) {
            error = "duplicate widget id: " + binding.widget_id;
            return false;
        }
        if (!validate_binding(binding, error)) {
            return false;
        }
    }
    return true;
}

bool BindingEngine::replace_bindings(std::vector<WidgetBinding> bindings,
                                     std::string& error) {
    if (!validate_bindings(bindings, error)) {
        return false;
    }
    bindings_ = std::move(bindings);
    return true;
}

bool BindingEngine::validate_binding(const WidgetBinding& binding,
                                     std::string& error) const {
    if (binding.widget_id.empty() || binding.component_type.empty()) {
        error = "widget binding requires id and component type";
        return false;
    }
    if (binding.field_path.empty() && binding.action_id.empty() &&
        !binding.input_action.has_value() && binding.navigation_target.empty()) {
        error = "widget must bind a field, request an action, or navigate: " +
                binding.widget_id;
        return false;
    }
    if (!binding.field_path.empty()) {
        if (!model_.has_field(binding.field_path)) {
            error = "binding references unknown field: " + binding.field_path;
            return false;
        }
        const auto* field_spec = model_.spec(binding.field_path);
        if (field_spec == nullptr || field_spec->exposure != Exposure::CustomerUi) {
            error = "customer UI cannot bind non-customer field: " + binding.field_path;
            return false;
        }
    }
    if (binding.visible_if.has_value() &&
        !validate_condition(*binding.visible_if, model_, error)) {
        error = "visible_if invalid for widget " + binding.widget_id + ": " + error;
        return false;
    }
    if (binding.enabled_if.has_value() &&
        !validate_condition(*binding.enabled_if, model_, error)) {
        error = "enabled_if invalid for widget " + binding.widget_id + ": " + error;
        return false;
    }
    if (binding.input_action.has_value()) {
        if (binding.input_action->action_id.empty() ||
            (!binding.action_id.empty() &&
             binding.action_id != binding.input_action->action_id)) {
            error = "widget input action metadata is inconsistent: " + binding.widget_id;
            return false;
        }
    }
    const auto& primary_action = binding.input_action.has_value()
                                     ? binding.input_action->action_id
                                     : binding.action_id;
    if (!primary_action.empty() && !customer_action_allowed_(primary_action)) {
        error = "customer UI cannot request action: " + primary_action;
        return false;
    }
    if (!binding.release_action_id.empty() &&
        !customer_action_allowed_(binding.release_action_id)) {
        error = "customer UI cannot request release action: " +
                binding.release_action_id;
        return false;
    }
    return true;
}

void BindingEngine::render_all() const {
    for (const auto& binding : bindings_) {
        sink_(render_widget(binding));
    }
}

const WidgetBinding* BindingEngine::find_widget(const std::string& widget_id) const {
    const auto it = std::find_if(bindings_.begin(), bindings_.end(), [&](const auto& binding) {
        return binding.widget_id == widget_id;
    });
    return it == bindings_.end() ? nullptr : &*it;
}

bool BindingEngine::is_visible(const std::string& widget_id) const {
    const auto* binding = find_widget(widget_id);
    return binding != nullptr && evaluate_optional(binding->visible_if);
}

bool BindingEngine::is_enabled(const std::string& widget_id) const {
    const auto* binding = find_widget(widget_id);
    return binding != nullptr && evaluate_optional(binding->visible_if) &&
           evaluate_optional(binding->enabled_if);
}

void BindingEngine::render_paths(const std::vector<std::string>& changed_paths) const {
    for (const auto& binding : bindings_) {
        const bool affected =
            (!binding.field_path.empty() &&
             std::find(changed_paths.begin(), changed_paths.end(), binding.field_path) !=
                 changed_paths.end()) ||
            condition_affected(binding.visible_if, changed_paths) ||
            condition_affected(binding.enabled_if, changed_paths);
        if (affected) {
            sink_(render_widget(binding));
        }
    }
}

WidgetRenderState BindingEngine::render_widget(const WidgetBinding& binding) const {
    const auto* field = binding.field_path.empty() ? nullptr : model_.find(binding.field_path);
    WidgetRenderState state;
    state.widget_id = binding.widget_id;
    state.component_type = binding.component_type;
    state.field_path = binding.field_path;
    state.action_id = binding.action_id;
    state.visible = evaluate_optional(binding.visible_if);
    state.enabled = state.visible && evaluate_optional(binding.enabled_if);
    if (field != nullptr) {
        state.reported_value = field->reported_value;
        state.quality = field->quality;
        state.pending = field->pending;
        if (field->pending) {
            state.desired_value = field->desired_value;
        }
        state.request_state = field->request_state;
        state.error_text = field->last_error;
    }
    return state;
}

bool BindingEngine::evaluate_optional(const std::optional<ConditionExpr>& condition) const {
    return !condition.has_value() || evaluate_condition(*condition, model_);
}

}  // namespace hmi::core
