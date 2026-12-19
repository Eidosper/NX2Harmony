#!/usr/bin/env python3
"""Breath of the Wild's Vulkan shader seed: the reference pipeline (prepare_shader_seed.prepare -> vk_reflect.convert ->
pack_shader_seed.pack_seed), with the three things BotW adds to it.

Runs inside python:3.14 with the totk-android checkout at /android (read-only), the packed RomFS at /in/romfs
(romfs.bin + index.json), the translator at /in/xlate/totk_xlate and the seed folder at /out.

Why a driver of its own instead of seed_in_container.py: prepare_shader_seed.py's decoders already understand BotW's
archives (a control section of 0x7d1 / 0x848 bytes, SARC members named "/<name>.bgdata"; control_key_len and sarc()
handle both), but three things it does not:

  decoder         BotW's RomFS is Yaz0, not Zstandard with the game's dictionary: there is no Pack/ZsDic.pack.zs.
  startup_package BotW has no Shader/ folder and no Pack/Bootup.Nin_NX_NVN.pack.zs; its boot shaders are in
                  Pack/Bootup.pack and Pack/Bootup_Graphics.pack (sbfsha -> BNSH).
  GAMES           no 'botw' entry (folders, min_shaders, shader list).

usage: python3 botw_seed.py [--folders Pack/Bootup] [--min-shaders 0] [--sb-align 256]
                            [--romfs /in/romfs] [--out /out] [--xlate /in/xlate/totk_xlate]
                            [--spirv-cross /in/bin/spirv-cross] [--version botw] [--list /s/botw_shader_list.tsv]
                            [--pack-only]
"""
import argparse
import json
import struct
import sys
import time
from pathlib import Path

sys.path.insert(0, '/android/games/totk/scripts')
sys.path.insert(0, '/android/games/totk/android')
import prepare_shader_seed as pss          # noqa: E402
import vk_reflect                          # noqa: E402
from pack_shader_seed import pack_seed     # noqa: E402
from shader_list import ShaderList         # noqa: E402

YAZ0, ZSTD = b'Yaz0', b'\x28\xb5\x2f\xfd'


def say(*a):
    print(time.strftime('[%H:%M:%S]'), *a, flush=True)


def yaz0(src):
    """Yaz0 (the Switch's run-length + back-reference format) -> the decompressed bytes."""
    if src[:4] != YAZ0:
        raise ValueError('not a Yaz0 stream')
    size = struct.unpack_from('>I', src, 4)[0]
    out = bytearray()
    at, src_len = 16, len(src)
    while len(out) < size:
        if at >= src_len:
            raise ValueError('truncated Yaz0 stream')
        code = src[at]
        at += 1
        for bit in range(7, -1, -1):
            if len(out) >= size:
                break
            if code >> bit & 1:
                if at >= src_len:
                    raise ValueError('truncated Yaz0 literal')
                out.append(src[at])
                at += 1
                continue
            if at + 1 >= src_len:
                raise ValueError('truncated Yaz0 reference')
            pair = src[at] << 8 | src[at + 1]
            at += 2
            distance, length = pair & 0xfff, pair >> 12
            if length == 0:
                if at >= src_len:
                    raise ValueError('truncated Yaz0 long reference')
                length = src[at] + 0x12
                at += 1
            else:
                length += 2
            if distance + 1 > len(out):      # distance 0 is the run-length case: the byte just written
                raise ValueError('Yaz0 reference before the start of the output')
            start = len(out) - distance - 1
            for i in range(length):
                if len(out) >= size:
                    break
                out.append(out[start + i])
    return bytes(out)


def decoder(romfs, read, game='botw'):
    """decode(raw) -> the archive's content. BotW: Yaz0 (a pack may be Yaz0 of a Yaz0?), then SARC / BNSH as stored."""
    def decode(raw):
        for _ in range(4):
            if raw[:4] == YAZ0:
                raw = yaz0(raw)
            elif raw[:4] == ZSTD:            # a few BotW dumps carry plain Zstandard frames, no dictionary
                import compression.zstd as zstd
                info = zstd.get_frame_info(raw)
                if info.decompressed_size is None or info.decompressed_size > 512 << 20:
                    raise ValueError('unbounded shader package')
                raw = zstd.decompress(raw)
            else:
                break
        return raw
    return decode


