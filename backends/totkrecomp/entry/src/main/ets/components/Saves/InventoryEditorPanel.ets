// Full offline save editor (launcher -> 存档 -> 物品/装备): stack pouches, weapon/bow/shield bonuses and fuses,
// armor, Skyview Towers and quick material actions. Item / fuse / tower / armor-rank tables come from
// rawfile/save_editor_data.json, generated from the user's own TotK 1.4.3 dump
// (see scripts/save-data-extract/README.md).
// Every write is one transactional saveOps batch: backup first, atomic replace in native, reload afterwards.
import { common } from '@kit.AbilityKit';
import { util } from '@kit.ArkTS';
import { hilog } from '@kit.PerformanceAnalysisKit';
import totk from 'libtotkrecomp.so';
import {
  SaveInventoryResult, SaveStackSlot, SaveGearSlot, SaveArmorSlot, SaveTowerItem, SaveApplyResult
} from 'libtotkrecomp.so';
import { SaveStore } from './SaveStore';
import { Ui, alpha } from '../../common/Theme';
import { GameProfile } from '../../common/GameProfile';
import { GameButton } from '../../common/Widgets';
import { icon } from '../../common/Icons';

interface SaveCatalog {
  Material: Record<string, number>;
  SpecialParts: Record<string, number>;
  KeyItem: Record<string, number>;
  Food: Record<string, number>;
  Weapon: Record<string, number>;
  Bow: Record<string, number>;
  Shield: Record<string, number>;
  Armor: Record<string, number>;
}

interface SaveSharp {
  Weapon: string[];
  Bow: string[];
  Shield: string[];
  NoLongThrow: string[];
  FiveWay: string[];
}

interface ArmorMeta {
  rank: number;
  def: number;
  next: string;
}

interface EditorData {
  version: number;
  gameVersion: string;
  names: Record<string, string>;
  catalog: SaveCatalog;
  sharp: SaveSharp;
  fuseParts: Record<string, string>;
  fuseMax: Record<string, number>;
  armorInfo: Record<string, ArmorMeta>;
}

const TOWER_NAMES: string[] = [
  'Lookout Landing', "Lindor's Brow", 'Pikida Stonegrove', 'Eldin Canyon', 'Ulri Mountain',
  'Sahasra Slope', 'Upland Zorana', 'Hyrule Field', 'Gerudo Canyon', 'Gerudo Highlands',
  'Rabella Wetlands', 'Thyphlo Ruins', 'Popla Foothills', 'Mount Lanayru', 'Rospro Pass'
];

const POUCHES: string[] = ['Material', 'SpecialParts', 'KeyItem', 'Arrow', 'Food'];

function pouchLabel(p: string): string {
  if (p === 'Material') return '材料';
  if (p === 'SpecialParts') return '左纳乌装置';
  if (p === 'KeyItem') return '重要物品';
  if (p === 'Arrow') return '箭';
  if (p === 'Food') return '料理';
  if (p === 'Weapon') return '武器';
  if (p === 'Bow') return '弓';
  if (p === 'Shield') return '盾';
  if (p === 'Armor') return '防具';
  return p;
}

function effectLabel(name: string): string {
  if (name === 'None') return '无词条';
  if (name === 'AttackUp') return '攻击力提升';
  if (name === 'AttackUpPlus') return '攻击力提升+（金色）';
  if (name === 'DurabilityUp') return '耐久度提升';
  if (name === 'DurabilityUpPlus') return '耐久度提升+（金色）';
  if (name === 'FinishBlow') return '终结一击（特殊，数值为推测）';
  if (name === 'LongThrow') return '投掷距离提升（特殊，数值为推测）';
  if (name === 'RapidFire') return '速射（特殊，数值为推测）';
  if (name === 'ThreeWayZoom') return '三连瞄准（特殊，数值为推测）';
  if (name === 'FiveWay') return '五连发';
  if (name === 'GuardUp') return '防御力提升';
  if (name === 'GuardUpPlus') return '防御力提升+（金色）';
  if (name.startsWith('0x')) return '未知词条 ' + name;
  return name;
}

function effectDefault(name: string): number {
  if (name === 'None') return 0;
  if (name === 'AttackUpPlus' || name === 'DurabilityUpPlus' || name === 'GuardUpPlus') return 10;
  if (name === 'AttackUp' || name === 'DurabilityUp' || name === 'FiveWay' || name === 'GuardUp') return 5;
  return 1;
}

function isKnownEffect(name: string): boolean {
  return name === 'None' || (name.length > 0 && !name.startsWith('0x'));
}

function rankStars(rank: number): string {
  let out = '';
  for (let i = 0; i < rank; i++) out += '★';
  return out;
}

class StackRow {
  pouch: string;
  slot: number;
  id: string;
  name: string;
  origCount: number;
  countText: string;
  editable: boolean;
  removable: boolean;
  removed: boolean = false;

  constructor(s: SaveStackSlot, names: Record<string, string>) {
    this.pouch = s.pouch;
    this.slot = s.slot;
    this.id = s.id;
    this.name = names[s.id] && names[s.id].length > 0 ? names[s.id] : s.id;
    this.origCount = s.count;
    this.countText = String(s.count);
    this.editable = s.editable;
    this.removable = s.removable;
  }
}

class GearRow {
  pouch: string;
  slot: number;
  id: string;
  name: string;
  origLife: number;
  lifeText: string;
  maxLife: number;
  origEffect: string;
  effect: string;
  origEffectValue: number;
  effectValueText: string;
  origFuse: string;
  fuse: string;
  origExtraLife: number;
  extraLifeText: string;
  origRecordLife: number;
  recordLife: number;
  fuseLifeEdited: boolean = false;
  fuseCap: number;
  locked: boolean;
  removable: boolean;
  removed: boolean = false;

  constructor(g: SaveGearSlot, names: Record<string, string>, catalogMax: number, cap: number) {
    this.pouch = g.pouch;
    this.slot = g.slot;
    this.id = g.id;
    this.name = names[g.id] && names[g.id].length > 0 ? names[g.id] : g.id;
    this.origLife = g.life;
    this.lifeText = String(g.life);
    this.maxLife = catalogMax > 0 ? catalogMax : g.maxLife;
    this.origEffect = g.effect;
    this.effect = g.effect;
    this.origEffectValue = g.effectValue;
    this.effectValueText = String(g.effectValue);
    this.origFuse = g.fuse;
    this.fuse = g.fuse;
    this.origExtraLife = g.extraLife;
    this.extraLifeText = String(g.extraLife);
    this.origRecordLife = g.recordExtraLife;
    this.recordLife = g.recordExtraLife;
    this.fuseCap = cap;
    this.locked = g.locked;
    this.removable = g.removable;
  }
}

class ArmorRow {
  slot: number;
  origId: string;
  id: string;
  name: string;
  rank: number;
  def: number;
  next: string;
  worn: boolean;
  removable: boolean;
  removed: boolean = false;

  constructor(a: SaveArmorSlot, names: Record<string, string>, armorInfo: Record<string, ArmorMeta> | null) {
    this.slot = a.slot;
    this.origId = a.id;
    this.id = a.id;
    this.name = names[a.id] && names[a.id].length > 0 ? names[a.id] : a.id;
    let rank = 1;
    let def = -1;
    let next = '';
    if (armorInfo !== null) {
      const info: ArmorMeta = armorInfo[a.id];
      if (info && info.rank > 0) {
        rank = info.rank;
        def = info.def;
        next = info.next ? info.next : '';
      }
    }
    this.rank = rank;
    this.def = def;
    this.next = next;
    this.worn = a.worn;
    this.removable = a.removable;
  }
}

class TowerRow {
  n: number;
  name: string;
  origOn: boolean;
  on: boolean;
  locked: boolean;

  constructor(t: SaveTowerItem) {
    this.n = t.n;
    this.name = t.n >= 1 && t.n <= TOWER_NAMES.length ? TOWER_NAMES[t.n - 1] : ('Tower ' + t.n);
    this.origOn = t.on;
    this.on = t.on;
    this.locked = t.locked;
  }
}

class PendingAction {
  group: string;  // stack / gear / armor
  label: string;
  op: string;

