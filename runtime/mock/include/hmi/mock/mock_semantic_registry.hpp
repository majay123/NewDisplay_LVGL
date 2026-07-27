#pragma once

#include "hmi/core/ui_model.hpp"

#include <string>

namespace hmi::mock {

// Host-test subset generated manually from ui_semantic_registry_v1.yaml.
// It is deliberately separate from ChairModelProfile: the Profile may project support/ranges,
// but it cannot redefine semantic paths, value types or exposure.
class MockSemanticRegistry {
public:
    bool install(core::UiModel& model, std::string& error) const;
};

}  // namespace hmi::mock
