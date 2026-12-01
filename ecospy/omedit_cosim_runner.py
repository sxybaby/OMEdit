#!/usr/bin/env python3
"""Simulate or export SSP from OMEdit topology or Modelica source files with Nova."""

from __future__ import annotations

import argparse
from collections import deque
import csv
import hashlib
import importlib
import inspect
import json
import math
import os
import re
import shutil
import subprocess
import sys
import tempfile
import threading
import zipfile
from pathlib import Path
from xml.etree import ElementTree

_OMEDIT_ROOT = Path(__file__).resolve().parent.parent
_PROJECT_ROOT = _OMEDIT_ROOT.parent
_NOVA_ROOT = Path(os.environ.get("OMEDIT_NOVA723_ROOT", _PROJECT_ROOT / "nova723")).resolve()
for _path in (_NOVA_ROOT, _OMEDIT_ROOT):
    if str(_path) not in sys.path:
        sys.path.insert(0, str(_path))

_NOVA_PACKAGE_NAME = "nova_sim_py"
_nova_module = importlib.import_module(_NOVA_PACKAGE_NAME)
CoSimLib = getattr(_nova_module, "NovaLib")
CoSimSimulation = getattr(
    _nova_module,
    "NovaSimulation",
    getattr(_nova_module, "NovaEngine"),
)
SimulationListener = importlib.import_module(f"{_NOVA_PACKAGE_NAME}.NovaEngine").SimulationListener
CoSimSimulationStructure = getattr(_nova_module, "NovaSimulationStructure")
CoSimParameterSet = getattr(
    importlib.import_module(f"{_NOVA_PACKAGE_NAME}.NovaParameterSet"),
    "NovaParameterSet",
)


SCALAR_TYPE_ELEMENTS = {
    "Real", "Integer", "Boolean", "String", "Enumeration",
    "Float32", "Float64",
    "Int8", "UInt8", "Int16", "UInt16", "Int32", "UInt32", "Int64", "UInt64",
}
UNSUPPORTED_TYPE_ELEMENTS = {"Binary", "Clock"}
SKIPPED_PARAMETER_SUFFIXES = (".start", ".fixed", ".displayUnit")
MODELICA_BUILTIN_TYPES = {"Real", "Integer", "Boolean", "String"}
FMU_EXPORT_VERSION = "2.0"
FMU_EXPORT_TYPE = "cs"
FMU_EXPORT_PLATFORMS = ["dynamic"]
FMU_EXPORT_INCLUDE_RESOURCES = True
FMU_FAILURE_PATTERNS = (
    "LOG_ASSERT",
    "terminated by an assertion",
    "division leads to inf or nan",
    "failed at time",
    "is inf or nan",
)


class NativeOutputCapture:
    """Capture output written directly to stdout/stderr by native FMU libraries."""

    def __init__(self, max_lines: int = 200, echo: bool = False, echo_patterns: tuple[str, ...] = ()):
        self._lines = deque(maxlen=max_lines)
        self._old_fds: dict[int, int] = {}
        self._pipe_read = -1
        self._pipe_write = -1
        self._thread: threading.Thread | None = None
        self._echo = echo
        self._echo_patterns = echo_patterns

    def __enter__(self):
        sys.stdout.flush()
        sys.stderr.flush()
        self._pipe_read, self._pipe_write = os.pipe()
        self._old_fds = {fd: os.dup(fd) for fd in (1, 2)}
        os.dup2(self._pipe_write, 1)
        os.dup2(self._pipe_write, 2)
        os.close(self._pipe_write)
        self._pipe_write = -1
        self._thread = threading.Thread(target=self._read_output, daemon=True)
        self._thread.start()
        return self

    def __exit__(self, exc_type, exc_val, exc_tb):
        sys.stdout.flush()
        sys.stderr.flush()
        for fd, old_fd in self._old_fds.items():
            os.dup2(old_fd, fd)
            os.close(old_fd)
        self._old_fds.clear()
        if self._thread:
            self._thread.join(timeout=2.0)
            self._thread = None
        if self._pipe_read >= 0:
            try:
                os.close(self._pipe_read)
            except OSError:
                pass
            self._pipe_read = -1

    def _read_output(self):
        with os.fdopen(self._pipe_read, "r", encoding="utf-8", errors="replace") as output:
            self._pipe_read = -1
            for line in output:
                line = line.rstrip()
                if line:
                    self._lines.append(line)
                    if self._echo and (not self._echo_patterns or any(pattern in line for pattern in self._echo_patterns)):
                        self.debug(line)

    def tail(self) -> str:
        return "\n".join(self._lines)

    def has_failure(self) -> bool:
        return any(any(pattern in line for pattern in FMU_FAILURE_PATTERNS) for line in self._lines)

    def debug(self, message: str):
        text = message if message.endswith("\n") else f"{message}\n"
        old_stdout = self._old_fds.get(1)
        if old_stdout is not None:
            os.write(old_stdout, text.encode("utf-8", errors="replace"))
        else:
            print(message, flush=True)


def _strip_namespace(tag: str) -> str:
    return tag.rsplit("}", 1)[-1] if "}" in tag else tag


def _children(element, name: str):
    return [child for child in list(element) if _strip_namespace(child.tag) == name]


def _first_child(element, names: set[str]):
    for child in list(element):
        if _strip_namespace(child.tag) in names:
            return child
    return None


def _has_child(element, name: str) -> bool:
    return any(_strip_namespace(child.tag) == name for child in list(element))


def _load_model_description(fmu_path: Path):
    with zipfile.ZipFile(fmu_path) as archive:
        with archive.open("modelDescription.xml") as model_description:
            return ElementTree.parse(model_description).getroot()


