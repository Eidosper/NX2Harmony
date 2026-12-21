// Readers for the files TOTK's runtime writes next to totkrecompandroid.ini:
//  - files/android/soc-topology.txt (runtime/platform/openharmony.c, magic TOTKSOC1)
//  - files/android/load-test.txt    (totk_napi.cpp startLoadTest(), magic TOTKLT1)
//  - files/cache/pipeline-prewarm.bin (runtime pipeline prewarm cache, size only)
// Missing files report present=false.
import { fileIo as fs } from '@kit.CoreFileKit';

export class CpuLine {
  id: number = 0;
  capacity: number = 0;
  maxKhz: number = 0;
  minKhz: number = 0;
}

export class SocStats {
  present: boolean = false;
  kernel: string = '';
  cpuinfo: string[] = [];
  cpuCount: number = 0;
  bigCpus: string = 'none';
  fastestCpu: number = -1;
  renderCpu: number = -1;
  allCpus: string = 'none';
  mainAffinity: string = 'none';
  cpus: CpuLine[] = [];

  summary(): string {
    if (!this.present) return '尚未探测：启动一次游戏后写入 files/android/soc-topology.txt';
    const parts: string[] = [];
    const seen: Map<string, string[]> = new Map<string, string[]>();
    for (let i = 0; i < this.cpus.length; i++) {
      const c = this.cpus[i];
      const key = '容量 ' + c.capacity + (c.maxKhz > 0 ? ' · ' + (c.maxKhz / 1000000).toFixed(2) + ' GHz' : '');
      const list = seen.get(key) ?? [];
      list.push('cpu' + c.id);
      seen.set(key, list);
    }
    seen.forEach((cpus: string[], key: string) => { parts.push(key + '：' + cpus.join(', ')); });
    let out = 'CPU 核数：' + this.cpuCount + ' · 最快核 cpu' + this.fastestCpu + ' · 运行时渲染核 cpu' + this.renderCpu +
      '\n大核集合：' + this.bigCpus + ' · 当前主线程亲和：' + this.mainAffinity;
    if (parts.length > 0) out += '\n' + parts.join('\n');
    if (this.cpuinfo.length > 0) {
      // /proc/cpuinfo repeats implementer/architecture/part for every core: collapse the raw lines into one
      // compact SoC info line instead of dumping 50+ lines into the card.
      const seenVals: Map<string, string[]> = new Map<string, string[]>();
      const order: string[] = ['Hardware', 'CPU implementer', 'CPU architecture', 'CPU part'];
      for (let i = 0; i < this.cpuinfo.length; i++) {
        let raw = this.cpuinfo[i].trim();
        if (raw.startsWith('cpuinfo=')) raw = raw.substring(8).trim();
        const cut = raw.indexOf(':');
        if (cut <= 0) continue;
        const k = raw.substring(0, cut).trim();
        const v = raw.substring(cut + 1).trim();
        if (v.length === 0) continue;
        const vals = seenVals.get(k) ?? [];
        if (vals.indexOf(v) < 0) vals.push(v);
        seenVals.set(k, vals);
      }
      const info: string[] = [];
      for (let i = 0; i < order.length; i++) {
        const vals = seenVals.get(order[i]);
        if (vals !== undefined && vals.length > 0) info.push(order[i] + ' ' + vals.join('/'));
      }
      if (info.length > 0) out += '\nSoC 信息：' + info.join(' · ');
    }
    if (this.kernel.length > 0) out += '\n' + this.kernel;
    return out;
  }
}

function readText(path: string): string {
  try {
    if (!fs.accessSync(path)) return '';
    return fs.readTextSync(path);
  } catch (e) {
    return '';
  }
}

function readKvFile(path: string, expectedMagic: string): Map<string, string> | null {
  const text = readText(path);
  if (text.length === 0) return null;
  const lines = text.split('\n');
  if (lines.length === 0 || lines[0].trim() !== expectedMagic) return null;
  const kv: Map<string, string> = new Map<string, string>();
  for (let i = 1; i < lines.length; i++) {
    const line = lines[i].trim();
    const eq = line.indexOf('=');
    if (eq <= 0) continue;
    kv.set(line.substring(0, eq).trim(), line.substring(eq + 1).trim());
  }
  return kv;
}

export function loadSocStats(filesDir: string): SocStats {
  const out = new SocStats();
  const paths: string[] = [filesDir + '/android/soc-topology.txt', filesDir + '/cache/soc-topology.txt'];
  let text = '';
  for (let i = 0; i < paths.length && text.length === 0; i++) text = readText(paths[i]);
  if (text.length === 0) return out;
  const lines = text.split('\n');
  if (lines.length === 0 || lines[0].trim() !== 'TOTKSOC1') return out;
  out.present = true;
  for (let i = 1; i < lines.length; i++) {
    const line = lines[i].trim();
    if (line.length === 0) continue;
    if (line.startsWith('cpu')) {
      const sp = line.indexOf(' ');
      if (sp > 3) {
        const id = parseInt(line.substring(3, sp));
        if (!isNaN(id)) {
          const c = new CpuLine();
          c.id = id;
          const rest = line.substring(sp + 1).split(' ');
          for (let j = 0; j < rest.length; j++) {
            const eq = rest[j].indexOf('=');
            if (eq <= 0) continue;
            const k = rest[j].substring(0, eq);
            const v = parseInt(rest[j].substring(eq + 1)) || 0;
            if (k === 'capacity') c.capacity = v;
            else if (k === 'max_freq_khz') c.maxKhz = v;
            else if (k === 'min_freq_khz') c.minKhz = v;
          }
          out.cpus.push(c);
          continue;
        }
      }
    }
    const eq = line.indexOf('=');
    if (eq <= 0) continue;
    const k = line.substring(0, eq).trim();
    const v = line.substring(eq + 1).trim();
    if (k === 'kernel') out.kernel = v;
    else if (k === 'cpuinfo') out.cpuinfo.push(v);
    else if (k === 'cpu_count') out.cpuCount = parseInt(v) || 0;
    else if (k === 'big_cpus') out.bigCpus = v;
    else if (k === 'fastest_cpu') out.fastestCpu = parseInt(v);
    else if (k === 'render_cpu') out.renderCpu = parseInt(v);
    else if (k === 'all_cpus') out.allCpus = v;
    else if (k === 'main_affinity') out.mainAffinity = v;
  }
  if (isNaN(out.fastestCpu)) out.fastestCpu = -1;
  if (isNaN(out.renderCpu)) out.renderCpu = -1;
  if (out.cpuCount === 0) out.cpuCount = out.cpus.length;
  return out;
}

