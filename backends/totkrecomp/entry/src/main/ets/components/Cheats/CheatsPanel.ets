// In-game cheats panel (pause menu -> 金手指): lists the Atmosphère-format cheats loaded by the runtime's cheat VM
// (overlay/runtime/cheatvm.c), toggles them live, and imports a .txt / .zip through the system picker into
// files/cheats/<build id>.txt. Every cheat is off by default and toggling off restores the original ARM64 words in
// reverse order. Code patches need the native ARM64 execution mode (设置 -> 性能 -> 原生代码执行, default on), because
// when static recompilation is explicitly selected the game's .text in guest memory is not what runs; the panel says so.
import { common } from '@kit.AbilityKit';
import { hilog } from '@kit.PerformanceAnalysisKit';
import totk from 'libtotkrecomp.so';
import { CheatItem, CheatState } from 'libtotkrecomp.so';
import { CheatsStore } from './CheatsStore';
import { Ui, alpha } from '../../common/Theme';
import { GameProfile } from '../../common/GameProfile';
import { GameButton } from '../../common/Widgets';
import { icon } from '../../common/Icons';

function emptyState(): CheatState {
  const s: CheatState = {
    runtime: false, loaded: false, count: 0, active: 0, file: '', folder: '', buildId: '277178b7dba1b6d4', items: []
  };
  return s;
}

@Component
export struct CheatsPanel {
  onClose: () => void = () => {};
  @State state: CheatState = emptyState();
  @State nativeOn: boolean = false;
  @State loading: boolean = true;
  @State importing: boolean = false;
  @State toggling: number = -1;
  @State message: string = '';
  @State failed: boolean = false;
  private reloadTimer: number = -1;

  aboutToAppear(): void {
    this.refresh();
  }

  aboutToDisappear(): void {
    if (this.reloadTimer >= 0) {
      clearTimeout(this.reloadTimer);
      this.reloadTimer = -1;
    }
  }

  private say(text: string, failed: boolean): void {
    this.message = text;
    this.failed = failed;
    if (failed) hilog.error(0x4D47, 'NGCheats', '%{public}s', text);
  }

  private refresh(): void {
    try {
      const s = JSON.parse(totk.cheatState()) as CheatState;
      this.state = s;
      try {
        this.nativeOn = totk.perfStats().nativeOn;
      } catch (e) {
        this.nativeOn = false;
      }
      if (!s.runtime) this.say('游戏运行时尚未就绪：请正常进入游戏后再打开金手指面板', true);
    } catch (e) {
      this.say('读取金手指状态失败：' + String(e), true);
      hilog.error(0x4D47, 'NGCheats', 'state: %{public}s', String(e));
    }
    this.loading = false;
  }

  private toggleCheat(item: CheatItem, on: boolean): void {
    if (this.toggling >= 0 || this.importing) return;
    this.toggling = item.i;
    try {
      const ok = totk.cheatSet(item.i, on);
      const want = on ? '开启' : '关闭';
      if (!ok) {
        this.say('无法' + want + '「' + item.name + '」：补丁地址可能与本运行时钩子冲突或代码页不可写；已保持原状', true);
      } else {
        this.say('已' + want + '「' + item.name + '」' + (on ? '（实时生效，关闭时自动还原原始代码）' : '（已还原原始代码）'), false);
      }
    } catch (e) {
      this.say('切换失败：' + String(e), true);
    }
    this.toggling = -1;
    this.refresh();
  }

  private disableAll(): void {
    if (this.importing) return;
    try {
      if (totk.cheatDisableAll()) {
        this.say('已关闭全部金手指并还原原始代码', false);
      } else {
        this.say('全部关闭失败（运行时未就绪）', true);
      }
    } catch (e) {
      this.say('全部关闭失败：' + String(e), true);
    }
    this.refresh();
  }

