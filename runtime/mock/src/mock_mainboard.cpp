#include "hmi/mock/mock_mainboard.hpp"

#include <algorithm>
#include <utility>

namespace hmi::mock {

core::UiModelPatch MockMainboard::initial_state(std::uint64_t now_ms) const {
    core::UiModelPatch patch;
    patch.changes = {
        {"system.power.state", std::string("off"), core::Quality::Valid, now_ms, "mock_mainboard"},
        {"upper_core.intensity", std::int64_t{2}, core::Quality::Valid, now_ms, "mock_mainboard"},
        {"posture.backrest.motion_state", std::string("stopped"), core::Quality::Valid, now_ms,
         "mock_mainboard"},
    };
    return patch;
}

bool MockMainboard::accept(const core::SemanticCommand& command,
                           std::uint64_t now_ms,
                           std::string& error) {
    if (drop_reports_) {
        return true;
    }

    core::UiModelPatch patch;
    if (command.action_id == "system.power.set") {
        const auto it = command.arguments.find("state");
        if (it == command.arguments.end()) {
            error = "mock mainboard: missing state";
            return false;
        }
        patch.changes.push_back(
            {"system.power.state", it->second, core::Quality::Valid, now_ms + 50, "mock_mainboard"});
    } else if (command.action_id == "upper_core.set_intensity") {
        const auto it = command.arguments.find("level");
        if (it == command.arguments.end()) {
            error = "mock mainboard: missing level";
            return false;
        }
        patch.changes.push_back(
            {"upper_core.intensity", it->second, core::Quality::Valid, now_ms + 50, "mock_mainboard"});
    } else if (command.action_id == "posture.backrest.move") {
        const auto it = command.arguments.find("direction");
        if (it == command.arguments.end() || !std::holds_alternative<std::string>(it->second)) {
            error = "mock mainboard: missing direction";
            return false;
        }
        const auto state = std::get<std::string>(it->second) == "up" ? "moving_up" : "moving_down";
        patch.changes.push_back({"posture.backrest.motion_state", std::string(state),
                                 core::Quality::Valid, now_ms + 20, "mock_mainboard"});
    } else if (command.action_id == "posture.backrest.release") {
        patch.changes.push_back({"posture.backrest.motion_state", std::string("stopped"),
                                 core::Quality::Valid, now_ms + 20, "mock_mainboard"});
    } else {
        error = "mock mainboard: unsupported semantic command: " + command.action_id;
        return false;
    }

    scheduled_.push_back({now_ms + 50, std::move(patch)});
    return true;
}

std::vector<core::UiModelPatch> MockMainboard::tick(std::uint64_t now_ms) {
    std::vector<core::UiModelPatch> ready;
    auto it = scheduled_.begin();
    while (it != scheduled_.end()) {
        if (it->due_ms <= now_ms) {
            ready.push_back(std::move(it->patch));
            it = scheduled_.erase(it);
        } else {
            ++it;
        }
    }
    return ready;
}

}  // namespace hmi::mock
