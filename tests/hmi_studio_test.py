#!/usr/bin/env python3
from __future__ import annotations

import contextlib
import io
import json
import shutil
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))
from tools.hmi_studio.server import (  # noqa: E402
    SafeYaml, StudioApp, dump_yaml, validate_snapshot_shape,
)


class HmiStudioTest(unittest.TestCase):
    def setUp(self) -> None:
        self.temp = tempfile.TemporaryDirectory(prefix="hmi-studio-test-")
        base = Path(self.temp.name)
        self.project = base / "project"
        self.output = base / "output"
        self.app = StudioApp(self.project, self.output)

    def tearDown(self) -> None:
        self.temp.cleanup()

    def test_yaml_dump_round_trip(self) -> None:
        value = {
            "page": {
                "id": "demo",
                "enabled": True,
                "children": [
                    {"type": "toggle", "layout": {"x_percent": 10, "y_percent": 20}},
                    {"condition": {"all": ["availability.system.power", {"field_valid": "system.power.state"}]}},
                ],
            }
        }
        self.assertEqual(SafeYaml.loads(dump_yaml(value)), value)

    def test_custom_template_initializes_workspace(self) -> None:
        base = Path(self.temp.name)
        project = base / "itsu-template-workspace"
        app = StudioApp(
            project,
            base / "itsu-template-output",
            ROOT / "examples" / "itsu_ui",
        )
        snapshot = app.bootstrap()["project"]
        self.assertEqual(len(snapshot["pages"]), 24)
        self.assertTrue((project / "project.yaml").is_file())
        with self.assertRaisesRegex(FileNotFoundError, "template is invalid"):
            StudioApp(base / "invalid-project", base / "invalid-output", base / "missing-template")

    def test_desktop_host_sources_and_launchers(self) -> None:
        mac_source = (ROOT / "apps/hmi_studio_desktop/macos/main.m").read_text(encoding="utf-8")
        self.assertIn("WKWebView", mac_source)
        self.assertIn('@"--no-browser"', mac_source)
        self.assertIn('@"--port", @"0"', mac_source)
        self.assertNotIn("a.shouldPerformDownload", mac_source)
        self.assertIn("[url.path hasPrefix:@\"/api/download/\"]", mac_source)
        self.assertIn("NSURLErrorCancelled", mac_source)
        studio_js = (ROOT / "tools/hmi_studio/static/app.js").read_text(encoding="utf-8")
        self.assertIn("const resizeDirections=['nw','n','ne','e','se','s','sw','w']", studio_js)
        self.assertIn("markDirty(false)", studio_js)
        self.assertIn("animatePreviewNavigation", studio_js)
        self.assertIn("page.swipe_left", studio_js)
        self.assertNotIn("renderInspector();renderCanvas();const resizing", studio_js)
        mac_build = (ROOT / "scripts/build_hmi_studio_desktop_macos.sh").read_text(encoding="utf-8")
        self.assertIn("-framework WebKit", mac_build)
        windows_source = (ROOT / "apps/hmi_studio_desktop/windows/Program.cs").read_text(encoding="utf-8")
        self.assertIn("WebView2", windows_source)
        self.assertIn('"--no-browser"', windows_source)
        for relative in (
            "scripts/build_hmi_studio_desktop_windows.bat",
            "scripts/run_hmi_studio_desktop_windows.bat",
        ):
            data = (ROOT / relative).read_bytes()
            self.assertNotIn(b"\n", data.replace(b"\r\n", b""))
            self.assertTrue(all(byte < 128 for byte in data))

    def test_bootstrap_validate_and_build(self) -> None:
        snapshot = self.app.bootstrap()["project"]
        self.assertEqual([page["id"] for page in snapshot["pages"]], ["home", "status"])
        with contextlib.redirect_stdout(io.StringIO()):
            validation = self.app.validate(snapshot)
            result = self.app.build(snapshot)
        self.assertTrue(validation["ok"])
        self.assertTrue(result["bundle"]["ok"])
        self.assertFalse(result["bundle"]["manifest"]["security"]["contains_protocol_mapping"])
        self.assertTrue((self.output / "ui.ir").is_file())
        self.assertTrue((self.output / "HMI_UI_BUNDLE.uipkg").is_file())

    def test_studio_quantizes_layout_to_integer_dsl_values(self) -> None:
        snapshot = self.app.bootstrap()["project"]
        layout = snapshot["pages"][0]["children"][0]["layout"]
        layout.update({
            "x_percent": 4.6,
            "y_percent": 12.4,
            "width_percent": 31.5,
            "height_percent": 20.6,
        })
        self.app.save(snapshot)
        stored = self.app.bootstrap()["project"]["pages"][0]["children"][0]["layout"]
        self.assertEqual(
            stored,
            {"x_percent": 5, "y_percent": 12, "width_percent": 32, "height_percent": 21},
        )
        self.assertTrue(all(isinstance(value, int) for value in stored.values()))

        invalid = self.app.bootstrap()["project"]
        invalid["bundle"]["bundle_sequence"] = 1.25
        with self.assertRaisesRegex(ValueError, "DSL only supports integer numeric values"):
            self.app.save(invalid)

    def test_snapshot_page_swipe_navigation_is_validated_and_saved(self) -> None:
        snapshot = self.app.bootstrap()["project"]
        snapshot["pages"][0]["swipe_navigation"] = {
            "left": "status",
            "transition_ms": 260,
        }
        self.app.save(snapshot)
        stored = self.app.bootstrap()["project"]["pages"][0]["swipe_navigation"]
        self.assertEqual(stored, {"left": "status", "transition_ms": 260})

        invalid = self.app.bootstrap()["project"]
        invalid["pages"][0]["swipe_navigation"] = {
            "left": "missing",
            "transition_ms": 260,
        }
        with self.assertRaisesRegex(ValueError, "swipe left targets unknown page"):
            validate_snapshot_shape(invalid)

    def test_forbidden_protocol_key_is_rejected(self) -> None:
        snapshot = self.app.bootstrap()["project"]
        snapshot["pages"][0]["children"][0]["uart"] = "fake"
        with self.assertRaisesRegex(ValueError, "forbidden protocol/Profile key"):
            with contextlib.redirect_stdout(io.StringIO()):
                self.app.validate(snapshot)

    def test_static_javascript_syntax_and_windows_launcher(self) -> None:
        node = shutil.which("node")
        if node:
            app_js = ROOT / "tools/hmi_studio/static/app.js"
            subprocess.run(
                [node, "--check", str(app_js)],
                check=True,
                stdout=subprocess.PIPE,
                stderr=subprocess.PIPE,
                text=True,
            )
            geometry_test = r"""
const fs = require('fs');
const vm = require('vm');
let source = fs.readFileSync(process.argv[1], 'utf8');
source = source.replace(/initEvents\(\);bootstrap\(\);\s*$/, '');
const context = {};
vm.createContext(context);
vm.runInContext(source, context);
const move = context.transformLayout({x_percent:10,y_percent:20,width_percent:20,height_percent:30}, 'move', 95, -30);
const northwest = context.transformLayout({x_percent:10,y_percent:20,width_percent:20,height_percent:30}, 'nw', -15, -25);
const southeast = context.transformLayout({x_percent:10,y_percent:20,width_percent:20,height_percent:30}, 'se', 100, 100);
const quantized = context.transformLayout({x_percent:10,y_percent:20,width_percent:20,height_percent:30}, 'move', 0.49, 0.51);
if (JSON.stringify(move) !== JSON.stringify({x_percent:80,y_percent:0,width_percent:20,height_percent:30})) process.exit(11);
if (JSON.stringify(northwest) !== JSON.stringify({x_percent:0,y_percent:0,width_percent:30,height_percent:50})) process.exit(12);
if (JSON.stringify(southeast) !== JSON.stringify({x_percent:10,y_percent:20,width_percent:90,height_percent:80})) process.exit(13);
if (JSON.stringify(quantized) !== JSON.stringify({x_percent:10,y_percent:21,width_percent:20,height_percent:30})) process.exit(14);
"""
            subprocess.run(
                [node, "-e", geometry_test, str(app_js)],
                check=True,
                stdout=subprocess.PIPE,
                stderr=subprocess.PIPE,
                text=True,
            )
        bat = (ROOT / "scripts/run_hmi_studio.bat").read_bytes()
        self.assertIn(b"tools\\hmi_studio\\server.py", bat)
        self.assertNotIn(b"\n", bat.replace(b"\r\n", b""))

    def test_snapshot_artwork_navigation_and_resource_access(self) -> None:
        snapshot = self.app.bootstrap()["project"]
        binary = next(r for r in snapshot["resources"] if r["type"] == "bitmap_font_v1")
        binary["type"] = "binary_asset"
        snapshot["pages"][0]["reference_image"] = binary["id"]
        snapshot["pages"][0]["children"][0]["navigate_to"] = "status"
        self.assertIs(validate_snapshot_shape(snapshot), snapshot)
        self.app.save(snapshot)
        data, content_type = self.app.read_resource(binary["file"])
        self.assertTrue(data)
        self.assertIsInstance(content_type, str)
        with self.assertRaisesRegex(ValueError, "not declared"):
            self.app.read_resource("../project.yaml")

        snapshot["pages"][0]["children"][0]["navigate_to"] = "missing"
        with self.assertRaisesRegex(ValueError, "unknown page"):
            validate_snapshot_shape(snapshot)

    def test_snapshot_shape_rejects_invalid_widget_visuals(self) -> None:
        snapshot = self.app.bootstrap()["project"]
        widget = snapshot["pages"][0]["children"][0]
        cases = (
            (
                {"pressed": "text.app.title.en"},
                "visual.pressed requires visual.normal",
            ),
            (
                {"normal": "text.app.title.en"},
                "visual.normal must reference binary_asset",
            ),
            (
                {"normal": "asset.missing"},
                "visual.normal references unknown resource",
            ),
            (
                {"normal": "text.app.title.en", "focused": "text.app.title.en"},
                "visual has unsupported state: focused",
            ),
        )
        for visual, expected in cases:
            with self.subTest(expected=expected):
                widget["visual"] = visual
                with self.assertRaisesRegex(ValueError, expected):
                    validate_snapshot_shape(snapshot)
        widget.pop("visual", None)

    def test_widget_visual_snapshot_round_trip_and_build(self) -> None:
        base = Path(self.temp.name)
        project = base / "itsu-visual"
        shutil.copytree(ROOT / "examples" / "itsu_ui", project)
        app = StudioApp(project, base / "itsu-visual-output")
        snapshot = app.bootstrap()["project"]
        selection = next(page for page in snapshot["pages"] if page["id"] == "selection")
        muscle = next(
            widget for widget in selection["children"]
            if widget["id"] == "selection.muscle"
        )
        expected = {
            "normal": "asset.selection.muscle.normal",
            "pressed": "asset.selection.muscle.pressed",
        }
        self.assertEqual(muscle["visual"], expected)

        app.save(snapshot)
        reloaded = app.bootstrap()["project"]
        selection = next(page for page in reloaded["pages"] if page["id"] == "selection")
        muscle = next(
            widget for widget in selection["children"]
            if widget["id"] == "selection.muscle"
        )
        self.assertEqual(muscle["visual"], expected)
        with contextlib.redirect_stdout(io.StringIO()):
            result = app.build(reloaded)
        self.assertTrue(result["bundle"]["ok"])
        ir = (base / "itsu-visual-output" / "ui.ir").read_text(encoding="utf-8")
        self.assertIn(
            "WIDGET_VISUAL\tselection.muscle\tnormal\t"
            "asset.selection.muscle.normal\n",
            ir,
        )
        self.assertIn(
            "WIDGET_VISUAL\tselection.muscle\tpressed\t"
            "asset.selection.muscle.pressed\n",
            ir,
        )

    def test_itsu_workspace_bootstraps_all_reference_pages(self) -> None:
        base = Path(self.temp.name)
        project = base / "itsu"
        shutil.copytree(ROOT / "examples" / "itsu_ui", project)
        app = StudioApp(project, base / "itsu-output")
        snapshot = app.bootstrap()["project"]
        self.assertEqual(len(snapshot["pages"]), 24)
        self.assertTrue(all(page.get("reference_image") for page in snapshot["pages"]))
        with contextlib.redirect_stdout(io.StringIO()):
            result = app.build(snapshot)
        self.assertTrue(result["bundle"]["ok"])



if __name__ == "__main__":
    unittest.main()
