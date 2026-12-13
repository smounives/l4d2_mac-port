#!/usr/bin/env python3
"""Generate build_arm64/Makefile for Left 4 Dead 2 macOS arm64 from Valve .vpc files."""

from __future__ import annotations

import os
import posixpath
import re
import shlex
import sys
from dataclasses import dataclass, field
from pathlib import Path
from typing import Dict, Iterable, List, Optional, Sequence, Tuple

SCRIPT_DIR = Path(__file__).resolve().parent
SRC_ROOT = SCRIPT_DIR.parent
REPO_ROOT = SRC_ROOT.parent
sys.path.insert(0, str(SCRIPT_DIR))

from targets import (  # noqa: E402
    BUILT_TARGET_STEMS,
    EXTERNAL_LIB_FLAGS,
    GLOBAL_EXCLUDE_DEFINES,
    GLOBAL_EXCLUDE_FRAMEWORKS,
    GLOBAL_SKIP_INCLUDES,
    TARGETS,
    TargetSpec,
)

SOURCE_EXTENSIONS = frozenset({".c", ".cpp", ".cc", ".cxx", ".mm", ".m", ".s", ".S"})
ARCHIVE_EXTENSIONS = frozenset({".a", ".dylib", ".so", ".lib"})

BASE_CONDITIONS: Dict[str, bool] = {
    "POSIX": True,
    "OSX": True,
    "OSXALL": True,
    "OSX64": True,
    "OSX32": False,
    "GL": True,
    "SDL": True,
    "LINUX": False,
    "LINUXALL": False,
    "LINUX32": False,
    "LINUX64": False,
    "WIN32": False,
    "WIN64": False,
    "WINDOWS": False,
    "X360": False,
    "PS3": False,
    "CYGWIN": False,
    "QUICKTIME_WIN32": False,
    "DEDICATED": False,
    "DEMO": False,
    "RETAIL": False,
    "RELEASEASSERTS": False,
    "NOFPO": False,
}


@dataclass
class VpcNode:
    """Single statement or block parsed from a .vpc file."""

    tokens: List[str]
    condition: Optional[str] = None
    arg_conditions: List[Optional[str]] = field(default_factory=list)
    children: List["VpcNode"] = field(default_factory=list)
    has_block: bool = False


def strip_comments_and_continuations(text: str) -> str:
    """Strip C/C++ comments and join trailing backslash line continuations outside quotes."""
    out: List[str] = []
    i = 0
    n = len(text)
    in_quote = False

    while i < n:
        ch = text[i]
        if in_quote:
            if ch == '"':
                in_quote = False
            elif ch == "\n":
                in_quote = False
            out.append(ch)
            i += 1
            continue

        if ch == '"':
            in_quote = True
            out.append(ch)
            i += 1
        elif ch == "/" and i + 1 < n and text[i + 1] == "/":
            while i < n and text[i] != "\n":
                i += 1
        elif ch == "/" and i + 1 < n and text[i + 1] == "*":
            i += 2
            while i + 1 < n and not (text[i] == "*" and text[i + 1] == "/"):
                if text[i] == "\n":
                    out.append("\n")
                i += 1
            i += 2
        elif ch == "\\":
            j = i + 1
            while j < n and text[j] in " \t\r":
                j += 1
            if j < n and text[j] == "\n":
                out.append(" ")
                i = j + 1
                continue
            out.append(ch)
            i += 1
        else:
            out.append(ch)
            i += 1

    return "".join(out)


def tokenize_vpc(text: str) -> List[Tuple[str, str]]:
    """Tokenize cleaned .vpc source into (kind, value) tuples."""
    cleaned = strip_comments_and_continuations(text)
    tokens: List[Tuple[str, str]] = []
    i = 0
    n = len(cleaned)

    while i < n:
        ch = cleaned[i]
        if ch in " \t\r":
            i += 1
        elif ch == "\n":
            tokens.append(("NL", "\n"))
            i += 1
        elif ch in "{}":
            tokens.append((ch, ch))
            i += 1
        elif ch == '"':
            i += 1
            buf: List[str] = []
            while i < n and cleaned[i] not in ('"', "\n"):
                buf.append(cleaned[i])
                i += 1
            if i < n and cleaned[i] == '"':
                i += 1
            tokens.append(("STR", "".join(buf)))
        elif ch == "[":
            depth = 1
            i += 1
            buf = []
            while i < n and depth > 0:
                if cleaned[i] == "[":
                    depth += 1
                elif cleaned[i] == "]":
                    depth -= 1
                    if depth == 0:
                        i += 1
                        break
                buf.append(cleaned[i])
                i += 1
            tokens.append(("COND", "".join(buf).strip()))
        else:
            buf = []
            while i < n and cleaned[i] not in " \t\r\n{}\"[":
                buf.append(cleaned[i])
                i += 1
            tokens.append(("ATOM", "".join(buf)))

    return tokens


