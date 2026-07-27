#!/usr/bin/env python3
"""Massage Chair HMI Studio local authoring server (Python stdlib only)."""
from __future__ import annotations

import argparse
import base64
import contextlib
import io
import json
import math
import mimetypes
import os
import re
import shutil
import sys
import tempfile
import threading
import webbrowser
import zipfile
from http import HTTPStatus
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from io import BytesIO
from pathlib import Path
from typing import Any
from urllib.parse import parse_qs, urlparse

REPO_ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(REPO_ROOT / "tools"))
from uipkg_tool import SafeYaml, UiPackageTool  # noqa: E402

REGISTRY_PATH = REPO_ROOT / "docs/contracts/ui_semantic_registry_v1.yaml"
STATIC_ROOT = Path(__file__).resolve().parent / "static"
DEFAULT_SOURCE = REPO_ROOT / "examples/customer_ui"
DEFAULT_PROJECT = REPO_ROOT / "build/hmi_studio_workspace"
DEFAULT_OUTPUT = REPO_ROOT / "build/hmi_studio_output"
ID_RE = re.compile(r"^[A-Za-z0-9_.-]+$")


def scalar(value: Any) -> str:
    if value is None:
        return "null"
    if value is True:
        return "true"
    if value is False:
        return "false"
    if isinstance(value, int):
        return str(value)
    if isinstance(value, float):
        if not value.is_integer():
            raise ValueError("DSL only supports integer numeric values")
        return str(int(value))
    return json.dumps(str(value), ensure_ascii=False)


def dump_yaml(value: Any, indent: int = 0) -> str:
    prefix = " " * indent
    lines: list[str] = []
    if isinstance(value, dict):
        for key, child in value.items():
            if not isinstance(key, str) or not key:
                raise ValueError("YAML mapping key must be a non-empty string")
            key_text = key if ID_RE.fullmatch(key) else json.dumps(key, ensure_ascii=False)
            if isinstance(child, (dict, list)):
                if child:
                    lines.append(f"{prefix}{key_text}:")
                    lines.append(dump_yaml(child, indent + 2).rstrip("\n"))
                else:
                    lines.append(f"{prefix}{key_text}: {'{}' if isinstance(child, dict) else '[]'}")
            else:
                lines.append(f"{prefix}{key_text}: {scalar(child)}")
    elif isinstance(value, list):
        for child in value:
            if isinstance(child, (dict, list)):
                if child:
                    lines.append(f"{prefix}-")
                    lines.append(dump_yaml(child, indent + 2).rstrip("\n"))
                else:
                    lines.append(f"{prefix}- {'{}' if isinstance(child, dict) else '[]'}")
            else:
                lines.append(f"{prefix}- {scalar(child)}")
    else:
        lines.append(f"{prefix}{scalar(value)}")
    return "\n".join(lines) + "\n"


def atomic_text(path: Path, text: str) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    temporary = path.with_suffix(path.suffix + ".tmp")
    temporary.write_text(text, encoding="utf-8", newline="\n")
    os.replace(temporary, path)


def inside(root: Path, relative: str) -> Path:
    candidate = (root / relative).resolve()
    candidate.relative_to(root.resolve())
    return candidate


def ensure_workspace(project: Path, template: Path = DEFAULT_SOURCE) -> None:
    if not (project / "project.yaml").exists():
        template = template.resolve()
        if not (template / "project.yaml").is_file():
            raise FileNotFoundError(f"Studio template is invalid: {template}")
        project.parent.mkdir(parents=True, exist_ok=True)
        shutil.copytree(template, project, dirs_exist_ok=True)


def load_snapshot(project_root: Path) -> dict[str, Any]:
    project_doc = SafeYaml.load_file(project_root / "project.yaml")
    pages = []
    for relative in UiPackageTool._as_list(project_doc.get("pages")):
        document = SafeYaml.load_file(inside(project_root, str(relative)))
        pages.append(document["page"])
    theme_doc = SafeYaml.load_file(inside(project_root, str(project_doc["theme"])))
    resources_doc = SafeYaml.load_file(inside(project_root, str(project_doc["resources"])))
    resources = []
    for entry in resources_doc.get("resources", []):
        item = dict(entry)
        path = inside(project_root, str(item["file"]))
        if item.get("type") == "text_utf8" and path.exists():
            item["text"] = path.read_text(encoding="utf-8")
        resources.append(item)
    return {
        "bundle": project_doc["bundle"],
        "font": project_doc["font"],
        "theme": theme_doc["theme"],
        "pages": pages,
        "resources": resources,
    }


