// Cheat file import for the in-game cheats panel: picks one .txt (Atmosphère cheat list) or .zip (containing one)
// through the system file picker and copies it to files/cheats/<build id>.txt, where runtime cheatvm.c looks for it.
// The zip is only unpacked in the app cache; links and oversized entries are refused, and nothing outside the app
// sandbox is written. No cheat list is bundled with the app: the player supplies their own file.
import { fileIo as fs, picker } from '@kit.CoreFileKit';
import { zlib } from '@kit.BasicServicesKit';
import { common } from '@kit.AbilityKit';

const MAX_CHEAT_BYTES: number = 2 * 1024 * 1024;
const MAX_ZIP_FILES: number = 200;

function ensureDir(dir: string): void {
  if (!fs.accessSync(dir)) fs.mkdirSync(dir, true);
}

function removeDir(dir: string): void {
  if (fs.accessSync(dir)) fs.rmdirSync(dir);
}

function copyStream(fromFd: number, toFd: number): void {
  const buf = new ArrayBuffer(256 * 1024);
  for (;;) {
    const n = fs.readSync(fromFd, buf);
    if (n <= 0) break;
    fs.writeSync(toFd, buf, { length: n });
  }
}

function walk(base: string): string[] {
  if (!fs.accessSync(base)) return [];
  return fs.listFileSync(base, { recursion: true }).map((p: string) => p.startsWith('/') ? p.substring(1) : p);
}

function junk(path: string): boolean {
  const name = path.substring(path.lastIndexOf('/') + 1);
  return path.startsWith('__MACOSX/') || path.includes('/__MACOSX/') || name === '.DS_Store' || name === 'Thumbs.db' ||
    name === 'desktop.ini' || name.startsWith('._');
}

export class CheatsStore {
  private filesDir: string;
  private cacheDir: string;
  private buildId: string;

  constructor(filesDir: string, cacheDir: string, buildId: string) {
    this.filesDir = filesDir;
    this.cacheDir = cacheDir;
    this.buildId = buildId.toLowerCase();
  }

  folder(): string { return this.filesDir + '/cheats'; }
  targetPath(): string { return this.folder() + '/' + this.buildId + '.txt'; }

  private checkSize(path: string, label: string): void {
    const size = fs.statSync(path).size;
    if (size <= 0) throw new Error(label + '是空文件');
    if (size > MAX_CHEAT_BYTES) throw new Error(label + '超过 2 MB，不是正常的金手指文本');
  }

  // Returns the copied target path, or '' when the picker was cancelled. Throws Error with a user-facing message.
  async pickAndImport(context: common.UIAbilityContext): Promise<string> {
    if (!/^[0-9a-f]{16}$/.test(this.buildId)) throw new Error('无法确定游戏版本号（build id）');
    const options = new picker.DocumentSelectOptions();
    options.maxSelectNumber = 1;
    options.fileSuffixFilters = ['.txt', '.zip'];
    const uris = await new picker.DocumentViewPicker(context).select(options);
    if (uris.length === 0) return '';

    const work = this.cacheDir + '/cheats-import';
    removeDir(work);
    ensureDir(work);
    try {
      const picked = uris[0];
      const lower = picked.toLowerCase();
      const isZip = lower.endsWith('.zip');
      let source = '';
      if (isZip) {
        const zip = work + '/in.zip';
        const from = fs.openSync(picked, fs.OpenMode.READ_ONLY);
        const to = fs.openSync(zip, fs.OpenMode.READ_WRITE | fs.OpenMode.CREATE | fs.OpenMode.TRUNC);
        try { copyStream(from.fd, to.fd); } finally { fs.closeSync(from); fs.closeSync(to); }
        const unpacked = work + '/unpacked';
        ensureDir(unpacked);
        await zlib.decompressFile(zip, unpacked);
        const all = walk(unpacked).filter((p: string) => !junk(p));
        if (all.length > MAX_ZIP_FILES) throw new Error('压缩包里的文件太多，不像金手指包');
        const txts: string[] = [];
        const want = this.buildId + '.txt';
        for (const p of all) {
          if (fs.lstatSync(unpacked + '/' + p).isSymbolicLink()) throw new Error('压缩包里有链接文件：' + p);
          const name = p.substring(p.lastIndexOf('/') + 1).toLowerCase();
          if (name.endsWith('.txt')) txts.push(p);
          if (name === want) source = unpacked + '/' + p;
        }
        if (source.length === 0) {
          if (txts.length === 1) source = unpacked + '/' + txts[0];
          else if (txts.length === 0) throw new Error('压缩包里没有 .txt 金手指文件');
          else throw new Error('压缩包里没有 ' + want + '，且有 ' + txts.length + ' 个 .txt 文件，无法确定用哪个');
        }
        this.checkSize(source, '金手指文件');
      } else {
        const txt = work + '/in.txt';
        const from = fs.openSync(picked, fs.OpenMode.READ_ONLY);
        const to = fs.openSync(txt, fs.OpenMode.READ_WRITE | fs.OpenMode.CREATE | fs.OpenMode.TRUNC);
        try { copyStream(from.fd, to.fd); } finally { fs.closeSync(from); fs.closeSync(to); }
        this.checkSize(txt, '金手指文件');
        source = txt;
      }
      ensureDir(this.folder());
      const target = this.targetPath();
      if (fs.accessSync(target)) fs.unlinkSync(target);
      fs.copyFileSync(source, target);
      return target;
    } finally {
      removeDir(work);
    }
  }
}