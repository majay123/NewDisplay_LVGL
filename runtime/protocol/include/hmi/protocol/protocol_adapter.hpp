#pragma once

#include "hmi/core/types.hpp"
#include "hmi/core/ui_model.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace hmi::protocol {

// Raw bytes are confined to this adapter boundary. UI, Binding Engine and CommandArbiter
// must never include this header or depend on protocol object layouts.
struct RawTransportFrame {
    std::vector<std::uint8_t> bytes;
    std::uint64_t received_at_ms{0};
};

struct ExternalIntent {
    std::string action_id;
    std::string origin;
    std::vector<std::pair<std::string, core::Value>> arguments;
};

struct ProtocolDiagnostic {
    std::string category;
    std::string detail;
};

class IProtocolAdapter {
public:
    virtual ~IProtocolAdapter() = default;

    virtual bool consume(const RawTransportFrame& frame,
                         std::vector<core::UiModelPatch>& patches,
                         std::vector<ExternalIntent>& intents,
                         std::vector<ProtocolDiagnostic>& diagnostics) = 0;

    virtual bool encode(const core::SemanticCommand& command,
                        std::vector<std::uint8_t>& frame,
                        std::string& error) = 0;
};

}  // namespace hmi::protocol
