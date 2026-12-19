# Breath of the Wild 1.9.0: the HarmonyOS zero-patch rewrite of its three code modules (run inside the
# nativegames-tools:1 container; mirrors the TOTK phase-2 rewrite without Darwin reference hashes):
#   1. verify the ExeFS is the 1.9.0 update by the NSO build ids (never by the file name);
#   2. the generic HarmonyOS rewrite (d2r_ohos.py: svc/x18/tpidr/cntpct only; no game-code patch);
#   3. structck.py word by word with the HarmonyOS register layout;
#   4. <out>/rewritten/phase12-validation.json for prepare_runtime_botw.py and gen_embed_ohos.py.
# Everything written here is game material: it stays under prepared/ (ignored), never committed or published.
# usage: python3 rewrite_botw.py --android /android --exefs <exefs folder> --out <folder>
import argparse, hashlib, json, os, subprocess, sys, time
from pathlib import Path

HERE = Path(__file__).resolve().parent
MODULES = ('main', 'subsdk0', 'sdk')
EXPECTED_BUILD_IDS = {
    'main': 'cd57b23fa4bbad65803d9788c01821ee',
    'subsdk0': 'f39f4c431234c72eb520cfdd1001bbcf',
    'sdk': '574284b40c06cf1821a44857939083be',
}

ap = argparse.ArgumentParser()
ap.add_argument('--android', required=True, type=Path)
ap.add_argument('--exefs', required=True, type=Path)
ap.add_argument('--out', required=True, type=Path)
a = ap.parse_args()
tree = a.android / 'games' / 'totk'
d2r = tree / 'third_party' / 'd2r'


def sha256(p):
    h = hashlib.sha256()
    with open(p, 'rb') as f:
        for b in iter(lambda: f.read(1 << 20), b''):
            h.update(b)
    return h.hexdigest()


def run(cmd, log, env):
    t = time.time()
    with open(log, 'w') as f:
        r = subprocess.run([str(c) for c in cmd], stdout=f, stderr=subprocess.STDOUT, env=env)
    print(f'  {Path(log).name}: rc={r.returncode} {time.time() - t:.0f}s', flush=True)
    if r.returncode:
        sys.exit(f'failed: {" ".join(map(str, cmd))} (see {log})')


for name in MODULES:
    p = a.exefs / name
    try:
        with open(p, 'rb') as f:
            head = f.read(0x60)
    except OSError as e:
        sys.exit(f'{name}: cannot read ExeFS module ({e})')
    if len(head) < 0x60 or head[:4] != b'NSO0':
        sys.exit(f'{name}: not an NSO0 module')
    got = head[0x40:0x60].hex()[:32]
    if got != EXPECTED_BUILD_IDS[name]:
        sys.exit(f'{name}: build id {got} is not Breath of the Wild 1.9.0 ({EXPECTED_BUILD_IDS[name]})')
print('ExeFS build ids match Breath of the Wild 1.9.0', flush=True)

base_env = dict(os.environ, DM_RULESET='native', DM_PRIVATE_GATES='0', LLVM_BIN='/usr/bin',
                DM_VCACHE=str(a.out / 'cache'), PYTHONDONTWRITEBYTECODE='1')
base_env.pop('DM_HOST_TP', None)
ohos, logs = a.out / 'rewritten', a.out / 'logs'
for d in (ohos, logs):
    d.mkdir(parents=True, exist_ok=True)

wrapper = HERE / 'd2r_ohos.py'
for name in MODULES:
    run([sys.executable, wrapper, d2r, 'patch_nso.py', a.exefs / name, ohos, name], logs / f'ohos-{name}.log', base_env)
    run([sys.executable, wrapper, d2r, 'structck.py', ohos, name, a.exefs / name], logs / f'structck-{name}.log', base_env)

report = dict(
    format=1,
    status='pass',
    rom_version='botw',
    host='harmonyos-musl (tpidr_el0 slot base, key page = TP offsets of libtotk_ohos.so TLS slots)',
    scope='generic rewriter only (svc/x18/tpidr/cntpct); no game-code patch is registered for build cd57b23f; structck',
    note='Breath of the Wild 1.9.0 zero-patch HarmonyOS rewrite for the NX2Harmony backend.',
    module_file_sha256={
        **{f'extracted/botw/exefs/{n}': sha256(a.exefs / n) for n in MODULES},
        **{f'rewritten/{n}.patched.bin': sha256(ohos / f'{n}.patched.bin') for n in MODULES},
    },
)
(ohos / 'phase12-validation.json').write_text(json.dumps(report, indent=2) + '\n')
print(json.dumps(report, indent=1))