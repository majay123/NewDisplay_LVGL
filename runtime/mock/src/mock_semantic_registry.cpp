#include "hmi/mock/mock_semantic_registry.hpp"

#include <utility>

namespace hmi::mock {

namespace {

bool define(core::UiModel& model,
            const std::string& path,
            core::FieldSpec spec,
            std::string& error) {
    return model.define_field(path, std::move(spec), error);
}

}  // namespace

bool MockSemanticRegistry::install(core::UiModel& model, std::string& error) const {
    using core::Exposure;
    using core::FieldSpec;
    using core::RangeUInt;
    using core::ValueType;

    const FieldSpec power{ValueType::Enum, Exposure::CustomerUi,
                          {"off", "on", "standby"}, {}, 0};
    const FieldSpec boolean{ValueType::Boolean, Exposure::CustomerUi, {}, {}, 0};
    const FieldSpec intensity{ValueType::Integer, Exposure::CustomerUi, {}, RangeUInt{0, 255, 1}, 0};
    const FieldSpec range{ValueType::RangeUInt, Exposure::CustomerUi, {}, {}, 0};
    const FieldSpec motion{ValueType::Enum, Exposure::CustomerUi,
                           {"stopped", "moving_up", "moving_down", "blocked", "fault"}, {}, 0};

    return define(model, "system.power.state", power, error) &&
           define(model, "availability.system.power", boolean, error) &&
           define(model, "capability.upper_core", boolean, error) &&
           define(model, "availability.upper_core.control", boolean, error) &&
           define(model, "upper_core.intensity", intensity, error) &&
           define(model, "ranges.upper_core.intensity", range, error) &&
           define(model, "capability.posture.backrest", boolean, error) &&
           define(model, "availability.posture.motion", boolean, error) &&
           define(model, "posture.backrest.motion_state", motion, error);
}

}  // namespace hmi::mock
