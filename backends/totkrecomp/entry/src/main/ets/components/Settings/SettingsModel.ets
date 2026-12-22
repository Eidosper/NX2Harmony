// Game settings for the TOTKDroid / totkrecomp OHOS runtime (libtotkrecomp.so + libmain.so), aligned with the
// BOTWRecomp OHOS settings page where the TOTK runtime supports the same controls.
// Stored as files/android/settings.json and written out to:
//  - files/android/totkrecompandroid.ini : read directly by the runtime (LARECOMP_SETTINGS), frame rate, resolution,
//    upscaler, shadows, scaling_filter, shader_int32, volume, stick_deadzone, output lines, aspect, language, rumble,
//    motion, HDR tuning, LUT, frame generation, log_file...
//  - files/android/env.txt : OHOS pad bridge + movie decoder (LARECOMP_MOVIE_DECODER) + diagnostics.
// Runtime options are read once at boot: the in-game panel saves and restarts for those, while ArkTS-only controls
// (pad size / layout / look mode / overlay) and HDR tuning (ohos_hdr polls the ini mtime) apply without a restart.
import { fileIo as fs } from '@kit.CoreFileKit';
import { loadXegStats, xegSpatialReady, xegNeuralReady, xegFrameGenReady, xegRayTracingReady } from '../../diagnostics/XegStats';

let gCapClampNotice = '';
export function capabilityClampNotice(): string { return gCapClampNotice; }

let gDisplayHdrMask = 0;
let gDisplayHdrNits = 0;
let gDisplayHdrKnown = false;

// Filled by common/Device.ets from display.getDefaultDisplaySync().hdrFormats / getBrightnessInfo().
export function setDisplayHdrInfo(mask: number, nits: number, known: boolean = true): void {
  gDisplayHdrMask = mask;
  gDisplayHdrNits = nits;
  gDisplayHdrKnown = known;
}
export function displayHdrMask(): number { return gDisplayHdrMask; }
export function displayHdrPeakNits(): number { return gDisplayHdrNits; }
export function displayHdrKnown(): boolean { return gDisplayHdrKnown; }

export class Choice {
  value: string;
  label: string;
  constructor(value: string, label: string) { this.value = value; this.label = label; }
}

export const V_ALL = 0;    // every game version
export const V_143 = 1;    // 1.4.3 only (the runtime's camera / renderer patches for that version)
export const V_WIDE = 2;   // a version with the wide camera patch: TOTK 1.4.3 and Pokémon Legends: Z-A 2.0.2

export class SettingOption {
  key: string;
  group: string;
  title: string;
  fallback: string;
  choices: Choice[];
  note: string;
  versions: number;
  numeric: boolean = false;
  min: number = 0;
  max: number = 1;
  sliderMax: number = 1;
  unit: string = '';
  constructor(key: string, group: string, title: string, fallback: string, choices: Choice[], note: string = '',
    versions: number = V_ALL) {
    this.key = key; this.group = group; this.title = title; this.fallback = fallback; this.choices = choices;
    this.note = note; this.versions = versions;
  }
  shownFor(gameVersion: string): boolean {
    if (this.versions === V_WIDE) return gameVersion === '1.4.3' || gameVersion === '2.0.2';
    return this.versions === V_ALL || gameVersion === '1.4.3';
  }
}

export class NumberOption extends SettingOption {
  constructor(key: string, group: string, title: string, fallback: string, min: number, max: number, note: string = '',
    versions: number = V_ALL, sliderMax: number = 0, unit: string = '') {
    super(key, group, title, fallback, [], note, versions);
    this.numeric = true;
    this.min = min;
    this.max = max;
    this.sliderMax = sliderMax > 0 ? Math.min(sliderMax, max) : max;
    this.unit = unit;
  }
}

export function numberValue(o: SettingOption, text: string): string {
  const n = Number(text);
  const v = isNaN(n) || text.trim().length === 0 ? Number(o.fallback) : n;
  return Math.min(o.max, Math.max(o.min, v)).toFixed(2);
}

export const GROUPS: string[] = ['性能', '渲染', '画质', '画面', '操作', '诊断'];

// Whether the settings page shows option o with these values: its game version (shownFor).
export function optionShown(o: SettingOption, _s: TotkSettings, gameVersion: string): boolean {
  return o.shownFor(gameVersion);
}

