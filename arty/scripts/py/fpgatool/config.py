"""Load project.toml, resolve source globs and emit build/config.tcl for Vivado."""
from __future__ import annotations

import glob
import os
import re
from dataclasses import dataclass, field
from pathlib import Path

try:
    import tomllib as _toml  # Python >= 3.11
except ModuleNotFoundError:  # pragma: no cover
    try:
        import tomli as _toml  # type: ignore
    except ModuleNotFoundError:
        _toml = None

HDL_KINDS = {
    ".v": "verilog",
    ".sv": "systemverilog",
    ".vhd": "vhdl",
    ".vhdl": "vhdl",
    ".vh": "header",
    ".svh": "header",
}


# --------------------------------------------------------------------------- TOML
class _MiniToml:
    """Fallback parser for the TOML subset used by project.toml (Python < 3.11 without tomli):
    tables, dotted table headers, strings, numbers, booleans, (multi-line) arrays, inline tables."""

    _tok = re.compile(r"""\s*(?:("(?:[^"\\]|\\.)*")|('[^']*')|([\[\]{},=])|([A-Za-z0-9_.+\-:]+))""")

    def __init__(self, text: str):
        self.tokens = []
        for raw in text.splitlines():
            line, pos = raw, 0
            while pos < len(line):
                if line[pos:].lstrip().startswith("#") or not line[pos:].strip():
                    break
                m = self._tok.match(line, pos)
                if not m:
                    raise ValueError(f"TOML parse error near: {line[pos:]!r}")
                self.tokens.append(m.group(m.lastindex))
                pos = m.end()
            self.tokens.append("\n")
        self.i = 0

    def _peek(self):
        while self.i < len(self.tokens) and self.tokens[self.i] == "\n" and self._in_value:
            self.i += 1
        return self.tokens[self.i] if self.i < len(self.tokens) else None

    def _next(self):
        tok = self._peek()
        self.i += 1
        return tok

    def parse(self) -> dict:
        root: dict = {}
        cur = root
        self._in_value = False
        while self.i < len(self.tokens):
            tok = self._next()
            if tok == "\n":
                continue
            if tok == "[":
                key = self._next()
                if self._next() != "]":
                    raise ValueError("bad table header")
                cur = root
                for part in key.split("."):
                    cur = cur.setdefault(part, {})
                continue
            if self._next() != "=":
                raise ValueError(f"expected '=' after {tok!r}")
            self._in_value = True
            cur[self._unquote(tok)] = self._value()
            self._in_value = False
        return root

    def _value(self):
        tok = self._next()
        if tok == "[":
            items = []
            while self._peek() != "]":
                items.append(self._value())
                if self._peek() == ",":
                    self._next()
            self._next()
            return items
        if tok == "{":
            d = {}
            while self._peek() != "}":
                k = self._unquote(self._next())
                self._next()  # '='
                d[k] = self._value()
                if self._peek() == ",":
                    self._next()
            self._next()
            return d
        if tok[0] in "\"'":
            return self._unquote(tok)
        if tok in ("true", "false"):
            return tok == "true"
        try:
            return int(tok, 0)
        except ValueError:
            return float(tok)

    @staticmethod
    def _unquote(tok: str) -> str:
        if tok.startswith("'"):
            return tok[1:-1]
        if tok.startswith('"'):
            return bytes(tok[1:-1], "utf-8").decode("unicode_escape")
        return tok


def load_toml(path: Path) -> dict:
    if _toml is not None:
        with open(path, "rb") as fh:
            return _toml.load(fh)
    return _MiniToml(path.read_text()).parse()


