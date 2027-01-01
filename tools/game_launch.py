"""Launch EDF2027 with path-valued cvars through its raw Windows command line."""

from __future__ import annotations

from pathlib import Path
import os
import re
import subprocess


FLAG_NAME = re.compile(r"^[a-z][a-z0-9_]*$")
FLAG_VALUE = re.compile(r"^[A-Za-z0-9._-]+$")


def command_line(executable: Path, paths: dict[str, Path], options: dict[str, str] | None = None) -> str:
    """Keep quotes around cvar values for the game's command-line parser."""
    exe = executable.resolve()
    result = [subprocess.list2cmdline([str(exe)])]
    for name, path in paths.items():
        value = str(path.resolve())
        if not FLAG_NAME.fullmatch(name) or '"' in value:
            raise ValueError("invalid launch flag or path")
        result.append(f'--{name}="{value}"')
    for name, value in (options or {}).items():
        if not FLAG_NAME.fullmatch(name) or not FLAG_VALUE.fullmatch(value):
            raise ValueError("invalid launch option")
        result.append(f"--{name}={value}")
    return " ".join(result)


def launch_game(executable: Path, paths: dict[str, Path], options: dict[str, str] | None = None,
                *, environment: dict[str, str] | None = None) -> subprocess.Popen:
    exe = executable.resolve()
    if not exe.is_file():
        raise ValueError("EDF2027 executable does not exist")
    env = dict(os.environ, **environment) if environment else None
    return subprocess.Popen(command_line(exe, paths, options), cwd=exe.parent, env=env)
