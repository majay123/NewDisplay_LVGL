# UI IR v2 最小视觉契约

## 1. 目的

UI IR v1 只包含页面、资源、组件绑定和条件，无法表达作者布局、页面标题或主题。
因此软件光栅端口只能生成诊断布局，不能验证 UI DSL 到视觉帧的闭环。

UI IR v2 只增加平台无关、无执行能力的视觉数据：

- 标准主题颜色角色；
- 页面标题的语义文案资源 ID；
- 组件的归一化矩形布局。

它不增加脚本、协议字段、文件路径、Bundle offset、图形库对象或硬件访问。

## 2. ABI 决策

- 打包器生成 `UIIR\t2`；
- Bundle Manifest 的 `build.ir_version` 为 `2`；
- UI IR v2 Bundle 必须声明 `runtime_abi_min >= 2`；
- C++ Loader 继续只读兼容 UI IR v1；v1 页面没有标题、主题和作者布局；
- v2 的 `THEME` 必须在第一个 `PAGE` 之前且恰好出现一次。

## 3. DSL 视觉子集

项目指定一个主题文件：

```yaml
theme: theme.yaml
```

主题只允许以下固定角色，每项必须是 `#RRGGBB`：

```yaml
theme:
  colors:
    background: "#121820"
    surface: "#283443"
    surface_disabled: "#1F262F"
    foreground: "#E6EDF3"
    primary: "#2CBE78"
    pending: "#3CAAF5"
    warning: "#EBB039"
    error: "#DE4D4D"
```

页面必须声明标题资源；每个组件必须声明整数百分比矩形：

```yaml
page:
  title: text.app.title.zh_cn
  children:
    - type: toggle
      id: power_switch
      layout:
        x_percent: 4
        y_percent: 20
        width_percent: 28
        height_percent: 64
```

校验规则：

- `x_percent/y_percent` 为 `[0, 99]` 整数；
- `width_percent/height_percent` 为 `[1, 100]` 整数；
- `x + width <= 100`，`y + height <= 100`；
- `bool` 不作为整数接受；
- 标题必须是存在的 `text_utf8` 资源；
- 页面标题资源自动进入页面资源依赖，无需在 `requires.resources` 重复声明。

百分比布局不让打包器猜测显示像素尺寸。具体像素尺寸仍由 Runtime 显式注册的
Display Profile 提供；Render Adapter 在 Prepare 阶段把百分比映射到安全画布并拒绝
零像素或越界矩形。

## 4. 文本 UI IR 记录

```text
UIIR\t2
THEME\tRRGGBB\tRRGGBB\tRRGGBB\tRRGGBB\tRRGGBB\tRRGGBB\tRRGGBB\tRRGGBB
PAGE\t<page_id>\t<display_profile>\t<title_resource_id>
RESOURCE\t<semantic_resource_id>
WIDGET\t<id>\t<type>\t<field>\t<action>\t<argument>\t<visible_postfix>\t<enabled_postfix>\t<x>\t<y>\t<w>\t<h>
```

颜色顺序固定为：

```text
background, surface, surface_disabled, foreground,
primary, pending, warning, error
```

所有标识继续满足 UI IR atom 限制；颜色只允许 6 位十六进制；布局只允许十进制整数。
