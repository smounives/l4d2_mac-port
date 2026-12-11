#!/usr/bin/env bash
set -euo pipefail

# Self-contained prefix-matchable test runner for Left 4 Dead 2 macOS arm64.
# Invoke ONLY as: ./src/macos_arm64/run_l4d2_test.sh <subcommand> [args...]

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO_ROOT="$(cd "${SCRIPT_DIR}/../.." && pwd)"
GAMEROOT="${HOME}/Library/Application Support/Steam/steamapps/common/Left 4 Dead 2"
LOG_DIR="${REPO_ROOT}/build_arm64/test_logs"
CONSOLE_LOG="${GAMEROOT}/left4dead2/console.log"
SCREENSHOTS_DIR="${GAMEROOT}/left4dead2/screenshots"
DIAG_DIR="${HOME}/Library/Logs/DiagnosticReports"
HELPER_SRC="${SCRIPT_DIR}/l4d2_win_helper.m"
HELPER_BIN="${REPO_ROOT}/build_arm64/bin/l4d2_win_helper"
NETCON_PORT=2121

usage() {
    cat <<'EOF'
Usage: ./src/macos_arm64/run_l4d2_test.sh <subcommand> [args...]

Subcommands:
  clean
  start <name> [extra_args...]
  run-gate [--keep-alive] <name> <wait_secs> <shot_path> [extra_args...]
  netcon <cmd>
  capture <shot_path>
  ui-action <click x_norm y_norm | key keycode_or_name | type text>
  status
  logs [tail_lines]
  stop
  lldb-gate <name> <timeout_secs> [extra_args...]
  steam-launch <wait_secs> <shot_path>
  verify-steam-bundle
EOF
}

ensure_helper() {
    if [[ ! -x "${HELPER_BIN}" || "${HELPER_SRC}" -nt "${HELPER_BIN}" ]]; then
        mkdir -p "$(dirname "${HELPER_BIN}")"
        clang -arch arm64 -mmacosx-version-min=14.0 -O2 -Wno-deprecated-declarations \
            "${HELPER_SRC}" -framework Cocoa -framework CoreGraphics -framework ApplicationServices \
            -o "${HELPER_BIN}"
        codesign --force --sign - "${HELPER_BIN}" >/dev/null 2>&1
    fi
}

get_hl2_pid() {
    pgrep -n -x hl2_osx 2>/dev/null || true
}

stop_hl2() {
    local pids
    pids="$(pgrep -x hl2_osx 2>/dev/null || true)"
    if [[ -n "$pids" ]]; then
        echo "[stop] Terminating hl2_osx ($pids)..."
        pkill -TERM -x hl2_osx 2>/dev/null || true
        for _ in $(seq 1 25); do
            if ! pgrep -x hl2_osx >/dev/null 2>&1; then
                break
            fi
            sleep 0.2
        done
        if pgrep -x hl2_osx >/dev/null 2>&1; then
            echo "[stop] Force-killing hl2_osx..."
            pkill -KILL -x hl2_osx 2>/dev/null || true
            sleep 0.3
        fi
    fi
    pkill -TERM -f "${GAMEROOT}/hl2.sh" 2>/dev/null || true
    if pgrep -x hl2_osx >/dev/null 2>&1; then
        echo "WARNING: hl2_osx still running" >&2
        return 1
    fi
    echo "[stop] Zero hl2_osx processes running."
}

rotate_logs() {
    mkdir -p "${LOG_DIR}"
    if [[ -f "${CONSOLE_LOG}" ]]; then
        local ts
        ts="$(date +%Y%m%d_%H%M%S)"
        mv -f "${CONSOLE_LOG}" "${LOG_DIR}/console_prev_${ts}.log"
    fi
}

cmd_clean() {
    stop_hl2
    rotate_logs
    echo "[clean] Ready (logs: ${LOG_DIR})"
}

