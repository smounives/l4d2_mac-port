#!/usr/bin/env bash
set -euo pipefail

# Backup, deploy, and restore helper for Left 4 Dead 2 macOS arm64 builds.
# Never modifies Steam's original backup once created and never overwrites
# Valve's Developer-ID-signed universal bin/libsteam_api.dylib.

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO_ROOT="$(cd "${SCRIPT_DIR}/../.." && pwd)"
BUILD_BIN="${REPO_ROOT}/build_arm64/bin"
DEFAULT_GAMEROOT="${HOME}/Library/Application Support/Steam/steamapps/common/Left 4 Dead 2"
GAMEROOT="${GAMEROOT:-${DEFAULT_GAMEROOT}}"

DO_BACKUP=0
DO_DEPLOY=0
DO_RESTORE=0

usage() {
    cat <<EOF
Usage: $(basename "$0") [--backup] [--deploy] [--restore] [--gameroot <path>]

Options:
  --backup            Idempotently back up original L4D2 binaries into <GAMEROOT>/_backup_orig_i386/
  --deploy            Deploy arm64 build_arm64/bin artifacts to <GAMEROOT> (auto-runs --backup if absent)
  --restore           Restore original binaries from <GAMEROOT>/_backup_orig_i386/
  --gameroot <path>   Override target Left 4 Dead 2 directory (default: ${DEFAULT_GAMEROOT})
EOF
}

while [[ $# -gt 0 ]]; do
    case "$1" in
        --backup)
            DO_BACKUP=1
            shift
            ;;
        --deploy)
            DO_DEPLOY=1
            shift
            ;;
        --restore)
            DO_RESTORE=1
            shift
            ;;
        --gameroot)
            [[ $# -ge 2 ]] || { echo "error: --gameroot requires a path" >&2; exit 2; }
            GAMEROOT="$2"
            shift 2
            ;;
        -h|--help)
            usage
            exit 0
            ;;
        *)
            echo "error: unknown option '$1'" >&2
            usage >&2
            exit 2
            ;;
    esac
done

if [[ $DO_BACKUP -eq 0 && $DO_DEPLOY -eq 0 && $DO_RESTORE -eq 0 ]]; then
    usage >&2
    exit 2
fi

if [[ $DO_RESTORE -eq 1 && ( $DO_BACKUP -eq 1 || $DO_DEPLOY -eq 1 ) ]]; then
    echo "error: --restore cannot be combined with --backup or --deploy" >&2
    exit 2
fi

if [[ ! -d "$GAMEROOT" || ! -d "$GAMEROOT/bin" || ! -d "$GAMEROOT/left4dead2/bin" ]]; then
    echo "error: invalid L4D2 game root: $GAMEROOT" >&2
    exit 1
fi

BACKUP_DIR="${GAMEROOT}/_backup_orig_i386"
GAME_MOD_DYLIBS=("client.dylib" "server.dylib" "matchmaking.dylib")

is_game_mod_dylib() {
    local base="$1"
    for item in "${GAME_MOD_DYLIBS[@]}"; do
        if [[ "$base" == "$item" ]]; then
            return 0
        fi
    done
    return 1
}

