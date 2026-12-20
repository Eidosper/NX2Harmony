// The game page: SDL3's OpenHarmony XComponent (libraryname 'SDL3') loads libmain.so (the botwrecomp runtime) when the
// surface is created, and the runtime renders the game through Vulkan. Until the first frames arrive the loading screen
// covers it (bootStatus()). The on-screen controller (components/Controls, same design as the old nx2harmony backend)
// and physical controllers (GameControllerKit in ohos_pad.c) feed the game's Npad state through libbotwrecomp.so.
// The top pull tab / back gesture opens the game menu (continue, settings, touch controls, layout, look mode, home).
import botw from 'libbotwrecomp.so';
import { TextRequest, GamepadStatus, BootStatus } from 'libbotwrecomp.so';
import { common, Want } from '@kit.AbilityKit';
import { window } from '@kit.ArkUI';
import { hilog } from '@kit.PerformanceAnalysisKit';
import { PhoneControls } from '../components/Controls/PhoneControls';
import { BotwSettings } from '../components/Settings/SettingsModel';
import { SettingsPanel } from '../components/Settings/SettingsPanel';
import { LoadingOverlay, BootTracker, FRAMES_TO_SHOW } from '../components/Loading/LoadingOverlay';
import { GameMenu } from '../components/Menu/GameMenu';
import { screenLongSide, screenShortSide, runtimeGameVersion } from '../common/Device';
import { badge, icon } from '../common/Icons';
import { Ui, alpha } from '../common/Theme';
import { GameProfile } from '../common/GameProfile';
import { GameButton } from '../common/Widgets';

const KEYCODE_BUTTON_SELECT: number = 2311;   // a controller's Select / View: the Switch's Minus
const SWITCH_MINUS_BIT: number = 11;

@Entry
@Component
struct Game {
  private poll: number = -1;
  private bootPoll: number = -1;
  private controllers: number = 0;
  private tracker: BootTracker = new BootTracker();
  @State areaWidth: number = 0;
  @State areaHeight: number = 0;
  @State dualStick: boolean = false;
  @State standardPad: boolean = false;   // the Switch's own on-screen layout (setting touch_layout)
  @State showSettings: boolean = false;
  @State showCheats: boolean = false;
  @State cheats: boolean = false;
  @State menuOpen: boolean = false;
  @State touchMode: string = 'auto';   // auto: hidden while a controller is connected; show; hide
  @State settings: BotwSettings = new BotwSettings();
  @State touchShown: boolean = true;
  @State textAsk: TextRequest | undefined = undefined;
  @State textValue: string = '';
  @State loading: boolean = true;
  @State bootStep: number = 0;
  @State bootOverall: number = 0;
  @State bootAmount: string = '';
  @State bootElapsed: number = 0;

  private context(): common.UIAbilityContext {
    return this.getUIContext().getHostContext() as common.UIAbilityContext;
  }

  // The XComponent must span the whole panel: re-apply immersive full screen on this page (navigating from the
  // launcher and SDL creating its window reset the system bars, which shrank the surface to 2442x939 on the phone).
  private async configureWindow(): Promise<void> {
    try {
      const win = await window.getLastWindow(this.context());
      await win.setWindowLayoutFullScreen(true);
      await win.setSpecificSystemBarEnabled('status', false);
      await win.setSpecificSystemBarEnabled('navigationIndicator', false);
    } catch (e) {
      hilog.error(0x4D47, 'NGGame', 'window configuration: %{public}s', String(e));
    }
  }

  // Settings apply at the next start: save them (settings.json + botwrecompandroid.ini + botwrecomp_launcher.ini) and
  // restart the app straight back into this page.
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

  private goHome(): void {
    this.getUIContext().showAlertDialog({
      title: '回到启动页？',
      message: '游戏会关闭，没存档的进度会丢失。',
      primaryButton: { value: '取消', action: () => {} },
      secondaryButton: { value: '回到启动页', action: () => {
        const context = this.context();
        try {
          const want: Want = { bundleName: context.abilityInfo.bundleName, abilityName: context.abilityInfo.name,
            parameters: { 'view': 'launcher' } };
          context.getApplicationContext().restartApp(want);
        } catch (e) {
          hilog.error(0x4D47, 'NGGame', 'back to the launcher: %{public}s', String(e));
        }
      } }
    });
  }

