// Save editor page (launcher -> Saves -> 修改数值): edits a slot's progress.sav while the game runtime is not running.
// Native core (save_editor_core.h via totk.saveInspect / totk.saveApply) parses the MurmurHash3 key/value format,
// writes a fresh file + atomic rename and keeps the original file mode. This panel validates the inputs, backs the
// current saves up before every write (SaveStore.backup('before-editor')) and reloads the values afterwards.
import { common } from '@kit.AbilityKit';
import { hilog } from '@kit.PerformanceAnalysisKit';
import totk from 'libtotkrecomp.so';
import { SaveField, SaveInspect, SaveApplyResult } from 'libtotkrecomp.so';
import { SaveStore } from './SaveStore';
import { Ui, alpha } from '../../common/Theme';
import { GameProfile } from '../../common/GameProfile';
import { GameButton, SectionTitle } from '../../common/Widgets';
import { icon } from '../../common/Icons';

class EditSet {
  edits: Record<string, number> = {};
  count: number = 0;
}

class EditorField {
  key: string;
  group: string;
  isFloat: boolean;
  orig: number;
  value: number;
  min: number;
  max: number;
  step: number;
  editable: boolean;
  note: string;
  text: string;

  constructor(f: SaveField) {
    this.key = f.key;
    this.group = f.group;
    this.isFloat = f.isFloat;
    this.orig = f.value;
    this.value = f.value;
    this.min = f.min;
    this.max = f.max;
    this.step = f.step > 0 ? f.step : 1;
    this.editable = f.editable;
    this.note = f.note;
    this.text = numText(f.value);
  }
}

function numText(v: number): string {
  const r = Math.round(v * 1000) / 1000;
  return String(r);
}

function fieldLabel(key: string): string {
  if (key === 'rupee') return '卢比';
  if (key === 'hearts') return '最大心心';
  if (key === 'stamina') return '精力（圈）';
  if (key === 'battery') return '电池（格）';
  if (key === 'poe') return '魄';
  if (key === 'pony') return '驿站点数（Pony）';
  if (key === 'slots_weapon') return '武器栏容量';
  if (key === 'slots_bow') return '弓栏容量';
  if (key === 'slots_shield') return '盾栏容量';
  if (key === 'zonaite') return '左纳尼乌姆';
  if (key === 'zonaite_l') return '大左纳尼乌姆';
  if (key === 'charge') return '结晶化能源';
  if (key === 'charge_l') return '大结晶化能源';
  if (key === 'arrow') return '箭';
  if (key === 'bombflower') return '炸弹花';
  return key;
}

function fieldHint(key: string, f: EditorField): string {
  let s = '';
  if (key === 'hearts') s = '同时把当前心心回满。';
  else if (key === 'stamina') s = '1–3 圈，每 0.2 圈一档。';
  else if (key === 'battery') s = '1–8 格。';
  else if (key === 'rupee') s = '0–999999。';
  else if (key === 'poe') s = '0–99999，用于地底魔人像兑换。';
  else if (key === 'pony') s = '0–9999，驿站积分。';
  else if (key.startsWith('slots_')) s = '只能扩大，不能小于当前容量（上限 ' + f.max + '）。';
  else if (f.group === 'item') s = '仅修改已拥有的物品，范围 1–999' + (f.note.length > 0 ? '（' + f.note + ' 袋）' : '') + '。';
  if (s.length === 0) s = '当前值 ' + numText(f.orig) + '，范围 ' + numText(f.min) + '–' + numText(f.max) + '。';
  return s;
}

@Component
export struct SaveEditorPanel {
  @Prop slotIndex: number = 0;
  onBack: () => void = () => {};
  @State loading: boolean = true;
  @State loadError: string = '';
  @State fields: EditorField[] = [];
  @State worn: number = 0;
  @State repair: boolean = false;
  @State busy: boolean = false;
  @State message: string = '';
  @State failed: boolean = false;
  private progressPath: string = '';

  aboutToAppear(): void {
    this.load(true);
  }

  private store(): SaveStore {
    const context = this.getUIContext().getHostContext() as common.UIAbilityContext;
    return new SaveStore(context.filesDir, context.cacheDir);
  }

