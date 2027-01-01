"""EDF2027 mod pack discovery, dependency ordering, and asset staging."""

from __future__ import annotations

from dataclasses import dataclass
import json
from pathlib import Path
import re
import shutil


MOD_ID = re.compile(r"^[a-z0-9][a-z0-9._-]{0,63}$")
STAGED_SCRIPTS = "edf2027_mod_scripts"
STAGE_MANIFEST = "edf2027.mods.txt"
STAGE_MENU = "edf2027.menu.txt"
MENU_SCRIPT = re.compile(r"^[A-Za-z0-9][A-Za-z0-9._-]{0,63}\.cfg$")


@dataclass(frozen=True)
class MenuAction:
    label: str
    script: str


@dataclass(frozen=True)
class Mod:
    root: Path
    id: str
    name: str
    version: str
    requires: tuple[str, ...]
    menu_actions: tuple[MenuAction, ...] = ()


def read_mod(root: Path) -> Mod:
    root = root.resolve()
    data = json.loads((root / "mod.json").read_text(encoding="utf-8"))
    if data.get("format") != "edf2027-mod-v1":
        raise ValueError(f"{root}: unsupported mod format")
    mod_id = data.get("id")
    if not isinstance(mod_id, str) or not MOD_ID.fullmatch(mod_id):
        raise ValueError(f"{root}: invalid mod id")
    name, version = data.get("name"), data.get("version")
    if not isinstance(name, str) or not name.strip() or not isinstance(version, str) or not version.strip():
        raise ValueError(f"{root}: mod needs a name and version")
    requires = data.get("requires", [])
    if not isinstance(requires, list) or any(not isinstance(item, str) or not MOD_ID.fullmatch(item)
                                             for item in requires):
        raise ValueError(f"{root}: requires must be a list of mod ids")
    actions = data.get("menu_actions", [])
    if not isinstance(actions, list) or len(actions) > 8:
        raise ValueError(f"{root}: menu_actions must be a list of at most 8 actions")
    menu_actions = []
    for action in actions:
        if not isinstance(action, dict):
            raise ValueError(f"{root}: menu action must be an object")
        label, script = action.get("label"), action.get("script")
        if not isinstance(label, str) or not 1 <= len(label.encode("utf-8")) <= 64 or not label.strip() or \
                any(ord(char) < 32 for char in label):
            raise ValueError(f"{root}: menu action label must be 1..64 printable characters")
        if not isinstance(script, str) or not MENU_SCRIPT.fullmatch(script):
            raise ValueError(f"{root}: menu action script must be a .cfg filename")
        path = root / "scripts" / "menu" / script
        if path.is_symlink() or not path.is_file():
            raise ValueError(f"{root}: menu action script is missing or linked: {script}")
        menu_actions.append(MenuAction(label.strip(), script))
    return Mod(root, mod_id, name, version, tuple(requires), tuple(menu_actions))


def discover_mods(folder: Path) -> list[Mod]:
    if not folder.is_dir():
        return []
    return [read_mod(path) for path in sorted(folder.iterdir()) if (path / "mod.json").is_file()]


def resolve_mods(mods: list[Mod]) -> list[Mod]:
    """Dependencies first, preserving input order where no dependency exists."""
    by_id = {mod.id: mod for mod in mods}
    if len(by_id) != len(mods):
        raise ValueError("duplicate mod id")
    result: list[Mod] = []
    active: set[str] = set()
    done: set[str] = set()

    def visit(mod: Mod) -> None:
        if mod.id in active:
            raise ValueError(f"dependency cycle at {mod.id}")
        if mod.id in done:
            return
        active.add(mod.id)
        for required in mod.requires:
            if required not in by_id:
                raise ValueError(f"{mod.id} requires missing mod {required}")
            visit(by_id[required])
        active.remove(mod.id)
        done.add(mod.id)
        result.append(mod)

    for mod in mods:
        visit(mod)
    return result


def resolve_selected_mods(installed: list[Mod], selected_ids: list[str]) -> list[Mod]:
    """Expand selected packs from the installed catalog, then order dependencies."""
    by_id = {mod.id: mod for mod in installed}
    if len(by_id) != len(installed):
        raise ValueError("duplicate mod id in mods folder")
    result: list[Mod] = []
    active: set[str] = set()
    done: set[str] = set()

    def visit(mod_id: str) -> None:
        if mod_id in active:
            raise ValueError(f"dependency cycle at {mod_id}")
        if mod_id in done:
            return
        mod = by_id.get(mod_id)
        if mod is None:
            raise ValueError(f"missing mod {mod_id}")
        active.add(mod_id)
        for required in mod.requires:
            visit(required)
        active.remove(mod_id)
        done.add(mod_id)
        result.append(mod)

    for mod_id in selected_ids:
        visit(mod_id)
    return result


def _assets(mod: Mod) -> dict[str, tuple[Path, Path]]:
    folder = mod.root / "assets"
    result = {}
    if not folder.exists():
        return result
    for path in folder.rglob("*"):
        if path.is_symlink():
            raise ValueError(f"symlink in mod assets: {path}")
        if not path.is_file():
            continue
        relative = path.relative_to(folder)
        if relative.name.casefold() == "default.xex":
            raise ValueError(f"{mod.id} cannot replace default.xex")
        key = relative.as_posix().casefold()
        if key in (STAGE_MANIFEST.casefold(), STAGE_MENU.casefold()):
            raise ValueError(f"{mod.id} cannot replace {relative.name}")
        if relative.parts[0].casefold() == STAGED_SCRIPTS.casefold():
            raise ValueError(f"{mod.id} cannot replace {STAGED_SCRIPTS}")
        if key in result:
            raise ValueError(f"{mod.id} has duplicate asset path ignoring case: {relative}")
        result[key] = (relative, path)
    return result


