import { abilityAccessCtrl, UIAbility, Want, AbilityConstant } from '@kit.AbilityKit';
import { window } from '@kit.ArkUI';
import { hilog } from '@kit.PerformanceAnalysisKit';
import { i18n } from '@kit.LocalizationKit';
import { inputMethod } from '@kit.IMEKit';
import pointer from '@ohos.multimodalInput.pointer';
import sdl from 'libSDL3.so';
import totk from 'libtotkrecomp.so';
import { StartCrashDiagnostics, CollectCrashDiagnostics } from '../diagnostics/CrashDiagnostics';
import { TotkSettings } from '../components/Settings/SettingsModel';
import { screenLongSide, screenShortSide, screenMaxRefreshHz } from '../common/Device';
import display from '@ohos.display';

// The app opens on the launcher (pages/Index; SDL3's OHOS startup loads that page itself), unless a launch parameter
// asks for the game page directly:
//   --ps view game      open the game page directly
//   --ps command faults collect crash diagnostics into files/
export default class EntryAbility extends UIAbility {
  private wantGame: boolean = false;

  private setView(want: Want): void {
    const view = want.parameters?.view;
    this.wantGame = view === 'game';
    AppStorage.setOrCreate('totkView', view === 'game' ? 'game' : view === 'launcher' ? 'launcher' : '');
  }

  private dispatchCommand(want: Want): void {
    const command = want.parameters?.command;
    if (command === 'faults') {
      this.captureFaults(true);
      return;
    }
    if (command === 'start') {
      // Starts the runtime without the game page (log: files/android/totk-native.log).
      this.firstEnv();
      hilog.info(0x4D47, 'NGGame', 'start: %{public}s', totk.start(this.context.filesDir));
    }
  }

  // nx2h starts the app this way right after installing it. A first start has no env.txt yet (the settings page writes
  // it at 开始游戏), so the runtime would not know the screen and would not make the screen's layouts overlay folder
  // (romfs-patches-<W>x<H>) that nx2h pushes into: write the settings page's env.txt (its defaults and this screen's
  // sides) first. An env.txt already there stays as it is; without the screen's sides nothing is written.
  private firstEnv(): void {
    try {
      const w = screenLongSide();
      const h = screenShortSide();
      if (h > 0 && TotkSettings.saveIfNoEnv(this.context.filesDir, w, h)) {
        hilog.info(0x4D47, 'NGGame', 'first start: env.txt written for %{public}dx%{public}d', w, h);
      }
    } catch (e) {
      hilog.error(0x4D47, 'NGGame', 'first start env.txt: %{public}s', String(e));
    }
  }

  onCreate(want: Want, launchParam: AbilityConstant.LaunchParam): void {
    // SDL3's OpenHarmony startup chain: hand the ArkTS objects and this UIAbility to libSDL3.so so the XComponent
    // (libraryname 'SDL3') on the game page gets its surface callbacks and can dlopen libmain.so (totkrecomp runtime).
    try {
      sdl.provideArkTSObjects(this, abilityAccessCtrl.createAtManager(), i18n.System,
        pointer.setPointerVisibleSync, inputMethod.getController());
      hilog.info(0x4D47, 'NGGame', 'SDL ArkTS objects provided');
    } catch (e) {
      hilog.error(0x4D47, 'NGGame', 'provideArkTSObjects failed: %{public}s', String(e));
    }
    totk.setDisplayMaxHz(screenMaxRefreshHz());
    // HDR panel capability (ArkTS display.hdrFormats + BrightnessInfo headroom): pass to the runtime so
    // ohos_hdr.c can reject unsupported HDR/Vivid modes instead of guessing (mask bits: 1 HDR10, 2 Vivid, 4 HLG, 8 AIHDR).
    try {
      const d = display.getDefaultDisplaySync();
      let mask = 0;
      const formats = d.hdrFormats;
      if (formats) {
        for (let i = 0; i < formats.length; i++) {
          const f = formats[i];
          if (f === 2) mask |= 1;        // VIDEO_HDR10
          else if (f === 3) mask |= 2;   // VIDEO_HDR_VIVID
          else if (f === 1) mask |= 4;   // VIDEO_HLG
          else if (f === 8) mask |= 8;   // VIDEO_AIHDR
        }
      }
      let nits = 0;
      try {
        const bi = display.getBrightnessInfo(d.id);
        const peak = bi.sdrNits * bi.maxHeadroom;
        if (peak > 0) nits = Math.round(Math.min(peak, 20000));
      } catch (e2) { /* brightness info may be unsupported on some builds */ }
      totk.setDisplayHdrInfo(mask, nits);
      hilog.info(0x4D47, 'NGGame', 'display hdr formats=%{public}d mask=%{public}d nits=%{public}d',
        formats ? formats.length : -1, mask, nits);
    } catch (e) {
      hilog.warn(0x4D47, 'NGGame', 'display HDR probe failed: %{public}s', String(e));
    }
    try {
      totk.setOpenGtxInfo(this.context.abilityInfo.bundleName,
        totk.gameVersion(), screenLongSide(), screenShortSide());
    } catch (e) {
      hilog.warn(0x4D47, 'NGGame', 'setOpenGtxInfo failed: %{public}s', String(e));
    }
    this.setView(want);
    this.captureFaults(false);
    this.dispatchCommand(want);
  }

  private async captureFaults(explicit: boolean): Promise<void> {
    try {
      const result = explicit ? await CollectCrashDiagnostics(this.context.filesDir) :
        await StartCrashDiagnostics(this.context.filesDir);
      hilog.info(0x4D47, 'NGFaults', '%{public}s', result);
    } catch (error) {
      hilog.error(0x4D47, 'NGFaults', 'capture failed: %{public}s', String(error));
    }
  }

  onNewWant(want: Want, launchParam: AbilityConstant.LaunchParam): void {
    this.setView(want);
    this.dispatchCommand(want);
  }

  onWindowStageCreate(stage: window.WindowStage): void {
    this.configureWindow(stage);
  }

  // Landscape and immersive for every page (the launcher too, as a game launcher): full-screen layout, no status bar,
  // no navigation indicator; a swipe from the edge still brings them back for a moment.
  private async configureWindow(stage: window.WindowStage): Promise<void> {
    try {
      const main = stage.getMainWindowSync();
      await main.setPreferredOrientation(window.Orientation.LANDSCAPE);
      await main.setWindowLayoutFullScreen(true);
      await main.setSpecificSystemBarEnabled('status', false);
      await main.setSpecificSystemBarEnabled('navigationIndicator', false);
    } catch (error) {
      hilog.error(0x4D47, 'NGGame', 'window configuration: %{public}s', String(error));
    }
  }
}