  private load(clearMessage: boolean): void {
    this.loading = true;
    this.loadError = '';
    if (clearMessage) {
      this.message = '';
      this.failed = false;
    }
    try {
      this.progressPath = this.store().progressPath(this.slotIndex);
      if (this.progressPath.length === 0) {
        this.loadError = '找不到存档目录';
        this.loading = false;
        return;
      }
      const r = JSON.parse(totk.saveInspect(this.progressPath)) as SaveInspect;
      if (!r.ok) {
        this.loadError = r.error.length > 0 ? r.error : '无法解析 progress.sav';
        this.loading = false;
        return;
      }
      const list: EditorField[] = [];
      for (const f of r.fields) list.push(new EditorField(f));
      this.fields = list;
      this.worn = r.worn;
      this.repair = false;
    } catch (e) {
      this.loadError = String(e);
      hilog.error(0x4D47, 'NGSaveEdit', 'inspect: %{public}s', this.loadError);
    }
    this.loading = false;
  }

  private fieldsOf(group: string): EditorField[] {
    return this.fields.filter((f: EditorField) => f.group === group);
  }

  private stepField(f: EditorField, dir: number): void {
    const cur = Number(f.text.trim());
    const base = isNaN(cur) ? f.value : cur;
    let next = base + dir * f.step;
    if (next < f.min) next = f.min;
    if (next > f.max) next = f.max;
    f.text = numText(next);
    this.fields = this.fields.slice();
  }

  private maxField(f: EditorField): void {
    f.text = numText(f.max);
    this.fields = this.fields.slice();
  }

  private onTextChanged(f: EditorField, v: string): void {
    f.text = v;
  }

  private validateEdits(): EditSet | undefined {
    const set = new EditSet();
    for (const f of this.fields) {
      if (!f.editable) continue;
      const raw = f.text.trim();
      const n = Number(raw);
      if (raw.length === 0 || isNaN(n) || !Number.isFinite(n)) {
        this.say('「' + fieldLabel(f.key) + '」不是有效数字', true);
        return undefined;
      }
      if (n < f.min - 1e-9 || n > f.max + 1e-9) {
        this.say('「' + fieldLabel(f.key) + '」需在 ' + numText(f.min) + '–' + numText(f.max) + ' 之间', true);
        return undefined;
      }
      if (Math.abs(n - f.orig) > 1e-9) {
        set.edits[f.key] = n;
        set.count++;
      }
    }
    return set;
  }

  private onApply(): void {
    if (this.busy) return;
    if (totk.isStarted()) {
      this.say('游戏正在运行，先回到启动页（结束游戏）再修改存档', true);
      return;
    }
    const set = this.validateEdits();
    if (set === undefined) return;
    const edits = set.edits;
    const doRepair = this.repair && this.worn > 0;
    if (set.count === 0 && !doRepair) {
      this.say('没有改动', false);
      return;
    }
    let summary = set.count > 0 ? '将修改 ' + set.count + ' 项数值' : '';
    if (doRepair) summary += (summary.length > 0 ? '，并' : '将') + '修复 ' + this.worn + ' 件武器/弓/盾的耐久';
    this.getUIContext().showAlertDialog({
      title: '写入存档位 ' + this.slotIndex + '？',
      message: summary + '。\n\n写入前会自动备份当前全部存档；写入采用新文件原子替换，不会破坏备份。请确保游戏未运行。',
      primaryButton: { value: '取消', action: () => {} },
      secondaryButton: {
        value: '写入',
        action: () => { this.applyEdits(edits, doRepair); }
      }
    });
  }

  private applyEdits(edits: Record<string, number>, doRepair: boolean): void {
    this.busy = true;
    try {
      if (totk.isStarted()) {
        this.say('游戏正在运行，已取消写入', true);
        this.busy = false;
        return;
      }
      const backup = this.store().backup('before-editor');
      if (backup.length === 0) {
        this.say('备份失败，未写入存档', true);
        this.busy = false;
        return;
      }
      const r = JSON.parse(totk.saveApply(this.progressPath, edits, doRepair)) as SaveApplyResult;
      if (!r.ok) {
        this.say('写入失败：' + (r.error.length > 0 ? r.error : '未知错误') + '（原存档未变；备份：' + backup + '）', true);
        this.busy = false;
        return;
      }
      let msg = r.fields > 0 ? '已写入 ' + r.fields + ' 项修改（' + r.changes + ' 处底层数值）' : '没有数值变化';
      if (r.repaired > 0) msg += '，修复 ' + r.repaired + ' 件装备耐久';
      msg += '；原存档已备份为 ' + backup + '。重新进入游戏并读取该存档后生效。';
      this.busy = false;
      this.load(false);
      this.message = msg;
      this.failed = false;
      this.getUIContext().getPromptAction().showToast({ message: '存档修改已写入' });
    } catch (e) {
      this.busy = false;
      this.say('写入失败：' + ((e as Error).message ?? String(e)), true);
      hilog.error(0x4D47, 'NGSaveEdit', 'apply: %{public}s', String(e));
    }
  }

