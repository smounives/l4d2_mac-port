#!/usr/bin/env python3
"""Build a self-contained macOS .pkg installer for Left 4 Dead 2 Apple Silicon (arm64).

The generated .pkg automatically locates Steam's Left 4 Dead 2 installation
(including custom Steam Library folders defined in libraryfolders.vdf), backs up
original overwritten files into <GAMEROOT>/_backup_left4dead2_arm/ (with manifest.txt
and restore.sh), merges the ARM64 Metal + Havok binaries without overwriting
original game assets or Valve's universal libsteam_api.dylib, clears quarantine
attributes, registers Left 4 Dead 2.app, and cleans up temporary staging files.
"""

import argparse
import hashlib
import os
import plistlib
import shutil
import subprocess
import sys
import tempfile

SCRIPT_DIR = os.path.dirname(os.path.abspath(__file__))
REPO_ROOT = os.path.dirname(os.path.dirname(SCRIPT_DIR))
DEFAULT_BUILD_BIN = os.path.join(REPO_ROOT, "build_arm64", "bin")
DEFAULT_VERSION = "2.2.4.3"
DEFAULT_OUTPUT = os.path.join(
    REPO_ROOT, "build_arm64", f"L4D2-macOS-arm64-{DEFAULT_VERSION}.pkg"
)

PKG_IDENTIFIER = "com.l4d2macport.arm64.patch"
STAGE_INSTALL_LOC = "/Library/Caches/L4D2-macOS-arm64-patch-stage"
SDL3_SRC = "/opt/homebrew/opt/sdl3/lib/libSDL3.0.dylib"

GAME_MOD_DYLIBS = {"client.dylib", "server.dylib", "matchmaking.dylib"}
SKIP_BIN_DYLIBS = {"libsteam_api.dylib", "vphysics.dylib", "vphysics_havok.dylib"} | GAME_MOD_DYLIBS

HL2_SH = """#!/bin/bash

GAMEROOT=$(cd "${0%/*}" && echo "$PWD")

# Workaround macOS SIP stripping DYLD_INSERT_LIBRARIES across system shells.
if [ -n "${STEAM_DYLD_INSERT_LIBRARIES:-}" ] && [ -z "${DYLD_INSERT_LIBRARIES:-}" ]; then
    export DYLD_INSERT_LIBRARIES="$STEAM_DYLD_INSERT_LIBRARIES"
fi

export DYLD_LIBRARY_PATH="${GAMEROOT}/bin:${GAMEROOT}${DYLD_LIBRARY_PATH:+:$DYLD_LIBRARY_PATH}"
export SteamAppId=550
export SteamGameId=550

ulimit -n 2048 || true
cd "$GAMEROOT" || exit 1

if [ -f pathmatch.inf ]; then
    export ENABLE_PATHMATCH=1
fi

HAS_GAME=0
HAS_STEAM=0
HAS_INSECURE=0
for arg in "$@"; do
    case "$arg" in
        -game) HAS_GAME=1 ;;
        -steam) HAS_STEAM=1 ;;
        -insecure) HAS_INSECURE=1 ;;
    esac
done

ARGS=()
[ "$HAS_GAME" -eq 0 ] && ARGS+=(-game left4dead2)
[ "$HAS_STEAM" -eq 0 ] && [ "$HAS_INSECURE" -eq 0 ] && ARGS+=(-steam)
[ $# -gt 0 ] && ARGS+=("$@")

GAMEEXE="${GAMEROOT}/Left 4 Dead 2.app/Contents/MacOS/hl2_osx"
[ -x "$GAMEEXE" ] || GAMEEXE="${GAMEROOT}/hl2_osx"

STATUS=42
while [ "$STATUS" -eq 42 ]; do
    "${GAMEEXE}" "${ARGS[@]}"
    STATUS=$?
done
exit "$STATUS"
"""

