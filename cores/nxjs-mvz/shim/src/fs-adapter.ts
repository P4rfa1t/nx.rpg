export interface FsStat {
  size: number;
  mtime: number;
  mode: number;
}

export interface FsDirEntry {
  name: string;
  isFile: boolean;
  isDirectory: boolean;
}

export interface RuntimeFs {
  readonly freshReadBuffers?: boolean;
  readFile?(path: string): Promise<ArrayBuffer | Uint8Array | null>;
  readFileSync(path: string): ArrayBuffer | Uint8Array | null;
  writeFileSync(path: string, data: ArrayBuffer | Uint8Array): void;
  writeSaveSync?(path: string, data: Uint8Array): void;
  recoverSaveSync?(path: string): void;
  appendFileSync?(path: string, data: Uint8Array): void;
  renameSync(fromPath: string, toPath: string): void;
  removeSync(path: string): void;
  mkdirSync(path: string, mode?: number): number;
  statSync(path: string): FsStat | null;
  readDirSync(path: string): string[] | null;
  readDirEntriesSync?(path: string): FsDirEntry[] | null;
}

const S_IFDIR = 0o040000;

export function isDirectoryMode(mode: number): boolean {
  return (mode & S_IFDIR) !== 0;
}

export function getDefaultRuntimeFs(): RuntimeFs {
  const sw = (globalThis as any).Switch;
  if (sw && typeof sw.readFileSync === 'function') {
    return {
      freshReadBuffers: true,
      readFile: typeof sw.readFile === 'function' ? (path) => sw.readFile(path) : undefined,
      readFileSync: (p) => sw.readFileSync(p),
      appendFileSync: typeof sw.appendFileSync === 'function' ? (p, data) => sw.appendFileSync(p, data) : undefined,
      writeFileSync: (p, d) => {
        const buf =
          d instanceof ArrayBuffer
            ? d
            : d.buffer.slice(d.byteOffset, d.byteOffset + d.byteLength);
        sw.writeFileSync(p, buf);
      },
      writeSaveSync: typeof sw.nxrpgWriteSaveSync === 'function' ? (p, d) => sw.nxrpgWriteSaveSync(p, d) : undefined,
      recoverSaveSync: typeof sw.nxrpgRecoverSaveSync === 'function' ? (p) => sw.nxrpgRecoverSaveSync(p) : undefined,
      renameSync: (a, b) => sw.renameSync(a, b),
      removeSync: (p) => sw.removeSync(p),
      mkdirSync: (p, m = 0o777) => sw.mkdirSync(p, m),
      statSync: (p) => sw.statSync(p),
      readDirSync: (p) => sw.readDirSync(p),
      readDirEntriesSync: typeof sw.readDirEntriesSync === 'function' ? (p) => sw.readDirEntriesSync(p) : undefined,
    };
  }
  throw new Error('No RuntimeFs available outside Switch runtime unless injected.');
}

export function dirnamePosix(p: string): string {
  const norm = p.replace(/\\/g, '/').replace(/\/+$/, '');
  const idx = norm.lastIndexOf('/');
  if (idx <= 0) return idx === 0 ? '/' : '.';
  return norm.slice(0, idx);
}

export function joinPosix(...parts: string[]): string {
  const cleaned = parts
    .filter((p) => p.length > 0)
    .map((p) => p.replace(/\\/g, '/'));
  if (cleaned.length === 0) return '';
  let out = cleaned[0].replace(/\/+$/, '');
  for (let i = 1; i < cleaned.length; i++) {
    const seg = cleaned[i].replace(/^\/+/, '').replace(/\/+$/, '');
    if (!seg) continue;
    out = out ? `${out}/${seg}` : seg;
  }
  return out;
}

export const SAVE_TRANSACTION_DIR = '.nxrpg-save-txn';

export function recoverSaveSync(fs: RuntimeFs, targetPath: string): void {
  if (fs.recoverSaveSync) {
    fs.recoverSaveSync(targetPath);
    return;
  }
  const txn = joinPosix(dirnamePosix(targetPath), SAVE_TRANSACTION_DIR);
  const name = targetPath.slice(targetPath.lastIndexOf('/') + 1);
  const old = joinPosix(txn, 'old', name);
  if (fs.statSync(old)) {
    if (fs.statSync(targetPath)) fs.removeSync(old);
    else fs.renameSync(old, targetPath);
  }
  const tmp = joinPosix(txn, 'new', name);
  if (fs.statSync(tmp)) fs.removeSync(tmp);
}

/** Write a synced native save, with a recoverable fallback for injected filesystems. */
export function writeFileAtomicSync(
  fs: RuntimeFs,
  targetPath: string,
  data: Uint8Array | string,
): void {
  const bytes =
    typeof data === 'string' ? new TextEncoder().encode(data) : data;
  const parent = dirnamePosix(targetPath);
  if (parent && parent !== '.' && !parent.endsWith(':')) {
    fs.mkdirSync(parent, 0o777);
  }
  if (fs.writeSaveSync) {
    fs.writeSaveSync(targetPath, bytes);
    return;
  }
  recoverSaveSync(fs, targetPath);
  const txn = joinPosix(parent, SAVE_TRANSACTION_DIR);
  fs.mkdirSync(joinPosix(txn, 'new'));
  fs.mkdirSync(joinPosix(txn, 'old'));
  const name = targetPath.slice(targetPath.lastIndexOf('/') + 1);
  const tmpPath = joinPosix(txn, 'new', name);
  const oldPath = joinPosix(txn, 'old', name);
  fs.writeFileSync(tmpPath, bytes);
  const hadOld = fs.statSync(targetPath) !== null;
  if (hadOld) fs.renameSync(targetPath, oldPath);
  try {
    fs.renameSync(tmpPath, targetPath);
  } catch (error) {
    if (hadOld) fs.renameSync(oldPath, targetPath);
    throw error;
  }
  if (hadOld) fs.removeSync(oldPath);
}
