"""Tears of the Kingdom 1.4.3 through the OHOS totkrecomp backend (TOTKDroid static recompilation).

This is the default TOTK backend; the older NativeGames-harmonyos backend stays as ``totk_v143`` fallback.

  inputs   the same 1.4.3 inputs as totk_v143: an already unpacked 1.4.3 folder (exefs/ + romfs/{index.json,
           romfs.bin}) or a base container (.xci/.nsp/.xcz/.nsz) + the 1.4.3 update .nsz. Once prepared/totkrecomp
           holds the 1.4.3 exefs no game files are needed any more (the phone's old game data is reused in place).
  prepare  copy only the five 1.4.3 exefs files into prepared/totkrecomp/extracted/exefs (about 45 MB); the 17 GB
           merged RomFS and the six shared fonts are never copied or re-pushed when the phone already holds the old
           backend's game-v143/romfs.bin and game-v143/fonts/. Sources, in order: an existing prepared exefs, the old
           backend's prepared/totk-v143 data, an unpacked folder, or the old backend's container pipeline (which
           builds the merged RomFS/fonts; only its exefs is adopted here).
  libs     work/totkrecomp-ohos/{libmain.so, libtotkrecomp.so} (incremental compiler runs via the backend's
           scripts) and work/totkrecomp-recomp/gamelib-build/totkgame.so{,.id} (built once from the 1.4.3 exefs).
  hap      native-harmonyos/build_hap.ps1 -Tag <tag>: artifacts/release/<tag>/totkrecomp-harmonyos-<tag>-signed.hap
  push     extracted/exefs/* (the game checks extracted/exefs/main.npdm), plus game-v143/romfs.bin only when the
           phone does not already have the old backend's RomFS, and game-v143/fonts/*.bfttf. Saves are linked by
           the app itself (same bundle name and app sandbox as totk_v143). A file the phone already has is skipped
           (same size and sampled SHA-256).

No game file is written into backends/totkrecomp: prepared data and build outputs live under the repository's
prepared/totkrecomp and work/, exactly where the backend's own scripts look for them.
"""
from __future__ import annotations

import json
import os
import shutil
from pathlib import Path

from .. import buildids
from .. import config
from .common import BaseBackend

EXEFS_FILES = ("main", "main.npdm", "rtld", "sdk", "subsdk0")