  private say(text: string, failed: boolean): void {
    this.message = text;
    this.failed = failed;
    if (failed) hilog.error(0x4D47, 'NGSaveEdit', '%{public}s', text);
  }

  @Builder
  private groupHeader(title: string, hint: string) {
    Column() {
      Text(title).fontSize(13).fontWeight(FontWeight.Bolder).fontColor(GameProfile.accent).margin({ top: 10, bottom: 2 })
      Text(hint).fontSize(10).fontColor(Ui.text3).margin({ bottom: 4 })
    }.width('100%').alignItems(HorizontalAlign.Start)
  }

  @Builder
  private fieldRow(f: EditorField) {
    Row() {
      Column() {
        Text(fieldLabel(f.key)).fontSize(13).fontWeight(FontWeight.Bold).fontColor(f.editable ? Ui.text : Ui.text3)
        Text(fieldHint(f.key, f)).fontSize(10).fontColor(Ui.text3).maxLines(2).textOverflow({ overflow: TextOverflow.Ellipsis })
      }.layoutWeight(1).alignItems(HorizontalAlign.Start).margin({ right: 8 })

      if (f.editable) {
        Row({ space: 4 }) {
          Text('−').fontSize(16).fontWeight(FontWeight.Bolder).fontColor(Ui.text)
            .width(30).height(32).textAlign(TextAlign.Center)
            .borderRadius(8).backgroundColor(Ui.card2).border({ width: 1, color: Ui.line })
            .onClick(() => { if (!this.busy) this.stepField(f, -1); })
          TextInput({ text: f.text })
            .type(InputType.NUMBER_DECIMAL)
            .fontSize(13).fontColor(Ui.text).textAlign(TextAlign.Center)
            .width(72).height(32).padding({ left: 2, right: 2 })
            .backgroundColor(alpha(Ui.bg2, 0.9))
            .borderRadius(8).border({ width: 1, color: alpha(GameProfile.accent, 0.45) })
            .onChange((v: string) => { this.onTextChanged(f, v); })
          Text('+').fontSize(16).fontWeight(FontWeight.Bolder).fontColor(Ui.text)
            .width(30).height(32).textAlign(TextAlign.Center)
            .borderRadius(8).backgroundColor(Ui.card2).border({ width: 1, color: Ui.line })
            .onClick(() => { if (!this.busy) this.stepField(f, 1); })
          Text('最大').fontSize(10).fontWeight(FontWeight.Bold).fontColor(GameProfile.accent)
            .width(36).height(32).textAlign(TextAlign.Center)
            .borderRadius(8).backgroundColor(alpha(GameProfile.accent, 0.14)).border({ width: 1, color: alpha(GameProfile.accent, 0.45) })
            .onClick(() => { if (!this.busy) this.maxField(f); })
        }
      } else {
        Text('此存档无该字段').fontSize(11).fontColor(Ui.text3)
      }
    }
    .width('100%')
    .padding({ top: 7, bottom: 7 })
    .border({ width: { bottom: 1 }, color: Ui.line })
  }