export const OPTIONS: SettingOption[] = [
  // 性能
  new SettingOption('fps_cap', '性能', '帧率上限', '30',
    [new Choice('auto', '自动 30/60'), new Choice('30', '30'), new Choice('60', '60'),
      new Choice('40', '40/45 折中'), new Choice('unlocked', '解锁（最高 120）')],
    '自动：运行时按性能在 30/60 间调整；40/45 由屏幕刷新率决定（120Hz→40，90Hz→45，60Hz→30）；解锁：最快到屏幕上限（最高 120）；动态分辨率在解锁模式下以 60 帧为保底目标，不会为了冲 120 一路降分辨率'),
  new SettingOption('render_res', '性能', '渲染分辨率', 'game',
    [new Choice('game', '1x 游戏'), new Choice('dynamic', '动态分辨率'), new Choice('75%', '75%'),
      new Choice('50%', '50%'), new Choice('25%', '25%'), new Choice('2x', '2x 超采样')],
    '场景渲染分辨率，界面不受影响：动态在掉帧时自动降档、有富余再升回；2x 为超采样，最吃 GPU', V_143),
  new SettingOption('console_mode', '性能', '主机模式', 'handheld',
    [new Choice('handheld', '掌机'), new Choice('docked', '底座')],
    '掌机：1280×720 性能档；底座：1600×900，更清晰也更吃性能（由 NAPI 转为 LARECOMP_HANDHELD）'),
  new SettingOption('native_code', '性能', '原生代码执行（实验）', '1',
    [new Choice('0', '关（静态重编，稳定）'), new Choice('1', '开（原生 ARM64，高性能）')],
    '直接运行游戏原生 ARM64 代码，CPU 开销远低于静态重编，是 120Hz 的关键路径；现已设为默认开启，改动后重启游戏页生效；若遇兼容性异常可切回静态重编', V_143),
  new SettingOption('async_render', '性能', '异步渲染线程（实验）', '1',
    [new Choice('1', '开（vk-render 线程）'), new Choice('0', '关（游戏线程同步转译）')],
    '把 NVN→Vulkan 命令转译和提交放到独立 vk-render 线程（上游异步路径 + sync lag）；默认开，若卡死/花屏可先关它对照', V_143),
  new SettingOption('tiler_opts', '性能', '马良瓦片 GPU 优化', '1',
    [new Choice('1', '开（推荐）'), new Choice('0', '关（上游默认）')],
    '把上游给 Mali 用的瓦片 GPU 默认项（省深度/颜色写回、跳过无效 FS、GPU 时间动态分辨率等）套到 Maleoon 955；画风异常时关', V_143),
  new SettingOption('render_pin', '性能', '渲染线程绑大核', '1',
    [new Choice('1', '开（自动选最高容量核）'), new Choice('0', '关')],
    '把 vk-render 绑到 cpu_capacity 最高的核心并尝试 nice -20；调度异常/发热异常时可关', V_143),
  new SettingOption('game_pin', '性能', '游戏线程绑大核', '1',
    [new Choice('1', '开（主线程/工作线程绑大核簇）'), new Choice('0', '关（全核调度）')],
    '把游戏主线程和 job 工作线程绑到 capacity≥60% 的大核簇（避开 vk-render 独占的最快核）并尝试 nice -10，避免迁移到小核低频；若调度异常或发热不均可关', V_143),
  new SettingOption('kspin_us', '性能', '等待自旋（实验）', '0',
    [new Choice('0', '关（默认，直接休眠）'), new Choice('200', '200 μs（上游推荐）'), new Choice('400', '400 μs（更激进）')],
    '内核等待前先忙等一小段再休眠（LARECOMP_KSPIN_US）：上游 TOTK 在 Android 实测 200 μs +1.1%、400 μs +4.3% 帧率，缩短跨线程唤醒延迟；默认关，改后重启游戏页生效', V_143),
  new SettingOption('pass_split', '性能', '长 pass 分段提交（实验）', 'auto',
    [new Choice('auto', '自动（默认，译码 3 ms 处分段）'), new Choice('off', '关（整条 pass 一次提交）')],
    '异步渲染时，一条很长的 pass 翻译超过约 3 ms 就先结束并提交，让 GPU 提前开工；瓦片 GPU 上可能带来 store/reload 开销。设为关则不中途拆 pass（LARECOMP_VK_SPLIT_US=0），作为 A/B 开关，重启游戏页生效', V_143),
  new SettingOption('chunk_submit', '性能', '分块提交（实验）', 'auto',
    [new Choice('auto', '自动（默认，约 2 ms 提交一次）'), new Choice('off', '关（整帧译完再提交）')],
    '异步渲染时按 pass 边界约每 2 ms 提交一次，让 GPU 与翻译重叠（LARECOMP_VK_CHUNK_US=0 关闭）；若低帧/卡顿或想测整帧提交对照可关，重启游戏页生效', V_143),
  new SettingOption('opengtx', '性能', 'OpenGTX 场景加速（实验）', '0',
    [new Choice('0', '关（默认）'), new Choice('1', '开（系统调度提示，需重启游戏页）')],
    '通过 libopengtx.so 把目标帧率（跟随帧率上限）/分辨率/包名和主线程、渲染线程 ID 告诉系统，供 LTPO 与频率调度参考；默认关，设备/库不支持或调用失败只记日志不影响游戏。开启后日志出现 [opengtx] SetConfiguration r=0 / Activate r=0；异常可关', V_143),
  new SettingOption('heap_file', '性能', '游戏内存零拷贝（实验）', '0',
    [new Choice('0', '关（CPU 拷贝，安全）'), new Choice('1', '开（共享文件导出映射到原地址）')],
    '把 2GB 游戏堆导出为 GPU 可用的共享文件并 mmap 到原地址，省掉纹理/顶点/常量的每帧 CPU 拷贝；若驱动不支持会记录原因并自动回退拷贝。开启后日志会显示 [vk] guest heap ... is GPU memory；异常/花屏可关', V_143),
  new SettingOption('ubo_direct', '性能', '常量缓冲原地绑定（实验）', '0',
    [new Choice('0', '关（安全）'), new Choice('1', '开（需先开零拷贝堆）')],
    '配合“游戏内存零拷贝”：把放在游戏堆里的常量缓冲直接绑定给 GPU，不再每帧复制数千次（上游 BOTW 实测约省 3ms/60fps 帧）；依赖 heap_file=1，未生效或画面异常可关', V_143),
  new SettingOption('feedback_inplace', '性能', '反馈回路原地读取', 'auto',
    [new Choice('auto', '自动（推荐，Maleoon 自动原地读取）'), new Choice('1', '强制开（原地读取）'),
      new Choice('off', '强制关（整图拷贝，安全）')],
    '读写同一张纹理的绘制直接读原纹理而不做整图拷贝。自动：Maleoon 955 与上游 Mali 一样自动启用（上游 Mali-G720 神祠 p10 从 3→10.6fps）；强制关回退整图拷贝。若遇花屏或帧率反降可切到“强制关”，重启游戏页生效', V_143),
  new SettingOption('frame_gen', '性能', '帧生成（实验，Huawei FrameGeneration）', '0',
    [new Choice('0', '关（默认）'), new Choice('1', '开（1 帧插帧，需 libframegeneration.so）')],
    '对照 BOTW 移植：调 HMS_FG_*_VK 在目标帧之间插 1 帧；当前为初版，深度用占位图、视角矩阵取自场景 UBO；缺库/缺符号/驱动不支持时自动回退并记 [ohos-fg] 日志；默认关，重启游戏页生效', V_143),
  new SettingOption('raytracing', '性能', '光线追踪（占位）', '0',
    [new Choice('0', '关（默认）'), new Choice('1', '记录请求（不做光追渲染）')],
    '对照 BOTW 的光追占位：只记录开关并写 xeg-caps.txt 的 raytracing_requested/rt_hw_ready，不改变画面；用于确认硬件 RT 能力与后续接线', V_143),
  new SettingOption('pipe_prewarm', '性能', '管线预热', '0',
    [new Choice('0', '关（默认）'), new Choice('1', '开（读盘时预建已录制管线）')],
    '采集游玩中用到的图形管线，并在加载阶段按清单预建（哈希桶索引）；同时写出可移植种子（.tks）供诊断页导出/导入。会增加加载时间与内存，默认关；需要重启游戏页生效', V_143),
  new SettingOption('pipe_prewarm_max', '性能', '预热管线上限', '18432',
    [new Choice('1536', '1536 条（约 1.1 MB）'), new Choice('6144', '6144 条（约 4.5 MB）'),
      new Choice('12288', '12288 条（约 9 MB）'), new Choice('18432', '18432 条（约 13.5 MB，默认）')],
    '已录制/导入的管线清单容量（每条约 0.7 KB）；越大收集越全、加载预建越久。哈希桶按 65536 槽预分配，改后需重启游戏页生效', V_143),

  // 渲染（TOTK 1.4.3 的渲染精简 + BOTW 对齐的缩放滤镜/整数着色）
  new SettingOption('far_clamp', '渲染', '远景距离', 'game',
    [new Choice('game', '游戏'), new Choice('12000', '12 km'), new Choice('8000', '8 km'), new Choice('5000', '5 km')],
    '限制渲染远平面：远处物体少画，录制更轻；地平线附近会提前消失', V_143),
  new SettingOption('shadow_cascades', '渲染', '阴影级数', 'game',
    [new Choice('game', '游戏'), new Choice('3', '3'), new Choice('2', '2'), new Choice('1', '1')],
    '方向光阴影的级联数：每少一级少一遍投影绘制；远处阴影会变少', V_143),
  new SettingOption('point_shadows', '渲染', '点光源阴影', 'game',
    [new Choice('game', '游戏'), new Choice('4', '4'), new Choice('2', '2'), new Choice('1', '1')],
    '同时投影的点光源数上限：每个是一组单独的投影绘制', V_143),
  new SettingOption('shadows', '渲染', '阴影分辨率', 'high',
    [new Choice('high', '高（游戏原样）'), new Choice('medium', '中（288）'), new Choice('low', '低（256）'),
      new Choice('off', '关（无阴影）')],
    '方向光阴影贴图大小：省 GPU，阴影更软更糙；关：不绘制阴影，最省', V_143),
  new SettingOption('scale_filter', '渲染', '画面缩放滤镜', 'bilinear',
    [new Choice('bilinear', '双线性'), new Choice('bicubic', '双三次'), new Choice('fsr1', 'FSR1'),
      new Choice('nearest', '最近邻')],
    '最终画面放大到屏幕时使用的采样滤镜（运行时 settings.c 的 scaling_filter）；最近邻最省但锯齿明显，双三次/FSR1 更锐', V_143),
  new SettingOption('shader_int32', '渲染', '整数着色优化', '0',
    [new Choice('0', '关（默认）'), new Choice('1', '开（32 位整数优化）')],
    '着色器 32 位整数地址计算路径（runtime settings.c 的 shader_int32）；可降低部分着色器整数开销，遇花屏或着色异常请关闭', V_143),

  // 画质
  new SettingOption('upscaler', '画质', '超分辨率', 'sgsr1',
    [new Choice('bilinear', '关（双线性）'), new Choice('sgsr1', 'SGSR1'), new Choice('fsr1', 'FSR1'),
      new Choice('harmony', '鸿蒙空域超分（XEngine）'), new Choice('harmony_neural', '鸿蒙空域 AI 超分（XEngine，实验）')],
    '把渲染画面放大到输出分辨率：SGSR1 单遍开销小，FSR1 细节更锐，鸿蒙空域超分走 XEngine Kit（在场景合成时放大 3D 场景，官方建议 1.2–1.5x），鸿蒙空域 AI 超分走 XEngine 神经超分（需 XEG_neural_upscale，API 26）；设备不支持或创建失败时自动回退 SGSR1'),
  new SettingOption('sharpness', '画质', '超分锐化', '20',
    [new Choice('0', '0（关）'), new Choice('20', '20（默认）'), new Choice('40', '40'), new Choice('60', '60'),
      new Choice('80', '80'), new Choice('100', '100（最强）')],
    '超分后的锐化强度（0–100 映射 0.0–1.0）：FSR1 RCAS 与鸿蒙空域超分有效，SGSR1/双线性不受影响'),
  new SettingOption('aa', '画质', '抗锯齿', 'fxaa',
    [new Choice('fxaa', '游戏 FXAA'), new Choice('smaa', 'SMAA'), new Choice('off', '关')],
    '游戏 FXAA（game_fxaa=1）；SMAA 代替游戏的 FXAA，边缘更干净；关：最省，闪烁更明显'),

  // 画面（输出/过场解码/HDR/3D LUT）
  new SettingOption('aspect', '画面', '画面比例', 'fill',
    [new Choice('fill', '扩大视野（全面屏）'), new Choice('16:9', '原始 16:9（左右黑边）')],
    '扩大视野：不拉伸、不裁切，相机视野加宽到屏幕比例并铺满屏幕；16:9：保持原比例加左右黑边', V_WIDE),
  new SettingOption('output_res', '画面', '输出分辨率', 'auto',
    [new Choice('auto', '自动（≤1080p）'), new Choice('screen', '屏幕原生'), new Choice('1440', '2K（2560×1440）'),
      new Choice('2160', '4K（3840×2160，仅画质预览）'), new Choice('1080', '1080p（1920×1080）'),
      new Choice('900', '900p（1600×900）'), new Choice('720', '720p（1280×720）'), new Choice('540', '540p（960×540）')],
    '最终上屏图像的宽度（行数）：2K/4K 会先在更高分辨率合成再缩到屏幕，画面更锐但更吃 GPU；开超分时由超分放大；4K 输出需先开启顶栏「画质预览」'),
  new SettingOption('output_scaling', '画面', '上屏缩放', 'display',
    [new Choice('display', '显示合成器（推荐，省 GPU）'), new Choice('gpu', 'GPU 缩放（旧路径）')],
    'display：按输出分辨率缩小交换链，由系统合成器放大到屏幕，跳过屏幕物理分辨率上的最后 GPU 缩放与 HDR 合成；10:7 屏 1080p 输出换链约 1920×1346、720p 约 1280×898。仅在输出分辨率低于屏幕原生时生效；切换后重启游戏页生效', V_143),
  new SettingOption('movie_decoder', '画面', '过场视频解码', 'auto',
    [new Choice('auto', '系统解码器（硬件优先）'), new Choice('libvpx', '内置 libvpx 软件解码')],
    '过场 WebM（VP9）默认优先用 HarmonyOS AVCodec 硬件解码，初始化失败自动回退内置 libvpx；若硬解花屏/无声可强制内置 libvpx 对照。写入 env.txt 的 LARECOMP_MOVIE_DECODER，下次启动游戏生效', V_143),
  new SettingOption('cutscenes_60', '画面', '过场 60 帧', 'off',
    [new Choice('off', '关（实时过场保持 30 帧）'), new Choice('on', '开（实时过场跟随当前帧率）')],
    '解除实时渲染过场/事件的 30 帧限制并最高封顶到 60 帧（世界帧率设为解锁 120 或 40/45 时，过场仍按 60 帧运行，不再随实际帧率加快/慢放；帧率上限为 30 时保持 30 帧）。预渲染 WebM 过场仍保持 30 fps，避免画面跑在声音前面。写入 env.txt 的 LARECOMP_CUTSCENE_FPS30（开=0，关=1），下次启动游戏生效', V_143),
  new SettingOption('hdr', '画面', 'HDR 输出（实验）', 'off',
    [new Choice('off', '关（SDR，默认）'), new Choice('hdr10', 'HDR10（BT.2020 + PQ）'), new Choice('vivid', 'HDR Vivid（不支持自动降 HDR10）')],
    '10-bit 交换链 + BT.2020/PQ 终屏转换 + 静态元数据；Vivid 优先用鸿蒙原生 Vivid 元数据，屏幕/驱动不支持时自动回退 SDR 并记 [hdr] 日志。切换 HDR 模式需重开游戏页；亮度曲线/参考白/峰值可在「HDR 亮度调校」中设置并热应用', V_143),
  new NumberOption('hdr_white', '画面', 'HDR 参考白亮度', '203', 100, 600,
    'SDR 白点映射到 HDR 的参考白亮度（100–600 nit，默认 203 nit / BT.2408）：数值越高整体越亮；HDR 关闭时无效。可在画面页底部「HDR 亮度调校」中直观调节，应用后由运行时约 0.5 秒内热应用', V_143, 600, ' nit'),
  new NumberOption('hdr_peak', '画面', 'HDR 峰值亮度', '1000', 100, 10000,
    '面板峰值/静态元数据 MaxCLL（100–10000 nit）；8000 nit 为手机 10% 窗口高亮峰值档位。实际高光受“参考白 × 高光扩展”约束；可在「HDR 亮度调校」中选 8000 预设或按屏幕检测值设置，应用后热重发静态元数据', V_143, 10000, ' nit'),
  new SettingOption('lut', '画面', '3D LUT（实验）', '0',
    [new Choice('0', '关（默认）'), new Choice('1', '开（应用 lut.cube）')],
    '把导入的 .cube 3D LUT 在最终后处理里叠到画面上（强度见下一项）；未导入 lut.cube 时保持直通并记 [lut] 日志；开启/关闭后重启游戏页生效', V_143),
  new NumberOption('lut_strength', '画面', '3D LUT 强度', '100', 0, 100,
    '3D LUT 与原始画面的混合比例（0–100%）；仅在 3D LUT 开启且已导入 .cube 时有效；修改后需重启游戏页生效', V_143, 100, '%'),

  // 操作
  new SettingOption('touch_controls', '操作', '触屏按键', 'auto',
    [new Choice('auto', '连手柄时隐藏'), new Choice('always', '一直显示')], '蓝牙或有线手柄连上后自动隐藏屏幕按键，断开后恢复'),
  new SettingOption('touch_layout', '操作', '触屏按键布局', 'custom',
    [new Choice('custom', '游戏定制'), new Choice('standard', '标准手柄')],
    '游戏定制：按这个游戏的动作标好的按键；标准手柄：Switch 原样的 A B X Y、十字键、肩键和 + −（游戏菜单里也能切换）'),
  new SettingOption('pad_layout', '操作', '虚拟手柄布局', 'auto',
    [new Choice('auto', '按屏幕自适应（默认位置）'), new Choice('custom', '自定义位置（游戏内拖动）')],
    '自定义位置：在游戏菜单点「按键位置」进入拖动编辑，逐键拖动虚拟按键并点「完成」保存；修改即时生效'),
  new SettingOption('pad_size', '操作', '虚拟按键大小', '100',
    [new Choice('80', '80%'), new Choice('90', '90%'), new Choice('100', '100%'), new Choice('110', '110%'),
      new Choice('120', '120%'), new Choice('130', '130%')],
    '按比例缩放屏幕虚拟手柄的圆形按键、方向键与左右摇杆（默认 100%）；修改后点“应用（无需重启）”立即生效'),
  new SettingOption('look_mode', '操作', '视角操作', 'swipe',
    [new Choice('swipe', '划屏视角'), new Choice('dualstick', '双摇杆（右摇杆视角）')],
    '划屏视角：右侧空白区域拖动跟随手指；双摇杆：屏幕右下出现视角摇杆；修改即时生效'),
  new SettingOption('face_buttons', '操作', '手柄按键布局', 'label',
    [new Choice('label', '按标签（任天堂）'), new Choice('position', '按位置（Xbox）')],
    '按标签：手柄上印着 A 的键就是游戏里的 A；按位置：最下面的键是 B、右边是 A，适合 Xbox 布局的手柄'),
  new SettingOption('rumble', '操作', '震动', 'mid',
    [new Choice('off', '关'), new Choice('low', '弱'), new Choice('mid', '中'), new Choice('high', '强')],
    '游戏震动强度（运行时 rumble 0–300%；手机振动器桥接待后续接入，手柄马达暂不支持）'),
  new SettingOption('gyro', '操作', '体感瞄准', 'off',
    [new Choice('off', '关'), new Choice('on', '开'), new Choice('flip', '开（方向反了选这个）')],
    '运行时 motion 开关；OHOS 手机陀螺仪传感器桥接尚未完成，需真机验证'),
  new SettingOption('look_speed', '操作', '划屏视角速度', 'mid',
    [new Choice('low', '慢'), new Choice('mid', '中'), new Choice('high', '快'), new Choice('max', '很快')],
    '右侧空白处滑动转视角（OHOS 触屏桥接，TOTK_OHOS_LOOK_SPEED）'),
  new SettingOption('stick_deadzone', '操作', '摇杆死区', '0.12',
    [new Choice('0.08', '小'), new Choice('0.12', '标准'), new Choice('0.16', '大'), new Choice('0.24', '很大')],
    '物理手柄与屏幕摇杆的径向死区（运行时 stick_deadzone，0–0.4；同时写入 TOTK_OHOS_LOOK_DEADZONE 给划屏视角）'),
  new SettingOption('volume', '操作', '音量', '1.00',
    [new Choice('0.50', '50%'), new Choice('0.70', '70%'), new Choice('0.85', '85%'), new Choice('1.00', '100%（默认）')],
    '游戏主音量（运行时 volume，0–2.0；写入 totkrecompandroid.ini）'),
  new SettingOption('game_language', '操作', '游戏语言', 'auto',
    [new Choice('auto', '跟随系统'), new Choice('zh-Hans', '简体中文'), new Choice('zh-Hant', '繁體中文'),
      new Choice('en-US', 'English'), new Choice('ja', '日本語')],
    '运行时 settings.c 的 language：auto 跟随系统首选语言（SDL_GetPreferredLocales）'),

  // 诊断
  new SettingOption('perf_overlay', '诊断', '性能浮窗', '0',
    [new Choice('0', '关'), new Choice('1', '开（FPS / 转译线程 / GPU / 动态分辨率）')],
    '左上角显示实时 FPS、vk-render 线程每帧耗时、GPU 每帧耗时、动态分辨率倍率和异步开关，适合真机调性能时开着；不影响游戏输入；修改后点“应用（无需重启）”立即生效', V_143),
  new SettingOption('overlay', '诊断', '浮窗模式', 'full',
    [new Choice('full', '完整（多行）'), new Choice('compact', '简洁（单行）')],
    '性能浮窗的显示模式：完整显示 FPS/帧时间/转译线程/GPU/动态分辨率/帧计数；简洁只显示一行 FPS/帧时间/GPU；修改即时生效', V_143),
  new SettingOption('overlay_auto_transparent', '诊断', '浮窗自动透明', 'on',
    [new Choice('on', '开（平时 70% 透明，轻点恢复）'), new Choice('off', '关（保持原不透明度）')],
    '开启后浮窗平时为 70% 不透明度，轻点后完全显示约 4 秒再恢复；关闭则保持完全不透明；修改即时生效', V_143),
  new SettingOption('debug_mode', '诊断', '调试模式（文件日志）', 'off',
    [new Choice('off', '关（默认）'), new Choice('on', '开（写 files/totkrecomp.log）')],
    '开启后运行时把详细日志同时写入 files/totkrecomp.log（runtime settings.c 的 log_file），诊断包会带出；测完请关，下次启动游戏生效', V_143),
  new SettingOption('perf_profile', '诊断', '性能分段统计', '0',
    [new Choice('0', '关（默认）'), new Choice('1', '开（LARECOMP_VK_PROF=1，每 2 秒 [hitch]/分段汇总）')],
    '打开上游的绘制/转译/GPU 等待分段统计和 hitch 日志，用来定位 540P/120Hz 掉帧卡在 CPU 转译、提交还是 GPU；只影响日志，默认关闭，重启游戏点生效', V_143),
  new SettingOption('perf_pace', '诊断', '逐帧节奏日志', '0',
    [new Choice('0', '关（默认）'), new Choice('1', '开（LARECOMP_LOG_PACE=1，每帧 [pace] 日志，量很大）')],
    '打开上游逐帧节奏日志（转译/提交/等待耗时），排查偶发卡顿和异步队列积压时临时开；日志量很大，测完请关，重启游戏生效', V_143),
];