def content_digest(mods: list[Mod]) -> str:
    """Compare resolved content by name and bytes, independent of install paths."""
    import hashlib
    if not mods:
        return ""  # Compatible with a vanilla game launched directly into F5.
    digest = hashlib.sha256()

    def entry(name: str, value: bytes) -> None:
        key = name.encode("utf-8")
        digest.update(len(key).to_bytes(4, "big") + key)
        digest.update(len(value).to_bytes(8, "big") + value)

    overrides = {}
    for mod in resolve_mods(mods):
        entry(mod.id, mod.version.encode("utf-8"))
        overrides.update(_assets(mod))
        for action in mod.menu_actions:
            entry(action.label, action.script.encode("utf-8"))
    for name in ("startup", "mission"):
        entry(name, combine_scripts(mods, name).encode("utf-8"))
    for key, (_, path) in sorted(overrides.items()):
        with path.open("rb") as src:
            item = hashlib.sha256()
            for block in iter(lambda: src.read(1024 * 1024), b""):
                item.update(block)
            entry(key, item.digest())
    return digest.hexdigest()


def preview_assets(mods: list[Mod]) -> tuple[int, list[str]]:
    """Count effective overrides and identify paths replaced by multiple packs."""
    owner: dict[str, str] = {}
    conflicts = []
    for mod in resolve_mods(mods):
        for key, (relative, _) in _assets(mod).items():
            if key in owner:
                conflicts.append(f"{relative.as_posix()}: {owner[key]} -> {mod.id}")
            owner[key] = mod.id
    return len(owner), conflicts


def stage_mods(game_root: Path, mods: list[Mod], output: Path) -> tuple[int, int, list[str]]:
    game_root, output = game_root.resolve(), output.resolve()
    ordered = resolve_mods(mods)
    if not (game_root / "default.xex").is_file():
        raise ValueError("game root must contain default.xex")
    if output.exists():
        raise ValueError("output already exists; choose a fresh folder")
    if output == game_root or game_root in output.parents or output in game_root.parents:
        raise ValueError("output must be outside the original game folder")
    if (game_root / STAGED_SCRIPTS).exists():
        raise ValueError(f"game root already contains reserved {STAGED_SCRIPTS}")
    if (game_root / STAGE_MANIFEST).exists() or (game_root / STAGE_MENU).exists():
        raise ValueError("game root already contains a reserved mod manifest")
    for mod in ordered:
        if output == mod.root or mod.root in output.parents or output in mod.root.parents:
            raise ValueError("output must be outside every mod folder")
    mission_scripts = []
    for mod in ordered:
        path = mod.root / "scripts" / "mission.cfg"
        if path.is_symlink():
            raise ValueError(f"symlink in mod script: {path}")
        if path.is_file():
            mission_scripts.append((mod.id, path))
    selected: dict[str, tuple[Path, Path]] = {}
    owner: dict[str, str] = {}
    conflicts = []
    for mod in ordered:
        for key, asset in _assets(mod).items():
            if key in selected:
                conflicts.append(f"{asset[0].as_posix()}: {owner[key]} -> {mod.id}")
            selected[key], owner[key] = asset, mod.id
    output.mkdir(parents=True)
    original_files = override_files = 0
    for source in game_root.rglob("*"):
        if source.is_symlink():
            raise ValueError(f"symlink in game folder: {source}")
        if not source.is_file():
            continue
        relative = source.relative_to(game_root)
        target = output / relative
        target.parent.mkdir(parents=True, exist_ok=True)
        replacement = selected.pop(relative.as_posix().casefold(), None)
        if replacement:
            shutil.copy2(replacement[1], target)
            override_files += 1
        else:
            shutil.copy2(source, target)
            original_files += 1
    for relative, source in selected.values():
        target = output / relative
        target.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(source, target)
        override_files += 1
    def one_line(value: str) -> str:
        return " ".join(value.split())
    (output / STAGE_MANIFEST).write_text(
        "EDF2027_MOD_STAGE_V1\n" +
        "".join(f"{mod.id}\t{one_line(mod.name)}\t{one_line(mod.version)}\n" for mod in ordered),
        encoding="utf-8")
    if mission_scripts or any(mod.menu_actions for mod in ordered):
        scripts_folder = output / STAGED_SCRIPTS
        scripts_folder.mkdir()
        for mod_id, path in mission_scripts:
            shutil.copy2(path, scripts_folder / f"{mod_id}.cfg")
        lines = ["EDF2027_MOD_MENU_V1\n"]
        menu_folder = scripts_folder / "menu"
        for mod in ordered:
            for index, action in enumerate(mod.menu_actions):
                staged_name = f"{mod.id}__{index}.cfg"
                menu_folder.mkdir(exist_ok=True)
                shutil.copy2(mod.root / "scripts" / "menu" / action.script,
                             menu_folder / staged_name)
                lines.append(f"{mod.id}\t{action.label}\t{staged_name}\n")
        if len(lines) > 1:
            (output / STAGE_MENU).write_text("".join(lines), encoding="utf-8")
    return original_files, override_files, conflicts


def combine_scripts(mods: list[Mod], name: str) -> str:
    ordered = resolve_mods(mods)
    if name not in ("startup", "mission"):
        raise ValueError("script name must be startup or mission")
    chunks = []
    for mod in ordered:
        path = mod.root / "scripts" / f"{name}.cfg"
        if path.is_file():
            chunks.append(f"// {mod.id} {name}\nmodbegin {mod.id}\n" +
                          path.read_text(encoding="utf-8").rstrip() + "\n")
    return "\n".join(chunks)
