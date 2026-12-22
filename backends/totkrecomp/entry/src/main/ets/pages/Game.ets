// The TOTKDroid OHOS runtime (libmain.so) in a full-screen SDL3 XComponent: SDL3 loads libmain.so when the surface is
// created and calls its SDL_main, which creates the Vulkan window on the XComponent surface. Until the game shows its
// first picture the loading screen covers it (bootStatus()). The on-screen controls (components/Controls) and any
// physical controller feed the game's controller; the game menu (the small tab at the top centre, or the back gesture)
// continues, opens the settings, sets the on-screen keys (auto: hidden while a controller is connected) and the camera
// control, or goes back to the start page. The game's keyboard requests open a text dialog here.
// Launch from a PC: aa start ... --ps view game.
import totk from 'libtotkrecomp.so';
import { TextRequest, GamepadStatus, BootStatus, PerfStats } from 'libtotkrecomp.so';
import { common, Want } from '@kit.AbilityKit';
import { window } from '@kit.ArkUI';
import { hilog } from '@kit.PerformanceAnalysisKit';
import { PhoneControls } from '../components/Controls/PhoneControls';
import { TotkSettings, capabilityClampNotice } from '../components/Settings/SettingsModel';
import { SettingsPanel } from '../components/Settings/SettingsPanel';
import { CheatsPanel } from '../components/Cheats/CheatsPanel';
import { LoadingOverlay, BootTracker, FRAMES_TO_SHOW } from '../components/Loading/LoadingOverlay';
import { GameMenu } from '../components/Menu/GameMenu';
import { screenLongSide, screenShortSide, screenMaxRefreshHz, runtimeGameVersion, logDisplayHdr, logDisplayRefresh } from '../common/Device';
import { icon } from '../common/Icons';
import { Ui, alpha } from '../common/Theme';
import { GameProfile } from '../common/GameProfile';
import { GameButton } from '../common/Widgets';

const KEYCODE_BUTTON_SELECT: number = 2311;   // a controller's Select / View: the Switch's Minus
const SWITCH_MINUS_BIT: number = 11;
const GAME_SURFACE_ID: string = 'totk_game_surface';

@Entry
@Component
struct Game {
  private poll: number = -1;
  private bootPoll: number = -1;
  private perfPoll: number = -1;
  private controllers: number = 0;
  private tracker: BootTracker = new BootTracker();
  @State areaWidth: number = 0;
  @State areaHeight: number = 0;
  @State dualStick: boolean = false;
  @State standardPad: boolean = false;   // the Switch's own on-screen layout (setting touch_layout)
  @State padScale: number = 1.0;
  @State padCustomEnabled: boolean = false;
  @State padCustom: string = '';
  @State padEditMode: boolean = false;
  @State perfSolid: boolean = false;
  private perfSolidTimer: number = -1;
  @State showSettings: boolean = false;
  @State showCheats: boolean = false;
  @State cheatActive: number = 0;
  @State menuOpen: boolean = false;
  @State settingsGroup: string = '性能';
  @State settingsFocusTick: number = 0;
  @State touchMode: string = 'auto';   // auto: hidden while a controller is connected; show; hide
  @State settings: TotkSettings = new TotkSettings();
  @State touchShown: boolean = true;
  @State textAsk: TextRequest | undefined = undefined;
  @State textValue: string = '';
  @State loading: boolean = true;
  @State bootStep: number = 0;
  @State bootOverall: number = 0;
  @State bootAmount: string = '';
  @State bootElapsed: number = 0;
  @State perfShown: boolean = false;
  @State perfText: string = '';
  private foreground: boolean = true;
  private surfaceCtrl: XComponentController = new XComponentController();

  // The native surface display area must cover the whole panel (px, relative to the XComponent). In immersive
  // full-screen layouts ArkUI's default surface rect can stay at a smaller safe-area box; then a display-scaled
  // swapchain is shown in only that box (top-left, large black borders) instead of being stretched to the screen.
  private fitSurfaceRect(): void {
    try {
      const w: number = screenLongSide();
      const h: number = screenShortSide();
      if (w <= 0 || h <= 0) return;
      this.surfaceCtrl.setXComponentSurfaceRect({ offsetX: 0, offsetY: 0, surfaceWidth: w, surfaceHeight: h });
      const r = this.surfaceCtrl.getXComponentSurfaceRect();
      hilog.info(0x4D47, 'NGGame', 'surface rect: %{public}s,%{public}s %{public}sx%{public}s (panel %{public}dx%{public}d)',
        String(r.offsetX ?? 0), String(r.offsetY ?? 0), String(r.surfaceWidth), String(r.surfaceHeight), w, h);
    } catch (e) {
      hilog.error(0x4D47, 'NGGame', 'set surface rect: %{public}s', String(e));
    }
  }

