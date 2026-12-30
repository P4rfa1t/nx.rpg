export type MvzEngineKind = 'rmmv' | 'rmmz';
export type CpuProfile = 'system_default' | 'stock_1020' | 'boost_1581' | 'boost_1785';
export type ScalingMode = 'fit' | 'stretch' | 'native';
export type ControllerButton = 'A' | 'B' | 'X' | 'Y' | 'L' | 'R' | 'ZL' | 'ZR' |
  'PLUS' | 'MINUS' | 'LSTICK' | 'RSTICK';

/** Launcher-only, never part of launch.json or required by the runtime. */
export interface CompatibilityCache {
  schemaVersion: 1;
  rules: number;
  id: string;
  checked: number;
  context: string;
  inputs: Array<{ path: string; stamp: string }>;
  findings: Array<{ level: 0 | 1 | 2 | 3; reason: string; evidence: string }>;
}

export interface LaunchManifest {
  schemaVersion: 1;
  sessionId: string;
  returnTo: string;
  logPath: string;
  game: {
    id: string;
    title: string;
    engine: MvzEngineKind;
    core: 'nxjs-mvz' | 'jsc-mvz';
    gamePath: string;
    contentRoot: string;
    savePath: string;
    execName: string;
  };
  assets: {
    rtpPath: string;
    fallbackFontPath: string;
  };
  runtime: {
    encoding: string;
    rgssVersion: 0;
    cpuProfile: CpuProfile;
    enableTouch: boolean;
    enableSoftwareKeyboard: boolean;
  };
  video: {
    scalingMode: ScalingMode;
    integerScale: boolean;
    vsync: boolean;
    showFps: boolean;
  };
  input: {
    profile: string;
    swapConfirmCancel: boolean;
    analogDash?: boolean;
    keyboard?: Partial<Record<ControllerButton, string>>;
    // Optional for schema v1 manifests written before controller overrides.
    menu?: ControllerButton;
    pageUp?: ControllerButton;
    pageDown?: ControllerButton;
    auxiliary?: ControllerButton;
    exitCombo: ControllerButton[];
  };
  coreOptions?: {
    mvz?: {
      /** JSC by default. For legacy manifests without this field use game.core. */
      runtime?: 'jsc-mvz' | 'nxjs-mvz';
      gfxBackend?: 'auto' | 'gles3' | 'deko3d';
      renderer?: 'auto' | 'webgl2' | 'canvas2d';
      pretendNwjs?: boolean;
      maxTextureSize?: 0 | 2048 | 4096;
    };
  };
}