  private updateTouch(): void {
    this.touchShown = this.touchMode === 'show' ||
      (this.touchMode === 'auto' && (this.controllers === 0 || this.settings.get('touch_mode') === 'always'));
  }

  // Once a second: the on-screen controls hide while a controller is connected (touchMode auto).
  private checkControllers(): void {
    const status: GamepadStatus = botw.gamepadStatus();
    const n = Math.max(0, status.count);
    if (n > 0 && this.controllers === 0) {
      this.getUIContext().getPromptAction().showToast({ message: '已连接手柄' + (status.name.length > 0 ? '：' + status.name : '') });
    } else if (n === 0 && this.controllers > 0) {
      this.getUIContext().getPromptAction().showToast({ message: '手柄已断开' });
    }
    this.controllers = n;
    this.updateTouch();
  }

  // Four times a second until the first picture: the loading screen's stage and progress.
  private checkBoot(): void {
    const s: BootStatus = botw.bootStatus();
    this.tracker.update(s);
    this.bootStep = this.tracker.step;
    this.bootOverall = this.tracker.overall;
    this.bootAmount = this.tracker.amount;
    this.bootElapsed = this.tracker.elapsed;
    if (s.frames >= FRAMES_TO_SHOW) {   // the game draws black frames for a moment before its own screens
      if (this.bootPoll >= 0) clearInterval(this.bootPoll);
      this.bootPoll = -1;
      this.configureWindow();
      this.getUIContext().animateTo({ duration: 450, curve: Curve.EaseOut }, () => { this.loading = false; });
    }
  }

  aboutToAppear(): void {
    const context = this.context();
    const filesDir = context.filesDir;
    this.configureWindow();
    this.settings = BotwSettings.load(filesDir);
    // Make sure the runtime files reflect the current shell settings before libmain.so loads with the XComponent.
    try { this.settings.save(filesDir, screenLongSide(), screenShortSide()); } catch (e) {
      hilog.error(0x4D47, 'NGGame', 'save settings before start: %{public}s', String(e));
    }
    this.standardPad = this.settings.get('touch_layout') === 'standard';
    this.dualStick = this.settings.get('look_mode') === 'dualstick';
    this.cheats = this.settings.get('cheats') === 'on';
    this.touchMode = this.settings.get('touch_mode') === 'always' ? 'show' : 'auto';
    hilog.info(0x4D47, 'NGGame', 'start: %{public}s', botw.start(filesDir));
    botw.onTextInput((req: TextRequest) => {
      this.textValue = req.initial;
      this.textAsk = req;
    });
    this.poll = setInterval(() => { this.checkControllers(); }, 1000);
    this.bootPoll = setInterval(() => { this.checkBoot(); }, 250);
    this.checkBoot();
  }

  aboutToDisappear(): void {
    if (this.poll >= 0) clearInterval(this.poll);
    if (this.bootPoll >= 0) clearInterval(this.bootPoll);
    if (this.textAsk !== undefined) botw.textInputDone(this.textAsk.serial, null);
  }

  onPageShow(): void { botw.setForeground(true); }

  onPageHide(): void { botw.setForeground(false); }

  // The back gesture opens and closes the game menu; it never leaves the game by itself.
  onBackPress(): boolean {
    if (this.showCheats) {
      this.showCheats = false;
    } else if (this.showSettings) {
      this.showSettings = false;
    } else {
      this.menuOpen = !this.menuOpen;
    }
    return true;
  }