def reject_forbidden_keys(value: Any, location: str = "Studio project") -> None:
    if isinstance(value, dict):
        for key, child in value.items():
            if key in UiPackageTool.FORBIDDEN_DSL_KEYS:
                raise ValueError(f"forbidden protocol/Profile key '{key}' in {location}")
            reject_forbidden_keys(child, location)
    elif isinstance(value, list):
        for child in value:
            reject_forbidden_keys(child, location)


def validate_snapshot_shape(snapshot: Any) -> dict[str, Any]:
    if not isinstance(snapshot, dict):
        raise ValueError("project snapshot must be an object")
    reject_forbidden_keys(snapshot)
    for key in ("bundle", "font", "theme", "pages", "resources"):
        if key not in snapshot:
            raise ValueError(f"project snapshot missing {key}")
    if not isinstance(snapshot["pages"], list) or not snapshot["pages"]:
        raise ValueError("project must contain at least one page")
    resources = snapshot["resources"]
    if not isinstance(resources, list):
        raise ValueError("project resources must be a list")
    resource_ids: set[str] = set()
    resource_types: dict[str, str] = {}
    for resource in resources:
        resource_id = str(resource.get("id", "")) if isinstance(resource, dict) else ""
        if not ID_RE.fullmatch(resource_id):
            raise ValueError(f"invalid resource id: {resource_id!r}")
        if resource_id in resource_ids:
            raise ValueError(f"duplicate resource id: {resource_id}")
        resource_ids.add(resource_id)
        resource_types[resource_id] = str(resource.get("type", ""))

    page_ids: set[str] = set()
    widget_ids: set[str] = set()
    for page in snapshot["pages"]:
        page_id = str(page.get("id", "")) if isinstance(page, dict) else ""
        if not ID_RE.fullmatch(page_id):
            raise ValueError(f"invalid page id: {page_id!r}")
        if page_id in page_ids:
            raise ValueError(f"duplicate page id: {page_id}")
        page_ids.add(page_id)
        reference_image = page.get("reference_image")
        if reference_image is not None:
            if reference_image not in resource_ids:
                raise ValueError(
                    f"page {page_id} references unknown artwork resource: {reference_image}"
                )
            if resource_types.get(reference_image) != "binary_asset":
                raise ValueError(
                    f"page {page_id} artwork must be binary_asset: {reference_image}"
                )

    for page in snapshot["pages"]:
        page_id = str(page["id"])
        swipe = page.get("swipe_navigation")
        if swipe is None:
            continue
        if not isinstance(swipe, dict) or not swipe:
            raise ValueError(f"page {page_id} swipe_navigation must be a non-empty mapping")
        unknown = set(swipe) - {"left", "right", "transition_ms"}
        if unknown:
            raise ValueError(
                f"page {page_id} swipe_navigation has unsupported key: {sorted(unknown)[0]}"
            )
        if not swipe.get("left") and not swipe.get("right"):
            raise ValueError(f"page {page_id} swipe_navigation requires left or right target")
        for direction in ("left", "right"):
            target = swipe.get(direction)
            if target is None:
                continue
            if not isinstance(target, str) or target not in page_ids:
                raise ValueError(
                    f"page {page_id} swipe {direction} targets unknown page: {target}"
                )
            if target == page_id:
                raise ValueError(f"page {page_id} swipe {direction} must target another page")
        duration = swipe.get("transition_ms", 260)
        if type(duration) is not int or not 80 <= duration <= 1000:
            raise ValueError(
                f"page {page_id} swipe transition_ms must be an integer from 80 to 1000"
            )

    def walk_widgets(widgets: Any, owner_page_id: str) -> None:
        if not isinstance(widgets, list):
            raise ValueError(f"page {owner_page_id} children must be a list")
        for widget in widgets:
            widget_id = str(widget.get("id", "")) if isinstance(widget, dict) else ""
            if not ID_RE.fullmatch(widget_id):
                raise ValueError(f"invalid widget id: {widget_id!r}")
            if widget_id in widget_ids:
                raise ValueError(f"duplicate widget id: {widget_id}")
            widget_ids.add(widget_id)
            navigate_to = widget.get("navigate_to")
            if navigate_to is not None and navigate_to not in page_ids:
                raise ValueError(
                    f"widget {widget_id} navigates to unknown page: {navigate_to}"
                )
            visual = widget.get("visual")
            if visual is not None:
                if not isinstance(visual, dict) or not visual:
                    raise ValueError(f"widget {widget_id} visual must be a non-empty mapping")
                unknown_states = set(visual) - set(UiPackageTool.WIDGET_VISUAL_STATES)
                if unknown_states:
                    raise ValueError(
                        f"widget {widget_id} visual has unsupported state: "
                        f"{sorted(unknown_states)[0]}"
                    )
                if "pressed" in visual and "normal" not in visual:
                    raise ValueError(
                        f"widget {widget_id} visual.pressed requires visual.normal"
                    )
                for state_name in UiPackageTool.WIDGET_VISUAL_STATES:
                    if state_name not in visual:
                        continue
                    resource_id = visual[state_name]
                    if not isinstance(resource_id, str) or not resource_id:
                        raise ValueError(
                            f"widget {widget_id} visual.{state_name} must be a resource id"
                        )
                    if resource_id not in resource_ids:
                        raise ValueError(
                            f"widget {widget_id} visual.{state_name} references unknown "
                            f"resource: {resource_id}"
                        )
                    if resource_types.get(resource_id) != "binary_asset":
                        raise ValueError(
                            f"widget {widget_id} visual.{state_name} must reference "
                            f"binary_asset: {resource_id}"
                        )
            if "children" in widget:
                walk_widgets(widget.get("children"), owner_page_id)

    for page in snapshot["pages"]:
        walk_widgets(page.get("children", []), str(page["id"]))
    return snapshot


