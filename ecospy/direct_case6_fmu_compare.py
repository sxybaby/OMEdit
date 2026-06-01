#!/usr/bin/env python3
"""Run case6 by directly connecting two FMUs and compare fmu1.c_spring values."""

from __future__ import annotations

import argparse
import csv
import json
import math
import sys
from pathlib import Path

THIS_DIR = Path(__file__).resolve().parent
REPO_ROOT = THIS_DIR.parent
sys.path.insert(0, str(REPO_ROOT))

from ecospy.omedit_cosim_runner import (  # noqa: E402
    CoSimLib,
    CoSimParameterSet,
    CoSimSimulation,
    CoSimSimulationStructure,
    _build_parameter_set,
    _make_connection,
    _read_fmu_variables,
    _write_csv_for_omedit,
)


DEFAULT_FMU1 = Path("/home/cai/project/测试案例库/case6/fmu1.fmu")
DEFAULT_FMU2 = Path("/home/cai/mo/.cosim-cache/fmu_2/fmu_2_fmu2.fmu")
DEFAULT_OUTPUT_DIR = Path("/tmp/OpenModelica_cai/OMEdit/case6_direct_fmu_compare")
COMPARE_SIGNALS = [
    "fmu1_FMU::c_spring[REAL]",
    "fmu_2::c_spring[REAL]",
    *[f"fmu1_FMU::v{i}[REAL]" for i in range(1, 11)],
    *[f"fmu_2::v{i}[REAL]" for i in range(1, 11)],
    *[f"fmu1_FMU::f{i}[REAL]" for i in range(1, 11)],
    *[f"fmu_2::f{i}[REAL]" for i in range(1, 11)],
]


def _connections() -> list[dict[str, str]]:
    connections = []
    for index in range(1, 11):
        connections.append({"from": f"fmu1_FMU.v{index}", "to": f"fmu_2.v{index}"})
    for index in range(1, 11):
        connections.append({"from": f"fmu_2.f{index}", "to": f"fmu1_FMU.f{index}"})
    return connections


def _run_case(
    name: str,
    fmu1_path: Path,
    fmu2_path: Path,
    c_spring: float | None,
    output_dir: Path,
    start_time: float,
    stop_time: float,
    step_size: float,
) -> Path:
    result_file = output_dir / f"{name}_res.csv"
    plot_file = output_dir / f"{name}_res_omedit_plot.csv"
    components = [
        {
            "name": "fmu1_FMU",
            "className": "fmu1_cs_FMU",
            "fmuPath": str(fmu1_path),
            "parameters": {} if c_spring is None else {"c_spring": str(c_spring)},
        },
        {
            "name": "fmu_2",
            "className": "fmu2",
            "fmuPath": str(fmu2_path),
            "parameters": {},
        },
    ]
    variables_by_component = {
        "fmu1_FMU": _read_fmu_variables(fmu1_path),
        "fmu_2": _read_fmu_variables(fmu2_path),
    }

    with CoSimSimulationStructure() as structure:
        structure.add_model("fmu1_FMU", fmu1_path)
        structure.add_model("fmu_2", fmu2_path)
        for connection in _connections():
            _make_connection(structure, connection, variables_by_component)

        parameter_set: CoSimParameterSet | None = None
        parameter_set_name = None
        if c_spring is not None:
            parameter_set, parameter_count = _build_parameter_set(components, variables_by_component)
            if parameter_count:
                structure.add_parameter_set("params", parameter_set)
                parameter_set_name = "params"

        try:
            with CoSimSimulation(structure=structure, step_size=step_size) as simulation:
                simulation.add_csv_writer(str(result_file))
                if not simulation.init(start_time=start_time, parameter_set=parameter_set_name):
                    raise RuntimeError(CoSimLib.get_last_error())
                simulation.step_until(stop_time)
                simulation.terminate()
        finally:
            if parameter_set is not None:
                parameter_set.free()

    _write_csv_for_omedit(result_file, plot_file)
    return plot_file


def _load_numeric_csv(path: Path) -> tuple[list[str], list[list[float]]]:
    with path.open(newline="", encoding="utf-8") as csv_file:
        reader = csv.reader(csv_file)
        header = next(reader)
        rows = [[float(value) for value in row] for row in reader]
    return header, rows