COMMON_FIND_L4D2_SH = r'''
set -euo pipefail

resolve_user_context() {
    CONSOLE_USER="$(stat -f '%Su' /dev/console 2>/dev/null || true)"
    USER_HOME=""
    if [[ -n "${HOME:-}" && "$HOME" != "/" && "$HOME" != "/var/root" && -d "$HOME/Library" ]]; then
        USER_HOME="$HOME"
    fi
    if [[ -z "$USER_HOME" && -n "$CONSOLE_USER" && "$CONSOLE_USER" != "root" && "$CONSOLE_USER" != "loginwindow" ]]; then
        USER_HOME="$(dscl . -read "/Users/$CONSOLE_USER" NFSHomeDirectory 2>/dev/null | sed 's/^NFSHomeDirectory: //')"
    fi
    if [[ -z "$USER_HOME" ]]; then
        USER_HOME="${HOME:-/tmp}"
    fi
    LOG_DIR="$USER_HOME/Library/Logs"
    mkdir -p "$LOG_DIR" 2>/dev/null || LOG_DIR="/tmp"
    LOG_FILE="$LOG_DIR/L4D2-macOS-arm64-Installer.log"
}

log_msg() {
    local ts
    ts="$(date '+%Y-%m-%d %H:%M:%S')"
    printf '[%s] %s\n' "$ts" "$*" >>"$LOG_FILE" 2>/dev/null || true
    printf '%s\n' "$*" >&2
}

is_valid_l4d2_dir() {
    local d="$1"
    [[ -n "$d" && -d "$d/left4dead2" && -f "$d/bin/libsteam_api.dylib" ]]
}

parse_vdf_library_paths() {
    local vdf="$1"
    [[ -f "$vdf" ]] || return 0
    awk -F'"' '$1 ~ /^[[:space:]]*$/ && tolower($2) == "path" && $3 ~ /^[[:space:]]*$/ && NF >= 4 { print $4 }' "$vdf" \
        | sed 's/\\\\/\//g'
}

find_l4d2_dir() {
    if [[ -n "${L4D2_GAME_DIR:-}" ]] && is_valid_l4d2_dir "$L4D2_GAME_DIR"; then
        printf '%s\n' "$L4D2_GAME_DIR"
        return 0
    fi

    local default_dir="$USER_HOME/Library/Application Support/Steam/steamapps/common/Left 4 Dead 2"
    if is_valid_l4d2_dir "$default_dir"; then
        printf '%s\n' "$default_dir"
        return 0
    fi

    local vdf_candidates=(
        "$USER_HOME/Library/Application Support/Steam/steamapps/libraryfolders.vdf"
        "$USER_HOME/Library/Application Support/Steam/config/libraryfolders.vdf"
    )
    local vdf lib_path cand
    for vdf in "${vdf_candidates[@]}"; do
        while IFS= read -r lib_path; do
            [[ -n "$lib_path" ]] || continue
            cand="${lib_path%/}/steamapps/common/Left 4 Dead 2"
            if is_valid_l4d2_dir "$cand"; then
                printf '%s\n' "$cand"
                return 0
            fi
        done < <(parse_vdf_library_paths "$vdf")
    done

    return 1
}
'''

PREINSTALL_SH = "#!/bin/bash\n" + COMMON_FIND_L4D2_SH + r'''
resolve_user_context
log_msg "=== L4D2 macOS arm64 preinstall start ==="

if [[ "$(uname -m)" != "arm64" ]] && [[ "$(sysctl -n hw.optional.arm64 2>/dev/null || echo 0)" != "1" ]]; then
    log_msg "错误：本补丁仅支持 Apple Silicon (M 系列 arm64) Mac。"
    log_msg "ERROR: Apple Silicon (arm64) Mac is required."
    exit 1
fi

GAME_DIR="$(find_l4d2_dir || true)"
if [[ -z "$GAME_DIR" ]]; then
    log_msg "错误：未找到 Steam 版 Left 4 Dead 2 安装目录（需包含 left4dead2 与 bin/libsteam_api.dylib）。"
    log_msg "请先在 Steam 安装一次 Left 4 Dead 2，或先在 Steam 验证游戏文件完整性后重试。"
    log_msg "ERROR: Could not locate Steam Left 4 Dead 2 installation."
    exit 1
fi
log_msg "Detected Left 4 Dead 2 directory: $GAME_DIR"

if pgrep -x hl2_osx >/dev/null 2>&1; then
    log_msg "Stopping running hl2_osx before patching..."
    pkill -TERM -x hl2_osx >/dev/null 2>&1 || true
    for _ in 1 2 3 4 5 6; do
        pgrep -x hl2_osx >/dev/null 2>&1 || break
        sleep 0.5
    done
    pkill -KILL -x hl2_osx >/dev/null 2>&1 || true
fi

exit 0
'''