def parse_vpc_block(tokens: List[Tuple[str, str]], idx: int, stop_on_rbrace: bool) -> Tuple[List[VpcNode], int]:
    """Parse statements and nested {...} blocks from a VPC token list."""
    nodes: List[VpcNode] = []
    n = len(tokens)

    while idx < n:
        kind, val = tokens[idx]
        if kind == "NL":
            idx += 1
            continue
        if kind == "}":
            if stop_on_rbrace:
                return nodes, idx + 1
            idx += 1
            continue

        raw_items: List[Tuple[str, str]] = []
        while idx < n and tokens[idx][0] not in ("NL", "{", "}"):
            raw_items.append(tokens[idx])
            idx += 1

        stmt_words: List[str] = []
        arg_pairs: List[List[Optional[str]]] = []
        cond_indices: List[int] = []
        for tk, tv in raw_items:
            if tk == "COND":
                cond_indices.append(len(stmt_words))
                if arg_pairs and arg_pairs[-1][1] is None:
                    arg_pairs[-1][1] = tv
            else:
                stmt_words.append(tv)
                if len(stmt_words) > 1:
                    arg_pairs.append([tv, None])

        cond: Optional[str] = None
        arg_conds: List[Optional[str]] = [p[1] for p in arg_pairs]
        if stmt_words:
            kw_low = stmt_words[0].lower()
            has_multi_arg_conds = (
                kw_low in ("$file", "-$file")
                and len(arg_pairs) > 1
                and (len(cond_indices) > 1 or (len(cond_indices) == 1 and raw_items[-1][0] != "COND"))
            )
            if not has_multi_arg_conds and len(cond_indices) == 1 and raw_items[-1][0] == "COND":
                cond = raw_items[-1][1]
                arg_conds = [None] * len(arg_pairs)

        if not stmt_words:
            if idx < n and tokens[idx][0] == "{":
                _, idx = parse_vpc_block(tokens, idx + 1, stop_on_rbrace=True)
            continue

        look = idx
        while look < n and tokens[look][0] == "NL":
            look += 1

        node = VpcNode(tokens=stmt_words, condition=cond, arg_conditions=arg_conds)
        if look < n and tokens[look][0] == "{":
            node.has_block = True
            children, idx = parse_vpc_block(tokens, look + 1, stop_on_rbrace=True)
            node.children = children
        else:
            idx = look
        nodes.append(node)

    return nodes, idx


def eval_condition(expr: Optional[str], env: Dict[str, bool]) -> bool:
    """Evaluate a Valve VPC [...] boolean expression."""
    if not expr:
        return True

    toks = re.findall(r"&&|\|\||!|\(|\)|\$?[A-Za-z0-9_]+", expr)
    pos = 0

    def parse_or() -> bool:
        val = parse_and()
        while pos < len(toks) and toks[pos] == "||":
            _advance()
            rhs = parse_and()
            val = val or rhs
        return val

    def parse_and() -> bool:
        val = parse_unary()
        while pos < len(toks) and toks[pos] == "&&":
            _advance()
            rhs = parse_unary()
            val = val and rhs
        return val

    def parse_unary() -> bool:
        if pos < len(toks) and toks[pos] == "!":
            _advance()
            return not parse_unary()
        if pos < len(toks) and toks[pos] == "(":
            _advance()
            val = parse_or()
            if pos < len(toks) and toks[pos] == ")":
                _advance()
            return val
        if pos < len(toks):
            ident = _advance().lstrip("$").upper()
            return env.get(ident, False)
        return False

    def _advance() -> str:
        nonlocal pos
        tok = toks[pos]
        pos += 1
        return tok

    return parse_or()


def append_unique(target: List[str], items: Iterable[str]) -> None:
    """Append non-empty items preserving order without duplicates."""
    seen = set(target)
    for item in items:
        if item and item not in seen:
            seen.add(item)
            target.append(item)


def merge_vpc_list(existing: List[str], raw_value: str, sep_pattern: str = ";") -> List[str]:
    """Merge delimited VPC setting supporting $BASE replacement."""
    parts = [p.strip() for p in re.split(sep_pattern, raw_value) if p.strip()]
    merged: List[str] = []
    has_base = False
    for part in parts:
        if part.upper() == "$BASE":
            has_base = True
            append_unique(merged, existing)
        else:
            append_unique(merged, [part])
    if not has_base:
        return merged
    return merged


def normalize_lib_stem(raw: str) -> str:
    """Extract canonical lowercase library stem from a VPC path or name."""
    s = raw.replace("\\", "/").strip()
    base = posixpath.basename(s)
    for ext in (".a", ".lib", ".dylib", ".so", ".tbd"):
        if base.lower().endswith(ext):
            base = base[: -len(ext)]
            break
    if base.lower().startswith("lib") and base.lower() not in (
        "libz",
        "libpng",
        "libcurl",
        "libcurlssl",
        "libssl",
        "libcrypto",
        "libspeex",
    ):
        # VPC typically uses tier0/vstdlib/togl; normalize libtier0 -> tier0 if needed.
        candidate = base[3:].lower()
        if candidate in BUILT_TARGET_STEMS:
            return candidate
    return base.lower()


@dataclass
class ResolvedTarget:
    """Fully resolved build inputs for a single Makefile target."""

    spec: TargetSpec
    sources: List[str] = field(default_factory=list)
    per_file_defines: Dict[str, List[str]] = field(default_factory=dict)
    includes: List[str] = field(default_factory=list)
    defines: List[str] = field(default_factory=list)
    libs: List[str] = field(default_factory=list)
    frameworks: List[str] = field(default_factory=list)
    ldflags: List[str] = field(default_factory=list)
    skipped_archives: List[str] = field(default_factory=list)