cmd_logs() {
    local tail_n="${1:-80}"
    mkdir -p "${LOG_DIR}"
    if [[ -f "${LOG_DIR}/current.name" ]]; then
        local cur_name
        cur_name="$(cat "${LOG_DIR}/current.name")"
        if [[ -f "${LOG_DIR}/${cur_name}.log" ]]; then
            echo "=== ${LOG_DIR}/${cur_name}.log (tail -n ${tail_n}) ==="
            tail -n "${tail_n}" "${LOG_DIR}/${cur_name}.log" || true
        fi
    fi

    if [[ -f "${CONSOLE_LOG}" ]]; then
        local total
        total="$(wc -l < "${CONSOLE_LOG}" | tr -d ' ')"
        echo "=== ${CONSOLE_LOG} (${total} lines, tail -n ${tail_n}) ==="
        tail -n "${tail_n}" "${CONSOLE_LOG}" || true
        echo "=== console.log error highlights ==="
        grep -inE "error|fail|script error|cannot|missing|sigsegv|fatal|warning.*shader" "${CONSOLE_LOG}" | tail -n 30 || true
    else
        echo "=== ${CONSOLE_LOG} not created yet ==="
    fi

    if [[ -d "${DIAG_DIR}" ]]; then
        local latest_ips
        latest_ips="$(ls -t "${DIAG_DIR}"/hl2_osx*.ips 2>/dev/null | head -n 1 || true)"
        if [[ -n "${latest_ips}" ]]; then
            echo "=== Latest DiagnosticReport: ${latest_ips} ==="
            head -n 40 "${latest_ips}" || true
        fi
    fi
}

cmd_status() {
    ensure_helper
    local pid
    pid="$(get_hl2_pid)"
    if [[ -z "${pid}" ]]; then
        echo "[status] hl2_osx is NOT running."
        return 1
    fi
    echo "[status] hl2_osx PID=${pid}"
    ps -p "${pid}" -o pid,ppid,%cpu,%mem,rss,etime,command
    local bin_path
    bin_path="$(ps -p "${pid}" -o comm= | xargs)"
    if [[ -f "${bin_path}" ]]; then
        file "${bin_path}" || true
    fi
    echo "[status] Steam/dylib check (lsof):"
    lsof -p "${pid}" 2>/dev/null | grep -E "libsteam_api|steamclient|gameoverlayrenderer|libtogl|vphysics|engine|client|server" || true
    echo -n "[status] Window bounds (wid x y w h): "
    "${HELPER_BIN}" wininfo "${pid}" || true
    if [[ -f "${CONSOLE_LOG}" ]]; then
        echo "[status] console.log lines: $(wc -l < "${CONSOLE_LOG}" | tr -d ' ')"
    fi
}

