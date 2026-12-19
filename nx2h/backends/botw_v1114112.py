"""The Legend of Zelda: Breath of the Wild 1.9.0 (v1114112), from an already unpacked dump.

    inputs   a folder holding exefs/ (main, sdk, subsdk0, rtld) and romfs/ (+ aoc1/, aoc2/ for the DLC). No keys and
             no container: the update is already merged into that romfs/ (System/Version.txt says 1.9.0), so there is
             nothing to decrypt or to merge here. scan.identify_folder found this folder by exefs/main's build id.
             A folder with several games or a container (.nsp/.xci) beside the dump is scanned by scan.py too; the
             unpacked folder is preferred, and a container alone is reported as needing an unpacked 1.9.0 dump.
    check    the build ids: sdk / subsdk0 / rtld must be the ones the runtime's SDK patches were made for (they are the
             same files TOTK 1.4.3 ships), and main must be cd57b23f…, the build every offset in game_patches_botw.c is
             written against. tools/botw_probe.py prints this without touching anything.
    pack     romfs/ (41,062 files, 14 GiB) -> romfs.bin + runtime-index.bin + romfs-config.txt (tools/romfs_pack.py):
             the runtime reads one image and its index, not a folder tree.
    rewrite  main, subsdk0 and sdk through the zero-patch HarmonyOS rewriter (native-harmonyos/rewrite_botw.py), with
             the 1.9.0 build ids checked and structck's structural verification.
    guest    runtime-tables.bin for the loader (tools/prepare_runtime_botw.py) and the embedded module sources
             (gen_embed_ohos.py).
    seed     the Vulkan shader seed of the packed RomFS (tools/botw_seed.py), built in a container with the HarmonyOS
             translator and SPIRV-Cross (built when missing).

Nothing of the game is copied into this repository: the folder stays where the player put it, and everything this
backend makes goes into prepared/botw-1.9.0/ (ignored by git and by the full package)."""
from __future__ import annotations

import json
import re
import shutil
from pathlib import Path

from .. import config
from .. import buildids
from .common import BaseBackend

# exefs/main of 1.9.0 / v1114112: every patch offset in game_patches_botw.c is anchored to this one build
MAIN_BUILD_ID = "cd57b23fa4bbad65803d9788c01821ee"
# the modules the SDK rule set of TOTK 1.4.3 already covers (byte-identical files, verified by SHA-256)
REUSED_BUILD_IDS = {"sdk": "574284b40c06cf1821a44857939083be",
                    "subsdk0": "f39f4c431234c72eb520cfdd1001bbcf",
                    "rtld": "263c3426d28af8d8cce29a9d2da8ff0f"}
# the RomFS folder must hold these: a partial copy is the usual way a "merged" dump is not merged after all
REQUIRED_DIRS = ("System", "Pack", "Actor", "Model")

STEPS = [("pack", "打包 RomFS（解包目录 → romfs.bin）"),
         ("rewrite", "改写游戏代码（main / subsdk0 / sdk）"),
         ("guest", "运行时表与嵌入源码"),
         ("seed", "着色器种子")]


def state(root: Path) -> dict:
    """What has been made already, by the files each step writes last."""
    w = root / "prepared" / "botw-1.9.0"
    return {
        "pack": (w / "romfs-packed" / "romfs.bin").is_file() and (w / "romfs-packed" / "runtime-index.bin").is_file(),
        "rewrite": (w / "rewritten" / "phase12-validation.json").is_file() and
                   (w / "rewritten" / "main.patched.bin").is_file(),
        "guest": (w / "game-data" / "runtime-tables.bin").is_file() and (w / "guest" / "guest_images.S").is_file(),
        "seed": (w / "seed-build-sb256" / "shaders" / "botw" / "seed.vkpack").is_file() and
                (w / "seed-build-sb256" / "shaders" / "botw" / "sb-align.txt").is_file(),
    }