def normalize_studio_snapshot(snapshot: dict[str, Any]) -> dict[str, Any]:
    """Quantize Studio-authored layout percentages to the integer DSL contract."""
    normalized = json.loads(json.dumps(snapshot))

    def percent(value: Any, name: str) -> int:
        if isinstance(value, bool) or not isinstance(value, (int, float)):
            raise ValueError(f"layout {name} must be numeric")
        number = float(value)
        if not math.isfinite(number):
            raise ValueError(f"layout {name} must be finite")
        return int(math.floor(number + 0.5))

    def walk(widgets: Any) -> None:
        if not isinstance(widgets, list):
            return
        for widget in widgets:
            if not isinstance(widget, dict):
                continue
            layout = widget.get("layout")
            if isinstance(layout, dict):
                x = max(0, min(99, percent(layout.get("x_percent", 0), "x_percent")))
                y = max(0, min(99, percent(layout.get("y_percent", 0), "y_percent")))
                width = max(1, min(100 - x, percent(layout.get("width_percent", 1), "width_percent")))
                height = max(1, min(100 - y, percent(layout.get("height_percent", 1), "height_percent")))
                layout.update({
                    "x_percent": x,
                    "y_percent": y,
                    "width_percent": width,
                    "height_percent": height,
                })
            walk(widget.get("children"))

    for page in normalized.get("pages", []):
        if isinstance(page, dict):
            walk(page.get("children"))
    return normalized


def materialize(snapshot: dict[str, Any], root: Path) -> None:
    snapshot = validate_snapshot_shape(snapshot)
    (root / "pages").mkdir(parents=True, exist_ok=True)
    (root / "resources").mkdir(parents=True, exist_ok=True)
    page_paths = []
    for page in snapshot["pages"]:
        relative = f"pages/{page['id']}.yaml"
        page_paths.append(relative)
        atomic_text(root / relative, dump_yaml({"page": page}))
    expected = {Path(path).name for path in page_paths}
    for stale in (root / "pages").glob("*.yaml"):
        if stale.name not in expected:
            stale.unlink()
    resource_entries = []
    for resource in snapshot["resources"]:
        item = {key: value for key, value in resource.items() if key != "text"}
        resource_id = str(item.get("id", ""))
        if not ID_RE.fullmatch(resource_id):
            raise ValueError(f"invalid resource id: {resource_id!r}")
        relative = str(item.get("file", ""))
        path = inside(root, relative)
        if item.get("type") == "text_utf8":
            atomic_text(path, str(resource.get("text", "")))
        elif not path.is_file():
            raise ValueError(f"resource file does not exist: {relative}")
        resource_entries.append(item)
    project_doc = {
        "bundle": snapshot["bundle"],
        "resources": "resources.yaml",
        "theme": "theme.yaml",
        "font": snapshot["font"],
        "pages": page_paths,
    }
    atomic_text(root / "project.yaml", dump_yaml(project_doc))
    atomic_text(root / "theme.yaml", dump_yaml({"theme": snapshot["theme"]}))
    atomic_text(root / "resources.yaml", dump_yaml({"resources": resource_entries}))


