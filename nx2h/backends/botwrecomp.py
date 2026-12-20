"""The Legend of Zelda: Breath of the Wild 1.9.0 (v1114112), through the OHOS botwrecomp backend.

    inputs   either an already unpacked 1.9.0 folder (exefs/ + merged romfs/, System/Version.txt = 1.9.0) or a base
             container (card .xci / eShop .nsp, compressed .xcz / .nsz) plus the 1.9.0 update container (.nsp / .nsz,
             v1114112). Containers are decompressed with NSZ and extracted/merged with keys into work/botwrecomp-data;
             the unpacked folder is used in place, never copied. Games.tsv defaults to this backend; the older
             botw_v1114112 backend stays registered as experimental only.
    prepare  adopt the unpacked folder (writes work/botwrecomp-data/source.json) or decompress + extract + merge the
             base and update containers (native-harmonyos/tools/extract_botw.py)
    libs     libmain.so (scripts/build_ohos_runtime.ps1, when missing) then botwgame.so from the player's exefs
             (scripts/build_gamelib_ohos.ps1); both land in work/ as the HAP builder expects
    hap      native-harmonyos/build_hap.ps1 -Tag <tag>: artifacts/release/<tag>/botwrecomp-harmonyos-<tag>-signed.hap
    push     extracted/exefs/*, extracted/botwgame.so(.id). When the phone still has the old BOTW backend's
             game-botw/romfs.bin + runtime-index.bin (TOTKRFS1, 14 GiB) in the same app sandbox nothing large is
             sent: the runtime finds that pair at its original path directly (no extracted/romfs.link needed); otherwise
             the player's romfs/ is packed with tools/romfs_pack.py and pushed as extracted/romfs.bin + runtime-index.bin
             (again no link). A stale extracted/romfs.link left by earlier versions is removed after pushing.

No game file is written into backends/botwrecomp: prepared data, generated C and images all live under config.WORK."""
from __future__ import annotations

import json
import os
import shutil
from pathlib import Path

from .. import buildids
from .. import config
from .common import BaseBackend

MAIN_BUILD_ID = "cd57b23fa4bbad65803d9788c01821ee"
REUSED_BUILD_IDS = {"sdk": "574284b40c06cf1821a44857939083be",
                    "subsdk0": "f39f4c431234c72eb520cfdd1001bbcf",
                    "rtld": "263c3426d28af8d8cce29a9d2da8ff0f"}
REQUIRED_DIRS = ("System", "Pack", "Actor", "Model")
BASE_KINDS = ("xci", "nsp", "xcz", "nsz")


def data_root() -> Path:
    return config.WORK / "botwrecomp-data"


def state_path() -> Path:
    return data_root() / "source.json"


def _build_id(p: Path) -> str:
    try:
        with open(p, "rb") as f:
            head = f.read(0x60)
    except OSError:
        return ""
    return head[0x40:0x60].hex()[:32] if len(head) >= 0x60 and head[:4] == b"NSO0" else ""