  constructor(group: string, label: string, op: string) {
    this.group = group;
    this.label = label;
    this.op = op;
  }
}

class PickerItem {
  key: string;
  label: string;
  sub: string;
  id: string;

  constructor(key: string, label: string, sub: string, id: string) {
    this.key = key;
    this.label = label;
    this.sub = sub;
    this.id = id;
  }
}

class OpSet {
  ops: string;
  count: number;

  constructor(ops: string, count: number) {
    this.ops = ops;
    this.count = count;
  }
}

@Component
export struct InventoryEditorPanel {
  @Prop slotIndex: number = 0;
  onBack: () => void = () => {};
  @State loading: boolean = true;
  @State loadError: string = '';
  @State tab: string = 'Material';
  @State stackPouch: string = 'Material';
  @State stacks: StackRow[] = [];
  @State gears: GearRow[] = [];
  @State armors: ArmorRow[] = [];
  @State towers: TowerRow[] = [];
  @State towersAvailable: boolean = false;
  @State capWeapon: number = 0;
  @State capBow: number = 0;
  @State capShield: number = 0;
  @State pending: PendingAction[] = [];
  @State dataReady: boolean = false;
  @State busy: boolean = false;
  @State message: string = '';
  @State failed: boolean = false;
  @State pickerOpen: boolean = false;
  @State pickerTitle: string = '';
  @State pickerQuery: string = '';
  @State pickerResults: PickerItem[] = [];
  @State pickerCount: string = '99';
  @State pickerTruncated: boolean = false;
  private progressPath: string = '';
  private data: EditorData | null = null;
  private pickerKind: string = '';
  private pickerPouch: string = '';
  private pickerRow: GearRow | null = null;
  private pickerAll: PickerItem[] = [];

  aboutToAppear(): void {
    this.loadAll(true);
  }

  private store(): SaveStore {
    const context = this.getUIContext().getHostContext() as common.UIAbilityContext;
    return new SaveStore(context.filesDir, context.cacheDir);
  }

  private loadData(): void {
    if (this.data !== null) {
      this.dataReady = true;
      return;
    }
    try {
      const context = this.getUIContext().getHostContext() as common.UIAbilityContext;
      const bytes = context.resourceManager.getRawFileContentSync('save_editor_data.json');
      const text = util.TextDecoder.create('utf-8').decodeToString(bytes);
      this.data = JSON.parse(text) as EditorData;
      this.dataReady = true;
    } catch (e) {
      this.data = null;
      this.dataReady = false;
      hilog.error(0x4D47, 'NGInvEdit', 'data: %{public}s', String(e));
    }
  }