def registry_for_studio() -> dict[str, Any]:
    registry = SafeYaml.load_file(REGISTRY_PATH)
    fields = {
        key: value for key, value in registry["fields"].items()
        if value.get("exposure") == "customer_ui"
    }
    actions = {
        key: value for key, value in registry["actions"].items()
        if value.get("exposure") == "customer_ui"
    }
    return {
        "id": registry["registry_id"],
        "revision": registry["registry_revision"],
        "component_types": registry["component_types"],
        "fields": fields,
        "actions": actions,
    }


class StudioApp:
    def __init__(
        self,
        project: Path,
        output: Path,
        template: Path = DEFAULT_SOURCE,
    ) -> None:
        self.project = project.resolve()
        self.output = output.resolve()
        self.template = template.resolve()
        ensure_workspace(self.project, self.template)
        self.tool = UiPackageTool(REGISTRY_PATH)
        self.registry = registry_for_studio()
        self.lock = threading.RLock()

    def bootstrap(self) -> dict[str, Any]:
        with self.lock:
            return {
                "ok": True,
                "project_path": str(self.project),
                "output_path": str(self.output),
                "project": load_snapshot(self.project),
                "registry": self.registry,
            }

    def save(self, snapshot: dict[str, Any]) -> dict[str, Any]:
        with self.lock:
            materialize(normalize_studio_snapshot(snapshot), self.project)
            return {"ok": True, "project_path": str(self.project)}

    def validate(self, snapshot: dict[str, Any]) -> dict[str, Any]:
        with self.lock, tempfile.TemporaryDirectory(prefix="hmi-studio-") as temp:
            temp_root = Path(temp) / "project"
            shutil.copytree(self.project, temp_root)
            materialize(normalize_studio_snapshot(snapshot), temp_root)
            with contextlib.redirect_stdout(io.StringIO()):
                result = self.tool.build(temp_root, Path(temp) / "output")
            return {"ok": True, "errors": result.get("errors", []), "summary": result}

    def build(self, snapshot: dict[str, Any]) -> dict[str, Any]:
        with self.lock:
            materialize(normalize_studio_snapshot(snapshot), self.project)
            with contextlib.redirect_stdout(io.StringIO()):
                result = self.tool.build(self.project, self.output)
            return {
                "ok": True,
                "errors": result.get("errors", []),
                "artifacts": result.get("artifacts", {}),
                "bundle": result.get("bundle", {}),
                "download": "/api/download/bundle",
            }

    def upload(self, payload: dict[str, Any]) -> dict[str, Any]:
        name = Path(str(payload.get("filename", "resource.bin"))).name
        if not name or name in (".", ".."):
            raise ValueError("invalid upload filename")
        try:
            data = base64.b64decode(str(payload.get("data_base64", "")), validate=True)
        except ValueError as error:
            raise ValueError("invalid base64 upload") from error
        if len(data) > 16 * 1024 * 1024:
            raise ValueError("uploaded resource exceeds 16 MiB Studio limit")
        relative = f"resources/uploads/{name}"
        path = inside(self.project, relative)
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(data)
        return {"ok": True, "file": relative, "size": len(data)}

    def read_resource(self, relative: str) -> tuple[bytes, str]:
        with self.lock:
            if not relative:
                raise ValueError("resource file query is required")
            descriptor = SafeYaml.load_file(self.project / "resources.yaml")
            declared = {
                str(entry.get("file", ""))
                for entry in descriptor.get("resources", [])
                if isinstance(entry, dict)
            }
            if relative not in declared:
                raise ValueError("resource file is not declared by this project")
            path = inside(self.project, relative)
            if not path.is_file():
                raise FileNotFoundError(path)
            content_type = mimetypes.guess_type(path.name)[0] or "application/octet-stream"
            return path.read_bytes(), content_type

    def project_zip(self) -> bytes:
        output = BytesIO()
        with zipfile.ZipFile(output, "w", zipfile.ZIP_DEFLATED) as archive:
            for path in sorted(self.project.rglob("*")):
                if path.is_file() and path.name != ".DS_Store":
                    archive.write(path, path.relative_to(self.project))
        return output.getvalue()