do_backup() {
    if [[ -d "$BACKUP_DIR" ]]; then
        echo "[backup] Existing backup preserved at: $BACKUP_DIR"
        return 0
    fi

    echo "[backup] Creating initial backup at: $BACKUP_DIR"
    local tmp_dir="${BACKUP_DIR}.tmp.$$"
    rm -rf "$tmp_dir"
    mkdir -p "$tmp_dir/bin" "$tmp_dir/left4dead2/bin"

    for f in hl2_osx hl2.sh; do
        if [[ -e "$GAMEROOT/$f" ]]; then
            cp -p "$GAMEROOT/$f" "$tmp_dir/$f"
        fi
    done

    if [[ -e "$GAMEROOT/bin/dxsupport_mac.cfg" ]]; then
        cp -p "$GAMEROOT/bin/dxsupport_mac.cfg" "$tmp_dir/bin/dxsupport_mac.cfg"
    fi

    local manifest="$tmp_dir/manifest.txt"
    {
        echo "# Original L4D2 backup created $(date -u +%Y-%m-%dT%H:%M:%SZ)"
        echo "# GAMEROOT: $GAMEROOT"
        for f in hl2_osx hl2.sh bin/dxsupport_mac.cfg; do
            if [[ -e "$tmp_dir/$f" ]]; then
                echo "FILE: $f"
            fi
        done

        shopt -s nullglob
        for dylib in "$GAMEROOT"/bin/*.dylib; do
            local name
            name="$(basename "$dylib")"
            cp -p "$dylib" "$tmp_dir/bin/$name"
            echo "BIN_DYLIB: bin/$name ($(lipo -archs "$dylib" 2>/dev/null || echo unknown))"
        done
        for dylib in "$GAMEROOT"/left4dead2/bin/*.dylib; do
            local name
            name="$(basename "$dylib")"
            cp -p "$dylib" "$tmp_dir/left4dead2/bin/$name"
            echo "GAME_DYLIB: left4dead2/bin/$name ($(lipo -archs "$dylib" 2>/dev/null || echo unknown))"
        done
        shopt -u nullglob
    } > "$manifest"

    mv "$tmp_dir" "$BACKUP_DIR"
    local bin_cnt game_cnt
    bin_cnt="$(grep -c '^BIN_DYLIB:' "$BACKUP_DIR/manifest.txt" || true)"
    game_cnt="$(grep -c '^GAME_DYLIB:' "$BACKUP_DIR/manifest.txt" || true)"
    echo "[backup] Backup complete: ${bin_cnt} bin/*.dylib, ${game_cnt} left4dead2/bin/*.dylib recorded in manifest.txt"
}

verify_steam_api() {
    local steam_api="$GAMEROOT/bin/libsteam_api.dylib"
    if [[ ! -f "$steam_api" ]]; then
        echo "error: missing $steam_api" >&2
        exit 1
    fi
    local archs
    archs="$(lipo -archs "$steam_api")"
    if [[ "$archs" != *"arm64"* ]]; then
        echo "error: $steam_api is missing arm64 slice (archs: $archs)" >&2
        exit 1
    fi
    local cs_info
    cs_info="$(codesign -dv "$steam_api" 2>&1 || true)"
    if [[ "$cs_info" != *"TeamIdentifier=MXGJJ98X76"* ]]; then
        echo "error: $steam_api does not appear to be Valve's signed binary!" >&2
        echo "$cs_info" >&2
        exit 1
    fi
    echo "[check] Preserved Valve libsteam_api.dylib: archs=[$archs], install_name=$(otool -D "$steam_api" | tail -n +2 | tr '\n' ' ')"
}

verify_deployed_links() {
    local deployed_files=("$@")
    echo "[verify] Checking file architectures, codesign, and dylib install-names..."
    python3 - "$GAMEROOT" "${deployed_files[@]}" <<'PY'
import os
import subprocess
import sys

gameroot = sys.argv[1]
files = sys.argv[2:]
errors = 0

for path in files:
    archs = subprocess.check_output(["lipo", "-archs", path], text=True).strip()
    if archs != "arm64":
        print(f"ERROR: {path} has unexpected archs: {archs}")
        errors += 1

    cs = subprocess.run(["codesign", "--verify", "--strict", path], capture_output=True, text=True)
    if cs.returncode != 0:
        print(f"ERROR: codesign verify failed for {path}: {cs.stderr.strip()}")
        errors += 1

    # Collect LC_RPATH entries
    rpaths = []
    ol = subprocess.check_output(["otool", "-l", path], text=True).splitlines()
    for i, line in enumerate(ol):
        if line.strip() == "cmd LC_RPATH":
            for j in range(i + 1, min(i + 6, len(ol))):
                s = ol[j].strip()
                if s.startswith("path "):
                    rpaths.append(s.split(" ", 2)[1])
                    break

    deps = subprocess.check_output(["otool", "-L", path], text=True).splitlines()[1:]
    bin_dir = os.path.dirname(path)
    is_dylib = path.endswith(".dylib")
    for idx, raw in enumerate(deps):
        dep = raw.strip().split(" (", 1)[0]
        if idx == 0 and is_dylib:
            # Verify own install_name
            continue
        if dep.startswith("/System/") or dep.startswith("/usr/lib/"):
            continue
        if dep.startswith("@loader_path/"):
            rel = dep[len("@loader_path/"):]
            resolved = os.path.normpath(os.path.join(bin_dir, rel))
            if not os.path.exists(resolved):
                print(f"ERROR: {path} -> broken {dep} (expected {resolved})")
                errors += 1
        elif dep.startswith("@rpath/"):
            rel = dep[len("@rpath/"):]
            found = False
            for rp in rpaths:
                base = os.path.join(bin_dir, rp[len("@loader_path/"):]) if rp.startswith("@loader_path/") else rp
                cand = os.path.normpath(os.path.join(base, rel))
                if os.path.exists(cand):
                    found = True
                    break
            if not found:
                print(f"ERROR: {path} -> unresolved {dep} (rpaths={rpaths})")
                errors += 1
        elif dep.startswith("/"):
            if not os.path.exists(dep):
                print(f"ERROR: {path} -> missing external dep {dep}")
                errors += 1

    if is_dylib and os.path.relpath(path, gameroot).startswith("left4dead2/bin"):
        dep_list = [d.strip().split(" (", 1)[0] for d in deps[1:]]
        for legacy in ("@loader_path/libtier0.dylib", "@loader_path/libvstdlib.dylib", "@loader_path/libsteam_api.dylib"):
            if legacy in dep_list:
                print(f"ERROR: {path} still references {legacy}")
                errors += 1

print(f"[verify] Checked {len(files)} deployed binaries, errors={errors}")
sys.exit(1 if errors else 0)
PY
}

do_deploy() {
    if [[ ! -d "$BUILD_BIN" ]]; then
        echo "error: build output directory not found: $BUILD_BIN" >&2
        exit 1
    fi
    if [[ ! -f "$BUILD_BIN/hl2_osx" || ! -f "$BUILD_BIN/launcher.dylib" ]]; then
        echo "error: missing built Phase 2A/2B binaries in $BUILD_BIN" >&2
        exit 1
    fi

    do_backup
    verify_steam_api

    local havok_vphysics="$BUILD_BIN/vphysics_havok.dylib"
    if [[ ! -f "$havok_vphysics" ]]; then
        echo "[deploy] ERROR: Missing prebuilt Havok vphysics at $havok_vphysics" >&2
        exit 1
    fi

    local deployed=()

    echo "[deploy] Copying hl2_osx -> $GAMEROOT/hl2_osx"
    local tmp_exe="$GAMEROOT/hl2_osx.tmp.$$"
    cp -f "$BUILD_BIN/hl2_osx" "$tmp_exe"
    chmod +x "$tmp_exe"
    codesign --force --sign - "$tmp_exe" >/dev/null 2>&1
    mv -f "$tmp_exe" "$GAMEROOT/hl2_osx"
    deployed+=("$GAMEROOT/hl2_osx")

    shopt -s nullglob
    for src_dylib in "$BUILD_BIN"/*.dylib; do
        local name
        name="$(basename "$src_dylib")"

        if [[ "$name" == "libsteam_api.dylib" ]]; then
            echo "[deploy] Skipping stub $name (preserving Valve's signed universal binary)"
            continue
        fi
        if [[ "$name" == "vphysics.dylib" ]]; then
            echo "[deploy] Skipping direct $name copy (using vphysics_havok.dylib)"
            continue
        fi
        if [[ "$name" == "vphysics_havok.dylib" ]]; then
            continue
        fi

        if is_game_mod_dylib "$name"; then
            local dst="$GAMEROOT/left4dead2/bin/$name"
            local tmp="${dst}.tmp.$$"
            echo "[deploy] Copying $name -> $dst (applying @rpath fixups)"
            cp -f "$src_dylib" "$tmp"
            chmod +x "$tmp"

            if ! otool -l "$tmp" | grep -q "@loader_path/../../bin"; then
                install_name_tool -add_rpath "@loader_path/../../bin" "$tmp"
            fi
            for dep_lib in libtier0.dylib libvstdlib.dylib libsteam_api.dylib; do
                if otool -L "$tmp" | grep -q "@loader_path/${dep_lib}"; then
                    install_name_tool -change "@loader_path/${dep_lib}" "@rpath/${dep_lib}" "$tmp"
                fi
            done
            codesign --force --sign - "$tmp" >/dev/null 2>&1
            mv -f "$tmp" "$dst"
            deployed+=("$dst")
        else
            local dst="$GAMEROOT/bin/$name"
            local tmp="${dst}.tmp.$$"
            echo "[deploy] Copying $name -> $dst"
            cp -f "$src_dylib" "$tmp"
            chmod +x "$tmp"
            codesign --force --sign - "$tmp" >/dev/null 2>&1
            mv -f "$tmp" "$dst"
            deployed+=("$dst")
        fi
    done
    shopt -u nullglob

    local vphys_dst="$GAMEROOT/bin/vphysics.dylib"
    local vphys_tmp="${vphys_dst}.tmp.$$"
    echo "[deploy] Copying vphysics_havok.dylib -> $vphys_dst (Havok physics)"
    cp -f "$havok_vphysics" "$vphys_tmp"
    chmod +x "$vphys_tmp"
    codesign --force --sign - "$vphys_tmp" >/dev/null 2>&1
    mv -f "$vphys_tmp" "$vphys_dst"
    deployed+=("$vphys_dst")
    rm -f "$GAMEROOT/bin/vphysics_havok.dylib"

    local app_bundle="$GAMEROOT/Left 4 Dead 2.app"
    echo "[deploy] Updating app bundle -> $app_bundle"
    mkdir -p "$app_bundle/Contents/MacOS" "$app_bundle/Contents/Resources"
    cp -f "$SCRIPT_DIR/hl2_osx_Info.plist" "$app_bundle/Contents/Info.plist"
    cp -f "$SCRIPT_DIR/game.icns" "$app_bundle/Contents/Resources/game.icns"
    cp -f "$SCRIPT_DIR/Assets.car" "$app_bundle/Contents/Resources/Assets.car"
    local tmp_app_exe="$app_bundle/Contents/MacOS/hl2_osx.tmp.$$"
    cp -f "$BUILD_BIN/hl2_osx" "$tmp_app_exe"
    chmod +x "$tmp_app_exe"
    mv -f "$tmp_app_exe" "$app_bundle/Contents/MacOS/hl2_osx"
    codesign --force --sign - "$app_bundle/Contents/MacOS/hl2_osx" >/dev/null 2>&1
    codesign --force --sign - "$app_bundle" >/dev/null 2>&1
    touch "$app_bundle"
    /System/Library/Frameworks/CoreServices.framework/Frameworks/LaunchServices.framework/Support/lsregister -f "$app_bundle" >/dev/null 2>&1 || true
    deployed+=("$app_bundle/Contents/MacOS/hl2_osx")

    if [[ -f "$GAMEROOT/hl2.sh" ]]; then
        echo "[deploy] Configuring $GAMEROOT/hl2.sh -> Left 4 Dead 2.app/Contents/MacOS/hl2_osx"
        python3 - "$GAMEROOT/hl2.sh" <<'PY'
import sys
path = sys.argv[1]
with open(path, "r", encoding="utf-8") as f:
    src = f.read()
src = src.replace('\t\tGAMEEXE=hl2_osx\n', '\t\tGAMEEXE="Left 4 Dead 2.app/Contents/MacOS/hl2_osx"\n')
src = src.replace('"${GAMEROOT}"/${GAMEEXE}', '"${GAMEROOT}/${GAMEEXE}"')
with open(path, "w", encoding="utf-8") as f:
    f.write(src)
PY
        chmod +x "$GAMEROOT/hl2.sh"
    fi

    verify_steam_api
    verify_deployed_links "${deployed[@]}"
}

do_restore() {
    if [[ ! -d "$BACKUP_DIR" ]]; then
        echo "error: backup directory not found: $BACKUP_DIR" >&2
        exit 1
    fi

    echo "[restore] Restoring original binaries from $BACKUP_DIR -> $GAMEROOT"
    rm -rf "$GAMEROOT/Left 4 Dead 2.app"
    for f in hl2_osx hl2.sh; do
        if [[ -e "$BACKUP_DIR/$f" ]]; then
            cp -pf "$BACKUP_DIR/$f" "$GAMEROOT/$f"
        fi
    done
    if [[ -e "$BACKUP_DIR/bin/dxsupport_mac.cfg" ]]; then
        cp -pf "$BACKUP_DIR/bin/dxsupport_mac.cfg" "$GAMEROOT/bin/dxsupport_mac.cfg"
    fi

    shopt -s nullglob
    for f in "$BACKUP_DIR"/bin/*.dylib; do
        cp -pf "$f" "$GAMEROOT/bin/$(basename "$f")"
    done
    for f in "$BACKUP_DIR"/left4dead2/bin/*.dylib; do
        cp -pf "$f" "$GAMEROOT/left4dead2/bin/$(basename "$f")"
    done
    shopt -u nullglob
    echo "[restore] Restore complete (backup preserved at $BACKUP_DIR)"
}

if [[ $DO_BACKUP -eq 1 ]]; then
    do_backup
fi
if [[ $DO_DEPLOY -eq 1 ]]; then
    do_deploy
fi
if [[ $DO_RESTORE -eq 1 ]]; then
    do_restore
fi
