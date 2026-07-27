#include "hmi/core/binding_engine.hpp"
#include "hmi/core/command_arbiter.hpp"
#include "hmi/mock/mock_mainboard.hpp"
#include "hmi/mock/mock_profile.hpp"
#include "hmi/mock/mock_semantic_registry.hpp"
#include "hmi/mock/mock_runtime_policy.hpp"

#include <cstdlib>
#include <iostream>
#include <string>
#include <vector>

namespace {

#define CHECK(condition)                                                                          \
    do {                                                                                          \
        if (!(condition)) {                                                                       \
            std::cerr << "CHECK failed at " << __FILE__ << ':' << __LINE__ << ": " #condition   \
                      << '\n';                                                                    \
            std::exit(1);                                                                         \
        }                                                                                         \
    } while (false)

struct Fixture {
    hmi::core::UiModel model;
    hmi::mock::MockSemanticRegistry semantic_registry;
    hmi::mock::MockChairModelProfile profile;
    hmi::mock::MockRuntimePolicy runtime_policy;
    hmi::mock::MockMainboard mainboard;
    std::uint64_t now{0};
    std::vector<hmi::core::SemanticCommand> sent;
    hmi::core::CommandArbiter arbiter;

    Fixture()
        : arbiter(model, profile, [&](const hmi::core::SemanticCommand& command, std::string& error) {
              sent.push_back(command);
              return mainboard.accept(command, now, error);
          }) {
        std::string error;
        CHECK(semantic_registry.install(model, error));
        CHECK(profile.configure_freshness(model, error));
        CHECK(profile.project_capabilities_and_ranges(model, now, error));
        CHECK(runtime_policy.project_availability(model, now, error));
        CHECK(model.apply_patch(mainboard.initial_state(now), error));
    }