class Handler(BaseHTTPRequestHandler):
    server_version = "HmiStudio/0.1"

    @property
    def app(self) -> StudioApp:
        return self.server.app  # type: ignore[attr-defined]

    def log_message(self, fmt: str, *args: Any) -> None:
        print(f"[studio] {self.address_string()} {fmt % args}")

    def json_response(self, value: Any, status: int = 200) -> None:
        data = json.dumps(value, ensure_ascii=False, indent=2).encode("utf-8")
        self.send_response(status)
        self.send_header("Content-Type", "application/json; charset=utf-8")
        self.send_header("Content-Length", str(len(data)))
        self.send_header("Cache-Control", "no-store")
        self.end_headers()
        self.wfile.write(data)

    def error_response(self, error: Exception, status: int = 400) -> None:
        self.json_response({"ok": False, "error": str(error)}, status)

    def body_json(self) -> dict[str, Any]:
        length = int(self.headers.get("Content-Length", "0"))
        if length > 20 * 1024 * 1024:
            raise ValueError("request too large")
        value = json.loads(self.rfile.read(length).decode("utf-8"))
        if not isinstance(value, dict):
            raise ValueError("JSON body must be an object")
        return value

    def do_GET(self) -> None:
        parsed = urlparse(self.path)
        path = parsed.path
        try:
            if path == "/api/bootstrap":
                self.json_response(self.app.bootstrap())
                return
            if path == "/api/resource":
                values = parse_qs(parsed.query, keep_blank_values=True).get("file", [])
                if len(values) != 1:
                    raise ValueError("resource request requires exactly one file query")
                data, content_type = self.app.read_resource(values[0])
                self.send_bytes(data, content_type)
                return
            if path == "/api/download/bundle":
                self.send_file(self.app.output / "HMI_UI_BUNDLE.uipkg", "application/octet-stream")
                return
            if path == "/api/download/project":
                data = self.app.project_zip()
                self.send_bytes(data, "application/zip", "hmi-studio-project.zip")
                return
            self.serve_static(path)
        except (OSError, ValueError, KeyError, json.JSONDecodeError) as error:
            self.error_response(error, 404 if isinstance(error, FileNotFoundError) else 400)

    def do_POST(self) -> None:
        path = urlparse(self.path).path
        try:
            payload = self.body_json()
            if path == "/api/save":
                self.json_response(self.app.save(payload["project"]))
            elif path == "/api/validate":
                self.json_response(self.app.validate(payload["project"]))
            elif path == "/api/build":
                self.json_response(self.app.build(payload["project"]))
            elif path == "/api/upload":
                self.json_response(self.app.upload(payload))
            else:
                self.error_response(ValueError("unknown API endpoint"), 404)
        except (OSError, ValueError, KeyError, json.JSONDecodeError) as error:
            self.error_response(error)

    def serve_static(self, request_path: str) -> None:
        relative = "index.html" if request_path == "/" else request_path.lstrip("/")
        path = inside(STATIC_ROOT, relative)
        self.send_file(path, mimetypes.guess_type(path.name)[0] or "application/octet-stream")

    def send_file(self, path: Path, content_type: str) -> None:
        if not path.is_file():
            raise FileNotFoundError(path)
        self.send_bytes(path.read_bytes(), content_type, path.name if path.parent == self.app.output else None)

    def send_bytes(self, data: bytes, content_type: str, filename: str | None = None) -> None:
        self.send_response(HTTPStatus.OK)
        self.send_header("Content-Type", content_type)
        self.send_header("Content-Length", str(len(data)))
        self.send_header("Cache-Control", "no-store")
        if filename:
            self.send_header("Content-Disposition", f'attachment; filename="{filename}"')
        self.end_headers()
        self.wfile.write(data)


def parse_args() -> argparse.Namespace:
    parser = argparse.ArgumentParser(description="Massage Chair HMI low-code Studio")
    parser.add_argument("--project", type=Path, default=DEFAULT_PROJECT)
    parser.add_argument("--output", type=Path, default=DEFAULT_OUTPUT)
    parser.add_argument(
        "--template",
        type=Path,
        default=DEFAULT_SOURCE,
        help="template copied when --project does not contain project.yaml",
    )
    parser.add_argument("--host", default="127.0.0.1")
    parser.add_argument("--port", type=int, default=8765)
    parser.add_argument("--no-browser", action="store_true")
    return parser.parse_args()


def main() -> int:
    args = parse_args()
    app = StudioApp(args.project, args.output, args.template)
    server = ThreadingHTTPServer((args.host, args.port), Handler)
    server.app = app  # type: ignore[attr-defined]
    url = f"http://{args.host}:{server.server_address[1]}/"
    print(f"HMI Studio: {url}")
    print(f"Project: {app.project}")
    if not args.no_browser:
        threading.Timer(0.35, lambda: webbrowser.open(url)).start()
    try:
        server.serve_forever()
    except KeyboardInterrupt:
        pass
    finally:
        server.server_close()
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
