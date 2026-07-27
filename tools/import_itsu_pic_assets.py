#!/usr/bin/env python3
"""将 pic 原始底图/切图导入 ITS U Studio 示例。

该脚本只处理 UI 资源，不接触 ChairModelProfile、UART 或硬件控制。
生成物直接随工程提交，因此 Windows/macOS 使用 Studio 时不要求安装 Pillow；
只有重新执行本导入脚本时需要 Pillow。
"""
from __future__ import annotations

import hashlib
import json
import re
import shutil
import sys
from pathlib import Path
from typing import Any

try:
    from PIL import Image
except ImportError as error:  # pragma: no cover - 仅导入工具依赖
    raise SystemExit("import_itsu_pic_assets.py requires Pillow") from error

ROOT = Path(__file__).resolve().parents[1]
PIC_ROOT = ROOT / "pic"
EXAMPLE = ROOT / "examples" / "itsu_ui"
SCREEN_ROOT = EXAMPLE / "resources" / "screens"
CONTROL_ROOT = EXAMPLE / "resources" / "controls"
INVENTORY_PATH = ROOT / "build" / "pic_asset_inventory.json"

sys.path.insert(0, str(ROOT / "tools"))
from uipkg_tool import SafeYaml  # noqa: E402
from hmi_studio.server import dump_yaml  # noqa: E402

COORDINATE = re.compile(r"[（(]\s*(\d+)\s*[,，]\s*(\d+)\s*[）)]")
RESOURCE_CODE = re.compile(r"^(\d{4})[-_]")


