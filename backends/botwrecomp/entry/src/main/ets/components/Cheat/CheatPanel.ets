// In-game cheat panel: exposes the runtime's own 1.9.0 cheats (runtime/cheats.h, coop_cheats.inc) and Atmosphere
// cheat files (runtime/cheatvm.h) through libbotwrecomp.so. Nothing here edits the game image; toggles are runtime
// state and reset to off at every launch (same policy as the upstream Cheats page).
import botw from 'libbotwrecomp.so';
import { CheatItem, CheatVmEntry, CheatCatalogItem } from 'libbotwrecomp.so';
import { common } from '@kit.AbilityKit';
import { fileIo as fs, picker } from '@kit.CoreFileKit';
import { Ui, alpha } from '../../common/Theme';
import { GameProfile } from '../../common/GameProfile';
import { GameButton } from '../../common/Widgets';

function copyStream(fromFd: number, toFd: number): void {
  const buf = new ArrayBuffer(256 * 1024);
  for (;;) {
    const n = fs.readSync(fromFd, buf);
    if (n <= 0) break;
    fs.writeSync(toFd, buf, { length: n });
  }
}

const WEATHER_NAMES: string[] = ['自动', '晴天', '多云', '小雨', '大雨', '小雪', '大雪', '雷雨', '雷暴', '太阳雨'];
const WEATHER_VALUES: number[] = [-1, 0, 1, 2, 3, 4, 5, 6, 7, 8];
const CAT_NAMES: string[] = ['全部', '武器', '弓', '盾', '防具', '材料', '箭矢'];
const CAT_VALUES: number[] = [-1, 0, 1, 2, 3, 4, 5];
const TIME_CHOICES: string[] = ['00:00', '06:00', '12:00', '18:00'];
const TIME_VALUES: number[] = [0, 6, 12, 18];

@Component
export struct CheatPanel {
  @Prop inGame: boolean = true;
  onClose?: () => void;
  @State cheats: CheatItem[] = [];
  @State available: boolean = false;
  @State vmLoaded: boolean = false;
  @State vmFile: string = '';
  @State vmFolder: string = '';
  @State vmBuildId: string = '';
  @State vmMovedFrom: string = '';
  @State vmEntries: CheatVmEntry[] = [];
  @State status: string = '';
  @State importing: boolean = false;
  @State innerVersion: number = 0;
  // SavageWindRecomp-style direct modifiers
  @State catalog: CheatCatalogItem[] = [];
  @State catalogReady: boolean = false;
  @State rupeeText: string = '';
  @State heartText: string = '30';
  @State giveCount: string = '1';
  @State itemQuery: string = '';
  @State itemCat: number = -1;
  @State weatherSel: number = -1;
  @State actionStatus: string = '';
  private catalogTimer: number = -1;

  aboutToAppear(): void {
    this.refresh();
    this.catalogTimer = setInterval(() => { this.refreshCatalog(); }, 700);
    this.refreshCatalog();
  }

  aboutToDisappear(): void {
    if (this.catalogTimer >= 0) clearInterval(this.catalogTimer);
    this.catalogTimer = -1;
  }

  private refreshCatalog(): void {
    try {
      const c = botw.cheatCatalog();
      this.catalogReady = c.ready;
      if (c.ready) {
        this.catalog = c.items;
        if (this.catalogTimer >= 0) clearInterval(this.catalogTimer);
        this.catalogTimer = -1;
      }
    } catch (e) {
      this.catalogReady = false;
    }
  }

  private sendAction(what: number, arg: number, label: string): void {
    try {
      const ok = botw.cheatAction(what, arg);
      this.actionStatus = ok ? ('已发送：' + label + '（进入游戏世界后生效）') : ('未发送：' + label + '（参数无效或队列已满）');
      if (ok) this.getUIContext().getPromptAction().showToast({ message: label + ' 已发送' });
    } catch (e) {
      this.actionStatus = '发送失败：' + ((e as Error).message ?? String(e));
    }
  }

  private setRupees(): void {
    const v = parseInt(this.rupeeText);
    if (isNaN(v) || v < 0 || v > 999999) {
      this.actionStatus = '卢比范围 0–999999';
      return;
    }
    this.sendAction(1, v, '卢比设为 ' + v);
  }

