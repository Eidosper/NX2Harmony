// libtotkrecomp.so: totkrecomp OHOS native bridge. The game runtime (libmain.so) is loaded by SDL3 when the game
// page's XComponent surface is created; these calls return safe defaults until the runtime exports its OHOS hooks.
export const start: (filesDir: string) => string;
export const isStarted: () => boolean;
export const gameVersion: () => string;
export const setEnv: (key: string, value: string) => string;
export const setDisplayMaxHz: (hz: number) => boolean;
export const setDisplayHdrInfo: (mask: number, nits: number) => boolean;
export const setOpenGtxInfo: (packageName: string, versionName: string, width: number, height: number) => boolean;
export const getTouchInputEpoch: () => number;
export const setTouchButton: (pointerId: number, mask: number, down: boolean, epoch: number) => boolean;
export const setTouchStick: (pointerId: number, side: number, x: number, y: number, epoch: number) => boolean;
export const addTouchLook: (pointerId: number, dx: number, dy: number, epoch: number) => boolean;
export const releaseTouchPointer: (pointerId: number, epoch: number) => boolean;
export const cancelTouchPointer: (pointerId: number, epoch: number) => boolean;
export const setPadKey: (bit: number, down: boolean) => void;
export interface GamepadStatus {
  count: number;
  name: string;
}
export const gamepadStatus: () => GamepadStatus;
export interface BootStatus {
  stage: string;
  detail: string;
  done: number;
  total: number;
  items: boolean;
  frames: number;
  elapsed: number;
}
export const bootStatus: () => BootStatus;
export const setForeground: (on: boolean) => void;
export interface PerfStats {
  fps: number;
  frames: number;
  workMs: number;
  cpuMs: number;
  gpuMs: number;
  dyn: number;
  asyncOn: boolean;
  nativeOn: boolean;
}
export const perfStats: () => PerfStats;
// Starts the in-game load test (diagnostics page): samples present frames after a 3 s warm-up and writes
// files/android/load-test.txt. Returns false if already running, out of range, or called before the runtime is loaded.
export const startLoadTest: (seconds: number) => boolean;
export interface TextRequest {
  serial: number;
  prompt: string;
  initial: string;
  maxLength: number;
  minLength: number;
  digitsOnly: boolean;
  secure: boolean;
}
export const onTextInput: (callback: (request: TextRequest) => void) => boolean;
export const textInputDone: (serial: number, text: string | null) => boolean;
export interface SaveField {
  key: string;
  group: string;
  isFloat: boolean;
  value: number;
  min: number;
  max: number;
  step: number;
  editable: boolean;
  note: string;
}
export interface SaveInspect {
  ok: boolean;
  error: string;
  size: number;
  worn: number;
  fields: SaveField[];
}
export const saveInspect: (progressPath: string) => string;
export interface SaveApplyResult {
  ok: boolean;
  error: string;
  changes: number;
  fields: number;
  repaired: number;
}
// edits: field key -> new value; only fields present are written. repair refills all worn weapons/bows/shields.
export const saveApply: (progressPath: string, edits: Record<string, number>, repair: boolean) => string;
export interface SaveStackSlot {
  pouch: string;
  slot: number;
  id: string;
  count: number;
  editable: boolean;
  removable: boolean;
}
export interface SaveGearSlot {
  pouch: string;
  slot: number;
  id: string;
  life: number;
  maxLife: number;
  effectHash: number;
  effect: string;
  effectValue: number;
  fuse: string;
  extraLife: number;
  recordExtraLife: number;
  locked: boolean;
  removable: boolean;
}
export interface SaveArmorSlot {
  slot: number;
  id: string;
  worn: boolean;
  removable: boolean;
}
export interface SaveTowerItem {
  n: number;
  on: boolean;
  locked: boolean;
}
export interface SaveTowerState {
  available: boolean;
  items: SaveTowerItem[];
}
export interface SaveCaps {
  Weapon: number;
  Bow: number;
  Shield: number;
}
export interface SaveInventoryResult {
  ok: boolean;
  error: string;
  size: number;
  caps: SaveCaps;
  stacks: SaveStackSlot[];
  gears: SaveGearSlot[];
  armors: SaveArmorSlot[];
  towers: SaveTowerState;
}
// Inventory/armor/tower snapshot; rows are parsed from the real save arrays (see save_inventory.h).
export const saveInventory: (progressPath: string) => string;
// ops: newline-separated commands documented in save_inventory.h; edits: same player/slot fields as saveApply.
// All ops and edits are applied in one in-memory transaction and written atomically only if all succeed.
export const saveOps: (progressPath: string, ops: string, edits: Record<string, number>, repair: boolean) => string;
export interface CheatItem {
  i: number;
  section: string;
  name: string;
  on: boolean;
  usable: boolean;
  why: string;
}
export interface CheatState {
  runtime: boolean;
  loaded: boolean;
  count: number;
  active: number;
  file: string;
  folder: string;
  buildId: string;
  items: CheatItem[];
}
export const cheatState: () => string;
export const cheatSet: (index: number, on: boolean) => boolean;
export const cheatDisableAll: () => boolean;
export const cheatReload: () => boolean;
export const cheatActive: () => number;