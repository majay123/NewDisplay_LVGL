#!/usr/bin/env python3
"""阶段 A UI DSL -> UI IR/.uipkg 构建与校验工具。

只使用 Python 标准库，便于 Windows 主开发环境直接运行。
YAML 解析器故意只接受本项目声明式 DSL 所需的安全子集；不支持锚点、别名、
tag、block scalar 或任意对象构造。
"""

from __future__ import annotations

import hashlib
import json
import os
import re
import secrets
import struct
import sys
import zlib
from dataclasses import dataclass
from pathlib import Path
from typing import Any, BinaryIO, Iterable


class YamlSubsetError(ValueError):
    pass


@dataclass(frozen=True)
class _YamlLine:
    indent: int
    content: str
    number: int


class _InlineParser:
    def __init__(self, text: str, location: str) -> None:
        self.text = text
        self.location = location
        self.pos = 0

    def parse(self) -> Any:
        value = self._parse_value()
        self._skip_spaces()
        if self.pos != len(self.text):
            self._fail(f"unexpected character {self.text[self.pos]!r}")
        return value

    def _parse_value(self) -> Any:
        self._skip_spaces()
        if self.pos >= len(self.text):
            return None
        char = self.text[self.pos]
        if char == "[":
            return self._parse_list()
        if char == "{":
            return self._parse_map()
        if char in ("'", '"'):
            return self._parse_quoted()
        return self._parse_plain()

    def _parse_list(self) -> list[Any]:
        self.pos += 1
        result: list[Any] = []
        self._skip_spaces()
        if self._consume("]"):
            return result
        while True:
            result.append(self._parse_value())
            self._skip_spaces()
            if self._consume("]"):
                return result
            if not self._consume(","):
                self._fail("inline list requires ',' or ']'")

    def _parse_map(self) -> dict[str, Any]:
        self.pos += 1
        result: dict[str, Any] = {}
        self._skip_spaces()
        if self._consume("}"):
            return result
        while True:
            key = self._parse_map_key()
            self._skip_spaces()
            if not self._consume(":"):
                self._fail("inline mapping requires ':'")
            value = self._parse_value()
            if key in result:
                self._fail(f"duplicate key {key!r}")
            result[key] = value
            self._skip_spaces()
            if self._consume("}"):
                return result
            if not self._consume(","):
                self._fail("inline mapping requires ',' or '}'")

    def _parse_map_key(self) -> str:
        self._skip_spaces()
        if self.pos >= len(self.text):
            self._fail("missing inline mapping key")
        if self.text[self.pos] in ("'", '"'):
            key = self._parse_quoted()
            if not isinstance(key, str):
                self._fail("mapping key must be a string")
            return key
        start = self.pos
        while self.pos < len(self.text) and self.text[self.pos] not in ":,{}[]":
            self.pos += 1
        key = self.text[start:self.pos].strip()
        if not key:
            self._fail("empty inline mapping key")
        return key

    def _parse_quoted(self) -> str:
        quote = self.text[self.pos]
        self.pos += 1
        output: list[str] = []
        while self.pos < len(self.text):
            char = self.text[self.pos]
            self.pos += 1
            if char == quote:
                if quote == "'" and self.pos < len(self.text) and self.text[self.pos] == "'":
                    output.append("'")
                    self.pos += 1
                    continue
                return "".join(output)
            if quote == '"' and char == "\\":
                if self.pos >= len(self.text):
                    self._fail("unterminated escape sequence")
                escaped = self.text[self.pos]
                self.pos += 1
                escapes = {"n": "\n", "r": "\r", "t": "\t", '"': '"', "\\": "\\"}
                if escaped not in escapes:
                    self._fail(f"unsupported escape \\{escaped}")
                output.append(escapes[escaped])
            else:
                output.append(char)
        self._fail("unterminated quoted scalar")
        raise AssertionError("unreachable")

    def _parse_plain(self) -> Any:
        start = self.pos
        while self.pos < len(self.text) and self.text[self.pos] not in ",]}":
            self.pos += 1
        token = self.text[start:self.pos].strip()
        if not token:
            self._fail("empty scalar")
        if token[0] in "&*!|>":
            self._fail("YAML anchors, aliases, tags and block scalars are not supported")
        if token in ("null", "Null", "NULL", "~"):
            return None
        if token == "true":
            return True
        if token == "false":
            return False
        if re.fullmatch(r"[-+]?\d+", token):
            return int(token, 10)
        return token

    def _skip_spaces(self) -> None:
        while self.pos < len(self.text) and self.text[self.pos].isspace():
            self.pos += 1

    def _consume(self, expected: str) -> bool:
        self._skip_spaces()
        if self.text.startswith(expected, self.pos):
            self.pos += len(expected)
            return True
        return False

    def _fail(self, message: str) -> None:
        raise YamlSubsetError(f"{self.location}: {message}")


class SafeYaml:
    """本项目 YAML 安全子集解析器。

    支持缩进 mapping/sequence、inline list/map、字符串、十进制整数、
    true/false/null。`off/on` 始终作为字符串保留。
    """

    @classmethod
    def load_file(cls, path: os.PathLike[str] | str) -> Any:
        source = Path(path)
        text = source.read_text(encoding="utf-8-sig")
        return cls.loads(text, str(source))

    @classmethod
    def loads(cls, text: str, location: str = "<string>") -> Any:
        lines = cls._prepare_lines(text, location)
        if not lines:
            raise YamlSubsetError(f"empty YAML: {location}")
        if lines[0].indent != 0:
            raise YamlSubsetError(f"{location}:{lines[0].number}: top-level indentation must be zero")
        parser = cls(lines, location)
        value, index = parser._parse_block(0, 0)
        if index != len(lines):
            line = lines[index]
            raise YamlSubsetError(f"{location}:{line.number}: unexpected indentation")
        return value

    def __init__(self, lines: list[_YamlLine], location: str) -> None:
        self.lines = lines
        self.location = location

    @staticmethod
    def _prepare_lines(text: str, location: str) -> list[_YamlLine]:
        result: list[_YamlLine] = []
        for number, original in enumerate(text.splitlines(), 1):
            if "\t" in original[: len(original) - len(original.lstrip(" \t"))]:
                raise YamlSubsetError(f"{location}:{number}: tab indentation is forbidden")
            without_comment = SafeYaml._strip_comment(original).rstrip()
            if not without_comment.strip():
                continue
            indent = len(without_comment) - len(without_comment.lstrip(" "))
            if indent % 2 != 0:
                raise YamlSubsetError(f"{location}:{number}: indentation must use multiples of two spaces")
            content = without_comment[indent:]
            if content in ("---", "..."):
                raise YamlSubsetError(f"{location}:{number}: YAML document markers are not supported")
            result.append(_YamlLine(indent, content, number))
        return result

    @staticmethod
    def _strip_comment(line: str) -> str:
        quote: str | None = None
        escaped = False
        for index, char in enumerate(line):
            if quote == '"' and escaped:
                escaped = False
                continue
            if quote == '"' and char == "\\":
                escaped = True
                continue
            if quote:
                if char == quote:
                    quote = None
                continue
            if char in ("'", '"'):
                quote = char
                continue
            if char == "#" and (index == 0 or line[index - 1].isspace()):
                return line[:index]
        return line

    def _parse_block(self, index: int, indent: int) -> tuple[Any, int]:
        line = self.lines[index]
        if line.indent != indent:
            self._fail(line, f"expected indentation {indent}, got {line.indent}")
        if self._is_list_item(line.content):
            return self._parse_sequence(index, indent)
        return self._parse_mapping(index, indent)

    def _parse_mapping(
        self, index: int, indent: int, initial: dict[str, Any] | None = None
    ) -> tuple[dict[str, Any], int]:
        result = {} if initial is None else initial
        while index < len(self.lines):
            line = self.lines[index]
            if line.indent < indent:
                break
            if line.indent > indent:
                self._fail(line, "unexpected extra indentation")
            if self._is_list_item(line.content):
                break
            key_text, value_text = self._split_mapping(line)
            parsed_key = _InlineParser(key_text, self._where(line)).parse()
            key_value = str(parsed_key) if parsed_key is not None else ""
            if not key_value:
                self._fail(line, "mapping key must be non-empty")
            if key_value in result:
                self._fail(line, f"duplicate key {key_value!r}")
            index += 1
            if value_text:
                result[key_value] = _InlineParser(value_text, self._where(line)).parse()
            elif index < len(self.lines) and self.lines[index].indent > indent:
                child_indent = self.lines[index].indent
                result[key_value], index = self._parse_block(index, child_indent)
            else:
                result[key_value] = None
        return result, index

    def _parse_sequence(self, index: int, indent: int) -> tuple[list[Any], int]:
        result: list[Any] = []
        while index < len(self.lines):
            line = self.lines[index]
            if line.indent < indent:
                break
            if line.indent > indent:
                self._fail(line, "unexpected extra indentation in sequence")
            if not self._is_list_item(line.content):
                break
            item_text = line.content[1:].lstrip()
            index += 1
            if not item_text:
                if index < len(self.lines) and self.lines[index].indent > indent:
                    child_indent = self.lines[index].indent
                    item, index = self._parse_block(index, child_indent)
                else:
                    item = None
                result.append(item)
                continue

            if self._has_mapping_separator(item_text):
                synthetic = _YamlLine(indent, item_text, line.number)
                key_text, value_text = self._split_mapping(synthetic)
                parsed_key = _InlineParser(key_text, self._where(line)).parse()
                key = str(parsed_key) if parsed_key is not None else ""
                if not key:
                    self._fail(line, "sequence mapping key must be non-empty")
                item_map: dict[str, Any] = {}
                if value_text:
                    item_map[key] = _InlineParser(value_text, self._where(line)).parse()
                elif index < len(self.lines) and self.lines[index].indent > indent:
                    child_indent = self.lines[index].indent
                    item_map[key], index = self._parse_block(index, child_indent)
                else:
                    item_map[key] = None
                if index < len(self.lines) and self.lines[index].indent > indent:
                    continuation_indent = self.lines[index].indent
                    continuation, index = self._parse_mapping(index, continuation_indent)
                    duplicate = set(item_map).intersection(continuation)
                    if duplicate:
                        self._fail(line, f"duplicate key {sorted(duplicate)[0]!r}")
                    item_map.update(continuation)
                result.append(item_map)
            else:
                result.append(_InlineParser(item_text, self._where(line)).parse())
                if index < len(self.lines) and self.lines[index].indent > indent:
                    self._fail(self.lines[index], "scalar sequence item cannot have nested content")
        return result, index

    @staticmethod
    def _is_list_item(content: str) -> bool:
        return content == "-" or content.startswith("- ")

    @staticmethod
    def _has_mapping_separator(text: str) -> bool:
        quote: str | None = None
        depth = 0
        for index, char in enumerate(text):
            if quote:
                if char == quote and (quote == "'" or index == 0 or text[index - 1] != "\\"):
                    quote = None
                continue
            if char in ("'", '"'):
                quote = char
            elif char in "[{":
                depth += 1
            elif char in "]}":
                depth -= 1
            elif char == ":" and depth == 0:
                return True
        return False

    def _split_mapping(self, line: _YamlLine) -> tuple[str, str]:
        text = line.content
        quote: str | None = None
        depth = 0
        for index, char in enumerate(text):
            if quote:
                if char == quote and (quote == "'" or index == 0 or text[index - 1] != "\\"):
                    quote = None
                continue
            if char in ("'", '"'):
                quote = char
            elif char in "[{":
                depth += 1
            elif char in "]}":
                depth -= 1
            elif char == ":" and depth == 0:
                key = text[:index].strip()
                if not key:
                    self._fail(line, "empty mapping key")
                return key, text[index + 1 :].strip()
        self._fail(line, "mapping entry requires ':'")
        raise AssertionError("unreachable")

    def _where(self, line: _YamlLine) -> str:
        return f"{self.location}:{line.number}"

    def _fail(self, line: _YamlLine, message: str) -> None:
        raise YamlSubsetError(f"{self._where(line)}: {message}")


