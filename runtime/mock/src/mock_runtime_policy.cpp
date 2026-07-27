#include "hmi/mock/mock_runtime_policy.hpp"

namespace hmi::mock {

bool MockRuntimePolicy::project_availability(core::UiModel& model,
                                             std::uint64_t now_ms,
                                             std::string& error) const {
    core::UiModelPatch patch;
    patch.changes = {
        {"availability.system.power", true, core::Quality::Valid, now_ms, "mock_runtime_policy"},
        {"availability.upper_core.control", true, core::Quality::Valid, now_ms,
         "mock_runtime_policy"},
        {"availability.posture.motion", true, core::Quality::Valid, now_ms,
         "mock_runtime_policy"},
    };
    return model.apply_patch(patch, error);
}

}  // namespace hmi::mock