class Backend(BaseBackend):
    key = "totkrecomp"
    title_id = "0100F2C0115B6000"
    name = "塞尔达传说 王国之泪"
    version = "1.4.3"
    update = "v720896"
    MAIN_BUILD_ID = "277178b7dba1b6d4949a84778d4abc58"   # exefs/main of 1.4.3 / v720896
    slug = "totk"
    log_name = "totk"
    libs_label = "libmain.so / libtotkrecomp.so / totkgame.so"
    screen = None
    BASE_KINDS = ("xci", "nsp", "xcz", "nsz")
    ROMFS_MIN = 15 << 30   # the old backend's merged 1.4.3 romfs.bin is about 17 GB

    def __init__(self, ev, hdc):
        super().__init__(ev, hdc)
        # The backend's scripts read <project>/prepared/totkrecomp and <project>/work, where <project> is the folder that
        # holds backends/. From a checkout that is the repository; for the packed app (whose config.REPO is _internal/
        # and whose config.WORK is data/work) the configured backend still points at that checkout.
        self._project = self.root.resolve().parent.parent
        self._work = self._project / "work"
        self.prep = self._project / "prepared" / "totkrecomp"
        self._picked = None
        self._legacy_phone = None

    # ---------- paths ----------
    def _exefs_dir(self) -> Path:
        return self.prep / "extracted" / "exefs"

    def _source_path(self) -> Path:
        return self.prep / "source.json"

    def _source(self) -> dict:
        try:
            info = json.loads(self._source_path().read_text(encoding="utf-8"))
        except (OSError, ValueError):
            return {}
        return info if isinstance(info, dict) else {}

    def _write_source(self, info: dict) -> None:
        self.prep.mkdir(parents=True, exist_ok=True)
        self._source_path().write_text(json.dumps(info, ensure_ascii=False, indent=1) + "\n", encoding="utf-8")

    @staticmethod
    def _legacy_root() -> Path:
        return config.backend_root("totk_v143")

    def _exefs_ok(self) -> bool:
        d = self._exefs_dir()
        if not (d / "main").is_file() or buildids.main_build_id(d) != self.MAIN_BUILD_ID:
            return False
        return all((d / name).is_file() for name in EXEFS_FILES)

    # ---------- inputs ----------
    def _dir_problems(self, folder: Path) -> list:
        problems = []
        exefs, romfs = folder / "exefs", folder / "romfs"
        if not (exefs / "main").is_file():
            problems.append(f"{folder}\\exefs 里没有 main")
        else:
            got = buildids.main_build_id(exefs)
            if got and got != self.MAIN_BUILD_ID:
                problems.append(f"exefs/main 的构建 ID 是 {got}，不是 1.4.3 的 {self.MAIN_BUILD_ID}")
        if not (romfs / "index.json").is_file() or not (romfs / "romfs.bin").is_file():
            problems.append(f"{folder}\\romfs 里需要 index.json 和 romfs.bin（已合并的 1.4.3 RomFS）")
        return problems

    def pick_inputs(self, items) -> tuple:
        dirs = [it for it in items if it.kind == "dir" and it.base_title == self.title_id]
        if dirs:
            folder = Path(dirs[0].path)
            self._picked = "dir"
            return {"dir": folder}, self._dir_problems(folder)
        base = sorted((it for it in items if it.kind in self.BASE_KINDS
                       and any(r == "base" for _, _, r in it.titles)),
                      key=lambda it: self.BASE_KINDS.index(it.kind))
        upd = [it.path for it in items if it.kind == "nsz"
               and any(r == "update" and v == self.update for _, v, r in it.titles)]
        problems = []
        if not base:
            problems.append("缺本体（卡带 .xci，或 eShop 版 .nsp / .nsz / .xcz，"
                            "或已解包的 1.4.3 目录：exefs/ + romfs/{index.json,romfs.bin}）")
        if not upd:
            problems.append(f"缺 1.4.3 更新 .nsz（[{self.title_id[:13]}800][{self.update}]）；已解包目录不需要更新文件")
        self._picked = "container"
        return {"base": base[0].path if base else None, "update": upd[0] if upd else None}, problems

    def needs_inputs(self) -> bool:
        return not self._exefs_ok()

    def needs_keys(self) -> bool:
        if not self.needs_inputs():
            return False
        return self._picked != "dir"   # an unpacked 1.4.3 folder needs no keys

    # ---------- preparation ----------
    def _adopt_exefs(self, src: Path, info: dict) -> bool:
        src = Path(src)
        if not (src / "main").is_file():
            self.ev.red(f"缺少 exefs/main：{src}")
            return False
        got = buildids.main_build_id(src)
        if got != self.MAIN_BUILD_ID:
            self.ev.red(f"exefs/main 的构建 ID 是 {got or '（读不出）'}，不是 1.4.3 的 {self.MAIN_BUILD_ID}")
            return False
        missing = [name for name in EXEFS_FILES if not (src / name).is_file()]
        if missing:
            self.ev.red("exefs 不完整，缺：" + "、".join(missing))
            return False
        dst = self._exefs_dir()
        dst.mkdir(parents=True, exist_ok=True)
        for p in sorted(src.iterdir()):
            if not p.is_file():
                continue
            target = dst / p.name
            if (target.is_file() and target.stat().st_size == p.stat().st_size
                    and target.read_bytes() == p.read_bytes()):
                continue
            shutil.copy2(p, target)
        saved = {"exefs": str(dst)}
        saved.update({k: v for k, v in info.items() if v})
        self._write_source(saved)
        if not self._exefs_ok():
            self.ev.red(f"exefs 采用后仍不完整：{dst}")
            return False
        return True

    def prepare(self, inputs: dict, keys, library: list) -> bool:
        if self._exefs_ok():
            if not self._source_path().is_file():
                self._write_source({"kind": "existing", "exefs": str(self._exefs_dir())})
            self.ev.say("    1.4.3 exefs 已备好，跳过游戏文件准备")
            return True

        # 1) the old backend already prepared 1.4.3 data on this PC: adopt its exefs, keep its RomFS/fonts in place
        legacy = self._legacy_root()
        legacy_v = legacy / "prepared" / "totk-v143" / "extracted" / "v143"
        legacy_exefs = legacy_v / "exefs"
        legacy_romfs = legacy_v / "romfs" / "romfs.bin"
        if ((legacy_exefs / "main").is_file() and legacy_romfs.is_file()
                and buildids.main_build_id(legacy_exefs) == self.MAIN_BUILD_ID):
            if not self._adopt_exefs(legacy_exefs, {"kind": "legacy"}):
                return False
            self.ev.say(f"    沿用旧后端已准备好的 1.4.3 exefs（{legacy_exefs}），RomFS 与字体留在原处")
            return True

        # 2) an unpacked 1.4.3 folder: copy only exefs; use its merged romfs.bin/shared-fonts if a fresh phone needs them
        if inputs.get("dir"):
            folder = Path(inputs["dir"])
            problems = self._dir_problems(folder)
            if problems:
                self.ev.red("；".join(problems))
                return False
            fonts = folder / "shared-fonts"
            info = {"kind": "dir", "dir": str(folder), "romfs_bin": str(folder / "romfs" / "romfs.bin"),
                    "shared_fonts": str(fonts) if fonts.is_dir() else ""}
            if not self._adopt_exefs(folder / "exefs", info):
                return False
            self.ev.say(f"    采用已解包的 1.4.3 目录：{folder}（只复制 exefs，RomFS 留在原处）")
            return True

        # 3) containers: let the old backend run its prepare_v143 pipeline, then adopt just its exefs
        if not (inputs.get("base") and inputs.get("update")):
            self.ev.red("需要已解包的 1.4.3 目录，或本体容器 + 1.4.3 更新容器")
            return False
        from .totk_v143 import Backend as LegacyBackend
        self.ev.say("    用旧后端 prepare_v143 管线准备 1.4.3 数据（合并 RomFS / 字体），随后只采用其 exefs")
        if not LegacyBackend(self.ev, self.hdc).prepare(inputs, keys, library):
            return False
        if not (legacy_exefs / "main").is_file() or not legacy_romfs.is_file():
            self.ev.red(f"旧后端准备完成，但没有找到 {legacy_exefs} 或 {legacy_romfs}")
            return False
        return self._adopt_exefs(legacy_exefs, {"kind": "container"})

    # ---------- libraries ----------
    @staticmethod
    def _ps() -> list:
        # PowerShell 7 compiles in parallel; Windows PowerShell 5.1 is the fallback (sequential, see the script).
        exe = (os.environ.get("TOTK_PWSH") or shutil.which("pwsh") or shutil.which("powershell")
               or "powershell")
        return [exe, "-NoProfile", "-ExecutionPolicy", "Bypass", "-File"]

    def _ensure_ps(self, label: str, script: str, args: list = None) -> bool:
        cmd = self._ps() + [str(self.root / "scripts" / script)]
        return self._run(label, cmd + list(args or []), env=dict(self._env(), PYTHON=config.python()))[0] == 0

    def _ensure_upstream(self) -> bool:
        up = self.root / "upstream"
        if (up / "tools" / "gen.py").is_file():
            return True
        self.ev.step("拉取 TOTKDroid 上游")
        self._run("upstream", [config.python(), "-I", str(self.root / "upstream.py")])
        if (up / "tools" / "gen.py").is_file():
            return True
        self.ev.red(f"TOTKDroid 上游检出缺失：{up}（需要 git 和网络；可手动运行 python backends/totkrecomp/upstream.py）")
        return False

    def libs(self) -> bool:
        if not self._exefs_ok():
            self.ev.red("还没有 1.4.3 exefs：先完成游戏文件准备")
            return False
        if not self._ensure_upstream():
            return False
        work = self._work / "totkrecomp-ohos"
        runtime = work / "libmain.so"
        napi = work / "libtotkrecomp.so"
        gamelib_dir = self._work / "totkrecomp-recomp" / "gamelib-build"
        gamelib = gamelib_dir / "totkgame.so"
        self.ev.step("编译运行时 libmain.so（增量）")
        if not self._ensure_ps("runtime", "build_ohos_runtime.ps1"):
            return False
        self.ev.step("编译 NAPI libtotkrecomp.so")
        if not self._ensure_ps("napi", "build_ohos_napi.ps1"):
            return False
        for p in (runtime, napi):
            if not p.is_file():
                self.ev.red(f"原生库没有产出：{p}")
                return False
        if not gamelib.is_file() or not gamelib.with_name("totkgame.so.id").is_file():
            self.ev.step("从 exefs 生成并编译 totkgame.so（首次较久）")
            if not self._ensure_ps("gamelib", "build_gamelib_ohos.ps1",
                                   ["-Exefs", str(self._exefs_dir()), "-LibMain", str(runtime)]):
                return False
        if not gamelib.is_file() or not gamelib.with_name("totkgame.so.id").is_file():
            self.ev.red(f"游戏代码库没有产出：{gamelib}")
            return False
        return True

    # ---------- HAP / phone ----------
    def hap_path(self, tag: str) -> Path:
        return self.root / "artifacts" / "release" / tag / f"totkrecomp-harmonyos-{tag}-signed.hap"

    def install(self, hap: Path) -> bool:
        """Install only; the new app's command start does not create extracted/ (push makes the folders itself), so
        there is no 45 s folder wait here like BaseBackend.install does for the old backend."""
        self.hdc.shell(f"aa force-stop {self.bundle}")
        out = self.hdc.install(hap)
        if "success" not in out.lower():
            self.ev.red("安装失败：" + (out.splitlines()[0] if out else "安装失败"))
            return False
        return True

    def _phone_has_legacy_romfs(self) -> bool:
        """True when the phone already holds the old backend's game-v143/romfs.bin (about 17 GB)."""
        if self._legacy_phone is not None:
            return self._legacy_phone
        ok = False
        try:
            if self.hdc.available() and self.hdc.pick():
                out = self.hdc.shell(f"ls -l '{self.shell_files}/game-v143/romfs.bin' 2>&1")
                for line in out.splitlines():
                    parts = line.split()
                    if line.strip().endswith("romfs.bin") and len(parts) >= 5:
                        try:
                            ok = int(parts[4]) >= self.ROMFS_MIN
                        except ValueError:
                            pass
        except Exception:
            ok = False
        self._legacy_phone = ok
        return ok

    def _romfs_for_push(self) -> Path:
        info = self._source()
        candidates = [
            Path(info["romfs_bin"]) if info.get("romfs_bin") else None,
            self.prep / "game-v143" / "romfs.bin",
            self._legacy_root() / "prepared" / "totk-v143" / "extracted" / "v143" / "romfs" / "romfs.bin",
        ]
        for p in candidates:
            if p and p.is_file():
                return p
        return candidates[-1]

    def _font_files(self) -> list:
        info = self._source()
        dirs = []
        if info.get("shared_fonts"):
            dirs.append(Path(info["shared_fonts"]))
        dirs += [self._legacy_root() / "prepared" / "totk-v143" / "shared-fonts",
                 self.prep / "game-v143" / "fonts",
                 self._work / "shared-fonts"]
        for d in dirs:
            if d.is_dir():
                files = sorted(p for p in d.glob("*.bfttf") if p.is_file())
                if files:
                    return files
        return []

    def push_list(self) -> list:
        exefs = self._exefs_dir()
        out = [(p, f"extracted/exefs/{p.name}") for p in sorted(exefs.iterdir()) if p.is_file()] if exefs.is_dir() else []
        if self._phone_has_legacy_romfs():
            self.ev.say("    手机已有旧后端的 game-v143/romfs.bin，新后端直接复用，不重推 17 GB")
        else:
            out.append((self._romfs_for_push(), "game-v143/romfs.bin"))
        out += [(p, f"game-v143/fonts/{p.name}") for p in self._font_files()]
        return out