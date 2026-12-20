// botwrecomp settings for the OHOS shell (NX2Harmony backend). Stored in files/settings.json and written out to the
// two files the native runtime reads from its data root (files/):
//   botwrecompandroid.ini   BOTWRecompAndroid's own settings (frame_rate, resolution, upscaler, effects, language...)
//   botwrecomp_launcher.ini OHOS launcher preferences (debug_mode, hardware_decoder, input/layout options)
// Every change applies at the next start. Stage-two/three items (2K/120 fps tuning, HDR10/BT.2020, HDR Vivid, HarmonyOS
// spatial upscaling/frame generation) are present as placeholders where noted; the native switches they need are not
// wired yet.
import { fileIo as fs } from '@kit.CoreFileKit';

export class Choice {
  value: string;
  label: string;
  constructor(value: string, label: string) { this.value = value; this.label = label; }
}

export const V_ALL = 0;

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
  unit: string = '×';
  constructor(key: string, group: string, title: string, fallback: string, choices: Choice[], note: string = '',
    versions: number = V_ALL) {
    this.key = key; this.group = group; this.title = title; this.fallback = fallback; this.choices = choices;
    this.note = note; this.versions = versions;
  }
  shownFor(_gameVersion: string): boolean { return true; }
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

export const GROUPS: string[] = ['性能', '渲染', '画质', '画面', '操作', '作弊', '诊断'];

export function optionShown(o: SettingOption, _s: BotwSettings, _gameVersion: string): boolean {
  return o.shownFor(_gameVersion);
}