// Options that are read once while the runtime initializes: they need a game-page restart. Everything else is
// ArkTS-only (pad/look/overlay) or live HDR tuning (ohos_hdr polls the ini mtime and re-sends HDR metadata).
const RESTART_KEYS: Set<string> = new Set<string>([
  'fps_cap', 'render_res', 'console_mode', 'native_code', 'async_render', 'tiler_opts', 'render_pin', 'game_pin',
  'opengtx', 'heap_file', 'ubo_direct', 'feedback_inplace', 'kspin_us', 'pass_split', 'chunk_submit',
  'frame_gen', 'raytracing', 'pipe_prewarm', 'pipe_prewarm_max',
  'far_clamp', 'shadow_cascades', 'point_shadows', 'shadows', 'scale_filter', 'shader_int32',
  'upscaler', 'sharpness', 'aa', 'aspect', 'output_res', 'output_scaling', 'movie_decoder', 'cutscenes_60', 'hdr', 'lut', 'lut_strength',
  'face_buttons', 'look_speed', 'stick_deadzone', 'volume', 'game_language',
  'debug_mode', 'perf_profile', 'perf_pace',
]);

export function settingNeedsRestart(key: string): boolean {
  return RESTART_KEYS.has(key);
}

// 「画质预览」is the top-bar showcase mode: snapshots the user's values before enabling; leaving restores them.
// TOTK's gated field is 4K output (output_res=2160), which is only selectable while preview is on.
const QP_BACKUP_KEY: string = '_qp_backup';
const QP_BACKUP_KEYS: string[] = [
  'render_res', 'output_res', 'console_mode', 'upscaler', 'aa', 'shadows', 'shadow_cascades', 'point_shadows',
  'far_clamp', 'sharpness', 'hdr', 'frame_gen', 'raytracing', 'pipe_prewarm',
];

