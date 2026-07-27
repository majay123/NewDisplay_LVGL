#include "hmi/bundle/bundle_integrity.hpp"
#include "hmi/bundle/bundle_resource_store.hpp"
#include "hmi/core/binding_engine.hpp"
#include "hmi/core/command_arbiter.hpp"
#include "hmi/mock/mock_mainboard.hpp"
#include "hmi/mock/mock_profile.hpp"
#include "hmi/mock/mock_runtime_policy.hpp"
#include "hmi/mock/mock_semantic_registry.hpp"
#include "hmi/ports/pc/memory_ui_render_adapter.hpp"
#include "hmi/ui_ir/ui_navigator.hpp"
#include "hmi/ui_runtime/ui_page_runtime.hpp"

#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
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

class MemoryBundleReader final : public hmi::bundle::IBundleReader {
public:
    explicit MemoryBundleReader(const std::vector<std::uint8_t>& bytes) : bytes_(bytes) {}

    bool read(std::size_t offset, void* output, std::size_t size) override {
        if ((output == nullptr && size != 0U) || offset > bytes_.size() ||
            size > bytes_.size() - offset) {
            return false;
        }
        if (size != 0U) {
            std::memcpy(output, bytes_.data() + offset, size);
        }
        return true;
    }

    std::size_t size() const override { return bytes_.size(); }

private:
    const std::vector<std::uint8_t>& bytes_;
};

hmi::ui_ir::UiDocument two_page_document() {
    hmi::ui_ir::UiDocument document;
    document.entry_page_id = "home";

    hmi::ui_ir::UiPage home;
    home.id = "home";
    home.display_profile = "lcd_1024x600_landscape";
    document.pages.push_back(home);

    hmi::ui_ir::UiPage status;
    status.id = "status";
    status.display_profile = "lcd_1024x600_landscape";
    document.pages.push_back(status);
    return document;
}

hmi::ui_ir::UiDocument runtime_document() {
    auto document = two_page_document();
    document.ir_version = 2U;
    document.visual_theme = hmi::ui_ir::UiVisualTheme{
        {0x12U, 0x18U, 0x20U}, {0x28U, 0x34U, 0x43U},
        {0x1FU, 0x26U, 0x2FU}, {0xE6U, 0xEDU, 0xF3U},
        {0x2CU, 0xBEU, 0x78U}, {0x3CU, 0xAAU, 0xF5U},
        {0xEBU, 0xB0U, 0x39U}, {0xDEU, 0x4DU, 0x4DU},
    };
    document.pages[0].title_resource_id = "text.home";
    document.pages[1].title_resource_id = "text.status";
    document.pages[0].resource_ids = {"text.home"};
    document.pages[1].resource_ids = {"text.status"};

    hmi::core::WidgetBinding power;
    power.widget_id = "power_switch";
    power.component_type = "toggle";
    power.field_path = "system.power.state";
    power.action_id = "system.power.set";
    power.action_argument = "state";
    document.pages[0].widgets.push_back(
        {power, {4U, 20U, 42U, 64U}});

    hmi::core::WidgetBinding backrest;
    backrest.widget_id = "backrest_up";
    backrest.component_type = "motion_control";
    backrest.action_id = "posture.backrest.move";
    backrest.action_argument = "direction";
    document.pages[0].widgets.push_back(
        {backrest, {54U, 20U, 42U, 64U}});

    hmi::core::WidgetBinding status_power = power;
    status_power.widget_id = "status_power_switch";
    document.pages[1].widgets.push_back(
        {status_power, {20U, 22U, 60U, 60U}});
    return document;
}


hmi::core::ConditionExpr false_when_mock_availability_is_true(
    const std::string& field_path) {
    hmi::core::ConditionExpr field;
    field.kind = hmi::core::ConditionKind::BoolField;
    field.field_path = field_path;

    hmi::core::ConditionExpr negated;
    negated.kind = hmi::core::ConditionKind::Not;
    negated.children.push_back(std::move(field));
    return negated;
}

hmi::ui_ir::UiDocument input_runtime_document() {
    auto document = runtime_document();
    auto& home_widgets = document.pages[0].widgets;

    auto& power = home_widgets[0].binding;
    power.input_action = hmi::core::UiActionBinding{
        "system.power.set",
        "state",
        hmi::core::UiActionValueSource::ControlValue,
        {},
    };

    auto& backrest = home_widgets[1].binding;
    backrest.input_action = hmi::core::UiActionBinding{
        "posture.backrest.move",
        "direction",
        hmi::core::UiActionValueSource::Literal,
        std::string("up"),
    };
    backrest.release_action_id = "posture.backrest.release";
    hmi::core::ConditionExpr motion_available;
    motion_available.kind = hmi::core::ConditionKind::BoolField;
    motion_available.field_path = "availability.posture.motion";
    backrest.enabled_if = std::move(motion_available);

    const hmi::core::WidgetBinding input_power = power;
    hmi::core::WidgetBinding invisible = input_power;
    invisible.widget_id = "invisible_power_switch";
    invisible.visible_if = false_when_mock_availability_is_true(
        "availability.system.power");
    home_widgets.push_back({invisible, {4U, 86U, 20U, 10U}});

    hmi::core::WidgetBinding disabled = input_power;
    disabled.widget_id = "disabled_power_switch";
    disabled.enabled_if = false_when_mock_availability_is_true(
        "availability.system.power");
    home_widgets.push_back({disabled, {28U, 86U, 20U, 10U}});
    return document;
}

std::vector<hmi::bundle::BundleResourceDescriptor> text_resource_descriptors(
    const std::vector<std::uint8_t>& bytes) {
    const std::string home = "Home\n";
    const std::string status = "Status\n";
    CHECK(bytes.size() == home.size() + status.size());

    hmi::bundle::BundleResourceDescriptor home_resource;
    home_resource.id = "text.home";
    home_resource.type = hmi::bundle::BundleResourceType::TextUtf8;
    home_resource.size = home.size();
    home_resource.sha256 = hmi::bundle::sha256(bytes.data(), home.size());

    hmi::bundle::BundleResourceDescriptor status_resource;
    status_resource.id = "text.status";
    status_resource.type = hmi::bundle::BundleResourceType::TextUtf8;
    status_resource.bundle_offset = home.size();
    status_resource.size = status.size();
    status_resource.sha256 =
        hmi::bundle::sha256(bytes.data() + home.size(), status.size());
    return {home_resource, status_resource};
}

