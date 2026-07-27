# ITS U 交互 UI 样稿实现说明

- 实现日期：2026-07-25
- 原始交互稿：`UI样稿.pdf`
- Studio 工程：`examples/itsu_ui`
- 目标显示配置：`lcd_1024x600_landscape`
- 当前椅型：`mock_only`
- 真实 UART/Profile 映射：无

## 1. 实现结论

本工程已将 PDF 中的 24 个界面状态转换为一个可在按摩椅 HMI Studio 中打开、编辑、预览、校验和打包的客户 UI 工程。

当前采用的最短可执行路径是：

1. 将 PDF 总画板中的 24 个界面状态切分为 `1024×600` PNG；
2. 每页通过 `page.reference_image` 引用对应视觉稿；
3. 在视觉稿上叠加只负责交互的透明热点；
4. 热点通过 `navigate_to` 完成页面导航，或通过公共语义 Action 进入 Mock 闭环；
5. Studio 生成 UI IR v4 和开发版 `.uipkg`。

这样可以直接保留样稿的视觉结果，同时不把页面与 UART 字节、对象号、命令字、Profile 映射或硬件控制耦合。它不是把整张 PNG 错当成最终设备控件实现：后续进入设备端资源转换、动画和 LVGL 组件化时，仍需在相同 UI IR/权限边界内替换渲染适配器。

## 2. 页面与资源

工程包含 24 个页面、26 个资源、268 个 Widget/交互热点；268 个热点均有显式导航目标，其中 70 个热点同时提交公共语义动作 `system.program.start`。

| 序号 | 页面 ID | 视觉资源 |
|---:|---|---|
| 1 | `boot` | `artwork.page.boot` |
| 2 | `shoulder_detecting` | `artwork.page.shoulder_detecting` |
| 3 | `shoulder_adjust` | `artwork.page.shoulder_adjust` |
| 4 | `home` | `artwork.page.home` |
| 5 | `selection` | `artwork.page.selection` |
| 6 | `external_device` | `artwork.page.external_device` |
| 7 | `auto_1` | `artwork.page.auto_1` |
| 8 | `auto_2` | `artwork.page.auto_2` |
| 9 | `auto_3` | `artwork.page.auto_3` |
| 10 | `auto_4` | `artwork.page.auto_4` |
| 11 | `auto_5` | `artwork.page.auto_5` |
| 12 | `auto_status` | `artwork.page.auto_status` |
| 13 | `manual` | `artwork.page.manual` |
| 14 | `air_pressure` | `artwork.page.air_pressure` |
| 15 | `sonic_60` | `artwork.page.sonic_60` |
| 16 | `sonic_70` | `artwork.page.sonic_70` |
| 17 | `sonic_80` | `artwork.page.sonic_80` |
| 18 | `sonic_90` | `artwork.page.sonic_90` |
| 19 | `sonic_100` | `artwork.page.sonic_100` |
| 20 | `settings_program` | `artwork.page.settings_program` |
| 21 | `settings_chair` | `artwork.page.settings_chair` |
| 22 | `settings_language` | `artwork.page.settings_language` |
| 23 | `settings_av` | `artwork.page.settings_av` |
| 24 | `anti_trap` | `artwork.page.anti_trap` |

页面图片位于：

```text
examples/itsu_ui/resources/screens/
```

Studio 实际运行截图：

![ITS U Studio 实际预览](itsu_ui_studio_preview.png)

## 3. 主要交互路由

```mermaid
flowchart LR
    boot --> shoulder_detecting --> shoulder_adjust --> home
    home --> selection
    home --> auto_1
    home --> manual
    home --> air_pressure
    home --> external_device
    home --> settings_program

    auto_1 <--> auto_2
    auto_2 <--> auto_3
    auto_3 <--> auto_4
    auto_4 <--> auto_5
    auto_1 --> auto_status
    auto_2 --> auto_status
    auto_3 --> auto_status
    auto_4 --> auto_status
    auto_5 --> auto_status

    manual <--> air_pressure
    air_pressure <--> sonic_60
    sonic_60 <--> sonic_70
    sonic_70 <--> sonic_80
    sonic_80 <--> sonic_90
    sonic_90 <--> sonic_100
    sonic_60 --> auto_status
    sonic_70 --> auto_status
    sonic_80 --> auto_status
    sonic_90 --> auto_status
    sonic_100 --> auto_status

    settings_program <--> settings_chair
    settings_chair <--> settings_language
    settings_language <--> settings_av
    anti_trap --> auto_status
```

所有业务页保留样稿中的主页、返回和设置入口。自动模式五类 Tab、SONIC 五个频率 Tab、设置四个 Tab 已建立显式页面路由。

## 4. DSL 与 UI IR 合约

### 4.1 页面视觉稿

DSL：

```yaml
page:
  id: home
  reference_image: artwork.page.home
```

资源必须在 `resources.yaml` 中声明为 `binary_asset`。打包器自动把它加入页面必需资源，并生成：

```text
ARTWORK    artwork.page.home
```