class Backend(BaseBackend):
    key = "botw_v1114112"
    title_id = "01007EF00011E000"
    name = "塞尔达传说 旷野之息"
    version = "1.9.0"
    update = "v1114112"
    slug = "botw"
    log_name = "botw"
    screen = None

    # ---------- inputs ----------
    def pick_inputs(self, items) -> tuple:
        """The unpacked 1.9.0 folder of this game. A container (.nsp / .nsz / .xci / .xcz) is recognised by scan.py but
        not unpacked here: the 1.9.0 update inside it is an NCA that needs keys and a merge step, so the user needs an
        unpacked dump (exefs/ + romfs/, update merged) for this backend."""
        mine = [it for it in items if it.kind == "dir" and it.base_title == self.title_id]
        problems = []
        if not mine:
            weird = [it for it in items if it.base_title == self.title_id]
            if weird:
                problems.append(f"找到了 {weird[0].kind} 容器：旷野之息需要先解包成目录（exefs/ + romfs/，且 1.9.0 更新已合并），"
                                "再把包含该目录的文件夹加进来")
            else:
                problems.append("缺本体：需要已解包的目录（里面有 exefs/ 和 romfs/，更新已合并、System/Version.txt 是 1.9.0）")
            return {}, problems
        folder = mine[0].path
        for d in REQUIRED_DIRS:
            if not (folder / "romfs" / d).is_dir():
                problems.append(f"{folder}\\romfs 里没有 {d}\\：这份不是完整的 1.9.0（更新没合并进 RomFS 时就是这样）")
        v = buildids.version_file(folder)
        if v and v != self.version:
            problems.append(f"RomFS 的 System/Version.txt 是 {v}，不是 {self.version}：本后端只对 1.9.0 的偏移负责")
        ids = {"main": buildids.main_build_id(folder / "exefs")}
        ids.update({m: self._build_id(folder / "exefs" / m) for m in REUSED_BUILD_IDS})
        for m, want in [("main", MAIN_BUILD_ID), *REUSED_BUILD_IDS.items()]:
            got = ids.get(m)
            if got and got != want:
                self.ev.red(f"exefs/{m} 的构建 ID 是 {got}，应为 {want}：这份不是 1.9.0 的组合，补丁偏移会错")
                return {}, [f"exefs/{m} 的构建 ID 不是 1.9.0 的"]
        return {"dir": folder}, problems

    @staticmethod
    def _build_id(p: Path) -> str:
        try:
            with open(p, "rb") as f:
                head = f.read(0x60)
        except OSError:
            return ""
        return head[0x40:0x60].hex()[:32] if len(head) >= 0x60 and head[:4] == b"NSO0" else ""

    def needs_inputs(self) -> bool:
        return not all(state(self.root).values())

    def needs_keys(self) -> bool:
        """An unpacked dump is not encrypted, and BotW's fonts come from its own RomFS: no keys, no firmware."""
        return False

    # ---------- steps ----------
    def prepare(self, inputs: dict, keys, library: list) -> bool:
        st = state(self.root)
        if all(st.values()):
            self.ev.say("    已有的准备结果齐全（prepared/botw-1.9.0），跳过")
            return True
        folder = inputs.get("dir")
        if not folder:
            self.ev.red("没有输入目录（需要含 exefs/ 和 romfs/ 的解包目录）")
            return False
        w = self.root / "prepared" / "botw-1.9.0"
        out = w / "romfs-packed"
        script = self.root / "native-harmonyos" / "prepare_botw.py"

        for name, label in STEPS:
            if st.get(name):
                continue
            self.ev.step(label)
            if name == "pack":
                romfs = Path(folder) / "romfs"
                need = sum(p.stat().st_size for p in romfs.rglob("*") if p.is_file()) if romfs.is_dir() else 0
                free = shutil.disk_usage(str(w if w.exists() else self.root)).free
                if free < need + (2 << 30):
                    self.ev.red(f"打包要在 {out} 再放一份 {need / 2**30:.1f} GiB，只剩 {free / 2**30:.1f} GiB："
                                "腾出空间再来，或把 prepared 指到另一块盘")
                    return False
            cmd = [config.python(), "-I", str(script), "--dir", str(folder), "--only", name]
            rc = self._run(f"prepare-{name}", cmd)[0]
            if rc != 0:
                self.ev.red(f"{label} 没有完成（退出码 {rc}），详细输出在日志里")
                return False
            st = state(self.root)
            if not st.get(name):
                self.ev.red(f"{label}：运行结束但没有产出预期的文件")
                return False
        return True

    def _embed_guest(self) -> bool:
        """Regenerate guest_images.S when the .incbin paths name another PC/folder (plain Python, no Docker)."""
        out_dir = self.root / "prepared" / "botw-1.9.0"
        s = out_dir / "guest" / "guest_images.S"
        if not s.is_file():
            self.ev.red("缺 guest/guest_images.S：请先完成「运行时表与嵌入源码」")
            return False
        paths = re.findall(r'\.incbin "([^"]+)"', s.read_text(encoding="utf-8", errors="replace"))
        if all(Path(p).is_file() for p in paths):
            return True
        cmd = [config.python(), "-I", "native-harmonyos/gen_embed_ohos.py", "prepared/botw-1.9.0/rewritten",
               "prepared/botw-1.9.0/x0", "prepared/botw-1.9.0/guest"]
        if self._run("embed", cmd)[0] != 0:
            return False
        paths = re.findall(r'\.incbin "([^"]+)"', s.read_text(encoding="utf-8", errors="replace"))
        if not all(Path(p).is_file() for p in paths):
            self.ev.red("guest/guest_images.S 里的路径在这台电脑上找不到：请重新完成「运行时表与嵌入源码」")
            return False
        return True

    def libs(self) -> bool:
        if not self._embed_guest():
            return False
        cmd = [config.python(), "-I", "native-harmonyos/build_ohos.py", "--gpu", "vk", "--version", "botw",
               "--guest", "prepared/botw-1.9.0/guest"]
        return self._run("libs", cmd)[0] == 0

    def push_list(self) -> list:
        """What goes to <files>/game-botw and <files>/android/shaders/botw. BotW's fonts are in its RomFS, so there is
        no shared-fonts step and no fonts/ folder."""
        w = self.root / "prepared" / "botw-1.9.0"
        r = w / "romfs-packed"
        g = w / "game-data"
        s = w / "seed-build-sb256" / "shaders" / "botw"
        out = [(r / f, f"game-botw/{f}") for f in ("romfs.bin", "runtime-index.bin", "romfs-config.txt")]
        out += [(g / "runtime-tables.bin", "game-botw/runtime-tables.bin")]
        out += [(s / f, f"android/shaders/botw/{f}") for f in ("sb-align.txt", "seed.vkpack")]
        # the CC0 colour LUTs the PC build ships (assets/lut/README.md); a player's own .cube dropped in the same folder
        # is listed by the settings page too, which is why this folder is what the runtime reads
        out += [(p, f"android/lut/{p.name}") for p in sorted((self.root / "assets" / "lut").glob("*.cube"))]
        return out