  private setHearts(): void {
    const v = parseInt(this.heartText);
    if (isNaN(v) || v < 1 || v > 30) {
      this.actionStatus = '心心范围 1–30';
      return;
    }
    this.sendAction(2, v, '心心设为 ' + v + ' 颗');
  }

  private giveItem(it: CheatCatalogItem): void {
    let n = parseInt(this.giveCount);
    if (isNaN(n) || n < 1) n = 1;
    if (n > 999) n = 999;
    if (it.cat !== 4 && it.cat !== 5) n = 1;
    try {
      const ok = botw.cheatGive(it.actor, n);
      this.actionStatus = ok ? ('已发送：给予 ' + it.name + ' x' + n + '（进入游戏世界后生效）') :
        '未发送：物品名无效或队列已满';
      if (ok) this.getUIContext().getPromptAction().showToast({ message: '已发送：' + it.name });
    } catch (e) {
      this.actionStatus = '给予失败：' + ((e as Error).message ?? String(e));
    }
  }

  private visibleItems(): CheatCatalogItem[] {
    const q = this.itemQuery.trim().toLowerCase();
    const out: CheatCatalogItem[] = [];
    for (let i = 0; i < this.catalog.length; i++) {
      const it = this.catalog[i];
      if (this.itemCat >= 0 && it.cat !== this.itemCat) continue;
      if (q.length > 0 && it.name.toLowerCase().indexOf(q) < 0 && it.actor.toLowerCase().indexOf(q) < 0) continue;
      out.push(it);
      if (out.length >= 80) break;
    }
    return out;
  }

  private catCount(cat: number): number {
    if (cat < 0) return this.catalog.length;
    let n = 0;
    for (let i = 0; i < this.catalog.length; i++) if (this.catalog[i].cat === cat) n++;
    return n;
  }

  private refresh(): void {
    try {
      const r = botw.cheatList();
      this.available = r.available;
      this.cheats = r.cheats;
    } catch (e) {
      this.available = false;
      this.cheats = [];
    }
    try {
      const v = botw.cheatVmStatus();
      this.vmLoaded = v.loaded;
      this.vmFile = v.file;
      this.vmFolder = v.folder;
      this.vmBuildId = v.buildId;
      this.vmMovedFrom = v.movedFrom;
      this.vmEntries = v.entries;
    } catch (e) {
      this.vmLoaded = false;
      this.vmEntries = [];
    }
    this.innerVersion++;
  }

  private toggleCheat(c: CheatItem): void {
    try {
      botw.cheatSet(c.id, !c.on);
    } catch (e) {
      this.status = '切换失败：' + ((e as Error).message ?? String(e));
    }
    this.refresh();
  }

  private toggleVm(e: CheatVmEntry): void {
    try {
      botw.cheatVmSet(e.index, !e.on);
    } catch (err) {
      this.status = '切换作弊文件条目失败：' + ((err as Error).message ?? String(err));
    }
    this.refresh();
  }

  private reloadVm(): void {
    try {
      botw.cheatVmReload();
      this.status = '已重新读取作弊文件';
    } catch (e) {
      this.status = '重新读取失败：' + ((e as Error).message ?? String(e));
    }
    this.refresh();
  }

  private async importCheatFile(): Promise<void> {
    if (this.importing) return;
    if (this.vmBuildId.length === 0 || this.vmFolder.length === 0) {
      this.status = '请先进入游戏启动运行时，再导入作弊文件';
      return;
    }
    this.importing = true;
    try {
      const context = this.getUIContext().getHostContext() as common.UIAbilityContext;
      const options = new picker.DocumentSelectOptions();
      options.maxSelectNumber = 1;
      options.fileSuffixFilters = ['.txt'];
      const uris = await new picker.DocumentViewPicker(context).select(options);
      if (uris.length === 0) {
        this.status = '已取消选择';
        this.importing = false;
        return;
      }
      const size = fs.statSync(uris[0]).size;
      if (size <= 0) throw new Error('文件为空');
      if (size > 4 * 1024 * 1024) throw new Error('作弊文件过大（上限 4 MB）');
      if (!fs.accessSync(this.vmFolder)) fs.mkdirSync(this.vmFolder, true);
      const dst = this.vmFolder + '/' + this.vmBuildId + '.txt';
      const from = fs.openSync(uris[0], fs.OpenMode.READ_ONLY);
      const to = fs.openSync(dst, fs.OpenMode.WRITE_ONLY | fs.OpenMode.CREATE | fs.OpenMode.TRUNC);
      try {
        copyStream(from.fd, to.fd);
      } finally {
        fs.closeSync(from);
        fs.closeSync(to);
      }
      botw.cheatVmReload();
      this.status = '已导入并重新读取：' + this.vmBuildId + '.txt（所有条目默认关闭）';
      this.getUIContext().getPromptAction().showToast({ message: '作弊文件已导入' });
    } catch (e) {
      this.status = '导入失败：' + ((e as Error).message ?? String(e));
    }
    this.importing = false;
    this.refresh();
  }