  private context(): common.UIAbilityContext {
    return this.getUIContext().getHostContext() as common.UIAbilityContext;
  }

  // HarmonyOS also turns controller presses into ArkUI key/focus events. The physical pad is read directly by the
  // runtime (ohos_pad.c), so the ArkUI overlay must never keep key focus: only the SDL XComponent is a focus target
  // during play. Overlays stay touch-only and focus is moved back here after loading/panels/dialogs close.
  private requestGameFocus(): void {
    try {
      this.getUIContext().getFocusController().requestFocus(GAME_SURFACE_ID);
    } catch (e) {
      hilog.warn(0x4D47, 'NGGame', 'request game focus: %{public}s', String(e));
    }
  }

  private focusGameSoon(): void {
    setTimeout(() => { this.requestGameFocus(); }, 80);
  }

  private keepGameFocus(): void {
    if (!this.foreground || this.loading || this.menuOpen || this.showSettings || this.showCheats ||
      this.padEditMode || this.textAsk !== undefined) return;
    this.requestGameFocus();
  }

  // The XComponent must span the whole panel: SDL creates its native window when the XComponent is ready and that
  // resets the system bars, shrinking the surface. Re-apply the immersive layout on this page as well.
  private async configureWindow(): Promise<void> {
    try {
      const win = await window.getLastWindow(this.context());
      await win.setWindowLayoutFullScreen(true);
      await win.setSpecificSystemBarEnabled('status', false);
      await win.setSpecificSystemBarEnabled('navigationIndicator', false);
    } catch (e) {
      hilog.error(0x4D47, 'NGGame', 'game window configuration: %{public}s', String(e));
    }
  }

  // Settings are saved for the next start; restart straight back into this page.
  private applySettings(): void {
    const context = this.context();
    try {
      this.settings.save(context.filesDir, screenLongSide(), screenShortSide());
      const want: Want = { bundleName: context.abilityInfo.bundleName, abilityName: context.abilityInfo.name,
        parameters: { 'view': 'game' } };
      context.getApplicationContext().restartApp(want);
    } catch (e) {
      hilog.error(0x4D47, 'NGGame', 'apply settings: %{public}s', String(e));
    }
  }

  // ArkTS-only controls (pad layout / size / look mode / touch controls / perf overlay) and the live HDR tuning
  // (the runtime reloads the ini mtime within ~0.5 s) take effect immediately without restarting the game.
  private applySettingsHot(): void {
    const context = this.context();
    try {
      this.settings.save(context.filesDir, screenLongSide(), screenShortSide());
      this.applySettingsToUi();
      const msg = capabilityClampNotice();
      this.getUIContext().getPromptAction().showToast({ message: msg.length > 0 ? '已应用（部分能力回退：' + msg + '）' : '已应用（无需重启）' });
      this.showSettings = false;
      this.focusGameSoon();
    } catch (e) {
      hilog.error(0x4D47, 'NGGame', 'apply settings hot: %{public}s', String(e));
    }
  }

  private applySettingsToUi(): void {
    this.standardPad = this.settings.get('touch_layout') === 'standard';
    this.dualStick = this.settings.get('look_mode') === 'dualstick';
    const ps = Number(this.settings.get('pad_size'));
    this.padScale = isNaN(ps) || ps <= 0 ? 1.0 : Math.max(0.7, Math.min(1.4, ps / 100));
    this.padCustomEnabled = this.settings.get('pad_layout') === 'custom';
    this.padCustom = this.settings.get('pad_layout_custom');
    this.updateTouch();
    const wantPerf = this.settings.get('perf_overlay') === '1';
    if (wantPerf !== this.perfShown) {
      this.perfShown = wantPerf;
      if (wantPerf && this.perfPoll < 0) {
        this.perfPoll = setInterval(() => { this.checkPerf(); }, 500);
        this.checkPerf();
      } else if (!wantPerf && this.perfPoll >= 0) {
        clearInterval(this.perfPoll);
        this.perfPoll = -1;
      }
    }
    if (wantPerf) this.checkPerf();
  }