  private async importCheats(): Promise<void> {
    if (this.importing || this.toggling >= 0) return;
    this.importing = true;
    this.say('', false);
    try {
      const context = this.getUIContext().getHostContext() as common.UIAbilityContext;
      const bid = this.state.buildId.length >= 16 ? this.state.buildId.substring(0, 16) : '277178b7dba1b6d4';
      const store = new CheatsStore(context.filesDir, context.cacheDir, bid);
      const target = await store.pickAndImport(context);
      if (target.length === 0) {
        this.say('已取消', false);
      } else if (!totk.cheatReload()) {
        this.say('已复制金手指文件，但运行时未就绪，重启游戏后生效', true);
      } else {
        // cheatvm requests a reload and picks it up on the next present; wait a few frames, then read the new list.
        await new Promise<void>((resolve: () => void) => {
          this.reloadTimer = setTimeout(() => { this.reloadTimer = -1; resolve(); }, 400);
        });
        this.refresh();
        const n = Math.max(0, this.state.count);
        if (this.state.loaded) {
          this.say('已导入 ' + n + ' 项金手指（全部默认关闭，按需开启）', false);
        } else {
          this.say('文件已复制，但没有解析到金手指：请确认是 TotK 1.4.3 的 Atmosphère 格式 .txt（文件名 ' + bid + '.txt）', true);
        }
      }
    } catch (e) {
      this.say('导入失败：' + ((e as Error).message ?? String(e)), true);
      hilog.error(0x4D47, 'NGCheats', 'import: %{public}s', String(e));
    }
    this.importing = false;
  }

  @Builder
  private cheatRow(item: CheatItem, showSection: boolean) {
    Column() {
      if (showSection) {
        Text(item.section.length > 0 ? item.section : '未分组')
          .fontSize(12).fontWeight(FontWeight.Bolder).fontColor(GameProfile.accent)
          .margin({ top: 10, bottom: 4 })
      }
      Row() {
        Column() {
          Text(item.name).fontSize(13).fontWeight(FontWeight.Bold).fontColor(item.usable ? Ui.text : Ui.text3)
            .maxLines(2).textOverflow({ overflow: TextOverflow.Ellipsis })
          if (!item.usable) {
            Text(item.why.length > 0 ? '不可用：' + item.why : '当前不可用（存档版本不匹配或格式不完整）')
              .fontSize(10).fontColor(Ui.bad).maxLines(2).margin({ top: 2 })
          } else if (item.on) {
            Text('已开启 · 实时生效').fontSize(10).fontColor(Ui.ok).margin({ top: 2 })
          }
        }.layoutWeight(1).alignItems(HorizontalAlign.Start).margin({ right: 10 })
        Toggle({ type: ToggleType.Switch, isOn: item.on })
          .selectedColor(GameProfile.accent)
          .enabled(item.usable && !this.importing && this.toggling < 0)
          .onChange((isOn: boolean) => {
            if (isOn !== item.on) this.toggleCheat(item, isOn);
          })
      }
      .width('100%')
      .padding({ top: 6, bottom: 6 })
      .alignItems(VerticalAlign.Center)
      .border({ width: { bottom: 1 }, color: Ui.line })
    }.width('100%').alignItems(HorizontalAlign.Start)
  }

