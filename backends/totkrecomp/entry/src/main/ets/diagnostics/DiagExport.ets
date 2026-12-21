// One-tap diagnostic package for TOTK: runtime log (files/totkrecomp.log), android configs, capability/topology/load-test
// probe files and (explicitly, after the confirmation dialog) every file under files/save. A copy is kept in
// files/diagnostics/ and the player can also choose where to save it through the system document picker.
import { fileIo as fs, picker } from '@kit.CoreFileKit';
import { zlib } from '@kit.BasicServicesKit';
import { common } from '@kit.AbilityKit';

function ensureDir(dir: string): void {
  if (!fs.accessSync(dir)) fs.mkdirSync(dir, true);
}

function removeDir(dir: string): void {
  if (fs.accessSync(dir)) fs.rmdirSync(dir);
}

function two(n: number): string {
  return n < 10 ? '0' + n : String(n);
}

function stamp(d: Date): string {
  return '' + d.getFullYear() + two(d.getMonth() + 1) + two(d.getDate()) + '-' + two(d.getHours()) + two(d.getMinutes()) +
    two(d.getSeconds());
}

function listFiles(dir: string): string[] {
  if (!fs.accessSync(dir)) return [];
  try {
    return fs.listFileSync(dir, { recursion: true }).map((p: string) => p.startsWith('/') ? p.substring(1) : p);
  } catch (e) {
    return [];
  }
}

function copyTree(src: string, dst: string): number {
  const files = listFiles(src);
  if (files.length === 0) return 0;
  ensureDir(dst);
  let n = 0;
  for (const rel of files) {
    const from = src + '/' + rel;
    const to = dst + '/' + rel;
    const cut = to.lastIndexOf('/');
    ensureDir(to.substring(0, cut));
    try {
      if (fs.statSync(from).isDirectory()) continue;
      fs.copyFileSync(from, to);
      n++;
    } catch (e) {
      // Skip an unreadable single file; the rest of the package is still useful.
    }
  }
  return n;
}

function copyOne(src: string, dst: string): boolean {
  try {
    if (!fs.accessSync(src)) return false;
    if (fs.statSync(src).isDirectory()) return false;
    const cut = dst.lastIndexOf('/');
    ensureDir(dst.substring(0, cut));
    fs.copyFileSync(src, dst);
    return true;
  } catch (e) {
    return false;
  }
}

function copyStream(fromFd: number, toFd: number): void {
  const buf = new ArrayBuffer(1024 * 1024);
  for (;;) {
    const n = fs.readSync(fromFd, buf);
    if (n <= 0) break;
    fs.writeSync(toFd, buf, { length: n });
  }
}

export class DiagSummary {
  name: string = '';
  logFiles: number = 0;
  saveFiles: number = 0;
  localPath: string = '';
  picked: boolean = false;
}