void append_u16(std::vector<std::uint8_t>& bytes, std::uint16_t value) {
    bytes.push_back(static_cast<std::uint8_t>(value & 0xFFU));
    bytes.push_back(static_cast<std::uint8_t>((value >> 8U) & 0xFFU));
}

void append_u32(std::vector<std::uint8_t>& bytes, std::uint32_t value) {
    for (unsigned shift = 0U; shift < 32U; shift += 8U) {
        bytes.push_back(static_cast<std::uint8_t>((value >> shift) & 0xFFU));
    }
}

void store_u16(std::vector<std::uint8_t>& bytes, std::size_t offset,
               std::uint16_t value) {
    bytes.at(offset) = static_cast<std::uint8_t>(value & 0xFFU);
    bytes.at(offset + 1U) = static_cast<std::uint8_t>((value >> 8U) & 0xFFU);
}

void store_u32(std::vector<std::uint8_t>& bytes, std::size_t offset,
               std::uint32_t value) {
    for (unsigned shift = 0U; shift < 32U; shift += 8U) {
        bytes.at(offset + shift / 8U) =
            static_cast<std::uint8_t>((value >> shift) & 0xFFU);
    }
}

std::vector<std::uint8_t> make_bitmap_font(
    const std::vector<std::uint32_t>& codepoints = {0x003FU, 0x0041U, 0x0042U},
    std::uint16_t width = 8U, std::uint16_t height = 8U) {
    std::vector<std::uint8_t> bytes = {'H', 'M', 'I', 'B', 'M', 'F', '1', 0U};
    append_u16(bytes, 20U);
    append_u16(bytes, width);
    append_u16(bytes, height);
    append_u16(bytes, height > 1U ? static_cast<std::uint16_t>(height - 1U) : 1U);
    append_u32(bytes, static_cast<std::uint32_t>(codepoints.size()));
    const auto row_bytes = (static_cast<std::size_t>(width) + 7U) / 8U;
    for (const auto codepoint : codepoints) {
        append_u32(bytes, codepoint);
        append_u16(bytes, width);
        append_u16(bytes, 0U);
        for (std::uint16_t row = 0U; row < height; ++row) {
            for (std::size_t column = 0U; column < row_bytes; ++column) {
                const auto is_last = column + 1U == row_bytes;
                const auto value = is_last && width % 8U != 0U
                    ? static_cast<std::uint8_t>(0xFFU << (8U - width % 8U))
                    : static_cast<std::uint8_t>(0xFFU);
                bytes.push_back(value);
            }
        }
    }
    return bytes;
}

hmi::ui_ir::UiDocument bitmap_font_document() {
    hmi::ui_ir::UiDocument document;
    document.ir_version = 3U;
    document.entry_page_id = "home";
    document.font_resource_id = "font.primary";
    document.visual_theme = runtime_document().visual_theme;

    hmi::ui_ir::UiPage page;
    page.id = "home";
    page.display_profile = "lcd_1024x600_landscape";
    page.title_resource_id = "text.title";
    page.resource_ids = {"font.primary", "text.title", "text.label"};
    hmi::core::WidgetBinding power;
    power.widget_id = "power";
    power.component_type = "toggle";
    power.field_path = "system.power.state";
    power.action_id = "system.power.set";
    power.action_argument = "state";
    hmi::ui_ir::UiWidget widget;
    widget.binding = power;
    widget.layout = hmi::ui_ir::UiNormalizedRect{10U, 20U, 80U, 60U};
    widget.label_resource_id = "text.label";
    page.widgets.push_back(widget);
    document.pages.push_back(page);
    return document;
}

struct BitmapFontResources {
    std::vector<std::uint8_t> bytes;
    std::vector<hmi::bundle::BundleResourceDescriptor> descriptors;
};

BitmapFontResources bitmap_font_resources(const std::vector<std::uint8_t>& font,
                                           const std::string& title = "A",
                                           const std::string& label = "B") {
    BitmapFontResources result;
    result.bytes = font;
    result.bytes.insert(result.bytes.end(), title.begin(), title.end());
    result.bytes.insert(result.bytes.end(), label.begin(), label.end());

    hmi::bundle::BundleResourceDescriptor font_resource;
    font_resource.id = "font.primary";
    font_resource.type = hmi::bundle::BundleResourceType::BitmapFontV1;
    font_resource.size = font.size();
    font_resource.sha256 = hmi::bundle::sha256(font.data(), font.size());

    hmi::bundle::BundleResourceDescriptor title_resource;
    title_resource.id = "text.title";
    title_resource.type = hmi::bundle::BundleResourceType::TextUtf8;
    title_resource.bundle_offset = font.size();
    title_resource.size = title.size();
    title_resource.sha256 = hmi::bundle::sha256(
        result.bytes.data() + title_resource.bundle_offset, title.size());

    hmi::bundle::BundleResourceDescriptor label_resource;
    label_resource.id = "text.label";
    label_resource.type = hmi::bundle::BundleResourceType::TextUtf8;
    label_resource.bundle_offset = font.size() + title.size();
    label_resource.size = label.size();
    label_resource.sha256 = hmi::bundle::sha256(
        result.bytes.data() + label_resource.bundle_offset, label.size());

    result.descriptors = {font_resource, title_resource, label_resource};
    return result;
}