def startup_package(name, game='totk'):
    """The packages whose shaders are translated for the default bind state: BotW boots from Pack/Bootup*.pack."""
    if game == 'botw':
        return name.startswith('Pack/Bootup')
    return pss.startup_package(name, game)


def visit(found, startup, decode, name, data, keys, game, depth=0):
    """prepare_shader_seed.inventory's visit(), following it step for step."""
    if data[:4] == b'BAHS':
        for key, stage, control, code in pss.sharcb_shaders(data, game):
            found.setdefault(key, (stage, control, code, name))
            keys.add(key)
            startup.add(key)
    if data[:4] == b'SARC':
        if depth > 4:
            return
        for member, raw in pss.sarc(data).items():
            visit(found, startup, decode, name + '/' + member, decode(raw), keys, game, depth + 1)
        return
    pos = 0
    while True:
        # BotW's BNSH header is not 'BNSH' + four zero bytes (its version word is not 0), so the magic alone is the mark;
        # bnsh_shaders() then rejects everything that is not one (a 'BNSH' inside a string or a texture name).
        pos = data.find(b'BNSH', pos)
        if pos < 0:
            break
        try:
            size = struct.unpack_from('<I', data, pos + 28)[0]
            if size < 0x100 or pos + size > len(data):
                raise ValueError('BNSH size outside the file')
            for key, stage, control, code in pss.bnsh_shaders(data[pos:pos + size], game):
                found.setdefault(key, (stage, control, code, name))
                keys.add(key)
        except (ValueError, struct.error):
            pos += 4
            continue
        pos += max(size, 8)


