#!/usr/bin/env python3
"""Prepare, lift, and compile depot_554's self-contained Valve Havok vphysics
into build_arm64/vphysics_havok/libhavok_guest.a (with embedded .so images).
"""
import argparse
from concurrent.futures import ThreadPoolExecutor
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import time

SRC_ROOT = Path(__file__).resolve().parent.parent
REPO_ROOT = SRC_ROOT.parent
RECOMP_ROOT = REPO_ROOT / 'source_recomp'
TOOLS_DIR = RECOMP_ROOT / 'tools'
RUNTIME_DIR = RECOMP_ROOT / 'runtime'

sys.path.insert(0, str(TOOLS_DIR))
import elfprep  # noqa: E402
import lift  # noqa: E402
import localconfig  # noqa: E402

OUT_ROOT = REPO_ROOT / 'build_arm64' / 'vphysics_havok'
PREP_DIR = OUT_ROOT / 'prep'
GEN_DIR = OUT_ROOT / 'gen'
SRC_DIR = GEN_DIR / 'src'
OBJ_DIR = OUT_ROOT / 'obj'
DISASM_CACHE = GEN_DIR / 'disasm'

# Pure-POSIX headless subset of source_recomp/runtime/*.c (zero UI/SDL/GL/Metal/Audio/Steam deps).
HEADLESS_RUNTIME_FILES = [
    'bridge.c',
    'coroutine.c',
    'cpu.c',
    'ctype_locale.c',
    'format.c',
    'fortify.c',
    'futex.c',
    'heap.c',
    'iconv.c',
    'libc.c',
    'math.c',
    'modules.c',
    'native.c',
    'net.c',
    'nonlocal.c',
    'numeric.c',
    'paths.c',
    'posix.c',
    'process.c',
    'procfs.c',
    'profile.c',
    'pthreads.c',
    'rt.c',
    'scan.c',
    'scheduler.c',
    'shims.c',
    'stat.c',
    'strings_extra.c',
    'sync.c',
    'termios.c',
    'threads.c',
    'time.c',
    'tls.c',
    'vm.c',
    'wchar.c',
]

GENERATED_TUNING = ['-mllvm', '-capture-tracking-max-uses-to-explore=100000']
COMMON_FLAGS = [
    '-arch', 'arm64',
    '-mmacosx-version-min=14.0',
    '-O2',
    '-fPIC',
    '-fvisibility=hidden',
    '-DRT_FAST_MEMORY',
    '-DGL_SILENCE_DEPRECATION',
    '-Wall', '-Wextra', '-Wno-unused-parameter',
    f'-I{RUNTIME_DIR}',
]


def digest(*parts):
    h = hashlib.sha256()
    for p in parts:
        h.update(p if isinstance(p, bytes) else str(p).encode())
        h.update(b'\0')
    return h.hexdigest()


def run_elfprep(config):
    linux_root = Path(config['linux_root'])
    sys_lib = Path(config['system_lib_dir'])
    # Order matches dependency order + vphysics.so
    specs = [
        f'{linux_root}/bin/libtier0.so@0x10000000',
        f'{sys_lib}/libgcc_s.so.1@0x12600000',
        f'{sys_lib}/libstdc++.so.6@0x12700000',
        f'{linux_root}/bin/vphysics.so@0x15900000',
    ]
    PREP_DIR.mkdir(parents=True, exist_ok=True)
    cmd = [sys.executable, str(TOOLS_DIR / 'elfprep.py'), '--out', str(PREP_DIR), *specs]
    print('[3A] Preparing 4 Havok ELF modules...', flush=True)
    subprocess.run(cmd, check=True)