def sha256(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as stream:
        for chunk in iter(lambda: stream.read(1024 * 1024), b""):
            digest.update(chunk)
    return digest.hexdigest()


def parse_coordinate(name: str) -> tuple[int, int] | None:
    matches = list(COORDINATE.finditer(name))
    if not matches:
        return None
    return int(matches[-1].group(1)), int(matches[-1].group(2))


def inventory() -> list[dict[str, Any]]:
    records: list[dict[str, Any]] = []
    for group in ("26", "72", "112", "126"):
        for path in sorted((PIC_ROOT / group).iterdir()):
            if not path.is_file():
                continue
            try:
                with Image.open(path) as image:
                    width, height = image.size
                    mode = image.mode
                    image_format = image.format or path.suffix.lstrip(".").upper()
            except Exception:
                continue
            code_match = RESOURCE_CODE.match(path.name)
            state = "normal"
            if "暗" in path.stem:
                state = "dark"
            elif "亮" in path.stem:
                state = "bright"
            coordinate = parse_coordinate(path.stem)
            records.append(
                {
                    "group": group,
                    "file": str(path.relative_to(ROOT)).replace("\\", "/"),
                    "resource_code": code_match.group(1) if code_match else None,
                    "state": state,
                    "coordinate": list(coordinate) if coordinate else None,
                    "width": width,
                    "height": height,
                    "mode": mode,
                    "format": image_format,
                    "sha256": sha256(path),
                }
            )
    INVENTORY_PATH.parent.mkdir(parents=True, exist_ok=True)
    INVENTORY_PATH.write_text(
        json.dumps({"version": 1, "assets": records}, ensure_ascii=False, indent=2) + "\n",
        encoding="utf-8",
    )
    return records


def layer(canvas: Image.Image, source_name: str) -> None:
    source = PIC_ROOT / "72" / source_name
    coordinate = parse_coordinate(source.stem)
    if coordinate is None:
        raise ValueError(f"asset has no coordinate: {source}")
    with Image.open(source) as image:
        canvas.alpha_composite(image.convert("RGBA"), coordinate)


def write_background(source_name: str, output_name: str, static_layers: list[str]) -> None:
    with Image.open(PIC_ROOT / "26" / source_name) as source:
        canvas = source.convert("RGBA")
    for source_layer in static_layers:
        layer(canvas, source_layer)
    SCREEN_ROOT.mkdir(parents=True, exist_ok=True)
    canvas.save(SCREEN_ROOT / output_name, format="PNG", optimize=True)


def copy_control(source_name: str, output_name: str) -> str:
    source = PIC_ROOT / "72" / source_name
    target = CONTROL_ROOT / output_name
    CONTROL_ROOT.mkdir(parents=True, exist_ok=True)
    with Image.open(source) as image:
        image.convert("RGBA").save(target, format="PNG", optimize=True)
    return str(target.relative_to(EXAMPLE)).replace("\\", "/")


def ensure_resource(resources: list[dict[str, Any]], resource_id: str, relative: str) -> None:
    replacement = {"id": resource_id, "type": "binary_asset", "file": relative}
    for index, item in enumerate(resources):
        if item.get("id") == resource_id:
            resources[index] = replacement
            return
    resources.append(replacement)


def percent_rect(x: int, y: int, width: int, height: int) -> dict[str, int]:
    x_percent = max(0, min(99, round(x * 100 / 1024)))
    y_percent = max(0, min(99, round(y * 100 / 600)))
    width_percent = max(1, round(width * 100 / 1024))
    height_percent = max(1, round(height * 100 / 600))
    width_percent = min(width_percent, 100 - x_percent)
    height_percent = min(height_percent, 100 - y_percent)
    return {
        "x_percent": x_percent,
        "y_percent": y_percent,
        "width_percent": width_percent,
        "height_percent": height_percent,
    }


def update_widget(page_id: str, widget_id: str, normal: str, pressed: str | None,
                  rect: tuple[int, int, int, int]) -> None:
    page_path = EXAMPLE / "pages" / f"{page_id}.yaml"
    document = SafeYaml.load_file(page_path)
    page = document["page"]
    widget = next(item for item in page["children"] if item["id"] == widget_id)
    widget["visual"] = {"normal": normal}
    if pressed:
        widget["visual"]["pressed"] = pressed
    widget["layout"] = percent_rect(*rect)
    page_path.write_text(dump_yaml(document), encoding="utf-8", newline="\n")


def main() -> int:
    records = inventory()

    common_chrome = [
        "4910-logo-（443，3）.png",
        "0920-主页-繁-（82，544）.png",
        "0910-返回-繁-（329，544）.png",
        "0900-暂停-繁-暗（564，544）.png",
        "0010-设置-繁-（800，544）.png",
    ]
    write_background("10_主页.bmp", "04_home.png", common_chrome)
    write_background(
        "20_快速模式.bmp",
        "05_selection.png",
        ["1930-快速模式-中-（31，16）.png", *common_chrome],
    )

    resource_doc = SafeYaml.load_file(EXAMPLE / "resources.yaml")
    resources = resource_doc["resources"]
    controls = [
        ("asset.selection.muscle.normal", "1400-肌肉放松-暗-繁（360，156）.png", "selection_muscle_normal.png"),
        ("asset.selection.muscle.pressed", "1401-肌肉放松-亮-繁（360，156）.png", "selection_muscle_pressed.png"),
        ("asset.selection.music.normal", "1410-音波释压-暗-繁（515，156）.png", "selection_music_normal.png"),
        ("asset.selection.music.pressed", "1411-音波释压-亮-繁（515，156）.png", "selection_music_pressed.png"),
        ("asset.selection.sonic.normal", "1420-音波排毒-暗-繁（360，289）.png", "selection_sonic_normal.png"),
        ("asset.selection.sonic.pressed", "1421-音波排毒-亮-繁（360，289）.png", "selection_sonic_pressed.png"),
        ("asset.selection.stretch.normal", "1430-脚部拉伸-暗-繁（515，289）.png", "selection_stretch_normal.png"),
        ("asset.selection.stretch.pressed", "1431-脚部拉伸-亮-繁（515，289）.png", "selection_stretch_pressed.png"),
    ]
    for resource_id, source_name, output_name in controls:
        ensure_resource(resources, resource_id, copy_control(source_name, output_name))
    (EXAMPLE / "resources.yaml").write_text(
        dump_yaml(resource_doc), encoding="utf-8", newline="\n"
    )

    rects = {
        "selection.muscle": (360, 156, 148, 122),
        "selection.music": (515, 156, 148, 122),
        "selection.sonic": (360, 289, 148, 122),
        "selection.stretch": (515, 289, 148, 122),
    }
    for suffix in ("muscle", "music", "sonic", "stretch"):
        update_widget(
            "selection",
            f"selection.{suffix}",
            f"asset.selection.{suffix}.normal",
            f"asset.selection.{suffix}.pressed",
            rects[f"selection.{suffix}"],
        )

    print(f"inventory: {INVENTORY_PATH} ({len(records)} assets)")
    print("updated backgrounds: home, selection")
    print("interactive pic buttons: 4 normal/pressed pairs")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