POSTINSTALL_SH = "#!/bin/bash\n" + COMMON_FIND_L4D2_SH + r'''
resolve_user_context
log_msg "=== L4D2 macOS arm64 postinstall start ==="

STAGE_ROOT="${2:-$USER_HOME/Library/Caches/L4D2-macOS-arm64-patch-stage}"
STAGE_DIR="$STAGE_ROOT/L4D2-macOS-arm64-patch"
if [[ ! -d "$STAGE_DIR" ]]; then
    ALT_ROOT="$USER_HOME/Library/Caches/L4D2-macOS-arm64-patch-stage"
    if [[ -d "$ALT_ROOT/L4D2-macOS-arm64-patch" ]]; then
        STAGE_ROOT="$ALT_ROOT"
        STAGE_DIR="$ALT_ROOT/L4D2-macOS-arm64-patch"
    else
        log_msg "ERROR: Missing staged payload directory: $STAGE_DIR"
        exit 1
    fi
fi

GAME_DIR="$(find_l4d2_dir || true)"
if [[ -z "$GAME_DIR" ]]; then
    log_msg "ERROR: Left 4 Dead 2 installation not found during postinstall."
    exit 1
fi

BACKUP_DIR="$GAME_DIR/_backup_left4dead2_arm"
ENGINE_ARCHS="$(lipo -archs "$GAME_DIR/bin/engine.dylib" 2>/dev/null || echo unknown)"

write_restore_script() {
    local dst_dir="$1"
    cat > "$dst_dir/restore.sh" <<'RESTORE_EOF'
#!/bin/bash
set -euo pipefail

BACKUP_DIR="$(cd "$(dirname "$0")" && pwd)"
GAME_DIR="$(dirname "$BACKUP_DIR")"
MANIFEST="$BACKUP_DIR/manifest.txt"

if [[ ! -f "$MANIFEST" ]]; then
    echo "ERROR: Missing manifest: $MANIFEST" >&2
    exit 1
fi

restored_cnt=0
removed_files=0
removed_dirs=0

while IFS= read -r line; do
    case "$line" in
        "OVERWRITTEN: "*)
            rel="${line#OVERWRITTEN: }"
            [[ -n "$rel" && "$rel" != *".."* && "$rel" != /* ]] || continue
            [[ "$rel" == "bin/libsteam_api.dylib" || "$rel" == _backup_* ]] && continue
            src="$BACKUP_DIR/$rel"
            dst="$GAME_DIR/$rel"
            mkdir -p "$(dirname "$dst")"
            if [[ -L "$src" ]]; then
                ln -sfn "$(readlink "$src")" "$dst"
                restored_cnt=$((restored_cnt + 1))
            elif [[ -e "$src" ]]; then
                cp -pf "$src" "$dst"
                restored_cnt=$((restored_cnt + 1))
            fi
            ;;
        "ADDED: "*)
            rel="${line#ADDED: }"
            [[ -n "$rel" && "$rel" != *".."* && "$rel" != /* ]] || continue
            [[ "$rel" == "bin/libsteam_api.dylib" || "$rel" == _backup_* ]] && continue
            if [[ -e "$GAME_DIR/$rel" || -L "$GAME_DIR/$rel" ]]; then
                rm -f "$GAME_DIR/$rel"
                removed_files=$((removed_files + 1))
            fi
            ;;
        "ADDED_DIR: "*)
            rel="${line#ADDED_DIR: }"
            [[ -n "$rel" && "$rel" != *".."* && "$rel" != /* ]] || continue
            [[ "$rel" == _backup_* ]] && continue
            if [[ -d "$GAME_DIR/$rel" ]]; then
                rm -rf "$GAME_DIR/$rel"
                removed_dirs=$((removed_dirs + 1))
            fi
            ;;
    esac
done < "$MANIFEST"

echo "[restore] Restored $restored_cnt file(s), removed $removed_files added file(s) and $removed_dirs added dir(s) in: $GAME_DIR"
echo "[restore] Backup preserved at: $BACKUP_DIR"
RESTORE_EOF
    chmod 755 "$dst_dir/restore.sh"
}

if [[ ! -d "$BACKUP_DIR" ]] || [[ "$ENGINE_ARCHS" != *"arm64"* && "$ENGINE_ARCHS" != "unknown" ]]; then
    log_msg "Creating backup of original files at: $BACKUP_DIR"
    TMP_BACKUP="${BACKUP_DIR}.tmp.$$"
    rm -rf "$TMP_BACKUP"
    mkdir -p "$TMP_BACKUP"
    MANIFEST="$TMP_BACKUP/manifest.txt"
    {
        printf '# Left 4 Dead 2 original files backup created %s\n' "$(date -u '+%Y-%m-%dT%H:%M:%SZ')"
        printf '# GameDir: %s\n' "$GAME_DIR"
    } > "$MANIFEST"

    if [[ ! -d "$GAME_DIR/Left 4 Dead 2.app" ]]; then
        printf 'ADDED_DIR: Left 4 Dead 2.app\n' >> "$MANIFEST"
    fi

    backed_cnt=0
    added_cnt=0
    while IFS= read -r item; do
        rel="${item#./}"
        [[ -n "$rel" ]] || continue
        [[ "$rel" == "bin/libsteam_api.dylib" ]] && continue
        if [[ -e "$GAME_DIR/$rel" || -L "$GAME_DIR/$rel" ]]; then
            mkdir -p "$TMP_BACKUP/$(dirname "$rel")"
            if [[ -L "$GAME_DIR/$rel" ]]; then
                ln -sfn "$(readlink "$GAME_DIR/$rel")" "$TMP_BACKUP/$rel"
            else
                cp -pf "$GAME_DIR/$rel" "$TMP_BACKUP/$rel"
            fi
            printf 'OVERWRITTEN: %s\n' "$rel" >> "$MANIFEST"
            backed_cnt=$((backed_cnt + 1))
        else
            printf 'ADDED: %s\n' "$rel" >> "$MANIFEST"
            added_cnt=$((added_cnt + 1))
        fi
    done < <(cd "$STAGE_DIR" && find . \( -type f -o -type l \) | LC_ALL=C sort)

    write_restore_script "$TMP_BACKUP"
    rm -rf "$BACKUP_DIR"
    mv "$TMP_BACKUP" "$BACKUP_DIR"
    log_msg "Backup complete: $backed_cnt backed up, $added_cnt added entries recorded in $BACKUP_DIR"
else
    log_msg "Preserving existing backup at: $BACKUP_DIR (bin/engine.dylib arch: $ENGINE_ARCHS)"
    if [[ ! -f "$BACKUP_DIR/manifest.txt" ]]; then
        printf '# Left 4 Dead 2 backup manifest initialized %s\n# GameDir: %s\n' \
            "$(date -u '+%Y-%m-%dT%H:%M:%SZ')" "$GAME_DIR" > "$BACKUP_DIR/manifest.txt"
    fi
    if [[ ! -x "$BACKUP_DIR/restore.sh" ]]; then
        write_restore_script "$BACKUP_DIR"
    fi
    while IFS= read -r item; do
        rel="${item#./}"
        [[ -n "$rel" ]] || continue
        [[ "$rel" == "bin/libsteam_api.dylib" ]] && continue
        if grep -Fqx "OVERWRITTEN: $rel" "$BACKUP_DIR/manifest.txt" 2>/dev/null || \
           grep -Fqx "ADDED: $rel" "$BACKUP_DIR/manifest.txt" 2>/dev/null; then
            continue
        fi
        if [[ -e "$GAME_DIR/$rel" || -L "$GAME_DIR/$rel" ]]; then
            farchs="$(lipo -archs "$GAME_DIR/$rel" 2>/dev/null || echo non-macho)"
            if [[ "$farchs" != *"arm64"* ]]; then
                mkdir -p "$BACKUP_DIR/$(dirname "$rel")"
                if [[ -L "$GAME_DIR/$rel" ]]; then
                    ln -sfn "$(readlink "$GAME_DIR/$rel")" "$BACKUP_DIR/$rel"
                else
                    cp -pf "$GAME_DIR/$rel" "$BACKUP_DIR/$rel"
                fi
                printf 'OVERWRITTEN: %s\n' "$rel" >> "$BACKUP_DIR/manifest.txt"
            fi
        else
            printf 'ADDED: %s\n' "$rel" >> "$BACKUP_DIR/manifest.txt"
        fi
    done < <(cd "$STAGE_DIR" && find . \( -type f -o -type l \) | LC_ALL=C sort)
fi

log_msg "Merging patch $STAGE_DIR -> $GAME_DIR"
ditto "$STAGE_DIR" "$GAME_DIR"

rm -f "$GAME_DIR/bin/vphysics_havok.dylib"

xattr -dr com.apple.quarantine \
    "$GAME_DIR/Left 4 Dead 2.app" \
    "$GAME_DIR/hl2_osx" \
    "$GAME_DIR/hl2.sh" \
    "$GAME_DIR/bin" \
    "$GAME_DIR/left4dead2/bin" 2>/dev/null || true

touch "$GAME_DIR/Left 4 Dead 2.app" 2>/dev/null || true
LSREGISTER="/System/Library/Frameworks/CoreServices.framework/Frameworks/LaunchServices.framework/Support/lsregister"
if [[ -x "$LSREGISTER" ]]; then
    "$LSREGISTER" -f "$GAME_DIR/Left 4 Dead 2.app" >/dev/null 2>&1 || true
fi

if [[ "$(id -u)" -eq 0 && -n "$CONSOLE_USER" && "$CONSOLE_USER" != "root" ]]; then
    chown -R "$CONSOLE_USER" \
        "$GAME_DIR/Left 4 Dead 2.app" \
        "$GAME_DIR/hl2_osx" \
        "$GAME_DIR/hl2.sh" \
        "$GAME_DIR/bin" \
        "$GAME_DIR/left4dead2/bin" \
        "$BACKUP_DIR" 2>/dev/null || true
fi

rm -rf "$STAGE_ROOT" 2>/dev/null || true
log_msg "Installed successfully to: $GAME_DIR"
exit 0
'''