    void advance(std::uint64_t target) {
        now = target;
        for (auto& patch : mainboard.tick(now)) {
            std::string error;
            CHECK(model.apply_patch(patch, error));
            arbiter.on_model_updated(now);
        }
        arbiter.tick(now);
    }
};

void test_patch_is_atomic() {
    Fixture fixture;
    const auto old_revision = fixture.model.revision();
    const auto old_intensity = fixture.model.find("upper_core.intensity")->reported_value;
    hmi::core::UiModelPatch patch;
    patch.changes = {
        {"upper_core.intensity", std::int64_t{4}, hmi::core::Quality::Valid, 10, "test"},
        {"not.registered", true, hmi::core::Quality::Valid, 10, "test"},
    };
    std::string error;
    CHECK(!fixture.model.apply_patch(patch, error));
    CHECK(fixture.model.revision() == old_revision);
    CHECK(fixture.model.find("upper_core.intensity")->reported_value == old_intensity);
}

void test_reported_value_is_not_optimistic() {
    Fixture fixture;
    std::string error;
    fixture.now = 10;
    CHECK(fixture.arbiter.submit("upper_core.set_intensity", {{"level", std::int64_t{4}}},
                                 "test", fixture.now, error));
    const auto* pending = fixture.model.find("upper_core.intensity");
    CHECK(std::get<std::int64_t>(pending->reported_value) == 2);
    CHECK(pending->pending);
    CHECK(std::get<std::int64_t>(pending->desired_value) == 4);
    CHECK(pending->request_state == hmi::core::RequestState::WaitReport);

    fixture.advance(70);
    const auto* confirmed = fixture.model.find("upper_core.intensity");
    CHECK(std::get<std::int64_t>(confirmed->reported_value) == 4);
    CHECK(!confirmed->pending);
    CHECK(confirmed->request_state == hmi::core::RequestState::Confirmed);
}

void test_keep_last_coalescing() {
    Fixture fixture;
    std::string error;
    fixture.now = 10;
    CHECK(fixture.arbiter.submit("upper_core.set_intensity", {{"level", std::int64_t{3}}},
                                 "test", fixture.now, error));
    CHECK(fixture.arbiter.submit("upper_core.set_intensity", {{"level", std::int64_t{5}}},
                                 "test", fixture.now + 1, error));
    CHECK(fixture.sent.size() == 1U);
    CHECK(std::get<std::int64_t>(fixture.model.find("upper_core.intensity")->desired_value) == 5);
    fixture.advance(70);
    CHECK(fixture.sent.size() == 2U);
    fixture.advance(130);
    CHECK(std::get<std::int64_t>(fixture.model.find("upper_core.intensity")->reported_value) == 5);
    CHECK(fixture.model.find("upper_core.intensity")->request_state ==
          hmi::core::RequestState::Confirmed);
}

void test_timeout_does_not_change_reported_value() {
    Fixture fixture;
    fixture.mainboard.set_drop_reports(true);
    std::string error;
    fixture.now = 10;
    CHECK(fixture.arbiter.submit("system.power.set", {{"state", std::string("on")}},
                                 "test", fixture.now, error));
    fixture.advance(2000);
    const auto* field = fixture.model.find("system.power.state");
    CHECK(std::get<std::string>(field->reported_value) == "off");
    CHECK(!field->pending);
    CHECK(field->request_state == hmi::core::RequestState::Timeout);
}

void test_hold_is_released_on_page_leave() {
    Fixture fixture;
    std::string error;
    fixture.now = 10;
    CHECK(fixture.arbiter.submit("posture.backrest.move", {{"direction", std::string("up")}},
                                 "test", fixture.now, error));
    fixture.advance(70);
    CHECK(std::get<std::string>(fixture.model.find("posture.backrest.motion_state")->reported_value) ==
          "moving_up");
    fixture.arbiter.release_all_holds(80, "page_leave");
    CHECK(fixture.sent.back().action_id == "posture.backrest.release");
    fixture.advance(140);
    CHECK(std::get<std::string>(fixture.model.find("posture.backrest.motion_state")->reported_value) ==
          "stopped");
}


void test_hold_max_duration_forces_release() {
    Fixture fixture;
    std::string error;
    fixture.now = 10;
    CHECK(fixture.arbiter.submit("posture.backrest.move", {{"direction", std::string("up")}},
                                 "test", fixture.now, error));
    fixture.advance(70);
    const auto sent_before_deadline = fixture.sent.size();
    fixture.advance(600);
    CHECK(fixture.sent.size() == sent_before_deadline + 1U);
    CHECK(fixture.sent.back().action_id == "posture.backrest.release");
}

void test_conditions_are_typed_and_quality_aware() {
    using hmi::core::ConditionExpr;
    using hmi::core::Exposure;
    using hmi::core::FieldSpec;
    using hmi::core::Quality;
    using hmi::core::UiModel;
    using hmi::core::UiModelPatch;
    using hmi::core::ValueType;

    UiModel model;
    std::string error;
    CHECK(model.define_field("condition.ready",
                             FieldSpec{ValueType::Boolean, Exposure::CustomerUi, {}, {}, 0},
                             error));
    CHECK(model.define_field("condition.mode",
                             FieldSpec{ValueType::Enum, Exposure::CustomerUi,
                                       {"off", "on", "fault"}, {}, 0},
                             error));
    CHECK(model.define_field("condition.level",
                             FieldSpec{ValueType::Integer, Exposure::CustomerUi, {},
                                       hmi::core::RangeUInt{0, 10, 1}, 10},
                             error));
    CHECK(model.apply_patch(
        UiModelPatch{{
            {"condition.ready", true, Quality::Valid, 10, "test"},
            {"condition.mode", std::string("on"), Quality::Valid, 10, "test"},
            {"condition.level", std::int64_t{3}, Quality::Valid, 10, "test"},
        }},
        error));

    ConditionExpr all;
    CHECK(hmi::core::parse_condition_postfix(
        "b:condition.ready e:condition.mode:on r:condition.level:1:5 a:3", all, error));
    CHECK(hmi::core::validate_condition(all, model, error));
    CHECK(hmi::core::evaluate_condition(all, model));

    ConditionExpr any_not;
    CHECK(hmi::core::parse_condition_postfix(
        "e:condition.mode:fault n b:condition.ready o:2", any_not, error));
    CHECK(hmi::core::validate_condition(any_not, model, error));
    CHECK(hmi::core::evaluate_condition(any_not, model));

    ConditionExpr field_valid;
    CHECK(hmi::core::parse_condition_postfix("v:condition.level", field_valid, error));
    CHECK(hmi::core::validate_condition(field_valid, model, error));
    CHECK(hmi::core::evaluate_condition(field_valid, model));

    CHECK(model.mark_stale(21));
    CHECK(!hmi::core::evaluate_condition(all, model));
    CHECK(!hmi::core::evaluate_condition(field_valid, model));

    CHECK(model.apply_patch(
        UiModelPatch{{{"condition.mode", std::string("on"), Quality::Invalid, 22, "test"}}},
        error));
    ConditionExpr equals;
    CHECK(hmi::core::parse_condition_postfix("e:condition.mode:on", equals, error));
    CHECK(hmi::core::validate_condition(equals, model, error));
    CHECK(!hmi::core::evaluate_condition(equals, model));
}

void test_condition_rejects_unknown_operator_field_and_type() {
    hmi::core::UiModel model;
    std::string error;
    CHECK(model.define_field(
        "condition.mode",
        {hmi::core::ValueType::Enum, hmi::core::Exposure::CustomerUi, {"off", "on"}, {}, 0},
        error));

    hmi::core::ConditionExpr condition;
    CHECK(!hmi::core::parse_condition_postfix("call:unsafe", condition, error));
    CHECK(hmi::core::parse_condition_postfix("b:condition.unknown", condition, error));
    CHECK(!hmi::core::validate_condition(condition, model, error));
    CHECK(hmi::core::parse_condition_postfix("b:condition.mode", condition, error));
    CHECK(!hmi::core::validate_condition(condition, model, error));
}

void test_binding_reacts_to_condition_dependencies() {
    hmi::core::UiModel model;
    std::string error;
    CHECK(model.define_field(
        "system.power.state",
        {hmi::core::ValueType::Enum, hmi::core::Exposure::CustomerUi, {"off", "on"}, {}, 0},
        error));
    CHECK(model.define_field(
        "upper_core.intensity",
        {hmi::core::ValueType::Integer, hmi::core::Exposure::CustomerUi, {},
         hmi::core::RangeUInt{0, 5, 1}, 0},
        error));
    CHECK(model.apply_patch(
        {{{"system.power.state", std::string("off"), hmi::core::Quality::Valid, 0, "test"},
          {"upper_core.intensity", std::int64_t{2}, hmi::core::Quality::Valid, 0, "test"}}},
        error));

    std::vector<hmi::core::WidgetRenderState> renders;
    hmi::core::BindingEngine binding(
        model, [](const std::string&) { return true; },
        [&](const hmi::core::WidgetRenderState& state) { renders.push_back(state); });
    hmi::core::ConditionExpr enabled;
    CHECK(hmi::core::parse_condition_postfix("e:system.power.state:on", enabled, error));
    hmi::core::WidgetBinding widget;
    widget.widget_id = "intensity";
    widget.component_type = "level_selector";
    widget.field_path = "upper_core.intensity";
    widget.enabled_if = enabled;
    CHECK(binding.add_binding(std::move(widget), error));
    binding.render_all();
    CHECK(!binding.is_enabled("intensity"));
    CHECK(renders.size() == 1U);
    CHECK(renders.back().widget_id == "intensity");
    CHECK(renders.back().component_type == "level_selector");
    CHECK(renders.back().reported_value ==
          std::optional<hmi::core::Value>{std::int64_t{2}});
    CHECK(renders.back().quality == hmi::core::Quality::Valid);
    CHECK(!renders.back().enabled);
    CHECK(hmi::core::format_widget_render_state(renders.back()).find("enabled=false") !=
          std::string::npos);

    CHECK(model.apply_patch(
        {{{"system.power.state", std::string("on"), hmi::core::Quality::Valid, 1, "test"}}},
        error));
    CHECK(binding.is_enabled("intensity"));
    CHECK(renders.size() == 2U);
    CHECK(renders.back().enabled);
    CHECK(hmi::core::format_widget_render_state(renders.back()).find("enabled=true") !=
          std::string::npos);
}

void test_binding_rejects_non_customer_field() {
    hmi::core::UiModel model;
    std::string error;
    CHECK(model.define_field("secret", {hmi::core::ValueType::String,
                                         hmi::core::Exposure::Sensitive, {}, {}, 0}, error));
    hmi::core::BindingEngine binding(model, [](const std::string&) { return true; },
                                     [](const hmi::core::WidgetRenderState&) {});
    hmi::core::WidgetBinding bad;
    bad.widget_id = "bad";
    bad.component_type = "text";
    bad.field_path = "secret";
    CHECK(!binding.add_binding(std::move(bad), error));
}

}  // namespace

int main() {
    test_patch_is_atomic();
    test_reported_value_is_not_optimistic();
    test_keep_last_coalescing();
    test_timeout_does_not_change_reported_value();
    test_hold_is_released_on_page_leave();
    test_hold_max_duration_forces_release();
    test_conditions_are_typed_and_quality_aware();
    test_condition_rejects_unknown_operator_field_and_type();
    test_binding_reacts_to_condition_dependencies();
    test_binding_rejects_non_customer_field();
    std::cout << "hmi_core_tests: PASS\n";
    return 0;
}