  private persistSettings(): void {
    try {
      this.settings.save(this.context().filesDir, screenLongSide(), screenShortSide());
    } catch (e) {
      hilog.error(0x4D47, 'NGGame', 'save settings: %{public}s', String(e));
    }
  }

  private clearPerfSolidTimer(): void {
    if (this.perfSolidTimer >= 0) {
      clearTimeout(this.perfSolidTimer);
      this.perfSolidTimer = -1;
    }
  }

  private tapPerfOverlay(): void {
    if (this.settings.get('overlay_auto_transparent') !== 'on') return;
    this.perfSolid = true;
    this.clearPerfSolidTimer();
    this.perfSolidTimer = setTimeout(() => {
      this.perfSolid = false;
      this.perfSolidTimer = -1;
    }, 4000);
  }

  private goHome(): void {
    this.getUIContext().showAlertDialog({
      title: '回到启动页？',
      message: '游戏会关闭，没存档的进度会丢失。',
      primaryButton: { value: '取消', action: () => {} },
      secondaryButton: { value: '回到启动页', action: () => {
        const context = this.context();
        try {
          const want: Want = { bundleName: context.abilityInfo.bundleName, abilityName: context.abilityInfo.name };
          context.getApplicationContext().restartApp(want);
        } catch (e) {
          hilog.error(0x4D47, 'NGGame', 'back to the launcher: %{public}s', String(e));
        }
      } }
    });
  }

  private updateTouch(): void {
    this.touchShown = this.touchMode === 'show' ||
      (this.touchMode === 'auto' && (this.controllers === 0 || this.settings.get('touch_controls') === 'always'));
  }

  // Once a second: the on-screen controls hide while a controller is connected (touchMode auto).
  private checkControllers(): void {
    const status: GamepadStatus = totk.gamepadStatus();
    const n = Math.max(0, status.count);
    if (n > 0 && this.controllers === 0) {
      this.getUIContext().getPromptAction().showToast({ message: '已连接手柄' + (status.name.length > 0 ? '：' + status.name : '') });
    } else if (n === 0 && this.controllers > 0) {
      this.getUIContext().getPromptAction().showToast({ message: '手柄已断开' });
    }
    this.controllers = n;
    this.updateTouch();
  }

  // Keeps the pause menu's "N 项开启" badge in sync with the live cheat VM without polling while a panel is open.
  private refreshCheatBadge(): void {
    if (this.showCheats || this.showSettings) return;
    const n = Math.max(0, Math.round(totk.cheatActive()));
    if (n !== this.cheatActive) this.cheatActive = n;
  }

  // Four times a second until the first picture: the loading screen's stage and progress.
  private checkBoot(): void {
    const s: BootStatus = totk.bootStatus();
    this.tracker.update(s);
    this.bootStep = this.tracker.step;
    this.bootOverall = this.tracker.overall;
    this.bootAmount = this.tracker.amount;
    this.bootElapsed = this.tracker.elapsed;
    if (s.frames >= FRAMES_TO_SHOW) {   // the game draws black frames for a moment before its own screens
      if (this.bootPoll >= 0) { clearInterval(this.bootPoll); this.bootPoll = -1; }
      this.configureWindow();
      this.fitSurfaceRect();
      this.getUIContext().animateTo({ duration: 450, curve: Curve.EaseOut }, () => { this.loading = false; });
      this.focusGameSoon();
    }
  }

  // Twice a second when the performance overlay is enabled: the runtime's counters, no rendering-path work.
  private checkPerf(): void {
    const p: PerfStats = totk.perfStats();
    const ft: number = p.fps > 0 ? 1000 / p.fps : 0;
    const gpu: string = p.gpuMs >= 0 ? p.gpuMs.toFixed(1) + ' ms' : '--';
    const cpu: string = p.asyncOn ? 'vk-render ' + p.workMs.toFixed(1) + ' ms (cpu ' + p.cpuMs.toFixed(1) + ')'
      : '同步转译（异步关）';
    const compact: boolean = this.settings.get('overlay') === 'compact';
    if (compact) {
      this.perfText = p.fps.toFixed(0) + ' FPS · ' + ft.toFixed(1) + ' ms · GPU ' + gpu;
    } else {
      this.perfText = p.fps.toFixed(0) + ' FPS · ' + ft.toFixed(1) + ' ms · ' + (p.nativeOn ? '原生' : '静态') + '\n' + cpu + '\nGPU ' + gpu +
        ' · 动态分辨率 ×' + p.dyn.toFixed(2) + '\n帧 ' + p.frames.toFixed(0);
    }
  }

