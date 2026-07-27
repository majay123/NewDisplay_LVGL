#pragma once

#include "hmi/core/types.hpp"

#include <functional>
#include <map>
#include <string>
#include <vector>

namespace hmi::core {

struct ModelField {
    Value reported_value{};
    Quality quality{Quality::Unknown};
    std::uint64_t updated_at_ms{0};
    std::uint64_t source_revision{0};
    bool pending{false};
    Value desired_value{};
    RequestState request_state{RequestState::None};
    std::string last_error;
};

struct FieldChange {
    std::string path;
    Value value;
    Quality quality{Quality::Valid};
    std::uint64_t updated_at_ms{0};
    std::string source;
};

struct UiModelPatch {
    std::vector<FieldChange> changes;
};

class UiModel {
public:
    using Observer = std::function<void(const std::vector<std::string>&, std::uint64_t)>;

    bool define_field(std::string path, FieldSpec spec, std::string& error);
    bool set_max_age(const std::string& path, std::uint64_t max_age_ms, std::string& error);
    bool apply_patch(const UiModelPatch& patch, std::string& error);
    bool mark_stale(std::uint64_t now_ms);

    const ModelField* find(const std::string& path) const;
    const FieldSpec* spec(const std::string& path) const;
    bool has_field(const std::string& path) const;
    std::uint64_t revision() const { return revision_; }

    bool set_request_state(const std::string& path,
                           bool pending,
                           const Value& desired_value,
                           RequestState state,
                           std::string error_text,
                           std::string& error);

    void subscribe(Observer observer);

private:
    void notify(const std::vector<std::string>& paths);

    std::map<std::string, FieldSpec> specs_;
    std::map<std::string, ModelField> fields_;
    std::vector<Observer> observers_;
    std::uint64_t revision_{0};
};

}  // namespace hmi::core