export class Preset {
  name: string;
  caption: string;
  keys: string[];
  values: string[];
  constructor(name: string, caption: string, keys: string[], values: string[]) {
    this.name = name; this.caption = caption; this.keys = keys; this.values = values;
  }
}

// Presets tuned for the TOTKDroid runtime (dynamic resolution, 2K output, 40/45, unlocked). XEngine upscaling is
// available as an opt-in upscaler choice (falls back to SGSR1); frame-gen is an opt-in initial implementation
// with placeholder depth (see doc-totk/11).
const PRESET_KEYS: string[] = ['fps_cap', 'render_res', 'console_mode', 'upscaler', 'aa', 'shadows', 'shadow_cascades',
  'point_shadows', 'far_clamp', 'output_res'];
export const PRESETS: Preset[] = [
  new Preset('60 帧', '60 帧 · 掌机 50% 渲染（540p 档）· 1080 输出 · SGSR1+FXAA · 阴影低', PRESET_KEYS,
    ['60', '50%', 'handheld', 'sgsr1', 'fxaa', 'low', '1', '2', '5000', '1080']),
  new Preset('流畅', '30 帧 · 50% 渲染 · 1080 输出 · SGSR1 · 阴影中', PRESET_KEYS,
    ['30', '50%', 'handheld', 'sgsr1', 'fxaa', 'medium', '2', '4', '8000', '1080']),
  new Preset('均衡', '自动 30/60 · 1x 渲染 · 1080 输出 · SGSR1 · 阴影中', PRESET_KEYS,
    ['auto', 'game', 'handheld', 'sgsr1', 'fxaa', 'medium', 'game', 'game', 'game', '1080']),
  new Preset('画质', '60 帧 · 2x 渲染 · 2K 输出 · 底座 · FSR1+SMAA', PRESET_KEYS,
    ['60', '2x', 'docked', 'fsr1', 'smaa', 'high', '3', 'game', 'game', '1440']),
  new Preset('高帧率', '540P 120 · 1x 场景 · 阴影关 · 无抗锯齿 · 双线性', PRESET_KEYS,
    ['unlocked', 'game', 'handheld', 'bilinear', 'off', 'off', '1', '1', '5000', '540']),
];

