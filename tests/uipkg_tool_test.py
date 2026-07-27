#!/usr/bin/env python3
from __future__ import annotations

import contextlib
import io
import shutil
import struct
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "tools"))
from uipkg_tool import SafeYaml, UiPackageTool, YamlSubsetError  # noqa: E402

REGISTRY = ROOT / "docs" / "contracts" / "ui_semantic_registry_v1.yaml"
EXAMPLE = ROOT / "examples" / "customer_ui"


class SafeYamlTests(unittest.TestCase):
    def test_preserves_off_on_as_strings(self) -> None:
        registry = SafeYaml.load_file(REGISTRY)
        self.assertEqual(
            registry["fields"]["system.power.state"]["enum_values"],
            ["off", "on", "standby"],
        )

    def test_rejects_unsafe_yaml_features(self) -> None:
        sources = (
            "value: &anchor x\n",
            "value: *anchor\n",
            "value: !tag x\n",
            "value: |\n  x\n",
        )
        for source in sources:
            with self.subTest(source=source), self.assertRaises(YamlSubsetError):
                SafeYaml.loads(source)


class CrossPlatformBootstrapTests(unittest.TestCase):
    def test_platform_wrappers_share_one_python_orchestrator(self) -> None:
        batch_data = (ROOT / "scripts" / "verify_stage_a.bat").read_bytes()
        self.assertIn(b"\r\n", batch_data)
        self.assertNotIn(b"\n", batch_data.replace(b"\r\n", b""))
        batch = batch_data.decode("ascii")
        shell = (ROOT / "scripts" / "verify_stage_a.sh").read_text(encoding="utf-8")
        orchestrator = (ROOT / "scripts" / "verify_stage_a.py").read_text(encoding="utf-8")

        self.assertIn("scripts\\verify_stage_a.py", batch)
        self.assertIn("py -3", batch)
        self.assertIn("scripts/verify_stage_a.py", shell)
        self.assertIn('sys.platform == "win32"', orchestrator)
        self.assertIn('Visual Studio 17 2022', orchestrator)
        self.assertIn('build/windows-vs2022', orchestrator)
        self.assertIn('build/cmake', orchestrator)
        self.assertNotIn('ruby', (batch + shell + orchestrator).lower())


