// The settings page (launcher and in-game): preset cards (the one all current values match is lit, else 自定义), the
// groups (a rail on the left when wide, chips on top when narrow) and each option of the group as a card of choices.
// Options for another game version than the runtime's (gameVersion, libbotwrecomp.so gameVersion()) are not shown, nor
// 界面位置 unless 画面比例 is 全面屏 (SettingsModel optionShown): it comes and goes as soon as 画面比例 is picked.
// It edits a BotwSettings: onChanged after every change (the launcher saves at once); with an applyLabel it shows the
// footer whose button calls onApply (in game: save and restart).
import { BotwSettings, OPTIONS, GROUPS, PRESETS, SettingOption, Choice, Preset, optionShown, numberValue }
  from './SettingsModel';
import { badge } from '../../common/Icons';
import { Ui, alpha } from '../../common/Theme';
import { GameProfile } from '../../common/GameProfile';
import { GameButton } from '../../common/Widgets';

function groupBadge(g: string): string {
  switch (g) {
    case '性能': return 'gauge';
    case '渲染': return 'layers';
    case '画质': return 'sparkle';
    case '画面': return 'display';
    case '操作': return 'controller';
    case '作弊': return 'sparkle';
    default: return 'settings';
  }
}

function presetBadge(name: string): string {
  switch (name) {
    case '流畅': return 'gauge';
    case '画质': return 'sparkle';
    case '高帧率': return 'play';
    default: return 'settings';
  }
}

@Component
export struct SettingsPanel {
  @Link settings: BotwSettings;
  @State version: number = 0;   // bumped on every change: the cards re-read the map
  @State group: string = GROUPS[0];
  @State wide: boolean = false;
  @State numKey: string = '';   // the number option being typed into / dragged, '' when none (then the box shows the value)
  @State numDraft: string = ''; // its value while dragging or typing: committed on release, Enter or blur
  @State pendingPreset: string = '';   // a top quality preset clicked once, waiting for 确认切换 / 取消切换
  gameVersion: string = '1.9.0';
  applyLabel: string = '';
  onApply: () => void = () => {};
  onClose?: () => void;
  onChanged: () => void = () => {};

  private pick(key: string, value: string): void {
    this.settings.set(key, value);
    if (key === 'cheats' && value !== 'on' && this.group === '作弊') this.group = '操作';
    this.version++;
    this.onChanged();
  }

  private cheatsOn(): boolean {
    return this.version >= 0 && this.settings.get('cheats') === 'on';
  }

  private presetPending(p: Preset): boolean {
    return this.pendingPreset === p.name;
  }

  private confirmPreset(): void {
    const p = PRESETS.find((x: Preset) => x.name === this.pendingPreset);
    if (p !== undefined) {
      this.settings.applyPreset(p);
      this.version++;
      this.onChanged();
    }
    this.pendingPreset = '';
  }

  // number options: the slider works in hundredths so its whole range is 0.01 steps; the stored value is 2dp text
  private numText(o: SettingOption): string {
    return this.numKey === o.key ? this.numDraft : this.settings.get(o.key);
  }

  private numSlider(o: SettingOption): number {
    const n = Number(this.numText(o));
    return isNaN(n) ? Number(o.fallback) * 100 : Math.min(o.sliderMax, Math.max(o.min, n)) * 100;
  }

  private commitNumber(o: SettingOption): void {
    if (this.numKey !== o.key) return;
    const v = numberValue(o, this.numDraft);
    this.numKey = '';
    this.numDraft = '';
    this.pick(o.key, v);
  }

  // reads version (bumped by every pick) so the cards' ForEach runs again when a value another card depends on changes
  private shown(g: string): SettingOption[] {
    return OPTIONS.filter((o: SettingOption) => o.group === g && this.version >= 0 &&
      optionShown(o, this.settings, this.gameVersion));
  }

  private groups(): string[] {
    return GROUPS.filter((g: string) => g === '作弊' ? this.cheatsOn() : this.shown(g).length > 0);
  }

