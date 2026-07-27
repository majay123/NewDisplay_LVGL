# PC Render/Input Port（阶段 A）

PC 端口由无窗口软件渲染、平台无关原始指针适配器和可选 SDL2/SDL3 窗口壳组成。默认构建不依赖 SDL、LVGL 或宿主窗口系统；只有显式启用 `HMI_ENABLE_SDL_PC_PORT=ON` 时才查找 SDL。

## 1. 渲染端口

两个实现均只消费平台无关的 `UiRenderPage` 与类型化 `WidgetRenderState`：

- `MemoryUiRenderAdapter`：验证并保存当前页、标题资源、主题、归一化布局、已解析文案、已解码位图字体和组件状态，生成稳定文本快照，用于生命周期、权限边界和状态回归；
- `SoftwareRasterUiRenderAdapter`：从应用显式注册的 Display Profile 取得画布尺寸，把 UI IR v2/v3/v4 百分比布局映射为像素矩形，消费八个标准主题颜色角色，并在 v3/v4 页面使用 `bitmap_font_v1` 绘制可读标题和组件标签，生成确定性 RGB 帧、PPM（P6）文件与 FNV-1a 帧摘要；同时保存与实际绘制矩形一致的只读 `RasterWidgetRegion`，供安全命中测试使用。

### UI IR v3/v4 渲染行为

- `background/surface/surface_disabled/foreground` 控制画布、组件和前景；
- `primary/pending/warning/error` 分别表达有效、等待、陈旧/目标和错误状态；
- 页面标题和组件标签使用 Runtime 已校验的 `text_utf8` 与解码后的 `bitmap_font_v1`；
- 字形采用 1-bit 掩码和整数最近邻缩放，不依赖宿主字体栅格器，确保 Windows/macOS 对相同输入生成相同像素；
- 所有组件必须全部使用作者布局或全部使用自动布局，禁止同页混用；
- Prepare 阶段拒绝非法百分比、越界矩形、映射后零像素矩形、缺失标题/标签文案、非法字体元数据、资源 ID 冲突和字体缺字；
- 命中测试使用实际像素矩形和半开区间 `x <= px < x + width`、`y <= py < y + height`；重叠时命中最后绘制项；
- UI IR v2 没有字体和组件标签，继续使用确定性指纹兼容路径；UI IR v1 还没有主题、标题和作者布局，继续使用固定默认 Palette 与诊断网格布局。

UI IR v4 继承 v3 的全部字体和渲染语义，只新增输入绑定。当前打包器生成 v4 Bundle；v3 是仍受 Loader 支持的只读历史格式，不是当前包格式。

当前 v4 还支持可选 `ARTWORK` 页面视觉资源和 `NAVIGATE` Widget 导航记录。Runtime Loader 校验资源类型、页面声明和导航目标，`UiPageRuntime` 把 `artwork_resource_id` 传给 `IUiRenderAdapter`。阶段 A 的 `MemoryUiRenderAdapter`/`SoftwareRasterUiRenderAdapter` 不解码 PNG；HMI Studio 桌面上位机的内嵌 WebView 可通过受限资源接口显示 `examples/itsu_ui` 的 24 张样稿背景；外部浏览器入口只保留用于开发调试。设备端图片解码属于后续 LVGL/平台渲染端口，不进入 Binding Engine、CommandArbiter 或协议层。

`WIDGET_VISUAL <widget_id> <state> <resource_id>` 为 Widget 传递 `normal/pressed/selected/disabled` 二进制资源语义 ID。Loader 要求记录引用当前页已声明 Widget 和资源；`UiPageRuntime` 再要求目标是已校验的 `binary_asset`，然后通过 `UiRenderWidgetDefinition.visual` 交给 Render Adapter。桌面 PC Studio 负责 PNG 显示和 pointer 状态切换；核心 Runtime 不解码图片，也不会从视觉状态推断 Action、Profile 或协议字节。

当前 BDF 只是阶段 A 的确定性构建中间源。打包器把字体编译并子集化为 Bundle 内的 `bitmap_font_v1`；Render Adapter 不读取 BDF、Bundle offset、文件路径或 TOC。示例字体是项目自造的 8×8 ASCII 测试字体，用于验证完整链路，不代表最终客户字体方案。

渲染闭环：

```text
DSL/BDF → UI IR v4 + bitmap_font_v1 → UiPageRuntime 解码
        → Runtime Render Model → 作者布局/主题/可读位图文字像素帧
```

`hmi_pc_sim <HMI_UI_BUNDLE.uipkg> [frame.ppm]` 可在完成模拟闭环后导出当前页软件光栅帧。`scripts/verify_stage_a.py` 会验证 PPM 头部和精确字节数，再用 Python 标准库生成 PNG，校验 PNG Chunk CRC、IHDR，并解压 IDAT 与源 RGB 逐字节比较。单元测试还验证同一字体/文案输入的像素摘要稳定，修改标签会改变摘要，窄矩形裁剪仍保持确定性。

