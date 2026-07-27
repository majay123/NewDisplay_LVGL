#pragma once

#include "hmi/ports/pc/memory_ui_render_adapter.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace hmi::ports::pc {

struct RasterDisplayProfile {
    std::string id;
    std::uint32_t width{0};
    std::uint32_t height{0};
};

// 只包含平台输入命中测试所需的安全几何信息，不包含 Action、Profile 或协议数据。
struct RasterWidgetRegion {
    std::string widget_id;
    std::string component_type;
    std::uint32_t x{0};
    std::uint32_t y{0};
    std::uint32_t width{0};
    std::uint32_t height{0};

    bool contains(std::int32_t point_x, std::int32_t point_y) const;
};

// 纯 C++、无窗口系统依赖的软件光栅端口。
// 它把平台无关页面和 WidgetRenderState 绘制为确定性 RGB 帧，主要用于
// Windows/macOS 共用的 PC 模拟与图像回归。当前布局是诊断布局，不是客户页面像素布局。
class SoftwareRasterUiRenderAdapter final : public ui_runtime::IUiRenderAdapter {
public:
    SoftwareRasterUiRenderAdapter(std::vector<RasterDisplayProfile> display_profiles,
                                  std::vector<std::string> supported_components);

    bool prepare_page(const ui_runtime::UiRenderPage& page, std::string& error) override;
    void leave_page(const std::string& from_page_id,
                    const std::string& to_page_id) override;
    void enter_page(const std::string& page_id) override;
    void update_widget(const core::WidgetRenderState& state) override;

    const MemoryUiRenderAdapter& state_store() const { return state_store_; }
    std::uint32_t width() const { return width_; }
    std::uint32_t height() const { return height_; }
    const std::vector<std::uint8_t>& rgb_pixels() const { return pixels_; }
    const std::vector<RasterWidgetRegion>& widget_regions() const {
        return widget_regions_;
    }
    const RasterWidgetRegion* widget_region(const std::string& widget_id) const;
    const RasterWidgetRegion* hit_test(std::int32_t x, std::int32_t y) const;
    std::uint64_t frame_hash() const;
    std::string frame_hash_hex() const;
    std::vector<std::uint8_t> ppm_bytes() const;
    bool write_ppm(const std::string& path, std::string& error) const;
    const std::string& last_error() const { return last_error_; }

private:
    const RasterDisplayProfile* find_profile(const std::string& id) const;
    void render_frame();

    std::vector<RasterDisplayProfile> display_profiles_;
    MemoryUiRenderAdapter state_store_;
    const RasterDisplayProfile* prepared_profile_{nullptr};
    const RasterDisplayProfile* active_profile_{nullptr};
    std::uint32_t width_{0};
    std::uint32_t height_{0};
    std::vector<std::uint8_t> pixels_;
    std::vector<RasterWidgetRegion> widget_regions_;
    std::string last_error_;
};

}  // namespace hmi::ports::pc