def _file_sha256(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as file:
        for chunk in iter(lambda: file.read(1024 * 1024), b""):
            digest.update(chunk)
    return digest.hexdigest()


def _debug_print_command_output(command: list[str], label: str, max_lines: int = 80):
    if not shutil.which(command[0]):
        print(f"[cosim-debug] {label}: command not found: {command[0]}", flush=True)
        return
    try:
        completed = subprocess.run(command, text=True, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                                   timeout=10, check=False)
    except Exception as exc:
        print(f"[cosim-debug] {label}: failed to run {' '.join(command)}: {exc}", flush=True)
        return
    print(f"[cosim-debug] {label}: exit={completed.returncode}", flush=True)
    for line in completed.stdout.splitlines()[:max_lines]:
        print(f"[cosim-debug] {label}: {line}", flush=True)


def _debug_print_fmu_symbols(library_path: Path, library_name: str, model_identifier: str):
    if not shutil.which("nm"):
        print(f"[cosim-debug] symbols {library_name}: command not found: nm", flush=True)
        return
    try:
        completed = subprocess.run(["nm", "-D", str(library_path)], text=True, stdout=subprocess.PIPE,
                                   stderr=subprocess.STDOUT, timeout=10, check=False)
    except Exception as exc:
        print(f"[cosim-debug] symbols {library_name}: failed to run nm: {exc}", flush=True)
        return
    print(f"[cosim-debug] symbols {library_name}: exit={completed.returncode}", flush=True)
    patterns = (" fmi2", model_identifier)
    matched_lines = [
        line for line in completed.stdout.splitlines()
        if any(pattern and pattern in line for pattern in patterns)
    ]
    if not matched_lines:
        print(f"[cosim-debug] symbols {library_name}: no fmi2/modelIdentifier symbols matched", flush=True)
    for line in matched_lines[:80]:
        print(f"[cosim-debug] symbols {library_name}: {line}", flush=True)


def _debug_print_fmu_diagnostics(component_name: str, fmu_path: Path, variables: dict[str, dict[str, str]]):
    print(f"[cosim-debug] FMU diagnostics begin: component={component_name}", flush=True)
    try:
        print(f"[cosim-debug] FMU path: {fmu_path}", flush=True)
        print(f"[cosim-debug] FMU size: {fmu_path.stat().st_size}", flush=True)
        print(f"[cosim-debug] FMU sha256: {_file_sha256(fmu_path)}", flush=True)

        root = _load_model_description(fmu_path)
        co_simulation = _first_child(root, {"CoSimulation"})
        model_identifier = co_simulation.attrib.get("modelIdentifier", "") if co_simulation is not None else ""
        print(f"[cosim-debug] FMI version: {root.attrib.get('fmiVersion', '')}", flush=True)
        print(f"[cosim-debug] FMI modelName: {root.attrib.get('modelName', '')}", flush=True)
        print(f"[cosim-debug] FMI generationTool: {root.attrib.get('generationTool', '')}", flush=True)
        print(f"[cosim-debug] FMI guid: {root.attrib.get('guid', '')}", flush=True)
        print(f"[cosim-debug] FMI CoSimulation.modelIdentifier: {model_identifier}", flush=True)
        if co_simulation is not None:
            capability_keys = [
                "canHandleVariableCommunicationStepSize",
                "canInterpolateInputs",
                "canBeInstantiatedOnlyOncePerProcess",
                "canNotUseMemoryManagementFunctions",
                "needsExecutionTool",
            ]
            capabilities = ", ".join(f"{key}={co_simulation.attrib.get(key, '')}" for key in capability_keys)
            print(f"[cosim-debug] FMI CoSimulation capabilities: {capabilities}", flush=True)

        category_counts: dict[str, int] = {}
        for variable in variables.values():
            category = variable.get("type", "Unknown")
            category_counts[category] = category_counts.get(category, 0) + 1
        print(f"[cosim-debug] FMI variable count: {len(variables)} categories={category_counts}", flush=True)

        with zipfile.ZipFile(fmu_path) as archive:
            names = archive.namelist()
            binaries = [name for name in names if name.startswith("binaries/") and not name.endswith("/")]
            print(f"[cosim-debug] FMU binaries: {binaries}", flush=True)
            source_def = [name for name in names if name.endswith(".def")]
            print(f"[cosim-debug] FMU def files: {source_def}", flush=True)
            linux_shared_libraries = [name for name in binaries if "/linux64/" in name and name.endswith(".so")]
            with tempfile.TemporaryDirectory(prefix="omedit-cosim-fmu-") as tmp_dir:
                for library_name in linux_shared_libraries:
                    archive.extract(library_name, tmp_dir)
                    library_path = Path(tmp_dir) / library_name
                    print(f"[cosim-debug] FMU linux64 library: {library_name} size={library_path.stat().st_size}",
                          flush=True)
                    _debug_print_command_output(["ldd", str(library_path)], f"ldd {library_name}")
                    _debug_print_fmu_symbols(library_path, library_name, model_identifier)
    except Exception as exc:
        print(f"[cosim-debug] FMU diagnostics failed for {component_name}: {exc}", flush=True)
    print(f"[cosim-debug] FMU diagnostics end: component={component_name}", flush=True)


def _sanitize_identifier(name: str, fallback: str = "variable") -> str:
    result = re.sub(r"[^A-Za-z0-9_]", "_", name)
    result = re.sub(r"_+", "_", result)
    if not result:
        result = fallback
    if not (result[0].isalpha() or result[0] == "_"):
        result = f"_{result}"
    return result


def _unique_identifier(name: str, used_names: set[str]) -> str:
    candidate = _sanitize_identifier(name)
    unique = candidate
    index = 1
    while unique in used_names:
        unique = f"{candidate}_{index}"
        index += 1
    used_names.add(unique)
    return unique


def _omc_string(value: str | os.PathLike) -> str:
    text = os.fspath(value).replace("\\", "\\\\").replace('"', '\\"')
    return f'"{text}"'


def _omc_string_list(values: list[str]) -> str:
    return "{" + ",".join(_omc_string(value) for value in values) + "}"


def _omc_bool(value: bool) -> str:
    return "true" if value else "false"


def _component_needs_fmu_conversion(component: dict) -> bool:
    return component.get("source", "") == "native-model" or not component.get("fmuPath", "")


def _strip_modelica_comments(text: str) -> str:
    result = []
    index = 0
    in_string = False
    while index < len(text):
      char = text[index]
      next_char = text[index + 1] if index + 1 < len(text) else ""
      if in_string:
          result.append(char)
          if char == "\\" and next_char:
              result.append(next_char)
              index += 2
              continue
          if char == '"':
              in_string = False
          index += 1
      elif char == '"':
          in_string = True
          result.append(char)
          index += 1
      elif char == "/" and next_char == "/":
          while index < len(text) and text[index] not in "\r\n":
              index += 1
      elif char == "/" and next_char == "*":
          index += 2
          while index + 1 < len(text) and not (text[index] == "*" and text[index + 1] == "/"):
              index += 1
          index += 2
      else:
          result.append(char)
          index += 1
    return "".join(result)


def _split_top_level(text: str, separator: str = ";") -> list[str]:
    parts: list[str] = []
    current: list[str] = []
    depth = 0
    in_string = False
    for index, char in enumerate(text):
        previous = text[index - 1] if index else ""
        if char == '"' and previous != "\\":
            in_string = not in_string
        elif not in_string:
            if char in "({[":
                depth += 1
            elif char in ")}]" and depth > 0:
                depth -= 1
            elif char == separator and depth == 0:
                part = "".join(current).strip()
                if part:
                    parts.append(part)
                current = []
                continue
        current.append(char)
    part = "".join(current).strip()
    if part:
        parts.append(part)
    return parts


def _find_matching_paren(text: str, open_index: int) -> int:
    depth = 0
    in_string = False
    for index in range(open_index, len(text)):
        char = text[index]
        previous = text[index - 1] if index else ""
        if char == '"' and previous != "\\":
            in_string = not in_string
        elif not in_string:
            if char == "(":
                depth += 1
            elif char == ")":
                depth -= 1
                if depth == 0:
                    return index
    return -1


def _find_model_body(text: str, class_name: str) -> str:
    simple_name = class_name.rsplit(".", 1)[-1]
    pattern = re.compile(rf"\b(?:model|class|block)\s+{re.escape(simple_name)}\b")
    match = pattern.search(text)
    if not match:
        raise ValueError(f"Could not find model/class '{class_name}' in Modelica source.")
    end_pattern = re.compile(rf"\bend\s+{re.escape(simple_name)}\s*;")
    end_match = end_pattern.search(text, match.end())
    if not end_match:
        raise ValueError(f"Could not find 'end {simple_name};' in Modelica source.")
    return text[match.end():end_match.start()]


def _split_sections(model_body: str) -> tuple[str, str]:
    section_match = re.search(r"\b(?:initial\s+equation|equation|initial\s+algorithm|algorithm)\b", model_body)
    if not section_match:
        return model_body, ""
    return model_body[:section_match.start()], model_body[section_match.start():]


def _parse_modifier_values(modifier_text: str) -> dict[str, str]:
    parameters: dict[str, str] = {}
    for item in _split_top_level(modifier_text, ","):
        assignment = re.match(r"^\s*(?:final\s+|each\s+|replaceable\s+)*([A-Za-z_][A-Za-z0-9_.$]*)\s*=\s*(.+?)\s*$", item, re.S)
        if assignment:
            parameters[assignment.group(1)] = assignment.group(2).strip()
    return parameters


def _parse_component_statement(statement: str) -> list[dict]:
    statement = re.sub(r"^\s*(?:inner|outer|replaceable|final|protected|public)\s+", "", statement.strip())
    if re.match(r"^(?:parameter|constant)\b", statement):
        return []
    match = re.match(r"^(?:parameter|constant|input|output|flow|stream|discrete\s+)*([A-Za-z_][A-Za-z0-9_.$]*)\s+(.+)$", statement, re.S)
    if not match:
        return []
    class_name = match.group(1)
    if class_name in MODELICA_BUILTIN_TYPES or class_name.startswith("Modelica.SIunits.") or class_name.startswith("Modelica.Units."):
        return []
    declarators = _split_top_level(match.group(2), ",")
    components = []
    for declarator in declarators:
        declarator = declarator.strip()
        name_match = re.match(r"^([A-Za-z_][A-Za-z0-9_]*)", declarator)
        if not name_match:
            continue
        name = name_match.group(1)
        parameters: dict[str, str] = {}
        open_index = declarator.find("(", name_match.end())
        if open_index >= 0:
            close_index = _find_matching_paren(declarator, open_index)
            if close_index > open_index:
                parameters = _parse_modifier_values(declarator[open_index + 1:close_index])
        components.append({
            "name": name,
            "className": class_name,
            "parameters": parameters,
        })
    return components


def _parse_connections(equation_text: str) -> list[dict]:
    connections = []
    for match in re.finditer(r"\bconnect\s*\(", equation_text):
        open_index = equation_text.find("(", match.start())
        close_index = _find_matching_paren(equation_text, open_index)
        if close_index < 0:
            continue
        arguments = _split_top_level(equation_text[open_index + 1:close_index], ",")
        if len(arguments) == 2:
            connections.append({"from": arguments[0].strip(), "to": arguments[1].strip()})
    return connections


def _load_source_cache(cache_path: Path | None) -> dict[str, dict]:
    if cache_path is None or not cache_path.is_file():
        return {}
    with cache_path.open("r", encoding="utf-8") as cache_file:
        cache = json.load(cache_file)
    return {
        component.get("name", ""): component
        for component in cache.get("components", [])
        if component.get("name", "")
    }


def _build_topology_from_modelica(model_file: Path, class_name: str, source_cache: Path | None) -> dict:
    model_text = _strip_modelica_comments(model_file.read_text(encoding="utf-8"))
    declarations, equations = _split_sections(_find_model_body(model_text, class_name))
    cache_by_name = _load_source_cache(source_cache)

    components = []
    for statement in _split_top_level(declarations):
        for component in _parse_component_statement(statement):
            cached = dict(cache_by_name.get(component["name"], {}))
            cached["name"] = component["name"]
            cached.setdefault("className", component["className"])
            cached["parameters"] = component.get("parameters", {})
            if "source" not in cached:
                cached["source"] = "imported-fmu" if cached.get("fmuPath") else "native-model"
            if cached["source"] == "native-model" and not cached.get("moPath"):
                cached["moPath"] = str(model_file)
            components.append(cached)

    if not components:
        raise ValueError(f"No top-level components were parsed from {model_file}.")

    return {
        "modelName": class_name,
        "modelFile": str(model_file),
        "components": components,
        "connections": _parse_connections(equations),
    }


def _file_signature(path: Path) -> dict[str, int | str]:
    stat = path.stat()
    return {
        "path": str(path.resolve()),
        "mtime_ns": stat.st_mtime_ns,
        "size": stat.st_size,
    }


def _modelica_sources(component: dict) -> list[Path]:
    component_name = component.get("name", "")
    class_name = component.get("className", "")
    mo_path_text = str(component.get("moPath", "")).strip()
    if not mo_path_text:
        raise ValueError(
            f"Native component '{component_name}' ({class_name}) has no moPath. "
            "Save the COSIM model again so OMEdit can write the source Modelica path."
        )

    mo_path = Path(mo_path_text).expanduser()
    if not mo_path.is_file():
        raise FileNotFoundError(
            f"Native component '{component_name}' ({class_name}) moPath does not exist: {mo_path}"
        )
    return [mo_path.resolve()]


def _library_load_expression(class_name: str, modelica_source: Path) -> str | None:
    """Return a package-level load expression for classes from installed libraries."""
    if class_name.startswith("Modelica."):
        return "loadModel(Modelica)"
    return None


def _cache_key(component: dict, modelica_sources: list[Path], platforms: list[str], include_resources: bool) -> str:
    payload = {
        "className": component.get("className", ""),
        "modelicaSources": [_file_signature(source) for source in modelica_sources],
        "version": FMU_EXPORT_VERSION,
        "fmuType": FMU_EXPORT_TYPE,
        "platforms": platforms,
        "includeResources": include_resources,
    }
    serialized = json.dumps(payload, sort_keys=True, separators=(",", ":"))
    return hashlib.sha256(serialized.encode("utf-8")).hexdigest()


def _validate_fmi2_cs_fmu(fmu_path: Path):
    root = _load_model_description(fmu_path)
    if not _is_fmi2(root):
        raise ValueError(f"Generated FMU is not FMI 2.0: {fmu_path}")
    _validate_fmi2_model_description(root, fmu_path)


class MoToFmuConverter:
    def convert(self, component: dict, topology_path: Path, work_dir: Path) -> Path:
        raise NotImplementedError


class OMPythonMoToFmuConverter(MoToFmuConverter):
    def __init__(self, cache_dir: Path | None, force_rebuild: bool):
        self.cache_dir = cache_dir
        self.force_rebuild = force_rebuild
        self.platforms = FMU_EXPORT_PLATFORMS
        self.include_resources = FMU_EXPORT_INCLUDE_RESOURCES

    def convert(self, component: dict, topology_path: Path, work_dir: Path) -> Path:
        component_name = component.get("name", "")
        class_name = component.get("className", "")
        if not component_name:
            raise ValueError("Topology contains a native component without name.")
        if not class_name:
            raise ValueError(f"Native component '{component_name}' has no className.")

        modelica_sources = _modelica_sources(component)

        cache_root = self.cache_dir or topology_path.parent / ".cosim-cache"
        component_cache_dir = cache_root / _sanitize_identifier(component_name, "component")
        component_cache_dir.mkdir(parents=True, exist_ok=True)

        key = _cache_key(component, modelica_sources, self.platforms, self.include_resources)
        metadata_path = component_cache_dir / "metadata.json"
        cached_fmu_path = self._cached_fmu_path(metadata_path, key)
        if cached_fmu_path and not self.force_rebuild:
            print(f"using cached FMU {component_name}: {cached_fmu_path}")
            return cached_fmu_path

        print(f"converting native model {component_name}: {class_name}")
        fmu_path = self._build_fmu(component_cache_dir, modelica_sources, class_name, component_name)
        _validate_fmi2_cs_fmu(fmu_path)

        metadata = {
            "cacheKey": key,
            "fmuPath": str(fmu_path),
            "className": class_name,
            "version": FMU_EXPORT_VERSION,
            "fmuType": FMU_EXPORT_TYPE,
            "platforms": self.platforms,
            "includeResources": self.include_resources,
        }
        metadata_path.write_text(json.dumps(metadata, indent=2), encoding="utf-8")
        print(f"generated FMI 2.0 CS FMU {component_name}: {fmu_path}")
        return fmu_path

    def _cached_fmu_path(self, metadata_path: Path, cache_key: str) -> Path | None:
        if not metadata_path.is_file():
            return None
        try:
            metadata = json.loads(metadata_path.read_text(encoding="utf-8"))
        except json.JSONDecodeError:
            return None
        if metadata.get("cacheKey") != cache_key:
            return None
        fmu_path = Path(metadata.get("fmuPath", ""))
        if not fmu_path.is_file():
            return None
        _validate_fmi2_cs_fmu(fmu_path)
        return fmu_path.resolve()

    def _build_fmu(self, output_dir: Path, modelica_sources: list[Path], class_name: str, component_name: str) -> Path:
        file_name_prefix = _sanitize_identifier(f"{component_name}_{class_name.rsplit('.', 1)[-1]}", "model")
        expected_fmu_path = output_dir / f"{file_name_prefix}.fmu"
        if expected_fmu_path.exists():
            expected_fmu_path.unlink()

        session = self._create_ompython_session()
        build_result = ""
        error_string = ""
        try:
            for modelica_source in modelica_sources:
                load_expression = _library_load_expression(class_name, modelica_source) \
                    or f"loadFile({_omc_string(modelica_source)})"
                load_result = self._send_expression(session, load_expression)
                if load_result is not True and str(load_result).lower() != "true":
                    error_string = self._get_error_string(session)
                    raise RuntimeError(
                        f"{load_expression} failed for {modelica_source} while converting {class_name}.\n"
                        f"OMPython result: {load_result!r}\n"
                        f"OMC errors:\n{error_string}"
                    )

            self._send_expression(session, f"cd({_omc_string(output_dir)})")
            build_expression = (
                "buildModelFMU("
                f"{class_name}, "
                f"{_omc_string(FMU_EXPORT_VERSION)}, "
                f"{_omc_string(FMU_EXPORT_TYPE)}, "
                f"{_omc_string(file_name_prefix)}, "
                f"{_omc_string_list(self.platforms)}, "
                f"{_omc_bool(self.include_resources)}"
                ")"
            )
            build_result = self._send_expression(session, build_expression)
            error_string = self._get_error_string(session)
        finally:
            self._close_ompython_session(session)

        if error_string.strip():
            print(error_string.strip())

        result_path = Path(build_result).expanduser() if isinstance(build_result, str) and build_result else None
        if result_path and not result_path.is_absolute():
            result_path = output_dir / result_path
        if result_path and result_path.is_file():
            return result_path.resolve()

        if expected_fmu_path.is_file():
            return expected_fmu_path.resolve()

        generated_fmus = sorted(output_dir.glob("*.fmu"), key=lambda path: path.stat().st_mtime_ns, reverse=True)
        if generated_fmus:
            return generated_fmus[0].resolve()

        raise RuntimeError(
            f"buildModelFMU finished for {class_name}, but no FMU was produced in {output_dir}.\n"
            f"loaded Modelica sources:\n"
            f"{os.linesep.join(str(source) for source in modelica_sources)}\n"
            f"OMPython result: {build_result!r}\n"
            f"OMC errors:\n{error_string.strip()}"
        )

    def _create_ompython_session(self):
        try:
            ompython = importlib.import_module("OMPython")
            session_type = getattr(ompython, "OMCSessionZMQ")
        except (ImportError, AttributeError) as exc:
            raise RuntimeError(
                "Could not import OMPython. Install the OMPython package in the Python "
                "environment used by OMEdit COSIM, then retry MO to FMU conversion."
            ) from exc
        return session_type()

    def _send_expression(self, session, expression: str):
        return session.sendExpression(expression)

    def _get_error_string(self, session) -> str:
        error_string = self._send_expression(session, "getErrorString()")
        return str(error_string or "")

    def _close_ompython_session(self, session):
        try:
            session.sendExpression("quit()")
        except Exception:
            pass


def _create_mo_to_fmu_converter(args: argparse.Namespace, topology_path: Path, work_dir: Path) -> MoToFmuConverter:
    if args.mo_converter not in {"ompython", "omc"}:
        raise ValueError(f"Unsupported MO to FMU converter '{args.mo_converter}'.")
    cache_dir = Path(args.fmu_cache_dir).resolve() if args.fmu_cache_dir else None
    return OMPythonMoToFmuConverter(cache_dir, args.force_rebuild_fmu)


def _resolve_component_fmus(components: list[dict], topology_path: Path, work_dir: Path, args: argparse.Namespace):
    converter: MoToFmuConverter | None = None
    for component in components:
        if not _component_needs_fmu_conversion(component):
            continue
        if converter is None:
            converter = _create_mo_to_fmu_converter(args, topology_path, work_dir)
        fmu_path = converter.convert(component, topology_path, work_dir)
        component["fmuPath"] = str(fmu_path)
        if not component.get("source"):
            component["source"] = "native-model"


def _is_csv_number(value: str) -> bool:
    if value == "":
        return True
    try:
        float(value)
    except ValueError:
        return False
    return True


def _split_cosim_csv_row(line: str) -> list[str]:
    fields = []
    field = []
    bracket_depth = 0
    for char in line.rstrip("\r\n"):
        if char == "[":
            bracket_depth += 1
        elif char == "]" and bracket_depth > 0:
            bracket_depth -= 1
        if char == "," and bracket_depth == 0:
            fields.append("".join(field).strip())
            field = []
        else:
            field.append(char)
    fields.append("".join(field).strip())
    return fields


def _default_omedit_plot_result_file(result_file: Path) -> Path:
    return result_file.with_name(f"{result_file.stem}_omedit_plot{result_file.suffix}")


def _write_csv_for_omedit(result_file: Path, plot_result_file: Path):
    """Write an OMEdit/OMPlot-compatible numeric CSV copy without changing the raw COSIM result."""
    if result_file == plot_result_file:
        raise RuntimeError("COSIM raw result file and OMEdit plot result file must be different.")

    with result_file.open("r", encoding="utf-8") as csv_input:
        rows = [_split_cosim_csv_row(line) for line in csv_input]

    if not rows:
        raise RuntimeError(f"COSIM CSV result is empty: {result_file}")

    header = [column.strip() for column in rows[0]]
    if not header:
        raise RuntimeError(f"COSIM CSV result has no header: {result_file}")

    normalized_rows = []
    for row in rows[1:]:
        normalized_rows.append(row + [""] * (len(header) - len(row)))

    columns_to_keep = []
    for column_index, column_name in enumerate(header):
        if not column_name:
            continue
        if column_name.endswith("[STR]"):
            continue
        if all(_is_csv_number(row[column_index].strip()) for row in normalized_rows):
            columns_to_keep.append(column_index)

    if not any(header[column_index] == "time" for column_index in columns_to_keep):
        raise RuntimeError(f"COSIM CSV result does not contain a numeric time column: {result_file}")

    plot_result_file.parent.mkdir(parents=True, exist_ok=True)
    with plot_result_file.open("w", newline="", encoding="utf-8") as csv_output:
        writer = csv.writer(csv_output, lineterminator="\n")
        writer.writerow([header[column_index] for column_index in columns_to_keep])
        for row in normalized_rows:
            writer.writerow([row[column_index].strip() for column_index in columns_to_keep])


def _category_for_type(fmi_type: str, has_dimensions: bool = False) -> str | None:
    if has_dimensions:
        return "Vector"
    if fmi_type in {"Real", "Float32", "Float64"}:
        return "Real"
    if fmi_type in {"Integer", "Enumeration"} or re.fullmatch(r"U?Int(8|16|32|64)", fmi_type):
        return "Integer"
    if fmi_type == "Boolean":
        return "Boolean"
    if fmi_type == "String":
        return "String"
    if fmi_type == "Vector":
        return "Vector"
    return None


def _is_parameter(variable: dict[str, str]) -> bool:
    return variable.get("causality") in {"parameter", "structuralParameter"} \
        or variable.get("variability") == "parameter"


def _read_declared_types(root) -> dict[str, str]:
    declared_types: dict[str, str] = {}
    for type_definitions in _children(root, "TypeDefinitions"):
        for simple_type in _children(type_definitions, "SimpleType"):
            name = simple_type.attrib.get("name", "")
            type_element = _first_child(simple_type, {"Real", "Integer", "Boolean", "String", "Enumeration"})
            if name and type_element is not None:
                declared_types[name] = _strip_namespace(type_element.tag)
    return declared_types


def _is_co_simulation(root) -> bool:
    fmi_version = root.attrib.get("fmiVersion", "")
    if fmi_version.startswith("1."):
        implementation = _first_child(root, {"Implementation"})
        if implementation is None:
            return False
        return _first_child(implementation, {
            "CoSimulation_StandAlone",
            "CoSimulation_Standalone",
            "CoSimulation_Tool",
        }) is not None
    return _first_child(root, {"CoSimulation"}) is not None


def _is_fmi2(root) -> bool:
    fmi_version = root.attrib.get("fmiVersion", "")
    return fmi_version == "2.0" or fmi_version.startswith("2.0.")


def _validate_fmi2_model_description(root, fmu_path: Path):
    if not _is_fmi2(root):
        return
    if not root.attrib.get("modelName", ""):
        raise ValueError(f"Invalid FMI 2.0 FMU: missing fmiModelDescription.modelName: {fmu_path}")
    if not root.attrib.get("guid", ""):
        raise ValueError(f"Invalid FMI 2.0 FMU: missing fmiModelDescription.guid: {fmu_path}")
    co_simulation = _first_child(root, {"CoSimulation"})
    if co_simulation is None:
        raise ValueError(f"FMU is not an FMI 2.0 Co-Simulation FMU: {fmu_path}")
    if not co_simulation.attrib.get("modelIdentifier", ""):
        raise ValueError(f"Invalid FMI 2.0 Co-Simulation FMU: missing CoSimulation.modelIdentifier: {fmu_path}")
    if _first_child(root, {"ModelVariables"}) is None:
        raise ValueError(f"Invalid FMI 2.0 FMU: missing ModelVariables: {fmu_path}")
    if _first_child(root, {"ModelStructure"}) is None:
        raise ValueError(f"Invalid FMI 2.0 FMU: missing ModelStructure: {fmu_path}")


def _make_variable(name: str, fmi_type: str, causality: str = "", variability: str = "",
                   start: str = "", has_dimensions: bool = False) -> dict[str, str]:
    category = _category_for_type(fmi_type, has_dimensions)
    return {
        "name": name,
        "type": category or "Unsupported",
        "fmi_type": fmi_type,
        "causality": causality,
        "variability": variability,
        "start": start,
    }


def _read_fmu_variable_list(fmu_path: Path) -> list[dict[str, str]]:
    root = _load_model_description(fmu_path)
    _validate_fmi2_model_description(root, fmu_path)
    if not _is_co_simulation(root):
        raise ValueError(f"FMU is not a Co-Simulation FMU: {fmu_path}")

    fmi_version = root.attrib.get("fmiVersion", "")
    declared_types = _read_declared_types(root)
    variable_list: list[dict[str, str]] = []
    for model_variables in _children(root, "ModelVariables"):
        if fmi_version.startswith("3."):
            for variable_element in list(model_variables):
                name = variable_element.attrib.get("name", "")
                if not name:
                    continue
                variable_list.append(_make_variable(
                    name=name,
                    fmi_type=_strip_namespace(variable_element.tag),
                    causality=variable_element.attrib.get("causality", ""),
                    variability=variable_element.attrib.get("variability", ""),
                    start=variable_element.attrib.get("start", ""),
                    has_dimensions=_has_child(variable_element, "Dimension"),
                ))
        else:
            for scalar_variable in _children(model_variables, "ScalarVariable"):
                name = scalar_variable.attrib.get("name", "")
                if not name:
                    continue
                type_element = _first_child(scalar_variable, SCALAR_TYPE_ELEMENTS | {"Vector"} | UNSUPPORTED_TYPE_ELEMENTS)
                if type_element is None:
                    continue
                fmi_type = _strip_namespace(type_element.tag)
                declared_type = type_element.attrib.get("declaredType", "")
                if declared_type in declared_types:
                    fmi_type = declared_types[declared_type]
                variable_list.append(_make_variable(
                    name=name,
                    fmi_type=fmi_type,
                    causality=scalar_variable.attrib.get("causality", "local" if _is_fmi2(root) else ""),
                    variability=scalar_variable.attrib.get("variability", "continuous" if _is_fmi2(root) else ""),
                    start=type_element.attrib.get("start", ""),
                ))
    return variable_list


def _add_variable_alias(variables: dict[str, dict[str, str]], alias: str, variable: dict[str, str]):
    if alias and alias not in variables:
        variables[alias] = variable


def _read_fmu_variables(fmu_path: Path) -> dict[str, dict[str, str]]:
    variable_list = _read_fmu_variable_list(fmu_path)
    variables: dict[str, dict[str, str]] = {}
    for variable in variable_list:
        _add_variable_alias(variables, variable["name"], variable)
        _add_variable_alias(variables, _sanitize_identifier(variable["name"]), variable)

    used_names: set[str] = set()
    wrapper_order = [
        [v for v in variable_list if v.get("causality") == "input" and not _is_parameter(v)],
        [v for v in variable_list if v.get("causality") == "output"],
        [v for v in variable_list if _is_parameter(v)],
    ]
    for group in wrapper_order:
        for variable in group:
            if variable["type"] == "Unsupported":
                continue
            _add_variable_alias(variables, _unique_identifier(variable["name"], used_names), variable)
    return variables


def _endpoint_parts(endpoint: str) -> tuple[str, str]:
    component, separator, variable = endpoint.partition(".")
    if not separator or not component or not variable:
        raise ValueError(f"Invalid endpoint '{endpoint}'. Expected 'component.variable'.")
    return component, variable


def _parameter_identifier(component: str, parameter: str) -> str:
    return f"{component}::{parameter}"


def _convert_value(value: str, fmi_type: str):
    text = str(value).strip()
    if fmi_type == "Real":
        return float(text)
    if fmi_type == "Integer":
        return int(text)
    if fmi_type == "Boolean":
        lowered = text.lower()
        if lowered in {"true", "1"}:
            return True
        if lowered in {"false", "0"}:
            return False
        raise ValueError(f"Invalid Boolean value '{value}'.")
    if fmi_type == "String":
        if len(text) >= 2 and text[0] == '"' and text[-1] == '"':
            return text[1:-1]
        return text
    raise ValueError(f"Unsupported parameter type '{fmi_type}'.")


def _add_parameter(parameter_set: CoSimParameterSet, name: str, value, fmi_type: str):
    if fmi_type == "Real":
        parameter_set.add_real(name, value)
    elif fmi_type == "Integer":
        parameter_set.add_int(name, value)
    elif fmi_type == "Boolean":
        parameter_set.add_bool(name, value)
    elif fmi_type == "String":
        parameter_set.add_string(name, value)
    else:
        raise ValueError(f"Unsupported parameter type '{fmi_type}'.")


def _connection_type(connection: dict, variables_by_component: dict[str, dict[str, dict[str, str]]]) -> str:
    from_component, from_variable = _endpoint_parts(connection["from"])
    to_component, to_variable = _endpoint_parts(connection["to"])
    try:
        source_type = variables_by_component[from_component][from_variable]["type"]
    except KeyError as exc:
        raise KeyError(f"Connection source '{connection['from']}' was not found in FMU variables.") from exc
    try:
        sink_type = variables_by_component[to_component][to_variable]["type"]
    except KeyError as exc:
        raise KeyError(f"Connection sink '{connection['to']}' was not found in FMU variables.") from exc
    if source_type != sink_type:
        source_fmi_type = variables_by_component[from_component][from_variable].get("fmi_type", source_type)
        sink_fmi_type = variables_by_component[to_component][to_variable].get("fmi_type", sink_type)
        raise TypeError(f"Connection type mismatch: {connection['from']} is {source_fmi_type}/{source_type}, "
                        f"but {connection['to']} is {sink_fmi_type}/{sink_type}.")
    if source_type == "Unsupported":
        source_fmi_type = variables_by_component[from_component][from_variable].get("fmi_type", source_type)
        raise ValueError(f"Unsupported connection variable type for '{connection['from']}': {source_fmi_type}.")
    return source_type


def _resolve_endpoint(endpoint: str, variables_by_component: dict[str, dict[str, dict[str, str]]]) -> tuple[str, dict[str, str]]:
    component, variable = _endpoint_parts(endpoint)
    try:
        return component, variables_by_component[component][variable]
    except KeyError as exc:
        raise KeyError(f"Endpoint '{endpoint}' was not found in FMU variables.") from exc


def _make_connection(structure: CoSimSimulationStructure, connection: dict,
                     variables_by_component: dict[str, dict[str, dict[str, str]]]) -> tuple[str, str]:
    left_component, left_variable = _resolve_endpoint(connection["from"], variables_by_component)
    right_component, right_variable = _resolve_endpoint(connection["to"], variables_by_component)
    if left_variable.get("causality") == "input" and right_variable.get("causality") == "output":
        connection = {"from": connection["to"], "to": connection["from"]}
    source_component, source_variable = _resolve_endpoint(connection["from"], variables_by_component)
    sink_component, sink_variable = _resolve_endpoint(connection["to"], variables_by_component)
    fmi_type = _connection_type(connection, variables_by_component)
    source = f"{source_component}::{source_variable['name']}"
    sink = f"{sink_component}::{sink_variable['name']}"
    if fmi_type == "Real":
        structure.make_real_connection(source, sink)
    elif fmi_type == "Integer":
        structure.make_int_connection(source, sink)
    elif fmi_type == "Boolean":
        structure.make_bool_connection(source, sink)
    elif fmi_type == "String":
        structure.make_string_connection(source, sink)
    elif fmi_type == "Vector":
        structure.make_vector_connection(source, sink)
    else:
        raise ValueError(f"Unsupported connection type '{fmi_type}'.")
    return source, sink


def _validate_strong_coupling(variables_by_component: dict[str, dict[str, dict[str, str]]],
                              connections: set[tuple[str, str]]):
    force_sources = []
    velocity_sources = []
    for name, variables in variables_by_component.items():
        real_ports = {variable["name"] for variable in variables.values() if variable["type"] == "Real"}
        if {"F", "V_input"} <= real_ports:
            force_sources.append(name)
        if {"V", "F_input"} <= real_ports:
            velocity_sources.append(name)

    if len(force_sources) != 1 or len(velocity_sources) != 1 or force_sources == velocity_sources:
        raise ValueError("Strong coupling requires one FMU with Real ports F and V_input "
                         "and a separate FMU with Real ports V and F_input.")

    force, velocity = force_sources[0], velocity_sources[0]
    for source, output, sink, input_port in ((force, "F", velocity, "F_input"),
                                             (velocity, "V", force, "V_input")):
        if (variables_by_component[source][output]["causality"] != "output"
                or variables_by_component[sink][input_port]["causality"] != "input"
                or (f"{source}::{output}", f"{sink}::{input_port}") not in connections):
            raise ValueError(f"Strong coupling requires a connection from Real output {source}.{output} "
                             f"to Real input {sink}.{input_port}.")


def _add_parameter_set_to_structure(structure: CoSimSimulationStructure, name: str, parameter_set: CoSimParameterSet):
    structure.add_parameter_set(name, parameter_set)


def _build_parameter_set(components: list[dict], variables_by_component: dict[str, dict[str, dict[str, str]]]):
    parameter_set = CoSimParameterSet()
    count = 0
    for component in components:
        component_name = component["name"]
        variables = variables_by_component[component_name]
        for parameter_name, value in component.get("parameters", {}).items():
            if parameter_name.endswith(SKIPPED_PARAMETER_SUFFIXES):
                print(f"warning: skipping unsupported GUI modifier parameter {component_name}.{parameter_name}")
                continue
            if str(value).strip() == "":
                print(f"warning: skipping empty parameter {component_name}.{parameter_name}")
                continue
            if parameter_name not in variables:
                print(f"warning: skipping unknown parameter {component_name}.{parameter_name}")
                continue
            variable = variables[parameter_name]
            fmi_type = variable["type"]
            if fmi_type in {"Unsupported", "Vector"}:
                print(f"warning: skipping unsupported parameter {component_name}.{parameter_name} "
                      f"of FMI type {variable.get('fmi_type', fmi_type)}")
                continue
            converted_value = _convert_value(value, fmi_type)
            _add_parameter(parameter_set, _parameter_identifier(component_name, variable["name"]), converted_value, fmi_type)
            count += 1
    return parameter_set, count


def _validate_components(components: list[dict]):
    if not components:
        raise ValueError("Topology has no components.")
    for component in components:
        name = component.get("name", "")
        fmu_path = component.get("fmuPath", "")
        if not name:
            raise ValueError("Topology contains a component without name.")
        if not fmu_path:
            raise ValueError(f"Component '{name}' has no fmuPath after MO to FMU resolution.")
        if not Path(fmu_path).is_file():
            raise FileNotFoundError(f"FMU file for component '{name}' does not exist: {fmu_path}")


class ProgressListener(SimulationListener):
    def __init__(self, start, stop, notify):
        self.start = start
        self.duration = stop - start
        self.time = start
        self.percent = -1
        self.notify = notify

    def report(self, time):
        if not math.isfinite(time):
            return
        self.time = time
        fraction = (time - self.start) / self.duration
        percent = min(99, int(100 * max(0.0, min(1.0, fraction))))
        if percent > self.percent:
            self.percent = percent
            self.notify(time, percent)

    def post(self, info):
        self.report(info.time)


def run(args: argparse.Namespace, on_progress=None) -> int:
    """Call on_progress(simulation_time, percent) on progress changes and after results are written."""
    algorithm = getattr(args, "algorithm", "fixed_step")
    engine_options = {}
    if algorithm != "fixed_step":
        if "algorithm" not in inspect.signature(CoSimSimulation).parameters:
            raise RuntimeError(f"Nova at {_NOVA_ROOT} does not support {algorithm}. "
                               "Set OMEDIT_NOVA723_ROOT to a Nova build with algorithm support.")
        engine_options["algorithm"] = algorithm

    topology_path = Path(args.topology).resolve() if args.topology else None
    result_file = Path(args.result_file).resolve()
    plot_result_file = Path(args.plot_result_file).resolve() if args.plot_result_file \
        else _default_omedit_plot_result_file(result_file)
    result_file.parent.mkdir(parents=True, exist_ok=True)

    if args.model_file:
        if not args.class_name:
            raise ValueError("--class-name is required when --model-file is used.")
        model_file = Path(args.model_file).resolve()
        source_cache = Path(args.source_cache).resolve() if args.source_cache else topology_path
        topology = _build_topology_from_modelica(model_file, args.class_name, source_cache)
        topology_path = source_cache or model_file
    elif topology_path:
        with topology_path.open("r", encoding="utf-8") as topology_file:
            topology = json.load(topology_file)
    else:
        raise ValueError("Either --topology or --model-file must be provided.")

    components = topology.get("components", [])
    connections = topology.get("connections", [])
    if not connections:
        print("warning: no Modelica connect() equations were found for COSIM.")
    _resolve_component_fmus(components, topology_path, result_file.parent, args)
    _validate_components(components)

    if algorithm == "gauss_seidel":
        order = [component["name"] for component in components]
        engine_options["algorithm"] = {"type": algorithm, "order": order}

    CoSimLib.set_log_level(args.log_level)
    print(f"COSIM topology: {topology_path}")
    print(f"COSIM result: {result_file}")
    print(f"COSIM plot result: {plot_result_file}")
    print(f"COSIM step size: {args.step_size}")
    print(f"[cosim-debug] Python executable: {sys.executable}", flush=True)
    print(f"[cosim-debug] Python version: {sys.version.replace(os.linesep, ' ')}", flush=True)
    print(f"[cosim-debug] Nova root: {_NOVA_ROOT}", flush=True)
    print(f"[cosim-debug] OMEdit root: {_OMEDIT_ROOT}", flush=True)
    print(f"[cosim-debug] components={len(components)} connections={len(connections)} "
          f"start={args.start_time} stop={args.stop_time} step={args.step_size}", flush=True)

    variables_by_component: dict[str, dict[str, dict[str, str]]] = {}
    print("[cosim-debug] creating Nova simulation structure", flush=True)
    with CoSimSimulationStructure() as structure:
        print("[cosim-debug] Nova simulation structure entered", flush=True)
        for component in components:
            component_name = component["name"]
            fmu_path = str(Path(component["fmuPath"]).resolve())
            variables_by_component[component_name] = _read_fmu_variables(Path(fmu_path))
            _debug_print_fmu_diagnostics(component_name, Path(fmu_path), variables_by_component[component_name])
            print(f"adding model {component_name}: {fmu_path}")
            native_output = NativeOutputCapture()
            print(f"[cosim-debug] add_model begin: {component_name}", flush=True)
            with native_output:
                model_added = structure.add_model(component_name, fmu_path)
            print(f"[cosim-debug] add_model end: {component_name} result={model_added}", flush=True)
            if native_output.tail():
                print(f"[cosim-debug] add_model native output tail for {component_name}:\n{native_output.tail()}",
                      flush=True)
            if model_added is False:
                message = f"Nova failed to add model {component_name}: {fmu_path}"
                if native_output.tail():
                    message += "\n" + native_output.tail()
                raise RuntimeError(message)

        resolved_connections = set()
        for connection in connections:
            print(f"connecting {connection['from']} -> {connection['to']}")
            print(f"[cosim-debug] connection begin: {connection['from']} -> {connection['to']}", flush=True)
            resolved_connections.add(_make_connection(structure, connection, variables_by_component))
            print(f"[cosim-debug] connection end: {connection['from']} -> {connection['to']}", flush=True)
        if algorithm == "strong_coupling":
            _validate_strong_coupling(variables_by_component, resolved_connections)

        parameter_set, parameter_count = _build_parameter_set(components, variables_by_component)
        try:
            if parameter_count:
                print(f"[cosim-debug] add parameter set begin: count={parameter_count}", flush=True)
                _add_parameter_set_to_structure(structure, "omedit", parameter_set)
                parameter_set_name = "omedit"
                print(f"added parameter set 'omedit' with {parameter_count} values")
                print("[cosim-debug] add parameter set end", flush=True)
            else:
                parameter_set_name = None
                print("no parameter overrides")

            native_output = NativeOutputCapture(
                echo=True,
                echo_patterns=("fmi2Terminate", "fmi2FreeInstance", *FMU_FAILURE_PATTERNS),
            )
            print("[cosim-debug] simulation native block begin", flush=True)
            with native_output:
                native_output.debug("[cosim-debug] simulation constructor begin")
                with CoSimSimulation(structure=structure, step_size=args.step_size, **engine_options) as simulation:
                    native_output.debug("[cosim-debug] simulation constructor/context entered")
                    native_output.debug(f"[cosim-debug] add_csv_writer begin: {result_file}")
                    simulation.add_csv_writer(str(result_file))
                    native_output.debug("[cosim-debug] add_csv_writer end")
                    native_output.debug(f"[cosim-debug] init begin: start={args.start_time} "
                                        f"parameter_set={parameter_set_name}")
                    init_ok = simulation.init(start_time=args.start_time, parameter_set=parameter_set_name)
                    native_output.debug(f"[cosim-debug] init end: result={init_ok}")
                    if not init_ok:
                        raise RuntimeError("Nova simulation initialization failed.")
                    native_output.debug(f"COSIM algorithm: {algorithm}")
                    if algorithm == "gauss_seidel":
                        native_output.debug(f"COSIM FMU order: {', '.join(order)}")
                    native_output.debug(f"[cosim-debug] step_until begin: stop={args.stop_time}")
                    def publish_progress(time, percent):
                        native_output.debug(f"COSIM progress: {percent}")
                        if on_progress is not None:
                            on_progress(time, percent)

                    progress = ProgressListener(args.start_time, args.stop_time, publish_progress)
                    if math.isfinite(progress.duration) and progress.duration > 0:
                        simulation.add_listener("omedit-progress", progress)
                        progress.report(args.start_time)
                    simulation.step_until(args.stop_time)
                    native_output.debug(f"[cosim-debug] step_until end: stop={args.stop_time}")
                    native_output.debug("[cosim-debug] terminate begin")
                    simulation.terminate()
                    native_output.debug("[cosim-debug] terminate end")
                native_output.debug("[cosim-debug] simulation context exited")
            print("[cosim-debug] simulation native block end", flush=True)
            if native_output.tail():
                print(f"[cosim-debug] simulation native output tail:\n{native_output.tail()}", flush=True)
            if native_output.has_failure():
                raise RuntimeError("FMU reported errors during Nova simulation:\n" + native_output.tail())
            print(f"[cosim-debug] raw result exists={result_file.exists()} "
                  f"size={result_file.stat().st_size if result_file.exists() else 0}", flush=True)
            print(f"[cosim-debug] OMEdit plot CSV write begin: {plot_result_file}", flush=True)
            _write_csv_for_omedit(result_file, plot_result_file)
            print(f"[cosim-debug] OMEdit plot CSV write end: exists={plot_result_file.exists()} "
                  f"size={plot_result_file.stat().st_size if plot_result_file.exists() else 0}", flush=True)
        finally:
            print("[cosim-debug] parameter set free begin", flush=True)
            parameter_set.free()
            print("[cosim-debug] parameter set free end", flush=True)

    print("[cosim-debug] Nova simulation structure exited", flush=True)
    if on_progress is not None:
        on_progress(progress.time, 100)
    print("COSIM simulation finished successfully.")
    return 0


def export_ssp(args: argparse.Namespace) -> int:
    """Export through Nova without creating or running a simulation engine."""
    if not callable(getattr(CoSimSimulationStructure, "export_ssp", None)):
        raise RuntimeError(f"Nova at {_NOVA_ROOT} does not support SSP export. "
                           "Set OMEDIT_NOVA723_ROOT to a Nova build with SSP export support.")
    output_path = Path(args.export_ssp).resolve()
    if output_path.suffix.lower() != ".ssp":
        raise ValueError("SSP export requires a .ssp output path.")
    topology_path = Path(args.topology).resolve() if args.topology else None
    if args.model_file:
        if not args.class_name:
            raise ValueError("--class-name is required when --model-file is used.")
        model_file = Path(args.model_file).resolve()
        source_cache = Path(args.source_cache).resolve() if args.source_cache else topology_path
        if source_cache is None:
            source_cache = model_file.with_name(f"{args.class_name}.cosim.json")
        topology = _build_topology_from_modelica(model_file, args.class_name, source_cache)
        topology_path = source_cache if source_cache.is_file() else model_file
    elif topology_path:
        with topology_path.open("r", encoding="utf-8") as topology_file:
            topology = json.load(topology_file)
    else:
        raise ValueError("Either --topology or --model-file must be provided.")

    components = topology.get("components", [])
    # Nova currently rejects parameter sets; do not silently drop Modelica modifiers.
    if any(component.get("parameters") for component in components):
        raise ValueError("SSP export does not yet support component parameter overrides.")
    output_path.parent.mkdir(parents=True, exist_ok=True)
    _resolve_component_fmus(components, topology_path, output_path.parent, args)
    _validate_components(components)
    CoSimLib.set_log_level(args.log_level)
    with CoSimSimulationStructure() as structure:
        variables_by_component = {}
        for component in components:
            name = component["name"]
            fmu_path = Path(component["fmuPath"]).resolve()
            variables_by_component[name] = _read_fmu_variables(fmu_path)
            if structure.add_model(name, str(fmu_path)) is False:
                raise RuntimeError(f"Nova failed to add model {name}: {fmu_path}")
        for connection in topology.get("connections", []):
            _make_connection(structure, connection, variables_by_component)
        structure.export_ssp(output_path)
    print(f"COSIM SSP: {output_path}", flush=True)
    return 0


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--topology")
    parser.add_argument("--model-file")
    parser.add_argument("--class-name")
    parser.add_argument("--source-cache")
    parser.add_argument("--export-ssp", metavar="PATH", help="Export an SSP package without running a simulation.")
    parser.add_argument("--start-time", type=float)
    parser.add_argument("--stop-time", type=float)
    parser.add_argument("--step-size", type=float)
    parser.add_argument("--algorithm", choices=("fixed_step", "gauss_seidel", "strong_coupling"), default="fixed_step")
    parser.add_argument("--result-file")
    parser.add_argument("--plot-result-file")
    parser.add_argument("--log-level", default="info")
    parser.add_argument("--mo-converter", default="ompython")
    parser.add_argument("--fmu-cache-dir")
    parser.add_argument("--force-rebuild-fmu", action="store_true")
    args = parser.parse_args()
    if args.export_ssp is None:
        required = ("start_time", "stop_time", "step_size", "result_file")
        missing = ["--" + name.replace("_", "-") for name in required if getattr(args, name) is None]
        if missing:
            parser.error(f"the following arguments are required: {', '.join(missing)}")
    try:
        return export_ssp(args) if args.export_ssp is not None else run(args)
    except Exception as exc:
        print(f"error: {exc}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    raise SystemExit(main())