void test_navigation_lifecycle_order() {
    const auto document = two_page_document();
    std::vector<std::string> events;
    hmi::ui_ir::UiNavigator navigator(
        document,
        [&](const hmi::ui_ir::UiPage& page, std::string&) {
            events.push_back("prepare:" + page.id);
            return true;
        },
        [&](const hmi::ui_ir::UiPage& from, const hmi::ui_ir::UiPage& to) {
            events.push_back("leave:" + from.id + "->" + to.id);
        },
        [&](const hmi::ui_ir::UiPage& page, std::string&) {
            events.push_back("enter:" + page.id);
            return true;
        });

    std::string error;
    CHECK(navigator.start(error));
    CHECK(navigator.current_page() != nullptr);
    CHECK(navigator.current_page()->id == "home");
    CHECK(events == std::vector<std::string>({"prepare:home", "enter:home"}));

    error.clear();
    CHECK(!navigator.start(error));
    CHECK(error.find("already started") != std::string::npos);

    events.clear();
    error.clear();
    CHECK(navigator.navigate("home", error));
    CHECK(events.empty());

    error.clear();
    CHECK(!navigator.navigate("missing", error));
    CHECK(error.find("unknown UI page") != std::string::npos);
    CHECK(events.empty());

    error.clear();
    CHECK(navigator.navigate("status", error));
    CHECK(events == std::vector<std::string>(
                        {"prepare:status", "leave:home->status", "enter:status"}));
    CHECK(navigator.current_page() != nullptr);
    CHECK(navigator.current_page()->id == "status");
}

void test_navigate_before_start_is_rejected() {
    const auto document = two_page_document();
    hmi::ui_ir::UiNavigator navigator(document, {}, {}, {});
    std::string error;
    CHECK(!navigator.navigate("status", error));
    CHECK(error.find("has not started") != std::string::npos);
    CHECK(navigator.current_page() == nullptr);
}

void test_unknown_start_page_is_rejected() {
    const auto document = two_page_document();
    hmi::ui_ir::UiNavigator navigator(document, {}, {}, {});
    std::string error;
    CHECK(!navigator.start("missing", error));
    CHECK(error.find("unknown UI page") != std::string::npos);
    CHECK(navigator.current_page() == nullptr);
}

void test_prepare_failure_does_not_leave_current_page() {
    const auto document = two_page_document();
    std::vector<std::string> events;
    bool reject_status = false;
    hmi::ui_ir::UiNavigator navigator(
        document,
        [&](const hmi::ui_ir::UiPage& page, std::string& error) {
            events.push_back("prepare:" + page.id);
            if (page.id == "status" && reject_status) {
                error = "resource validation failed";
                return false;
            }
            return true;
        },
        [&](const hmi::ui_ir::UiPage& from, const hmi::ui_ir::UiPage& to) {
            events.push_back("leave:" + from.id + "->" + to.id);
        },
        [&](const hmi::ui_ir::UiPage& page, std::string&) {
            events.push_back("enter:" + page.id);
            return true;
        });

    std::string error;
    CHECK(navigator.start(error));
    events.clear();
    reject_status = true;
    error.clear();
    CHECK(!navigator.navigate("status", error));
    CHECK(error.find("page preparation failed") != std::string::npos);
    CHECK(events == std::vector<std::string>({"prepare:status"}));
    CHECK(navigator.current_page() != nullptr);
    CHECK(navigator.current_page()->id == "home");
}

void test_enter_failure_occurs_after_safe_leave() {
    const auto document = two_page_document();
    std::vector<std::string> events;
    bool reject_status = false;
    hmi::ui_ir::UiNavigator navigator(
        document,
        [&](const hmi::ui_ir::UiPage& page, std::string&) {
            events.push_back("prepare:" + page.id);
            return true;
        },
        [&](const hmi::ui_ir::UiPage& from, const hmi::ui_ir::UiPage& to) {
            events.push_back("leave:" + from.id + "->" + to.id);
        },
        [&](const hmi::ui_ir::UiPage& page, std::string& error) {
            events.push_back("enter:" + page.id);
            if (page.id == "status" && reject_status) {
                error = "binding activation failed";
                return false;
            }
            return true;
        });

    std::string error;
    CHECK(navigator.start(error));
    events.clear();
    reject_status = true;
    error.clear();
    CHECK(!navigator.navigate("status", error));
    CHECK(error.find("page activation failed") != std::string::npos);
    CHECK(events == std::vector<std::string>(
                        {"prepare:status", "leave:home->status", "enter:status"}));
    CHECK(navigator.current_page() != nullptr);
    CHECK(navigator.current_page()->id == "home");
}

struct RuntimeFixture {
    hmi::core::UiModel model;
    hmi::mock::MockSemanticRegistry semantic_registry;
    hmi::mock::MockChairModelProfile profile;
    hmi::mock::MockRuntimePolicy runtime_policy;
    hmi::mock::MockMainboard mainboard;
    std::uint64_t now{0};
    std::vector<hmi::core::SemanticCommand> sent;
    hmi::core::CommandArbiter arbiter;

