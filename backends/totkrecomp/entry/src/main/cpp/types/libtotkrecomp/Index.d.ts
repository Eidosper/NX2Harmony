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