Runtime Loader 只接受当前页已声明且已经 Bundle 校验的资源 ID。核心 Runtime 不读取工程文件路径，也不解析 PNG；它只把 `artwork_resource_id` 传给渲染端口。Studio 浏览器通过受限 `/api/resource` 接口显示 PNG，该接口只允许读取 `resources.yaml` 已声明且位于工程目录内的文件。

### 4.2 页面导航

DSL：

```yaml
- type: icon
  variant: hotspot
  id: home.automatic
  label: text.empty
  layout:
    x_percent: 20.0
    y_percent: 34.0
    width_percent: 20.0
    height_percent: 42.0
  navigate_to: auto_1
```

生成的 UI IR 记录：

```text
NAVIGATE   home.automatic   auto_1
```

`navigate_to` 属于 `UiPageRuntime -> UiNavigator` 的页面生命周期语义，不是公共业务 Action。它不能携带协议字节、对象号、命令字、地址或硬件操作。

规则：

- 纯导航 Widget 只接受 `Activate`；
- `ValueChanged` 不自动导航；
- HOLD/RELEASE Widget 禁止配置自动导航；
- Action 与导航同时存在时，Runtime 只有在 Action 被接受后才切页；
- Action 参数校验或提交失败时不切页；
- 导航目标必须是当前 UI 文档中已声明的页面。

## 5. Mock 程序编号边界

样稿没有提供可验证的真实椅型 Program Catalog，也没有真实 UART 抓包。因此：

- 自动程序 A1–A30 暂用隔离的 Mock 设计 ID `1..30`；
- SONIC 程序 S1–S40 暂用隔离的 Mock 设计 ID `1001..1040`；
- 两组 ID 只用于 Studio 交互和模拟主控测试；
- 这些 ID 不是任何真实椅型的程序号、对象值、命令字或协议字段；
- 真实 Program Catalog 必须通过 `docs/contracts/chair_model_profile_evidence_v1.md` 完成取证后，才可在 ChairModelProfile 层映射。

“暂停”“防夹继续”等界面目前只保留页面状态和安全导航，不伪造真实安全规则或协议控制。

## 6. Studio 启动

为避免直接修改基准示例，建议先复制为工作副本。

### macOS

```sh
cd /Users/mcd/Desktop/NewDisplay_LVGL
cp -R examples/itsu_ui build/itsu_ui_workspace
./scripts/run_hmi_studio.sh \
  --project build/itsu_ui_workspace \
  --output build/itsu_ui_output \
  --port 8766
```

### Windows PowerShell

```powershell
cd <NewDisplay_LVGL>
Copy-Item -Recurse examples\itsu_ui build\itsu_ui_workspace
.\scripts\run_hmi_studio.bat `
  --project build\itsu_ui_workspace `
  --output build\itsu_ui_output `
  --port 8766
```

若目标工作副本已存在，不要再次复制到同名目录内；直接启动现有副本，或先人工确认后改用新的工作目录名。

## 7. 打包与校验

macOS：

```sh
python3 -B tools/uipkg_tool.py build examples/itsu_ui build/itsu_ui_output
python3 -B tools/uipkg_tool.py validate build/itsu_ui_output/HMI_UI_BUNDLE.uipkg
./scripts/verify_stage_a.sh
```

Windows PowerShell：

```powershell
py -3 -B tools\uipkg_tool.py build examples\itsu_ui build\itsu_ui_output
py -3 -B tools\uipkg_tool.py validate build\itsu_ui_output\HMI_UI_BUNDLE.uipkg
.\scripts\verify_stage_a.bat
```

阶段 A Bundle 仍然满足：

```text
chair_profile.kind: mock_only
contains_protocol_mapping: false
profile_mapping_present: false
```

## 8. 2026-07-25 本地验收结果

在当前 macOS 主机上已完成：

- 24 个页面均在 Studio 中切换成功，并设置视觉稿背景；
- 启动链 `boot -> shoulder_detecting -> shoulder_adjust -> home` 通过；
- 主页五个业务入口通过；
- 自动模式五类 Tab 通过；
- 自动程序触发 `system.program.start` 后进入 `auto_status`；
- SONIC 60/70/80/90/100 切换通过；
- 设置四个 Tab 通过；
- 编辑模式热点为蓝色可视边框，预览模式热点背景和边框透明；
- `anti_trap.continue -> auto_status` 通过；
- Studio“校验”和“生成 .uipkg”按钮实际执行成功；
- 统一阶段 A 验证脚本继续作为最终回归入口。

## 9. 未决项

- 设备端 PNG/图片资源转换、解码和 LVGL Image Adapter；
- 将视觉稿中的静态元素进一步拆分为可主题化、可动画的真实组件；
- 中文字体授权、字库裁剪、复杂文本排版；
- 真实椅型 Program Catalog、能力集、安全规则和 UART Codec；
- Windows/MSVC 浏览器 Studio 与 Runtime 的实机回归；
- 真机触摸命中、性能、内存预算和视觉验收。