class VpcResolver:
    """Resolve a TargetSpec by interpreting its .vpc hierarchy for macOS arm64."""

    def __init__(self, spec: TargetSpec) -> None:
        self.spec = spec
        self.proj_dir = (
            posixpath.dirname(spec.vpc.replace("\\", "/")) if spec.vpc else ""
        )
        self.macros: Dict[str, str] = {
            "SRCDIR": ".",
            "PLATFORM": "osx64",
            "PLATSUBDIR": "osx64",
            "_DLL_EXT": ".dylib",
            "_STATICLIB_EXT": ".a",
            "_IMPLIB_EXT": ".dylib",
            "_IMPLIB_PREFIX": "lib",
            "_IMPLIB_DLL_PREFIX": "lib",
            "OUTLIBDIR": "./lib/public",
            "OUTLIBCOMMONDIR": "./lib/common",
            "OUTBINDIR": "./../game/bin",
            "LIBPUBLIC": "./lib/public",
            "LIBCOMMON": "./lib/common",
            "QUOTE": '"',
            "RELEASEASSERTS": "0",
            "SDL": "1",
            "GL": "1",
            "IS_LIB_PROJECT": "1" if spec.kind == "lib" else "0",
        }
        for k, v in spec.macros.items():
            self.macros[k.upper()] = v

        self.sources: List[str] = []
        self.per_file_defines: Dict[str, List[str]] = {}
        self.includes: List[str] = []
        self.defines: List[str] = []
        self.libs: List[str] = []
        self.frameworks: List[str] = []
        self.ldflags: List[str] = []
        self.skipped_archives: List[str] = []
        self.skip_includes = {
            s.lower() for s in (list(GLOBAL_SKIP_INCLUDES) + list(spec.skip_includes))
        }

    def cond_env(self) -> Dict[str, bool]:
        env = dict(BASE_CONDITIONS)
        env["IS_LIB_PROJECT"] = self.spec.kind == "lib"
        for k, v in self.macros.items():
            if k in env and v in ("1", "true", "TRUE"):
                env[k] = True
            elif k in ("DEDICATED", "DEMO", "RETAIL", "RELEASEASSERTS", "NOFPO"):
                env[k] = v in ("1", "true", "TRUE")
        return env

    def expand_macros(self, val: str, preserve_base: bool = False) -> str:
        """Iteratively expand $MACRO references inside a VPC string."""
        cur = val
        for _ in range(8):
            changed = False

            def _repl(match: re.Match[str]) -> str:
                nonlocal changed
                name = match.group(1).upper()
                if preserve_base and name == "BASE":
                    return match.group(0)
                if name in self.macros:
                    changed = True
                    return self.macros[name]
                # Unset VPC macros (e.g. $EXTRADEFINES) expand to empty.
                if name not in ("ORIGIN",):
                    changed = True
                    return ""
                return match.group(0)

            nxt = re.sub(r"\$([A-Za-z_][A-Za-z0-9_]*)", _repl, cur)
            cur = nxt
            if not changed:
                break
        return cur

    def resolve_repo_path(self, raw: str, current_vpc_dir: str) -> str:
        """Resolve a VPC path to normalized repo-root-relative (or absolute) POSIX path."""
        raw_slash = raw.replace("\\", "/").strip()
        upper_raw = raw_slash.upper()
        root_anchored = any(
            m in upper_raw
            for m in ("$SRCDIR", "$OUTLIBDIR", "$OUTLIBCOMMONDIR", "$OUTBINDIR", "$LIBPUBLIC", "$LIBCOMMON")
        )
        expanded = self.expand_macros(raw).replace("\\", "/").strip()
        if not expanded:
            return ""
        if expanded.startswith("/") or root_anchored:
            return posixpath.normpath(expanded)
        if self.proj_dir:
            cand = posixpath.normpath(posixpath.join(self.proj_dir, expanded))
            if (SRC_ROOT / cand).exists():
                return cand
        if current_vpc_dir:
            cand2 = posixpath.normpath(posixpath.join(current_vpc_dir, expanded))
            if (SRC_ROOT / cand2).exists():
                return cand2
        base_dir = self.proj_dir or current_vpc_dir
        return posixpath.normpath(posixpath.join(base_dir, expanded)) if base_dir else posixpath.normpath(expanded)

    def _should_skip_include(self, rel_path: str) -> bool:
        low = rel_path.lower()
        return any(skip in low for skip in self.skip_includes)

    def _walk_nodes(self, nodes: Sequence[VpcNode], vpc_dir: str, file_ctx: Optional[str] = None) -> None:
        env = self.cond_env()
        for node in nodes:
            if not eval_condition(node.condition, env):
                continue
            kw = node.tokens[0].lower()
            args = node.tokens[1:]

            if kw in ("$macro", "$macrorequired", "$conditional") and len(args) >= 2:
                name = args[0].upper()
                if name == "SRCDIR":
                    # SRCDIR is always anchored to repo root (".").
                    continue
                val = self.expand_macros(args[1]).replace("\\", "/")
                if kw == "$macro" or name not in self.macros:
                    self.macros[name] = val
                continue

            if kw == "$include" and args:
                inc_rel = self.resolve_repo_path(args[0], vpc_dir)
                if self._should_skip_include(inc_rel):
                    continue
                inc_path = SRC_ROOT / inc_rel
                if inc_path.is_file():
                    self._parse_file(inc_path)
                continue

            if kw == "$configuration":
                cfg_name = args[0].lower() if args else ""
                if cfg_name == "debug":
                    continue
                self._walk_nodes(node.children, vpc_dir, file_ctx=file_ctx)
                continue

            if kw in ("$compiler", "$linker", "$general", "$librarian", "$linux", "$project"):
                self._walk_nodes(node.children, vpc_dir, file_ctx=file_ctx)
                continue

            if kw == "$folder":
                self._walk_nodes(node.children, vpc_dir, file_ctx=file_ctx)
                continue

            if kw == "$file":
                self._handle_add_files(args, node, vpc_dir, env)
                continue

            if kw == "-$file" and args:
                for i, raw in enumerate(args):
                    ac = node.arg_conditions[i] if i < len(node.arg_conditions) else None
                    if not eval_condition(ac, env):
                        continue
                    p = self.resolve_repo_path(raw, vpc_dir)
                    self._remove_source(p)
                continue

            if kw in ("$lib", "$implib", "$implibexternal") and args:
                for raw in args:
                    expanded = self.expand_macros(raw)
                    for part in expanded.split(";"):
                        part = part.strip()
                        if part:
                            append_unique(self.libs, [normalize_lib_stem(part)])
                continue

            if kw in ("-$lib", "-$implib") and args:
                for raw in args:
                    stem = normalize_lib_stem(self.expand_macros(raw))
                    self.libs = [x for x in self.libs if x != stem]
                continue

            if kw == "$dynamicfile" and args:
                p = self.resolve_repo_path(args[0], vpc_dir)
                if any(p.lower().endswith(ext) for ext in ARCHIVE_EXTENSIONS):
                    append_unique(self.skipped_archives, [p])
                continue

            if file_ctx is not None:
                self._handle_file_config_directive(kw, args, file_ctx)
            else:
                self._handle_config_directive(kw, args, vpc_dir)

    def _handle_add_files(
        self, args: Sequence[str], node: VpcNode, vpc_dir: str, env: Dict[str, bool]
    ) -> None:
        resolved: List[str] = []
        for i, raw in enumerate(args):
            ac = node.arg_conditions[i] if i < len(node.arg_conditions) else None
            if not eval_condition(ac, env):
                continue
            p = self.resolve_repo_path(raw, vpc_dir)
            if p:
                resolved.append(p)
        for p in resolved:
            ext = posixpath.splitext(p)[1].lower()
            if ext in SOURCE_EXTENSIONS:
                append_unique(self.sources, [p])
            elif ext in ARCHIVE_EXTENSIONS:
                append_unique(self.skipped_archives, [p])
            if node.children:
                self._walk_nodes(node.children, vpc_dir, file_ctx=p)

    def _handle_file_config_directive(self, kw: str, args: Sequence[str], file_path: str) -> None:
        if not args:
            return
        if kw == "$excludedfrombuild" and args[0].lower() in ("yes", "true", "1"):
            self._remove_source(file_path)
            return
        if kw == "$preprocessordefinitions":
            expanded = self.expand_macros(args[0], preserve_base=True)
            extra = [
                d.strip()
                for d in expanded.split(";")
                if d.strip() and d.strip().upper() != "$BASE"
            ]
            if extra:
                append_unique(self.per_file_defines.setdefault(file_path, []), extra)

    def _handle_config_directive(self, kw: str, args: Sequence[str], vpc_dir: str) -> None:
        if not args:
            return
        val = args[0]

        if kw == "$additionalincludedirectories":
            raw_parts = [p.strip() for p in re.split(r"[;,]", val) if p.strip()]
            norm_items: List[str] = []
            for part in raw_parts:
                if part.upper() == "$BASE":
                    append_unique(norm_items, self.includes)
                    continue
                if "$(" in part:
                    continue
                resolved = self.resolve_repo_path(part, vpc_dir)
                if resolved and "$(" not in resolved:
                    append_unique(norm_items, [resolved])
            self.includes = norm_items
        elif kw == "$preprocessordefinitions":
            expanded = self.expand_macros(val, preserve_base=True)
            self.defines = merge_vpc_list(self.defines, expanded)
        elif kw == "$systemlibraries":
            for part in self.expand_macros(val).split(";"):
                part = part.strip()
                if part:
                    append_unique(self.libs, [normalize_lib_stem(part)])
        elif kw == "$systemframeworks":
            for part in self.expand_macros(val).split(";"):
                part = part.strip()
                if part:
                    append_unique(self.frameworks, [part])
        elif kw == "$gcc_extralinkerflags":
            for flag in shlex.split(self.expand_macros(val)):
                if flag == "-all_load":
                    append_unique(self.ldflags, ["-Wl,-all_load"])

    def _remove_source(self, target_path: str) -> None:
        norm = target_path.lower()
        self.sources = [s for s in self.sources if s.lower() != norm]
        self.per_file_defines.pop(target_path, None)

    def _parse_file(self, vpc_path: Path) -> None:
        rel_vpc = vpc_path.relative_to(SRC_ROOT).as_posix()
        vpc_dir = posixpath.dirname(rel_vpc)
        text = vpc_path.read_text(errors="replace")
        tokens = tokenize_vpc(text)
        nodes, _ = parse_vpc_block(tokens, 0, stop_on_rbrace=False)
        self._walk_nodes(nodes, vpc_dir)

    def resolve(self) -> ResolvedTarget:
        if self.spec.vpc:
            self._parse_file(SRC_ROOT / self.spec.vpc)

        for src in self.spec.extra_sources:
            append_unique(self.sources, [posixpath.normpath(src)])

        if self.spec.exclude_sources:
            excludes = [e.lower() for e in self.spec.exclude_sources]
            self.sources = [
                s
                for s in self.sources
                if not any(ex in s.lower() for ex in excludes)
            ]

        for inc in self.spec.extra_includes:
            norm = inc if (inc.startswith("/") or inc.startswith("$(")) else posixpath.normpath(inc)
            append_unique(self.includes, [norm])

        # Filter incompatible thirdparty/dx9sdk/x360 includes and explicit exclusions.
        ex_incs = [e.lower() for e in self.spec.exclude_includes] + [
            "thirdparty/sdl2",
            "dx9sdk",
            "x360xdk",
            "telemetry",
        ]
        self.includes = [
            inc for inc in self.includes if not any(e in inc.lower() for e in ex_incs)
        ]

        append_unique(self.defines, self.spec.extra_defines)
        ex_defs = set(GLOBAL_EXCLUDE_DEFINES) | set(self.spec.exclude_defines)
        self.defines = [
            d
            for d in self.defines
            if d not in ex_defs
            and "dont_use_" not in d
            and "_instead" not in d
            and not d.startswith("USE_Q_")
        ]

        append_unique(self.libs, [normalize_lib_stem(x) for x in self.spec.extra_libs])
        ex_libs = {normalize_lib_stem(x) for x in self.spec.exclude_libs}
        self.libs = [x for x in self.libs if x not in ex_libs]

        append_unique(self.frameworks, self.spec.extra_frameworks)
        ex_fw = set(GLOBAL_EXCLUDE_FRAMEWORKS) | set(self.spec.exclude_frameworks)
        self.frameworks = [fw for fw in self.frameworks if fw not in ex_fw]

        append_unique(self.ldflags, self.spec.extra_ldflags)

        return ResolvedTarget(
            spec=self.spec,
            sources=self.sources,
            per_file_defines=self.per_file_defines,
            includes=self.includes,
            defines=self.defines,
            libs=self.libs,
            frameworks=self.frameworks,
            ldflags=self.ldflags,
            skipped_archives=self.skipped_archives,
        )