  private current(): string {
    return this.version >= 0 ? this.settings.matchingPreset(this.gameVersion) : '';
  }

  @Builder
  private presetCard(p: Preset) {
    Column() {
      Row() {
        Image(badge(presetBadge(p.name))).width(24).height(24).margin({ right: 6 })
        Text(p.name).fontSize(15).fontWeight(FontWeight.Bolder).fontColor(Ui.text)
        Blank()
        if (this.current() === p.name) {
          Text('当前').fontSize(10).fontWeight(FontWeight.Bold).fontColor('#0B1118').backgroundColor(GameProfile.accent)
            .borderRadius(6).padding({ left: 6, right: 6, top: 1, bottom: 1 })
        } else if (this.presetPending(p)) {
          Text('待确认').fontSize(10).fontWeight(FontWeight.Bold).fontColor('#0B1118').backgroundColor(GameProfile.accent2)
            .borderRadius(6).padding({ left: 6, right: 6, top: 1, bottom: 1 })
        }
      }.width('100%')
      Text(p.caption).fontSize(10).fontColor(Ui.text3).maxLines(this.wide ? 1 : 2).margin({ top: 4 })
        .textOverflow({ overflow: TextOverflow.Ellipsis })
    }
    .width(172)
    .alignItems(HorizontalAlign.Start)
    .padding({ left: 12, right: 12, top: 9, bottom: 9 })
    .margin({ right: 8 })
    .borderRadius({ topLeft: 16, bottomRight: 16, topRight: 6, bottomLeft: 6 })
    .backgroundColor(this.current() === p.name ? alpha(GameProfile.accent, 0.16) :
      this.presetPending(p) ? alpha(GameProfile.accent2, 0.12) : Ui.card2)
    .border({ width: this.current() === p.name || this.presetPending(p) ? 1.5 : 1,
      color: this.current() === p.name ? GameProfile.accent : this.presetPending(p) ? GameProfile.accent2 : Ui.line })
    .onClick(() => {
      if (this.current() === p.name) {
        this.pendingPreset = '';
      } else {
        this.pendingPreset = this.pendingPreset === p.name ? '' : p.name;
      }
    })
  }

  @Builder
  private groupButton(g: string, vertical: boolean) {
    Row() {
      Image(badge(groupBadge(g))).width(21).height(21).margin({ right: 6 }).opacity(this.group === g ? 1 : 0.6)
      Text(g).fontSize(13).fontWeight(this.group === g ? FontWeight.Bolder : FontWeight.Medium)
        .fontColor(this.group === g ? Ui.text : Ui.text2)
    }
    .width(vertical ? '100%' : undefined)
    .padding({ left: 8, right: 10, top: 6, bottom: 6 })
    .margin(vertical ? { bottom: 6 } : { right: 4 })
    .borderRadius(14)
    .backgroundColor(this.group === g ? alpha(GameProfile.accent, 0.2) : Color.Transparent)
    .border({ width: this.group === g ? 1 : 0, color: alpha(GameProfile.accent, 0.8) })
    .onClick(() => { this.group = g; })
  }

  @Builder
  private choicePill(o: SettingOption, c: Choice) {
    Text(c.label)
      .fontSize(13)
      .fontWeight(this.version >= 0 && this.settings.get(o.key) === c.value ? FontWeight.Bolder : FontWeight.Medium)
      .fontColor(this.version >= 0 && this.settings.get(o.key) === c.value ? '#0B1118' : Ui.text2)
      .backgroundColor(this.version >= 0 && this.settings.get(o.key) === c.value ? GameProfile.accent : '#222C3E')
      .borderRadius({ topLeft: 10, bottomRight: 10, topRight: 4, bottomLeft: 4 })
      .padding({ left: 13, right: 13, top: 7, bottom: 7 })
      .margin({ right: 8, bottom: 8 })
      .onClick(() => this.pick(o.key, c.value))
  }