  private loadAll(clearMessage: boolean): void {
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
      this.loadData();
      const r = JSON.parse(totk.saveInventory(this.progressPath)) as SaveInventoryResult;
      if (!r.ok) {
        this.loadError = r.error.length > 0 ? r.error : '无法解析 progress.sav';
        this.loading = false;
        return;
      }
      this.rebuildRows(r);
    } catch (e) {
      this.loadError = String(e);
      hilog.error(0x4D47, 'NGInvEdit', 'load: %{public}s', this.loadError);
    }
    this.loading = false;
  }

  private rebuildRows(r: SaveInventoryResult): void {
    const names: Record<string, string> = this.data !== null ? this.data.names : {};
    const catalog: SaveCatalog | null = this.data !== null ? this.data.catalog : null;
    const fuseMax: Record<string, number> | null = this.data !== null ? this.data.fuseMax : null;
    const stacks: StackRow[] = [];
    for (const s of r.stacks) stacks.push(new StackRow(s, names));
    const gears: GearRow[] = [];
    for (const g of r.gears) {
      let cmax = 0;
      let cap = 0;
      if (catalog !== null) {
        if (g.pouch === 'Weapon') cmax = catalog.Weapon[g.id] ?? 0;
        else if (g.pouch === 'Bow') cmax = catalog.Bow[g.id] ?? 0;
        else if (g.pouch === 'Shield') cmax = catalog.Shield[g.id] ?? 0;
      }
      if (fuseMax !== null && g.pouch === 'Weapon') cap = fuseMax[g.id] ?? 0;
      gears.push(new GearRow(g, names, cmax, cap));
    }
    const armors: ArmorRow[] = [];
    for (const a of r.armors) armors.push(new ArmorRow(a, names, this.data !== null ? this.data.armorInfo : null));
    const towers: TowerRow[] = [];
    for (const t of r.towers.items) towers.push(new TowerRow(t));
    this.stacks = stacks;
    this.gears = gears;
    this.armors = armors;
    this.towers = towers;
    this.towersAvailable = r.towers.available;
    this.capWeapon = r.caps.Weapon;
    this.capBow = r.caps.Bow;
    this.capShield = r.caps.Shield;
    this.pending = [];
  }

  private itemName(id: string): string {
    if (this.data !== null && this.data.names[id] && this.data.names[id].length > 0) return this.data.names[id];
    return id;
  }

  private fuseName(id: string): string {
    if (id.length === 0) return '无融合';
    if (this.data !== null && this.data.fuseParts[id] && this.data.fuseParts[id].length > 0) {
      return this.data.fuseParts[id];
    }
    return this.itemName(id);
  }

  private armorMeta(id: string): ArmorMeta | null {
    if (this.data === null) return null;
    const info: ArmorMeta = this.data.armorInfo[id];
    if (info && info.rank > 0) return info;
    return null;
  }

  private armorNext(id: string): string {
    const info = this.armorMeta(id);
    return info !== null && info.next ? info.next : '';
  }

  private armorPrev(id: string): string {
    if (this.data === null) return '';
    const all: Record<string, ArmorMeta> = this.data.armorInfo;
    for (const k of Object.keys(all)) {
      const info: ArmorMeta = all[k];
      if (info && info.next === id) return k;
    }
    return '';
  }

  private armorTitle(r: ArmorRow): string {
    return r.rank > 1 ? r.name + ' ' + rankStars(r.rank) : r.name;
  }

  private armorDefLabel(def: number): string {
    return def >= 0 ? String(def) : '?';
  }

  private hasPendingId(id: string): boolean {
    for (const p of this.pending) {
      if (p.op.indexOf('|' + id + '|') >= 0 || p.op.endsWith('|' + id)) return true;
    }
    return false;
  }

  private filteredStacks(pouch: string): StackRow[] {
    return this.stacks.filter((r: StackRow) => r.pouch === pouch);
  }

  private filteredGears(pouch: string): GearRow[] {
    return this.gears.filter((r: GearRow) => r.pouch === pouch);
  }

  private activeGearCount(pouch: string): number {
    let n = 0;
    for (const r of this.gears) {
      if (r.pouch === pouch && !r.removed) n++;
    }
    return n;
  }

  private gearTotalCount(pouch: string): number {
    let n = 0;
    for (const r of this.gears) {
      if (r.pouch === pouch) n++;
    }
    return n;
  }

  private hasRemovedGear(pouch: string): boolean {
    for (const r of this.gears) {
      if (r.pouch === pouch && r.removed) return true;
    }
    return false;
  }

  private pendingGearCount(pouch: string): number {
    let n = 0;
    const a = 'addGear|' + pouch + '|';
    const d = 'duplicate|' + pouch + '|';
    for (const p of this.pending) {
      if (p.op.startsWith(a) || p.op.startsWith(d)) n++;
    }
    return n;
  }

  private gearCap(pouch: string): number {
    if (pouch === 'Weapon') return this.capWeapon;
    if (pouch === 'Bow') return this.capBow;
    return this.capShield;
  }

  private prefixCount(pouch: string): number {
    let n = 0;
    for (const s of this.stacks) {
      if (s.pouch === pouch && !s.removed) n++;
    }
    return n;
  }

  // ---------- Picker ----------
  private openPicker(kind: string, title: string, items: PickerItem[], pouch: string, row: GearRow | null): void {
    this.pickerKind = kind;
    this.pickerTitle = title;
    this.pickerPouch = pouch;
    this.pickerRow = row;
    this.pickerAll = items;
    this.pickerQuery = '';
    this.pickerCount = '99';
    this.pickerOpen = true;
    this.refreshPickerResults();
  }

  private refreshPickerResults(): void {
    const q = this.pickerQuery.trim().toLowerCase();
    let list = this.pickerAll;
    if (q.length > 0) {
      list = this.pickerAll.filter((it: PickerItem) =>
        it.label.toLowerCase().indexOf(q) >= 0 || it.sub.toLowerCase().indexOf(q) >= 0);
    }
    this.pickerTruncated = list.length > 120;
    this.pickerResults = list.slice(0, 120);
  }

  private labelOption(id: string): string {
    return this.itemName(id);
  }

  private catalogItems(pouch: string): PickerItem[] {
    const out: PickerItem[] = [];
    if (this.data === null) return out;
    if (pouch === 'Armor') {
      const map = this.data.catalog.Armor;
      for (const id of Object.keys(map)) {
        const info = this.armorMeta(id);
        let label = this.itemName(id);
        let sub = id;
        if (info !== null) {
          if (info.rank > 1) label = label + ' ' + rankStars(info.rank);
          sub = id + ' · ★' + info.rank + ' · 防御 ' + this.armorDefLabel(info.def);
        }
        out.push(new PickerItem(pouch + ':' + id, label, sub, id));
      }
    } else {
      const map = this.catalogMap(pouch);
      if (map === null) return out;
      for (const id of Object.keys(map)) {
        out.push(new PickerItem(pouch + ':' + id, this.labelOption(id), id, id));
      }
    }
    out.sort((a: PickerItem, b: PickerItem) => a.label.localeCompare(b.label, 'zh-CN'));
    return out;
  }

  private fuseItems(): PickerItem[] {
    const out: PickerItem[] = [new PickerItem('fuse:', '无融合（清除部件）', '', '')];
    if (this.data === null) return out;
    for (const id of Object.keys(this.data.fuseParts)) {
      const label = this.fuseName(id);
      out.push(new PickerItem('fuse:' + id, label, id, id));
    }
    out.sort((a: PickerItem, b: PickerItem) => {
      if (a.id.length === 0) return -1;
      if (b.id.length === 0) return 1;
      return a.label.localeCompare(b.label, 'zh-CN');
    });
    return out;
  }

  private allowedEffects(row: GearRow): string[] {
    const out: string[] = ['None'];
    if (row.pouch === 'Shield') {
      out.push('GuardUp', 'GuardUpPlus', 'DurabilityUp', 'DurabilityUpPlus');
      return out;
    }
    out.push('AttackUp', 'AttackUpPlus', 'DurabilityUp', 'DurabilityUpPlus');
    if (this.data !== null) {
      const sh = this.data.sharp;
      if (row.pouch === 'Weapon') {
        if (sh.Weapon.indexOf(row.id) >= 0) {
          out.push('FinishBlow');
          if (sh.NoLongThrow.indexOf(row.id) < 0) out.push('LongThrow');
        }
      } else if (row.pouch === 'Bow') {
        if (sh.Bow.indexOf(row.id) >= 0) out.push('RapidFire');
        if (sh.FiveWay.indexOf(row.id) >= 0) out.push('FiveWay');
      }
    } else {
      if (row.pouch === 'Weapon') out.push('FinishBlow', 'LongThrow');
      if (row.pouch === 'Bow') out.push('RapidFire', 'FiveWay');
    }
    return out;
  }

  private openEffectPicker(row: GearRow): void {
    if (row.locked) return;
    const items: PickerItem[] = [];
    for (const e of this.allowedEffects(row)) {
      items.push(new PickerItem('effect:' + e, effectLabel(e), e, e));
    }
    this.openPicker('effect', '选择词条 · ' + row.name, items, row.pouch, row);
  }

  private openFusePicker(row: GearRow): void {
    if (row.locked || row.pouch === 'Bow') return;
    this.openPicker('fuse', '选择融合部件 · ' + row.name, this.fuseItems(), row.pouch, row);
  }

  private openStackAdd(pouch: string): void {
    if (this.data === null) {
      this.say('数据表未加载，无法添加物品', true);
      return;
    }
    this.openPicker('stackAdd', '添加' + pouchLabel(pouch), this.catalogItems(pouch), pouch, null);
  }

  private openGearAdd(pouch: string): void {
    if (this.data === null) {
      this.say('数据表未加载，无法添加装备', true);
      return;
    }
    if (this.hasRemovedGear(pouch)) {
      this.say('同一批次不能先删除再添加装备，请先应用删除或撤销删除', true);
      return;
    }
    const cap = this.gearCap(pouch);
    if (this.gearTotalCount(pouch) + this.pendingGearCount(pouch) >= cap) {
      this.say('已解锁的' + pouchLabel(pouch) + '栏已满（' + cap + ' 格）', true);
      return;
    }
    this.openPicker('gearAdd', '添加' + pouchLabel(pouch), this.catalogItems(pouch), pouch, null);
  }

  private openArmorAdd(): void {
    if (this.data === null) {
      this.say('数据表未加载，无法添加防具', true);
      return;
    }
    this.openPicker('armorAdd', '添加防具', this.catalogItems('Armor'), 'Armor', null);
  }

  private closePicker(): void {
    this.pickerOpen = false;
    this.pickerAll = [];
    this.pickerResults = [];
    this.pickerRow = null;
  }

  private onPick(it: PickerItem): void {
    if (this.busy) return;
    if (this.pickerKind === 'stackAdd') {
      const pouch = this.pickerPouch;
      const n = this.parseRange(this.pickerCount, 1, 999);
      if (isNaN(n)) {
        this.say('添加数量需为 1–999 的整数', true);
        return;
      }
      let dup = false;
      for (const s of this.stacks) {
        if (s.pouch === pouch && !s.removed && s.id === it.id) dup = true;
      }
      const addPrefix = 'addStack|' + pouch + '|' + it.id + '|';
      for (const p of this.pending) {
        if (p.op.startsWith(addPrefix)) dup = true;
      }
      if (dup) {
        this.say('背包中已拥有该物品，请直接修改已有行的数量', true);
        return;
      }
      this.pending.push(new PendingAction('stack', '添加' + pouchLabel(pouch) + '：' + it.label + ' ×' + n,
        'addStack|' + pouch + '|' + it.id + '|' + n));
      this.pending = this.pending.slice();
      this.closePicker();
    } else if (this.pickerKind === 'gearAdd') {
      const pouch = this.pickerPouch;
      const map = this.catalogMap(pouch);
      let maxLife = 70;
      if (map !== null) {
        const v = map[it.id];
        if (v !== undefined) maxLife = v;
      }
      if (this.gearTotalCount(pouch) + this.pendingGearCount(pouch) >= this.gearCap(pouch)) {
        this.say('已解锁的' + pouchLabel(pouch) + '栏已满', true);
        return;
      }
      this.pending.push(new PendingAction('gear', '添加' + pouchLabel(pouch) + '：' + it.label,
        'addGear|' + pouch + '|' + it.id + '|' + maxLife));
      this.pending = this.pending.slice();
      this.closePicker();
    } else if (this.pickerKind === 'armorAdd') {
      let dup = false;
      for (const a of this.armors) {
        if (!a.removed && a.id === it.id) dup = true;
      }
      const armorPrefix = 'addArmor|' + it.id;
      for (const p of this.pending) {
        if (p.op === armorPrefix) dup = true;
      }
      if (dup) {
        this.say('已经拥有这件防具（或已在待添加列表）：' + it.label, true);
        return;
      }
      this.pending.push(new PendingAction('armor', '添加防具：' + it.label, 'addArmor|' + it.id));
      this.pending = this.pending.slice();
      this.closePicker();
    } else if (this.pickerKind === 'effect' && this.pickerRow !== null) {
      const row = this.pickerRow;
      row.effect = it.id;
      row.effectValueText = String(effectDefault(it.id));
      this.gears = this.gears.slice();
      this.closePicker();
    } else if (this.pickerKind === 'fuse' && this.pickerRow !== null) {
      const row = this.pickerRow;
      const part = it.id;
      const wasFused = row.fuse.length > 0;
      row.fuse = part;
      row.fuseLifeEdited = false;
      if (part.length === 0) {
        row.extraLifeText = '0';
        row.recordLife = -1;
      } else if (!wasFused) {
        row.extraLifeText = String(row.fuseCap);
        row.recordLife = row.fuseCap;
      }
      this.gears = this.gears.slice();
      this.closePicker();
    }
  }

  private catalogMap(pouch: string): Record<string, number> | null {
    if (this.data === null) return null;
    if (pouch === 'Weapon') return this.data.catalog.Weapon;
    if (pouch === 'Bow') return this.data.catalog.Bow;
    if (pouch === 'Shield') return this.data.catalog.Shield;
    if (pouch === 'Armor') return this.data.catalog.Armor;
    if (pouch === 'Material') return this.data.catalog.Material;
    if (pouch === 'SpecialParts') return this.data.catalog.SpecialParts;
    if (pouch === 'KeyItem') return this.data.catalog.KeyItem;
    if (pouch === 'Food') return this.data.catalog.Food;
    return null;
  }

  // ---------- Row actions ----------
  private removePending(index: number): void {
    if (this.busy) return;
    this.pending.splice(index, 1);
    this.pending = this.pending.slice();
  }

  private toggleRemoveStack(r: StackRow): void {
    if (this.busy || !r.removable) return;
    r.removed = !r.removed;
    this.stacks = this.stacks.slice();
  }

  private toggleRemoveGear(r: GearRow): void {
    if (this.busy || !r.removable) return;
    r.removed = !r.removed;
    this.gears = this.gears.slice();
  }

  private toggleRemoveArmor(r: ArmorRow): void {
    if (this.busy || !r.removable) return;
    r.removed = !r.removed;
    this.armors = this.armors.slice();
  }

  private changeArmorRank(r: ArmorRow, newId: string): void {
    if (this.busy || r.removed || newId.length === 0 || newId === r.id) return;
    const info = this.armorMeta(newId);
    if (info === null) {
      this.say('数据表缺少该防具的强化信息：' + newId, true);
      return;
    }
    for (const a of this.armors) {
      if (a.slot !== r.slot && a.id === newId) {
        this.say('背包中已拥有该阶段防具：' + this.itemName(newId), true);
        return;
      }
    }
    for (const p of this.pending) {
      if (p.op === 'addArmor|' + newId) {
        this.say('该阶段防具已在待添加列表：' + this.itemName(newId), true);
        return;
      }
    }
    r.id = newId;
    r.name = this.itemName(newId);
    r.rank = info.rank;
    r.def = info.def;
    r.next = info.next ? info.next : '';
    this.armors = this.armors.slice();
  }

  private duplicateGear(r: GearRow): void {
    if (this.busy || r.locked) return;
    const pouch = r.pouch;
    if (this.hasRemovedGear(pouch)) {
      this.say('同一批次不能先删除再复制装备，请先应用删除或撤销删除', true);
      return;
    }
    if (this.gearTotalCount(pouch) + this.pendingGearCount(pouch) >= this.gearCap(pouch)) {
      this.say('已解锁的' + pouchLabel(pouch) + '栏已满，无法复制', true);
      return;
    }
    this.pending.push(new PendingAction('gear', '复制' + pouchLabel(pouch) + '：' + r.name,
      'duplicate|' + pouch + '|' + r.slot));
    this.pending = this.pending.slice();
  }

  private addKorok(): void {
    if (this.busy) return;
    for (const s of this.stacks) {
      if (s.pouch === 'KeyItem' && !s.removed && s.id === 'Obj_KorokNuts') {
        this.say('已经拥有呀哈哈种子，请直接改数量', true);
        return;
      }
    }
    for (const p of this.pending) {
      if (p.op.startsWith('addStack|KeyItem|Obj_KorokNuts|')) {
        this.say('呀哈哈种子已在待添加列表', true);
        return;
      }
    }
    this.pending.push(new PendingAction('stack', '添加重要物品：呀哈哈种子 ×100',
      'addStack|KeyItem|Obj_KorokNuts|100'));
    this.pending = this.pending.slice();
  }

  private fillAll999(): void {
    if (this.busy) return;
    let changed = 0;
    for (const r of this.stacks) {
      if (r.pouch === 'Material' && !r.removed && r.editable) {
        if (r.countText !== '999') changed++;
        r.countText = '999';
      }
    }
    this.stacks = this.stacks.slice();
    this.say('已把 ' + changed + ' 项材料数量填为 999，点击应用后写入', false);
  }

  private activateAllTowers(): void {
    if (this.busy) return;
    for (const t of this.towers) t.on = true;
    this.towers = this.towers.slice();
  }

  private parseRange(text: string, lo: number, hi: number): number {
    const s = text.trim();
    if (s.length === 0) return NaN;
    const n = Number(s);
    if (!Number.isFinite(n) || Math.floor(n) !== n || n < lo || n > hi) return NaN;
    return n;
  }

  // ---------- Build + apply ----------
  private validateAndBuild(): OpSet | undefined {
    const edits: string[] = [];
    const gearPouchCapCheck: string[] = ['Weapon', 'Bow', 'Shield'];
    for (const pouch of gearPouchCapCheck) {
      const pending = this.pendingGearCount(pouch);
      if (pending > 0) {
        if (this.hasRemovedGear(pouch)) {
          this.say(pouchLabel(pouch) + '：同一批次不能同时删除并添加/复制，请先应用删除或撤销', true);
          return undefined;
        }
        if (this.gearTotalCount(pouch) + pending > this.gearCap(pouch)) {
          this.say(pouchLabel(pouch) + '栏超过已解锁容量（' + this.gearCap(pouch) + ' 格），请减少或撤销', true);
          return undefined;
        }
      }
    }

    // Stack edits, removals (descending slots), then additions.
    for (const r of this.stacks) {
      if (r.removed || !r.editable) continue;
      const n = this.parseRange(r.countText, 1, 999);
      if (isNaN(n)) {
        this.say('「' + r.name + '」数量需为 1–999 的整数', true);
        return undefined;
      }
      if (n !== r.origCount) edits.push('setStack|' + r.pouch + '|' + r.slot + '|' + n);
    }
    const stackRemovals: StackRow[] = this.stacks.filter((r: StackRow) => r.removed);
    stackRemovals.sort((a: StackRow, b: StackRow) => {
      if (a.pouch !== b.pouch) return a.pouch < b.pouch ? -1 : 1;
      return b.slot - a.slot;
    });
    for (const r of stackRemovals) edits.push('remove|' + r.pouch + '|' + r.slot);
    for (const p of this.pending) {
      if (p.group === 'stack') edits.push(p.op);
    }

    // Gear edits, pending additions/duplicates, then removals (descending slots).
    for (const r of this.gears) {
      if (r.removed) continue;
      const life = this.parseRange(r.lifeText, 0, 999);
      if (isNaN(life)) {
        this.say('「' + r.name + '」耐久需为 0–999 的整数', true);
        return undefined;
      }
      let effVal = r.origEffectValue;
      if (r.effect === 'None') {
        effVal = 0;
      } else if (!r.locked) {
        if (!isKnownEffect(r.effect)) {
          if (r.effect !== r.origEffect) {
            this.say('「' + r.name + '」当前词条无法识别，请重新选择词条后再保存数值', true);
            return undefined;
          }
          effVal = r.origEffectValue;
        } else {
          effVal = this.parseRange(r.effectValueText, 0, 120);
          if (isNaN(effVal)) {
            this.say('「' + r.name + '」词条数值需为 0–120 的整数', true);
            return undefined;
          }
        }
      }
      let extra = 0;
      let rec = -1;
      if (!r.locked && r.pouch !== 'Bow' && r.fuse.length > 0 && r.pouch === 'Weapon') {
        const hi = r.fuseCap > 0 ? r.fuseCap : 999;
        extra = this.parseRange(r.extraLifeText, 0, hi);
        if (isNaN(extra)) {
          this.say('「' + r.name + '」融合耐久需为 0–' + hi + ' 的整数', true);
          return undefined;
        }
        rec = r.fuseLifeEdited ? extra : Math.max(r.recordLife, extra);
      }
      if (life !== r.origLife) edits.push('setGearLife|' + r.pouch + '|' + r.slot + '|' + life);
      if (!r.locked && (r.effect !== r.origEffect || effVal !== r.origEffectValue)) {
        edits.push('setEffect|' + r.pouch + '|' + r.slot + '|' + r.effect + '|' + effVal);
      }
      if (!r.locked && r.pouch !== 'Bow') {
        const newExtra = r.fuse.length === 0 ? 0 : (r.pouch === 'Weapon' ? extra : r.origExtraLife);
        const newRec = r.fuse.length === 0 ? -1 : (r.pouch === 'Weapon' ? rec : r.origRecordLife);
        if (r.fuse !== r.origFuse || newExtra !== r.origExtraLife || newRec !== r.origRecordLife) {
          edits.push('setFuse|' + r.pouch + '|' + r.slot + '|' + r.fuse + '|' + newExtra + '|' + newRec);
        }
      }
    }
    for (const p of this.pending) {
      if (p.group === 'gear') edits.push(p.op);
    }
    const gearRemovals: GearRow[] = this.gears.filter((r: GearRow) => r.removed);
    gearRemovals.sort((a: GearRow, b: GearRow) => {
      if (a.pouch !== b.pouch) return a.pouch < b.pouch ? -1 : 1;
      return b.slot - a.slot;
    });
    for (const r of gearRemovals) edits.push('remove|' + r.pouch + '|' + r.slot);

    // Armor rank/id edits, then removals (descending), then pending armor additions.
    for (const r of this.armors) {
      if (!r.removed && r.id !== r.origId) edits.push('setArmor|' + r.slot + '|' + r.id);
    }
    const armorRemovals: ArmorRow[] = this.armors.filter((r: ArmorRow) => r.removed);
    armorRemovals.sort((a: ArmorRow, b: ArmorRow) => b.slot - a.slot);
    for (const r of armorRemovals) edits.push('remove|Armor|' + r.slot);
    for (const p of this.pending) {
      if (p.group === 'armor') edits.push(p.op);
    }

    // Towers.
    for (const t of this.towers) {
      if (t.locked && t.origOn && !t.on) {
        this.say('监视堡垒是剧情推进的塔，不能关闭', true);
        return undefined;
      }
      if (t.on !== t.origOn) edits.push('tower|' + t.n + '|' + (t.on ? '1' : '0'));
    }

    if (edits.length === 0) return new OpSet('', 0);
    return new OpSet(edits.join('\n'), edits.length);
  }

  private onApply(): void {
    if (this.busy) return;
    if (totk.isStarted()) {
      this.say('游戏正在运行，先回到启动页（结束游戏）再修改存档', true);
      return;
    }
    const set = this.validateAndBuild();
    if (set === undefined) return;
    if (set.count === 0) {
      this.say('没有改动', false);
      return;
    }
    const ops = set.ops;
    this.getUIContext().showAlertDialog({
      title: '写入存档位 ' + this.slotIndex + '？',
      message: '将执行 ' + set.count + ' 条修改操作（物品数量/增删、装备耐久/词条/融合、防具升阶/降阶/增删、天空之塔）。\n\n' +
        '写入前会自动备份当前全部存档；所有操作作为一个批次校验，任一失败则不写入。请确保游戏未运行。',
      primaryButton: { value: '取消', action: () => {} },
      secondaryButton: { value: '写入', action: () => { this.applyOps(ops); } }
    });
  }

  private applyOps(ops: string): void {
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
      const r = JSON.parse(totk.saveOps(this.progressPath, ops, {}, false)) as SaveApplyResult;
      if (!r.ok) {
        this.say('写入失败：' + (r.error.length > 0 ? r.error : '未知错误') + '（原存档未变；备份：' + backup + '）', true);
        this.busy = false;
        return;
      }
      const msg = (r.fields > 0 ? '已写入 ' + r.fields + ' 项修改（' + r.changes + ' 处底层数值）' : '没有数值变化') +
        '；原存档已备份为 ' + backup + '。重新进入游戏并读取该存档后生效。';
      this.busy = false;
      this.loadAll(false);
      this.message = msg;
      this.failed = false;
      this.getUIContext().getPromptAction().showToast({ message: '存档修改已写入' });
    } catch (e) {
      this.busy = false;
      this.say('写入失败：' + ((e as Error).message ?? String(e)), true);
      hilog.error(0x4D47, 'NGInvEdit', 'apply: %{public}s', String(e));
    }
  }

  private say(text: string, failed: boolean): void {
    this.message = text;
    this.failed = failed;
    if (failed) hilog.error(0x4D47, 'NGInvEdit', '%{public}s', text);
  }

  // ---------- UI builders ----------
  @Builder
  private tabChip(key: string, label: string) {
    Text(label)
      .fontSize(12)
      .fontWeight(FontWeight.Bolder)
      .fontColor(this.tab === key ? '#0B1118' : Ui.text2)
      .padding({ left: 12, right: 12, top: 7, bottom: 7 })
      .margin({ right: 6, bottom: 6 })
      .borderRadius(10)
      .backgroundColor(this.tab === key ? GameProfile.accent : alpha(Ui.card2, 0.9))
      .border({ width: 1, color: this.tab === key ? GameProfile.accent : Ui.line })
      .onClick(() => { if (!this.busy) this.tab = key; });
  }

  @Builder
  private pouchChip(key: string) {
    Text(pouchLabel(key))
      .fontSize(11)
      .fontWeight(FontWeight.Bold)
      .fontColor(this.stackPouch === key ? GameProfile.accent : Ui.text3)
      .padding({ left: 10, right: 10, top: 5, bottom: 5 })
      .margin({ right: 6, bottom: 4 })
      .borderRadius(8)
      .backgroundColor(this.stackPouch === key ? alpha(GameProfile.accent, 0.16) : alpha(Ui.bg2, 0.7))
      .border({ width: 1, color: this.stackPouch === key ? alpha(GameProfile.accent, 0.55) : Ui.line })
      .onClick(() => { if (!this.busy) this.stackPouch = key; });
  }

  @Builder
  private smallButton(label: string, danger: boolean, active: boolean, onTap: () => void) {
    Text(label)
      .fontSize(11).fontWeight(FontWeight.Bold)
      .fontColor(!active ? Ui.text3 : (danger ? Ui.bad : GameProfile.accent))
      .padding({ left: 9, right: 9, top: 5, bottom: 5 })
      .borderRadius(8)
      .backgroundColor(danger ? alpha(Ui.bad, 0.12) : alpha(GameProfile.accent, 0.12))
      .border({ width: 1, color: danger ? alpha(Ui.bad, 0.4) : alpha(GameProfile.accent, 0.4) })
      .opacity(active && !this.busy ? 1 : 0.4)
      .onClick(() => { if (active && !this.busy) onTap(); })
  }

  @Builder
  private sectionHint(title: string, hint: string) {
    Column() {
      Text(title).fontSize(13).fontWeight(FontWeight.Bolder).fontColor(GameProfile.accent).margin({ top: 6, bottom: 2 })
      Text(hint).fontSize(10).fontColor(Ui.text3).margin({ bottom: 6 }).maxLines(4)
    }.width('100%').alignItems(HorizontalAlign.Start)
  }

  // @Builder value parameters are cached by ArkUI and will not refresh when stackPouch changes;
  // these two builders read this.stackPouch directly so switching sub-tabs updates the label and hint.
  @Builder
  private stackHeaderHint() {
    Column() {
      Text(pouchLabel(this.stackPouch) + '（' + this.prefixCount(this.stackPouch) + ' 项）')
        .fontSize(13).fontWeight(FontWeight.Bolder).fontColor(GameProfile.accent).margin({ top: 6, bottom: 2 })
      Text(this.stackHint()).fontSize(10).fontColor(Ui.text3).margin({ bottom: 6 }).maxLines(4)
    }.width('100%').alignItems(HorizontalAlign.Start)
  }

  @Builder
  private stackAddButton() {
    Text('添加' + pouchLabel(this.stackPouch))
      .fontSize(11).fontWeight(FontWeight.Bold)
      .fontColor(GameProfile.accent)
      .padding({ left: 9, right: 9, top: 5, bottom: 5 })
      .borderRadius(8)
      .backgroundColor(alpha(GameProfile.accent, 0.12))
      .border({ width: 1, color: alpha(GameProfile.accent, 0.4) })
      .opacity(this.busy ? 0.4 : 1)
      .onClick(() => { if (!this.busy) this.openStackAdd(this.stackPouch); })
  }

  @Builder
  private pendingBox() {
    if (this.pending.length > 0) {
      Column() {
        Text('待添加 / 待复制（' + this.pending.length + '）').fontSize(12).fontWeight(FontWeight.Bolder).fontColor(GameProfile.accent)
          .margin({ bottom: 4 })
        ForEach(this.pending, (p: PendingAction, i: number) => {
          Row() {
            Text(p.label).fontSize(11).fontColor(Ui.text).layoutWeight(1).maxLines(2)
            this.smallButton('撤销', true, true, () => { this.removePending(i); })
          }.width('100%').padding({ top: 3, bottom: 3 })
        }, (p: PendingAction, i: number) => 'pending:' + i + ':' + p.op)
      }
      .width('100%').padding(8).margin({ top: 4, bottom: 6 })
      .borderRadius(10).backgroundColor(alpha(GameProfile.accent, 0.08))
      .border({ width: 1, color: alpha(GameProfile.accent, 0.3) })
    }
  }

  @Builder
  private stackPanel() {
    Column() {
      Scroll() {
        Row() {
          ForEach(POUCHES, (p: string) => { this.pouchChip(p); }, (p: string) => 'pouch:' + p)
        }
      }.scrollable(ScrollDirection.Horizontal).scrollBar(BarState.Off).width('100%')

      this.stackHeaderHint()

      Row() {
        if (this.stackPouch === 'Material' || this.stackPouch === 'SpecialParts' || this.stackPouch === 'KeyItem'
          || this.stackPouch === 'Food') {
          this.stackAddButton()
          if (this.stackPouch === 'Material') {
            this.smallButton('材料全部设为 999', false, true, () => { this.fillAll999(); })
          }
        }
        if (this.stackPouch === 'KeyItem') {
          this.smallButton('添加呀哈哈种子 ×100', false, true, () => { this.addKorok(); })
        }
      }.width('100%').margin({ bottom: 6 })

      this.pendingBox()

      ForEach(this.filteredStacks(this.stackPouch), (r: StackRow) => {
        Row() {
          Column() {
            Text(r.name).fontSize(13).fontWeight(FontWeight.Bold).fontColor(r.removed ? Ui.text3 : Ui.text)
              .decoration({ type: r.removed ? TextDecorationType.LineThrough : TextDecorationType.None })
            Text(r.id + ' · 槽 ' + r.slot).fontSize(9).fontColor(Ui.text3).margin({ top: 1 })
          }.layoutWeight(1).alignItems(HorizontalAlign.Start).margin({ right: 6 })

          if (r.removed) {
            Text('待删除').fontSize(11).fontWeight(FontWeight.Bold).fontColor(Ui.bad).margin({ right: 6 })
            this.smallButton('撤销', false, true, () => { this.toggleRemoveStack(r); })
          } else {
            if (r.editable) {
              TextInput({ text: r.countText })
                .type(InputType.Number)
                .fontSize(13).fontColor(Ui.text).textAlign(TextAlign.Center)
                .width(68).height(32).padding({ left: 2, right: 2 })
                .backgroundColor(alpha(Ui.bg2, 0.9))
                .borderRadius(8).border({ width: 1, color: alpha(GameProfile.accent, 0.45) })
                .onChange((v: string) => { r.countText = v; })
            } else {
              Text(String(r.origCount)).fontSize(12).fontColor(Ui.text3).width(68).textAlign(TextAlign.Center)
            }
            if (r.removable) {
              Blank().width(6)
              this.smallButton('删除', true, true, () => { this.toggleRemoveStack(r); })
            }
          }
        }.width('100%').padding({ top: 7, bottom: 7 }).border({ width: { bottom: 1 }, color: Ui.line })
      }, (r: StackRow) => 'stack:' + r.pouch + ':' + r.slot + ':' + r.id + ':' + (r.removed ? 'x' : 'a'))
    }.width('100%').alignItems(HorizontalAlign.Start)
  }

  private stackHint(): string {
    if (this.stackPouch === 'Material') return '修改已有材料数量、添加新物品（1–999）或删除；材料可一键全部设为 999。';
    if (this.stackPouch === 'SpecialParts') return '修改/添加/删除左纳乌装置。装置数量存放在无名哈希字段中，已按原存档结构处理。';
    if (this.stackPouch === 'KeyItem') return '重要物品不可删除；可修改数量，或从 18 种可堆叠重要物品中选一项添加（祝福之光、贤者的遗志、心/精力容器、克洛格的果实、魔犹伊的遗失物、左纳乌能源结晶等；数量按槽位上限 999 约束）；「添加呀哈哈种子 ×100」为快捷操作。只改背包数量，不增加地图/Pad 的已发现或任务统计。';
    if (this.stackPouch === 'Arrow') return '只读与修改数量；箭不可在此删除或添加。';
    if (this.stackPouch === 'Food') return '料理不可删除；可修改已有料理数量，或从 68 种固定 ID 料理中选一项添加（水煮蛋、烤兽肉/烤禽肉/烤鱼、烤苹果、冰冻鱼/肉等，数量 1–999）。仅支持效果由物品 ID 决定的静态料理，不生成多材料自定义料理（动态配方/词条），也不改图鉴或料理手册记录。';
    return '料理可修改已有堆叠数量，不可添加或删除。';
  }

  @Builder
  private pillButton(label: string, active: boolean, onClick: () => void) {
    Text(label)
      .fontSize(11).fontWeight(FontWeight.Bold).fontColor(active ? GameProfile.accent : Ui.text3)
      .padding({ left: 9, right: 9, top: 6, bottom: 6 })
      .borderRadius(8)
      .backgroundColor(alpha(Ui.card2, 0.9))
      .border({ width: 1, color: active ? alpha(GameProfile.accent, 0.5) : Ui.line })
      .maxLines(1).textOverflow({ overflow: TextOverflow.Ellipsis })
      .layoutWeight(1)
      .onClick(() => { if (!this.busy) onClick(); });
  }

  @Builder
  private gearRowCard(r: GearRow) {
    Column() {
      Row() {
        Column() {
          Text(r.name).fontSize(13).fontWeight(FontWeight.Bolder).fontColor(r.removed ? Ui.text3 : Ui.text)
            .decoration({ type: r.removed ? TextDecorationType.LineThrough : TextDecorationType.None })
          Text(r.id + ' · 槽 ' + r.slot + (r.locked ? ' · 剧情物品' : '')).fontSize(9).fontColor(Ui.text3).margin({ top: 1 })
        }.layoutWeight(1).alignItems(HorizontalAlign.Start).margin({ right: 6 })

        if (r.removed) {
          this.smallButton('撤销删除', false, true, () => { this.toggleRemoveGear(r); })
        } else {
          if (!r.locked) {
            this.smallButton('复制', false, true, () => { this.duplicateGear(r); })
            if (r.removable) {
              Blank().width(4)
              this.smallButton('删除', true, true, () => { this.toggleRemoveGear(r); })
            }
          }
        }
      }.width('100%')

      if (!r.removed) {
        Row() {
          Text('耐久').fontSize(11).fontColor(Ui.text3).width(52)
          TextInput({ text: r.lifeText })
            .type(InputType.Number).fontSize(12).fontColor(Ui.text).textAlign(TextAlign.Center)
            .width(64).height(30).padding({ left: 2, right: 2 })
            .backgroundColor(alpha(Ui.bg2, 0.9)).borderRadius(8)
            .border({ width: 1, color: alpha(GameProfile.accent, 0.45) })
            .onChange((v: string) => { r.lifeText = v; })
          Text('/ 最大 ' + r.maxLife).fontSize(10).fontColor(Ui.text3).margin({ left: 6 })
        }.width('100%').margin({ top: 7 })

        Row() {
          Text('词条').fontSize(11).fontColor(Ui.text3).width(52)
          if (r.locked) {
            Text(effectLabel(r.effect)).fontSize(11).fontColor(Ui.text3).layoutWeight(1)
          } else {
            this.pillButton(effectLabel(r.effect), r.effect !== 'None', () => { this.openEffectPicker(r); })
            if (r.effect !== 'None' && isKnownEffect(r.effect)) {
              TextInput({ text: r.effectValueText })
                .type(InputType.Number).fontSize(12).fontColor(Ui.text).textAlign(TextAlign.Center)
                .width(56).height(30).padding({ left: 2, right: 2 }).margin({ left: 6 })
                .backgroundColor(alpha(Ui.bg2, 0.9)).borderRadius(8)
                .border({ width: 1, color: alpha(GameProfile.accent, 0.45) })
                .onChange((v: string) => { r.effectValueText = v; })
            } else if (r.effect !== 'None') {
              Text('未知/不可用，保持不动').fontSize(9).fontColor(Ui.text3).margin({ left: 6 })
            }
          }
        }.width('100%').margin({ top: 6 }).alignItems(VerticalAlign.Center)

        if (r.pouch !== 'Bow') {
          Row() {
            Text('融合').fontSize(11).fontColor(Ui.text3).width(52)
            if (r.locked) {
              Text(this.fuseName(r.fuse)).fontSize(11).fontColor(Ui.text3).layoutWeight(1)
            } else {
              this.pillButton(this.fuseName(r.fuse), r.fuse.length > 0, () => { this.openFusePicker(r); })
              if (r.fuse.length > 0) {
                Blank().width(6)
                this.smallButton('清除', true, true, () => {
                  r.fuse = '';
                  r.extraLifeText = '0';
                  r.recordLife = -1;
                  r.fuseLifeEdited = false;
                  this.gears = this.gears.slice();
                })
              }
            }
          }.width('100%').margin({ top: 6 }).alignItems(VerticalAlign.Center)

          if (r.pouch === 'Weapon' && r.fuse.length > 0) {
            Row() {
              Text('融合耐久').fontSize(11).fontColor(Ui.text3).width(52)
              TextInput({ text: r.extraLifeText })
                .type(InputType.Number).fontSize(12).fontColor(r.locked ? Ui.text3 : Ui.text).textAlign(TextAlign.Center)
                .width(64).height(30).padding({ left: 2, right: 2 })
                .backgroundColor(alpha(Ui.bg2, 0.9)).borderRadius(8)
                .border({ width: 1, color: alpha(GameProfile.accent, 0.45) })
                .enabled(!r.locked && !this.busy)
                .onChange((v: string) => {
                  r.extraLifeText = v;
                  r.fuseLifeEdited = true;
                })
              Text('/ 上限 ' + r.fuseCap).fontSize(10).fontColor(Ui.text3).margin({ left: 6 })
            }.width('100%').margin({ top: 6 }).alignItems(VerticalAlign.Center)
          }
        }
      }
    }
    .width('100%').padding(9).margin({ bottom: 7 }).borderRadius(12)
    .backgroundColor(alpha(Ui.card2, r.removed ? 0.5 : 0.92))
    .border({ width: 1, color: Ui.line })
    .alignItems(HorizontalAlign.Start)
  }

  @Builder
  private gearPanel(pouch: string) {
    Column() {
      this.sectionHint(pouchLabel(pouch) + '（已用 ' + this.activeGearCount(pouch) + ' / 容量 ' + this.gearCap(pouch) + '）',
        pouch === 'Weapon'
          ? '可改耐久、词条、融合部件与融合耐久；复制会完整复制词条和融合。大师之剑等剧情物品已锁定。'
          : (pouch === 'Bow' ? '弓可改耐久与词条，不能融合余料；五连发/速射等词条按游戏内装备表过滤。'
            : '盾可改耐久、词条与融合部件；盾融合不增加耐久。'))

      Row() {
        this.smallButton('添加' + pouchLabel(pouch), false,
          !this.hasRemovedGear(pouch) && this.gearTotalCount(pouch) + this.pendingGearCount(pouch) < this.gearCap(pouch),
          () => { this.openGearAdd(pouch); })
      }.width('100%').margin({ bottom: 6 })

      this.pendingBox()

      ForEach(this.filteredGears(pouch), (r: GearRow) => {
        this.gearRowCard(r)
      }, (r: GearRow) => 'gear:' + r.pouch + ':' + r.slot + ':' + r.id + ':' + r.removed + ':' + r.fuse + ':' + r.effect)
    }.width('100%').alignItems(HorizontalAlign.Start)
  }

  @Builder
  private armorPanel() {
    Column() {
      this.sectionHint('防具（' + this.armors.filter((r: ArmorRow) => !r.removed).length + ' 件）',
        '显示强化阶段（★1–5）与基础防御力；可沿强化链逐级升阶/降阶（直接替换该槽位防具 ID，保留槽位与穿戴状态），也可添加或删除。穿在身上的防具不能删除；目标阶段已拥有时不可重复设置。')

      Row() {
        this.smallButton('添加防具', false, true, () => { this.openArmorAdd(); })
      }.width('100%').margin({ bottom: 6 })

      this.pendingBox()

      ForEach(this.armors, (r: ArmorRow) => {
        Row() {
          Column() {
            Text(this.armorTitle(r)).fontSize(13).fontWeight(FontWeight.Bold).fontColor(r.removed ? Ui.text3 : Ui.text)
              .decoration({ type: r.removed ? TextDecorationType.LineThrough : TextDecorationType.None })
            Text(r.id + ' · 槽 ' + r.slot + ' · ★' + r.rank + ' · 防御 ' + this.armorDefLabel(r.def))
              .fontSize(9).fontColor(Ui.text3).margin({ top: 1 })
          }.layoutWeight(1).alignItems(HorizontalAlign.Start).margin({ right: 6 })
          if (r.removed) {
            Text('待删除').fontSize(11).fontWeight(FontWeight.Bold).fontColor(Ui.bad).margin({ right: 6 })
            this.smallButton('撤销', false, true, () => { this.toggleRemoveArmor(r); })
          } else {
            if (r.worn) {
              Text('穿戴中').fontSize(10).fontWeight(FontWeight.Bold).fontColor(GameProfile.accent).margin({ right: 4 })
            }
            this.smallButton('降阶', false, this.armorPrev(r.id).length > 0,
              () => { this.changeArmorRank(r, this.armorPrev(r.id)); })
            Blank().width(4)
            this.smallButton('升阶', false, this.armorNext(r.id).length > 0,
              () => { this.changeArmorRank(r, this.armorNext(r.id)); })
            Blank().width(4)
            if (r.removable) {
              this.smallButton('删除', true, true, () => { this.toggleRemoveArmor(r); })
            }
          }
        }.width('100%').padding({ top: 7, bottom: 7 }).border({ width: { bottom: 1 }, color: Ui.line })
      }, (r: ArmorRow) => 'armor:' + r.slot + ':' + r.id + ':' + r.removed + ':' + r.worn)
    }.width('100%').alignItems(HorizontalAlign.Start)
  }

  @Builder
  private towerPanel() {
    Column() {
      this.sectionHint('天空之塔（' + this.towers.filter((r: TowerRow) => r.on).length + ' / 15 已开启）',
        '开启会同时写入已激活、已开放与已发现三个标记；关闭只清除已激活/已开放，保留地图地名。监视堡垒随剧情推进，开启后不可关闭。')

      if (!this.towersAvailable) {
        Text('此存档没有天空之塔字段（可能尚未推进到解锁）。').fontSize(12).fontColor(Ui.text3).margin({ top: 6 })
      } else {
        Row() {
          this.smallButton('全部开启', false, true, () => { this.activateAllTowers(); })
        }.width('100%').margin({ bottom: 6 })
        ForEach(this.towers, (r: TowerRow) => {
          Row() {
            Column() {
              Text((r.n < 10 ? '0' : '') + r.n + ' · ' + r.name + ' Skyview Tower').fontSize(12).fontWeight(FontWeight.Bold)
                .fontColor(Ui.text)
              Text(r.locked ? '已激活 · 剧情推进，不可关闭' : (r.on ? '已激活' : '未激活')).fontSize(10)
                .fontColor(r.on ? GameProfile.accent : Ui.text3).margin({ top: 2 })
            }.layoutWeight(1).alignItems(HorizontalAlign.Start).margin({ right: 8 })
            Toggle({ type: ToggleType.Switch, isOn: r.on })
              .selectedColor(GameProfile.accent)
              .enabled(!r.locked && !this.busy)
              .onChange((isOn: boolean) => {
                r.on = isOn;
                this.towers = this.towers.slice();
              })
          }.width('100%').padding({ top: 7, bottom: 7 }).border({ width: { bottom: 1 }, color: Ui.line })
        }, (r: TowerRow) => 'tower:' + r.n + ':' + r.on + ':' + r.locked)
      }
    }.width('100%').alignItems(HorizontalAlign.Start)
  }

  @Builder
  private pickerOverlay() {
    Column() {
      Column() {
        Row() {
          Text(this.pickerTitle).fontSize(14).fontWeight(FontWeight.Bolder).fontColor(Ui.text).layoutWeight(1)
          Stack() {
            Image(icon('close')).width(16).height(16).fillColor(Ui.text2)
          }.width(32).height(32).borderRadius(16).backgroundColor(alpha(Ui.card2, 0.9))
          .onClick(() => { if (!this.busy) this.closePicker(); })
        }.width('100%').margin({ bottom: 8 })

        if (this.pickerKind === 'stackAdd') {
          Row() {
            Text('添加数量（1–999）').fontSize(11).fontColor(Ui.text3).layoutWeight(1)
            TextInput({ text: this.pickerCount })
              .type(InputType.Number).fontSize(13).fontColor(Ui.text).textAlign(TextAlign.Center)
              .width(80).height(32).padding({ left: 2, right: 2 })
              .backgroundColor(alpha(Ui.bg2, 0.9)).borderRadius(8)
              .border({ width: 1, color: alpha(GameProfile.accent, 0.45) })
              .onChange((v: string) => { this.pickerCount = v; })
          }.width('100%').margin({ bottom: 8 })
        }

        TextInput({ placeholder: '搜索名称或 ID…', text: this.pickerQuery })
          .fontSize(12).fontColor(Ui.text)
          .height(36).backgroundColor(alpha(Ui.bg2, 0.9)).borderRadius(9)
          .border({ width: 1, color: alpha(GameProfile.accent, 0.35) })
          .onChange((v: string) => {
            this.pickerQuery = v;
            this.refreshPickerResults();
          })
          .margin({ bottom: 6 })

        if (this.pickerTruncated) {
          Text('结果较多，仅显示前 120 项；请输入关键词缩小范围。').fontSize(10).fontColor(Ui.text3).margin({ bottom: 4 })
        }

        Scroll() {
          Column() {
            if (this.pickerResults.length === 0) {
              Text('没有匹配项').fontSize(12).fontColor(Ui.text3).padding(12)
            }
            ForEach(this.pickerResults, (it: PickerItem) => {
              Row() {
                Column() {
                  Text(it.label).fontSize(12).fontWeight(FontWeight.Bold).fontColor(Ui.text).maxLines(2)
                    .textOverflow({ overflow: TextOverflow.Ellipsis })
                  if (it.sub.length > 0) {
                    Text(it.sub).fontSize(9).fontColor(Ui.text3).margin({ top: 1 })
                  }
                }.layoutWeight(1).alignItems(HorizontalAlign.Start).margin({ right: 6 })
              }
              .width('100%').padding({ top: 8, bottom: 8 }).border({ width: { bottom: 1 }, color: Ui.line })
              .onClick(() => { this.onPick(it); })
            }, (it: PickerItem) => it.key)
          }.width('100%').alignItems(HorizontalAlign.Start)
        }.layoutWeight(1).scrollBar(BarState.Off).align(Alignment.Top)
      }
      .width('92%').height('86%').padding(12).borderRadius(16)
      .backgroundColor(Ui.bg)
      .border({ width: 1, color: alpha(GameProfile.accent, 0.4) })
    }
    .width('100%').height('100%').justifyContent(FlexAlign.Center).alignItems(HorizontalAlign.Center)
    .backgroundColor('#B0000000')
  }

  build() {
    Stack() {
      Column() {
        Row() {
          Stack() {
            Image(icon('back')).width(16).height(16).fillColor(Ui.text2)
          }.width(34).height(34).borderRadius(17).backgroundColor(alpha(Ui.card2, 0.9))
          .onClick(() => { if (!this.busy) this.onBack(); })
          Column() {
            Text('物品与装备 · 存档位 ' + this.slotIndex).fontSize(15).fontWeight(FontWeight.Bolder).fontColor(Ui.text)
            Text('离线编辑 progress.sav · 写入前自动备份 · 数据表来自本机游戏 1.4.3')
              .fontSize(10).fontColor(Ui.text3).margin({ top: 2 }).maxLines(1).textOverflow({ overflow: TextOverflow.Ellipsis })
          }.alignItems(HorizontalAlign.Start).layoutWeight(1).margin({ left: 10 })
        }.width('100%').margin({ bottom: 6 })

        if (this.loading) {
          Column() {
            LoadingProgress().width(34).height(34).color(GameProfile.accent)
            Text('正在读取背包与装备…').fontSize(12).fontColor(Ui.text3).margin({ top: 8 })
          }.width('100%').layoutWeight(1).justifyContent(FlexAlign.Center)
        } else if (this.loadError.length > 0) {
          Column() {
            Text('无法读取存档').fontSize(14).fontWeight(FontWeight.Bolder).fontColor(Ui.bad)
            Text(this.loadError).fontSize(12).fontColor(Ui.text3).margin({ top: 6 })
            GameButton({ label: '重试', badgeName: 'restore', active: true, onTap: () => { this.loadAll(true); } }).margin({ top: 12 })
          }.width('100%').layoutWeight(1).justifyContent(FlexAlign.Center)
        } else {
          Scroll() {
            Row() {
              this.tabChip('Material', '物品')
              this.tabChip('Weapon', '武器')
              this.tabChip('Bow', '弓')
              this.tabChip('Shield', '盾')
              this.tabChip('Armor', '防具')
              this.tabChip('Tower', '天空之塔')
            }
          }.scrollable(ScrollDirection.Horizontal).scrollBar(BarState.Off).width('100%')

          Scroll() {
            Column() {
              if (this.tab === 'Material' || this.tab === 'SpecialParts' || this.tab === 'KeyItem'
                || this.tab === 'Arrow' || this.tab === 'Food') {
                this.stackPanel()
              } else if (this.tab === 'Weapon' || this.tab === 'Bow' || this.tab === 'Shield') {
                this.gearPanel(this.tab)
              } else if (this.tab === 'Armor') {
                this.armorPanel()
              } else if (this.tab === 'Tower') {
                this.towerPanel()
              }

              Text('说明：装备词条按游戏内 SharpInfo 表过滤可用项；FinishBlow / LongThrow / RapidFire 等特殊词条的默认数值参考社区修改器，属于推测值，建议优先使用常规加成。' +
                '词条数值范围 0–120，耐久 0–999，融合耐久上限来自游戏包 PouchActorInfo。写入前会强制备份，归档异常或游戏运行中会拒绝写入。')
                .fontSize(10).fontColor(Ui.text3).margin({ top: 8, bottom: 8 })

              if (this.message.length > 0) {
                Text(this.message).fontSize(12).fontWeight(FontWeight.Bold).fontColor(this.failed ? Ui.bad : Ui.ok)
                  .margin({ top: 2, bottom: 8 })
              }
            }.width('100%').alignItems(HorizontalAlign.Start)
          }.layoutWeight(1).scrollBar(BarState.Off).align(Alignment.Top).edgeEffect(EdgeEffect.Spring)

          Row({ space: 10 }) {
            GameButton({ label: '应用修改', badgeName: 'check', active: !this.busy, onTap: () => { this.onApply(); } })
            GameButton({ label: '返回', badgeName: 'back', active: !this.busy, onTap: () => { this.onBack(); } })
            if (this.busy) { LoadingProgress().width(24).height(24).color(GameProfile.accent) }
          }.width('100%').margin({ top: 2, bottom: 4 })
        }
      }
      .width('100%').height('100%').alignItems(HorizontalAlign.Start)

      if (this.pickerOpen) {
        this.pickerOverlay()
      }
    }.width('100%').height('100%')
  }
}