def format_define_flag(define: str) -> str:
    """Format a preprocessor macro for Make shell recipes."""
    if any(ch in define for ch in ('"', "'", " ", "(", ")", "$")):
        return f"-D{shlex.quote(define)}"
    return f"-D{define}"


def format_include_flag(inc: str) -> str:
    """Convert an include path into -I... (or -idirafter for Homebrew root) relative to build_arm64/Makefile."""
    if inc == "/opt/homebrew/include":
        return f"-idirafter {inc}"
    if inc.startswith("/") or inc.startswith("$("):
        return f"-I{inc}"
    if inc == ".":
        return "-I$(SRCDIR)"
    return f"-I$(SRCDIR)/{inc}"


def resolve_link_inputs(res: ResolvedTarget) -> Tuple[List[str], List[str], List[str], List[str]]:
    """Split target libs into Make prereq paths, order-only prereqs, link flags, and frameworks."""
    prereqs: List[str] = []
    order_only: List[str] = []
    link_flags: List[str] = list(res.ldflags)
    fw_flags: List[str] = []

    if res.spec.kind == "lib":
        return prereqs, order_only, link_flags, fw_flags

    for stem in res.libs:
        if stem in BUILT_TARGET_STEMS:
            kind, out_name = BUILT_TARGET_STEMS[stem]
            path = f"$(BIN_DIR)/{out_name}" if kind == "dylib" else f"$(LIB_DIR)/{out_name}"
            append_unique(prereqs, [path])
            append_unique(link_flags, [path])
        elif stem in EXTERNAL_LIB_FLAGS:
            if stem == "steam_api":
                append_unique(order_only, ["$(BIN_DIR)/libsteam_api.dylib"])
            for fl in EXTERNAL_LIB_FLAGS[stem]:
                append_unique(link_flags, [fl])
        elif stem in ("npsclient", "socketlib", "cryptlib", "dsound", "dxguid"):
            # Windows/Xbox-only libraries occasionally listed without conditions.
            continue
        else:
            append_unique(link_flags, [f"-l{stem}"])

    for fw in res.frameworks:
        fw_flags.extend(["-framework", fw])

    return prereqs, order_only, link_flags, fw_flags