cmd_start() {
    [[ $# -ge 1 ]] || { echo "usage: start <name> [extra_args...]" >&2; exit 2; }
    local name="$1"
    shift

    stop_hl2
    rotate_logs
    ensure_helper

    local run_log="${LOG_DIR}/${name}.log"
    : > "${run_log}"
    printf '%s\n' "${name}" > "${LOG_DIR}/current.name"

    export SteamAppId=550
    export SteamGameId=550
    (
        cd "${GAMEROOT}"
        exec "${GAMEROOT}/hl2.sh" \
            -game left4dead2 \
            ${L4D2_FULLSCREEN:+-fullscreen} ${L4D2_FULLSCREEN:--windowed} -w 1280 -h 720 \
            -novid -console -condebug -insecure -netconport "${NETCON_PORT}" \
            "$@" </dev/null >"${run_log}" 2>&1
    ) &
    local shell_pid=$!
    printf '%s\n' "${shell_pid}" > "${LOG_DIR}/current_shell.pid"

    local pid=""
    for _ in $(seq 1 30); do
        pid="$(get_hl2_pid)"
        if [[ -n "${pid}" ]]; then
            break
        fi
        if ! kill -0 "${shell_pid}" 2>/dev/null; then
            echo "[start] hl2.sh exited prematurely! Log:" >&2
            cat "${run_log}" >&2 || true
            cmd_logs 60 >&2 || true
            return 1
        fi
        sleep 0.5
    done

    if [[ -z "${pid}" ]]; then
        echo "[start] Timed out waiting for hl2_osx PID" >&2
        cat "${run_log}" >&2 || true
        return 1
    fi

    printf '%s\n' "${pid}" > "${LOG_DIR}/current.pid"
    echo "[start] ${name} launched: hl2_osx PID=${pid}, log=${run_log}"
    for _ in $(seq 1 20); do
        if "${HELPER_BIN}" wininfo "${pid}" >/dev/null 2>&1; then
            echo -n "[start] Window ready: "
            "${HELPER_BIN}" wininfo "${pid}" || true
            break
        fi
        sleep 0.5
    done
}

cmd_capture() {
    [[ $# -ge 1 ]] || { echo "usage: capture <shot_path>" >&2; exit 2; }
    local shot_path="$1"
    ensure_helper

    local pid
    pid="$(get_hl2_pid)"
    if [[ -z "${pid}" ]]; then
        echo "[capture] error: no hl2_osx process running" >&2
        return 1
    fi

    mkdir -p "$(dirname "${shot_path}")"

    python3 - "${GAMEROOT}" "${HELPER_BIN}" "${pid}" "${shot_path}" <<'PY'
import glob
import os
import shutil
import subprocess
import sys
import time

gameroot, helper, pid, shot_path = sys.argv[1:5]
ss_dir = os.path.join(gameroot, "left4dead2", "screenshots")
os.makedirs(ss_dir, exist_ok=True)

def snapshot_files():
    res = {}
    for ext in ("*.jpg", "*.jpeg", "*.tga", "*.png"):
        for p in glob.glob(os.path.join(ss_dir, ext)):
            try:
                res[p] = os.path.getmtime(p)
            except OSError:
                pass
    return res

before = snapshot_files()
start_ts = time.time()

# Bring window to front and send F5 (virtual key 0x60 -> L4D2 jpeg command)
subprocess.run([helper, "key", pid, "f5"], check=False)

picked = None
for step in range(30):
    time.sleep(0.2)
    if step == 15:
        subprocess.run([helper, "key", pid, "f5"], check=False)
    after = snapshot_files()
    newer = [
        (mt, p)
        for p, mt in after.items()
        if p not in before or mt > before[p] + 1e-4
    ]
    if newer:
        newer.sort(reverse=True)
        cand = newer[0][1]
        # Give writer a brief moment to flush
        time.sleep(0.25)
        if os.path.getsize(cand) > 0:
            picked = cand
            break

if picked:
    dst_ext = os.path.splitext(shot_path)[1].lower()
    src_ext = os.path.splitext(picked)[1].lower()
    if dst_ext == src_ext or (dst_ext in (".jpg", ".jpeg") and src_ext in (".jpg", ".jpeg")):
        shutil.copy2(picked, shot_path)
    else:
        fmt = "png" if dst_ext == ".png" else "jpeg"
        subprocess.check_call(["sips", "-s", "format", fmt, picked, "--out", shot_path],
                              stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    print(f"[capture] Saved via L4D2 F5 ({os.path.basename(picked)}) -> {shot_path}")
else:
    win = subprocess.run([helper, "wininfo", pid], capture_output=True, text=True)
    if win.returncode == 0:
        wid = win.stdout.strip().split()[0]
        sc = subprocess.run(["screencapture", "-x", "-o", "-l", wid, shot_path],
                            capture_output=True, text=True)
        if sc.returncode == 0 and os.path.exists(shot_path) and os.path.getsize(shot_path) > 0:
            print(f"[capture] Saved via screencapture fallback (wid={wid}) -> {shot_path}")
            sys.exit(0)
    print("[capture] error: F5 produced no screenshot and screencapture fallback failed", file=sys.stderr)
    sys.exit(1)
PY

    sips -g pixelWidth -g pixelHeight "${shot_path}" 2>/dev/null | grep -E "pixelWidth|pixelHeight" || true
}

cmd_ui_action() {
    [[ $# -ge 2 ]] || { echo "usage: ui-action <click x_norm y_norm | key keyname | type text>" >&2; exit 2; }
    ensure_helper
    local pid
    pid="$(get_hl2_pid)"
    if [[ -z "${pid}" ]]; then
        echo "[ui-action] error: no hl2_osx process running" >&2
        return 1
    fi
    local action="$1"
    shift
    case "${action}" in
        click)
            [[ $# -ge 2 ]] || { echo "usage: ui-action click <x_norm> <y_norm>" >&2; exit 2; }
            "${HELPER_BIN}" click "${pid}" "$1" "$2"
            ;;
        key)
            [[ $# -ge 1 ]] || { echo "usage: ui-action key <keycode_or_name>" >&2; exit 2; }
            "${HELPER_BIN}" key "${pid}" "$1"
            ;;
        type)
            [[ $# -ge 1 ]] || { echo "usage: ui-action type <text>" >&2; exit 2; }
            "${HELPER_BIN}" type "${pid}" "$1"
            ;;
        *)
            echo "error: unknown ui-action '${action}'" >&2
            exit 2
            ;;
    esac
}

cmd_netcon() {
    [[ $# -ge 1 ]] || { echo "usage: netcon <cmd>" >&2; exit 2; }
    python3 - "${NETCON_PORT}" "$*" <<'PY'
import socket
import sys

port = int(sys.argv[1])
cmd = sys.argv[2]
try:
    with socket.create_connection(("127.0.0.1", port), timeout=2.0) as s:
        s.settimeout(1.0)
        s.sendall((cmd + "\n").encode("utf-8"))
        try:
            data = s.recv(4096)
            if data:
                print(data.decode("utf-8", errors="replace"), end="")
        except socket.timeout:
            pass
except OSError as exc:
    print(f"[netcon] Port {port} unavailable ({exc}); netcon is inactive in client engine.dylib", file=sys.stderr)
    sys.exit(1)
PY
}

cmd_run_gate() {
    local keep_alive=0
    if [[ "${1:-}" == "--keep-alive" ]]; then
        keep_alive=1
        shift
    fi
    [[ $# -ge 3 ]] || { echo "usage: run-gate [--keep-alive] <name> <wait_secs> <shot_path> [extra_args...]" >&2; exit 2; }
    local name="$1"
    local wait_secs="$2"
    local shot_path="$3"
    shift 3

    cmd_start "${name}" "$@"
    local pid
    pid="$(get_hl2_pid)"

    echo "[run-gate] Monitoring PID=${pid} for ${wait_secs}s..."
    local elapsed=0
    while [[ ${elapsed} -lt ${wait_secs} ]]; do
        sleep 1
        elapsed=$((elapsed + 1))
        if ! kill -0 "${pid}" 2>/dev/null; then
            echo "[run-gate] ERROR: hl2_osx exited early after ${elapsed}s!" >&2
            cmd_logs 80 >&2 || true
            return 1
        fi
    done

    echo "[run-gate] Still alive after ${wait_secs}s; capturing screenshot..."
    cmd_capture "${shot_path}"
    cmd_logs 60

    if [[ ${keep_alive} -eq 0 ]]; then
        stop_hl2
    fi
}

cmd_lldb_gate() {
    [[ $# -ge 2 ]] || { echo "usage: lldb-gate <name> <timeout_secs> [extra_args...]" >&2; exit 2; }
    local name="$1"
    local timeout_secs="$2"
    shift 2

    stop_hl2
    rotate_logs
    local lldb_log="${LOG_DIR}/${name}_lldb.log"

    python3 - "${GAMEROOT}" "${timeout_secs}" "${lldb_log}" "$@" <<'PY'
import os
import signal
import subprocess
import sys

gameroot = sys.argv[1]
timeout_secs = int(sys.argv[2])
lldb_log = sys.argv[3]
extra_args = sys.argv[4:]

env = os.environ.copy()
env["DYLD_LIBRARY_PATH"] = os.path.join(gameroot, "bin") + (
    ":" + env["DYLD_LIBRARY_PATH"] if env.get("DYLD_LIBRARY_PATH") else ""
)
env["SteamAppId"] = "550"
env["SteamGameId"] = "550"

cmd = [
    "lldb", "--batch",
    "-o", "process handle -p true -s false SIGUSR1 SIGUSR2",
    "-o", "run",
    "-k", "bt all",
    "-k", "register read",
    "-k", "quit",
    "--",
    os.path.join(gameroot, "hl2_osx"),
    "-game", "left4dead2",
    "-windowed", "-w", "1280", "-h", "720",
    "-novid", "-console", "-condebug", "-insecure",
] + extra_args

proc = subprocess.Popen(
    cmd,
    cwd=gameroot,
    env=env,
    stdout=subprocess.PIPE,
    stderr=subprocess.STDOUT,
    text=True,
    start_new_session=True,
)
try:
    out, _ = proc.communicate(timeout=timeout_secs)
    rc = proc.returncode
except subprocess.TimeoutExpired:
    os.killpg(proc.pid, signal.SIGKILL)
    out, _ = proc.communicate()
    out += f"\n[lldb-gate] Timed out cleanly after {timeout_secs}s (no crash during window).\n"
    rc = 0

with open(lldb_log, "w", encoding="utf-8") as f:
    f.write(out)
print(out)
sys.exit(rc)
PY
}

cmd_steam_launch() {
    [[ $# -ge 2 ]] || { echo "usage: steam-launch <wait_secs> <shot_path>" >&2; exit 2; }
    local wait_secs="$1"
    local shot_path="$2"

    stop_hl2
    rotate_logs
    ensure_helper

    echo "[steam-launch] Launching via Steam: steam://rungameid/550"
    open "steam://rungameid/550"

    local pid=""
    for _ in $(seq 1 90); do
        pid="$(get_hl2_pid)"
        if [[ -n "${pid}" ]]; then
            break
        fi
        sleep 0.5
    done
    if [[ -z "${pid}" ]]; then
        echo "[steam-launch] ERROR: hl2_osx did not launch within 45s" >&2
        return 1
    fi

    echo "[steam-launch] Detected hl2_osx PID=${pid}"
    cmd_status || true

    echo "[steam-launch] Waiting ${wait_secs}s for initialization..."
    local elapsed=0
    while [[ ${elapsed} -lt ${wait_secs} ]]; do
        sleep 1
        elapsed=$((elapsed + 1))
        if ! kill -0 "${pid}" 2>/dev/null; then
            echo "[steam-launch] ERROR: hl2_osx exited early after ${elapsed}s!" >&2
            cmd_logs 80 >&2 || true
            return 1
        fi
    done

    cmd_capture "${shot_path}"
    cmd_logs 60
}

cmd_verify_steam_bundle() {
    echo "=== Backup Check ==="
    local backup="${GAMEROOT}/_backup_orig_i386"
    if [[ ! -d "${backup}" || ! -f "${backup}/manifest.txt" || ! -f "${backup}/hl2_osx" ]]; then
        echo "ERROR: Missing original backup at ${backup}" >&2
        return 1
    fi
    echo "Backup dir: ${backup}"
    file "${backup}/hl2_osx"
    head -n 10 "${backup}/manifest.txt"

    echo "=== Valve Universal libsteam_api.dylib Check ==="
    local steam_api="${GAMEROOT}/bin/libsteam_api.dylib"
    lipo -info "${steam_api}"
    codesign -dv "${steam_api}" 2>&1 | grep -E "Identifier|TeamIdentifier|Authority"

    echo "=== Deployed 27 arm64 Binaries Check ==="
    python3 - "${GAMEROOT}" <<'PY'
import glob
import os
import subprocess
import sys

gameroot = sys.argv[1]
targets = [os.path.join(gameroot, "hl2_osx")]
for name in [
    "datacache.dylib", "engine.dylib", "filesystem_stdio.dylib", "gameui.dylib",
    "inputsystem.dylib", "launcher.dylib", "libtier0.dylib", "libtogl.dylib",
    "libvstdlib.dylib", "materialsystem.dylib", "scenefilecache.dylib",
    "serverbrowser.dylib", "shaderapidx9.dylib", "shaderapiempty.dylib",
    "soundemittersystem.dylib", "stdshader_dx9.dylib", "studiorender.dylib",
    "vaudio_miles.dylib", "vaudio_speex.dylib", "vgui2.dylib",
    "vguimatsurface.dylib", "vphysics.dylib", "vscript.dylib",
]:
    targets.append(os.path.join(gameroot, "bin", name))
for name in ["client.dylib", "server.dylib", "matchmaking.dylib"]:
    targets.append(os.path.join(gameroot, "left4dead2", "bin", name))

errors = 0
for path in targets:
    if not os.path.exists(path):
        print(f"MISSING: {path}")
        errors += 1
        continue
    archs = subprocess.check_output(["lipo", "-archs", path], text=True).strip()
    cs = subprocess.run(["codesign", "--verify", "--strict", path], capture_output=True, text=True)
    deps = subprocess.check_output(["otool", "-L", path], text=True).splitlines()[1:]
    rpaths = []
    ol = subprocess.check_output(["otool", "-l", path], text=True).splitlines()
    for i, line in enumerate(ol):
        if line.strip() == "cmd LC_RPATH":
            for j in range(i + 1, min(i + 6, len(ol))):
                s = ol[j].strip()
                if s.startswith("path "):
                    rpaths.append(s.split(" ", 2)[1])
                    break
    bin_dir = os.path.dirname(path)
    is_dylib = path.endswith(".dylib")
    broken = []
    for idx, raw in enumerate(deps):
        dep = raw.strip().split(" (", 1)[0]
        if idx == 0 and is_dylib:
            continue
        if dep.startswith("/System/") or dep.startswith("/usr/lib/"):
            continue
        if dep.startswith("@loader_path/"):
            cand = os.path.normpath(os.path.join(bin_dir, dep[len("@loader_path/"):]))
            if not os.path.exists(cand):
                broken.append(dep)
        elif dep.startswith("@rpath/"):
            rel = dep[len("@rpath/"):]
            if not any(
                os.path.exists(os.path.normpath(os.path.join(
                    os.path.join(bin_dir, rp[len("@loader_path/"):]) if rp.startswith("@loader_path/") else rp,
                    rel
                )))
                for rp in rpaths
            ):
                broken.append(dep)
        elif dep.startswith("/") and not os.path.exists(dep):
            broken.append(dep)

    if archs != "arm64" or cs.returncode != 0 or broken:
        print(f"FAIL {path}: archs={archs} codesign={cs.returncode} broken={broken}")
        errors += 1
    else:
        print(f"OK   {os.path.relpath(path, gameroot)} [{archs}]")

print(f"Verified {len(targets)} deployed binaries, errors={errors}")
sys.exit(1 if errors else 0)
PY
}

[[ $# -ge 1 ]] || { usage >&2; exit 2; }
subcmd="$1"
shift

case "${subcmd}" in
    clean) cmd_clean "$@" ;;
    start) cmd_start "$@" ;;
    run-gate) cmd_run_gate "$@" ;;
    netcon) cmd_netcon "$@" ;;
    capture) cmd_capture "$@" ;;
    ui-action) cmd_ui_action "$@" ;;
    status) cmd_status "$@" ;;
    logs) cmd_logs "$@" ;;
    stop) stop_hl2 "$@" ;;
    lldb-gate) cmd_lldb_gate "$@" ;;
    steam-launch) cmd_steam_launch "$@" ;;
    verify-steam-bundle) cmd_verify_steam_bundle "$@" ;;
    -h|--help) usage ;;
    *) echo "error: unknown subcommand '${subcmd}'" >&2; usage >&2; exit 2 ;;
esac
