// libbotwrecomp.so: the botwrecomp OHOS native bridge. The game runtime (libmain.so) is loaded by SDL3 when the
// game page's XComponent surface is created; these calls return safe defaults until then.
export const sdlVersion: () => string;
export const movieSelfTest: (path: string, maxPackets?: number, disableHardware?: boolean) => string;
export const codecCaps: () => string;
export const setEnv: (key: string, value: string) => string;
// Sets the runtime data root (filesDir) and disables the upstream start screen; returns a status line.
export const start: (filesDir: string) => string;
export const isStarted: () => boolean;
// The game version this runtime targets: '1.9.0'.
export const gameVersion: () => string;
// On-screen controller (components/Controls, nx2harmony PhoneControls contract): per-finger Switch button masks,
// sticks and swipe camera, guarded by the touch session epoch. The runtime merges them with GameControllerKit pads.
export const getTouchInputEpoch: () => number;
export const setTouchButton: (pointerId: number, mask: number, down: boolean, epoch: number) => boolean;
export const setTouchStick: (pointerId: number, side: number, x: number, y: number, epoch: number) => boolean;
export const addTouchLook: (pointerId: number, dx: number, dy: number, epoch: number) => boolean;
export const releaseTouchPointer: (pointerId: number, epoch: number) => boolean;
export const cancelTouchPointer: (pointerId: number, epoch: number) => boolean;
// A key the game page receives itself (Select/View as Switch Minus, bit 11).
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