def collect_specs(layout):
    specs = []
    for mod in layout['modules']:
        name = mod['name']
        if mod.get('init'):
            specs.append(f'{name}:init:dt')
        for i in range(len(mod.get('init_array', []))):
            specs.append(f'{name}:init:{i}')
    specs.append('vphysics.so:symbol:CreateInterface')
    # Also ensure key libtier0 helpers needed at boot are exported
    for sym in ('CommandLine', 'CommandLine_Tier0', 'Msg', 'Warning', 'DevMsg', 'Error'):
        for mod in layout['modules']:
            if mod['name'] == 'libtier0.so' and sym in mod.get('exports', {}):
                specs.append(f'libtier0.so:symbol:{sym}')
    return list(dict.fromkeys(specs))


def emit_embedded_images(layout, out_c: Path):
    lines = [
        '#include "rt.h"',
        '#include "modules.h"',
        '#include <string.h>',
        '',
    ]
    load_stmts = []
    for mod in layout['modules']:
        img_path = Path(mod['image'])
        raw = img_path.read_bytes()
        mtag = mod['name'].replace('.', '_').replace('+', 'p')
        for idx, seg in enumerate(mod['loads']):
            off = seg['off']
            vaddr = seg['vaddr']
            filesz = seg['filesz']
            memsz = seg['memsz']
            arr_name = f'g_embed_{mtag}_seg{idx}'
            if filesz > 0:
                blob = raw[off:off + filesz]
                lines.append(f'static const uint8_t {arr_name}[{filesz}] = {{')
                for pos in range(0, len(blob), 24):
                    chunk = ','.join(f'0x{b:02x}' for b in blob[pos:pos + 24])
                    lines.append(f'  {chunk},')
                lines.append('};')
                load_stmts.append(f'  if (rt_map({vaddr:#x}u, {memsz:#x}u)) return -1;')
                load_stmts.append(f'  memcpy(M + {vaddr:#x}u, {arr_name}, {filesz}u);')
                if memsz > filesz:
                    load_stmts.append(f'  memset(M + {vaddr + filesz:#x}u, 0, {memsz - filesz}u);')
            else:
                load_stmts.append(f'  if (rt_map({vaddr:#x}u, {memsz:#x}u)) return -1;')
                load_stmts.append(f'  memset(M + {vaddr:#x}u, 0, {memsz}u);')
        tls = mod.get('tls')
        if tls:
            assert tls['filesz'] == 0, f"{mod['name']} has non-zero PT_TLS filesz={tls['filesz']}"
            load_stmts.append(
                f'  if (rt_register_tls(NULL, {json.dumps(mod["name"])}, {mod["modid"]}u, '
                f'{tls["off"]}u, 0u, {tls["memsz"]}u, {tls["align"]}u)) return -1;'
            )
    for item in layout.get('data_imports', []):
        load_stmts.append(f'  if (rt_init_import_data({json.dumps(item["name"])}, {item["addr"]:#x}u, {item["size"]}u)) return -1;')
    for item in layout.get('copy_relocations', []):
        load_stmts.append(f'  memcpy(GPTR({item["address"]:#x}u), GPTR({item["source"]:#x}u), {item["size"]}u);')

    lines.append('')
    lines.append('int havok_load_embedded_images(void) {')
    lines.extend(load_stmts)
    lines.append('  return 0;')
    lines.append('}')
    out_c.write_text('\n'.join(lines) + '\n')