  aboutToAppear(): void {
    const context = this.context();
    this.configureWindow();
    try {
      logDisplayHdr('game-before-start');
      logDisplayRefresh('game-before-start');
      totk.setDisplayMaxHz(screenMaxRefreshHz());
    } catch (e) {
      hilog.error(0x4D47, 'NGGame', 'display probe before start: %{public}s', String(e));
    }
    this.settings = TotkSettings.load(context.filesDir);
    this.applySettingsToUi();
    hilog.info(0x4D47, 'NGGame', 'start: %{public}s', totk.start(context.filesDir));
    totk.onTextInput((req: TextRequest) => {
      this.textValue = req.initial;
      this.textAsk = req;
    });
    this.poll = setInterval(() => { this.checkControllers(); this.refreshCheatBadge(); this.keepGameFocus(); }, 1000);
    this.bootPoll = setInterval(() => { this.checkBoot(); }, 250);
    this.checkBoot();
    if (this.perfShown && this.perfPoll < 0) {
      this.perfPoll = setInterval(() => { this.checkPerf(); }, 500);
      this.checkPerf();
    }
  }

  aboutToDisappear(): void {
    if (this.poll >= 0) clearInterval(this.poll);
    if (this.bootPoll >= 0) clearInterval(this.bootPoll);
    if (this.perfPoll >= 0) clearInterval(this.perfPoll);
    this.clearPerfSolidTimer();
    if (this.textAsk !== undefined) totk.textInputDone(this.textAsk.serial, null);
  }

  onPageShow(): void {
    this.foreground = true;
    // Don't call configureWindow() again here: it runs after the XComponent surface exists, and re-applying
    // setWindowLayoutFullScreen() at that point makes ArkUI re-layout the live surface to a smaller safe-area box
    // (top-left 2124x1488 on the 3184x2232 panel) instead of the full screen. BOTW's page doesn't re-apply it either.
    totk.setForeground(true);
    this.focusGameSoon();
  }

  onPageHide(): void {
    this.foreground = false;
    totk.setForeground(false);
  }

  // The back gesture opens and closes the game menu; it never leaves the game by itself.
  onBackPress(): boolean {
    if (this.showCheats) {
      this.showCheats = false;
      this.cheatActive = Math.max(0, Math.round(totk.cheatActive()));
      this.focusGameSoon();
    } else if (this.showSettings) {
      this.showSettings = false;
      this.focusGameSoon();
    } else {
      this.menuOpen = !this.menuOpen;
      if (!this.menuOpen) this.focusGameSoon();
    }
    return true;
  }

  private answerText(text: string | null): void {
    if (this.textAsk === undefined) return;
    totk.textInputDone(this.textAsk.serial, text);
    this.textAsk = undefined;
    this.focusGameSoon();
  }

  @Builder
  private textDialog(req: TextRequest) {
    Column() {
      Text(req.prompt.length > 0 ? req.prompt : '输入文字').fontSize(17).fontWeight(FontWeight.Bolder).fontColor(Ui.text)
        .margin({ bottom: 12 })
      TextInput({ text: this.textValue, placeholder: req.maxLength > 0 ? '最多 ' + req.maxLength + ' 个字' : '' })
        .type(req.digitsOnly ? InputType.Number : req.secure ? InputType.Password : InputType.Normal)
        .maxLength(req.maxLength > 0 ? req.maxLength : 500)
        .defaultFocus(true)
        .backgroundColor(Ui.card2)
        .fontColor(Ui.text)
        .onChange((v: string) => { this.textValue = v; })
        .onSubmit(() => { if (this.textValue.length >= req.minLength) this.answerText(this.textValue); })
      Row() {
        GameButton({ label: '取消', onTap: () => { this.answerText(null); } }).margin({ right: 12 })
        GameButton({ label: '确定', badgeName: 'check', primary: true, active: this.textValue.length >= req.minLength,
          onTap: () => { this.answerText(this.textValue); } })
      }.margin({ top: 14 })
    }
    .width('56%')
    .padding(18)
    .backgroundColor(alpha(Ui.bg2, 0.96))
    .borderRadius({ topLeft: 22, bottomRight: 22, topRight: 8, bottomLeft: 8 })
    .border({ width: 1.5, color: alpha(GameProfile.accent, 0.5) })
    .alignItems(HorizontalAlign.End)
  }