  build() {
    Column() {
      Row() {
        Stack() {
          Image(icon('close')).width(16).height(16).fillColor(Ui.text2)
        }.width(34).height(34).borderRadius(17).backgroundColor(alpha(Ui.card2, 0.9))
        .onClick(() => { if (!this.importing) this.onClose(); })
        Column() {
          Text('金手指（实时热补丁）').fontSize(15).fontWeight(FontWeight.Bolder).fontColor(Ui.text)
          Text('Atmosphère 格式 · 默认全部关闭 · 关闭时按逆序还原原始指令')
            .fontSize(10).fontColor(Ui.text3).margin({ top: 2 }).maxLines(1)
        }.alignItems(HorizontalAlign.Start).layoutWeight(1).margin({ left: 10 })
        if (this.state.loaded) {
          Text('已开 ' + this.state.active + ' / ' + this.state.count).fontSize(11).fontWeight(FontWeight.Bold)
            .fontColor(this.state.active > 0 ? Ui.ok : Ui.text3)
            .padding({ left: 8, right: 8, top: 4, bottom: 4 })
            .borderRadius(8).backgroundColor(alpha(Ui.card2, 0.9)).margin({ right: 8 })
          GameButton({ label: '全部关闭', badgeName: 'restore', active: this.state.active > 0 && !this.importing,
            onTap: () => { this.disableAll(); } })
        }
      }.width('100%').margin({ bottom: 6 })

      if (this.loading) {
        Column() {
          LoadingProgress().width(34).height(34).color(GameProfile.accent)
          Text('正在读取金手指列表…').fontSize(12).fontColor(Ui.text3).margin({ top: 8 })
        }.width('100%').layoutWeight(1).justifyContent(FlexAlign.Center)
      } else {
        if (this.state.runtime && !this.nativeOn) {
          Row() {
            Image(icon('warning')).width(18).height(18).fillColor('#FFB74D').margin({ right: 8 })
            Text('当前为静态重编译模式：金手指的 ARM64 代码补丁不会生效。请到 游戏暂停 → 游戏设置 → 性能 → 原生代码执行（实验） 选择「开」，应用并重新进入游戏后再开启金手指；静态模式只可能对纯内存数据写入有效。')
              .fontSize(11).fontColor('#FFD08A').layoutWeight(1)
          }
          .width('100%').padding(10).margin({ bottom: 6 })
          .borderRadius({ topLeft: 12, bottomRight: 12, topRight: 5, bottomLeft: 5 })
          .backgroundColor(alpha('#FF9800', 0.14)).border({ width: 1, color: alpha('#FFB74D', 0.5) })
        }

        Row({ space: 10 }) {
          GameButton({ label: this.state.loaded ? '更换金手指' : '导入金手指', badgeName: 'import',
            active: !this.importing && this.toggling < 0, onTap: () => { this.importCheats(); } })
          Text(this.state.loaded ? '文件：' + this.state.file : '未找到金手指文件')
            .fontSize(11).fontColor(Ui.text3).layoutWeight(1).maxLines(2).textOverflow({ overflow: TextOverflow.Ellipsis })
          if (this.importing) { LoadingProgress().width(24).height(24).color(GameProfile.accent) }
        }.width('100%').margin({ bottom: 4 })
        Text('支持 .txt 或 .zip（包内找 ' + this.state.buildId + '.txt，没有时若只有一个 .txt 也可）。导入会复制到应用沙箱 ' +
          (this.state.folder.length > 0 ? this.state.folder : 'files/cheats') +
          '，不会改动游戏数据；请使用带有 TotK 1.4.3 (build 277178b7dba1b6d4) 地址对应关系的金手指。' +
          '金手指文本不随应用内置；若文件地址对不上，列表会标明不可用原因。')
          .fontSize(10).fontColor(Ui.text3).margin({ bottom: 6 })

        if (this.message.length > 0) {
          Text(this.message).fontSize(12).fontWeight(FontWeight.Bold).fontColor(this.failed ? Ui.bad : Ui.ok)
            .margin({ bottom: 6 })
        }

        if (this.state.loaded && this.state.items.length > 0) {
          Scroll() {
            Column() {
              ForEach(this.state.items, (item: CheatItem, index: number) => {
                this.cheatRow(item, index === 0 || item.section !== this.state.items[index - 1].section)
              }, (item: CheatItem) => 'cheat:' + item.i + ':' + item.section + ':' + item.name + ':' + (item.on ? '1' : '0') +
                ':' + (item.usable ? '1' : '0'))
            }.width('100%').alignItems(HorizontalAlign.Start)
          }.layoutWeight(1).scrollBar(BarState.Off).align(Alignment.Top).edgeEffect(EdgeEffect.Spring)
        } else {
          Column() {
            Text(this.state.runtime ? '还没有加载金手指' : '运行时未就绪').fontSize(14).fontWeight(FontWeight.Bolder).fontColor(Ui.text)
            Text(this.state.runtime
              ? '点击「导入金手指」选择 TotK 1.4.3 对应的 .txt 或 .zip；导入后列表会出现在这里，全部默认关闭。'
              : '请从启动页进入游戏（看到画面）后再从游戏暂停菜单打开此面板。')
              .fontSize(12).fontColor(Ui.text3).margin({ top: 6 }).textAlign(TextAlign.Center)
          }.width('100%').layoutWeight(1).justifyContent(FlexAlign.Center)
        }
      }
    }
    .width('100%').height('100%')
    .alignItems(HorizontalAlign.Start)
  }
}