## 2. 原始指针到语义输入闭环

平台事件先进入 `PointerInputAdapter`，而不是直接构造业务动作：

```text
SDL/鼠标/后续触摸事件
→ RawPointerEvent(Down/Move/Up/Cancel + x/y + optional control value)
→ SoftwareRasterUiRenderAdapter::hit_test()
→ PointerInputAdapter
→ UiInputEvent(组件 ID + 事件类型 + optional Value)
→ UiPageRuntime::dispatch_input()
→ UI IR v4 显式 Binding
→ CommandArbiter
→ Mock ChairModelProfile / Mock Mainboard
```

组件行为必须由应用显式注册，当前通用手势只有：

- `ActivateOnRelease`：Down 仅取得 capture，Up 仍在原区域时输出 `Activate`；
- `ValueChangedOnRelease`：Down 仅取得 capture，Up 仍在原区域时输出 `ValueChanged`；
- `HoldWhilePressed`：Down 立即输出 `Pressed`，Up 输出 `Released`。

`PointerInputAdapter` 不根据 Widget ID、组件命名、Action 名或 Profile 猜测手势。未注册或重复注册的组件策略会被拒绝。

### HOLD 安全规则

- HOLD 指针移出原区域、收到 Cancel、窗口离开或窗口失焦时输出 `Cancelled`；
- 组件在 HOLD 期间动态变为 disabled/hidden 时，`synchronize()` 仍输出 `Cancelled`；
- `UiPageRuntime` 对新的 `Activate/ValueChanged/Pressed` 检查 visible/enabled，但已启动 HOLD 的 `Released/Cancelled` 不因随后 disabled/hidden 而被拦截；
- 页面切换先由 `UiPageRuntime` 的离页路径统一执行 `release_all_holds()`，随后 `PointerInputAdapter::synchronize()` 只清除旧 capture，不向新页面发送旧 Widget ID；
- disabled/invisible 组件的 Down 被忽略；普通点击在区域外抬起不会激活。

平台输入端不得：

- 携带或决定 Action ID、参数名和配对 RELEASE；
- 访问 ChairModelProfile、协议映射、UART 字节或硬件控制；
- 绕过 `UiPageRuntime` 直接调用 `CommandArbiter::submit()`。

v1-v3 没有完整输入绑定，Runtime 明确拒绝输入，不能根据组件名或旧 Action 字段推断。

## 3. 可选 SDL2/SDL3 窗口

默认阶段 A 构建保持零 SDL 依赖。需要交互窗口时显式开启：

```sh
cmake -S . -B build/sdl -DHMI_ENABLE_SDL_PC_PORT=ON
cmake --build build/sdl --config Release
```

CMake 先查找 SDL3 CMake package，再回退 SDL2；两者均不存在时只对该可选配置给出明确错误，不影响默认构建。

macOS 单配置生成器运行示例：

```sh
build/sdl/hmi_pc_window_sdl build/stage_a_bundle/HMI_UI_BUNDLE.uipkg
```

Windows Visual Studio 多配置生成器通常运行：

```powershell
build\sdl\Release\hmi_pc_window_sdl.exe build\stage_a_bundle\HMI_UI_BUNDLE.uipkg
```

窗口端复用同一软件光栅 RGB 帧和 `PointerInputAdapter`：鼠标驱动组件，`1`/`2` 切换示例页，Esc 退出。关闭、窗口离开和失焦都会取消 HOLD。

阶段 A 示例窗口对 `toggle` 产生 Mock `off/on`，对 `level_selector` 按横向位置产生 Mock `1..5`。这只是 PC 示例应用的控件取值策略，不属于通用 PointerInputAdapter，更不是任何真实 ChairModelProfile 或 UART 映射。

当前 macOS 已验证 SDL2 目标编译、链接、Bundle 启动和 `SDL_VIDEODRIVER=dummy` 三帧 smoke；尚未声称可见窗口已人工视觉验收，也未声称 Windows SDL 路径已实机验证。

## 4. 尚未实现

- LVGL 交互端口与真实触摸硬件采集；
- 设备端图片转换/解码与 LVGL Image Adapter、TTF/OTF 输入适配器、中文字体授权与资源策略、复杂脚本整形；
- 最终量产视觉拆件、动画、Windows 实机回归和硬件性能验收。

后续 LVGL Port 必须复用相同的 `IUiRenderAdapter`/`UiInputEvent` 权限边界；不能修改页面 DSL、UiModel、Binding Engine、CommandArbiter，也不能让客户页面直接依赖图形库 API、Profile 或协议。
