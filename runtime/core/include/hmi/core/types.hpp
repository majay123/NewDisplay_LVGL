#pragma once

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <variant>
#include <vector>

namespace hmi::core {

struct RangeUInt {
    std::int64_t min{0};
    std::int64_t max{0};
    std::int64_t step{1};
};

inline bool operator==(const RangeUInt& lhs, const RangeUInt& rhs) {
    return lhs.min == rhs.min && lhs.max == rhs.max && lhs.step == rhs.step;
}

using Value = std::variant<std::monostate, bool, std::int64_t, std::string, RangeUInt>;

enum class ValueType {
    Boolean,
    Integer,
    String,
    Enum,
    RangeUInt,
};

enum class Exposure {
    CustomerUi,
    ServiceOnly,
    FactoryOnly,
    Sensitive,
};

enum class Quality {
    Unknown,
    Valid,
    Stale,
    Invalid,
};

enum class RequestState {
    None,
    Queued,
    Sent,
    TransportAccepted,
    WaitReport,
    Confirmed,
    Rejected,
    Timeout,
    Cancelled,
};

enum class ActionKind {
    Set,
    Step,
    Trigger,
    Hold,
    Release,
};

enum class ConfirmationPolicy {
    StateMatch,
    TransportAckOnly,
    EdgeEvent,
};

struct FieldSpec {
    ValueType type{ValueType::String};
    Exposure exposure{Exposure::CustomerUi};
    std::vector<std::string> enum_values;
    std::optional<RangeUInt> numeric_range;
    std::uint64_t max_age_ms{0};
};

struct ActionArgumentSpec {
    ValueType type{ValueType::String};
    std::vector<std::string> enum_values;
    std::optional<RangeUInt> numeric_range;
};

struct ActionSpec {
    std::string id;
    ActionKind kind{ActionKind::Trigger};
    Exposure exposure{Exposure::CustomerUi};
    std::string target_key;
    std::map<std::string, ActionArgumentSpec> arguments;
    std::vector<std::string> boolean_preconditions;
    ConfirmationPolicy confirmation_policy{ConfirmationPolicy::StateMatch};
    std::string confirmation_field;
    std::string confirmation_argument;
    std::map<std::string, Value> confirmation_value_map;
    Value confirmation_fixed_value{};
    std::string paired_release_action;
    std::uint64_t timeout_ms{1500};
    bool coalesce_keep_last{false};
};

struct UiActionRequest {
    std::uint64_t request_id{0};
    std::string action_id;
    ActionKind kind{ActionKind::Trigger};
    std::map<std::string, Value> arguments;
    std::string target_key;
    std::string origin;
    std::uint64_t created_at_ms{0};
    std::uint64_t deadline_ms{0};
};

struct SemanticCommand {
    std::uint64_t request_id{0};
    std::string action_id;
    ActionKind kind{ActionKind::Trigger};
    std::map<std::string, Value> arguments;
};

std::string to_string(const Value& value);
std::string to_string(Quality quality);
std::string to_string(RequestState state);
bool value_matches_type(const Value& value, const FieldSpec& spec);
bool value_matches_argument(const Value& value, const ActionArgumentSpec& spec);

}  // namespace hmi::core
