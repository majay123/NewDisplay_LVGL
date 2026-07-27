# UI IR v3 最小位图字体契约

## 1. 目标

UI IR v2 已能表达主题、标题和布局，但文字仍以哈希指纹绘制。v3 只增加声明式字体和组件文案，不增加脚本、协议字段、文件路径、图形库对象或硬件访问。

阶段 A 的最小字体链采用 BDF 作为确定性构建中间源：

```text
BDF 字体源 + Bundle 内全部 text_utf8 文案
        ↓ 字符覆盖校验与子集化
bitmap_font_v1 资源
        ↓ UiPageRuntime 解码为平台无关字形
SoftwareRaster/LVGL Adapter
```

BDF 是当前无第三方依赖的输入适配器，不代表最终设计源只能使用 BDF。后续 TTF/OTF 转换器必须生成相同 `bitmap_font_v1`，不得把完整 TTF/OTF 放入设备 Bundle。

## 2. DSL 与 UI IR

项目声明一个全局字体资源：

```yaml
font: font.ui.primary
```

组件必须声明文案资源：

```yaml
label: text.control.power.zh_cn
```

字体资源仍在 `resources.yaml` 中声明：

```yaml
- id: font.ui.primary
  type: bitmap_font_v1
  file: resources/ui_primary_16.bdf
```

打包器生成：

```text
UIIR\t3
THEME\t<8 个 RRGGBB>
FONT\t<font_resource_id>
PAGE\t<page_id>\t<display_profile>\t<title_resource_id>
RESOURCE\t<resource_id>
WIDGET\t<原 v2 12 列>\t<label_resource_id>
```

约束：

- v3 必须且只能包含一个 `FONT`，位于 `THEME` 之后、第一个 `PAGE` 之前；
- `FONT` 必须引用 `bitmap_font_v1`；
- 页面标题和所有组件 `label` 必须引用 `text_utf8`，并自动加入页面资源依赖；
- 打包器必须验证字体覆盖所有打包文案中的非换行 Unicode 码点；
- `?`（U+003F）是固定缺字占位字形，也必须存在；
- UI IR v3 要求 `runtime_abi_min >= 3`；Loader 继续只读兼容 v1/v2。

## 3. bitmap_font_v1 二进制格式

所有整数均为小端序。字体为固定字框、1-bit 单色透明掩码，字形按 Unicode 码点升序排列。

### Header（20 字节）

| Offset | Size | 字段 | 约束 |
|---:|---:|---|---|
| 0 | 8 | magic | ASCII `HMIBMF1` + `0x00` |
| 8 | 2 | header_size | 固定 20 |
| 10 | 2 | cell_width | 1..32 |
| 12 | 2 | cell_height | 1..32 |
| 14 | 2 | baseline | 1..cell_height |
| 16 | 4 | glyph_count | 1..65535 |

### Glyph record

每个记录长度为：

```text
8 + ceil(cell_width / 8) * cell_height
```

固定头：

| Offset | Size | 字段 | 约束 |
|---:|---:|---|---|
| 0 | 4 | codepoint | Unicode scalar value，严格升序、唯一 |
| 4 | 2 | advance | 1..cell_width |
| 6 | 2 | reserved | 必须为 0 |
| 8 | N | bitmap | 每行 MSB-first，行尾未用位必须为 0 |

不允许压缩、指针、宿主结构体布局或可执行内容。资源完整性仍由 Bundle TOC SHA-256 负责。

## 4. Runtime 权限边界

- `BundleResourceStore` 只按语义 ID 读取字体资源；页面得不到 offset、Reader 或文件路径；
- `UiPageRuntime` 负责大小预算、资源类型、二进制结构和字形覆盖校验；
- Render Adapter 只接收解码后的字框、码点、advance 和位图；
- 字体资源不得携带动作、条件、Profile 映射或协议字节；
- Software Raster 使用整数最近邻缩放，保证 Windows/macOS 像素一致。

## 5. 阶段 A 边界

本契约只解决静态单行标题和组件标签的最小可读渲染。当前不包含复杂脚本整形、双向文本、字距调整、连字、富文本、动态字体回退或完整 TTF/OTF 解析。
