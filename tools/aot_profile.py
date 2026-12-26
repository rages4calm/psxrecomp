"""Where a title keeps its AOT profile (docs/AOT_SHARDING.md)."""
from pathlib import Path, PurePosixPath

DEFAULT = PurePosixPath("aot/overlays.json")


def named_profile(game_toml, config):
    """The file that game.toml's `[aot] profile` names, or None without the key.

    `config` is the parsed game.toml. The path is relative to that file and one
    folder deep: a profile's static_output is relative to the folder above it."""
    value = (config.get("aot") or {}).get("profile")
    if value is None:
        return None
    path = PurePosixPath(value) if isinstance(value, str) else PurePosixPath()
    if (len(path.parts) != 2 or ".." in path.parts or path.is_absolute() or
            "\\" in value or ":" in value or path.suffix != ".json"):
        raise ValueError('[aot] profile must be "<folder>/<file>.json" beside '
                         f"{Path(game_toml).name}, such as \"{DEFAULT}\", not {value!r}")
    return Path(game_toml).parent.joinpath(*path.parts)