  @Builder
  private optionCard(o: SettingOption) {
    Column() {
      Text(o.title).fontSize(15).fontWeight(FontWeight.Bolder).fontColor(Ui.text).margin({ bottom: 8 })
      Flex({ wrap: FlexWrap.Wrap }) {
        ForEach(o.choices, (c: Choice) => { this.choicePill(o, c) }, (c: Choice) => o.key + c.value)
      }
      if (o.note.length > 0) {
        Text(o.note).fontSize(11).fontColor(Ui.text3)
      }
    }
    .width('100%')
    .alignItems(HorizontalAlign.Start)
    .padding({ left: 12, right: 12, top: 10, bottom: 10 })
    .margin({ bottom: 8 })
    .borderRadius({ topLeft: 14, bottomRight: 14, topRight: 6, bottomLeft: 6 })
    .backgroundColor(alpha(Ui.card2, 0.85))
    .border({ width: 1, color: Ui.line })
  }

  // A number option: title, the value, a slider (0.01 steps) and a box to type any value into (Enter or leaving the box
  // commits it). Dragging only touches the draft, so settings.json and env.txt are written once, on release.
  @Builder
  private numberCard(o: SettingOption) {
    Column() {
      Row() {
        Text(o.title).fontSize(15).fontWeight(FontWeight.Bolder).fontColor(Ui.text)
        Blank()
        Text(this.numText(o) + o.unit).fontSize(16).fontWeight(FontWeight.Bolder).fontColor(GameProfile.accent)
      }.width('100%')
      Row() {
        Slider({
          value: this.numSlider(o),
          min: o.min * 100,
          max: o.sliderMax * 100,
          step: 1,
          style: SliderStyle.OutSet
        })
          .layoutWeight(1)
          .selectedColor(GameProfile.accent)
          .trackThickness(4)
          .onChange((v: number, mode: SliderChangeMode) => {
            this.numKey = o.key;
            this.numDraft = (v / 100).toFixed(2);
            if (mode === SliderChangeMode.End || mode === SliderChangeMode.Click) this.commitNumber(o);
          })
        TextInput({ text: this.numText(o), placeholder: o.fallback })
          .type(InputType.NUMBER_DECIMAL)
          .width(78)
          .height(34)
          .fontSize(14)
          .fontColor(Ui.text)
          .textAlign(TextAlign.Center)
          .backgroundColor('#222C3E')
          .borderRadius(8)
          .margin({ left: 10 })
          .onChange((v: string) => {
            this.numKey = o.key;
            this.numDraft = v;
          })
          .onSubmit(() => this.commitNumber(o))
          .onBlur(() => this.commitNumber(o))
      }.width('100%').margin({ top: 6 })
      if (o.note.length > 0) {
        Text(o.note).fontSize(11).fontColor(Ui.text3).margin({ top: 6 })
      }
    }
    .width('100%')
    .alignItems(HorizontalAlign.Start)
    .padding({ left: 12, right: 12, top: 10, bottom: 10 })
    .margin({ bottom: 8 })
    .borderRadius({ topLeft: 14, bottomRight: 14, topRight: 6, bottomLeft: 6 })
    .backgroundColor(alpha(Ui.card2, 0.85))
    .border({ width: 1, color: Ui.line })
  }

  @Builder
  private cheatPage() {
    Column() {
      Text('作弊器').fontSize(15).fontWeight(FontWeight.Bolder).fontColor(Ui.text).margin({ bottom: 8 })
      Text('具体作弊内容先留白，阶段三接入（物品、生命、耐力、时间等）。')
        .fontSize(13).fontColor(Ui.text2).lineHeight(20)
      Text('开启「开启作弊」后，游戏内下拉菜单第三排中间、视角操作后会出现「作弊器」快捷按钮，可直接打开本页；启动页「存档」页也会出现「存档修改」入口（阶段三接入）。')
        .fontSize(11).fontColor(Ui.text3).lineHeight(18).margin({ top: 8 })
    }
    .width('100%')
    .alignItems(HorizontalAlign.Start)
    .padding({ left: 12, right: 12, top: 12, bottom: 12 })
    .margin({ bottom: 8 })
    .borderRadius({ topLeft: 14, bottomRight: 14, topRight: 6, bottomLeft: 6 })
    .backgroundColor(alpha(Ui.card2, 0.85))
    .border({ width: 1, color: Ui.line })
  }