class UiPackageTool:
    HEADER_SIZE = 256
    FORMAT_MAJOR = 1
    FORMAT_MINOR = 0
    RESOURCE_TYPES = {"text_utf8", "binary_asset", "bitmap_font_v1"}
    FORBIDDEN_RESOURCE_EXTENSIONS = {".exe", ".dll", ".so", ".dylib", ".wasm", ".sh", ".rb", ".py", ".js"}
    FORBIDDEN_DSL_KEYS = {
        "object_id", "byte", "bytes", "bit", "bits", "bit_offset", "command_id", "codec",
        "uart", "wire", "raw_frame", "protocol_frame", "protocol_object", "address", "baudrate",
        "ptu", "pdu", "asu",
    }
    CONDITION_OPERATORS = {"all", "any", "not", "field_valid", "equals", "range"}
    IR_VERSION = 4
    BITMAP_FONT_MAGIC = b"HMIBMF1\0"
    BITMAP_FONT_HEADER_SIZE = 20
    THEME_COLOR_ROLES = (
        "background", "surface", "surface_disabled", "foreground",
        "primary", "pending", "warning", "error",
    )
    LAYOUT_KEYS = ("x_percent", "y_percent", "width_percent", "height_percent")
    WIDGET_VISUAL_STATES = ("normal", "pressed", "selected", "disabled")
    HEX_COLOR_PATTERN = re.compile(r"^#[0-9A-Fa-f]{6}$")
    NUMERIC_FIELD_TYPES = {
        "uint8", "uint16", "uint32", "int16", "duration_ms", "position_percent", "temperature_c"
    }
    IR_ATOM_PATTERN = re.compile(r"^[A-Za-z0-9_.-]+$")

    def __init__(self, registry_path: os.PathLike[str] | str) -> None:
        self.registry_path = Path(registry_path).resolve()
        self.registry = SafeYaml.load_file(self.registry_path)
        self.fields = self._required(self.registry, "fields")
        self.actions = self._required(self.registry, "actions")
        self.events = self._required(self.registry, "events")
        self.component_types = self._required(self.registry, "component_types")

    def build(self, project_dir: os.PathLike[str] | str, output_dir: os.PathLike[str] | str) -> dict[str, Any]:
        project_root = Path(project_dir).resolve()
        output_root = Path(output_dir).resolve()
        project = SafeYaml.load_file(project_root / "project.yaml")
        self._reject_forbidden_keys(project, "project.yaml")

        pages: list[dict[str, Any]] = []
        for relative in self._as_list(self._required(project, "pages")):
            path = self._inside_project(project_root, str(relative), "page")
            page = SafeYaml.load_file(path)
            self._reject_forbidden_keys(page, str(relative))
            pages.append(page)

        resources = self._load_resources(project_root, project.get("resources"))
        theme = self._load_theme(project_root, project.get("theme"))
        resource_types = {resource["id"]: resource["type"] for resource in resources}
        validation = self._validate_project(project, pages, resource_types)
        if validation["errors"]:
            raise ValueError("\n".join(validation["errors"]))
        resources = self._compile_bitmap_fonts(resources)
        validation["resources"] = [
            {
                "id": resource["id"],
                "type": resource["type"],
                "size": len(resource["data"]),
                "sha256": hashlib.sha256(resource["data"]).hexdigest(),
            }
            for resource in resources
        ]
        output_root.mkdir(parents=True, exist_ok=True)
        font_resource_id = validation["font_resource_id"]
        ir = self._compile_ir(pages, theme, font_resource_id)
        ir_path = output_root / "ui.ir"
        ir_path.write_bytes(ir)

        manifest = self._build_manifest(project, validation, pages, resources, theme)
        manifest_json = self._canonical_json(manifest)
        blobs = [
            {"id": "manifest", "type": "manifest_json", "data": manifest_json},
            {"id": "ui_ir", "type": "ui_ir_v4", "data": ir},
            *({"id": r["id"], "type": r["type"], "data": r["data"]} for r in resources),
        ]

        offset = 0
        toc_entries: list[dict[str, Any]] = []
        for blob in blobs:
            data = blob["data"]
            toc_entries.append(
                {
                    "id": blob["id"],
                    "type": blob["type"],
                    "offset": offset,
                    "size": len(data),
                    "sha256": hashlib.sha256(data).hexdigest(),
                }
            )
            offset += self._align4(len(data))
        toc_offset_in_payload = offset
        toc_json = self._canonical_json({"version": 1, "entries": toc_entries})
        payload = b"".join(self._pad4(blob["data"]) for blob in blobs) + toc_json

        header = self._build_header(
            project,
            payload,
            len(manifest_json),
            toc_offset_in_payload,
            len(toc_json),
            validation["components"],
        )
        bundle_path = output_root / "HMI_UI_BUNDLE.uipkg"
        bundle_path.write_bytes(header + payload)

        validation["bundle"] = self.validate_bundle(bundle_path)
        validation["artifacts"] = {
            "ir": str(ir_path),
            "bundle": str(bundle_path),
            "manifest_size": len(manifest_json),
            "payload_size": len(payload),
            "resource_count": len(resources),
        }
        report_path = output_root / "validation_report.json"
        report_path.write_text(self._pretty_json(validation) + "\n", encoding="utf-8")
        print(self._pretty_json(validation))
        return validation

    def validate_bundle(self, path: os.PathLike[str] | str) -> dict[str, Any]:
        bundle_path = Path(path).resolve()
        with bundle_path.open("rb") as stream:
            header = stream.read(self.HEADER_SIZE)
            if len(header) != self.HEADER_SIZE:
                raise ValueError("bundle shorter than 256-byte header")
            fields = self._decode_header(header)
            errors: list[str] = []
            if fields["magic"] != b"UIPK":
                errors.append("bad magic")
            if fields["format_major"] != self.FORMAT_MAJOR:
                errors.append("unsupported format major")
            if fields["header_size"] != self.HEADER_SIZE:
                errors.append("header_size must be 256")
            if fields["payload_offset"] != self.HEADER_SIZE:
                errors.append("payload_offset must be 256")
            if fields["header_flags"] & ~1:
                errors.append("reserved header flags are non-zero")
            if fields["reserved0"] != 0:
                errors.append("reserved0 must be zero")
            if any(header[0x9C:0x100]):
                errors.append("reserved1 must be zero")
            actual_file_size = bundle_path.stat().st_size
            if actual_file_size != fields["total_size"]:
                errors.append("file size differs from total_size")

            header_for_crc = bytearray(header)
            struct.pack_into("<I", header_for_crc, 0x6C, 0)
            if self._crc32(header_for_crc) != fields["header_crc32"]:
                errors.append("header CRC32 mismatch")

            payload_end = self._checked_end(
                fields["payload_offset"], fields["payload_size"], fields["total_size"], errors, "payload"
            )
            self._checked_region(
                fields["manifest_offset"], fields["manifest_size"], fields["payload_offset"], payload_end, errors, "manifest"
            )
            self._checked_region(
                fields["toc_offset"], fields["toc_size"], fields["payload_offset"], payload_end, errors, "toc"
            )

            crc = 0
            sha256 = hashlib.sha256()
            stream.seek(fields["payload_offset"])
            remaining = fields["payload_size"]
            while remaining > 0:
                chunk = stream.read(min(remaining, 16 * 1024))
                if not chunk:
                    errors.append("truncated payload")
                    break
                crc = zlib.crc32(chunk, crc)
                sha256.update(chunk)
                remaining -= len(chunk)
            if (crc & 0xFFFFFFFF) != fields["payload_crc32"]:
                errors.append("payload CRC32 mismatch")
            if sha256.digest() != fields["payload_sha256"]:
                errors.append("payload SHA256 mismatch")

            if fields["header_flags"] & 1 == 0:
                if fields["signature_algorithm"] != 0:
                    errors.append("unsigned bundle must use signature_algorithm=0")
                if fields["public_key_id"] != 0:
                    errors.append("unsigned bundle must use public_key_id=0")
                if fields["signature_offset"] != 0:
                    errors.append("unsigned bundle must use signature_offset=0")
                if fields["signature_size"] != 0:
                    errors.append("unsigned bundle must use signature_size=0")
            else:
                if fields["signature_algorithm"] != 1:
                    errors.append("signed v1 bundle must use Ed25519 algorithm id 1")
                if fields["signature_size"] != 64:
                    errors.append("signed v1 bundle must have 64-byte signature")
                if fields["signature_offset"] < payload_end:
                    errors.append("signature must start after payload")
                if fields["signature_offset"] + fields["signature_size"] > fields["total_size"]:
                    errors.append("signature exceeds total_size")

            manifest = self._read_json_region(
                stream, fields["manifest_offset"], fields["manifest_size"], errors, "manifest"
            )
            toc = self._read_json_region(stream, fields["toc_offset"], fields["toc_size"], errors, "toc")
            if toc is not None:
                self._validate_toc(toc, fields["payload_size"], errors, stream, fields["payload_offset"])

            result = {
                "ok": not errors,
                "errors": errors,
                "format": f'{fields["format_major"]}.{fields["format_minor"]}',
                "signed": bool(fields["header_flags"] & 1),
                "development_unsigned": not bool(fields["header_flags"] & 1),
                "total_size": fields["total_size"],
                "payload_size": fields["payload_size"],
                "bundle_sequence": fields["bundle_sequence"],
                "bundle_uuid": fields["bundle_uuid"].hex(),
                "manifest": manifest,
            }
            if errors:
                raise ValueError("\n".join(errors))
            return result

    def _load_resources(self, project_root: Path, descriptor_relative: Any) -> list[dict[str, Any]]:
        if descriptor_relative is None:
            return []
        descriptor_path = self._inside_project(project_root, str(descriptor_relative), "resource descriptor")
        descriptor = SafeYaml.load_file(descriptor_path)
        self._reject_forbidden_keys(descriptor, str(descriptor_relative))
        ids: set[str] = set()
        resources: list[dict[str, Any]] = []
        for entry in self._as_list(descriptor.get("resources")):
            if not isinstance(entry, dict):
                raise ValueError("resource entry must be a mapping")
            resource_id = str(entry.get("id") or "")
            resource_type = str(entry.get("type") or "")
            relative = str(entry.get("file") or "")
            if not resource_id:
                raise ValueError("resource id must not be empty")
            if not self.IR_ATOM_PATTERN.fullmatch(resource_id):
                raise ValueError(f"resource id contains unsupported characters: {resource_id!r}")
            if resource_id in {"manifest", "ui_ir"}:
                raise ValueError(f"resource id is reserved by Bundle v1: {resource_id}")
            if resource_id in ids:
                raise ValueError(f"duplicate resource id: {resource_id}")
            ids.add(resource_id)
            if resource_type not in self.RESOURCE_TYPES:
                raise ValueError(f"unsupported resource type: {resource_type}")
            path = self._inside_project(project_root, relative, "resource")
            if not path.is_file():
                raise ValueError(f"resource does not exist: {relative}")
            if path.suffix.lower() in self.FORBIDDEN_RESOURCE_EXTENSIONS:
                raise ValueError(f"executable/script resource is forbidden: {relative}")
            data = path.read_bytes()
            if resource_type == "text_utf8":
                try:
                    data.decode("utf-8")
                except UnicodeDecodeError as error:
                    raise ValueError(f"text_utf8 resource is invalid UTF-8: {relative}") from error
                if b"\x00" in data:
                    raise ValueError(f"text_utf8 resource contains NUL: {relative}")
            resources.append(
                {"id": resource_id, "type": resource_type, "path": relative, "data": data}
            )
        return resources

    def _compile_bitmap_fonts(self, resources: list[dict[str, Any]]) -> list[dict[str, Any]]:
        required_codepoints = {0x003F}
        for resource in resources:
            if resource["type"] != "text_utf8":
                continue
            text = resource["data"].decode("utf-8")
            required_codepoints.update(ord(char) for char in text if char not in "\r\n")

        compiled: list[dict[str, Any]] = []
        for resource in resources:
            updated = dict(resource)
            if resource["type"] == "bitmap_font_v1":
                updated["data"] = self._compile_bdf_font(
                    resource["data"], required_codepoints, str(resource["path"])
                )
                updated["source_format"] = "bdf"
            compiled.append(updated)
        return compiled

    def _compile_bdf_font(
        self, source: bytes, required_codepoints: set[int], location: str
    ) -> bytes:
        try:
            text = source.decode("ascii")
        except UnicodeDecodeError as error:
            raise ValueError(f"bitmap_font_v1 BDF source must be ASCII: {location}") from error

        lines = [line.strip() for line in text.replace("\r\n", "\n").split("\n")]
        if not lines or not lines[0].startswith("STARTFONT "):
            raise ValueError(f"invalid BDF STARTFONT: {location}")

        cell_width = 0
        cell_height = 0
        baseline = 0
        declared_chars: int | None = None
        glyphs: dict[int, tuple[int, bytes]] = {}
        index = 0
        while index < len(lines):
            line = lines[index]
            if line.startswith("FONTBOUNDINGBOX "):
                parts = line.split()
                if len(parts) != 5:
                    raise ValueError(f"invalid BDF FONTBOUNDINGBOX: {location}")
                try:
                    cell_width, cell_height, x_offset, y_offset = map(int, parts[1:])
                except ValueError as error:
                    raise ValueError(f"invalid BDF FONTBOUNDINGBOX integer: {location}") from error
                if x_offset != 0 or y_offset != 0:
                    raise ValueError(f"BDF fixed cell offsets must be zero: {location}")
            elif line.startswith("FONT_ASCENT "):
                try:
                    baseline = int(line.split()[1])
                except (IndexError, ValueError) as error:
                    raise ValueError(f"invalid BDF FONT_ASCENT: {location}") from error
            elif line.startswith("CHARS "):
                try:
                    declared_chars = int(line.split()[1])
                except (IndexError, ValueError) as error:
                    raise ValueError(f"invalid BDF CHARS: {location}") from error
            elif line.startswith("STARTCHAR "):
                if cell_width <= 0 or cell_height <= 0:
                    raise ValueError(f"BDF FONTBOUNDINGBOX must precede glyphs: {location}")
                codepoint: int | None = None
                advance: int | None = None
                bbx: tuple[int, int, int, int] | None = None
                bitmap_rows: list[str] | None = None
                index += 1
                while index < len(lines) and lines[index] != "ENDCHAR":
                    glyph_line = lines[index]
                    if glyph_line.startswith("ENCODING "):
                        try:
                            codepoint = int(glyph_line.split()[1])
                        except (IndexError, ValueError) as error:
                            raise ValueError(f"invalid BDF ENCODING: {location}") from error
                    elif glyph_line.startswith("DWIDTH "):
                        parts = glyph_line.split()
                        if len(parts) != 3 or parts[2] != "0":
                            raise ValueError(f"BDF DWIDTH must be '<advance> 0': {location}")
                        try:
                            advance = int(parts[1])
                        except ValueError as error:
                            raise ValueError(f"invalid BDF DWIDTH: {location}") from error
                    elif glyph_line.startswith("BBX "):
                        parts = glyph_line.split()
                        if len(parts) != 5:
                            raise ValueError(f"invalid BDF BBX: {location}")
                        try:
                            bbx = tuple(map(int, parts[1:]))
                        except ValueError as error:
                            raise ValueError(f"invalid BDF BBX integer: {location}") from error
                    elif glyph_line == "BITMAP":
                        bitmap_rows = []
                        index += 1
                        while index < len(lines) and lines[index] != "ENDCHAR":
                            bitmap_rows.append(lines[index])
                            index += 1
                        break
                    index += 1
                if index >= len(lines) or lines[index] != "ENDCHAR":
                    raise ValueError(f"unterminated BDF glyph: {location}")
                if codepoint is None or advance is None or bbx is None or bitmap_rows is None:
                    raise ValueError(f"BDF glyph missing ENCODING/DWIDTH/BBX/BITMAP: {location}")
                if not self._is_unicode_scalar(codepoint):
                    raise ValueError(f"BDF ENCODING is not a Unicode scalar: {codepoint}")
                if codepoint in glyphs:
                    raise ValueError(f"duplicate BDF ENCODING U+{codepoint:04X}: {location}")
                if bbx != (cell_width, cell_height, 0, 0):
                    raise ValueError(f"BDF glyph U+{codepoint:04X} must use the fixed font cell")
                if not 1 <= advance <= cell_width:
                    raise ValueError(f"BDF glyph U+{codepoint:04X} advance is outside the cell")
                row_bytes = (cell_width + 7) // 8
                if len(bitmap_rows) != cell_height:
                    raise ValueError(f"BDF glyph U+{codepoint:04X} bitmap height mismatch")
                bitmap = bytearray()
                for row in bitmap_rows:
                    if len(row) != row_bytes * 2 or not re.fullmatch(r"[0-9A-Fa-f]+", row):
                        raise ValueError(f"BDF glyph U+{codepoint:04X} bitmap row width mismatch")
                    row_data = bytes.fromhex(row)
                    if cell_width % 8 != 0:
                        unused_mask = (1 << (8 - cell_width % 8)) - 1
                        if row_data[-1] & unused_mask:
                            raise ValueError(f"BDF glyph U+{codepoint:04X} has non-zero row padding bits")
                    bitmap.extend(row_data)
                glyphs[codepoint] = (advance, bytes(bitmap))
            index += 1

        if not 1 <= cell_width <= 32 or not 1 <= cell_height <= 32:
            raise ValueError(f"BDF fixed cell must be within 1..32: {location}")
        if not 1 <= baseline <= cell_height:
            raise ValueError(f"BDF FONT_ASCENT must be within the fixed cell: {location}")
        if declared_chars is None or declared_chars != len(glyphs):
            raise ValueError(f"BDF CHARS does not match parsed glyph count: {location}")
        missing = sorted(required_codepoints - set(glyphs))
        if missing:
            formatted = ", ".join(f"U+{codepoint:04X}" for codepoint in missing[:16])
            suffix = " ..." if len(missing) > 16 else ""
            raise ValueError(f"bitmap font missing required glyphs: {formatted}{suffix}")

        selected = sorted(required_codepoints)
        if len(selected) > 65535:
            raise ValueError("bitmap font subset exceeds 65535 glyphs")
        output = bytearray(
            struct.pack(
                "<8sHHHHI", self.BITMAP_FONT_MAGIC, self.BITMAP_FONT_HEADER_SIZE,
                cell_width, cell_height, baseline, len(selected)
            )
        )
        for codepoint in selected:
            advance, bitmap = glyphs[codepoint]
            output.extend(struct.pack("<IHH", codepoint, advance, 0))
            output.extend(bitmap)
        return bytes(output)

    @staticmethod
    def _is_unicode_scalar(codepoint: int) -> bool:
        return 0 <= codepoint <= 0x10FFFF and not 0xD800 <= codepoint <= 0xDFFF

    def _load_theme(self, project_root: Path, descriptor_relative: Any) -> dict[str, Any]:
        if not isinstance(descriptor_relative, str) or not descriptor_relative:
            raise ValueError("project.theme must reference a theme YAML file")
        descriptor_path = self._inside_project(project_root, descriptor_relative, "theme")
        document = SafeYaml.load_file(descriptor_path)
        self._reject_forbidden_keys(document, descriptor_relative)
        theme = document.get("theme") if isinstance(document, dict) else None
        colors = theme.get("colors") if isinstance(theme, dict) else None
        if not isinstance(colors, dict):
            raise ValueError("theme.colors must be a mapping")
        if set(colors) != set(self.THEME_COLOR_ROLES):
            raise ValueError(
                "theme.colors requires exactly: " + ", ".join(self.THEME_COLOR_ROLES)
            )
        normalized: dict[str, str] = {}
        for role in self.THEME_COLOR_ROLES:
            color = colors.get(role)
            if not isinstance(color, str) or not self.HEX_COLOR_PATTERN.fullmatch(color):
                raise ValueError(f"theme color {role} must use #RRGGBB")
            normalized[role] = color.upper()
        return {"colors": normalized}

    def _validate_project(
        self, project: dict[str, Any], pages: list[dict[str, Any]],
        resource_types: dict[str, str]
    ) -> dict[str, Any]:
        errors: list[str] = []
        required: dict[str, list[str]] = {
            "fields": [], "actions": [], "events": [], "components": [], "resources": []
        }
        bundle = project.get("bundle")
        if not isinstance(bundle, dict):
            errors.append("project.bundle must be a mapping")
            bundle = {}
        integer_keys = (
            "customer_id", "chair_profile_id", "chair_profile_revision_min", "chair_profile_revision_max",
            "display_profile_id", "runtime_abi_min", "runtime_abi_max", "bundle_sequence",
        )
        for key in integer_keys:
            if type(bundle.get(key)) is not int:
                errors.append(f"project.bundle.{key} must be an integer")
        abi_min = bundle.get("runtime_abi_min")
        abi_max = bundle.get("runtime_abi_max")
        if type(abi_min) is int and type(abi_max) is int:
            if abi_min > abi_max:
                errors.append("project.bundle.runtime_abi_min must not exceed runtime_abi_max")
            if abi_min < 4:
                errors.append("UI IR v4 requires project.bundle.runtime_abi_min >= 4")

        font_resource_id = project.get("font")
        if not isinstance(font_resource_id, str) or not font_resource_id:
            errors.append("project.font must reference one bitmap_font_v1 resource")
            font_resource_id = ""
        else:
            required["resources"].append(font_resource_id)
            if resource_types.get(font_resource_id) not in (None, "bitmap_font_v1"):
                errors.append(
                    f"project.font must reference bitmap_font_v1 resource: {font_resource_id}"
                )

        page_ids: set[str] = set()
        for document in pages:
            page = document.get("page") if isinstance(document, dict) else None
            if not isinstance(page, dict):
                continue
            page_id = page.get("id")
            if isinstance(page_id, str) and page_id:
                if page_id in page_ids:
                    errors.append(f"duplicate page id: {page_id}")
                page_ids.add(page_id)

        for document in pages:
            page = document.get("page") if isinstance(document, dict) else None
            if not isinstance(page, dict):
                errors.append("each page file must contain page mapping")
                continue
            page_id = page.get("id")
            if not isinstance(page_id, str) or not page_id:
                errors.append("page.id is required")
            if page.get("display_profile") != bundle.get("display_profile"):
                errors.append(f"page {page_id} display_profile mismatch")
            title = page.get("title")
            if not isinstance(title, str) or not title:
                errors.append(f"page {page_id} title resource is required")
            else:
                required["resources"].append(title)
                if resource_types.get(title) not in (None, "text_utf8"):
                    errors.append(f"page {page_id} title must reference text_utf8 resource: {title}")
            reference_image = page.get("reference_image")
            if reference_image is not None:
                if not isinstance(reference_image, str) or not reference_image:
                    errors.append(f"page {page_id} reference_image must be a resource id")
                else:
                    required["resources"].append(reference_image)
                    if resource_types.get(reference_image) not in (None, "binary_asset"):
                        errors.append(
                            f"page {page_id} reference_image must reference binary_asset resource: "
                            f"{reference_image}"
                        )
            swipe = page.get("swipe_navigation")
            if swipe is not None:
                if not isinstance(swipe, dict) or not swipe:
                    errors.append(
                        f"page {page_id} swipe_navigation must be a non-empty mapping"
                    )
                else:
                    unknown = set(swipe) - {"left", "right", "transition_ms"}
                    if unknown:
                        errors.append(
                            f"page {page_id} swipe_navigation has unsupported key: "
                            f"{sorted(unknown)[0]}"
                        )
                    if not swipe.get("left") and not swipe.get("right"):
                        errors.append(
                            f"page {page_id} swipe_navigation requires left or right target"
                        )
                    for direction in ("left", "right"):
                        target = swipe.get(direction)
                        if target is None:
                            continue
                        if not isinstance(target, str) or target not in page_ids:
                            errors.append(
                                f"page {page_id} swipe {direction} targets unknown page: "
                                f"{target}"
                            )
                        elif target == page_id:
                            errors.append(
                                f"page {page_id} swipe {direction} must target another page"
                            )
                    duration = swipe.get("transition_ms", 260)
                    if type(duration) is not int or not 80 <= duration <= 1000:
                        errors.append(
                            f"page {page_id} swipe transition_ms must be an integer "
                            "from 80 to 1000"
                        )
            self._merge_requires(required, page.get("requires"))
            self._walk_widgets(
                self._as_list(page.get("children")), required, errors, page_id,
                resource_types, page_ids
            )

        self._validate_required(required, set(resource_types), errors)
        return {
            "ok": not errors,
            "errors": list(dict.fromkeys(errors)),
            "registry_id": self._required(self.registry, "registry_id"),
            "registry_revision": self._required(self.registry, "registry_revision"),
            "fields": sorted(set(required["fields"])),
            "actions": sorted(set(required["actions"])),
            "events": sorted(set(required["events"])),
            "components": sorted(set(required["components"])),
            "required_resources": sorted(set(required["resources"])),
            "font_resource_id": font_resource_id,
            "protocol_mapping_present": False,
            "profile_mapping_present": False,
        }

    @staticmethod
    def _merge_requires(required: dict[str, list[str]], requires: Any) -> None:
        if not isinstance(requires, dict):
            return
        for key in required:
            required[key].extend(str(value) for value in UiPackageTool._as_list(requires.get(key)))

    def _normalize_action_binding(
        self, widget: dict[str, Any], errors: list[str], location: str
    ) -> dict[str, Any]:
        action = widget.get("action")
        hold_action = widget.get("hold_action")
        release_action = widget.get("release_action")
        empty = {
            "action_id": "", "argument_name": "", "value_source": "",
            "literal_type": "", "literal_value": "", "release_action_id": "",
        }
        if action is not None and hold_action is not None:
            errors.append(f"{location} cannot declare both action and hold_action")
            return empty
        selected = hold_action if hold_action is not None else action
        if selected is None:
            if release_action is not None:
                errors.append(f"{location} release_action requires hold_action")
            return empty
        if not isinstance(selected, dict):
            errors.append(f"{location} action binding must be a mapping")
            return empty
        unknown = set(selected) - {"id", "arguments", "value_from"}
        if unknown:
            errors.append(f"{location} action binding has unsupported key: {sorted(unknown)[0]}")
        action_id = selected.get("id")
        if not isinstance(action_id, str) or not action_id:
            errors.append(f"{location} action id is required")
            return empty
        action_spec = self.actions.get(action_id)
        if not isinstance(action_spec, dict):
            # _validate_required reports the registry miss; keep normalization deterministic.
            return {**empty, "action_id": action_id}
        kind = str(action_spec.get("kind") or "")
        if hold_action is not None:
            if kind != "hold":
                errors.append(f"{location} hold_action must reference kind hold: {action_id}")
        elif kind not in {"set", "step", "trigger"}:
            errors.append(f"{location} action cannot reference kind {kind}: {action_id}")

        schema_arguments = action_spec.get("arguments")
        if not isinstance(schema_arguments, dict):
            errors.append(f"registered action has invalid arguments schema: {action_id}")
            schema_arguments = {}
        if len(schema_arguments) > 1:
            errors.append(f"{location} Stage A input binding supports at most one action argument")
            return {**empty, "action_id": action_id}

        value_from = selected.get("value_from")
        arguments = selected.get("arguments")
        if value_from is not None and arguments is not None:
            errors.append(f"{location} value_from and arguments are mutually exclusive")
        argument_name = next(iter(schema_arguments), "")
        value_source = "none"
        literal_type = ""
        literal_value = ""
        if not schema_arguments:
            if value_from is not None or arguments not in (None, {}):
                errors.append(f"{location} argument-free action must not declare a value")
        elif value_from is not None:
            if value_from not in ("control.value", "control.selection"):
                errors.append(f"{location} value_from must be control.value or control.selection")
            else:
                value_source = "control"
        else:
            if not isinstance(arguments, dict) or set(arguments) != {argument_name}:
                errors.append(f"{location} arguments must contain exactly: {argument_name}")
            else:
                argument_value = arguments[argument_name]
                if argument_value in ("control.value", "control.selection"):
                    value_source = "control"
                else:
                    value_source = "literal"
                    encoded = self._validate_literal_argument(
                        argument_value, schema_arguments[argument_name], errors,
                        f"{location} argument {argument_name}",
                    )
                    if encoded is not None:
                        literal_type, literal_value = encoded

        release_id = ""
        if hold_action is not None:
            if not isinstance(release_action, str) or not release_action:
                errors.append(f"{location} hold_action requires release_action")
            else:
                release_id = release_action
                release_spec = self.actions.get(release_id)
                if isinstance(release_spec, dict) and release_spec.get("kind") != "release":
                    errors.append(f"{location} release_action must reference kind release: {release_id}")
                paired = str(action_spec.get("paired_release_action") or "")
                if paired != release_id:
                    errors.append(f"hold {action_id} must pair with {paired}")
        elif release_action is not None:
            errors.append(f"{location} non-HOLD action cannot declare release_action")

        return {
            "action_id": action_id, "argument_name": argument_name,
            "value_source": value_source, "literal_type": literal_type,
            "literal_value": literal_value, "release_action_id": release_id,
        }

    @staticmethod
    def _validate_literal_argument(
        value: Any, spec: Any, errors: list[str], location: str
    ) -> tuple[str, str] | None:
        if not isinstance(spec, dict):
            errors.append(f"{location} has invalid registry schema")
            return None
        value_type = str(spec.get("value_type") or "")
        numeric_bounds = {
            "uint8": (0, 255), "uint16": (0, 65535),
            "uint32": (0, 4294967295), "int16": (-32768, 32767),
            "duration_ms": (0, 4294967295), "duration_s": (0, 4294967295),
            "position_percent": (0, 100), "temperature_c": (-32768, 32767),
        }
        if value_type == "bool":
            if type(value) is not bool:
                errors.append(f"{location} must be bool")
                return None
            return "bool", "true" if value else "false"
        if value_type in numeric_bounds:
            if type(value) is not int:
                errors.append(f"{location} must be integer")
                return None
            minimum, maximum = numeric_bounds[value_type]
            inline_range = spec.get("range")
            if isinstance(inline_range, list) and len(inline_range) == 2 and all(type(v) is int for v in inline_range):
                minimum, maximum = inline_range
            if not minimum <= value <= maximum:
                errors.append(f"{location} is outside registered range")
                return None
            return "int", str(value)
        if value_type == "enum":
            if not isinstance(value, str):
                errors.append(f"{location} must be enum string")
                return None
            allowed = spec.get("enum_values")
            if isinstance(allowed, list) and value not in allowed:
                errors.append(f"{location} is not a registered enum value")
                return None
            if not UiPackageTool.IR_ATOM_PATTERN.fullmatch(value):
                errors.append(f"{location} contains characters unsupported by UI IR")
                return None
            return "string", value
        if value_type == "string":
            if not isinstance(value, str) or not value:
                errors.append(f"{location} must be non-empty string")
                return None
            if not UiPackageTool.IR_ATOM_PATTERN.fullmatch(value):
                errors.append(f"{location} contains characters unsupported by UI IR")
                return None
            return "string", value
        errors.append(f"{location} literal type is unsupported in Stage A: {value_type}")
        return None

    def _walk_widgets(
        self, widgets: list[Any], required: dict[str, list[str]], errors: list[str],
        page_id: Any, resource_types: dict[str, str], page_ids: set[str]
    ) -> None:
        for widget in widgets:
            if not isinstance(widget, dict):
                errors.append(f"page {page_id} contains non-mapping widget")
                continue
            component_type = str(widget.get("type") or "")
            widget_id = str(widget.get("id") or "")
            if not widget_id:
                errors.append(f"page {page_id} widget missing id")
            if component_type not in self.component_types:
                errors.append(f"page {page_id} widget {widget_id} has unknown component {component_type}")
            if component_type:
                required["components"].append(component_type)
            label = widget.get("label")
            if not isinstance(label, str) or not label:
                errors.append(f"page {page_id} widget {widget_id} label resource is required")
            else:
                required["resources"].append(label)
                if resource_types.get(label) not in (None, "text_utf8"):
                    errors.append(
                        f"page {page_id} widget {widget_id} label must reference text_utf8 resource: {label}"
                    )
            self._validate_layout(widget.get("layout"), errors,
                                  f"page {page_id} widget {widget_id}")
            self._validate_widget_visual(
                widget.get("visual"), required["resources"], resource_types, errors,
                f"page {page_id} widget {widget_id}",
            )

            binding = widget.get("bind")
            field = binding.get("field") if isinstance(binding, dict) else None
            if field is not None:
                field = str(field)
                required["fields"].append(field)
                spec = self.fields.get(field)
                if isinstance(spec, dict) and component_type not in self._as_list(spec.get("components")):
                    errors.append(f"field {field} is not compatible with component {component_type}")
            self._validate_condition(
                widget.get("visible_if"), required["fields"], errors,
                f"page {page_id} widget {widget_id} visible_if",
            )
            self._validate_condition(
                widget.get("enabled_if"), required["fields"], errors,
                f"page {page_id} widget {widget_id} enabled_if",
            )

            action_binding = self._normalize_action_binding(
                widget, errors, f"page {page_id} widget {widget_id}"
            )
            if action_binding["action_id"]:
                required["actions"].append(action_binding["action_id"])
            if action_binding["release_action_id"]:
                required["actions"].append(action_binding["release_action_id"])

            navigate_to = widget.get("navigate_to")
            if navigate_to is not None:
                if not isinstance(navigate_to, str) or not navigate_to:
                    errors.append(
                        f"page {page_id} widget {widget_id} navigate_to must be a page id"
                    )
                elif not self.IR_ATOM_PATTERN.fullmatch(navigate_to):
                    errors.append(
                        f"page {page_id} widget {widget_id} navigate_to contains unsupported characters"
                    )
                elif navigate_to not in page_ids:
                    errors.append(
                        f"page {page_id} widget {widget_id} navigates to unknown page: {navigate_to}"
                    )
                if widget.get("hold_action") is not None or widget.get("release_action") is not None:
                    errors.append(
                        f"page {page_id} widget {widget_id} hold/release cannot declare navigate_to"
                    )
            if "children" in widget:
                self._walk_widgets(
                    self._as_list(widget.get("children")), required, errors, page_id,
                    resource_types, page_ids
                )

    def _validate_widget_visual(
        self,
        visual: Any,
        required_resources: list[str],
        resource_types: dict[str, str],
        errors: list[str],
        location: str,
    ) -> None:
        if visual is None:
            return
        if not isinstance(visual, dict):
            errors.append(f"{location} visual must be a mapping")
            return
        unknown = set(visual) - set(self.WIDGET_VISUAL_STATES)
        if unknown:
            errors.append(f"{location} visual has unsupported state: {sorted(unknown)[0]}")
        if not visual:
            errors.append(f"{location} visual must declare at least one state")
            return
        if "pressed" in visual and "normal" not in visual:
            errors.append(f"{location} visual.pressed requires visual.normal")
        for state_name in self.WIDGET_VISUAL_STATES:
            if state_name not in visual:
                continue
            resource_id = visual[state_name]
            if not isinstance(resource_id, str) or not resource_id:
                errors.append(f"{location} visual.{state_name} must be a resource id")
                continue
            required_resources.append(resource_id)
            if resource_types.get(resource_id) not in (None, "binary_asset"):
                errors.append(
                    f"{location} visual.{state_name} must reference binary_asset resource: "
                    f"{resource_id}"
                )

    def _validate_layout(self, layout: Any, errors: list[str], location: str) -> None:
        if not isinstance(layout, dict):
            errors.append(f"{location} layout must be a mapping")
            return
        if set(layout) != set(self.LAYOUT_KEYS):
            errors.append(
                f"{location} layout requires exactly: {', '.join(self.LAYOUT_KEYS)}"
            )
            return
        values: dict[str, int] = {}
        for key in self.LAYOUT_KEYS:
            value = layout.get(key)
            if type(value) is not int:
                errors.append(f"{location} layout.{key} must be an integer")
                return
            values[key] = value
        if not 0 <= values["x_percent"] <= 99 or not 0 <= values["y_percent"] <= 99:
            errors.append(f"{location} layout origin must be within 0..99 percent")
        if not 1 <= values["width_percent"] <= 100 or not 1 <= values["height_percent"] <= 100:
            errors.append(f"{location} layout size must be within 1..100 percent")
        if values["x_percent"] + values["width_percent"] > 100 or \
           values["y_percent"] + values["height_percent"] > 100:
            errors.append(f"{location} layout exceeds normalized page bounds")

    def _validate_condition(
        self,
        condition: Any,
        output: list[str],
        errors: list[str],
        location: str,
    ) -> None:
        if condition is None:
            return
        if isinstance(condition, str):
            output.append(condition)
            spec = self.fields.get(condition)
            if isinstance(spec, dict) and spec.get("value_type") != "bool":
                errors.append(f"{location} boolean path must reference bool field: {condition}")
            return
        if not isinstance(condition, dict) or len(condition) != 1:
            errors.append(f"{location} must be a boolean path or single condition operator")
            return

        operator, operand = next(iter(condition.items()))
        if operator not in self.CONDITION_OPERATORS:
            errors.append(f"{location} uses unsupported operator: {operator}")
            return
        if operator in ("all", "any"):
            if not isinstance(operand, list) or not operand:
                errors.append(f"{location}.{operator} requires a non-empty list")
                return
            for index, child in enumerate(operand):
                self._validate_condition(child, output, errors, f"{location}.{operator}[{index}]")
            return
        if operator == "not":
            if operand is None:
                errors.append(f"{location}.not requires one condition")
                return
            self._validate_condition(operand, output, errors, f"{location}.not")
            return
        if operator == "field_valid":
            if not isinstance(operand, str) or not operand:
                errors.append(f"{location}.field_valid requires a field path")
                return
            output.append(operand)
            return
        if not isinstance(operand, dict):
            errors.append(f"{location}.{operator} requires a mapping")
            return

        expected_keys = {"field", "value"} if operator == "equals" else {"field", "min", "max"}
        if set(operand) != expected_keys:
            errors.append(
                f"{location}.{operator} requires exactly: {', '.join(sorted(expected_keys))}"
            )
            return
        field = operand.get("field")
        if not isinstance(field, str) or not field:
            errors.append(f"{location}.{operator}.field requires a field path")
            return
        output.append(field)
        spec = self.fields.get(field)
        if not isinstance(spec, dict):
            return
        if operator == "equals":
            value = operand.get("value")
            if spec.get("value_type") != "enum":
                errors.append(f"{location}.equals requires enum field: {field}")
            elif not isinstance(value, str) or value not in self._as_list(spec.get("enum_values")):
                errors.append(f"{location}.equals uses invalid enum value for {field}: {value}")
            return

        minimum = operand.get("min")
        maximum = operand.get("max")
        if spec.get("value_type") not in self.NUMERIC_FIELD_TYPES:
            errors.append(f"{location}.range requires numeric field: {field}")
        if type(minimum) is not int or type(maximum) is not int:
            errors.append(f"{location}.range min/max must be integers")
        elif minimum > maximum:
            errors.append(f"{location}.range min must not exceed max")

    def _compile_condition(self, condition: Any) -> str:
        if condition is None:
            return ""
        if isinstance(condition, str):
            self._require_ir_atom(condition, "boolean condition field")
            return f"b:{condition}"
        operator, operand = next(iter(condition.items()))
        if operator == "field_valid":
            self._require_ir_atom(operand, "field_valid field")
            return f"v:{operand}"
        if operator == "equals":
            field = str(operand["field"])
            value = str(operand["value"])
            self._require_ir_atom(field, "enum equality field")
            self._require_ir_atom(value, "enum equality value")
            return f"e:{field}:{value}"
        if operator == "range":
            field = str(operand["field"])
            self._require_ir_atom(field, "range field")
            return f"r:{field}:{operand['min']}:{operand['max']}"
        if operator == "not":
            return f"{self._compile_condition(operand)} n"
        children = [self._compile_condition(child) for child in operand]
        aggregate = "a" if operator == "all" else "o"
        return f"{' '.join(children)} {aggregate}:{len(children)}"

    def _require_ir_atom(self, value: Any, label: str) -> None:
        if not isinstance(value, str) or not self.IR_ATOM_PATTERN.fullmatch(value):
            raise ValueError(f"{label} contains characters unsupported by UI IR: {value!r}")

    def _validate_required(
        self, required: dict[str, list[str]], resource_ids: set[str], errors: list[str]
    ) -> None:
        for path in set(required["fields"]):
            entry = self.fields.get(path)
            if entry is None:
                errors.append(f"unregistered field: {path}")
            elif entry.get("exposure") != "customer_ui":
                errors.append(f"customer UI cannot reference {entry.get('exposure')} field: {path}")
        for path in set(required["actions"]):
            entry = self.actions.get(path)
            if entry is None:
                errors.append(f"unregistered action: {path}")
            elif entry.get("exposure") != "customer_ui":
                errors.append(f"customer UI cannot reference {entry.get('exposure')} action: {path}")
        for path in set(required["events"]):
            entry = self.events.get(path)
            if entry is None:
                errors.append(f"unregistered event: {path}")
            elif entry.get("exposure") != "customer_ui":
                errors.append(f"customer UI cannot reference {entry.get('exposure')} event: {path}")
        for resource_id in set(required["resources"]):
            if resource_id not in resource_ids:
                errors.append(f"page references unknown resource: {resource_id}")

    def _compile_ir(
        self, pages: list[dict[str, Any]], theme: dict[str, Any], font_resource_id: str
    ) -> bytes:
        colors = theme["colors"]
        lines = [f"UIIR\t{self.IR_VERSION}"]
        lines.append(
            "\t".join(
                ["THEME"] + [colors[role][1:] for role in self.THEME_COLOR_ROLES]
            )
        )
        self._require_ir_atom(font_resource_id, "font resource id")
        lines.append(f"FONT\t{font_resource_id}")
        for document in pages:
            page = self._required(document, "page")
            page_id = self._required(page, "id")
            display_profile = self._required(page, "display_profile")
            title = self._required(page, "title")
            self._require_ir_atom(page_id, "page id")
            self._require_ir_atom(display_profile, "display profile")
            self._require_ir_atom(title, "page title resource id")
            lines.append(f"PAGE\t{page_id}\t{display_profile}\t{title}")
            page_resources: list[str] = [font_resource_id, title]
            reference_image = page.get("reference_image")
            if reference_image is not None:
                self._require_ir_atom(reference_image, "page reference_image resource id")
                page_resources.append(reference_image)
            requires = page.get("requires")
            if isinstance(requires, dict):
                page_resources.extend(str(value) for value in self._as_list(requires.get("resources")))
            for widget in self._flatten_widgets(self._as_list(page.get("children"))):
                page_resources.append(str(self._required(widget, "label")))
                visual = widget.get("visual")
                if isinstance(visual, dict):
                    page_resources.extend(
                        str(visual[state_name])
                        for state_name in self.WIDGET_VISUAL_STATES
                        if state_name in visual
                    )
            for resource_id in dict.fromkeys(page_resources):
                self._require_ir_atom(resource_id, "page resource id")
                lines.append(f"RESOURCE\t{resource_id}")
            if reference_image is not None:
                lines.append(f"ARTWORK\t{reference_image}")
            swipe = page.get("swipe_navigation")
            if isinstance(swipe, dict):
                left = str(swipe.get("left", ""))
                right = str(swipe.get("right", ""))
                duration = int(swipe.get("transition_ms", 260))
                if left:
                    self._require_ir_atom(left, "page swipe left target")
                if right:
                    self._require_ir_atom(right, "page swipe right target")
                lines.append(f"SWIPE\t{left}\t{right}\t{duration}")
            for widget in self._flatten_widgets(self._as_list(page.get("children"))):
                action_errors: list[str] = []
                action = self._normalize_action_binding(
                    widget, action_errors,
                    f"page {page_id} widget {widget.get('id') or ''}",
                )
                if action_errors:
                    raise ValueError("\n".join(action_errors))
                visible = self._compile_condition(widget.get("visible_if"))
                enabled = self._compile_condition(widget.get("enabled_if"))
                binding = widget.get("bind")
                field = binding.get("field", "") if isinstance(binding, dict) else ""
                layout = self._required(widget, "layout")
                label_resource_id = self._required(widget, "label")
                self._require_ir_atom(label_resource_id, "widget label resource id")
                for atom_name in ("action_id", "argument_name", "release_action_id"):
                    atom = action[atom_name]
                    if atom:
                        self._require_ir_atom(atom, f"widget {atom_name}")
                widget_id = str(self._required(widget, "id"))
                lines.append(
                    "\t".join(
                        (
                            "WIDGET", widget_id,
                            str(self._required(widget, "type")), str(field),
                            action["action_id"], action["argument_name"],
                            action["value_source"], action["literal_type"],
                            action["literal_value"], action["release_action_id"],
                            visible, enabled,
                            str(layout["x_percent"]), str(layout["y_percent"]),
                            str(layout["width_percent"]), str(layout["height_percent"]),
                            str(label_resource_id),
                        )
                    )
                )
                visual = widget.get("visual")
                if isinstance(visual, dict):
                    for state_name in self.WIDGET_VISUAL_STATES:
                        if state_name not in visual:
                            continue
                        resource_id = str(visual[state_name])
                        self._require_ir_atom(resource_id, "widget visual resource id")
                        lines.append(
                            f"WIDGET_VISUAL\t{widget_id}\t{state_name}\t{resource_id}"
                        )
                navigate_to = widget.get("navigate_to")
                if navigate_to is not None:
                    self._require_ir_atom(navigate_to, "widget navigate_to page id")
                    lines.append(f"NAVIGATE\t{widget_id}\t{navigate_to}")
        return ("\n".join(lines) + "\n").encode("utf-8")

    def _flatten_widgets(self, widgets: list[Any]) -> Iterable[dict[str, Any]]:
        for widget in widgets:
            if not isinstance(widget, dict):
                continue
            yield widget
            yield from self._flatten_widgets(self._as_list(widget.get("children")))

    def _build_manifest(
        self, project: dict[str, Any], validation: dict[str, Any], pages: list[dict[str, Any]],
        resources: list[dict[str, Any]], theme: dict[str, Any]
    ) -> dict[str, Any]:
        bundle = self._required(project, "bundle")
        return {
            "manifest_version": 1,
            "registry": {"id": self._required(self.registry, "registry_id"), "revision": self._required(self.registry, "registry_revision")},
            "customer": {"name": self._required(bundle, "customer_name"), "id": self._required(bundle, "customer_id")},
            "chair_profile": {
                "kind": "mock_only", "id": self._required(bundle, "chair_profile_id"),
                "revision_min": self._required(bundle, "chair_profile_revision_min"),
                "revision_max": self._required(bundle, "chair_profile_revision_max"),
            },
            "display_profile": {"name": self._required(bundle, "display_profile"), "id": self._required(bundle, "display_profile_id")},
            "theme": theme,
            "font": {
                "resource_id": validation["font_resource_id"],
                "format": "bitmap_font_v1",
            },
            "runtime_abi": {"min": self._required(bundle, "runtime_abi_min"), "max": self._required(bundle, "runtime_abi_max")},
            "pages": [self._required(self._required(entry, "page"), "id") for entry in pages],
            "resources": [
                {"id": r["id"], "type": r["type"], "size": len(r["data"]), "sha256": hashlib.sha256(r["data"]).hexdigest()}
                for r in resources
            ],
            "requires": {
                "fields": validation["fields"], "actions": validation["actions"],
                "events": validation["events"], "components": validation["components"],
                "resources": validation["required_resources"],
            },
            "security": {"contains_executable_code": False, "contains_protocol_mapping": False},
            "build": {"tool": "uipkg_tool.py", "ir_version": self.IR_VERSION},
        }

    def _build_header(
        self, project: dict[str, Any], payload: bytes, manifest_size: int,
        toc_offset_in_payload: int, toc_size: int, components: list[str]
    ) -> bytes:
        bundle = self._required(project, "bundle")
        header = bytearray(self.HEADER_SIZE)
        header[0:4] = b"UIPK"
        struct.pack_into("<HHHH", header, 0x04, self.FORMAT_MAJOR, self.FORMAT_MINOR, self.HEADER_SIZE, 0)
        total_size = self.HEADER_SIZE + len(payload)
        struct.pack_into(
            "<15I", header, 0x0C,
            total_size, self.HEADER_SIZE, len(payload), self.HEADER_SIZE, manifest_size,
            self.HEADER_SIZE + toc_offset_in_payload, toc_size,
            self._required(bundle, "runtime_abi_min"), self._required(bundle, "runtime_abi_max"),
            self._required(bundle, "customer_id"), self._required(bundle, "chair_profile_id"),
            self._required(bundle, "chair_profile_revision_min"), self._required(bundle, "chair_profile_revision_max"),
            self._required(bundle, "display_profile_id"), 0,
        )
        struct.pack_into("<QQ", header, 0x48, self._component_mask(components), self._required(bundle, "bundle_sequence"))
        header[0x58:0x68] = secrets.token_bytes(16)
        struct.pack_into("<II", header, 0x68, self._crc32(payload), 0)
        header[0x70:0x90] = hashlib.sha256(payload).digest()
        struct.pack_into("<HHII", header, 0x90, 0, 0, 0, 0)
        struct.pack_into("<I", header, 0x6C, self._crc32(header))
        return bytes(header)

    @staticmethod
    def _decode_header(header: bytes) -> dict[str, Any]:
        return {
            "magic": header[0:4],
            "format_major": struct.unpack_from("<H", header, 0x04)[0],
            "format_minor": struct.unpack_from("<H", header, 0x06)[0],
            "header_size": struct.unpack_from("<H", header, 0x08)[0],
            "header_flags": struct.unpack_from("<H", header, 0x0A)[0],
            "total_size": struct.unpack_from("<I", header, 0x0C)[0],
            "payload_offset": struct.unpack_from("<I", header, 0x10)[0],
            "payload_size": struct.unpack_from("<I", header, 0x14)[0],
            "manifest_offset": struct.unpack_from("<I", header, 0x18)[0],
            "manifest_size": struct.unpack_from("<I", header, 0x1C)[0],
            "toc_offset": struct.unpack_from("<I", header, 0x20)[0],
            "toc_size": struct.unpack_from("<I", header, 0x24)[0],
            "reserved0": struct.unpack_from("<I", header, 0x44)[0],
            "bundle_sequence": struct.unpack_from("<Q", header, 0x50)[0],
            "bundle_uuid": header[0x58:0x68],
            "payload_crc32": struct.unpack_from("<I", header, 0x68)[0],
            "header_crc32": struct.unpack_from("<I", header, 0x6C)[0],
            "payload_sha256": header[0x70:0x90],
            "signature_algorithm": struct.unpack_from("<H", header, 0x90)[0],
            "public_key_id": struct.unpack_from("<H", header, 0x92)[0],
            "signature_offset": struct.unpack_from("<I", header, 0x94)[0],
            "signature_size": struct.unpack_from("<I", header, 0x98)[0],
        }

    @staticmethod
    def _checked_end(offset: int, size: int, total: int, errors: list[str], label: str) -> int:
        ending = offset + size
        if offset < 0 or size < 0 or ending > total:
            errors.append(f"{label} offset/size outside bundle")
        return ending

    @staticmethod
    def _checked_region(offset: int, size: int, payload_start: int, payload_end: int, errors: list[str], label: str) -> None:
        ending = offset + size
        if offset < payload_start or ending > payload_end:
            errors.append(f"{label} not fully inside payload")

    @staticmethod
    def _read_json_region(stream: BinaryIO, offset: int, size: int, errors: list[str], label: str) -> Any:
        try:
            stream.seek(offset)
            data = stream.read(size)
            if len(data) != size:
                raise ValueError("truncated region")
            return json.loads(data.decode("utf-8"))
        except (OSError, UnicodeDecodeError, json.JSONDecodeError, ValueError) as error:
            errors.append(f"invalid {label} JSON: {error}")
            return None

    def _validate_toc(
        self, toc: Any, payload_size: int, errors: list[str], stream: BinaryIO, payload_offset: int
    ) -> None:
        if not isinstance(toc, dict):
            errors.append("TOC must be a mapping")
            return
        entries = toc.get("entries")
        if not isinstance(entries, list):
            errors.append("TOC entries must be a list")
            return
        ids: set[str] = set()
        for entry in entries:
            if not isinstance(entry, dict):
                errors.append("TOC entry must be a mapping")
                continue
            entry_id = str(entry.get("id") or "")
            if entry_id in ids:
                errors.append(f"duplicate TOC id: {entry_id}")
            ids.add(entry_id)
            offset = entry.get("offset")
            size = entry.get("size")
            valid_bounds = (
                type(offset) is int and type(size) is int and offset >= 0 and size >= 0 and offset + size <= payload_size
            )
            if not valid_bounds:
                errors.append(f"invalid TOC bounds for {entry_id}")
                continue
            expected_sha = str(entry.get("sha256") or "")
            actual_sha = self._digest_region(stream, payload_offset + offset, size)
            if not re.fullmatch(r"[0-9a-f]{64}", expected_sha) or actual_sha != expected_sha:
                errors.append(f"TOC SHA256 mismatch for {entry_id}")

    @staticmethod
    def _digest_region(stream: BinaryIO, offset: int, size: int) -> str:
        digest = hashlib.sha256()
        stream.seek(offset)
        remaining = size
        while remaining > 0:
            chunk = stream.read(min(remaining, 16 * 1024))
            if not chunk:
                break
            digest.update(chunk)
            remaining -= len(chunk)
        return digest.hexdigest()

    def _reject_forbidden_keys(self, value: Any, location: str) -> None:
        if isinstance(value, dict):
            for key, child in value.items():
                if key in self.FORBIDDEN_DSL_KEYS:
                    raise ValueError(f"forbidden protocol/Profile key '{key}' in {location}")
                self._reject_forbidden_keys(child, location)
        elif isinstance(value, list):
            for child in value:
                self._reject_forbidden_keys(child, location)

    def _component_mask(self, components: list[str]) -> int:
        mask = 0
        for component in components:
            try:
                index = self.component_types.index(component)
            except ValueError as error:
                raise ValueError(f"component has no stable bit: {component}") from error
            mask |= 1 << index
        return mask

    @staticmethod
    def _inside_project(project_root: Path, relative: str, label: str) -> Path:
        candidate = (project_root / relative).resolve()
        try:
            candidate.relative_to(project_root)
        except ValueError as error:
            raise ValueError(f"{label} escapes project directory: {relative}") from error
        return candidate

    @staticmethod
    def _required(mapping: Any, key: str) -> Any:
        if not isinstance(mapping, dict) or key not in mapping:
            raise ValueError(f"missing required key: {key}")
        return mapping[key]

    @staticmethod
    def _as_list(value: Any) -> list[Any]:
        if value is None:
            return []
        return value if isinstance(value, list) else [value]

    @staticmethod
    def _canonical_json(value: Any) -> bytes:
        return json.dumps(value, ensure_ascii=False, sort_keys=True, separators=(",", ":")).encode("utf-8")

    @staticmethod
    def _pretty_json(value: Any) -> str:
        return json.dumps(value, ensure_ascii=False, indent=2)

    @staticmethod
    def _pad4(data: bytes) -> bytes:
        return data + b"\0" * ((4 - len(data) % 4) % 4)

    @staticmethod
    def _align4(size: int) -> int:
        return size + ((4 - size % 4) % 4)

    @staticmethod
    def _crc32(data: bytes | bytearray) -> int:
        return zlib.crc32(data) & 0xFFFFFFFF


def _usage() -> str:
    return "usage: uipkg_tool.py build <project_dir> <output_dir> | validate <bundle>"


def main(argv: list[str]) -> int:
    if not argv:
        print(_usage(), file=sys.stderr)
        return 2
    repo_root = Path(__file__).resolve().parent.parent
    registry = repo_root / "docs" / "contracts" / "ui_semantic_registry_v1.yaml"
    tool = UiPackageTool(registry)
    command, *arguments = argv
    try:
        if command == "build":
            if len(arguments) != 2:
                raise ValueError("build requires <project_dir> <output_dir>")
            tool.build(arguments[0], arguments[1])
        elif command == "validate":
            if len(arguments) != 1:
                raise ValueError("validate requires <bundle>")
            print(UiPackageTool._pretty_json(tool.validate_bundle(arguments[0])))
        else:
            raise ValueError(f"unknown command: {command}")
    except (OSError, ValueError, KeyError) as error:
        print(f"ERROR: {error}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main(sys.argv[1:]))