# --------------------------------------------------------------------------- config
@dataclass
class Config:
    root: Path
    raw: dict
    build_dir: Path = field(init=False)

    def __post_init__(self):
        self.build_dir = self.root / "build"

    def section(self, name: str) -> dict:
        return self.raw.get(name, {})

    @property
    def name(self) -> str:
        return self.section("project")["name"]

    @property
    def vivado_version(self) -> str:
        return str(self.section("project").get("vivado_version", ""))

    def glob(self, patterns: list[str], dirs: bool = False) -> list[Path]:
        out: list[Path] = []
        for pat in patterns:
            for p in sorted(glob.glob(str(self.root / pat), recursive=True)):
                path = Path(p).resolve()
                if (path.is_dir() if dirs else path.is_file()) and path not in out:
                    out.append(path)
        return out

    def hdl(self, patterns: list[str]) -> list[tuple[str, Path]]:
        return [(HDL_KINDS[p.suffix.lower()], p) for p in self.glob(patterns) if p.suffix.lower() in HDL_KINDS]


def load(root: Path) -> Config:
    cfg_path = root / "project.toml"
    if not cfg_path.exists():
        raise SystemExit(f"error: {cfg_path} not found")
    return Config(root, load_toml(cfg_path))


# --------------------------------------------------------------------------- Tcl emission
def tcl_quote(value) -> str:
    if isinstance(value, bool):
        return "1" if value else "0"
    if isinstance(value, (int, float)):
        return str(value)
    if isinstance(value, Path):
        value = value.as_posix()
    if isinstance(value, dict):
        return "[dict create " + " ".join(f"{tcl_quote(k)} {tcl_quote(v)}" for k, v in value.items()) + "]"
    if isinstance(value, (list, tuple)):
        return "[list " + " ".join(tcl_quote(v) for v in value) + "]"
    s = str(value)
    if s and re.fullmatch(r"[A-Za-z0-9_./:+\-=@,]+", s):
        return s
    return '"' + re.sub(r'([\\"$\[\]])', r"\\\1", s) + '"'


def write_tcl_config(cfg: Config, extra: dict) -> Path:
    proj, src, build, sim, bd = (cfg.section(s) for s in ("project", "sources", "build", "sim", "bd"))
    hdl = cfg.hdl(src.get("hdl", []))
    sim_hdl = [e for e in cfg.hdl(sim.get("sources", [])) if e not in hdl]
    include_dirs = sorted({p.parent for kind, p in hdl + sim_hdl if kind == "header"})

    values = {
        "root": cfg.root,
        "build_dir": cfg.build_dir,
        "name": cfg.name,
        "part": proj["part"],
        "board_part": proj.get("board_part", ""),
        "top": proj["top"],
        "vivado_version": cfg.vivado_version,
        "target_language": proj.get("target_language", "Verilog"),
        "hdl": [list(e) for e in hdl],
        "sim_hdl": [list(e) for e in sim_hdl],
        "include_dirs": include_dirs,
        "vhdl_standard": str(src.get("vhdl_standard", "2008")),
        "xdc": cfg.glob(src.get("constraints", [])),
        "ip_scripts": cfg.glob(src.get("ip", [])),
        "bd_scripts": cfg.glob(src.get("bd", [])),
        "ip_repo": cfg.glob(src.get("ip_repo", []), dirs=True),
        "jobs": build.get("jobs", os.cpu_count() or 4),
        "synth_directive": build.get("synth_directive", "Default"),
        "opt_directive": build.get("opt_directive", "Default"),
        "place_directive": build.get("place_directive", "Default"),
        "route_directive": build.get("route_directive", "Default"),
        "phys_opt": build.get("phys_opt", True),
        "write_xsa": build.get("write_xsa", False),
        "bin_file": build.get("bin_file", False),
        "bd_include_layout": bd.get("include_layout", False),
        "bd_no_ip_version": bd.get("no_ip_version", False),
        "sim_top": sim.get("top", ""),
        "generics": dict(build.get("generics", {})),
    }
    values.update(extra)

    cfg.build_dir.mkdir(parents=True, exist_ok=True)
    out = cfg.build_dir / "config.tcl"
    lines = ["# Generated by fpga.py from project.toml - do not edit", "set ::fpga::cfg [dict create]"]
    lines += [f"dict set ::fpga::cfg {k} {tcl_quote(v)}" for k, v in values.items()]
    out.write_text("\n".join(lines) + "\n")
    return out