def run(cmd):
    p = subprocess.run(cmd, capture_output=True, text=True)
    if p.returncode != 0:
        raise RuntimeError(
            f"Command failed ({p.returncode}): {' '.join(cmd)}\nstdout={p.stdout}\nstderr={p.stderr}"
        )
    return p.stdout


def otool_deps(path: str):
    out = run(["otool", "-L", path])
    deps = []
    for line in out.splitlines()[1:]:
        line = line.strip()
        if line:
            deps.append(line.split(" (")[0])
    return deps


def otool_rpaths(path: str):
    out = run(["otool", "-l", path])
    rpaths = []
    lines = out.splitlines()
    for i, line in enumerate(lines):
        if "cmd LC_RPATH" in line:
            for j in range(i + 1, min(i + 5, len(lines))):
                s = lines[j].strip()
                if s.startswith("path "):
                    rpaths.append(s.split("path ", 1)[1].split(" (offset")[0])
                    break
    return rpaths


def stage_self_contained_patch(build_bin: str, patch_dir: str) -> None:
    bin_dir = os.path.join(patch_dir, "bin")
    mod_bin_dir = os.path.join(patch_dir, "left4dead2", "bin")
    app_dir = os.path.join(patch_dir, "Left 4 Dead 2.app")
    app_macos = os.path.join(app_dir, "Contents", "MacOS")
    app_res = os.path.join(app_dir, "Contents", "Resources")

    for d in (bin_dir, mod_bin_dir, app_macos, app_res):
        os.makedirs(d, exist_ok=True)

    # 1. Root hl2_osx and .app bundle
    src_exe = os.path.join(build_bin, "hl2_osx")
    if not os.path.isfile(src_exe):
        raise FileNotFoundError(f"Missing {src_exe}")
    dst_root_exe = os.path.join(patch_dir, "hl2_osx")
    shutil.copy2(src_exe, dst_root_exe)
    os.chmod(dst_root_exe, 0o755)

    shutil.copy2(
        os.path.join(SCRIPT_DIR, "hl2_osx_Info.plist"),
        os.path.join(app_dir, "Contents", "Info.plist"),
    )
    shutil.copy2(os.path.join(SCRIPT_DIR, "game.icns"), os.path.join(app_res, "game.icns"))
    shutil.copy2(os.path.join(SCRIPT_DIR, "Assets.car"), os.path.join(app_res, "Assets.car"))
    dst_app_exe = os.path.join(app_macos, "hl2_osx")
    shutil.copy2(src_exe, dst_app_exe)
    os.chmod(dst_app_exe, 0o755)

    # 2. hl2.sh
    hl2_sh_path = os.path.join(patch_dir, "hl2.sh")
    with open(hl2_sh_path, "w", encoding="utf-8", newline="\n") as f:
        f.write(HL2_SH)
    os.chmod(hl2_sh_path, 0o755)

    # 3. Game-mod dylibs -> left4dead2/bin/
    for name in sorted(GAME_MOD_DYLIBS):
        src = os.path.join(build_bin, name)
        if not os.path.isfile(src):
            raise FileNotFoundError(f"Missing {src}")
        dst = os.path.join(mod_bin_dir, name)
        shutil.copy2(src, dst)
        os.chmod(dst, 0o755)
        if "@loader_path/../../bin" not in otool_rpaths(dst):
            run(["install_name_tool", "-add_rpath", "@loader_path/../../bin", dst])
        for dep in otool_deps(dst):
            if dep in (
                "@loader_path/libtier0.dylib",
                "@loader_path/libvstdlib.dylib",
                "@loader_path/libsteam_api.dylib",
            ):
                run(["install_name_tool", "-change", dep, f"@rpath/{os.path.basename(dep)}", dst])

    # 4. Core engine dylibs -> bin/
    core_copied = []
    for fname in sorted(os.listdir(build_bin)):
        if not fname.endswith(".dylib") or fname in SKIP_BIN_DYLIBS:
            continue
        src = os.path.join(build_bin, fname)
        if not os.path.isfile(src):
            continue
        dst = os.path.join(bin_dir, fname)
        shutil.copy2(src, dst)
        os.chmod(dst, 0o755)
        core_copied.append(dst)
    print(f"[stage] Copied {len(core_copied)} core dylibs into bin/")

    # 5. Prebuilt Havok vphysics_havok.dylib -> bin/vphysics.dylib
    src_havok = os.path.join(build_bin, "vphysics_havok.dylib")
    if not os.path.isfile(src_havok):
        raise FileNotFoundError(f"Missing Havok vphysics binary: {src_havok}")
    dst_havok = os.path.join(bin_dir, "vphysics.dylib")
    shutil.copy2(src_havok, dst_havok)
    os.chmod(dst_havok, 0o755)

    # 6. BFS transitive third-party Homebrew/local dylib discovery
    scan_queue = [dst_root_exe, dst_app_exe, dst_havok] + core_copied + [
        os.path.join(mod_bin_dir, n) for n in sorted(GAME_MOD_DYLIBS)
    ]
    scanned = set()
    bundled_third_party = {}

    def maybe_resolve_dep(owner_path: str, dep: str):
        if dep.startswith("/opt/homebrew/") or dep.startswith("/usr/local/"):
            return os.path.realpath(dep)
        if (dep.startswith("@rpath/") or dep.startswith("@loader_path/")) and (
            owner_path.startswith("/opt/homebrew/") or owner_path.startswith("/usr/local/")
        ):
            cand = os.path.join(os.path.dirname(owner_path), os.path.basename(dep))
            if os.path.exists(cand):
                return os.path.realpath(cand)
        return None

    while scan_queue:
        cur = scan_queue.pop(0)
        if cur in scanned:
            continue
        scanned.add(cur)
        for dep in otool_deps(cur):
            real = maybe_resolve_dep(cur, dep)
            if real:
                want_name = os.path.basename(dep)
                if want_name not in bundled_third_party:
                    bundled_third_party[want_name] = real
                    scan_queue.append(real)

    for want_name, real in sorted(bundled_third_party.items()):
        dst = os.path.join(bin_dir, want_name)
        shutil.copy2(real, dst)
        os.chmod(dst, 0o755)
        print(f"[stage] Bundled dep {want_name} <- {real}")

    # Bundle SDL3 for sdl2-compat dlopen("@loader_path/libSDL3.dylib")
    sdl3_real = os.path.realpath(SDL3_SRC)
    if not os.path.isfile(sdl3_real):
        raise FileNotFoundError(f"Missing SDL3 runtime at {sdl3_real}")
    sdl3_dst = os.path.join(bin_dir, "libSDL3.0.dylib")
    shutil.copy2(sdl3_real, sdl3_dst)
    os.chmod(sdl3_dst, 0o755)
    os.symlink("libSDL3.0.dylib", os.path.join(bin_dir, "libSDL3.dylib"))
    print("[stage] Bundled SDL3 runtime: libSDL3.0.dylib + symlink libSDL3.dylib -> libSDL3.0.dylib")

    # 7. Relocate install names
    bin_real_dylibs = [
        os.path.join(bin_dir, f)
        for f in sorted(os.listdir(bin_dir))
        if f.endswith(".dylib") and not os.path.islink(os.path.join(bin_dir, f))
    ]
    bundled_names = {os.path.basename(p) for p in bin_real_dylibs} | {"libSDL3.dylib"}

    for dylib in bin_real_dylibs:
        bname = os.path.basename(dylib)
        run(["install_name_tool", "-id", f"@loader_path/{bname}", dylib])
        for dep in otool_deps(dylib):
            dep_base = os.path.basename(dep)
            if dep.startswith("/opt/homebrew/") or dep.startswith("/usr/local/") or dep.startswith("/Users/"):
                run(["install_name_tool", "-change", dep, f"@loader_path/{dep_base}", dylib])
            elif dep.startswith("@rpath/") and dep_base in bundled_names:
                run(["install_name_tool", "-change", dep, f"@loader_path/{dep_base}", dylib])

    for exe in (dst_root_exe, dst_app_exe):
        for dep in otool_deps(exe):
            if dep.startswith("/opt/homebrew/") or dep.startswith("/usr/local/") or dep.startswith("/Users/"):
                run(["install_name_tool", "-change", dep, f"@loader_path/bin/{os.path.basename(dep)}", exe])

    for name in sorted(GAME_MOD_DYLIBS):
        mod_dylib = os.path.join(mod_bin_dir, name)
        for dep in otool_deps(mod_dylib):
            if dep.startswith("/opt/homebrew/") or dep.startswith("/usr/local/") or dep.startswith("/Users/"):
                run(["install_name_tool", "-change", dep, f"@rpath/{os.path.basename(dep)}", mod_dylib])

    # 8. Ad-hoc codesign every binary and .app bundle
    all_machos = bin_real_dylibs + [os.path.join(mod_bin_dir, n) for n in sorted(GAME_MOD_DYLIBS)] + [dst_root_exe, dst_app_exe]
    for path in all_machos:
        run(["codesign", "--force", "--sign", "-", path])
    run(["codesign", "--force", "--sign", "-", app_dir])

    # 9. Strict self-containment verification
    for root, dirs, files in os.walk(patch_dir):
        for name in files + dirs:
            p = os.path.join(root, name)
            assert name != "libsteam_api.dylib", f"Forbidden libsteam_api.dylib in stage: {p}"
            assert name != ".DS_Store", f"Forbidden .DS_Store in stage: {p}"

    sdl3_link = os.path.join(bin_dir, "libSDL3.dylib")
    assert os.path.islink(sdl3_link) and os.readlink(sdl3_link) == "libSDL3.0.dylib"
    vphys_sz = os.path.getsize(dst_havok)
    assert vphys_sz > 20_000_000, f"Unexpectedly small Havok vphysics.dylib: {vphys_sz}"
    assert "Bullet" not in run(["otool", "-L", dst_havok])

    bin_entries = set(os.listdir(bin_dir))
    for m in all_machos:
        archs = run(["lipo", "-archs", m]).strip()
        assert archs == "arm64", f"{m} has unexpected archs: {archs}"
        run(["codesign", "--verify", "--strict", m])
        for dep in otool_deps(m):
            assert not dep.startswith("/opt/"), f"Unrelocated /opt/ dep in {m}: {dep}"
            assert not dep.startswith("/usr/local/"), f"Unrelocated /usr/local/ dep in {m}: {dep}"
            assert not dep.startswith("/Users/"), f"Unrelocated /Users/ dep in {m}: {dep}"
            if dep.startswith("@loader_path/") and os.path.dirname(m) == bin_dir:
                tname = dep[len("@loader_path/"):]
                assert tname in bin_entries or tname == "libsteam_api.dylib", f"Missing {dep} for {m}"
            elif dep.startswith("@rpath/"):
                tname = dep[len("@rpath/"):]
                assert tname in bin_entries or tname == "libsteam_api.dylib", f"Missing {dep} for {m}"

    run(["codesign", "--verify", "--deep", "--strict", app_dir])
    print(f"[verify] Verified {len(all_machos)} arm64 binaries + Left 4 Dead 2.app (Havok vphysics={vphys_sz} bytes).")