    RuntimeFixture()
        : arbiter(model, profile, [&](const hmi::core::SemanticCommand& command,
                                     std::string& error) {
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
};

std::string start_v3_with_font_failure(
    const std::vector<std::uint8_t>& font,
    const std::string& title = "A",
    const std::string& label = "B",
    hmi::ui_runtime::UiPageRuntimeConfig config = {}) {
    RuntimeFixture fixture;
    const auto document = bitmap_font_document();
    auto resource_fixture = bitmap_font_resources(font, title, label);
    MemoryBundleReader reader(resource_fixture.bytes);
    hmi::bundle::BundleResourceStore resources(reader, resource_fixture.descriptors);
    hmi::ports::pc::MemoryUiRenderAdapter renderer({"toggle"});
    hmi::core::BindingEngine bindings(
        fixture.model,
        [&](const std::string& action_id) {
            return fixture.arbiter.customer_action_allowed(action_id);
        },
        [&](const hmi::core::WidgetRenderState& state) { renderer.update_widget(state); });
    hmi::ui_runtime::UiPageRuntime runtime(
        document, resources, bindings, fixture.arbiter, renderer,
        [&]() { return fixture.now; }, config);
    std::string error;
    CHECK(!runtime.start(error));
    CHECK(runtime.current_page() == nullptr);
    CHECK(renderer.active_page() == nullptr);
    CHECK(renderer.lifecycle_events().empty());
    CHECK(bindings.binding_count() == 0U);
    return error;
}

void test_ui_ir_v3_bitmap_font_reaches_render_adapter() {
    RuntimeFixture fixture;
    const auto document = bitmap_font_document();
    auto resource_fixture = bitmap_font_resources(make_bitmap_font());
    MemoryBundleReader reader(resource_fixture.bytes);
    hmi::bundle::BundleResourceStore resources(reader, resource_fixture.descriptors);
    hmi::ports::pc::MemoryUiRenderAdapter renderer({"toggle"});
    hmi::core::BindingEngine bindings(
        fixture.model,
        [&](const std::string& action_id) {
            return fixture.arbiter.customer_action_allowed(action_id);
        },
        [&](const hmi::core::WidgetRenderState& state) { renderer.update_widget(state); });
    hmi::ui_runtime::UiPageRuntime runtime(
        document, resources, bindings, fixture.arbiter, renderer,
        [&]() { return fixture.now; });

    std::string error;
    CHECK(runtime.start(error));
    CHECK(renderer.active_page() != nullptr);
    CHECK(renderer.active_page()->font.has_value());
    CHECK(renderer.active_page()->font->resource_id == "font.primary");
    CHECK(renderer.active_page()->font->glyphs.size() == 3U);
    CHECK(renderer.active_page()->widgets[0].label_resource_id == "text.label");
    CHECK(renderer.text("text.title") != nullptr && *renderer.text("text.title") == "A");
    CHECK(renderer.text("text.label") != nullptr && *renderer.text("text.label") == "B");
    CHECK(renderer.snapshot().find("FONT\tfont.primary\t3") != std::string::npos);
    CHECK(renderer.snapshot().find("LABEL=text.label") != std::string::npos);
}

void test_ui_ir_v3_bitmap_font_rejections() {
    auto bad_magic = make_bitmap_font();
    bad_magic[0] = 'X';
    CHECK(start_v3_with_font_failure(bad_magic).find("invalid bitmap_font_v1 header") !=
          std::string::npos);

    auto bad_count = make_bitmap_font();
    store_u32(bad_count, 16U, 4U);
    CHECK(start_v3_with_font_failure(bad_count).find("size does not match glyph count") !=
          std::string::npos);

    auto nonascending = make_bitmap_font();
    store_u32(nonascending, 36U, 0x003FU);
    CHECK(start_v3_with_font_failure(nonascending).find("glyph record is invalid") !=
          std::string::npos);

    auto reserved = make_bitmap_font();
    store_u16(reserved, 26U, 1U);
    CHECK(start_v3_with_font_failure(reserved).find("glyph record is invalid") !=
          std::string::npos);

    auto padded = make_bitmap_font({0x003FU, 0x0041U, 0x0042U}, 5U, 1U);
    padded[28U] |= 0x01U;
    CHECK(start_v3_with_font_failure(padded).find("non-zero row padding") !=
          std::string::npos);

    CHECK(start_v3_with_font_failure(make_bitmap_font({0x0041U, 0x0042U})).find(
              "missing required U+003F") != std::string::npos);
    CHECK(start_v3_with_font_failure(make_bitmap_font({0x003FU, 0x0041U})).find(
              "does not cover text resource text.label") != std::string::npos);
    CHECK(start_v3_with_font_failure(make_bitmap_font(), "C", "B").find(
              "does not cover text resource text.title") != std::string::npos);

    hmi::ui_runtime::UiPageRuntimeConfig config;
    config.maximum_bitmap_font_resource_size = make_bitmap_font().size() - 1U;
    CHECK(start_v3_with_font_failure(make_bitmap_font(), "A", "B", config).find(
              "exceeds structural/budget limits") != std::string::npos);
}

void test_memory_adapter_rejects_unprepared_font_and_label_references() {
    hmi::ports::pc::MemoryUiRenderAdapter renderer({"toggle"});
    hmi::ui_runtime::UiRenderPage page;
    page.page_id = "home";
    page.display_profile = "display";
    page.widgets.push_back({"power", "toggle"});
    page.widgets[0].label_resource_id = "text.label";
    std::string error;
    CHECK(!renderer.prepare_page(page, error));
    CHECK(error.find("label is not a prepared text resource") != std::string::npos);

    page.widgets[0].label_resource_id.clear();
    page.font = hmi::ui_runtime::UiRenderBitmapFont{};
    error.clear();
    CHECK(!renderer.prepare_page(page, error));
    CHECK(error.find("font metadata is invalid") != std::string::npos);

    page.font = hmi::ui_runtime::UiRenderBitmapFont{
        "text.collision", 8U, 8U, 7U,
        {{0x003FU, 8U, std::vector<std::uint8_t>(8U, 0xFFU)}}};
    page.texts.push_back({"text.collision", "?"});
    error.clear();
    CHECK(!renderer.prepare_page(page, error));
    CHECK(error.find("duplicate or empty render bitmap font resource id") !=
          std::string::npos);
}

void test_page_leave_releases_active_hold() {
    RuntimeFixture fixture;
    const auto document = two_page_document();
    hmi::ui_ir::UiNavigator navigator(
        document,
        [](const hmi::ui_ir::UiPage&, std::string&) { return true; },
        [&](const hmi::ui_ir::UiPage&, const hmi::ui_ir::UiPage&) {
            fixture.arbiter.release_all_holds(fixture.now, "page_leave");
        },
        [](const hmi::ui_ir::UiPage&, std::string&) { return true; });

    std::string error;
    CHECK(navigator.start(error));
    fixture.now = 10U;
    CHECK(fixture.arbiter.submit("posture.backrest.move",
                                 {{"direction", std::string("up")}},
                                 "ui:home:backrest_up", fixture.now, error));
    CHECK(!fixture.sent.empty());
    CHECK(fixture.sent.back().action_id == "posture.backrest.move");

    fixture.now = 20U;
    error.clear();
    CHECK(navigator.navigate("status", error));
    CHECK(fixture.sent.size() >= 2U);
    CHECK(fixture.sent.back().action_id == "posture.backrest.release");
    CHECK(navigator.current_page() != nullptr);
    CHECK(navigator.current_page()->id == "status");
}

void test_page_runtime_drives_typed_pc_renderer() {
    RuntimeFixture fixture;
    auto document = runtime_document();
    document.pages[0].swipe_navigation =
        hmi::ui_ir::UiPageSwipeNavigation{"status", "", 260U};
    const std::string resource_text = "Home\nStatus\n";
    const std::vector<std::uint8_t> resource_bytes(resource_text.begin(), resource_text.end());
    MemoryBundleReader reader(resource_bytes);
    hmi::bundle::BundleResourceStore resources(
        reader, text_resource_descriptors(resource_bytes));
    hmi::ports::pc::MemoryUiRenderAdapter renderer(
        {"toggle", "motion_control"});
    hmi::core::BindingEngine bindings(
        fixture.model,
        [&](const std::string& action_id) {
            return fixture.arbiter.customer_action_allowed(action_id);
        },
        [&](const hmi::core::WidgetRenderState& state) { renderer.update_widget(state); });
    hmi::ui_runtime::UiPageRuntime runtime(
        document, resources, bindings, fixture.arbiter, renderer,
        [&]() { return fixture.now; });

    std::string error;
    CHECK(runtime.start(error));
    CHECK(runtime.current_page() != nullptr);
    CHECK(runtime.current_page()->id == "home");
    CHECK(renderer.active_page() != nullptr);
    CHECK(renderer.active_page()->page_id == "home");
    CHECK(renderer.active_page()->title_resource_id == "text.home");
    CHECK(renderer.active_page()->theme.has_value());
    CHECK(renderer.active_page()->theme.has_value() &&
          renderer.active_page()->theme->primary.green == 0xBEU);
    CHECK(renderer.active_page()->widgets[0].layout.has_value());
    CHECK(renderer.active_page()->widgets[0].layout->x_percent == 4U);
    CHECK(renderer.text("text.home") != nullptr);
    CHECK(*renderer.text("text.home") == "Home\n");
    CHECK(renderer.text("text.status") == nullptr);
    CHECK(renderer.widget_state("power_switch") != nullptr);
    CHECK(renderer.widget_state("backrest_up") != nullptr);
    CHECK(renderer.widget_state("status_power_switch") == nullptr);
    CHECK(renderer.widget_state("power_switch")->reported_value ==
          std::optional<hmi::core::Value>{std::string("off")});
    CHECK(renderer.widget_update_count("power_switch") == 1U);
    CHECK(renderer.snapshot().find("PAGE\thome\tlcd_1024x600_landscape") !=
          std::string::npos);
    CHECK(renderer.snapshot().find("TITLE\ttext.home") != std::string::npos);
    CHECK(renderer.snapshot().find("LAYOUT=4,20,42,64") != std::string::npos);

    fixture.now = 10U;
    CHECK(fixture.arbiter.submit("posture.backrest.move",
                                 {{"direction", std::string("up")}},
                                 "ui:home:backrest_up", fixture.now, error));
    CHECK(fixture.sent.back().action_id == "posture.backrest.move");

    fixture.now = 20U;
    error.clear();
    CHECK(runtime.dispatch_swipe(hmi::ui_runtime::UiSwipeDirection::Left, error));
    CHECK(fixture.sent.back().action_id == "posture.backrest.release");
    CHECK(runtime.current_page() != nullptr);
    CHECK(runtime.current_page()->id == "status");
    CHECK(renderer.active_page() != nullptr);
    CHECK(renderer.active_page()->page_id == "status");
    CHECK(renderer.text("text.home") == nullptr);
    CHECK(renderer.text("text.status") != nullptr);
    CHECK(*renderer.text("text.status") == "Status\n");
    CHECK(renderer.widget_state("backrest_up") == nullptr);
    CHECK(renderer.widget_state("status_power_switch") != nullptr);
    CHECK(bindings.binding_count() == 1U);
    CHECK(renderer.last_error().empty());
    CHECK(renderer.lifecycle_events() == std::vector<std::string>(
        {"prepare:home", "enter:home", "prepare:status",
         "leave:home->status", "enter:status"}));
}

void test_render_prepare_failure_keeps_current_page_and_hold() {
    RuntimeFixture fixture;
    auto document = runtime_document();
    document.pages[1].widgets[0].binding.component_type = "unsupported_component";
    const std::string resource_text = "Home\nStatus\n";
    const std::vector<std::uint8_t> resource_bytes(resource_text.begin(), resource_text.end());
    MemoryBundleReader reader(resource_bytes);
    hmi::bundle::BundleResourceStore resources(
        reader, text_resource_descriptors(resource_bytes));
    hmi::ports::pc::MemoryUiRenderAdapter renderer(
        {"toggle", "motion_control"});
    hmi::core::BindingEngine bindings(
        fixture.model,
        [&](const std::string& action_id) {
            return fixture.arbiter.customer_action_allowed(action_id);
        },
        [&](const hmi::core::WidgetRenderState& state) { renderer.update_widget(state); });
    hmi::ui_runtime::UiPageRuntime runtime(
        document, resources, bindings, fixture.arbiter, renderer,
        [&]() { return fixture.now; });

    std::string error;
    CHECK(runtime.start(error));
    fixture.now = 10U;
    CHECK(fixture.arbiter.submit("posture.backrest.move",
                                 {{"direction", std::string("up")}},
                                 "ui:home:backrest_up", fixture.now, error));
    const auto sent_before_navigation = fixture.sent.size();

    fixture.now = 20U;
    error.clear();
    CHECK(!runtime.navigate("status", error));
    CHECK(error.find("does not support component") != std::string::npos);
    CHECK(fixture.sent.size() == sent_before_navigation);
    CHECK(fixture.sent.back().action_id == "posture.backrest.move");
    CHECK(runtime.current_page() != nullptr);
    CHECK(runtime.current_page()->id == "home");
    CHECK(renderer.active_page() != nullptr);
    CHECK(renderer.active_page()->page_id == "home");
    CHECK(bindings.find_widget("backrest_up") != nullptr);
    CHECK(renderer.lifecycle_events() ==
          std::vector<std::string>({"prepare:home", "enter:home"}));
}

void test_text_budget_failure_does_not_activate_renderer() {
    RuntimeFixture fixture;
    const auto document = runtime_document();
    const std::string resource_text = "Home\nStatus\n";
    const std::vector<std::uint8_t> resource_bytes(resource_text.begin(), resource_text.end());
    MemoryBundleReader reader(resource_bytes);
    hmi::bundle::BundleResourceStore resources(
        reader, text_resource_descriptors(resource_bytes));
    hmi::ports::pc::MemoryUiRenderAdapter renderer(
        {"toggle", "motion_control"});
    hmi::core::BindingEngine bindings(
        fixture.model,
        [&](const std::string& action_id) {
            return fixture.arbiter.customer_action_allowed(action_id);
        },
        [&](const hmi::core::WidgetRenderState& state) { renderer.update_widget(state); });
    hmi::ui_runtime::UiPageRuntimeConfig config;
    config.maximum_text_resource_size = 4U;
    hmi::ui_runtime::UiPageRuntime runtime(
        document, resources, bindings, fixture.arbiter, renderer,
        [&]() { return fixture.now; }, config);

    std::string error;
    CHECK(!runtime.start(error));
    CHECK(error.find("exceeds caller budget") != std::string::npos);
    CHECK(runtime.current_page() == nullptr);
    CHECK(renderer.active_page() == nullptr);
    CHECK(renderer.lifecycle_events().empty());
    CHECK(bindings.binding_count() == 0U);
}


void test_page_runtime_dispatches_component_input_through_v4_bindings() {
    RuntimeFixture fixture;
    const auto document = input_runtime_document();
    const std::string resource_text = "Home\nStatus\n";
    const std::vector<std::uint8_t> resource_bytes(resource_text.begin(), resource_text.end());
    MemoryBundleReader reader(resource_bytes);
    hmi::bundle::BundleResourceStore resources(
        reader, text_resource_descriptors(resource_bytes));
    hmi::ports::pc::MemoryUiRenderAdapter renderer(
        {"toggle", "motion_control"});
    hmi::core::BindingEngine bindings(
        fixture.model,
        [&](const std::string& action_id) {
            return fixture.arbiter.customer_action_allowed(action_id);
        },
        [&](const hmi::core::WidgetRenderState& state) { renderer.update_widget(state); });
    hmi::ui_runtime::UiPageRuntime runtime(
        document, resources, bindings, fixture.arbiter, renderer,
        [&]() { return fixture.now; });

    std::string error;
    CHECK(!runtime.dispatch_input(
        {"power_switch", hmi::ui_runtime::UiInputEventType::Activate,
         hmi::core::Value{std::string("on")}}, error));
    CHECK(error.find("before page runtime start") != std::string::npos);
    CHECK(fixture.sent.empty());

    error.clear();
    if (!runtime.start(error)) {
        std::cerr << "input runtime start failed: " << error << '\n';
        CHECK(false);
    }

    error.clear();
    CHECK(!runtime.dispatch_input(
        {"unknown_widget", hmi::ui_runtime::UiInputEventType::Activate,
         hmi::core::Value{std::string("on")}}, error));
    CHECK(error.find("outside current page") != std::string::npos);

    error.clear();
    CHECK(!runtime.dispatch_input(
        {"power_switch", hmi::ui_runtime::UiInputEventType::ValueChanged, std::nullopt},
        error));
    CHECK(error.find("requires control value") != std::string::npos);

    fixture.now = 10U;
    error.clear();
    CHECK(runtime.dispatch_input(
        {"power_switch", hmi::ui_runtime::UiInputEventType::ValueChanged,
         hmi::core::Value{std::string("on")}}, error));
    CHECK(fixture.sent.size() == 1U);
    CHECK(fixture.sent.back().action_id == "system.power.set");
    CHECK(fixture.sent.back().arguments.at("state") ==
          hmi::core::Value{std::string("on")});

    error.clear();
    CHECK(!runtime.dispatch_input(
        {"backrest_up", hmi::ui_runtime::UiInputEventType::Pressed,
         hmi::core::Value{std::string("down")}}, error));
    CHECK(error.find("cannot override UI literal") != std::string::npos);
    CHECK(fixture.sent.size() == 1U);

    fixture.now = 20U;
    error.clear();
    CHECK(runtime.dispatch_input(
        {"backrest_up", hmi::ui_runtime::UiInputEventType::Pressed, std::nullopt},
        error));
    CHECK(fixture.sent.size() == 2U);
    CHECK(fixture.sent.back().action_id == "posture.backrest.move");
    CHECK(fixture.sent.back().arguments.at("direction") ==
          hmi::core::Value{std::string("up")});

    fixture.now = 30U;
    error.clear();
    CHECK(!runtime.dispatch_input(
        {"backrest_up", hmi::ui_runtime::UiInputEventType::Released,
         hmi::core::Value{std::string("up")}}, error));
    CHECK(error.find("must not carry a value") != std::string::npos);
    CHECK(fixture.sent.size() == 2U);

    error.clear();
    CHECK(runtime.dispatch_input(
        {"backrest_up", hmi::ui_runtime::UiInputEventType::Released, std::nullopt},
        error));
    CHECK(fixture.sent.size() == 3U);
    CHECK(fixture.sent.back().action_id == "posture.backrest.release");
    CHECK(fixture.sent.back().arguments.empty());

    fixture.now = 80U;
    for (auto& patch : fixture.mainboard.tick(fixture.now)) {
        CHECK(fixture.model.apply_patch(patch, error));
    }
    fixture.arbiter.on_model_updated(fixture.now);

    fixture.now = 90U;
    error.clear();
    CHECK(runtime.dispatch_input(
        {"backrest_up", hmi::ui_runtime::UiInputEventType::Pressed, std::nullopt},
        error));
    hmi::core::UiModelPatch disable_motion;
    disable_motion.changes.push_back(
        {"availability.posture.motion", false, hmi::core::Quality::Valid,
         95U, "runtime_test"});
    CHECK(fixture.model.apply_patch(disable_motion, error));
    CHECK(!bindings.is_enabled("backrest_up"));

    fixture.now = 100U;
    error.clear();
    CHECK(runtime.dispatch_input(
        {"backrest_up", hmi::ui_runtime::UiInputEventType::Cancelled, std::nullopt},
        error));
    CHECK(fixture.sent.back().action_id == "posture.backrest.release");

    hmi::core::UiModelPatch enable_motion;
    enable_motion.changes.push_back(
        {"availability.posture.motion", true, hmi::core::Quality::Valid,
         101U, "runtime_test"});
    CHECK(fixture.model.apply_patch(enable_motion, error));
    CHECK(bindings.is_enabled("backrest_up"));

    error.clear();
    CHECK(!runtime.dispatch_input(
        {"power_switch", hmi::ui_runtime::UiInputEventType::Pressed, std::nullopt},
        error));
    CHECK(error.find("incompatible with semantic action kind") != std::string::npos);

    error.clear();
    CHECK(!runtime.dispatch_input(
        {"backrest_up", hmi::ui_runtime::UiInputEventType::Activate, std::nullopt},
        error));
    CHECK(error.find("incompatible with semantic action kind") != std::string::npos);

    error.clear();
    CHECK(!runtime.dispatch_input(
        {"invisible_power_switch", hmi::ui_runtime::UiInputEventType::Activate,
         hmi::core::Value{std::string("off")}}, error));
    CHECK(error.find("invisible widget") != std::string::npos);

    error.clear();
    CHECK(!runtime.dispatch_input(
        {"disabled_power_switch", hmi::ui_runtime::UiInputEventType::Activate,
         hmi::core::Value{std::string("off")}}, error));
    CHECK(error.find("disabled widget") != std::string::npos);

    error.clear();
    CHECK(!runtime.dispatch_input(
        {"power_switch", hmi::ui_runtime::UiInputEventType::Released,
         hmi::core::Value{std::string("off")}}, error));
    CHECK(error.find("no declared release action") != std::string::npos);

    error.clear();
    CHECK(runtime.navigate("status", error));
    error.clear();
    CHECK(!runtime.dispatch_input(
        {"backrest_up", hmi::ui_runtime::UiInputEventType::Pressed, std::nullopt},
        error));
    CHECK(error.find("outside current page") != std::string::npos);
}

void test_page_runtime_does_not_infer_input_from_legacy_ir_fields() {
    RuntimeFixture fixture;
    const auto document = runtime_document();
    const std::string resource_text = "Home\nStatus\n";
    const std::vector<std::uint8_t> resource_bytes(resource_text.begin(), resource_text.end());
    MemoryBundleReader reader(resource_bytes);
    hmi::bundle::BundleResourceStore resources(
        reader, text_resource_descriptors(resource_bytes));
    hmi::ports::pc::MemoryUiRenderAdapter renderer(
        {"toggle", "motion_control"});
    hmi::core::BindingEngine bindings(
        fixture.model,
        [&](const std::string& action_id) {
            return fixture.arbiter.customer_action_allowed(action_id);
        },
        [&](const hmi::core::WidgetRenderState& state) { renderer.update_widget(state); });
    hmi::ui_runtime::UiPageRuntime runtime(
        document, resources, bindings, fixture.arbiter, renderer,
        [&]() { return fixture.now; });

    std::string error;
    CHECK(runtime.start(error));
    error.clear();
    CHECK(!runtime.dispatch_input(
        {"power_switch", hmi::ui_runtime::UiInputEventType::Activate,
         hmi::core::Value{std::string("on")}}, error));
    CHECK(error.find("no UI IR v4 input binding") != std::string::npos);
    CHECK(fixture.sent.empty());
}


void test_widget_visual_resources_reach_renderer_and_reject_non_binary() {
    RuntimeFixture fixture;
    hmi::ui_ir::UiDocument document;
    document.ir_version = 2U;
    document.entry_page_id = "home";

    hmi::ui_ir::UiPage page;
    page.id = "home";
    page.display_profile = "lcd_1024x600_landscape";
    page.resource_ids = {"asset.button.normal", "asset.button.pressed"};
    hmi::ui_ir::UiWidget widget;
    widget.binding.widget_id = "button";
    widget.binding.component_type = "icon";
    widget.binding.navigation_target = "home";
    widget.layout = hmi::ui_ir::UiNormalizedRect{10U, 20U, 30U, 40U};
    widget.visual = hmi::ui_ir::UiWidgetVisual{
        "asset.button.normal", "asset.button.pressed", "", ""};
    page.widgets.push_back(widget);
    document.pages.push_back(page);

    const std::vector<std::uint8_t> bytes{'N', 'P'};
    hmi::bundle::BundleResourceDescriptor normal;
    normal.id = "asset.button.normal";
    normal.type = hmi::bundle::BundleResourceType::BinaryAsset;
    normal.size = 1U;
    normal.sha256 = hmi::bundle::sha256(bytes.data(), 1U);
    hmi::bundle::BundleResourceDescriptor pressed;
    pressed.id = "asset.button.pressed";
    pressed.type = hmi::bundle::BundleResourceType::BinaryAsset;
    pressed.bundle_offset = 1U;
    pressed.size = 1U;
    pressed.sha256 = hmi::bundle::sha256(bytes.data() + 1U, 1U);

    MemoryBundleReader reader(bytes);
    hmi::bundle::BundleResourceStore resources(reader, {normal, pressed});
    hmi::ports::pc::MemoryUiRenderAdapter renderer({"icon"});
    hmi::core::BindingEngine bindings(
        fixture.model,
        [&](const std::string& action_id) {
            return fixture.arbiter.customer_action_allowed(action_id);
        },
        [&](const hmi::core::WidgetRenderState& state) { renderer.update_widget(state); });
    hmi::ui_runtime::UiPageRuntime runtime(
        document, resources, bindings, fixture.arbiter, renderer,
        [&]() { return fixture.now; });

    std::string error;
    CHECK(runtime.start(error));
    CHECK(renderer.active_page() != nullptr);
    CHECK(renderer.active_page()->widgets.size() == 1U);
    CHECK(renderer.active_page()->widgets[0].visual.has_value());
    CHECK(renderer.active_page()->widgets[0].visual->normal_resource_id ==
          "asset.button.normal");
    CHECK(renderer.active_page()->widgets[0].visual->pressed_resource_id ==
          "asset.button.pressed");
    CHECK(renderer.active_page()->verified_binary_resource_ids ==
          std::vector<std::string>({"asset.button.normal", "asset.button.pressed"}));

    auto invalid_document = document;
    invalid_document.pages[0].resource_ids = {"asset.button.normal"};
    invalid_document.pages[0].widgets[0].visual = hmi::ui_ir::UiWidgetVisual{
        "asset.button.normal", "", "", ""};
    hmi::bundle::BundleResourceDescriptor text_visual = normal;
    text_visual.type = hmi::bundle::BundleResourceType::TextUtf8;
    MemoryBundleReader invalid_reader(bytes);
    hmi::bundle::BundleResourceStore invalid_resources(invalid_reader, {text_visual});
    hmi::ports::pc::MemoryUiRenderAdapter invalid_renderer({"icon"});
    hmi::core::BindingEngine invalid_bindings(
        fixture.model,
        [&](const std::string& action_id) {
            return fixture.arbiter.customer_action_allowed(action_id);
        },
        [&](const hmi::core::WidgetRenderState& state) {
            invalid_renderer.update_widget(state);
        });
    hmi::ui_runtime::UiPageRuntime invalid_runtime(
        invalid_document, invalid_resources, invalid_bindings, fixture.arbiter,
        invalid_renderer, [&]() { return fixture.now; });
    error.clear();
    CHECK(!invalid_runtime.start(error));
    CHECK(error.find("widget visual is not a binary_asset resource") !=
          std::string::npos);
    CHECK(invalid_renderer.active_page() == nullptr);
}

void test_page_runtime_artwork_and_navigation_bindings() {
    RuntimeFixture fixture;
    hmi::ui_ir::UiDocument document;
    document.ir_version = 2U;
    document.entry_page_id = "home";

    hmi::ui_ir::UiPage home;
    home.id = "home";
    home.display_profile = "lcd_1024x600_landscape";
    home.artwork_resource_id = "artwork.home";
    home.resource_ids = {"artwork.home"};

    hmi::core::WidgetBinding action_navigation;
    action_navigation.widget_id = "power_then_status";
    action_navigation.component_type = "toggle";
    action_navigation.navigation_target = "status";
    action_navigation.input_action = hmi::core::UiActionBinding{
        "system.power.set", "state",
        hmi::core::UiActionValueSource::ControlValue, {}};
    home.widgets.push_back({action_navigation, {5U, 10U, 20U, 20U}});

    hmi::core::WidgetBinding pure_navigation;
    pure_navigation.widget_id = "go_status";
    pure_navigation.component_type = "toggle";
    pure_navigation.navigation_target = "status";
    home.widgets.push_back({pure_navigation, {30U, 10U, 20U, 20U}});
    document.pages.push_back(home);

    hmi::ui_ir::UiPage status;
    status.id = "status";
    status.display_profile = "lcd_1024x600_landscape";
    document.pages.push_back(status);

    const std::vector<std::uint8_t> bytes{'P', 'N', 'G'};
    hmi::bundle::BundleResourceDescriptor artwork;
    artwork.id = "artwork.home";
    artwork.type = hmi::bundle::BundleResourceType::BinaryAsset;
    artwork.size = bytes.size();
    artwork.sha256 = hmi::bundle::sha256(bytes.data(), bytes.size());
    MemoryBundleReader reader(bytes);
    hmi::bundle::BundleResourceStore resources(reader, {artwork});
    hmi::ports::pc::MemoryUiRenderAdapter renderer({"toggle"});
    hmi::core::BindingEngine bindings(
        fixture.model,
        [&](const std::string& action_id) {
            return fixture.arbiter.customer_action_allowed(action_id);
        },
        [&](const hmi::core::WidgetRenderState& state) { renderer.update_widget(state); });
    hmi::ui_runtime::UiPageRuntime runtime(
        document, resources, bindings, fixture.arbiter, renderer,
        [&]() { return fixture.now; });

    std::string error;
    CHECK(runtime.start(error));
    CHECK(renderer.active_page() != nullptr);
    CHECK(renderer.active_page()->artwork_resource_id == "artwork.home");
    CHECK(renderer.active_page()->verified_binary_resource_ids ==
          std::vector<std::string>{"artwork.home"});

    CHECK(!runtime.dispatch_input(
        {"power_then_status", hmi::ui_runtime::UiInputEventType::Activate, std::nullopt},
        error));
    CHECK(runtime.current_page() != nullptr && runtime.current_page()->id == "home");
    CHECK(fixture.sent.empty());

    error.clear();
    CHECK(!runtime.dispatch_input(
        {"go_status", hmi::ui_runtime::UiInputEventType::ValueChanged, std::nullopt},
        error));
    CHECK(runtime.current_page() != nullptr && runtime.current_page()->id == "home");

    error.clear();
    CHECK(runtime.dispatch_input(
        {"go_status", hmi::ui_runtime::UiInputEventType::Activate, std::nullopt}, error));
    CHECK(runtime.current_page() != nullptr && runtime.current_page()->id == "status");
}

void test_renderer_rejects_out_of_page_widget_update() {
    hmi::ports::pc::MemoryUiRenderAdapter renderer({"toggle"});
    hmi::ui_runtime::UiRenderPage page;
    page.page_id = "home";
    page.display_profile = "lcd_1024x600_landscape";
    page.widgets.push_back({"power", "toggle"});
    std::string error;
    CHECK(renderer.prepare_page(page, error));
    renderer.enter_page("home");

    hmi::core::WidgetRenderState state;
    state.widget_id = "foreign";
    state.component_type = "toggle";
    renderer.update_widget(state);
    CHECK(renderer.last_error().find("outside the active page") != std::string::npos);
    CHECK(renderer.widget_state("foreign") == nullptr);
}

}  // namespace

int main() {
    test_navigation_lifecycle_order();
    test_navigate_before_start_is_rejected();
    test_unknown_start_page_is_rejected();
    test_prepare_failure_does_not_leave_current_page();
    test_enter_failure_occurs_after_safe_leave();
    test_ui_ir_v3_bitmap_font_reaches_render_adapter();
    test_ui_ir_v3_bitmap_font_rejections();
    test_memory_adapter_rejects_unprepared_font_and_label_references();
    test_page_leave_releases_active_hold();
    test_page_runtime_drives_typed_pc_renderer();
    test_render_prepare_failure_keeps_current_page_and_hold();
    test_text_budget_failure_does_not_activate_renderer();
    test_page_runtime_dispatches_component_input_through_v4_bindings();
    test_page_runtime_does_not_infer_input_from_legacy_ir_fields();
    test_widget_visual_resources_reach_renderer_and_reject_non_binary();
    test_page_runtime_artwork_and_navigation_bindings();
    test_renderer_rejects_out_of_page_widget_update();
    std::cout << "[ui-runtime-tests] PASS\n";
    return 0;
}