export class TotkSettings {
  values: Map<string, string> = new Map<string, string>();

  static dir(filesDir: string): string { return filesDir + '/android'; }

  private static migrate(key: string, v: string): string {
    if (key === 'fps_cap' && (v === '90' || v === '120')) return 'unlocked';  // 旧档位迁移到解锁（屏幕最高 120Hz）
    if (key === 'render_res') {
      if (v === '1280x720' || v === '1152x648') return '75%';
      if (v === '960x540') return '50%';
    }
    if (key === 'output_res') {
      if (v === 'native') return 'screen';
      if (v === '1280') return '720';
      if (v === '1920') return '1080';
    }
    if (key === 'upscaler') {
      if (v === 'off') return 'bilinear';
      if (v === 'fsr') return 'fsr1';
      if (v === 'sgsr') return 'sgsr1';
      if (v === 'xeg') return 'harmony';
      if (v === 'xeg_ai' || v === 'harmony_ai') return 'harmony_neural';
    }
    if (key === 'aspect' && (v === 'unlocked' || v === 'expand')) return 'fill';
    if (key === 'feedback_inplace') {
      if (v === '0') return 'auto';  // 旧默认关 → 新自动（仅 Maleoon/Mali 自动原地读取，其他 GPU 仍关）
      if (v === '1') return '1';
      if (v === 'off' || v === 'auto') return v;
    }
    if (key === 'look_speed' && (v === '0.8' || v === '1.2' || v === '1.8' || v === '2.6')) {
      return v === '0.8' ? 'low' : v === '1.8' ? 'high' : v === '2.6' ? 'max' : 'mid';
    }
    return v;
  }