def build_pkg(build_bin: str, version: str, output_pkg: str) -> None:
    os.makedirs(os.path.dirname(os.path.abspath(output_pkg)), exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="l4d2_pkg_") as work:
        payload_root = os.path.join(work, "payload_root")
        patch_dir = os.path.join(payload_root, "L4D2-macOS-arm64-patch")
        scripts_dir = os.path.join(work, "scripts")
        os.makedirs(scripts_dir, exist_ok=True)

        stage_self_contained_patch(build_bin, patch_dir)

        for fname, content in (("preinstall", PREINSTALL_SH), ("postinstall", POSTINSTALL_SH)):
            p = os.path.join(scripts_dir, fname)
            with open(p, "w", encoding="utf-8", newline="\n") as f:
                f.write(content)
            os.chmod(p, 0o755)

        comp_plist = os.path.join(work, "component.plist")
        run(["pkgbuild", "--analyze", "--root", payload_root, comp_plist])
        with open(comp_plist, "rb") as f:
            components = plistlib.load(f)
        for comp in components:
            comp["BundleIsRelocatable"] = False
            comp["BundleHasStrictIdentifier"] = False
            comp["BundleIsVersionChecked"] = False
            comp["BundleOverwriteAction"] = "upgrade"
        with open(comp_plist, "wb") as f:
            plistlib.dump(components, f)

        comp_pkg = os.path.join(work, "L4D2PatchComponent.pkg")
        run([
            "pkgbuild",
            "--root", payload_root,
            "--component-plist", comp_plist,
            "--scripts", scripts_dir,
            "--identifier", PKG_IDENTIFIER,
            "--version", version,
            "--install-location", STAGE_INSTALL_LOC,
            comp_pkg,
        ])

        dist_xml = os.path.join(work, "distribution.xml")
        with open(dist_xml, "w", encoding="utf-8") as f:
            f.write(f"""<?xml version="1.0" encoding="utf-8"?>
<installer-gui-script minSpecVersion="2">
    <title>Left 4 Dead 2 — Apple Silicon 补丁 ({version})</title>
    <options customize="never" require-scripts="false" hostArchitectures="arm64"/>
    <allowed-os-versions>
        <os-version min="14.0"/>
    </allowed-os-versions>
    <domains enable_anywhere="false" enable_currentUserHomeDirectory="true" enable_localSystem="false"/>
    <choices-outline>
        <line choice="default">
            <line choice="{PKG_IDENTIFIER}"/>
        </line>
    </choices-outline>
    <choice id="default"/>
    <choice id="{PKG_IDENTIFIER}" visible="false">
        <pkg-ref id="{PKG_IDENTIFIER}"/>
    </choice>
    <pkg-ref id="{PKG_IDENTIFIER}" version="{version}" onConclusion="none">L4D2PatchComponent.pkg</pkg-ref>
</installer-gui-script>
""")

        tmp_out = output_pkg + f".tmp.{os.getpid()}"
        if os.path.exists(tmp_out):
            os.remove(tmp_out)
        run([
            "productbuild",
            "--distribution", dist_xml,
            "--package-path", work,
            tmp_out,
        ])
        os.replace(tmp_out, output_pkg)

    size_bytes = os.path.getsize(output_pkg)
    sha = hashlib.sha256()
    with open(output_pkg, "rb") as f:
        while True:
            chunk = f.read(1024 * 1024)
            if not chunk:
                break
            sha.update(chunk)
    print(f"[pkg] Built: {output_pkg}")
    print(f"[pkg] Size: {size_bytes / (1024 * 1024):.2f} MiB ({size_bytes} bytes)")
    print(f"[pkg] SHA-256: {sha.hexdigest()}")


def main():
    parser = argparse.ArgumentParser(description="Build macOS .pkg installer for L4D2 Apple Silicon patch.")
    parser.add_argument("--build-bin", default=DEFAULT_BUILD_BIN, help="Path to build_arm64/bin")
    parser.add_argument("--version", default=DEFAULT_VERSION, help="Package version string")
    parser.add_argument("--output", default=DEFAULT_OUTPUT, help="Output .pkg file path")
    args = parser.parse_args()
    build_pkg(args.build_bin, args.version, args.output)


if __name__ == "__main__":
    main()