  @Builder
  private sectionCard(title: string, subtitle: string) {
    Row() {
      Text(title).fontSize(14).fontWeight(FontWeight.Bolder).fontColor(Ui.text)
      Blank()
      Text(subtitle).fontSize(11).fontColor(Ui.text3)
    }.width('100%').margin({ top: 8, bottom: 4 })
  }

  @Builder
  private cheatRow(c: CheatItem) {
    Row() {
      Column() {
        Row() {
          Text(c.section).fontSize(10).fontWeight(FontWeight.Bold).fontColor(GameProfile.accent)
            .backgroundColor(alpha(GameProfile.accent, 0.14)).borderRadius(5)
            .padding({ left: 5, right: 5, top: 1, bottom: 1 }).margin({ right: 6 })
          Text(c.name).fontSize(13).fontWeight(FontWeight.Bolder).fontColor(c.available ? Ui.text : Ui.text3)
          if (!c.available) {
            Text('当前游戏版本不可用').fontSize(10).fontColor(Ui.warn).margin({ left: 6 })
          }
        }.alignItems(VerticalAlign.Center)
        Text(c.help).fontSize(11).fontColor(Ui.text3).lineHeight(16).margin({ top: 3 })
      }.alignItems(HorizontalAlign.Start).layoutWeight(1)
      GameButton({
        label: c.on ? '已开启' : '关',
        primary: c.on,
        active: c.available,
        onTap: () => { if (c.available) this.toggleCheat(c); }
      }).margin({ left: 10 })
    }
    .width('100%')
    .alignItems(VerticalAlign.Center)
    .padding({ left: 10, right: 10, top: 8, bottom: 8 })
    .margin({ bottom: 6 })
    .borderRadius({ topLeft: 12, bottomRight: 12, topRight: 4, bottomLeft: 4 })
    .backgroundColor(alpha(Ui.card2, 0.85))
    .border({ width: 1, color: c.on ? alpha(GameProfile.accent, 0.65) : Ui.line })
    .onClick(() => { if (c.available) this.toggleCheat(c); })
  }

  @Builder
  private vmRow(e: CheatVmEntry) {
    Row() {
      Column() {
        Text(e.name.length > 0 ? e.name : ('条目 ' + (e.index + 1)))
          .fontSize(13).fontWeight(FontWeight.Bolder).fontColor(e.usable ? Ui.text : Ui.text3)
        if (!e.usable && e.why.length > 0) {
          Text('不可用：' + e.why).fontSize(10).fontColor(Ui.warn).lineHeight(15).margin({ top: 2 })
        }
      }.alignItems(HorizontalAlign.Start).layoutWeight(1)
      GameButton({
        label: e.on ? '已开启' : '关',
        primary: e.on,
        active: e.usable,
        onTap: () => { if (e.usable) this.toggleVm(e); }
      }).margin({ left: 10 })
    }
    .width('100%')
    .padding({ left: 10, right: 10, top: 7, bottom: 7 })
    .margin({ bottom: 6 })
    .borderRadius({ topLeft: 12, bottomRight: 12, topRight: 4, bottomLeft: 4 })
    .backgroundColor(alpha(Ui.card2, 0.85))
    .border({ width: 1, color: e.on ? alpha(GameProfile.accent, 0.65) : Ui.line })
  }