  static load(filesDir: string): TotkSettings {
    const s = new TotkSettings();
    for (const o of OPTIONS) s.values.set(o.key, o.fallback);
    // Hidden values managed by the HDR calibration subpage (not normal option cards).
    s.values.set('quality_preview', 'off');
    s.values.set('hdr_curve', 'natural');
    s.values.set('hdr_gamma', '1.10');
    s.values.set('hdr_highlight', '2.30');
    s.values.set('pad_layout_custom', '');
    try {
      const path = TotkSettings.dir(filesDir) + '/settings.json';
      if (fs.accessSync(path)) {
        const stored = JSON.parse(fs.readTextSync(path)) as Record<string, string>;
        for (const o of OPTIONS) {
          const raw = stored[o.key];
          if (typeof raw !== 'string') continue;
          if (o.numeric) {
            if (raw.trim().length > 0 && !isNaN(Number(raw))) s.values.set(o.key, numberValue(o, raw));
            continue;
          }
          const v = TotkSettings.migrate(o.key, raw);
          if (o.choices.some((c: Choice) => c.value === v)) s.values.set(o.key, v);
        }
        const qp = stored['quality_preview'];
        if (qp === 'on' || qp === 'off') s.values.set('quality_preview', qp);
        const qpBackup = stored[QP_BACKUP_KEY];
        if (typeof qpBackup === 'string' && qpBackup.length > 0 && qpBackup.length <= 4096) {
          s.values.set(QP_BACKUP_KEY, qpBackup);
        }
        const hdrCurve = stored['hdr_curve'];
        if (hdrCurve === 'natural' || hdrCurve === 'vivid' || hdrCurve === 'reference' || hdrCurve === 'custom') {
          s.values.set('hdr_curve', hdrCurve);
        }
        const hdrGamma = Number(stored['hdr_gamma']);
        if (typeof stored['hdr_gamma'] === 'string' && stored['hdr_gamma'].trim().length > 0 && !isNaN(hdrGamma)) {
          s.values.set('hdr_gamma', Math.min(1.30, Math.max(0.85, hdrGamma)).toFixed(2));
        }
        const hdrHighlight = Number(stored['hdr_highlight']);
        if (typeof stored['hdr_highlight'] === 'string' && stored['hdr_highlight'].trim().length > 0 && !isNaN(hdrHighlight)) {
          s.values.set('hdr_highlight', Math.min(40.00, Math.max(1.00, hdrHighlight)).toFixed(2));
        }
        const padCustom = stored['pad_layout_custom'];
        if (typeof padCustom === 'string' && padCustom.length <= 4096) s.values.set('pad_layout_custom', padCustom);
      }
    } catch (e) {
      // unreadable settings: the defaults
    }
    // Safety: 4K output is only valid while 画质预览 is on.
    if (s.get('quality_preview') !== 'on') s.disableQualityPreview();
    return s;
  }

  get(key: string): string { return this.values.get(key) ?? ''; }

  set(key: string, value: string): void { this.values.set(key, value); }

  qualityPreviewOn(): boolean { return this.get('quality_preview') === 'on'; }

  private savePreviewBackup(): void {
    const obj: Record<string, string> = {};
    for (const k of QP_BACKUP_KEYS) obj[k] = this.get(k);
    this.values.set(QP_BACKUP_KEY, JSON.stringify(obj));
  }

  private restorePreviewBackup(): boolean {
    const raw = this.get(QP_BACKUP_KEY);
    if (raw.length === 0 || raw.length > 4096) return false;
    try {
      const obj = JSON.parse(raw) as Record<string, string>;
      for (const k of QP_BACKUP_KEYS) {
        const v = obj[k];
        if (typeof v !== 'string') continue;
        const o = OPTIONS.find((x: SettingOption) => x.key === k);
        if (o === undefined) continue;
        if (o.numeric) {
          if (v.trim().length > 0 && !isNaN(Number(v))) this.values.set(k, numberValue(o, v));
        } else if (o.choices.some((c: Choice) => c.value === v)) {
          this.values.set(k, v);
        }
      }
      this.values.delete(QP_BACKUP_KEY);
      return true;
    } catch (e) {
      this.values.delete(QP_BACKUP_KEY);
      return false;
    }
  }

  // TOTK's「画质预览」showcase mode: 2x scene render + 4K output + docked 900p base + HarmonyOS XEngine upscaling +
  // SMAA + full shadows/cascades/point shadows + sharpness 100 + HDR Vivid + frame generation + ray tracing request +
  // pipeline prewarm. Unsupported capabilities are clamped by clampToDeviceCaps() and runtime fallbacks.
  enableQualityPreview(): void {
    if (this.get('quality_preview') !== 'on') this.savePreviewBackup();
    this.values.set('quality_preview', 'on');
    this.values.set('render_res', '2x');
    this.values.set('output_res', '2160');
    this.values.set('console_mode', 'docked');
    this.values.set('upscaler', 'harmony');
    this.values.set('aa', 'smaa');
    this.values.set('shadows', 'high');
    this.values.set('shadow_cascades', 'game');
    this.values.set('point_shadows', 'game');
    this.values.set('far_clamp', 'game');
    this.values.set('sharpness', '100');
    this.values.set('hdr', 'vivid');
    this.values.set('frame_gen', '1');
    this.values.set('raytracing', '1');
    this.values.set('pipe_prewarm', '1');
  }

  // Preview-gated options can never stay above the safe profile while preview is off.
  sanitizeQualityPreview(): void {
    this.values.set('quality_preview', 'off');
    if (this.get('output_res') === '2160') this.values.set('output_res', 'auto');
  }

  disableQualityPreview(): void {
    this.restorePreviewBackup();
    this.values.set('quality_preview', 'off');
    this.sanitizeQualityPreview();
  }

  applyPreset(p: Preset): void {
    if (this.get('quality_preview') === 'on') this.disableQualityPreview();
    for (let i = 0; i < p.keys.length; i++) this.values.set(p.keys[i], p.values[i]);
  }

  // The preset whose values all match the current ones (options hidden for this game version are not compared),
  // else '' (custom).
  matchingPreset(gameVersion: string): string {
    if (this.get('quality_preview') === 'on') return '';
    for (const p of PRESETS) {
      let all = true;
      for (let i = 0; i < p.keys.length && all; i++) {
        const o = OPTIONS.find((x: SettingOption) => x.key === p.keys[i]);
        if (o !== undefined && o.shownFor(gameVersion) && this.get(p.keys[i]) !== p.values[i]) all = false;
      }
      if (all) return p.name;
    }
    return '';
  }