// Builds files/diagnostics/TOTK-Diagnostics-<stamp>.zip and offers to save a copy via the document picker.
export async function exportDiagnosticPackage(context: common.UIAbilityContext): Promise<DiagSummary> {
  const files = context.filesDir;
  const work = context.cacheDir + '/diag-export';
  removeDir(work);
  const name = 'TOTK-Diagnostics-' + stamp(new Date()) + '.zip';
  const stage = work + '/TOTK-Diagnostics';
  ensureDir(stage + '/logs');
  ensureDir(stage + '/config');
  ensureDir(stage + '/diagnostics');
  ensureDir(stage + '/save');

  const out = new DiagSummary();
  out.name = name;

  // Runtime file log at the data root (enabled by debug_mode -> log_file = 1).
  let logs = 0;
  if (copyOne(files + '/totkrecomp.log', stage + '/logs/totkrecomp.log')) logs++;
  for (const f of ['env.txt', 'env-dev.txt', 'xeg-caps.txt', 'soc-topology.txt', 'load-test.txt']) {
    if (copyOne(files + '/android/' + f, stage + '/logs/android/' + f)) logs++;
  }
  out.logFiles = logs;

  // Configs and version/probe files.
  for (const f of ['settings.json', 'env.txt', 'totkrecompandroid.ini', 'game_version.txt', 'native-faults.json']) {
    copyOne(files + '/android/' + f, stage + '/config/' + f);
  }
  for (const f of ['xeg-caps.txt', 'soc-topology.txt', 'load-test.txt']) {
    copyOne(files + '/android/' + f, stage + '/diagnostics/' + f);
  }
  if (copyOne(files + '/cache/xeg-caps.txt', stage + '/diagnostics/cache-xeg-caps.txt')) { /* optional fallback */ }
  if (copyOne(files + '/cache/soc-topology.txt', stage + '/diagnostics/cache-soc-topology.txt')) { /* optional */ }
  if (copyOne(files + '/cache/pipeline-stats.txt', stage + '/diagnostics/pipeline-stats.txt')) { /* non-RT seed stats */ }
  if (copyOne(files + '/cache/pipeline-stats-rt.txt', stage + '/diagnostics/pipeline-stats-rt.txt')) { /* RT seed stats */ }
  if (copyOne(files + '/cache/pipeline-import-status.txt', stage + '/diagnostics/pipeline-import-status.txt')) { /* last non-RT seed import */ }
  if (copyOne(files + '/cache/pipeline-import-status-rt.txt', stage + '/diagnostics/pipeline-import-status-rt.txt')) { /* last RT seed import */ }
  // Crash diagnostics directory, if the crash handler saved anything.
  for (const f of ['crash-summary.txt', 'last-crash.txt']) {
    copyOne(files + '/native-faults/' + f, stage + '/diagnostics/' + f);
  }

  // Saves: the whole live save tree (files/save includes save_0 and any in-app backups).
  out.saveFiles = copyTree(files + '/save', stage + '/save');

  try {
    const manifest = 'TOTKRecomp HarmonyOS 诊断包\n' +
      '生成时间: ' + new Date().toString() + '\n' +
      '包名: nx2h.u000000.totk\n' +
      '诊断包含存档: 是（save/ 目录，共 ' + out.saveFiles + ' 个文件）\n' +
      '日志文件数: ' + out.logFiles + '\n';
    const mf = fs.openSync(stage + '/manifest.txt', fs.OpenMode.READ_WRITE | fs.OpenMode.CREATE | fs.OpenMode.TRUNC);
    fs.writeSync(mf.fd, manifest);
    fs.closeSync(mf);

    const zip = work + '/' + name;
    await zlib.compressFile(stage, zip, { level: zlib.CompressLevel.COMPRESS_LEVEL_DEFAULT_COMPRESSION });

    const diagDir = files + '/diagnostics';
    ensureDir(diagDir);
    const local = diagDir + '/' + name;
    fs.copyFileSync(zip, local);
    out.localPath = local;

    const options = new picker.DocumentSaveOptions();
    options.newFileNames = [name];
    const uris = await new picker.DocumentViewPicker(context).save(options);
    if (uris.length > 0) {
      const from = fs.openSync(zip, fs.OpenMode.READ_ONLY);
      const to = fs.openSync(uris[0], fs.OpenMode.WRITE_ONLY | fs.OpenMode.TRUNC);
      try {
        copyStream(from.fd, to.fd);
        out.picked = true;
      } finally {
        fs.closeSync(from);
        fs.closeSync(to);
      }
    }
  } finally {
    removeDir(work);
  }
  return out;
}

export class SeedExportSummary {
  name: string = '';
  localPath: string = '';
  picked: boolean = false;
  bytes: number = 0;
}

// Copies the runtime's portable TOTKSEED1 file for the given namespace (non-RT: files/cache/pipeline-seed.bin,
// RT: files/cache/pipeline-seed-rt.bin) to files/seed-exports/ and offers the system save picker. No server upload.
export async function exportPipelineSeed(context: common.UIAbilityContext, rt: boolean = false): Promise<SeedExportSummary> {
  const files = context.filesDir;
  const suffix = rt ? '-rt' : '';
  const src = files + '/cache/pipeline-seed' + suffix + '.bin';
  if (!fs.accessSync(src)) {
    throw new Error(rt
      ? '还没有可导出的光追种子，请先开启「光线追踪」与「管线预热」，重启游戏页并正常游玩后再导出'
      : '还没有可导出的种子，请先开启「管线预热」并进入游戏正常游玩（建议通关后）再导出');
  }
  const size = fs.statSync(src).size;
  if (size <= 64) throw new Error('种子文件为空，请先进入游戏正常游玩一段时间');
  const out = new SeedExportSummary();
  out.name = 'TOTK-Recomp-Seed' + (rt ? '-RT' : '') + '-' + stamp(new Date()) + '.tks';
  out.bytes = size;

  const exportDir = files + '/seed-exports';
  ensureDir(exportDir);
  const local = exportDir + '/' + out.name;
  fs.copyFileSync(src, local);
  out.localPath = local;

  const options = new picker.DocumentSaveOptions();
  options.newFileNames = [out.name];
  const uris = await new picker.DocumentViewPicker(context).save(options);
  if (uris.length > 0) {
    const from = fs.openSync(local, fs.OpenMode.READ_ONLY);
    const to = fs.openSync(uris[0], fs.OpenMode.WRITE_ONLY | fs.OpenMode.TRUNC);
    try {
      copyStream(from.fd, to.fd);
      out.picked = true;
    } finally {
      fs.closeSync(from);
      fs.closeSync(to);
    }
  }
  return out;
}

export class SeedImportSummary {
  name: string = '';
  bytes: number = 0;
  picked: boolean = false;
  rt: boolean = false;
}

// Returns the seed's rt_mode field (byte offset 36, little-endian uint32) after checking the TOTKSEED magic; -1 if the
// file is not a TOTK seed. The launcher routes non-RT and RT seeds to separate import files so their stats never mix.
function readSeedRtMode(path: string): number {
  const file = fs.openSync(path, fs.OpenMode.READ_ONLY);
  try {
    const buf = new ArrayBuffer(64);
    const n = fs.readSync(file.fd, buf);
    if (n < 64) return -1;
    const bytes = new Uint8Array(buf);
    const magic = 'TOTKSEED';
    for (let i = 0; i < 8; i++) {
      if (bytes[i] !== magic.charCodeAt(i)) return -1;
    }
    const dv = new DataView(buf);
    return dv.getUint32(36, true);
  } finally {
    fs.closeSync(file);
  }
}