def inventory(romfs, modules, game='botw'):
    """prepare_shader_seed.inventory() with the BotW decoder: every shader of the RomFS files the game folder names,
    then the game modules' embedded BNSH."""
    index = json.loads((romfs / 'index.json').read_text())
    if index.get('status') != 'pass':
        raise ValueError('RomFS has not passed integrity verification')
    entries = {r['path']: r for r in index['files']}
    folders = pss.GAMES[game]['folders']
    names = sorted(n for n in entries if not (folders and not n.startswith(folders)))
    found, startup, archives = {}, set(), []
    skipped = 0
    with open(romfs / 'romfs.bin', 'rb') as stream:
        def read(name):
            stream.seek(entries[name]['offset'])
            return stream.read(entries[name]['size'])
        decode = decoder(romfs, read, game)
        total = len(names)
        for number, name in enumerate(names, 1):
            if number % 25 == 0:
                say(f'{number}/{total} files, {len(found)} shaders, {len(startup)} startup')
            raw = read(name)
            if raw[:4] not in (pss.ZSTD, YAZ0, b'SARC', b'FSHA', b'BNSH', b'BAHS') and b'BNSH' not in raw:
                continue
            try:
                data = decode(raw)
            except Exception as error:      # one unreadable pack must not throw the whole seed away
                skipped += 1
                print(f'  {name}: {error}', flush=True)
                continue
            keys = set()
            try:
                visit(found, startup, decode, name, data, keys, game)
            except Exception as error:
                skipped += 1
                print(f'  {name}: {error}', flush=True)
                continue
            if startup_package(name, game):
                startup |= keys
            if keys or startup_package(name, game):
                archives.append(dict(path=name, sha256=pss.digest(raw)))
    with open(romfs / 'romfs.bin', 'rb') as stream:
        def read_module(name):
            stream.seek(entries[name]['offset'])
            return stream.read(entries[name]['size'])
        decode = decoder(romfs, read_module, game)
        for module in sorted(Path(modules).glob('*.patched.bin')) if modules else []:
            keys = set()
            visit(found, startup, decode, 'module:' + module.name[:-len('.patched.bin')], module.read_bytes(), keys, game)
            startup |= keys
    say(f'discovered {len(found)} unique shaders, {len(startup)} of them translated for the default bind state, '
        f'{skipped} files skipped')
    if not found:
        raise ValueError('no shaders discovered')
    return index, found, startup, archives


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--romfs', type=Path, default=Path('/in/romfs'))
    ap.add_argument('--modules', type=Path, default=Path('/in/modules'))
    ap.add_argument('--out', type=Path, default=Path('/out'))
    ap.add_argument('--work', type=Path, default=Path('/work'), help='where the loose seed is written (a volume, not the bind mount)')
    ap.add_argument('--xlate', type=Path, default=Path('/in/xlate/totk_xlate'))
    ap.add_argument('--spirv-cross', type=Path, default=Path('/in/bin/spirv-cross'))
    ap.add_argument('--list', type=Path, default=Path('/out/botw_shader_list.tsv'))
    ap.add_argument('--version', default='botw')
    ap.add_argument('--folders', default='Pack/', help="the RomFS folders that hold shaders ('Pack/' holds every bfsha)")
    ap.add_argument('--min-shaders', type=int, default=0)
    ap.add_argument('--sb-align', default='256')
    ap.add_argument('--pack-only', action='store_true', help='pack an existing loose seed in --out, translate nothing')
    ap.add_argument('--count', action='store_true', help='only inventory the RomFS and print what a seed would hold')
    a = ap.parse_args(argv)
    for stream in (sys.stdout, sys.stderr):
        if hasattr(stream, 'reconfigure'):
            stream.reconfigure(errors='replace')

    if a.pack_only:
        dst = a.out / 'shaders' / a.version
        dst.mkdir(parents=True, exist_ok=True)
        if a.sb_align:
            (dst / 'sb-align.txt').write_text(f'{a.sb_align}\n')
        say('packed', pack_seed(a.work / 'seed', dst / 'seed.vkpack'))
        return 0

    pss.GAMES['botw'] = dict(folders=tuple(f for f in a.folders.split(',') if f) or None,
                             min_shaders=a.min_shaders, list=a.list)
    pss.decoder = decoder
    pss.startup_package = startup_package
    pss.inventory = inventory
    pss.located = lambda locators, read, game='botw': {}
    pss.source_reader = lambda romfs, modules, game='botw': None

    a.list.parent.mkdir(parents=True, exist_ok=True)
    if not a.list.exists():
        a.list.write_text('# BOTW shader list v1 (native-harmonyos/tools/botw_seed.py). BotW has no recorded warm list yet:\n'
                          '# every startup shader is translated for its default bind state.\n')
    if a.count:
        started = time.monotonic()
        _, shaders, startup, archives = inventory(a.romfs, a.modules, 'botw')
        stages = {}
        for stage, *_ in shaders.values():
            stages[stage] = stages.get(stage, 0) + 1
        say(f'{len(shaders)} unique shaders {stages}, {len(startup)} startup, {len(archives)} archives '
            f'in {time.monotonic() - started:.0f} s')
        (a.out / 'shaders' / a.version).mkdir(parents=True, exist_ok=True)
        (a.out / 'inventory.json').write_text(json.dumps(dict(discovered=len(shaders), startup=len(startup),
                                                              stages=stages, archives=archives), indent=1))
        return 0
    started = time.monotonic()
    seed = a.work / 'seed'
    seed.mkdir(parents=True, exist_ok=True)
    report = pss.prepare(a.romfs, seed, a.xlate, a.spirv_cross, a.version, shader_list=a.list,
                         modules=a.modules, game='botw', keep_spirv=True)
    say(f'translated {report["shaders"]} variants in {time.monotonic() - started:.0f} s')
    converted, bad, unknown = vk_reflect.convert(seed, seed)
    say(f'reflected {converted} variants ({bad} incomplete, {len(unknown)} unclassified)')
    dst = a.out / 'shaders' / a.version
    dst.mkdir(parents=True, exist_ok=True)
    if a.sb_align:
        (dst / 'sb-align.txt').write_text(f'{a.sb_align}\n')
    pack = dst / 'seed.vkpack'
    say('packed', pack_seed(seed, pack), f'{pack.stat().st_size} bytes')
    (a.out / 'seed-report.json').write_text(json.dumps(report, indent=2) + '\n')
    return 0


if __name__ == '__main__':
    sys.exit(main())