  private answerText(text: string | null): void {
    if (this.textAsk === undefined) return;
    botw.textInputDone(this.textAsk.serial, text);
    this.textAsk = undefined;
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
      // SDL3's OpenHarmony backend owns this surface and dlopen()s libmain.so (the botwrecomp runtime) when it is created.
      XComponent({ id: 'SDL_XComponent', type: XComponentType.SURFACE, libraryname: 'SDL3' })
        .width('100%')
        .height('100%')
        .focusable(true)
        .defaultFocus(true)
      if (this.loading) {
        LoadingOverlay({ step: this.bootStep, overall: this.bootOverall, amount: this.bootAmount, elapsed: this.bootElapsed })
          .transition(TransitionEffect.OPACITY)
      }
      if (this.areaWidth > 0 && this.areaHeight > 0) {
        if (this.touchShown && !this.loading) {
          PhoneControls({ areaWidth: this.areaWidth, areaHeight: this.areaHeight, dualStick: this.dualStick,
            standard: this.standardPad })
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
        .responseRegion({ x: -14, y: 0, width: 92, height: 34 })
        .onClick(() => { this.menuOpen = true; })
        .accessibilityText('游戏菜单')
      }
      if (this.menuOpen) {
        GameMenu({ touchMode: this.touchMode, dualStick: this.dualStick, standard: this.standardPad, cheats: this.cheats,
          onResume: () => { this.menuOpen = false; },
          onSettings: () => {
            this.settings = BotwSettings.load(this.context().filesDir);
            this.menuOpen = false;
            this.showSettings = true;
          },
          onTouchMode: () => {
            this.touchMode = this.touchMode === 'auto' ? 'show' : this.touchMode === 'show' ? 'hide' : 'auto';
            this.updateTouch();
          },
          onToggleLook: () => {
            this.dualStick = !this.dualStick;
            this.settings.set('look_mode', this.dualStick ? 'dualstick' : 'swipe');
            try { this.settings.save(this.context().filesDir, screenLongSide(), screenShortSide()); } catch (e) {
              hilog.error(0x4D47, 'NGGame', 'save look mode: %{public}s', String(e));
            }
          },
          onLayout: () => {
            this.standardPad = !this.standardPad;
            this.settings.set('touch_layout', this.standardPad ? 'standard' : 'custom');
            try {
              this.settings.save(this.context().filesDir, screenLongSide(), screenShortSide());   // kept for the next start
            } catch (e) {
              hilog.error(0x4D47, 'NGGame', 'save the layout: %{public}s', String(e));
            }
          },
          onCheats: () => { this.menuOpen = false; this.showCheats = true; },
          onHome: () => { this.goHome(); } })
      }
      if (this.showCheats) {
        Stack() {
          Column().width('100%').height('100%').backgroundColor('#A6000000').onClick(() => { this.showCheats = false; })
          Column() {
            Row() {
              Image(badge('sparkle')).width(34).height(34).margin({ right: 10 })
              Column() {
                Text('作 弊 器').fontSize(11).fontWeight(FontWeight.Bolder).fontColor(GameProfile.accent)
                Text('阶段三占位').fontSize(18).fontWeight(FontWeight.Bolder).fontColor(Ui.text)
              }.alignItems(HorizontalAlign.Start).layoutWeight(1)
              Stack() {
                Image(icon('close')).width(16).height(16).fillColor(Ui.text2)
              }.width(36).height(36).borderRadius(18).backgroundColor(alpha(Ui.card2, 0.9))
              .onClick(() => { this.showCheats = false; })
            }.width('100%')
            Text('作弊功能将在阶段三接入，当前先留白。').fontSize(14).fontColor(Ui.text2).margin({ top: 14 })
            Text('打开「开启作弊」后可从游戏内下拉菜单第三排中间、视角操作后直接打开此页。').fontSize(11)
              .fontColor(Ui.text3).margin({ top: 8 })
            Row() {
              GameButton({ label: '关闭', primary: true, onTap: () => { this.showCheats = false; } })
            }.width('100%').justifyContent(FlexAlign.End).margin({ top: 16 })
          }
          .width(560)
          .padding(18)
          .borderRadius({ topLeft: 24, bottomRight: 24, topRight: 8, bottomLeft: 8 })
          .backgroundColor(alpha(Ui.bg2, 0.97))
          .border({ width: 1.5, color: alpha(GameProfile.accent, 0.55) })
          .shadow({ radius: 36, color: alpha(GameProfile.accent, 0.25) })
        }.width('100%').height('100%')
      }
      if (this.showSettings) {
        Stack() {
          Column().width('100%').height('100%').backgroundColor('#A6000000')
          Column() {
            SettingsPanel({ settings: $settings, gameVersion: runtimeGameVersion(), applyLabel: '应用并重启',
              onApply: () => { this.applySettings(); }, onClose: () => { this.showSettings = false; } })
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
    .onKeyEvent((event: KeyEvent) => {
      if (event.keyCode === KEYCODE_BUTTON_SELECT && (event.type === KeyType.Down || event.type === KeyType.Up)) {
        botw.setPadKey(SWITCH_MINUS_BIT, event.type === KeyType.Down);
        event.stopPropagation();
      }
    })
    .onAreaChange((_old: Area, area: Area) => {
      this.areaWidth = Number(area.width);
      this.areaHeight = Number(area.height);
    })
  }
}