  build() {
    Stack() {
      XComponent({ id: 'SDL_XComponent', type: XComponentType.SURFACE, libraryname: 'SDL3', controller: this.surfaceCtrl })
        .id(GAME_SURFACE_ID)
        .width('100%')
        .height('100%')
        .onLoad(() => { this.fitSurfaceRect(); })
        .focusable(true)
        .defaultFocus(true)
        .onBlur(() => {
          if (this.foreground && !this.loading && !this.menuOpen && !this.showSettings && !this.showCheats &&
            !this.padEditMode && this.textAsk === undefined) {
            setTimeout(() => { this.keepGameFocus(); }, 0);
          }
        })
        // Consume every key on the game surface: gamepad presses are read directly by the runtime and must not drive
        // ArkUI focus navigation or activate overlay nodes. Select has no GameControllerKit monitor, so it stays here.
        .onKeyEvent((event: KeyEvent): boolean => {
          if (event.keyCode === KEYCODE_BUTTON_SELECT && (event.type === KeyType.Down || event.type === KeyType.Up)) {
            totk.setPadKey(SWITCH_MINUS_BIT, event.type === KeyType.Down);
          }
          return true;
        })
      if (this.loading) {
        LoadingOverlay({ step: this.bootStep, overall: this.bootOverall, amount: this.bootAmount, elapsed: this.bootElapsed })
          .transition(TransitionEffect.OPACITY)
      }
      if (this.perfShown && !this.loading && this.perfText.length > 0) {
        Text(this.perfText)
          .fontSize(11)
          .lineHeight(15)
          .fontColor('#F2FFFFFF')
          .padding({ left: 8, right: 8, top: 6, bottom: 6 })
          .backgroundColor('#99000000')
          .borderRadius(6)
          .opacity(this.settings.get('overlay_auto_transparent') === 'on' &&
            !this.perfSolid && !this.padEditMode ? 0.7 : 1.0)
          .position({ x: 10, y: 46 })
          .focusable(false)
          .hitTestBehavior(this.settings.get('overlay_auto_transparent') === 'on' && !this.padEditMode
            ? HitTestMode.Default : HitTestMode.None)
          .onClick(() => { this.tapPerfOverlay(); })
      }
      if (this.areaWidth > 0 && this.areaHeight > 0) {
        if ((this.touchShown || this.padEditMode) && !this.loading) {
          PhoneControls({ areaWidth: this.areaWidth, areaHeight: this.areaHeight, dualStick: this.dualStick,
            standard: this.standardPad, padScale: this.padScale,
            customPositions: this.padCustomEnabled || this.padEditMode ? this.padCustom : '',
            editMode: this.padEditMode,
            onCustomMove: (data: string) => {
              this.padCustom = data;
              this.settings.set('pad_layout_custom', data);
            } })
            .position({ x: 0, y: 0 })
        }
        // the game menu's pull tab: small and faint at the top centre, out of the keys' way; its touch area is larger
        Stack() {
          Image(icon('dpad_down')).width(11).height(11).fillColor(Ui.text)
        }
        .width(64).height(15)
        .borderRadius({ bottomLeft: 10, bottomRight: 10 })
        .backgroundColor(alpha(Ui.bg2, 0.6))
        .border({ width: { left: 1, right: 1, bottom: 1.5 }, color: alpha(GameProfile.accent, 0.7) })
        .opacity(0.55)
        .position({ x: (this.areaWidth - 64) / 2, y: 0 })
        .focusable(false)
        .responseRegion({ x: -14, y: 0, width: 92, height: 34 })
        .onClick(() => { this.menuOpen = true; })
        .accessibilityText('游戏菜单')
      }
      // Rendered after PhoneControls and at the bottom centre so its buttons are above the key layer and
      // do not cover the top key row. Without this order the full-screen phone-controls layer ate taps on 完成.
      if (this.padEditMode) {
        Row() {
          Text('拖动虚拟按键调整位置').fontSize(12).fontColor(Ui.text).layoutWeight(1)
          GameButton({ label: '重置位置', onTap: () => {
            this.padCustom = '';
            this.settings.set('pad_layout_custom', '');
          } }).margin({ right: 8 })
          GameButton({ label: '完成', badgeName: 'check', primary: true, onTap: () => {
            this.padEditMode = false;
            this.settings.set('pad_layout', 'custom');
            this.settings.set('pad_layout_custom', this.padCustom);
            this.padCustomEnabled = true;
            this.persistSettings();
            this.getUIContext().getPromptAction().showToast({ message: '按键位置已保存' });
            this.focusGameSoon();
          } })
        }
        .width('62%')
        .padding({ left: 14, right: 10, top: 4, bottom: 4 })
        .borderRadius({ topLeft: 12, topRight: 12, bottomLeft: 4, bottomRight: 4 })
        .backgroundColor(alpha(Ui.bg2, 0.94))
        .border({ width: 1, color: alpha(GameProfile.accent, 0.55) })
        .position({ x: this.areaWidth > 0 ? (this.areaWidth - this.areaWidth * 0.62) / 2 : 0,
          y: this.areaHeight > 0 ? this.areaHeight - 62 : 0 })
        .focusable(false)
        .zIndex(20)
      }
      if (this.menuOpen) {
        GameMenu({ touchMode: this.touchMode, dualStick: this.dualStick, standard: this.standardPad,
          cheatActive: this.cheatActive,
          onResume: () => { this.menuOpen = false; this.focusGameSoon(); },
          onSettings: () => {
            this.settings = TotkSettings.load(this.context().filesDir);
            this.menuOpen = false;
            this.showSettings = true;
            this.focusGameSoon();
          },
          onTouchMode: () => {
            this.touchMode = this.touchMode === 'auto' ? 'show' : this.touchMode === 'show' ? 'hide' : 'auto';
            this.updateTouch();
          },
          onToggleLook: () => {
            this.dualStick = !this.dualStick;
            this.settings.set('look_mode', this.dualStick ? 'dualstick' : 'swipe');
            this.persistSettings();
          },
          onLayout: () => {
            this.standardPad = !this.standardPad;
            this.settings.set('touch_layout', this.standardPad ? 'standard' : 'custom');
            this.persistSettings();
          },
          onEditPad: () => {
            this.menuOpen = false;
            this.padCustomEnabled = true;
            this.padEditMode = true;
            this.focusGameSoon();
          },
          onCheats: () => {
            this.menuOpen = false;
            this.showCheats = true;
            this.focusGameSoon();
          },
          onHome: () => { this.goHome(); } })
      }
      if (this.showSettings) {
        Stack() {
          Column().width('100%').height('100%').backgroundColor('#A6000000')
          Column() {
            SettingsPanel({ settings: $settings, gameVersion: runtimeGameVersion(), inGame: true,
              focusGroup: this.settingsGroup, focusTick: this.settingsFocusTick,
              onApply: () => { this.applySettings(); },
              onHotApply: () => { this.applySettingsHot(); },
              onClose: () => { this.showSettings = false; this.focusGameSoon(); } })
          }
          .width('88%').height('92%')
          .padding(14)
          .backgroundColor(alpha(Ui.bg2, 0.97))
          .borderRadius({ topLeft: 24, bottomRight: 24, topRight: 8, bottomLeft: 8 })
          .border({ width: 1.5, color: alpha(GameProfile.accent, 0.5) })
        }.width('100%').height('100%')
      }
      if (this.showCheats) {
        Stack() {
          Column().width('100%').height('100%').backgroundColor('#A6000000')
          Column() {
            CheatsPanel({
              onClose: () => {
                this.showCheats = false;
                this.cheatActive = Math.max(0, Math.round(totk.cheatActive()));
                this.focusGameSoon();
              }
            })
          }
          .width('88%').height('92%')
          .padding(14)
          .backgroundColor(alpha(Ui.bg2, 0.97))
          .borderRadius({ topLeft: 24, bottomRight: 24, topRight: 8, bottomLeft: 8 })
          .border({ width: 1.5, color: alpha(GameProfile.accent, 0.5) })
        }.width('100%').height('100%')
      }
      if (this.textAsk !== undefined) {
        this.textDialog(this.textAsk)
      }
    }
    .width('100%')
    .height('100%')
    .backgroundColor(Color.Black)
    .onAreaChange((_old: Area, area: Area) => {
      this.areaWidth = Number(area.width);
      this.areaHeight = Number(area.height);
      this.fitSurfaceRect();
    })
  }
}