  private runtimeFrameRate(): string {
    const v = this.get('fps_cap');
    if (v === '30' || v === '60' || v === '40' || v === 'unlocked' || v === 'auto') return v;
    return 'auto';
  }

  private runtimeResolution(): string {
    const v = this.get('render_res');
    if (v === 'game') return '1x';
    if (v === 'dynamic' || v === '75%' || v === '50%' || v === '25%' || v === '2x') return v;
    return '1x';
  }

  private runtimeOutput(): string {
    const v = this.get('output_res');
    if (v === 'auto' || v === 'screen' || v === '1440' || v === '2160' || v === '1080' || v === '900' ||
      v === '720' || v === '540') {
      return v;
    }
    return 'auto';
  }

  private runtimeScaleFilter(): string {
    const v = this.get('scale_filter');
    return v === 'bicubic' || v === 'fsr1' || v === 'nearest' ? v : 'bilinear';
  }

  private runtimeDeadzone(): number {
    const n = Number(this.get('stick_deadzone'));
    return isNaN(n) ? 0.12 : Math.min(0.4, Math.max(0, n));
  }

  private runtimeVolume(): number {
    const n = Number(this.get('volume'));
    return isNaN(n) ? 1.0 : Math.min(2.0, Math.max(0, n));
  }

  private nit(key: string, fallback: number): number {
    const n = Number(this.get(key));
    return isNaN(n) ? fallback : Math.round(n);
  }

  // files/android/totkrecompandroid.ini: upstream runtime/settings.c keys (OHOS-widened) + console_mode for NAPI.
  runtimeIniLines(): string[] {
    const out: string[] = ['# written by the settings page (runtime/settings.c keys + console_mode for totk_napi.cpp)'];
    out.push('frame_rate = ' + this.runtimeFrameRate());
    out.push('resolution = ' + this.runtimeResolution());
    out.push('output = ' + this.runtimeOutput());
    out.push('output_scaling = ' + (this.get('output_scaling') === 'gpu' ? 'gpu' : 'display'));
    out.push('scaling_filter = ' + this.runtimeScaleFilter());
    out.push('shader_int32 = ' + (this.get('shader_int32') === '1' ? '1' : '0'));
    out.push('volume = ' + this.runtimeVolume().toFixed(2));
    out.push('stick_deadzone = ' + this.runtimeDeadzone().toFixed(2));
    out.push('log_file = ' + (this.get('debug_mode') === 'on' ? '1' : '0'));
    const up = this.get('upscaler');
    out.push('upscaler = ' + (up === 'fsr1' ? 'fsr1' : up === 'bilinear' ? 'bilinear' : up === 'harmony' ? 'harmony'
      : up === 'harmony_neural' ? 'harmony_neural' : 'sgsr1'));
    const sharp = this.get('sharpness');
    const sharpOut = sharp === '0' ? '0.000' : sharp === '40' ? '0.400' : sharp === '60' ? '0.600'
      : sharp === '80' ? '0.800' : sharp === '100' ? '1.000' : '0.200';
    out.push('sharpness = ' + sharpOut);
    const aa = this.get('aa');
    out.push('game_fxaa = ' + (aa === 'fxaa' ? '1' : '0'));
    out.push('antialias = ' + (aa === 'smaa' ? 'smaa' : 'off'));
    const sh = this.get('shadows');
    out.push('shadows = ' + (sh === 'off' ? '0' : '1'));
    out.push('shadow_res = ' + (sh === 'medium' ? '288' : sh === 'low' ? '256' : '0'));
    const casc = this.get('shadow_cascades');
    out.push('shadow_cascades = ' + (casc === 'game' ? '0' : casc));
    const pts = this.get('point_shadows');
    out.push('point_shadows = ' + (pts === 'game' ? '0' : pts));
    const far = this.get('far_clamp');
    out.push('far_clip = ' + (far === 'game' ? '0' : far));
    out.push('aspect = ' + (this.get('aspect') === 'fill' ? 'unlocked' : 'original'));
    const rumble = this.get('rumble');
    out.push('rumble = ' + (rumble === 'off' ? '0' : rumble === 'low' ? '50' : rumble === 'high' ? '200' : '100'));
    out.push('motion = ' + (this.get('gyro') === 'off' ? '0' : '1'));
    out.push('language = ' + this.get('game_language'));
    out.push('show_fps = 0');
    out.push('perf_overlay = ' + (this.get('perf_overlay') === '1' ? '1' : '0'));
    out.push('sync_lag = 1');
    out.push('native_code = ' + (this.get('native_code') === '1' ? '1' : '0'));
    out.push('async_render = ' + (this.get('async_render') === '0' ? '0' : '1'));
    out.push('tiler_opts = ' + (this.get('tiler_opts') === '0' ? '0' : '1'));
    out.push('render_pin = ' + (this.get('render_pin') === '0' ? '0' : '1'));
    out.push('game_pin = ' + (this.get('game_pin') === '0' ? '0' : '1'));
    out.push('heap_file = ' + (this.get('heap_file') === '1' ? '1' : '0'));
    out.push('ubo_direct = ' + (this.get('ubo_direct') === '1' ? '1' : '0'));
    const fi = this.get('feedback_inplace');
    out.push('feedback_inplace = ' + (fi === '1' ? '1' : fi === 'off' ? 'off' : 'auto'));
    out.push('kspin_us = ' + (this.get('kspin_us') === '200' || this.get('kspin_us') === '400' ? this.get('kspin_us') : '0'));
    out.push('pass_split = ' + (this.get('pass_split') === 'off' ? 'off' : 'auto'));
    out.push('chunk_submit = ' + (this.get('chunk_submit') === 'off' ? 'off' : 'auto'));
    out.push('opengtx = ' + (this.get('opengtx') === '1' ? '1' : '0'));
    out.push('perf_profile = ' + (this.get('perf_profile') === '1' ? '1' : '0'));
    out.push('perf_pace = ' + (this.get('perf_pace') === '1' ? '1' : '0'));
    out.push('hdr = ' + (this.get('hdr') === 'hdr10' ? 'hdr10' : this.get('hdr') === 'vivid' ? 'vivid' : 'off'));
    out.push('hdr_white = ' + String(this.nit('hdr_white', 203)));
    out.push('hdr_peak = ' + String(this.nit('hdr_peak', 1000)));
    const hc = this.get('hdr_curve');
    out.push('hdr_curve = ' + (hc === 'reference' || hc === 'vivid' || hc === 'custom' ? hc : 'natural'));
    const hg = Number(this.get('hdr_gamma'));
    out.push('hdr_gamma = ' + (isNaN(hg) ? '1.10' : Math.min(1.30, Math.max(0.85, hg)).toFixed(2)));
    const hh = Number(this.get('hdr_highlight'));
    out.push('hdr_highlight = ' + (isNaN(hh) ? '2.30' : Math.min(40.0, Math.max(1.0, hh)).toFixed(2)));
    out.push('lut = ' + (this.get('lut') === '1' ? '1' : '0'));
    const ls = Number(this.get('lut_strength'));
    out.push('lut_strength = ' + ((isNaN(ls) ? 100 : Math.min(100, Math.max(0, ls))) / 100).toFixed(2));
    out.push('frame_generation = ' + (this.get('frame_gen') === '1' ? '1' : '0'));
    out.push('raytracing = ' + (this.get('raytracing') === '1' ? '1' : '0'));
    out.push('pipe_prewarm = ' + (this.get('pipe_prewarm') === '1' ? '1' : '0'));
    const ppm = Number(this.get('pipe_prewarm_max'));
    const ppmOut = !isNaN(ppm) && ppm >= 64 ? Math.min(18432, Math.floor(ppm)) : 18432;
    out.push('pipe_prewarm_max = ' + ppmOut);
    out.push('console_mode = ' + (this.get('console_mode') === 'docked' ? 'docked' : 'handheld'));
    return out;
  }