  @Builder
  private options() {
    Scroll() {
      Column() {
        if (this.group === '作弊') {
          this.cheatPage()
        } else {
          ForEach(this.shown(this.group), (o: SettingOption) => {
            if (o.numeric) {
              this.numberCard(o)
            } else {
              this.optionCard(o)
            }
          }, (o: SettingOption) => o.key)
        }
      }.width('100%').alignItems(HorizontalAlign.Start)
    }.layoutWeight(1).scrollBar(BarState.Off).align(Alignment.Top).edgeEffect(EdgeEffect.Spring)
  }

  build() {
    Column() {
      Row() {
        Scroll() {
          Row() {
            ForEach(PRESETS, (p: Preset) => { this.presetCard(p) }, (p: Preset) => p.name)
          }
        }.scrollable(ScrollDirection.Horizontal).scrollBar(BarState.Off).layoutWeight(1)
        if (this.current() === '') {
          Text('自定义').fontSize(12).fontWeight(FontWeight.Bold).fontColor(Ui.warn).margin({ left: 8 })
        }
      }.width('100%').margin({ bottom: 10 })
      if (this.pendingPreset.length > 0) {
        Row() {
          Text('切换到「' + this.pendingPreset + '」预设？会覆盖当前关联选项').fontSize(12).fontColor(Ui.text2)
            .layoutWeight(1).maxLines(1).textOverflow({ overflow: TextOverflow.Ellipsis })
          GameButton({ label: '取消切换', onTap: () => { this.pendingPreset = ''; } }).margin({ right: 8 })
          GameButton({ label: '确认切换', badgeName: 'check', primary: true, onTap: () => { this.confirmPreset(); } })
        }
        .width('100%')
        .padding({ left: 12, right: 10, top: 6, bottom: 6 })
        .margin({ bottom: 8 })
        .borderRadius({ topLeft: 12, bottomRight: 12, topRight: 4, bottomLeft: 4 })
        .backgroundColor(alpha(GameProfile.accent, 0.10))
        .border({ width: 1, color: alpha(GameProfile.accent, 0.55) })
      }
      if (this.wide) {
        Row() {
          Scroll() {
            Column() {
              ForEach(this.groups(), (g: string) => { this.groupButton(g, true) }, (g: string) => g)
            }
          }.width(128).height('100%').margin({ right: 10 }).scrollBar(BarState.Off).align(Alignment.Top)
          this.options()
        }.width('100%').layoutWeight(1).alignItems(VerticalAlign.Top)
      } else {
        Scroll() {
          Row() {
            ForEach(this.groups(), (g: string) => { this.groupButton(g, false) }, (g: string) => g)
          }
        }.scrollable(ScrollDirection.Horizontal).scrollBar(BarState.Off).width('100%').margin({ bottom: 8 })
        this.options()
      }
      if (this.applyLabel.length > 0) {
        Row() {
          Text('设置在下次启动游戏时生效').fontSize(11).fontColor(Ui.text3)
          Blank()
          if (this.onClose) {
            GameButton({ label: '取消', onTap: () => { if (this.onClose) this.onClose(); } }).margin({ right: 10 })
          }
          GameButton({ label: this.applyLabel, badgeName: 'check', primary: true, onTap: () => { this.onApply(); } })
        }.width('100%').margin({ top: 8 })
      }
    }
    .width('100%').height('100%')
    .onAreaChange((_o: Area, a: Area) => { this.wide = Number(a.width) > 560; })
  }
}