  build() {
    Column() {
      Row() {
        Stack() {
          Image(icon('back')).width(16).height(16).fillColor(Ui.text2)
        }.width(34).height(34).borderRadius(17).backgroundColor(alpha(Ui.card2, 0.9))
        .onClick(() => { if (!this.busy) this.onBack(); })
        Column() {
          Text('存档修改 · 存档位 ' + this.slotIndex).fontSize(15).fontWeight(FontWeight.Bolder).fontColor(Ui.text)
          Text('离线编辑 progress.sav · 写入前自动备份 · 仅启动页游戏未运行时可用').fontSize(10).fontColor(Ui.text3).margin({ top: 2 })
        }.alignItems(HorizontalAlign.Start).layoutWeight(1).margin({ left: 10 })
        if (this.worn > 0) {
          Text(this.worn + ' 件可修复').fontSize(11).fontWeight(FontWeight.Bold).fontColor(GameProfile.accent)
            .padding({ left: 8, right: 8, top: 4, bottom: 4 })
            .borderRadius(8).backgroundColor(alpha(GameProfile.accent, 0.14))
        }
      }.width('100%').margin({ bottom: 6 })

      if (this.loading) {
        Column() {
          LoadingProgress().width(34).height(34).color(GameProfile.accent)
          Text('正在解析 progress.sav…').fontSize(12).fontColor(Ui.text3).margin({ top: 8 })
        }.width('100%').layoutWeight(1).justifyContent(FlexAlign.Center)
      } else if (this.loadError.length > 0) {
        Column() {
          Text('无法读取存档').fontSize(14).fontWeight(FontWeight.Bolder).fontColor(Ui.bad)
          Text(this.loadError).fontSize(12).fontColor(Ui.text3).margin({ top: 6 })
          GameButton({ label: '重试', badgeName: 'restore', active: true, onTap: () => { this.load(true); } }).margin({ top: 12 })
        }.width('100%').layoutWeight(1).justifyContent(FlexAlign.Center)
      } else {
        Scroll() {
          Column() {
            this.groupHeader('玩家数值', '直接写入存档，重新读档后生效；修改最大心心会同时回满当前心心。')
            ForEach(this.fieldsOf('player'), (f: EditorField) => { this.fieldRow(f) }, (f: EditorField) => 'player:' + f.key)

            if (this.fieldsOf('slot').length > 0) {
              this.groupHeader('背包容量', '只能扩大，不能缩小；与参考启动器一致，写入时同步所有容量的格位。')
              ForEach(this.fieldsOf('slot'), (f: EditorField) => { this.fieldRow(f) }, (f: EditorField) => 'slot:' + f.key)
            }

            if (this.fieldsOf('item').length > 0) {
              this.groupHeader('已有物品数量', '只列出当前存档中已经拥有的物品，不会凭空添加物品或装备。')
              ForEach(this.fieldsOf('item'), (f: EditorField) => { this.fieldRow(f) }, (f: EditorField) => 'item:' + f.key)
            }

            Row() {
              Column() {
                Text('修复全部装备耐久').fontSize(13).fontWeight(FontWeight.Bold).fontColor(Ui.text)
                Text(this.worn > 0 ? '把未满耐久的武器、弓、盾恢复到最大耐久（含耐久加成词条，本次 ' + this.worn + ' 件）。'
                  : '当前武器、弓、盾的耐久都是满的，无需修复。')
                  .fontSize(10).fontColor(Ui.text3).maxLines(2).margin({ top: 2 })
              }.layoutWeight(1).alignItems(HorizontalAlign.Start).margin({ right: 8 })
              Toggle({ type: ToggleType.Switch, isOn: this.repair })
                .selectedColor(GameProfile.accent)
                .enabled(this.worn > 0 && !this.busy)
                .onChange((isOn: boolean) => { this.repair = isOn; })
            }.width('100%').padding({ top: 10, bottom: 8 }).alignItems(VerticalAlign.Center)

            Text('提示：写入采用「临时文件 + fsync + 原子重命名」，原存档会先完整备份到 自动备份（保留最近 10 份）。' +
              '修改前建议退出游戏并回到启动页；如果当前处于游戏运行中或归档校验异常，将拒绝写入。')
              .fontSize(10).fontColor(Ui.text3).margin({ top: 2, bottom: 8 })

            if (this.message.length > 0) {
              Text(this.message).fontSize(12).fontWeight(FontWeight.Bold).fontColor(this.failed ? Ui.bad : Ui.ok)
                .margin({ top: 2, bottom: 8 })
            }

            Row({ space: 10 }) {
              GameButton({ label: '应用修改', badgeName: 'check', active: !this.busy, onTap: () => { this.onApply(); } })
              GameButton({ label: '放弃并返回', badgeName: 'back', active: !this.busy, onTap: () => { this.onBack(); } })
              if (this.busy) { LoadingProgress().width(24).height(24).color(GameProfile.accent) }
            }.margin({ top: 2, bottom: 8 })
          }.width('100%').alignItems(HorizontalAlign.Start)
        }.layoutWeight(1).scrollBar(BarState.Off).align(Alignment.Top).edgeEffect(EdgeEffect.Spring)
      }
    }
    .width('100%').height('100%')
    .alignItems(HorizontalAlign.Start)
  }
}