def _summarize_csv(path: Path) -> dict:
    header, rows = _load_numeric_csv(path)
    bad = 0
    nonfinite = 0
    nonmono = 0
    max_abs = {"signal": None, "value": 0.0, "time": None}
    previous_time = None
    for row in rows:
        if len(row) != len(header):
            bad += 1
            continue
        time = row[0]
        if previous_time is not None and time <= previous_time:
            nonmono += 1
        previous_time = time
        for name, value in zip(header, row):
            if not math.isfinite(value):
                nonfinite += 1
            elif abs(value) > abs(max_abs["value"]):
                max_abs = {"signal": name, "value": value, "time": time}

    summary = {
        "file": str(path),
        "rows": len(rows),
        "columns": len(header),
        "bad_rows": bad,
        "nonfinite_values": nonfinite,
        "nonmonotonic_time_steps": nonmono,
        "time_start": rows[0][0] if rows else None,
        "time_end": rows[-1][0] if rows else None,
        "time_step": rows[1][0] - rows[0][0] if len(rows) > 1 else None,
        "max_abs": max_abs,
        "signals": {},
    }
    for signal in COMPARE_SIGNALS:
        if signal not in header:
            continue
        index = header.index(signal)
        values = [row[index] for row in rows]
        summary["signals"][signal] = {
            "first": values[0],
            "last": values[-1],
            "min": min(values),
            "max": max(values),
        }
    return summary


def _compare_csv(baseline: Path, modified: Path) -> dict:
    baseline_header, baseline_rows = _load_numeric_csv(baseline)
    modified_header, modified_rows = _load_numeric_csv(modified)
    common = [signal for signal in COMPARE_SIGNALS if signal in baseline_header and signal in modified_header]
    row_count = min(len(baseline_rows), len(modified_rows))
    result = {
        "baseline": str(baseline),
        "modified": str(modified),
        "compared_rows": row_count,
        "signals": {},
    }
    for signal in common:
        baseline_index = baseline_header.index(signal)
        modified_index = modified_header.index(signal)
        max_abs_diff = 0.0
        max_abs_diff_time = None
        final_diff = None
        for row_index in range(row_count):
            diff = modified_rows[row_index][modified_index] - baseline_rows[row_index][baseline_index]
            if abs(diff) >= abs(max_abs_diff):
                max_abs_diff = diff
                max_abs_diff_time = modified_rows[row_index][0]
            final_diff = diff
        result["signals"][signal] = {
            "max_abs_diff": abs(max_abs_diff),
            "signed_diff_at_max": max_abs_diff,
            "time_at_max": max_abs_diff_time,
            "final_diff": final_diff,
        }
    return result


def run(args: argparse.Namespace) -> int:
    fmu1_path = Path(args.fmu1).expanduser().resolve()
    fmu2_path = Path(args.fmu2).expanduser().resolve()
    output_dir = Path(args.output_dir).expanduser().resolve()
    output_dir.mkdir(parents=True, exist_ok=True)
    if not fmu1_path.is_file():
        raise FileNotFoundError(f"fmu1 does not exist: {fmu1_path}")
    if not fmu2_path.is_file():
        raise FileNotFoundError(f"fmu2 does not exist: {fmu2_path}")

    CoSimLib.set_log_level(args.log_level)
    baseline_csv = _run_case("baseline", fmu1_path, fmu2_path, None, output_dir, args.start_time, args.stop_time, args.step_size)
    modified_csv = _run_case(
        f"fmu1_c_spring_{args.modified_c_spring:g}".replace(".", "_"),
        fmu1_path,
        fmu2_path,
        args.modified_c_spring,
        output_dir,
        args.start_time,
        args.stop_time,
        args.step_size,
    )

    report = {
        "fmu1": str(fmu1_path),
        "fmu2": str(fmu2_path),
        "start_time": args.start_time,
        "stop_time": args.stop_time,
        "step_size": args.step_size,
        "baseline": _summarize_csv(baseline_csv),
        "modified": _summarize_csv(modified_csv),
        "comparison": _compare_csv(baseline_csv, modified_csv),
    }
    report_path = output_dir / "comparison_summary.json"
    report_path.write_text(json.dumps(report, indent=2), encoding="utf-8")

    print(f"baseline CSV: {baseline_csv}")
    print(f"modified CSV: {modified_csv}")
    print(f"summary JSON: {report_path}")
    print(
        "modified fmu1 c_spring:",
        report["modified"]["signals"].get("fmu1_FMU::c_spring[REAL]", {}),
    )
    print("largest tracked differences:")
    diffs = sorted(
        report["comparison"]["signals"].items(),
        key=lambda item: item[1]["max_abs_diff"],
        reverse=True,
    )
    for signal, data in diffs[:12]:
        print(
            f"  {signal}: max_abs_diff={data['max_abs_diff']:.12g}, "
            f"final_diff={data['final_diff']:.12g}, t={data['time_at_max']}"
        )
    return 0


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--fmu1", default=str(DEFAULT_FMU1))
    parser.add_argument("--fmu2", default=str(DEFAULT_FMU2))
    parser.add_argument("--output-dir", default=str(DEFAULT_OUTPUT_DIR))
    parser.add_argument("--start-time", type=float, default=0.0)
    parser.add_argument("--stop-time", type=float, default=1.0)
    parser.add_argument("--step-size", type=float, default=0.002)
    parser.add_argument("--modified-c-spring", type=float, default=2.0)
    parser.add_argument("--log-level", default="warning")
    args = parser.parse_args()
    try:
        return run(args)
    except Exception as exc:
        print(f"error: {exc}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    raise SystemExit(main())