  // files/android/env.txt for the OHOS pad bridge and the movie decoder (totk_napi.cpp loads it before boot).
  envLines(screenWidth: number, screenHeight: number = 0): string[] {
    const out: string[] = ['# written by the settings page: OHOS pad bridge / movie decoder / diagnostics only; runtime settings live in totkrecompandroid.ini'];
    out.push('TOTK_FACE_BUTTONS=' + (this.get('face_buttons') === 'position' ? 'position' : 'label'));
    const look = this.get('look_speed');
    out.push('TOTK_OHOS_LOOK_SPEED=' + (look === 'low' ? '0.8' : look === 'high' ? '1.8' : look === 'max' ? '2.6' : '1.2'));
    out.push('TOTK_OHOS_GYRO_FLIP=' + (this.get('gyro') === 'flip' ? '1' : '0'));
    out.push('TOTK_OHOS_LOOK_DEADZONE=' + this.runtimeDeadzone().toFixed(2));
    out.push('LARECOMP_MOVIE_DECODER=' + (this.get('movie_decoder') === 'libvpx' ? 'software' : 'hardware'));
    // 0: real-time cutscenes capped at 60 fps (world rate unchanged); pre-rendered WebM movies keep their fixed 30 fps hold.
    out.push('LARECOMP_CUTSCENE_FPS30=' + (this.get('cutscenes_60') === 'on' ? '0' : '1'));
    return out;
  }

  // First start / upgrade: ensure both env.txt and totkrecompandroid.ini exist (existing files are never rewritten).
  static saveIfNoEnv(filesDir: string, screenWidth: number, screenHeight: number): boolean {
    const dir = TotkSettings.dir(filesDir);
    const needEnv = !fs.accessSync(dir + '/env.txt');
    const needIni = !fs.accessSync(dir + '/totkrecompandroid.ini');
    if (!needEnv && !needIni) return false;
    const s = TotkSettings.load(filesDir);
    if (needEnv) s.save(filesDir, screenWidth, screenHeight);
    else s.saveRuntimeIni(filesDir, screenWidth, screenHeight);
    return true;
  }

  saveRuntimeIni(filesDir: string, screenWidth: number, screenHeight: number = 0): void {
    const dir = TotkSettings.dir(filesDir);
    if (!fs.accessSync(dir)) fs.mkdirSync(dir);
    TotkSettings.writeText(dir + '/totkrecompandroid.ini', this.runtimeIniLines().join('\n') + '\n');
  }

  // Cross-device / stale-config clamp: unsupported features are forced to their documented fallback before writing.
  // When the XEG probe file is absent (first launch before any in-game probe) only the display HDR capability is
  // enforced; runtime options stay as chosen and the runtime itself also force-falls-back.
  private clampToDeviceCaps(dir: string): string {
    const msgs: string[] = [];
    if (this.get('quality_preview') !== 'on') {
      const hadHigh = this.get('output_res') === '2160';
      this.disableQualityPreview();
      if (hadHigh) msgs.push('画质预览未开启 → 4K 输出已回退为自动档');
    }
    if (gDisplayHdrKnown) {
      const mask = gDisplayHdrMask;
      let h = this.get('hdr');
      if (h === 'vivid' && (mask & 2) === 0) h = (mask & 1) !== 0 ? 'hdr10' : 'off';
      if (h === 'hdr10' && (mask & 1) === 0) h = 'off';
      if (h !== this.get('hdr')) {
        this.set('hdr', h);
        msgs.push('HDR 已回退为 ' + h + '（本机屏幕 HDR 格式不支持所选模式）');
      }
    }
    const xeg = loadXegStats(dir);
    if (xeg.present) {
      if (this.get('upscaler') === 'harmony' && !xegSpatialReady(xeg)) {
        this.set('upscaler', 'sgsr1');
        msgs.push('鸿蒙空域超分不可用 → 已回退 SGSR 1');
      }
      if (this.get('upscaler') === 'harmony_neural' && !xegNeuralReady(xeg)) {
        this.set('upscaler', 'sgsr1');
        msgs.push('鸿蒙空域 AI 超分不可用 → 已回退 SGSR 1');
      }
      if (this.get('frame_gen') === '1' && !xegFrameGenReady(xeg)) {
        this.set('frame_gen', '0');
        msgs.push('HMS 帧生成不可用 → 已关闭');
      }
      if (this.get('raytracing') === '1' && !xegRayTracingReady(xeg)) {
        this.set('raytracing', '0');
        msgs.push('硬件 Vulkan 光追不可用 → 已关闭');
      }
    }
    return msgs.join('；');
  }

  save(filesDir: string, screenWidth: number, screenHeight: number = 0): void {
    const dir = TotkSettings.dir(filesDir);
    if (!fs.accessSync(dir)) fs.mkdirSync(dir);
    gCapClampNotice = this.clampToDeviceCaps(dir);
    const obj: Record<string, string> = {};
    this.values.forEach((v: string, k: string) => { obj[k] = v; });
    TotkSettings.writeText(dir + '/settings.json', JSON.stringify(obj, null, 1) + '\n');
    TotkSettings.writeText(dir + '/env.txt', this.envLines(screenWidth, screenHeight).join('\n') + '\n');
    TotkSettings.writeText(dir + '/totkrecompandroid.ini', this.runtimeIniLines().join('\n') + '\n');
  }

  private static writeText(path: string, text: string): void {
    const f = fs.openSync(path, fs.OpenMode.READ_WRITE | fs.OpenMode.CREATE | fs.OpenMode.TRUNC);
    fs.writeSync(f.fd, text);
    fs.closeSync(f);
  }
}