class UiPackageToolTests(unittest.TestCase):
    def setUp(self) -> None:
        self.tool = UiPackageTool(REGISTRY)
        self.temp_dir = tempfile.TemporaryDirectory(prefix="uipkg-test-")
        self.temp = Path(self.temp_dir.name)

    def tearDown(self) -> None:
        self.temp_dir.cleanup()

    def copy_example(self, name: str) -> Path:
        destination = self.temp / name
        shutil.copytree(EXAMPLE, destination)
        return destination

    def build_quietly(self, project: Path, output: Path) -> None:
        with contextlib.redirect_stdout(io.StringIO()):
            self.tool.build(project, output)

    def add_binary_assets(self, project: Path, *resource_ids: str) -> None:
        descriptor = project / "resources.yaml"
        text = descriptor.read_text(encoding="utf-8")
        for index, resource_id in enumerate(resource_ids):
            relative = f"resources/test_visual_{index}.bin"
            (project / relative).write_bytes(f"visual-{index}".encode("ascii"))
            text += (
                f"  - id: {resource_id}\n"
                "    type: binary_asset\n"
                f"    file: {relative}\n"
            )
        descriptor.write_text(text, encoding="utf-8")

    @staticmethod
    def set_power_widget_visual(project: Path, visual_yaml: str) -> None:
        page = project / "pages" / "home.yaml"
        text = page.read_text(encoding="utf-8")
        marker = "      label: text.control.power.en\n"
        if marker not in text:
            raise AssertionError("customer_ui power widget marker is missing")
        page.write_text(
            text.replace(marker, marker + visual_yaml, 1),
            encoding="utf-8",
        )

    def test_build_and_validate_development_bundle(self) -> None:
        output = self.temp / "out"
        self.build_quietly(self.copy_example("project"), output)
        result = self.tool.validate_bundle(output / "HMI_UI_BUNDLE.uipkg")
        self.assertTrue(result["ok"])
        self.assertTrue(result["development_unsigned"])
        self.assertEqual(result["manifest"]["chair_profile"]["kind"], "mock_only")
        self.assertFalse(result["manifest"]["security"]["contains_protocol_mapping"])
        self.assertEqual(result["manifest"]["build"]["tool"], "uipkg_tool.py")

    def test_compiles_ui_ir_v4_bitmap_font_contract(self) -> None:
        output = self.temp / "visual-ir-out"
        self.build_quietly(self.copy_example("visual-ir"), output)
        ir = (output / "ui.ir").read_text(encoding="utf-8")
        self.assertTrue(ir.startswith("UIIR\t4\n"))
        self.assertIn(
            "THEME\t121820\t283443\t1F262F\tE6EDF3\t2CBE78\t3CAAF5\tEBB039\tDE4D4D\n",
            ir,
        )
        self.assertIn(
            "FONT\tfont.ui.primary\nPAGE\thome\tlcd_1024x600_landscape\ttext.app.title.en\n",
            ir,
        )
        self.assertIn(
            "WIDGET\tpower_switch\ttoggle\tsystem.power.state\tsystem.power.set"
            "\tstate\tcontrol\t\t\t\t\tb:availability.system.power v:system.power.state"
            " v:availability.system.power o:2 a:2\t4\t20\t28\t64\ttext.control.power.en\n",
            ir,
        )
        result = self.tool.validate_bundle(output / "HMI_UI_BUNDLE.uipkg")
        self.assertEqual(result["manifest"]["build"]["ir_version"], 4)
        self.assertEqual(result["manifest"]["runtime_abi"], {"min": 4, "max": 4})

    def test_widget_visual_states_compile_and_become_page_resources(self) -> None:
        project = self.copy_example("widget-visual")
        self.add_binary_assets(
            project, "asset.button.normal", "asset.button.pressed"
        )
        self.set_power_widget_visual(
            project,
            "      visual:\n"
            "        normal: asset.button.normal\n"
            "        pressed: asset.button.pressed\n",
        )
        output = self.temp / "widget-visual-out"
        self.build_quietly(project, output)
        ir = (output / "ui.ir").read_text(encoding="utf-8")
        self.assertIn("RESOURCE\tasset.button.normal\n", ir)
        self.assertIn("RESOURCE\tasset.button.pressed\n", ir)
        self.assertIn(
            "WIDGET_VISUAL\tpower_switch\tnormal\tasset.button.normal\n", ir
        )
        self.assertIn(
            "WIDGET_VISUAL\tpower_switch\tpressed\tasset.button.pressed\n", ir
        )
        self.assertLess(
            ir.index("WIDGET_VISUAL\tpower_switch\tnormal"),
            ir.index("WIDGET_VISUAL\tpower_switch\tpressed"),
        )
        result = self.tool.validate_bundle(output / "HMI_UI_BUNDLE.uipkg")
        self.assertTrue(result["ok"])
        resource_ids = {item["id"] for item in result["manifest"]["resources"]}
        self.assertTrue({"asset.button.normal", "asset.button.pressed"} <= resource_ids)

    def test_widget_visual_rejects_non_binary_pressed_without_normal_and_unknown_state(self) -> None:
        cases = (
            (
                "non-binary",
                "      visual:\n        normal: text.app.title.en\n",
                "visual.normal must reference binary_asset resource",
            ),
            (
                "pressed-without-normal",
                "      visual:\n        pressed: asset.button.pressed\n",
                "visual.pressed requires visual.normal",
            ),
            (
                "unknown-state",
                "      visual:\n        normal: asset.button.normal\n        focused: asset.button.pressed\n",
                "visual has unsupported state: focused",
            ),
        )
        for name, visual_yaml, expected in cases:
            with self.subTest(name=name):
                project = self.copy_example("widget-visual-" + name)
                self.add_binary_assets(
                    project, "asset.button.normal", "asset.button.pressed"
                )
                self.set_power_widget_visual(project, visual_yaml)
                with self.assertRaisesRegex(ValueError, expected):
                    self.build_quietly(
                        project, self.temp / ("widget-visual-" + name + "-out")
                    )

    def test_ui_ir_v4_requires_theme_reference(self) -> None:
        project = self.copy_example("missing-theme")
        descriptor = project / "project.yaml"
        descriptor.write_text(
            descriptor.read_text(encoding="utf-8").replace("theme: theme.yaml\n", "", 1),
            encoding="utf-8",
        )
        with self.assertRaisesRegex(ValueError, "project.theme must reference"):
            self.build_quietly(project, self.temp / "missing-theme-out")

    def test_ui_ir_v4_requires_text_title(self) -> None:
        project = self.copy_example("missing-title")
        page = project / "pages" / "home.yaml"
        page.write_text(
            page.read_text(encoding="utf-8").replace(
                "  title: text.app.title.en\n", "", 1
            ),
            encoding="utf-8",
        )
        with self.assertRaisesRegex(ValueError, "page home title resource is required"):
            self.build_quietly(project, self.temp / "missing-title-out")

        project = self.copy_example("binary-title")
        resources = project / "resources.yaml"
        resources.write_text(
            resources.read_text(encoding="utf-8").replace(
                "type: text_utf8", "type: binary_asset", 1
            ),
            encoding="utf-8",
        )
        with self.assertRaisesRegex(ValueError, "title must reference text_utf8"):
            self.build_quietly(project, self.temp / "binary-title-out")

    def test_ui_ir_v4_rejects_incomplete_or_invalid_theme(self) -> None:
        project = self.copy_example("theme-missing-role")
        theme = project / "theme.yaml"
        theme.write_text(
            theme.read_text(encoding="utf-8").replace(
                '    error: "#DE4D4D"\n', "", 1
            ),
            encoding="utf-8",
        )
        with self.assertRaisesRegex(ValueError, "theme.colors requires exactly"):
            self.build_quietly(project, self.temp / "theme-missing-role-out")

        project = self.copy_example("theme-invalid-color")
        theme = project / "theme.yaml"
        theme.write_text(
            theme.read_text(encoding="utf-8").replace("#121820", "#XYZ", 1),
            encoding="utf-8",
        )
        with self.assertRaisesRegex(ValueError, "theme color background must use #RRGGBB"):
            self.build_quietly(project, self.temp / "theme-invalid-color-out")

    def test_ui_ir_v4_rejects_invalid_layouts(self) -> None:
        cases = (
            ("missing-key", "        height_percent: 64\n", "", "layout requires exactly"),
            ("bool", "        x_percent: 4\n", "        x_percent: true\n",
             "layout.x_percent must be an integer"),
            ("zero-width", "        width_percent: 28\n", "        width_percent: 0\n",
             "layout size must be within 1..100 percent"),
            ("overflow", "        x_percent: 4\n", "        x_percent: 80\n",
             "layout exceeds normalized page bounds"),
        )
        for name, old, new, expected in cases:
            with self.subTest(name=name):
                project = self.copy_example("layout-" + name)
                page = project / "pages" / "home.yaml"
                page.write_text(
                    page.read_text(encoding="utf-8").replace(old, new, 1),
                    encoding="utf-8",
                )
                with self.assertRaisesRegex(ValueError, expected):
                    self.build_quietly(project, self.temp / ("layout-" + name + "-out"))

    def test_ui_ir_v4_requires_runtime_abi_four(self) -> None:
        project = self.copy_example("abi-two")
        descriptor = project / "project.yaml"
        descriptor.write_text(
            descriptor.read_text(encoding="utf-8").replace(
                "  runtime_abi_min: 4", "  runtime_abi_min: 3", 1
            ),
            encoding="utf-8",
        )
        with self.assertRaisesRegex(ValueError, "UI IR v4 requires .*runtime_abi_min >= 4"):
            self.build_quietly(project, self.temp / "abi-two-out")

    def test_ui_ir_v4_encodes_control_literal_and_release_bindings(self) -> None:
        output = self.temp / "input-binding-out"
        self.build_quietly(self.copy_example("input-binding"), output)
        ir = (output / "ui.ir").read_text(encoding="utf-8")
        self.assertIn(
            "WIDGET\tpower_switch\ttoggle\tsystem.power.state\tsystem.power.set"
            "\tstate\tcontrol\t\t\t\t",
            ir,
        )
        self.assertIn(
            "WIDGET\tbackrest_up\tmotion_control\t\tposture.backrest.move"
            "\tdirection\tliteral\tstring\tup\tposture.backrest.release\t",
            ir,
        )

    def test_ui_ir_v4_rejects_ambiguous_or_invalid_action_bindings(self) -> None:
        cases = (
            (
                "both-sources",
                "        arguments:\n          state: control.value\n",
                "        value_from: control.value\n        arguments:\n          state: control.value\n",
                "value_from and arguments are mutually exclusive",
            ),
            (
                "wrong-argument",
                "          state: control.value",
                "          wrong: control.value",
                "arguments must contain exactly: state",
            ),
            (
                "bad-hold-literal",
                "          direction: up",
                "          direction: sideways",
                "is not a registered enum value",
            ),
            (
                "missing-release",
                "      release_action: posture.backrest.release\n",
                "",
                "hold_action requires release_action",
            ),
        )
        for name, old, new, expected in cases:
            with self.subTest(name=name):
                project = self.copy_example("action-" + name)
                page = project / "pages" / "home.yaml"
                page.write_text(
                    page.read_text(encoding="utf-8").replace(old, new, 1),
                    encoding="utf-8",
                )
                with self.assertRaisesRegex(ValueError, expected):
                    self.build_quietly(project, self.temp / ("action-" + name + "-out"))

    def test_bitmap_font_is_subsetted_and_sorted(self) -> None:
        source = (EXAMPLE / "resources" / "stage_a_fixed_8x8.bdf").read_bytes()
        required = {ord(char) for char in "?CHAIR CONTROL"}
        compiled = self.tool._compile_bdf_font(source, required, "test.bdf")
        magic, header_size, width, height, baseline, glyph_count = struct.unpack_from(
            "<8sHHHHI", compiled, 0
        )
        self.assertEqual(magic, b"HMIBMF1\0")
        self.assertEqual((header_size, width, height, baseline), (20, 8, 8, 7))
        self.assertEqual(glyph_count, len(required))
        record_size = 8 + height
        codepoints = [
            struct.unpack_from("<I", compiled, header_size + index * record_size)[0]
            for index in range(glyph_count)
        ]
        self.assertEqual(codepoints, sorted(required))
        self.assertEqual(len(compiled), header_size + glyph_count * record_size)

    def test_bitmap_font_rejects_missing_required_glyphs(self) -> None:
        project = self.copy_example("missing-question-glyph")
        font = project / "resources" / "stage_a_fixed_8x8.bdf"
        font.write_text(
            font.read_text(encoding="ascii").replace("ENCODING 63", "ENCODING 35", 1),
            encoding="ascii",
        )
        with self.assertRaisesRegex(ValueError, "bitmap font missing required glyphs: U\+003F"):
            self.build_quietly(project, self.temp / "missing-question-glyph-out")

        project = self.copy_example("missing-label-glyph")
        title = project / "resources" / "title_en.txt"
        title.write_text("CHAIR CONTROL Z\n", encoding="utf-8")
        with self.assertRaisesRegex(ValueError, "bitmap font missing required glyphs: U\+005A"):
            self.build_quietly(project, self.temp / "missing-label-glyph-out")

    def test_bitmap_font_rejects_invalid_bitmap_shape_and_padding(self) -> None:
        source = (EXAMPLE / "resources" / "stage_a_fixed_8x8.bdf").read_text(encoding="ascii")
        with self.assertRaisesRegex(ValueError, "bitmap height mismatch"):
            self.tool._compile_bdf_font(
                source.replace("70\n88\n08\n10\n20\n00\n20\n00",
                               "70\n88\n08\n10\n20\n00\n20", 1).encode("ascii"),
                {0x003F},
                "height.bdf",
            )
        with self.assertRaisesRegex(ValueError, "bitmap row width mismatch"):
            self.tool._compile_bdf_font(
                source.replace("70\n88", "7000\n88", 1).encode("ascii"),
                {0x003F},
                "width.bdf",
            )

        padded = """STARTFONT 2.1
FONT test
FONTBOUNDINGBOX 5 1 0 0
FONT_ASCENT 1
CHARS 1
STARTCHAR QUESTION
ENCODING 63
DWIDTH 5 0
BBX 5 1 0 0
BITMAP
81
ENDCHAR
ENDFONT
"""
        with self.assertRaisesRegex(ValueError, "non-zero row padding bits"):
            self.tool._compile_bdf_font(padded.encode("ascii"), {0x003F}, "padding.bdf")

    def test_ui_ir_v4_requires_primary_font_and_widget_labels(self) -> None:
        project = self.copy_example("missing-font")
        descriptor = project / "project.yaml"
        descriptor.write_text(
            descriptor.read_text(encoding="utf-8").replace("font: font.ui.primary\n", "", 1),
            encoding="utf-8",
        )
        with self.assertRaisesRegex(ValueError, "project.font must reference"):
            self.build_quietly(project, self.temp / "missing-font-out")

        project = self.copy_example("wrong-font-type")
        resources = project / "resources.yaml"
        resources.write_text(
            resources.read_text(encoding="utf-8").replace(
                "type: bitmap_font_v1", "type: binary_asset", 1
            ),
            encoding="utf-8",
        )
        with self.assertRaisesRegex(ValueError, "project.font must reference bitmap_font_v1"):
            self.build_quietly(project, self.temp / "wrong-font-type-out")

        project = self.copy_example("missing-label")
        page = project / "pages" / "home.yaml"
        page.write_text(
            page.read_text(encoding="utf-8").replace(
                "      label: text.control.power.en\n", "", 1
            ),
            encoding="utf-8",
        )
        with self.assertRaisesRegex(ValueError, "widget power_switch label resource is required"):
            self.build_quietly(project, self.temp / "missing-label-out")

        project = self.copy_example("wrong-label-type")
        resources = project / "resources.yaml"
        resources.write_text(
            resources.read_text(encoding="utf-8").replace(
                "  - id: text.control.power.en\n    type: text_utf8",
                "  - id: text.control.power.en\n    type: binary_asset",
                1,
            ),
            encoding="utf-8",
        )
        with self.assertRaisesRegex(ValueError, "label must reference text_utf8"):
            self.build_quietly(project, self.temp / "wrong-label-type-out")

    def test_compiles_restricted_condition_ir(self) -> None:
        output = self.temp / "condition-out"
        self.build_quietly(self.copy_example("conditions"), output)
        ir = (output / "ui.ir").read_text(encoding="utf-8")
        self.assertIn("b:availability.system.power", ir)
        self.assertIn("v:system.power.state", ir)
        self.assertIn("o:2", ir)
        self.assertIn("a:2", ir)
        self.assertIn("e:system.power.state:on", ir)
        self.assertIn("r:upper_core.intensity:0:5", ir)
        self.assertIn("e:posture.backrest.motion_state:fault n", ir)

    def test_condition_rejects_unsupported_operator(self) -> None:
        project = self.copy_example("bad-operator")
        page = project / "pages" / "home.yaml"
        text = page.read_text(encoding="utf-8").replace(
            """      enabled_if:
        all:
          - availability.system.power
          - any:
              - field_valid: system.power.state
              - field_valid: availability.system.power
""",
            """      enabled_if:
        invoke: availability.system.power
""",
            1,
        )
        page.write_text(text, encoding="utf-8")
        with self.assertRaisesRegex(ValueError, "uses unsupported operator: invoke"):
            self.build_quietly(project, self.temp / "bad-operator-out")

    def test_condition_rejects_unregistered_field(self) -> None:
        project = self.copy_example("unknown-condition-field")
        page = project / "pages" / "home.yaml"
        text = page.read_text(encoding="utf-8").replace(
            "field_valid: system.power.state", "field_valid: condition.not_registered", 1
        )
        page.write_text(text, encoding="utf-8")
        with self.assertRaisesRegex(ValueError, "unregistered field: condition.not_registered"):
            self.build_quietly(project, self.temp / "unknown-condition-field-out")

    def test_condition_rejects_type_mismatch(self) -> None:
        project = self.copy_example("condition-type")
        page = project / "pages" / "home.yaml"
        text = page.read_text(encoding="utf-8").replace(
            """      enabled_if:
        all:
          - availability.system.power
          - any:
              - field_valid: system.power.state
              - field_valid: availability.system.power
""",
            """      enabled_if: system.power.state
""",
            1,
        )
        page.write_text(text, encoding="utf-8")
        with self.assertRaisesRegex(ValueError, "boolean path must reference bool field"):
            self.build_quietly(project, self.temp / "condition-type-out")

    def test_condition_rejects_invalid_enum_value(self) -> None:
        project = self.copy_example("condition-enum")
        page = project / "pages" / "home.yaml"
        text = page.read_text(encoding="utf-8").replace("value: on", "value: invalid_test", 1)
        page.write_text(text, encoding="utf-8")
        with self.assertRaisesRegex(ValueError, "uses invalid enum value"):
            self.build_quietly(project, self.temp / "condition-enum-out")

    def test_text_resource_must_be_valid_nul_free_utf8(self) -> None:
        project = self.copy_example("invalid-text-resource")
        resource = project / "resources" / "title_en.txt"
        resource.write_bytes(b"\xff\x00")
        with self.assertRaisesRegex(ValueError, "text_utf8 resource is invalid UTF-8"):
            self.build_quietly(project, self.temp / "invalid-text-resource-out")

    def test_reserved_bundle_resource_id_is_rejected(self) -> None:
        project = self.copy_example("reserved-resource-id")
        descriptor = project / "resources.yaml"
        descriptor.write_text(
            descriptor.read_text(encoding="utf-8").replace(
                "text.app.title.en", "manifest", 1
            ),
            encoding="utf-8",
        )
        with self.assertRaisesRegex(ValueError, "resource id is reserved by Bundle v1"):
            self.build_quietly(project, self.temp / "reserved-resource-id-out")

    def test_corrupted_payload_is_rejected(self) -> None:
        output = self.temp / "out"
        self.build_quietly(self.copy_example("project"), output)
        data = bytearray((output / "HMI_UI_BUNDLE.uipkg").read_bytes())
        data[300] ^= 0xFF
        corrupt = self.temp / "corrupt.uipkg"
        corrupt.write_bytes(data)
        with self.assertRaisesRegex(ValueError, "payload CRC32 mismatch"):
            self.tool.validate_bundle(corrupt)

    def test_protocol_key_is_rejected(self) -> None:
        project = self.copy_example("forbidden")
        page = project / "pages" / "home.yaml"
        page.write_text(
            page.read_text(encoding="utf-8") + "\nobject_id: forbidden_test_sentinel\n",
            encoding="utf-8",
        )
        with self.assertRaisesRegex(ValueError, "forbidden protocol/Profile key 'object_id'"):
            self.build_quietly(project, self.temp / "forbidden-out")

    def test_sensitive_field_is_rejected(self) -> None:
        project = self.copy_example("sensitive")
        page = project / "pages" / "home.yaml"
        text = page.read_text(encoding="utf-8").replace(
            "system.power.state", "audio.bluetooth.pin"
        )
        page.write_text(text, encoding="utf-8")
        with self.assertRaisesRegex(
            ValueError,
            "customer UI cannot reference sensitive field: audio.bluetooth.pin",
        ):
            self.build_quietly(project, self.temp / "sensitive-out")

    def test_itsu_artwork_navigation_project_builds(self) -> None:
        project = ROOT / "examples" / "itsu_ui"
        output = self.temp / "itsu-out"
        self.build_quietly(project, output)
        ir = (output / "ui.ir").read_text(encoding="utf-8")
        self.assertEqual(ir.count("\nPAGE\t"), 24)
        self.assertIn("ARTWORK\tartwork.page.home\n", ir)
        self.assertIn("SWIPE\tauto_2\tauto_5\t260\n", ir)
        self.assertIn("NAVIGATE\thome.automatic\tauto_1\n", ir)
        self.assertIn(
            "WIDGET\tauto_1.program.1\ticon\t\tsystem.program.start",
            ir,
        )
        result = self.tool.validate_bundle(output / "HMI_UI_BUNDLE.uipkg")
        self.assertTrue(result["ok"])
        artwork = next(
            item for item in result["manifest"]["resources"]
            if item["id"] == "artwork.page.home"
        )
        self.assertEqual(artwork["type"], "binary_asset")
        self.assertFalse(result["manifest"]["security"]["contains_protocol_mapping"])

    def test_artwork_and_navigation_targets_are_validated(self) -> None:
        project = self.copy_example("navigation-invalid")
        page = project / "pages" / "home.yaml"
        text = page.read_text(encoding="utf-8")
        text = text.replace(
            "  requires:\n",
            "  reference_image: text.app.title.en\n  requires:\n",
            1,
        )
        with self.assertRaisesRegex(ValueError, "reference_image must reference binary_asset"):
            page.write_text(text, encoding="utf-8")
            self.build_quietly(project, self.temp / "wrong-artwork-out")

        project = self.copy_example("navigation-unknown")
        page = project / "pages" / "home.yaml"
        text = page.read_text(encoding="utf-8").replace(
            "      label: text.control.power.en\n",
            "      label: text.control.power.en\n      navigate_to: missing_page\n",
            1,
        )
        page.write_text(text, encoding="utf-8")
        with self.assertRaisesRegex(ValueError, "navigates to unknown page"):
            self.build_quietly(project, self.temp / "unknown-navigation-out")

        project = self.copy_example("swipe-unknown")
        page = project / "pages" / "home.yaml"
        text = page.read_text(encoding="utf-8").replace(
            "  requires:\n",
            "  swipe_navigation:\n    left: missing_page\n    transition_ms: 260\n  requires:\n",
            1,
        )
        page.write_text(text, encoding="utf-8")
        with self.assertRaisesRegex(ValueError, "swipe left targets unknown page"):
            self.build_quietly(project, self.temp / "unknown-swipe-out")



if __name__ == "__main__":
    unittest.main(verbosity=2)