class Backend(BaseBackend):
    key = "botwrecomp"
    title_id = "01007EF00011E000"
    name = "塞尔达传说 旷野之息"
    version = "1.9.0"
    update = "v1114112"
    slug = "botw"
    log_name = "botwrecomp"
    libs_label = "libmain.so / botwgame.so"
    screen = None

    def __init__(self, ev, hdc):
        super().__init__(ev, hdc)
        # keep every generated / staged file out of backends/botwrecomp
        self.prep = config.WORK / "botwrecomp-prep"
        self._romfs_mode = None

    # ---------- inputs ----------
    @staticmethod
    def _check_unpacked(folder: Path) -> list:
        problems = []
        for d in REQUIRED_DIRS:
            if not (folder / "romfs" / d).is_dir():
                problems.append(f"{folder}\\romfs 里没有 {d}\\：这份不是完整的 1.9.0（更新没合并进 RomFS 时就是这样）")
        v = buildids.version_file(folder)
        if v and v != "1.9.0":
            problems.append(f"RomFS 的 System/Version.txt 是 {v}，不是 1.9.0：botwrecomp 只对 1.9.0 负责")
        elif not v:
            problems.append(f"{folder}\\romfs\\System\\Version.txt 读不出来（不是完整的 1.9.0 解包目录）")
        ids = {"main": buildids.main_build_id(folder / "exefs")}
        ids.update({m: _build_id(folder / "exefs" / m) for m in REUSED_BUILD_IDS})
        for m, want in [("main", MAIN_BUILD_ID), *REUSED_BUILD_IDS.items()]:
            got = ids.get(m)
            if not got:
                problems.append(f"缺 exefs/{m} 或它不是 NSO0 文件")
            elif got != want:
                problems.append(f"exefs/{m} 的构建 ID 是 {got}，不是 1.9.0 的 {want}")
        return problems

    def pick_inputs(self, items) -> tuple:
        mine = [it for it in items if it.kind == "dir" and it.base_title == self.title_id]
        if mine:
            folder = mine[0].path
            return {"dir": folder}, self._check_unpacked(folder)
        base = sorted((it for it in items if it.kind in BASE_KINDS and it.base_title == self.title_id
                       and any(r == "base" for _, _, r in it.titles)),
                      key=lambda it: BASE_KINDS.index(it.kind))
        upd = [it for it in items if it.kind in ("nsp", "nsz") and it.base_title == self.title_id
               and any(r == "update" for _, _, r in it.titles)]
        problems = []
        if not base:
            problems.append("缺本体：已解包的 1.9.0 目录（exefs/ + 合并后的 romfs/，System/Version.txt=1.9.0），"
                            "或本体容器 .xci / .nsp / .xcz / .nsz")
        if not upd:
            problems.append(f"缺 1.9.0 更新容器 .nsp / .nsz（{self.title_id[:13]}800 / {self.update}）；"
                            "已解包目录不需要更新文件")
        else:
            bad = [v for it in upd for _, v, r in it.titles if r == "update" and v and v != self.update]
            if bad:
                problems.append(f"更新容器的版本是 {', '.join(sorted(set(bad)))}，需要 {self.update}")
        return {"base": base[0].path if base else None, "update": upd[0].path if upd else None}, problems

    def _info(self) -> dict:
        p = state_path()
        try:
            info = json.loads(p.read_text(encoding="utf-8"))
        except (OSError, ValueError):
            return {}
        exefs, romfs = Path(info.get("exefs", "")), Path(info.get("romfs", ""))
        if not (exefs / "main").is_file() or not romfs.is_dir():
            return {}
        return info

    def needs_inputs(self) -> bool:
        info = self._info()
        if not info:
            return True
        return buildids.main_build_id(Path(info["exefs"])) != MAIN_BUILD_ID

    def needs_keys(self) -> bool:
        info = self._info()
        return not info or info.get("kind") == "container"

    # ---------- container helpers ----------
    def _hactool(self) -> str:
        cand = config.local().get("hactool") or os.environ.get("NX2H_HACTOOL")
        if cand and Path(cand).is_file():
            return str(cand)
        w = shutil.which("hactool")
        if w:
            return w
        for c in (config.APP_DIR / "bin" / "hactool.exe", config.APP_DIR / "tools" / "hactool.exe",
                  self.root.parent / "bin" / "hactool.exe"):
            if c.is_file():
                return str(c)
        return ""

    def _nsz_exe(self) -> str:
        venv = data_root() / "venv"
        exe = venv / ("Scripts/nsz.exe" if os.name == "nt" else "bin/nsz")
        if exe.is_file():
            return str(exe)
        self.ev.step("准备 NSZ 解压工具（首次）")
        py = config.python()
        if not py:
            return ""
        if not (venv / ("Scripts/python.exe" if os.name == "nt" else "bin/python")).is_file():
            if self._run("nsz-venv", [py, "-m", "venv", str(venv)])[0]:
                return ""
        vpy = venv / ("Scripts/python.exe" if os.name == "nt" else "bin/python")
        env = dict(self._env())
        try:
            from .. import mirrors
            env.update(mirrors.pip_env(self.ev.say))
        except Exception:
            pass
        if self._run("nsz-pip", [str(vpy), "-m", "pip", "install", "-q", "nsz==5.0.0"], env=env)[0]:
            return ""
        return str(exe) if exe.is_file() else ""

    def _decompress(self, src: Path, keys: Path) -> Path:
        """NSZ / XCZ -> NSP / XCI with nsz's hash-checked NCA conversion (output kept under work/)."""
        outdir = data_root() / "decompressed"
        ext = ".nsp" if src.suffix.lower() == ".nsz" else ".xci"
        out = outdir / (src.stem + ext)
        if out.is_file() and out.stat().st_size > src.stat().st_size * 0.5:
            return out
        nsz = self._nsz_exe()
        if not nsz:
            raise RuntimeError("没有可用的 nsz（需要 Python 3 的 venv 和网络安装 nsz==5.0.0）")
        stage = data_root() / "decompress-in"
        stage.mkdir(parents=True, exist_ok=True)
        for old in stage.iterdir():
            if old.is_file():
                old.unlink()
        # nsz only accepts lower-case suffixes
        low = stage / (src.stem + src.suffix.lower())
        try:
            os.link(src, low)
        except OSError:
            shutil.copy2(src, low)
        outdir.mkdir(parents=True, exist_ok=True)
        self.ev.detail(f"nsz -D {src.name}")
        code, lines = self._run("nsz", [nsz, "-D", "--keys", str(keys), "-o", str(outdir), str(low)])
        try:
            low.unlink()
        except OSError:
            pass
        text = "\n".join(lines)
        if code or "CORRUPTED" in text or not out.is_file():
            raise RuntimeError(f"解压 {src.name} 失败（nsz 退出码 {code}" + ("，NCA 校验失败" if "CORRUPTED" in text else "") + "）")
        return out

    # ---------- preparation ----------
    def prepare(self, inputs: dict, keys, library: list) -> bool:
        if not self.needs_inputs():
            self.ev.say("    已采用过 1.9.0 游戏目录，跳过输入准备")
            return True
        data_root().mkdir(parents=True, exist_ok=True)
        if inputs.get("dir"):
            folder = Path(inputs["dir"])
            problems = self._check_unpacked(folder)
            if problems:
                self.ev.red("；".join(problems[:4]))
                return False
            info = {"kind": "dir", "root": str(folder), "exefs": str(folder / "exefs"),
                    "romfs": str(folder / "romfs")}
            if (folder / "dlc" / "aoc.bin").is_file():
                info["dlc"] = str(folder / "dlc" / "aoc.bin")
            elif (folder / "dlc" / "aoc" / "aoc.bin").is_file():
                info["dlc"] = str(folder / "dlc" / "aoc" / "aoc.bin")
            state_path().write_text(json.dumps(info, ensure_ascii=False, indent=1), encoding="utf-8")
            self.ev.say(f"    采用已解包的 1.9.0 目录：{folder}（就地使用，不复制游戏文件）")
            return True

        base, update = inputs.get("base"), inputs.get("update")
        if not base or not update:
            self.ev.red("需要已解包的 1.9.0 目录，或本体容器 + 1.9.0 更新容器")
            return False
        prod = Path(keys) / "prod.keys" if keys else None
        if not prod or not prod.is_file():
            self.ev.red("容器路线需要 prod.keys：用 -k 指定它所在的文件夹")
            return False

        self.ev.step("解开本体与 1.9.0 更新容器并合并 RomFS")
        try:
            base_file = Path(base)
            upd_file = Path(update)
            if base_file.suffix.lower() in (".nsz", ".xcz"):
                self.ev.say(f"    解压本体 {base_file.name}（NSZ / XCZ）")
                base_file = self._decompress(base_file, prod)
            if upd_file.suffix.lower() == ".nsz":
                self.ev.say(f"    解压更新 {upd_file.name}（NSZ / XCZ）")
                upd_file = self._decompress(upd_file, prod)
            out = data_root() / "extracted"
            script = self.root / "native-harmonyos" / "tools" / "extract_botw.py"
            cmd = [config.python(), "-I", str(script), "--base", str(base_file), "--update", str(upd_file),
                   "--keys", str(prod), "--out", str(out)]
            hactool = self._hactool()
            if hactool:
                cmd += ["--hactool", hactool]
            code, _ = self._run("extract", cmd)
        except Exception as e:  # noqa: BLE001 - report the reason in one line
            self.ev.red(f"容器解包失败：{e}")
            return False
        if code:
            return False
        problems = self._check_unpacked(out)
        if problems:
            self.ev.red("解包合并后的目录不完整：" + "；".join(problems[:3]))
            return False
        info = {"kind": "container", "root": str(base), "base": str(base), "update": str(update),
                "exefs": str(out / "exefs"), "romfs": str(out / "romfs")}
        if (out / "dlc" / "aoc.bin").is_file():
            info["dlc"] = str(out / "dlc" / "aoc.bin")
        state_path().write_text(json.dumps(info, ensure_ascii=False, indent=1), encoding="utf-8")
        self.ev.say("    完成：1.9.0 的 exefs/ 与合并后的 romfs/ 已就绪")
        return True

    # ---------- libraries ----------
    def _ensure_ps(self, label: str, script: str, args: list = None) -> bool:
        cmd = ["powershell", "-NoProfile", "-ExecutionPolicy", "Bypass", "-File", str(self.root / "scripts" / script)]
        return self._run(label, cmd + list(args or []), env=dict(self._env(), PYTHON=config.python()))[0] == 0

    def libs(self) -> bool:
        info = self._info()
        if not info:
            self.ev.red("还没有 1.9.0 游戏目录：先完成游戏文件准备")
            return False
        runtime = config.WORK / "botwrecomp-ohos" / "libmain.so"
        gamelib = config.WORK / "botwrecomp-recomp" / "gamelib-build" / "botwgame.so"
        if not runtime.is_file():
            sdl = config.REPO / "prepared" / "botwrecomp" / "sdl-ohos" / "lib" / "libSDL3.so"
            if not sdl.is_file():
                self.ev.step("编译 SDL3（OHOS）")
                if not self._ensure_ps("sdl", "build_sdl_ohos.ps1"):
                    return False
            self.ev.step("编译运行时 libmain.so")
            if not self._ensure_ps("runtime", "build_ohos_runtime.ps1"):
                return False
        if not runtime.is_file():
            self.ev.red(f"运行时没有产出：{runtime}")
            return False
        if not gamelib.is_file() or not gamelib.with_name("botwgame.so.id").is_file():
            self.ev.step("从 exefs 生成并编译 botwgame.so（首次较久）")
            if not self._ensure_ps("gamelib", "build_gamelib_ohos.ps1",
                                   ["-Exefs", info["exefs"], "-LibMain", str(runtime), "-Force"]):
                return False
        if not gamelib.is_file() or not gamelib.with_name("botwgame.so.id").is_file():
            self.ev.red(f"游戏代码库没有产出：{gamelib}")
            return False
        return True

    # ---------- HAP / phone ----------
    def hap_path(self, tag: str) -> Path:
        return self.root / "artifacts" / "release" / tag / f"botwrecomp-harmonyos-{tag}-signed.hap"

    def _old_phone_romfs(self) -> bool:
        """True when the phone already holds the old backend's game-botw/romfs.bin + runtime-index.bin."""
        try:
            if not self.hdc.available() or not self.hdc.pick():
                return False
            out = self.hdc.shell(
                f"ls -l '{self.shell_files}/game-botw/romfs.bin' '{self.shell_files}/game-botw/runtime-index.bin' 2>&1")
        except Exception:
            return False
        sizes = {}
        for line in out.splitlines():
            parts = line.split()
            for name in ("romfs.bin", "runtime-index.bin"):
                if line.strip().endswith(name) and len(parts) >= 5:
                    try:
                        sizes[name] = int(parts[4])
                    except ValueError:
                        pass
        return sizes.get("romfs.bin", 0) > 10 * (1 << 30) and sizes.get("runtime-index.bin", 0) > (1 << 20)

    def _pack_romfs(self, info: dict) -> Path | None:
        packed = data_root() / "romfs-packed"
        if (packed / "romfs.bin").is_file() and (packed / "runtime-index.bin").is_file():
            return packed
        self.ev.step("打包 RomFS（解包目录 → romfs.bin，约数分钟）")
        script = config.REPO / "tools" / "romfs_pack.py"
        code, _ = self._run("pack-romfs", [config.python(), "-I", str(script), "--romfs", info["romfs"],
                                           "--out", str(packed)])
        return packed if code == 0 and (packed / "romfs.bin").is_file() else None

    def push_list(self) -> list:
        info = self._info()
        if not info:
            return []
        exefs = Path(info["exefs"])
        gamelib = config.WORK / "botwrecomp-recomp" / "gamelib-build"
        out = [(p, f"extracted/exefs/{p.name}") for p in sorted(exefs.iterdir()) if p.is_file()]
        out += [(gamelib / "botwgame.so", "extracted/botwgame.so"),
                (gamelib / "botwgame.so.id", "extracted/botwgame.so.id")]
        if self._romfs_mode is None:
            self._romfs_mode = "reuse" if self._old_phone_romfs() else "fresh"
            if self._romfs_mode == "reuse":
                self.ev.say("    手机已有旧后端的 game-botw/romfs.bin（TOTKRFS1）：新后端就地只读复用，不重推 14 GB")
            else:
                self.ev.say("    手机没有旧后端数据：这次会推送游戏 RomFS 镜像（约 14 GB；同一台手机只需一次）")
        if self._romfs_mode == "reuse":
            pass  # runtime opens <files>/game-botw/romfs.bin + runtime-index.bin directly (same package)
        else:
            packed = self._pack_romfs(info)
            if packed:
                out.append((packed / "romfs.bin", "extracted/romfs.bin"))
                out.append((packed / "runtime-index.bin", "extracted/runtime-index.bin"))
            else:
                out.append((packed / "romfs.bin" if packed else data_root() / "romfs-packed" / "romfs.bin",
                            "extracted/romfs.bin"))
        if info.get("dlc") and Path(info["dlc"]).is_file():
            out.append((Path(info["dlc"]), "dlc/aoc.bin"))
        return out

    def push(self) -> bool:
        if not super().push():
            return False
        # earlier versions pushed extracted/romfs.link; the runtime now finds the image by its direct path
        try:
            if self.hdc.available() and self.hdc.pick():
                self.hdc.shell(f"rm -f '{self.shell_files}/extracted/romfs.link'")
        except Exception:
            pass
        return True