def target_out_var(spec: TargetSpec) -> str:
    """Return Makefile output path for a TargetSpec."""
    if spec.kind == "lib":
        return f"$(LIB_DIR)/{spec.output}"
    return f"$(BIN_DIR)/{spec.output}"


def emit_makefile(resolved: List[ResolvedTarget], out_path: Path) -> None:
    """Write complete build_arm64/Makefile."""
    lines: List[str] = []
    emit = lines.append

    emit("# Auto-generated by src/macos_arm64/gen_makefile.py -- DO NOT EDIT BY HAND.")
    emit("# Build macOS arm64 (Apple Silicon) targets into build_arm64/{bin,lib,obj}.")
    emit("")
    emit("SRCDIR := ../src")
    emit("BIN_DIR := bin")
    emit("LIB_DIR := lib")
    emit("OBJ_DIR := obj")
    emit("")
    emit("CC := clang")
    emit("CXX := clang++")
    emit("AR := ar")
    emit("CODESIGN := codesign")
    emit("SDKROOT := $(shell xcrun --show-sdk-path)")
    emit("")
    emit("ARCH_FLAGS := -arch arm64 -mmacosx-version-min=14.0 -isysroot $(SDKROOT)")
    emit("OPT_FLAGS := -O2 -fno-strict-aliasing -g -fPIC -fvisibility=hidden")
    emit("DEP_FLAGS := -MMD -MP")
    emit(
        "COMMON_DEFINES := -DPOSIX -D_POSIX -DOSX -D_OSX -DPLATFORM_OSX "
        "-DPLATFORM_64BITS -DX64BITS -DGNUC -DUSE_SDL -DDX_TO_GL_ABSTRACTION "
        "-DGL_GLEXT_PROTOTYPES -DLEFT4DEAD2 -DNTELEMETRY=1 -DNDEBUG -D_DLL_EXT=.dylib "
        "-DNO_HOOK_MALLOC -DNO_MALLOC_OVERRIDE"
    )
    emit(
        "COMMON_INCLUDES := -idirafter /opt/homebrew/include -idirafter /opt/homebrew/include/SDL2 "
        "-idirafter /opt/homebrew/include/freetype2"
    )
    emit(
        "WARN_CFLAGS := -Wno-write-strings -Wno-multichar -Wno-unknown-pragmas "
        "-Wno-unused-parameter -Wno-unused-value -Wno-missing-field-initializers "
        "-Wno-sign-compare -Wno-deprecated-declarations"
    )
    emit(
        "WARN_CXXFLAGS := $(WARN_CFLAGS) -Wno-reorder -Wno-invalid-offsetof "
        "-Wno-overloaded-virtual -Wno-char-subscripts -Wno-return-type-c-linkage "
        "-Wno-c++11-narrowing -Wno-deprecated-register"
    )
    emit("BASE_CFLAGS := $(ARCH_FLAGS) $(OPT_FLAGS) $(DEP_FLAGS) $(COMMON_DEFINES) $(WARN_CFLAGS)")
    emit(
        "BASE_CXXFLAGS := $(ARCH_FLAGS) -std=gnu++14 $(OPT_FLAGS) $(DEP_FLAGS) "
        "$(COMMON_DEFINES) $(WARN_CXXFLAGS)"
    )
    emit("LDFLAGS_BASE := $(ARCH_FLAGS) -Wl,-rpath,@loader_path -Wl,-rpath,/opt/homebrew/lib")
    emit("")

    phase_outputs: Dict[str, List[str]] = {"2a": [], "2a_core": [], "2b_lib": [], "2b": [], "2b_extra": []}
    for res in resolved:
        out_var = target_out_var(res.spec)
        phase_outputs.setdefault(res.spec.phase, []).append(out_var)
        if res.spec.phase == "2a" and not res.spec.wildcard_globs:
            phase_outputs["2a_core"].append(out_var)

    emit(f"PHASE2A_CORE_TARGETS := $(BIN_DIR)/libsteam_api.dylib {' '.join(phase_outputs['2a_core'])}")
    emit(f"PHASE2A_TARGETS := $(BIN_DIR)/libsteam_api.dylib {' '.join(phase_outputs['2a'])}")
    emit(f"PHASE2B_LIB_TARGETS := {' '.join(phase_outputs['2b_lib'])}")
    emit(f"PHASE2B_TARGETS := {' '.join(phase_outputs['2b'])}")
    emit("")
    emit(".DEFAULT_GOAL := phase2a")
    emit(".PHONY: all phase2a phase2a_core phase2b phase2b_libs clean list")
    emit("all: phase2a")
    emit("phase2a_core: $(PHASE2A_CORE_TARGETS)")
    emit("phase2a: $(PHASE2A_TARGETS)")
    emit("phase2b_libs: $(PHASE2B_LIB_TARGETS)")
    emit("phase2b: $(PHASE2B_LIB_TARGETS) $(PHASE2B_TARGETS)")
    emit("")
    emit("clean:")
    emit("\trm -rf $(OBJ_DIR) $(LIB_DIR) $(BIN_DIR)")
    emit("")

    # Fallback Steam API stub dylib (created/refreshed only when absent or ad-hoc stub).
    emit("$(BIN_DIR)/libsteam_api.dylib: $(SRCDIR)/macos_arm64/steam_api_stub.c")
    emit("\t@mkdir -p $(BIN_DIR)")
    emit("\t@if [ ! -f $@ ] || codesign -dv $@ 2>&1 | grep -q \"Signature=adhoc\"; then \\")
    emit("\t\t$(CC) $(ARCH_FLAGS) -O2 -dynamiclib -install_name @loader_path/libsteam_api.dylib \\")
    emit("\t\t\t$(SRCDIR)/macos_arm64/steam_api_stub.c -o $@ && \\")
    emit("\t\t$(CODESIGN) --force --sign - $@; \\")
    emit("\tfi")
    emit("")

    all_dep_vars: List[str] = []

    for res in resolved:
        spec = res.spec
        uname = spec.name.upper()
        out_var = target_out_var(spec)
        inc_flags = " ".join(format_include_flag(i) for i in res.includes)
        def_flags = " ".join(format_define_flag(d) for d in res.defines)
        extra_cf = " ".join(spec.extra_cflags)
        extra_cxxf = " ".join(spec.extra_cxxflags)

        emit(f"# === {spec.name} ({spec.output}) ===")
        if res.skipped_archives:
            emit(f"# Skipped prebuilt/incompatible archives: {', '.join(res.skipped_archives)}")
        emit(f"TARGET_{uname}_CFLAGS := {def_flags} {inc_flags} {extra_cf}".rstrip())
        emit(f"TARGET_{uname}_CXXFLAGS := {def_flags} {inc_flags} {extra_cxxf}".rstrip())

        objs_var = f"TARGET_{uname}_OBJS"
        deps_var = f"TARGET_{uname}_DEPS"
        all_dep_vars.append(f"$({deps_var})")

        if spec.wildcard_globs:
            srcs_var = f"TARGET_{uname}_SRCS"
            globs = " ".join(f"$(SRCDIR)/{g}" for g in spec.wildcard_globs)
            raw_glob = f"$(sort $(wildcard {globs}))"
            if spec.exclude_sources:
                ex_globs: List[str] = []
                for g in spec.wildcard_globs:
                    g_dir = posixpath.dirname(g)
                    g_ext = posixpath.splitext(g)[1]
                    for ex in spec.exclude_sources:
                        ex_ext = posixpath.splitext(ex)[1]
                        if g_ext and ex_ext and g_ext != ex_ext:
                            continue
                        ex_globs.append(f"$(SRCDIR)/{g_dir}/{ex}")
                if ex_globs:
                    emit(f"{srcs_var} := $(filter-out $(wildcard {' '.join(ex_globs)}),{raw_glob})")
                else:
                    emit(f"{srcs_var} := {raw_glob}")
            else:
                emit(f"{srcs_var} := {raw_glob}")
            emit(
                f"{objs_var} := "
                f"$(patsubst $(SRCDIR)/%.cpp,$(OBJ_DIR)/{spec.name}/%.o,$(filter %.cpp,$({srcs_var}))) "
                f"$(patsubst $(SRCDIR)/%.mm,$(OBJ_DIR)/{spec.name}/%.o,$(filter %.mm,$({srcs_var}))) "
                f"$(patsubst $(SRCDIR)/%.c,$(OBJ_DIR)/{spec.name}/%.o,$(filter %.c,$({srcs_var})))"
            )
            emit(f"{deps_var} := $({objs_var}:.o=.d)")
            emit(f"$(OBJ_DIR)/{spec.name}/%.o: $(SRCDIR)/%.cpp")
            emit("\t@mkdir -p $(dir $@)")
            emit(f"\t$(CXX) $(BASE_CXXFLAGS) $(TARGET_{uname}_CXXFLAGS) $(COMMON_INCLUDES) -c $< -o $@")
            emit(f"$(OBJ_DIR)/{spec.name}/%.o: $(SRCDIR)/%.mm")
            emit("\t@mkdir -p $(dir $@)")
            emit(f"\t$(CXX) $(BASE_CXXFLAGS) -ObjC++ $(TARGET_{uname}_CXXFLAGS) $(COMMON_INCLUDES) -c $< -o $@")
            emit(f"$(OBJ_DIR)/{spec.name}/%.o: $(SRCDIR)/%.c")
            emit("\t@mkdir -p $(dir $@)")
            emit(f"\t$(CC) $(BASE_CFLAGS) $(TARGET_{uname}_CFLAGS) $(COMMON_INCLUDES) -c $< -o $@")
        else:
            c_srcs = [s for s in res.sources if s.endswith(".c") and s not in res.per_file_defines]
            m_srcs = [s for s in res.sources if s.endswith(".m") and s not in res.per_file_defines]
            cpp_srcs = [
                s
                for s in res.sources
                if posixpath.splitext(s)[1].lower() in (".cpp", ".cc", ".cxx")
                and s not in res.per_file_defines
            ]
            mm_srcs = [s for s in res.sources if s.endswith(".mm") and s not in res.per_file_defines]
            asm_srcs = [
                s for s in res.sources if posixpath.splitext(s)[1].lower() in (".s",)
                and s not in res.per_file_defines
            ]

            obj_paths: List[str] = []
            for src in res.sources:
                stem = posixpath.splitext(src)[0]
                while stem.startswith("../"):
                    stem = "_up_/" + stem[3:]
                obj_paths.append(f"$(OBJ_DIR)/{spec.name}/{stem}.o")

            # Format object list cleanly in wrapped Make lines.
            if obj_paths:
                emit(f"{objs_var} := \\")
                for idx, obj in enumerate(obj_paths):
                    suffix = " \\" if idx + 1 < len(obj_paths) else ""
                    emit(f"\t{obj}{suffix}")
            else:
                emit(f"{objs_var} :=")
            emit(f"{deps_var} := $({objs_var}:.o=.d)")

            # Pattern rules for standard sources of this target.
            if cpp_srcs:
                exts = sorted({posixpath.splitext(s)[1] for s in cpp_srcs})
                for ext in exts:
                    emit(f"$(OBJ_DIR)/{spec.name}/%.o: $(SRCDIR)/%{ext}")
                    emit("\t@mkdir -p $(dir $@)")
                    emit(f"\t$(CXX) $(BASE_CXXFLAGS) $(TARGET_{uname}_CXXFLAGS) $(COMMON_INCLUDES) -c $< -o $@")
            if mm_srcs:
                emit(f"$(OBJ_DIR)/{spec.name}/%.o: $(SRCDIR)/%.mm")
                emit("\t@mkdir -p $(dir $@)")
                emit(f"\t$(CXX) $(BASE_CXXFLAGS) -ObjC++ $(TARGET_{uname}_CXXFLAGS) $(COMMON_INCLUDES) -c $< -o $@")
            if c_srcs:
                emit(f"$(OBJ_DIR)/{spec.name}/%.o: $(SRCDIR)/%.c")
                emit("\t@mkdir -p $(dir $@)")
                emit(f"\t$(CC) $(BASE_CFLAGS) $(TARGET_{uname}_CFLAGS) $(COMMON_INCLUDES) -c $< -o $@")
            if m_srcs:
                emit(f"$(OBJ_DIR)/{spec.name}/%.o: $(SRCDIR)/%.m")
                emit("\t@mkdir -p $(dir $@)")
                emit(f"\t$(CC) $(BASE_CFLAGS) -ObjC $(TARGET_{uname}_CFLAGS) $(COMMON_INCLUDES) -c $< -o $@")
            if asm_srcs:
                exts = sorted({posixpath.splitext(s)[1] for s in asm_srcs})
                for ext in exts:
                    emit(f"$(OBJ_DIR)/{spec.name}/%.o: $(SRCDIR)/%{ext}")
                    emit("\t@mkdir -p $(dir $@)")
                    emit(f"\t$(CC) $(ARCH_FLAGS) $(DEP_FLAGS) -c $< -o $@")

            # Explicit rules for any source with per-file preprocessor definitions.
            for src, extra_defs in res.per_file_defines.items():
                if src not in res.sources:
                    continue
                stem = posixpath.splitext(src)[0]
                obj = f"$(OBJ_DIR)/{spec.name}/{stem}.o"
                pflags = " ".join(format_define_flag(d) for d in extra_defs)
                ext = posixpath.splitext(src)[1].lower()
                emit(f"{obj}: $(SRCDIR)/{src}")
                emit("\t@mkdir -p $(dir $@)")
                if ext == ".c":
                    emit(f"\t$(CC) $(BASE_CFLAGS) $(TARGET_{uname}_CFLAGS) $(COMMON_INCLUDES) {pflags} -c $< -o $@")
                elif ext == ".mm":
                    emit(f"\t$(CXX) $(BASE_CXXFLAGS) -ObjC++ $(TARGET_{uname}_CXXFLAGS) $(COMMON_INCLUDES) {pflags} -c $< -o $@")
                else:
                    emit(f"\t$(CXX) $(BASE_CXXFLAGS) $(TARGET_{uname}_CXXFLAGS) $(COMMON_INCLUDES) {pflags} -c $< -o $@")

        if spec.generated_headers:
            gen_var = f"TARGET_{uname}_GEN_HEADERS"
            gen_outs = [out_hdr for _, out_hdr, _ in spec.generated_headers]
            emit(f"{gen_var} := {' '.join(gen_outs)}")
            for src_nut, out_hdr, sym_name in spec.generated_headers:
                emit(f"{out_hdr}: $(SRCDIR)/{src_nut}")
                emit("\t@mkdir -p $(dir $@)")
                emit(f"\tperl $(SRCDIR)/devtools/bin/texttoarray.pl $< {sym_name} > $@")
            emit(f"$({objs_var}): | $({gen_var})")

        prereqs, order_only, link_flags, fw_flags = resolve_link_inputs(res)
        prereq_str = " ".join([f"$({objs_var})"] + prereqs)
        oo_str = f" | {' '.join(order_only)}" if order_only else ""
        emit(f"{out_var}: {prereq_str}{oo_str}")
        if spec.wildcard_globs:
            emit(
                f"\t@if [ -z \"$({objs_var})\" ]; then "
                f"echo \"error: no source files matched for {spec.name}\" >&2; exit 1; fi"
            )
        if spec.kind == "lib":
            emit("\t@mkdir -p $(dir $@)")
            emit(f"\trm -f $@ && $(AR) rcs $@ $({objs_var})")
        elif spec.kind == "dylib":
            emit("\t@mkdir -p $(dir $@)")
            all_link = " ".join(link_flags + fw_flags)
            emit(
                f"\t$(CXX) $(LDFLAGS_BASE) -dynamiclib -install_name @loader_path/{spec.output} "
                f"$({objs_var}) {all_link} -o $@"
            )
            emit("\t$(CODESIGN) --force --sign - $@")
        else:  # exe
            emit("\t@mkdir -p $(dir $@)")
            all_link = " ".join(link_flags + fw_flags)
            emit(f"\t$(CXX) $(LDFLAGS_BASE) $({objs_var}) {all_link} -o $@")
            emit("\t$(CODESIGN) --force --sign - $@")

        aliases = [spec.name]
        if spec.output != spec.name:
            aliases.append(spec.output)
        emit(f".PHONY: {' '.join(aliases)}")
        for alias in aliases:
            emit(f"{alias}: {out_var}")
        emit("")

    emit("list:")
    emit("\t@echo 'Phase 2A core:' $(PHASE2A_CORE_TARGETS)")
    emit("\t@echo 'Phase 2A all :' $(PHASE2A_TARGETS)")
    emit("\t@echo 'Phase 2B libs:' $(PHASE2B_LIB_TARGETS)")
    emit("\t@echo 'Phase 2B all :' $(PHASE2B_TARGETS)")
    emit("")
    emit(f"-include {' '.join(all_dep_vars)}")
    emit("")

    out_path.parent.mkdir(parents=True, exist_ok=True)
    out_path.write_text("\n".join(lines), encoding="utf-8")


def main() -> int:
    resolved = [VpcResolver(spec).resolve() for spec in TARGETS]
    out_makefile = REPO_ROOT / "build_arm64" / "Makefile"
    emit_makefile(resolved, out_makefile)

    print(f"Generated {out_makefile} with {len(resolved)} targets:")
    for res in resolved:
        src_desc = (
            f"wildcard({', '.join(res.spec.wildcard_globs)})"
            if res.spec.wildcard_globs
            else f"{len(res.sources)} sources"
        )
        print(
            f"  [{res.spec.phase:6s}] {res.spec.output:26s} ({src_desc}, "
            f"{len(res.libs)} libs, {len(res.frameworks)} frameworks)"
        )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
