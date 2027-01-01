"""Launch into EDF's native co-op menu with the resolved mod fingerprint."""
from __future__ import annotations

from pathlib import Path

from game_launch import launch_game
from mod_manager import Mod, content_digest


def launch_online(executable: Path, paths: dict[str, Path], ordered: list[Mod],
                  page: str = "online"):
    if page not in {"online", "host", "join", "map"}:
        raise ValueError("Unknown game menu page")
    # The game owns all networking, clipboard interaction and room credentials.
    environment = {"EDF_COOP_PAGE": page, "EDF_COOP_CONTENT": content_digest(ordered)}
    return launch_game(executable, paths, environment=environment)
