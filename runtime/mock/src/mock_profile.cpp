#include "hmi/mock/mock_profile.hpp"

#include <utility>

namespace hmi::mock {

using core::ActionArgumentSpec;
using core::ActionKind;
using core::ActionSpec;
using core::ConfirmationPolicy;
using core::Quality;
using core::RangeUInt;
using core::UiModelPatch;
using core::ValueType;

namespace {

ActionSpec make_power_action() {
    ActionSpec spec;
    spec.id = "system.power.set";
    spec.kind = ActionKind::Set;
    spec.target_key = "system.power";
    spec.arguments.emplace("state", ActionArgumentSpec{ValueType::Enum, {"off", "on", "standby"}, {}});
    spec.boolean_preconditions = {"availability.system.power"};
    spec.confirmation_policy = ConfirmationPolicy::StateMatch;
    spec.confirmation_field = "system.power.state";
    spec.confirmation_argument = "state";
    return spec;
}

ActionSpec make_intensity_action() {
    ActionSpec spec;
    spec.id = "upper_core.set_intensity";
    spec.kind = ActionKind::Set;
    spec.target_key = "upper_core.intensity";
    spec.arguments.emplace("level", ActionArgumentSpec{ValueType::Integer, {}, RangeUInt{1, 5, 1}});
    spec.boolean_preconditions = {"availability.upper_core.control"};
    spec.confirmation_policy = ConfirmationPolicy::StateMatch;
    spec.confirmation_field = "upper_core.intensity";
    spec.confirmation_argument = "level";
    spec.coalesce_keep_last = true;
    return spec;
}

ActionSpec make_backrest_hold() {
    ActionSpec spec;
    spec.id = "posture.backrest.move";
    spec.kind = ActionKind::Hold;
    spec.target_key = "posture.backrest.motion";
    spec.arguments.emplace("direction", ActionArgumentSpec{ValueType::Enum, {"up", "down"}, {}});
    spec.boolean_preconditions = {"availability.posture.motion"};
    spec.confirmation_policy = ConfirmationPolicy::StateMatch;
    spec.confirmation_field = "posture.backrest.motion_state";
    spec.confirmation_argument = "direction";
    spec.confirmation_value_map = {{"up", std::string("moving_up")},
                                   {"down", std::string("moving_down")}};
    spec.paired_release_action = "posture.backrest.release";
    spec.timeout_ms = 500;
    return spec;
}

ActionSpec make_backrest_release() {
    ActionSpec spec;
    spec.id = "posture.backrest.release";
    spec.kind = ActionKind::Release;
    spec.target_key = "posture.backrest.motion";
    spec.boolean_preconditions = {"always"};
    spec.confirmation_policy = ConfirmationPolicy::StateMatch;
    spec.confirmation_field = "posture.backrest.motion_state";
    spec.confirmation_fixed_value = std::string("stopped");
    spec.timeout_ms = 500;
    return spec;
}


}  // namespace

MockChairModelProfile::MockChairModelProfile() {
    for (auto spec : {make_power_action(), make_intensity_action(), make_backrest_hold(),
                      make_backrest_release()}) {
        actions_.emplace(spec.id, std::move(spec));
    }
}

const core::ActionSpec* MockChairModelProfile::action(const std::string& action_id) const {
    const auto it = actions_.find(action_id);
    return it == actions_.end() ? nullptr : &it->second;
}

bool MockChairModelProfile::encode_mock_command(const core::UiActionRequest& request,
                                                core::SemanticCommand& command,
                                                std::string& error) const {
    if (action(request.action_id) == nullptr) {
        error = "Mock Profile does not support action: " + request.action_id;
        return false;
    }
    // Deliberately semantic-only: no UART object id, command byte, value length or codec exists here.
    command.request_id = request.request_id;
    command.action_id = request.action_id;
    command.kind = request.kind;
    command.arguments = request.arguments;
    return true;
}

bool MockChairModelProfile::configure_freshness(core::UiModel& model, std::string& error) const {
    return model.set_max_age("system.power.state", 5000, error) &&
           model.set_max_age("upper_core.intensity", 5000, error) &&
           model.set_max_age("posture.backrest.motion_state", 1000, error);
}

bool MockChairModelProfile::project_capabilities_and_ranges(core::UiModel& model,
                                                  std::uint64_t now_ms,
                                                  std::string& error) const {
    UiModelPatch patch;
    patch.changes = {
        {"capability.upper_core", true, Quality::Valid, now_ms, "mock_profile"},
        {"ranges.upper_core.intensity", RangeUInt{1, 5, 1}, Quality::Valid, now_ms, "mock_profile"},
        {"capability.posture.backrest", true, Quality::Valid, now_ms, "mock_profile"},
    };
    return model.apply_patch(patch, error);
}

}  // namespace hmi::mock