  build() {
    Column() {
      Row() {
        Text('作弊器').fontSize(17).fontWeight(FontWeight.Bolder).fontColor(Ui.text)
        Blank()
        GameButton({ label: '刷新', onTap: () => { this.refresh(); } }).margin({ right: 8 })
        if (this.onClose !== undefined) {
          GameButton({ label: '关闭', primary: true, onTap: () => { if (this.onClose) this.onClose(); } })
        }
      }.width('100%').margin({ bottom: 8 })

      Text('所有作弊默认关闭，每次启动都会重置；在游戏世界内生效，联机房间中自动禁用。切换立即生效，不需要重启游戏。')
        .fontSize(11).fontColor(Ui.text3).lineHeight(17).margin({ bottom: 8 })

      Scroll() {
        Column() {
          Text(this.inGame ? (this.available ? '内置作弊（BOTW 1.9.0）' : '内置作弊：运行时尚未就绪或游戏版本不受支持')
            : '内置作弊：需进入游戏后使用')
            .fontSize(12).fontWeight(FontWeight.Bold).fontColor(this.available ? Ui.ok : Ui.warn)
            .margin({ bottom: 6 })
          ForEach(this.cheats, (c: CheatItem) => {
            this.cheatRow(c)
          }, (c: CheatItem) => String(c.id) + '_' + this.innerVersion)

          Divider().color(Ui.line).margin({ top: 8, bottom: 8 })

          Text('修改器指令（参考 SavageWindRecomp）').fontSize(13).fontWeight(FontWeight.Bolder).fontColor(Ui.text)
          Text('直接修改游戏内状态：数值写入、时间/天气/血月与背包给予。指令发给游戏线程执行，联机房间中禁用；作弊默认关闭，仅在你主动点击时执行。')
            .fontSize(10).fontColor(Ui.text3).lineHeight(15).margin({ top: 3, bottom: 6 })
          Column() {
            Row() {
              Text('卢比').fontSize(12).fontColor(Ui.text2).width(48)
              TextInput({ text: this.rupeeText, placeholder: '0–999999' })
                .type(InputType.NUMBER_DECIMAL).width(110).height(34).fontSize(13).fontColor(Ui.text).textAlign(TextAlign.Center)
                .backgroundColor('#222C3E').borderRadius(8)
                .onChange((v: string) => { this.rupeeText = v; })
              GameButton({ label: '设为', primary: true, active: this.available, onTap: () => { this.setRupees(); } })
                .margin({ left: 8 })
            }.width('100%').alignItems(VerticalAlign.Center)

            Row() {
              Text('心心').fontSize(12).fontColor(Ui.text2).width(48)
              TextInput({ text: this.heartText, placeholder: '1–30' })
                .type(InputType.NUMBER_DECIMAL).width(110).height(34).fontSize(13).fontColor(Ui.text).textAlign(TextAlign.Center)
                .backgroundColor('#222C3E').borderRadius(8)
                .onChange((v: string) => { this.heartText = v; })
              GameButton({ label: '设为', primary: true, active: this.available, onTap: () => { this.setHearts(); } })
                .margin({ left: 8 })
              Text('1–30 颗（写 MaxHartValue / CurrentHart）').fontSize(10).fontColor(Ui.text3).margin({ left: 8 })
            }.width('100%').alignItems(VerticalAlign.Center).margin({ top: 6 })

            Text('时间（写 TimeMgr 的下一时刻，天黑/天亮立即切换）').fontSize(11).fontColor(Ui.text2).margin({ top: 10 })
            Row() {
              ForEach(TIME_CHOICES, (t: string) => {
                Text(t).fontSize(12).fontColor(Ui.text)
                  .padding({ left: 10, right: 10, top: 5, bottom: 5 }).margin({ right: 6, top: 4 })
                  .borderRadius(8).backgroundColor('#222C3E').border({ width: 1, color: Ui.line })
                  .onClick(() => { this.sendAction(3, parseInt(t.substring(0, 2)), '时间设为 ' + t); })
              })
            }

            Text('天气（持续覆盖；选「自动」恢复自然天气）').fontSize(11).fontColor(Ui.text2).margin({ top: 10 })
            Flex({ wrap: FlexWrap.Wrap }) {
              ForEach(WEATHER_VALUES, (v: number) => {
                Text(WEATHER_NAMES[WEATHER_VALUES.indexOf(v)]).fontSize(12)
                  .fontColor(this.weatherSel === v ? '#0B1220' : Ui.text)
                  .padding({ left: 10, right: 10, top: 5, bottom: 5 }).margin({ right: 6, top: 4 })
                  .borderRadius(8)
                  .backgroundColor(this.weatherSel === v ? GameProfile.accent : '#222C3E')
                  .border({ width: 1, color: this.weatherSel === v ? GameProfile.accent : Ui.line })
                  .onClick(() => {
                    this.weatherSel = v;
                    this.sendAction(4, v, v < 0 ? '天气恢复自动' : '天气设为 ' + WEATHER_NAMES[WEATHER_VALUES.indexOf(v)]);
                  })
              })
            }

            Row() {
              GameButton({ label: '立即触发血月', primary: true, active: this.available, onTap: () => {
                this.sendAction(5, 0, '立即触发血月');
              } })
              Text('触发游戏自身的血月过场（战斗/事件中会被拒绝）').fontSize(10).fontColor(Ui.text3).margin({ left: 8 })
            }.width('100%').margin({ top: 10 })

            Divider().color(Ui.line).margin({ top: 10, bottom: 8 })

            Row() {
              Text('给予物品').fontSize(12).fontWeight(FontWeight.Bold).fontColor(Ui.text)
              Blank()
              Text(this.catalogReady ? ('物品表已读取：' + this.catalog.length + ' 项') : '正在读取游戏内物品表…')
                .fontSize(10).fontColor(this.catalogReady ? Ui.ok : Ui.warn)
            }.width('100%')
            Row() {
              TextInput({ text: this.itemQuery, placeholder: '搜索名称或内部名（拼音不支持，可搜英文/中文）' })
                .width('62%').height(34).fontSize(12).fontColor(Ui.text).backgroundColor('#222C3E').borderRadius(8)
                .onChange((v: string) => { this.itemQuery = v; })
              Text('数量').fontSize(11).fontColor(Ui.text2).margin({ left: 8 })
              TextInput({ text: this.giveCount, placeholder: '1–999' })
                .type(InputType.NUMBER_DECIMAL).width(70).height(34).fontSize(13).fontColor(Ui.text).textAlign(TextAlign.Center)
                .backgroundColor('#222C3E').borderRadius(8).margin({ left: 4 })
                .onChange((v: string) => { this.giveCount = v; })
            }.width('100%').alignItems(VerticalAlign.Center).margin({ top: 6 })
            Flex({ wrap: FlexWrap.Wrap }) {
              ForEach(CAT_VALUES, (c: number) => {
                Text(CAT_NAMES[CAT_VALUES.indexOf(c)] + (this.catalogReady ? ' ' + this.catCount(c) : ''))
                  .fontSize(11).fontColor(this.itemCat === c ? '#0B1220' : Ui.text2)
                  .padding({ left: 8, right: 8, top: 4, bottom: 4 }).margin({ right: 5, top: 5 })
                  .borderRadius(7).backgroundColor(this.itemCat === c ? GameProfile.accent : '#222C3E')
                  .onClick(() => { this.itemCat = c; })
              })
            }
            if (this.catalogReady) {
              if (this.visibleItems().length === 0) {
                Text('没有匹配的物品').fontSize(11).fontColor(Ui.text3).margin({ top: 8 })
              } else {
                Scroll() {
                  Column() {
                    ForEach(this.visibleItems(), (it: CheatCatalogItem) => {
                      Row() {
                        Column() {
                          Text(it.name).fontSize(12).fontColor(Ui.text)
                          Text(it.actor).fontSize(9).fontColor(Ui.text3)
                        }.alignItems(HorizontalAlign.Start).layoutWeight(1)
                        GameButton({ label: '给予', primary: true, active: this.available, onTap: () => { this.giveItem(it); } })
                      }
                      .width('100%').alignItems(VerticalAlign.Center)
                      .padding({ left: 8, right: 8, top: 5, bottom: 5 }).margin({ top: 4 })
                      .borderRadius({ topLeft: 10, bottomRight: 10, topRight: 3, bottomLeft: 3 })
                      .backgroundColor(alpha(Ui.card2, 0.85)).border({ width: 1, color: Ui.line })
                    }, (it: CheatCatalogItem) => it.actor)
                  }.width('100%').alignItems(HorizontalAlign.Start)
                }.width('100%').height(230).margin({ top: 6 }).scrollBar(BarState.Auto)
                Text('仅显示前 80 项，请用上方搜索缩小范围；武器/防具每次给予 1 件，材料/箭矢按数量叠加。')
                  .fontSize(9).fontColor(Ui.text3).lineHeight(14).margin({ top: 4 })
              }
            } else {
              Text(this.inGame ? '物品表来自游戏 RomFS 的 ActorInfo 与消息文件，进入游戏并加载 RomFS 后自动出现；若一直显示此项，请检查游戏是否正常启动。'
                : '需要先启动游戏并进入游戏世界，才能读取物品表与发送指令。')
                .fontSize(10).fontColor(Ui.text3).lineHeight(15).margin({ top: 8 })
            }
            if (this.actionStatus.length > 0) {
              Text(this.actionStatus).fontSize(11).fontColor(Ui.text2).lineHeight(16).margin({ top: 8 })
            }
          }
          .width('100%').alignItems(HorizontalAlign.Start)
          .padding({ left: 12, right: 12, top: 10, bottom: 10 }).margin({ top: 4 })
          .borderRadius({ topLeft: 14, bottomRight: 14, topRight: 6, bottomLeft: 6 })
          .backgroundColor(alpha(Ui.card2, 0.55)).border({ width: 1, color: Ui.line })

          Divider().color(Ui.line).margin({ top: 8, bottom: 8 })

          Text('Atmosphere 作弊文件（.txt）').fontSize(13).fontWeight(FontWeight.Bolder).fontColor(Ui.text)
          Text('文件名必须是游戏构建 ID：' + (this.vmBuildId.length > 0 ? this.vmBuildId + '.txt' : '（进入游戏后显示）'))
            .fontSize(11).fontColor(Ui.text2).margin({ top: 4 })
          if (this.vmFolder.length > 0) {
            Text('目录：' + this.vmFolder).fontSize(10).fontColor(Ui.text3).margin({ top: 3 })
          }
          if (this.vmLoaded && this.vmFile.length > 0) {
            Text('已读取：' + this.vmFile + (this.vmMovedFrom.length > 0 ? '（从 ' + this.vmMovedFrom + ' 迁移）' : ''))
              .fontSize(11).fontColor(Ui.text2).margin({ top: 4 })
          } else if (this.inGame) {
            Text('尚未读取到作弊文件：可点下方导入，或把 Atmosphere 作弊 .txt 放到上面的目录并点「重新加载」。')
              .fontSize(11).fontColor(Ui.text3).lineHeight(16).margin({ top: 4 })
          }
          Row() {
            GameButton({
              label: this.importing ? '正在读取…' : '导入作弊 .txt',
              primary: true,
              active: !this.importing && this.vmBuildId.length > 0,
              onTap: () => { this.importCheatFile(); }
            }).margin({ right: 8 })
            GameButton({
              label: '重新加载文件',
              active: this.inGame,
              onTap: () => { this.reloadVm(); }
            })
          }.width('100%').margin({ top: 8 })

          ForEach(this.vmEntries, (e: CheatVmEntry) => {
            this.vmRow(e)
          }, (e: CheatVmEntry) => String(e.index) + '_' + this.innerVersion)
          if (this.status.length > 0) {
            Text(this.status).fontSize(11).fontColor(Ui.text2).lineHeight(17).margin({ top: 4 })
          }
          Text('提示：Atmosphere 作弊文件由社区制作，只建议使用与你自己的游戏版本匹配且来源可信的文件；不兼容的条目会自动标为不可用并保持关闭。')
            .fontSize(10).fontColor(Ui.text3).lineHeight(15).margin({ top: 8 })
        }.width('100%').alignItems(HorizontalAlign.Start)
      }.layoutWeight(1).scrollBar(BarState.Auto)
    }
    .width('100%')
    .alignItems(HorizontalAlign.Start)
    .constraintSize({ maxHeight: '86%' })
  }
}