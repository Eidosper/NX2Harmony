// Reads files/android/xeg-caps.txt (or cache/xeg-caps.txt) written by TOTK's diagnostic XEngine probe
// (overlay/runtime/ohos_xeg.c, magic TOTKXEG1). Used by the settings page to gate unsupported options and to
// show what this phone advertises (XEngine upscaling, HMS frame generation, Vulkan ray tracing, OpenGTX).
import { fileIo as fs } from '@kit.CoreFileKit';

export class XegStats {
  present: boolean = false;
  libOk: boolean = false;
  symOk: boolean = false;
  xegCount: number = 0;
  xegExtensions: string = '';
  spatialUpscale: boolean = false;
  neuralUpscale: boolean = false;
  temporalUpscale: boolean = false;
  adaptiveVrs: boolean = false;
  rtReflection: boolean = false;
  rtShadowAo: boolean = false;
  rtgi: boolean = false;
  hpsRadixSort: boolean = false;
  vkRayQuery: boolean = false;
  vkAccelerationStructure: boolean = false;
  vkRayTracingPipeline: boolean = false;
  vkExtSuperResolution: boolean = false;
  featRayQuery: number = -1;
  featAccelerationStructure: number = -1;
  featRayTracingPipeline: number = -1;
  fgLibOk: boolean = false;
  fgSymOk: boolean = false;
  fgSymbols: number = 0;
  fgGpuInterp: number = -1;
  fgGpuExtrap: number = -1;
  fgAiInterp: number = -1;
  fgVkSupported: boolean = false;
  xegSpatialSupported: boolean = false;
  xegNeuralSupported: boolean = false;
  hwRtVk: boolean = false;
  rtSupported: boolean = false;
  rtEffective: boolean = false;
  rtRequested: boolean = false;
  rtStatus: string = 'placeholder';
  opengtxLibOk: boolean = false;
  opengtxSymOk: boolean = false;
  opengtxSymbols: number = 0;
  opengtxSupported: boolean = false;
  updated: number = 0;
}

export function xegSpatialReady(x: XegStats): boolean {
  return x.present && (x.xegSpatialSupported || x.spatialUpscale);
}

export function xegNeuralReady(x: XegStats): boolean {
  return x.present && (x.xegNeuralSupported || x.neuralUpscale);
}

export function xegFrameGenReady(x: XegStats): boolean {
  return x.present && x.fgVkSupported;
}

export function xegRayTracingReady(x: XegStats): boolean {
  return x.present && x.rtSupported;
}

function flag(v: string): boolean {
  return v === '1' || v === 'true' || v === 'ok';
}

function readCaps(filesDir: string): string {
  const paths: string[] = [filesDir + '/android/xeg-caps.txt', filesDir + '/cache/xeg-caps.txt'];
  for (let i = 0; i < paths.length; i++) {
    try {
      if (fs.accessSync(paths[i])) return fs.readTextSync(paths[i]);
    } catch (e) {
      // (try the next location)
    }
  }
  return '';
}

export function loadXegStats(filesDir: string): XegStats {
  const out = new XegStats();
  try {
    const text = readCaps(filesDir);
    if (text.length === 0) return out;
    const kv: Map<string, string> = new Map<string, string>();
    const lines = text.split('\n');
    for (let i = 0; i < lines.length; i++) {
      const line = lines[i].trim();
      const eq = line.indexOf('=');
      if (eq <= 0) continue;
      kv.set(line.substring(0, eq).trim(), line.substring(eq + 1).trim());
    }
    if (kv.get('magic') !== 'TOTKXEG1') return out;
    out.present = true;
    out.libOk = kv.get('lib') === 'ok';
    out.symOk = kv.get('symbol') === 'ok';
    out.xegCount = parseInt(kv.get('xeg_count') ?? '0') || 0;
    out.xegExtensions = kv.get('xeg_extensions') ?? '';
    out.spatialUpscale = flag(kv.get('xeg_spatial_upscale') ?? '0');
    out.neuralUpscale = flag(kv.get('xeg_neural_upscale') ?? '0');
    out.temporalUpscale = flag(kv.get('xeg_temporal_upscale') ?? '0');
    out.adaptiveVrs = flag(kv.get('xeg_adaptive_vrs') ?? '0');
    out.rtReflection = flag(kv.get('xeg_rt_reflection') ?? '0');
    out.rtShadowAo = flag(kv.get('xeg_rt_shadow_ao') ?? '0');
    out.rtgi = flag(kv.get('xeg_rtgi') ?? '0');
    out.hpsRadixSort = flag(kv.get('xeg_hps_radix_sort') ?? '0');
    out.vkRayQuery = flag(kv.get('vk_ray_query') ?? '0');
    out.vkAccelerationStructure = flag(kv.get('vk_acceleration_structure') ?? '0');
    out.vkRayTracingPipeline = flag(kv.get('vk_ray_tracing_pipeline') ?? '0');
    out.vkExtSuperResolution = flag(kv.get('vk_ext_super_resolution') ?? '0');
    out.featRayQuery = parseInt(kv.get('feat_ray_query') ?? '-1');
    out.featAccelerationStructure = parseInt(kv.get('feat_acceleration_structure') ?? '-1');
    out.featRayTracingPipeline = parseInt(kv.get('feat_ray_tracing_pipeline') ?? '-1');
    out.fgLibOk = kv.get('fg_lib') === 'ok';
    out.fgSymOk = kv.get('fg_symbol') === 'ok';
    out.fgSymbols = parseInt(kv.get('fg_symbols') ?? '0') || 0;
    out.fgGpuInterp = parseInt(kv.get('fg_supported_gpu_interp') ?? '-1');
    out.fgGpuExtrap = parseInt(kv.get('fg_supported_gpu_extrap') ?? '-1');
    out.fgAiInterp = parseInt(kv.get('fg_supported_ai_interp') ?? '-1');
    out.fgVkSupported = flag(kv.get('fg_supported_any') ?? '0');
    out.xegSpatialSupported = flag(kv.get('xeg_spatial_supported') ?? '0');
    out.xegNeuralSupported = flag(kv.get('xeg_neural_supported') ?? '0');
    out.hwRtVk = flag(kv.get('hw_rt_vk') ?? '0');
    out.rtSupported = flag(kv.get('rt_hw_ready') ?? '0');
    out.rtRequested = flag(kv.get('raytracing_requested') ?? '0');
    out.rtEffective = false;   // TOTK ray tracing is a placeholder path (no rendered effect yet)
    out.rtStatus = kv.get('rt_path') ?? 'placeholder';
    out.opengtxLibOk = kv.get('opengtx_lib') === 'ok';
    out.opengtxSymOk = kv.get('opengtx_symbol') === 'ok';
    out.opengtxSymbols = parseInt(kv.get('opengtx_symbols') ?? '0') || 0;
    out.opengtxSupported = flag(kv.get('opengtx_supported') ?? '0');
    out.updated = parseInt(kv.get('updated') ?? '0') || 0;
    if (isNaN(out.featRayQuery)) out.featRayQuery = -1;
    if (isNaN(out.featAccelerationStructure)) out.featAccelerationStructure = -1;
    if (isNaN(out.featRayTracingPipeline)) out.featRayTracingPipeline = -1;
    if (isNaN(out.fgGpuInterp)) out.fgGpuInterp = -1;
    if (isNaN(out.fgGpuExtrap)) out.fgGpuExtrap = -1;
    if (isNaN(out.fgAiInterp)) out.fgAiInterp = -1;
  } catch (e) {
    // (keep defaults: not probed yet)
  }
  return out;
}