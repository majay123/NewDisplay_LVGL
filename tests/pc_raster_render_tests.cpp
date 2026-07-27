#include "hmi/ports/pc/software_raster_ui_render_adapter.hpp"

#include <cstdint>
#include <iostream>
#include <string>
#include <vector>

namespace {

int failures = 0;

#define CHECK(condition)                                                            \
    do {                                                                            \
        if (!(condition)) {                                                         \
            std::cerr << "CHECK failed: " #condition << " at " << __FILE__ << ':' \
                      << __LINE__ << '\n';                                         \
            ++failures;                                                             \
        }                                                                           \
    } while (false)

hmi::ui_runtime::UiRenderTheme raster_theme() {
    return {
        {0x12U, 0x18U, 0x20U},
        {0x28U, 0x34U, 0x43U},
        {0x1FU, 0x26U, 0x2FU},
        {0xE6U, 0xEDU, 0xF3U},
        {0x2CU, 0xBEU, 0x78U},
        {0x3CU, 0xAAU, 0xF5U},
        {0xEBU, 0xB0U, 0x39U},
        {0xDEU, 0x4DU, 0x4DU},
    };
}

hmi::ui_runtime::UiRenderPage raster_page() {
    hmi::ui_runtime::UiRenderPage page;
    page.page_id = "diagnostic";
    page.display_profile = "test_320x180";
    page.title_resource_id = "text.title";
    page.theme = raster_theme();
    page.texts.push_back({"text.title", "Raster authored visual\n"});
    page.widgets.push_back({"power", "toggle", {3U, 30U, 30U, 60U}});
    page.widgets.push_back({"intensity", "level_selector", {35U, 30U, 30U, 60U}});
    page.widgets.push_back({"backrest", "motion_control", {67U, 30U, 30U, 60U}});
    return page;
}

hmi::ui_runtime::UiRenderPage bitmap_font_page() {
    auto page = raster_page();
    page.title_resource_id = "text.title";
    page.texts.clear();
    page.texts.push_back({"text.title", "A"});
    page.texts.push_back({"text.label.power", "B"});
    page.texts.push_back({"text.label.intensity", "A"});
    page.texts.push_back({"text.label.backrest", "B"});
    page.widgets[0].label_resource_id = "text.label.power";
    page.widgets[1].label_resource_id = "text.label.intensity";
    page.widgets[2].label_resource_id = "text.label.backrest";

    hmi::ui_runtime::UiRenderBitmapFont font;
    font.resource_id = "font.primary";
    font.cell_width = 8U;
    font.cell_height = 8U;
    font.baseline = 7U;
    font.glyphs.push_back({0x003FU, 8U, {0x70U, 0x88U, 0x08U, 0x10U,
                                        0x20U, 0x00U, 0x20U, 0x00U}});
    font.glyphs.push_back({0x0041U, 8U, std::vector<std::uint8_t>(8U, 0xFFU)});
    font.glyphs.push_back({0x0042U, 8U, {0x80U, 0x80U, 0x80U, 0x80U,
                                        0x80U, 0x80U, 0x80U, 0x80U}});
    page.font = font;
    return page;
}

std::vector<std::uint8_t> pixel_at(
    const hmi::ports::pc::SoftwareRasterUiRenderAdapter& renderer,
    std::uint32_t x, std::uint32_t y) {
    const auto offset = (static_cast<std::size_t>(y) * renderer.width() + x) * 3U;
    const auto& pixels = renderer.rgb_pixels();
    if (offset + 2U >= pixels.size()) {
        return {};
    }
    return {pixels[offset], pixels[offset + 1U], pixels[offset + 2U]};
}

hmi::core::WidgetRenderState state_for(const std::string& id,
                                       const std::string& component) {
    hmi::core::WidgetRenderState state;
    state.widget_id = id;
    state.component_type = component;
    state.visible = true;
    state.enabled = true;
    state.quality = hmi::core::Quality::Valid;
    return state;
}

void render_sample_state(hmi::ports::pc::SoftwareRasterUiRenderAdapter& renderer) {
    auto power = state_for("power", "toggle");
    power.reported_value = std::string("on");
    renderer.update_widget(power);

    auto intensity = state_for("intensity", "level_selector");
    intensity.reported_value = std::int64_t{5};
    intensity.desired_value = std::int64_t{3};
    intensity.pending = true;
    intensity.request_state = hmi::core::RequestState::WaitReport;
    renderer.update_widget(intensity);

    auto backrest = state_for("backrest", "motion_control");
    backrest.pending = true;
    backrest.request_state = hmi::core::RequestState::Sent;
    renderer.update_widget(backrest);
}

std::string render_hash(const hmi::ui_runtime::UiRenderPage& page) {
    hmi::ports::pc::SoftwareRasterUiRenderAdapter renderer(
        {{"test_320x180", 320U, 180U}},
        {"toggle", "level_selector", "motion_control"});
    std::string error;
    if (!renderer.prepare_page(page, error)) {
        return "prepare-error:" + error;
    }
    renderer.enter_page(page.page_id);
    render_sample_state(renderer);
    return renderer.frame_hash_hex();
}

void test_authored_visual_raster_is_deterministic() {
    hmi::ports::pc::SoftwareRasterUiRenderAdapter renderer(
        {{"test_320x180", 320U, 180U}},
        {"toggle", "level_selector", "motion_control"});
    std::string error;
    CHECK(renderer.prepare_page(raster_page(), error));
    renderer.enter_page("diagnostic");
    CHECK(renderer.last_error().empty());
    CHECK(renderer.width() == 320U);
    CHECK(renderer.height() == 180U);

    render_sample_state(renderer);

    const auto ppm = renderer.ppm_bytes();
    const std::string header(ppm.begin(), ppm.begin() + 15);
    CHECK(header == "P6\n320 180\n255\n");
    CHECK(ppm.size() == 15U + 320U * 180U * 3U);
    CHECK(renderer.rgb_pixels().size() == 320U * 180U * 3U);
    CHECK(renderer.frame_hash_hex() == "6c556f619f48ce27");
    CHECK(renderer.state_store().snapshot().find("TITLE\ttext.title") !=
          std::string::npos);
    CHECK(renderer.state_store().snapshot().find("LAYOUT=3,30,30,60") !=
          std::string::npos);

    auto invalid = state_for("outside", "toggle");
    renderer.update_widget(invalid);
    CHECK(!renderer.last_error().empty());
    auto power = state_for("power", "toggle");
    power.reported_value = std::string("on");
    renderer.update_widget(power);
    CHECK(renderer.last_error().empty());

    renderer.leave_page("diagnostic", "next");
    CHECK(renderer.width() == 0U);
    CHECK(renderer.height() == 0U);
    CHECK(renderer.ppm_bytes().empty());
}

void test_bitmap_font_renders_authored_title_and_widget_labels() {
    hmi::ports::pc::SoftwareRasterUiRenderAdapter renderer(
        {{"test_320x180", 320U, 180U}},
        {"toggle", "level_selector", "motion_control"});
    std::string error;
    const auto page = bitmap_font_page();
    CHECK(renderer.prepare_page(page, error));
    renderer.enter_page(page.page_id);
    render_sample_state(renderer);

    CHECK(pixel_at(renderer, 96U, 8U) ==
          std::vector<std::uint8_t>({0xE6U, 0xEDU, 0xF3U}));
    CHECK(pixel_at(renderer, 53U, 62U) ==
          std::vector<std::uint8_t>({0xE6U, 0xEDU, 0xF3U}));
    const auto baseline = renderer.frame_hash_hex();
    CHECK(render_hash(page) == baseline);
    CHECK(render_hash(page) == baseline);

    auto changed_label = page;
    changed_label.texts[1].text = "A";
    CHECK(render_hash(changed_label) != baseline);

    auto narrow = page;
    narrow.widgets[0].layout = hmi::ui_runtime::UiRenderNormalizedRect{3U, 30U, 4U, 60U};
    CHECK(render_hash(narrow) == render_hash(narrow));
}

void test_theme_and_layout_change_pixels() {
    const auto baseline = render_hash(raster_page());

    auto recolored = raster_page();
    recolored.theme->primary = {0xAAU, 0x11U, 0x22U};
    CHECK(render_hash(recolored) != baseline);

    auto moved = raster_page();
    moved.widgets[0].layout = hmi::ui_runtime::UiRenderNormalizedRect{5U, 30U, 28U, 60U};
    CHECK(render_hash(moved) != baseline);
}

void test_legacy_page_uses_automatic_layout() {
    auto page = raster_page();
    page.title_resource_id.clear();
    page.theme.reset();
    for (auto& widget : page.widgets) {
        widget.layout.reset();
    }
    CHECK(render_hash(page).find("prepare-error:") != 0U);
}

void test_invalid_visual_page_is_rejected_before_activation() {
    hmi::ports::pc::SoftwareRasterUiRenderAdapter renderer(
        {{"test_320x180", 320U, 180U}},
        {"toggle", "level_selector", "motion_control"});
    std::string error;

    auto unknown_profile = raster_page();
    unknown_profile.display_profile = "unregistered";
    CHECK(!renderer.prepare_page(unknown_profile, error));
    CHECK(error.find("no display profile") != std::string::npos);
    CHECK(renderer.state_store().active_page() == nullptr);

    auto missing_title = raster_page();
    missing_title.texts.clear();
    error.clear();
    CHECK(!renderer.prepare_page(missing_title, error));
    CHECK(error.find("title is not a prepared text resource") != std::string::npos);

    auto mixed = raster_page();
    mixed.widgets[1].layout.reset();
    error.clear();
    CHECK(!renderer.prepare_page(mixed, error));
    CHECK(error.find("mixes authored and automatic layouts") != std::string::npos);

    auto out_of_bounds = raster_page();
    out_of_bounds.widgets[0].layout =
        hmi::ui_runtime::UiRenderNormalizedRect{80U, 30U, 30U, 60U};
    error.clear();
    CHECK(!renderer.prepare_page(out_of_bounds, error));
    CHECK(error.find("outside display or to zero pixels") != std::string::npos);
}

}  // namespace

int main() {
    test_authored_visual_raster_is_deterministic();
    test_bitmap_font_renders_authored_title_and_widget_labels();
    test_theme_and_layout_change_pixels();
    test_legacy_page_uses_automatic_layout();
    test_invalid_visual_page_is_rejected_before_activation();
    if (failures != 0) {
        std::cerr << failures << " PC raster render test(s) failed\n";
        return 1;
    }
    std::cout << "PC raster render tests passed\n";
    return 0;
}