def compile_units(units, jobs):
    OBJ_DIR.mkdir(parents=True, exist_ok=True)
    planned, objs = [], []
    for src, extra_flags in units:
        src_p = Path(src)
        flags = [*COMMON_FLAGS, *extra_flags]
        st = src_p.stat()
        key = digest(src, flags, st.st_size, st.st_mtime_ns)
        obj = OBJ_DIR / f'{src_p.stem}.{key[:12]}.o'
        objs.append(obj)
        if not obj.exists():
            planned.append((src_p, flags, obj))

    planned.sort(key=lambda x: -x[0].stat().st_size)
    print(f'[3A] Compiling {len(planned)}/{len(units)} C units ({jobs} threads)...', flush=True)
    started = time.time()

    def build_one(item):
        src_p, flags, obj = item
        tmp = obj.with_name(f'.{obj.name}.{os.getpid()}.tmp')
        res = subprocess.run(['clang', '-c', *flags, str(src_p), '-o', str(tmp)],
                             capture_output=True, text=True)
        if res.returncode:
            tmp.unlink(missing_ok=True)
            return src_p, res.stderr
        os.replace(tmp, obj)
        return src_p, None

    failures = []
    with ThreadPoolExecutor(max_workers=jobs) as pool:
        for i, (src_p, err) in enumerate(pool.map(build_one, planned), 1):
            if err:
                failures.append(f'{src_p}:\n{err[:2000]}')
            elif len(planned) >= 10 and (i % max(1, len(planned) // 5) == 0 or i == len(planned)):
                print(f'  compiled {i}/{len(planned)} ({time.time() - started:.1f}s)', flush=True)
    if failures:
        raise SystemExit('Compilation failed:\n' + '\n'.join(failures[:3]))
    return objs


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--jobs', type=int, default=os.cpu_count() or 8)
    args = parser.parse_args()

    OUT_ROOT.mkdir(parents=True, exist_ok=True)
    cfg = localconfig.game_config(localconfig.load(RECOMP_ROOT / 'config' / 'local.json'), 'l4d2')
    run_elfprep(cfg)

    layout_path = PREP_DIR / 'layout.json'
    layout = lift.load_layout(layout_path)
    specs = collect_specs(layout)
    GEN_DIR.mkdir(parents=True, exist_ok=True)
    SRC_DIR.mkdir(parents=True, exist_ok=True)
    DISASM_CACHE.mkdir(parents=True, exist_ok=True)

    objdump = shutil.which('llvm-objdump') or shutil.which('objdump') or 'objdump'
    os.environ.setdefault('P2_LIFT_ABI_FLAGS', '0')  # conservative safe mode
    manifest = lift.generate_sharded(
        layout, specs, whole_game=True, objdump=objdump,
        disasm_cache=DISASM_CACHE, out_dir=GEN_DIR, jobs=args.jobs,
    )
    (GEN_DIR / 'manifest.json').write_text(json.dumps(manifest, indent=2))

    imports = lift.import_map(layout)
    missing = sorted({imports[a] for a in manifest['used_imports']} - lift.SHIMS)
    if missing:
        print('[3A] Unimplemented imports (traps if called):', ', '.join(missing), flush=True)

    embed_c = GEN_DIR / 'embedded_images.c'
    emit_embedded_images(layout, embed_c)

    units = [(str(RUNTIME_DIR / name), []) for name in HEADLESS_RUNTIME_FILES]
    units.append((str(SRC_ROOT / 'vphysics_havok' / 'headless_stubs.c'), []))
    units.append((str(embed_c), ['-Wno-unused-const-variable']))
    units.append((str(SRC_DIR / 'dispatch.c'), [*GENERATED_TUNING, '-Wno-unused-const-variable']))
    for shard in sorted(manifest['shards']):
        units.append((str(SRC_DIR / shard), GENERATED_TUNING))

    objs = compile_units(units, args.jobs)
    archive = OUT_ROOT / 'libhavok_guest.a'
    tmp_ar = OUT_ROOT / f'.libhavok_guest.{os.getpid()}.a'
    tmp_ar.unlink(missing_ok=True)
    # Use response file cleanly via xargs / ar rcs
    BATCH = 64
    obj_strs = [str(o) for o in objs]
    for pos in range(0, len(obj_strs), BATCH):
        subprocess.run(['ar', 'rcs', str(tmp_ar), *obj_strs[pos:pos + BATCH]], check=True)
    subprocess.run(['ranlib', str(tmp_ar)], check=True)
    os.replace(tmp_ar, archive)
    print(f'[3A] Built {archive} ({archive.stat().st_size / (1024*1024):.1f} MB)', flush=True)


if __name__ == '__main__':
    main()
