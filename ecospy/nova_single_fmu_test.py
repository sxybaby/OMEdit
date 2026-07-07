#!/usr/bin/env python3
"""Run one FMU directly with Nova for quick runner isolation."""

from __future__ import annotations

import argparse
from collections import deque
import os
import sys
import threading
from pathlib import Path


OMEDIT_ROOT = Path(__file__).resolve().parent.parent
PROJECT_ROOT = OMEDIT_ROOT.parent
NOVA_ROOT = Path(os.environ.get("OMEDIT_NOVA_ROOT", PROJECT_ROOT / "nova")).resolve()
if str(NOVA_ROOT) not in sys.path:
    sys.path.insert(0, str(NOVA_ROOT))

from nova_sim_py import NovaEngine, NovaLib, NovaSimulationStructure  # noqa: E402


DEFAULT_FMU = Path("/home/cai/mo/.cosim-cache/pID_Controller/pID_Controller_PID_Controller.fmu")


class NativeOutputCapture:
    """Capture output written directly to stdout/stderr by native FMU libraries."""

    def __init__(self, max_lines: int = 200):
        self._lines = deque(maxlen=max_lines)
        self._old_fds: dict[int, int] = {}
        self._pipe_read = -1
        self._pipe_write = -1
        self._thread: threading.Thread | None = None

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

    def tail(self) -> str:
        return "\n".join(self._lines)


def run(args: argparse.Namespace) -> int:
    fmu_path = Path(args.fmu).expanduser().resolve()
    result_file = Path(args.result_file).expanduser().resolve()
    result_file.parent.mkdir(parents=True, exist_ok=True)

    print(f"nova root: {NOVA_ROOT}", flush=True)
    print(f"fmu: {fmu_path}", flush=True)
    print(f"result: {result_file}", flush=True)
    print(f"step size: {args.step_size}", flush=True)

    if not fmu_path.is_file():
        raise FileNotFoundError(f"FMU does not exist: {fmu_path}")

    NovaLib.set_log_level(args.log_level)

    with NovaSimulationStructure() as structure:
        print("add_model...", flush=True)
        native_output = NativeOutputCapture()
        with native_output:
            model_added = structure.add_model(args.instance, str(fmu_path))
        if not model_added:
            message = f"Nova failed to add FMU: {fmu_path}"
            if native_output.tail():
                message += "\n" + native_output.tail()
            raise RuntimeError(message)
        print("add_model: ok", flush=True)

        print("engine create/add_csv_writer/init/step_until/terminate...", flush=True)
        native_output = NativeOutputCapture()
        with native_output:
            with NovaEngine(structure=structure, step_size=args.step_size) as simulation:
                simulation.add_csv_writer(str(result_file))
                if not simulation.init(start_time=args.start_time):
                    message = "Nova simulation initialization failed."
                    if native_output.tail():
                        message += "\n" + native_output.tail()
                    raise RuntimeError(message)
                simulation.step_until(args.stop_time)
                simulation.terminate()
        print("simulation: ok", flush=True)

    print("done", flush=True)
    return 0


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--fmu", default=str(DEFAULT_FMU))
    parser.add_argument("--instance", default="pID_Controller")
    parser.add_argument("--start-time", type=float, default=0.0)
    parser.add_argument("--stop-time", type=float, default=1.0)
    parser.add_argument("--step-size", type=float, default=0.002)
    parser.add_argument("--result-file", default="/tmp/pID_Controller_nova_single.csv")
    parser.add_argument("--log-level", default="debug")
    return run(parser.parse_args())


if __name__ == "__main__":
    raise SystemExit(main())