// Lets the player pick a .tks seed shared in a QQ group / cloud drive. The seed header says whether it belongs to the
// non-RT or RT namespace (rt_mode); it is copied to files/cache/pipeline-seed-import[-rt].bin and merged on the next
// launch of that mode (portable keys only; the phone still compiles its own driver pipelines), never touching saves.
export async function importPipelineSeed(context: common.UIAbilityContext): Promise<SeedImportSummary> {
  const files = context.filesDir;
  const options = new picker.DocumentSelectOptions();
  options.maxSelectNumber = 1;
  options.fileSuffixFilters = ['.tks'];
  const uris = await new picker.DocumentViewPicker(context).select(options);
  const out = new SeedImportSummary();
  if (uris.length === 0) return out;
  let size = 0;
  try {
    size = fs.statSync(uris[0]).size;
  } catch (e) {
    throw new Error('无法读取所选种子文件的大小');
  }
  if (size <= 64) throw new Error('种子文件太小，不是有效的 .tks 种子');
  if (size > 24 * 1024 * 1024) throw new Error('种子文件过大（上限 24 MB）');
  const mode = readSeedRtMode(uris[0]);
  if (mode !== 0 && mode !== 1) throw new Error('不是有效的 TOTK 种子（文件头校验失败）');
  const rt = mode === 1;
  ensureDir(files + '/cache');
  const dst = files + '/cache/pipeline-seed-import' + (rt ? '-rt' : '') + '.bin';
  const from = fs.openSync(uris[0], fs.OpenMode.READ_ONLY);
  const to = fs.openSync(dst, fs.OpenMode.WRITE_ONLY | fs.OpenMode.CREATE | fs.OpenMode.TRUNC);
  try {
    copyStream(from.fd, to.fd);
  } finally {
    fs.closeSync(from);
    fs.closeSync(to);
  }
  const cut = uris[0].lastIndexOf('/');
  out.name = cut >= 0 ? uris[0].substring(cut + 1) : uris[0];
  out.bytes = size;
  out.picked = true;
  out.rt = rt;
  return out;
}

// ---- 3D LUT import (TOTK runtime reads files/lut.cube in exec.c post_process) ----
export class LutImportSummary {
  picked: boolean = false;
  name: string = '';
  bytes: number = 0;
}

export async function importLutFile(context: common.UIAbilityContext): Promise<LutImportSummary> {
  const files = context.filesDir;
  const options = new picker.DocumentSelectOptions();
  options.maxSelectNumber = 1;
  options.fileSuffixFilters = ['.cube'];
  const uris = await new picker.DocumentViewPicker(context).select(options);
  const out = new LutImportSummary();
  if (uris.length === 0) return out;
  let size = 0;
  try {
    size = fs.statSync(uris[0]).size;
  } catch (e) {
    throw new Error('无法读取所选 LUT 文件的大小');
  }
  if (size <= 64) throw new Error('LUT 文件太小，不是有效的 .cube 文件');
  if (size > 32 * 1024 * 1024) throw new Error('LUT 文件过大（上限 32 MB）');
  const dst = files + '/lut.cube';
  const from = fs.openSync(uris[0], fs.OpenMode.READ_ONLY);
  const to = fs.openSync(dst, fs.OpenMode.WRITE_ONLY | fs.OpenMode.CREATE | fs.OpenMode.TRUNC);
  try {
    copyStream(from.fd, to.fd);
  } finally {
    fs.closeSync(from);
    fs.closeSync(to);
  }
  const cut = uris[0].lastIndexOf('/');
  out.name = cut >= 0 ? uris[0].substring(cut + 1) : uris[0];
  out.bytes = size;
  out.picked = true;
  try {
    const mf = fs.openSync(files + '/lut.name', fs.OpenMode.WRITE_ONLY | fs.OpenMode.CREATE | fs.OpenMode.TRUNC);
    fs.writeSync(mf.fd, out.name);
    fs.closeSync(mf);
  } catch (e) {
    // (display name is optional)
  }
  return out;
}

export function lutStatusSummary(filesDir: string): string {
  const cube = filesDir + '/lut.cube';
  try {
    if (!fs.accessSync(cube)) return '尚未导入 LUT（默认关闭 3D LUT，不影响当前画面）';
    const st = fs.statSync(cube);
    let name = 'lut.cube';
    try {
      if (fs.accessSync(filesDir + '/lut.name')) {
        const n = fs.readTextSync(filesDir + '/lut.name');
        if (n.length > 0) name = n;
      }
    } catch (e) { /* ignore */ }
    return '已导入：' + name + '（' + Math.max(1, Math.round(st.size / 1024)) + ' KB；开启 3D LUT 并重启游戏页后生效）';
  } catch (e) {
    return '尚未导入 LUT';
  }
}