export const OPTIONS: SettingOption[] = [
  // 性能
  new SettingOption('frame_rate', '性能', '帧率目标', '30',
    [new Choice('30', '30 fps'), new Choice('60', '60 fps'), new Choice('120', '120 fps')],
    '30：阶段一稳定运行档；60 / 120：阶段二高帧率目标（可不满帧）。90 档已确认不做'),
  new SettingOption('console_mode', '性能', '运行模式（主机 / 掌机）', 'docked',
    [new Choice('docked', '主机模式（底座，900p 基准）'), new Choice('handheld', '掌机模式（720p 基准）')],
    '主机模式（底座）向游戏报告底座状态，BOTW 原生按 1600×900 渲染；掌机模式报告掌机状态，原生按 1280×720 渲染，主要降低原生负载与功耗。游戏内容与特效一致，差异主要是原生分辨率、清晰度与耗电'),
  new SettingOption('resolution', '性能', '渲染最高分辨率', '1',
    [new Choice('1', '游戏默认 900p（1×）'), new Choice('2', '2K 渲染（2×，阶段二）'),
      new Choice('75%', '75%（675p）'), new Choice('50%', '540p（50%）')],
    '场景最高渲染分辨率基准，界面不受影响；关闭动态分辨率时锁定此值，降低可换取帧率与功耗'),
  new SettingOption('dynamic_res', '性能', '动态分辨率', 'off',
    [new Choice('off', '关（锁定最高分辨率）'), new Choice('on', '开（50%–100% 自动升降）')],
    '关：锁定上方「渲染最高分辨率」；开：运行时以屏幕匹配分辨率为上限，在 50%–100% 间按 GPU 负载自动升降（与上方的最高分辨率选项互斥，开启时以自动档为准）'),
  new SettingOption('output', '性能', '输出分辨率', 'auto',
    [new Choice('auto', '自动适配屏幕'), new Choice('1080', '1080p'), new Choice('900', '900p'),
      new Choice('720', '720p'), new Choice('540', '540p')],
    '上屏图像尺寸；鸿蒙原生超分 / 2K 输出在阶段二、三继续接入'),
  new SettingOption('core_turns', '性能', '核心轮转调度（实验）', 'off',
    [new Choice('on', '开'), new Choice('off', '关')],
    '模拟器核心 0–2 线程轮流执行的实验开关；默认关闭，开启会显著拖慢读档与场景加载，仅用于排查帧调度'),
  new SettingOption('frame_gen', '性能', '鸿蒙超级插帧', 'off',
    [new Choice('off', '关'), new Choice('on', '开')],
    '阶段三：HarmonyOS 原生运动插帧（占位，尚未接入，先保存偏好）'),

  // 渲染（开关会直接写入 botwrecompandroid.ini）
  new SettingOption('shadows', '渲染', '阴影', 'on',
    [new Choice('on', '开'), new Choice('off', '关')], '关闭可降低 GPU 压力，画面中角色与物体不再投下实时阴影'),
  new SettingOption('bloom', '渲染', '泛光（Bloom）', 'on',
    [new Choice('on', '开'), new Choice('off', '关')], '高亮光源与天空的柔和溢光'),
  new SettingOption('depth_of_field', '渲染', '景深', 'on',
    [new Choice('on', '开'), new Choice('off', '关')], '过场与远处景物的虚化效果'),
  new SettingOption('ambient_occlusion', '渲染', '环境光遮蔽', 'on',
    [new Choice('on', '开'), new Choice('off', '关')], '物体接触处的柔和暗部；关闭可省一部分 GPU'),
  new SettingOption('local_lights', '渲染', '局部光源', 'on',
    [new Choice('on', '开'), new Choice('off', '关')], '火把、神庙机关等动态点光源'),
  new SettingOption('light_shafts', '渲染', '体积光', 'on',
    [new Choice('on', '开'), new Choice('off', '关')], '林间与云层的光束；关闭可降低渲染负担'),
  new SettingOption('scale_filter', '渲染', '画面缩放滤镜', 'bilinear',
    [new Choice('bilinear', '双线性'), new Choice('bicubic', '双三次'), new Choice('fsr1', 'FSR1'),
      new Choice('nearest', '最近邻')],
    '最终画面放大到屏幕时使用的采样滤镜'),
  new SettingOption('shader_int32', '渲染', '整数着色优化', 'on',
    [new Choice('on', '开'), new Choice('off', '关')],
    '着色器 32 位整数路径优化；若遇到花屏或着色异常可关闭排查'),

  // 画质
  new SettingOption('upscaler', '画质', '超分辨率', 'sgsr1',
    [new Choice('bilinear', '关（双线性）'), new Choice('fsr1', 'FSR 1'), new Choice('sgsr1', 'SGSR 1'),
      new Choice('harmony', '鸿蒙空域超分（阶段三）')],
    '把渲染画面放大到输出分辨率。鸿蒙空域超分为阶段三原生能力，占位期按 SGSR 1 运行'),
  new SettingOption('antialias', '画质', '抗锯齿', 'smaa',
    [new Choice('smaa', 'SMAA'), new Choice('fxaa', 'FXAA'), new Choice('off', '关')],
    'SMAA 边缘更干净；FXAA 更省；关闭最省但闪烁更明显'),
  new SettingOption('hdr', '画质', 'HDR 输出', 'off',
    [new Choice('off', '关（SDR）'), new Choice('hdr10', 'HDR10（BT.2020 + PQ）'),
      new Choice('vivid', 'HDR Vivid（鸿蒙原生）')],
    'HDR10 / BT.2020 在阶段二接入；HDR Vivid / 自动 HDR 在阶段三接入（占位，先保存偏好）'),
  new SettingOption('raytracing', '画质', '光线追踪（阶段三）', 'off',
    [new Choice('off', '关（默认）'), new Choice('on', '开（阶段三）')],
    '阶段三：接入鸿蒙原生光追（约 1 个光追 pass），不支持机型自动隐藏/回退；当前先保存开关偏好，默认关'),
  new SettingOption('sharpness', '画质', '锐化', '20',
    [new Choice('0', '0'), new Choice('20', '20'), new Choice('40', '40'), new Choice('60', '60'),
      new Choice('80', '80'), new Choice('100', '100')],
    '超分后的锐化强度（阶段二实装，先占位）'),

  // 画面
  new SettingOption('aspect', '画面', '画面比例', 'original',
    [new Choice('original', '16:9 原始'), new Choice('unlocked', '铺满屏幕（宽屏）')],
    '16:9 原始：画面居中、两侧黑边（当前验证稳定）；铺满屏幕：解锁宽屏视野，阶段二继续验证'),
  new SettingOption('movie_decoder', '画面', '过场视频解码', 'auto',
    [new Choice('auto', '系统解码器（硬件优先）'), new Choice('libvpx', '内置 libvpx 软件解码')],
    '默认开启硬件解码器：硬件 VP9 不可用时自动回退到鸿蒙系统软件 VP9，再回退内置 libvpx；对应启动页「使用硬件解码器」开关'),
  new SettingOption('cutscenes_60', '画面', '过场 60 帧', 'off',
    [new Choice('off', '关'), new Choice('on', '开')],
    '解除过场动画的 30 帧限制（阶段二高帧率联动，先占位）'),
  new SettingOption('show_fps', '画面', '性能浮窗', 'off',
    [new Choice('off', '关'), new Choice('on', '开')],
    '在游戏画面上显示运行时性能信息（帧率、帧时间等）'),
  new SettingOption('overlay', '画面', '浮窗样式', 'full',
    [new Choice('full', '完整'), new Choice('compact', '紧凑'), new Choice('fps', '仅帧率')],
    '性能浮窗显示的信息量'),
  new NumberOption('color_saturation', '画面', '色彩饱和度', '1.00', 0.50, 1.50,
    '横条调节整幅画面的饱和度（运行时支持 0.50–1.50，默认 1.00）'),
  new NumberOption('color_contrast', '画面', '对比度', '1.00', 0.80, 1.30,
    '横条调节整幅画面的对比度（运行时支持 0.80–1.30，默认 1.00）'),
  new NumberOption('color_brightness', '画面', '亮度', '1.00', 0.80, 1.20,
    '横条调节整幅画面的亮度（运行时支持 0.80–1.20，默认 1.00）'),
  new SettingOption('lut', '画面', '3D LUT 调色', 'off',
    [new Choice('off', '关'), new Choice('on', '开（阶段三）')],
    '阶段三：支持加载自定义 .cube LUT 并接入渲染后处理；当前先保存开关偏好，文件选择与调色管线后续接入'),

  // 操作
  new SettingOption('touch_mode', '操作', '触屏按键', 'auto',
    [new Choice('auto', '连手柄时隐藏'), new Choice('always', '一直显示')],
    '沿用旧版 nx2harmony 屏幕手柄：连上物理手柄后自动隐藏，断开后恢复'),
  new SettingOption('touch_layout', '操作', '触屏按键布局', 'custom',
    [new Choice('custom', '游戏定制'), new Choice('standard', '标准手柄')],
    '游戏定制：按《旷野之息》动作标注；标准手柄：Switch 原样的 A/B/X/Y、十字键、肩键与 +/−'),
  new SettingOption('pad_layout', '操作', '虚拟手柄布局（阶段三）', 'auto',
    [new Choice('auto', '按屏幕自适应'), new Choice('custom', '自定义位置（阶段三）')],
    '阶段三：修正虚拟方向键上下左右的位置并按屏幕分辨率/宽高比自适应，支持位置调整；当前先保存偏好，布局暂不变'),
  new SettingOption('pad_size', '操作', '虚拟手柄大小（阶段三）', '100',
    [new Choice('80', '80%'), new Choice('90', '90%'), new Choice('100', '100%'), new Choice('110', '110%'),
      new Choice('120', '120%')],
    '阶段三：按比例缩放屏幕虚拟手柄；当前先保存偏好，默认 100%'),
  new SettingOption('look_mode', '操作', '视角操作', 'swipe',
    [new Choice('swipe', '划屏视角'), new Choice('dualstick', '双摇杆（右摇杆视角）')],
    '划屏视角：右侧空白区域拖动跟随手指；双摇杆：屏幕右下出现视角摇杆'),
  new SettingOption('face_buttons', '操作', '手柄按键布局', 'label',
    [new Choice('label', '按标签（任天堂）'), new Choice('position', '按位置（Xbox）')],
    '按标签：手柄上印着 A 的键就是游戏里的 A；按位置：适合 Xbox 布局手柄'),
  new SettingOption('look_speed', '操作', '划屏视角速度', '1.2',
    [new Choice('0.8', '慢'), new Choice('1.2', '中'), new Choice('1.8', '快'), new Choice('2.6', '很快')],
    '划屏视角的灵敏度（写入 BOTW_LOOK_SPEED）'),
  new SettingOption('rumble', '操作', '震动', '60',
    [new Choice('0', '关'), new Choice('30', '弱'), new Choice('60', '中'), new Choice('100', '强')],
    '游戏震动强度（运行时 vibration）'),
  new SettingOption('vibration_phone', '操作', '手机震动', 'on',
    [new Choice('on', '开'), new Choice('off', '关')],
    '没有外接马达时使用手机振动马达；关闭可省电'),
  new SettingOption('gyro', '操作', '体感瞄准', 'off',
    [new Choice('on', '开'), new Choice('off', '关')],
    '使用设备陀螺仪辅助瞄准（阶段二完善，先保存偏好）'),
  new SettingOption('stick_deadzone', '操作', '摇杆死区', '0.12',
    [new Choice('0.08', '小'), new Choice('0.12', '标准'), new Choice('0.16', '大'), new Choice('0.24', '很大')],
    '物理手柄与屏幕摇杆的径向死区'),
  new SettingOption('volume', '操作', '音量', '0.85',
    [new Choice('0.50', '50%'), new Choice('0.70', '70%'), new Choice('0.85', '85%'), new Choice('1.00', '100%')],
    '游戏主音量'),
  new SettingOption('language', '操作', '游戏语言', 'auto',
    [new Choice('auto', '跟随系统'), new Choice('zh-Hans', '简体中文'), new Choice('zh-Hant', '繁體中文'),
      new Choice('en-US', 'English'), new Choice('ja', '日本語')],
    '过场字幕与游戏内文本语言'),
  new SettingOption('cheats', '操作', '开启作弊', 'off',
    [new Choice('off', '关'), new Choice('on', '开')],
    '开启后「操作」后面会多出「作弊」卡片页，并在游戏内下拉菜单第三排中间、视角操作后出现「作弊器」快捷按钮；关闭则隐藏。具体作弊项阶段三实现，当前先留白'),

  // 诊断
  new SettingOption('debug_mode', '诊断', '调试模式', 'on',
    [new Choice('on', '开'), new Choice('off', '关')],
    'Debug 模式：保留探针、输入与性能诊断日志；Release 模式：精简日志与诊断开销。开源版本默认开放，可随时在启动页关闭'),
  new SettingOption('diag_log', '诊断', '诊断日志', 'off',
    [new Choice('off', '关'), new Choice('light', '轻量'), new Choice('full', '完整')],
    '轻量：仅记录关键计数；完整：记录帧耗时与卡顿现场。诊断包统一存放在 files/diagnostics/'),
  new SettingOption('diag_keep', '诊断', '日志大小上限', '64',
    [new Choice('16', '16 MB'), new Choice('64', '64 MB'), new Choice('256', '256 MB')],
    '滚动日志大小上限，超出后从头覆盖'),
  new SettingOption('diag_package', '诊断', '诊断包内容', 'with_save',
    [new Choice('with_save', '日志 + 存档（诊断包含存档）')],
    '一键导出诊断包时会包含 files/save 下的全部存档，界面与导出提示都会明确告知「诊断包含存档」'),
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

const PRESET_KEYS: string[] = ['frame_rate', 'resolution', 'dynamic_res', 'output', 'upscaler', 'antialias', 'shadows', 'aspect'];
export const PRESETS: Preset[] = [
  new Preset('流畅', '30 fps · 540p 锁定 · SGSR 1 · FXAA · 720p 输出', PRESET_KEYS,
    ['30', '50%', 'off', '720', 'sgsr1', 'fxaa', 'off', 'original']),
  new Preset('均衡', '30 fps · 900p 锁定 · SGSR 1 · SMAA · 自动输出', PRESET_KEYS,
    ['30', '1', 'off', 'auto', 'sgsr1', 'smaa', 'on', 'original']),
  new Preset('画质', '30 fps · 2K 渲染锁定 · FSR 1 · SMAA', PRESET_KEYS,
    ['30', '2', 'off', 'auto', 'fsr1', 'smaa', 'on', 'original']),
  new Preset('高帧率', '120 fps 目标 · 540p 锁定 · SGSR 1 · FXAA（阶段二）', PRESET_KEYS,
    ['120', '50%', 'off', 'auto', 'sgsr1', 'fxaa', 'off', 'original']),
];

export class BotwSettings {
  values: Map<string, string> = new Map<string, string>();

  static dir(filesDir: string): string { return filesDir; }

  static load(filesDir: string): BotwSettings {
    const s = new BotwSettings();
    for (const o of OPTIONS) s.values.set(o.key, o.fallback);
    s.values.set('direct_start', 'auto');   // auto: unchecked on first launch / debug mode, checked from second launch
    s.values.set('launch_count', '0');
    try {
      const path = BotwSettings.dir(filesDir) + '/settings.json';
      if (fs.accessSync(path)) {
        const stored = JSON.parse(fs.readTextSync(path)) as Record<string, string>;
        for (const o of OPTIONS) {
          const v = stored[o.key];
          if (typeof v !== 'string') continue;
          if (o.numeric) {
            if (v.trim().length > 0 && !isNaN(Number(v))) s.values.set(o.key, numberValue(o, v));
            continue;
          }
          if (o.choices.some((c: Choice) => c.value === v)) s.values.set(o.key, v);
        }
        // Migration: the earlier default turned on the experimental core-turn locks, which made save loading
        // take minutes. Force it off once for existing installs; users can still opt in from settings.
        if (stored['core_turns_migrated'] !== '1') s.values.set('core_turns', 'off');
        const direct = stored['direct_start'];
        if (direct === 'auto' || direct === 'on' || direct === 'off') s.values.set('direct_start', direct);
        const launches = stored['launch_count'];
        if (typeof launches === 'string' && launches.trim().length > 0 && !isNaN(Number(launches)) && Number(launches) >= 0) {
          s.values.set('launch_count', String(Math.floor(Number(launches))));
        }
      }
    } catch (e) {
      // unreadable settings: keep the defaults
    }
    s.values.set('core_turns_migrated', '1');
    return s;
  }

  get(key: string): string { return this.values.get(key) ?? ''; }

  set(key: string, value: string): void { this.values.set(key, value); }

  applyPreset(p: Preset): void {
    for (let i = 0; i < p.keys.length; i++) this.values.set(p.keys[i], p.values[i]);
  }

  matchingPreset(gameVersion: string): string {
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

  private yn(key: string): string { return this.get(key) === 'on' ? '1' : '0'; }

  // BOTWRecompAndroid's settings file (botwrecompandroid.ini). touch_controls is forced to 0: the ArkTS PhoneControls
  // (old nx2harmony on-screen pad) own all touch input and feed the runtime through ohos_pad.c.
  runtimeIni(): string[] {
    const up = this.get('upscaler') === 'harmony' ? 'sgsr1' : this.get('upscaler');
    const res = this.get('dynamic_res') === 'on' ? 'dynamic' : this.get('resolution');
    return [
      'frame_rate = ' + this.get('frame_rate'),
      'resolution = ' + res,
      'output = ' + this.get('output'),
      'upscaler = ' + up,
      'antialias = ' + this.get('antialias'),
      'scaling_filter = ' + this.get('scale_filter'),
      'shadows = ' + this.yn('shadows'),
      'bloom = ' + this.yn('bloom'),
      'depth_of_field = ' + this.yn('depth_of_field'),
      'ambient_occlusion = ' + this.yn('ambient_occlusion'),
      'local_lights = ' + this.yn('local_lights'),
      'light_shafts = ' + this.yn('light_shafts'),
      'shader_int32 = ' + this.yn('shader_int32'),
      'core_turns = ' + this.yn('core_turns'),
      'aspect = ' + this.get('aspect'),
      'cutscenes_60 = ' + this.yn('cutscenes_60'),
      'show_fps = ' + this.yn('show_fps'),
      'overlay = ' + this.get('overlay'),
      'color_saturation = ' + this.get('color_saturation'),
      'color_contrast = ' + this.get('color_contrast'),
      'color_brightness = ' + this.get('color_brightness'),
      'language = ' + this.get('language'),
      'vibration = ' + this.get('rumble'),
      'vibration_phone = ' + this.yn('vibration_phone'),
      'motion = ' + this.yn('gyro'),
      'stick_deadzone = ' + this.get('stick_deadzone'),
      'volume = ' + this.get('volume'),
      'movie_audio = 1',
      'touch_controls = 0',
    ];
  }

  // OHOS launcher preferences (botwrecomp_launcher.ini), read by the movie decoder, ohos_pad.c and the game page.
  launcherIni(): string[] {
    return [
      'debug_mode = ' + this.yn('debug_mode'),
      'console_mode = ' + this.get('console_mode'),
      'hardware_decoder = ' + (this.get('movie_decoder') === 'libvpx' ? '0' : '1'),
      'face_buttons = ' + this.get('face_buttons'),
      'look_speed = ' + this.get('look_speed'),
      'touch_mode = ' + this.get('touch_mode'),
      'touch_layout = ' + this.get('touch_layout'),
      'look_mode = ' + this.get('look_mode'),
      'diag_log = ' + this.get('diag_log'),
      'diag_keep_mb = ' + this.get('diag_keep'),
      'diag_package = ' + this.get('diag_package'),
      'game_version = 1.9.0',
    ];
  }

  static saveIfNoEnv(filesDir: string, screenWidth: number, screenHeight: number): boolean {
    return BotwSettings.saveIfAbsent(filesDir, screenWidth, screenHeight);
  }

  static saveIfAbsent(filesDir: string, screenWidth: number, screenHeight: number): boolean {
    if (fs.accessSync(BotwSettings.dir(filesDir) + '/settings.json')) return false;
    BotwSettings.load(filesDir).save(filesDir, screenWidth, screenHeight);
    return true;
  }

  save(filesDir: string, _screenWidth: number, _screenHeight: number = 0): void {
    const dir = BotwSettings.dir(filesDir);
    if (!fs.accessSync(dir)) fs.mkdirSync(dir);
    const obj: Record<string, string> = {};
    this.values.forEach((v: string, k: string) => { obj[k] = v; });
    BotwSettings.writeText(dir + '/settings.json', JSON.stringify(obj, null, 1) + '\n');
    BotwSettings.writeText(dir + '/botwrecompandroid.ini', this.runtimeIni().join('\n') + '\n');
    BotwSettings.writeText(dir + '/botwrecomp_launcher.ini', this.launcherIni().join('\n') + '\n');
  }

  private static writeText(path: string, text: string): void {
    const f = fs.openSync(path, fs.OpenMode.READ_WRITE | fs.OpenMode.CREATE | fs.OpenMode.TRUNC);
    fs.writeSync(f.fd, text);
    fs.closeSync(f);
  }
}