export class LoadTestStats {
  present: boolean = false;
  status: string = '';
  requestedSeconds: number = 0;
  sampledSeconds: number = 0;
  frames: number = 0;
  fpsAvg: number = 0;
  frametimeAvgMs: number = 0;
  frametimeP50Ms: number = 0;
  frametimeP95Ms: number = 0;
  frametimeP99Ms: number = 0;
  frametimeMinMs: number = 0;
  frametimeMaxMs: number = 0;
  low1Fps: number = 0;
  sceneConfig: string = '';
  outputConfig: string = '';
  frameRate: string = '';
  renderPin: string = '';
  gamePin: string = '';
  frameGen: string = '';
  hdr: string = '';
  timestamp: string = '';
}

export function loadLoadTestStats(filesDir: string): LoadTestStats {
  const out = new LoadTestStats();
  const kv = readKvFile(filesDir + '/android/load-test.txt', 'TOTKLT1');
  if (kv === null) return out;
  out.present = true;
  out.status = kv.get('status') ?? '';
  out.requestedSeconds = parseInt(kv.get('requested_seconds') ?? '0') || 0;
  out.sampledSeconds = parseFloat(kv.get('sampled_seconds') ?? '0') || 0;
  out.frames = parseInt(kv.get('frames') ?? '0') || 0;
  out.fpsAvg = parseFloat(kv.get('fps_avg') ?? '0') || 0;
  out.frametimeAvgMs = parseFloat(kv.get('frametime_avg_ms') ?? '0') || 0;
  out.frametimeP50Ms = parseFloat(kv.get('frametime_p50_ms') ?? '0') || 0;
  out.frametimeP95Ms = parseFloat(kv.get('frametime_p95_ms') ?? '0') || 0;
  out.frametimeP99Ms = parseFloat(kv.get('frametime_p99_ms') ?? '0') || 0;
  out.frametimeMinMs = parseFloat(kv.get('frametime_min_ms') ?? '0') || 0;
  out.frametimeMaxMs = parseFloat(kv.get('frametime_max_ms') ?? '0') || 0;
  out.low1Fps = parseFloat(kv.get('low1_fps') ?? '0') || 0;
  out.sceneConfig = kv.get('scene') ?? '';
  out.outputConfig = kv.get('output') ?? '';
  out.frameRate = kv.get('frame_rate') ?? '';
  out.renderPin = kv.get('render_pin') ?? '';
  out.gamePin = kv.get('game_pin') ?? '';
  out.frameGen = kv.get('frame_gen') ?? '';
  out.hdr = kv.get('hdr') ?? '';
  out.timestamp = kv.get('timestamp') ?? '';
  return out;
}

export class PipeStats {
  present: boolean = false;
  bytes: number = 0;
  path: string = '';
  updated: string = '';
  rt: boolean = false;

  summary(): string {
    const name = 'pipeline-prewarm' + (this.rt ? '-rt' : '') + '.bin';
    if (!this.present) {
      return '尚未生成管线预热缓存：开启「管线预热」' + (this.rt ? '（当前为光追命名空间）' : '') +
        '并正常游玩一次后写入 cache/' + name + '。';
    }
    const kb = Math.max(1, Math.round(this.bytes / 1024));
    return '已缓存：' + kb + ' KB（' + this.path + '，更新于 ' + this.updated + '）';
  }
}

export function loadPipeStats(filesDir: string, rt: boolean = false): PipeStats {
  const out = new PipeStats();
  out.rt = rt;
  const base = 'pipeline-prewarm' + (rt ? '-rt' : '') + '.bin';
  const rels: string[] = ['files/cache/' + base, 'files/android/cache/' + base, 'files/android/' + base];
  const paths: string[] = [filesDir + '/cache/' + base, filesDir + '/android/cache/' + base, filesDir + '/android/' + base];
  for (let i = 0; i < paths.length; i++) {
    try {
      if (!fs.accessSync(paths[i])) continue;
      const st = fs.statSync(paths[i]);
      out.present = true;
      out.bytes = st.size;
      out.path = rels[i];
      const d = new Date(st.mtime * 1000);
      const two = (n: number): string => n < 10 ? '0' + n : String(n);
      out.updated = d.getFullYear() + '-' + two(d.getMonth() + 1) + '-' + two(d.getDate()) + ' ' +
        two(d.getHours()) + ':' + two(d.getMinutes());
      return out;
    } catch (e) {
      // (try the next location)
    }
  }
  return out;
}