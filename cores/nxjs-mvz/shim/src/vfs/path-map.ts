import { isDirectoryMode, joinPosix, type RuntimeFs } from '../fs-adapter';

// Map entries are relative to the installed game, including www when present.
// Only generated, single-component names may be opened in the private store.
export interface PathMapV1 {
  schemaVersion: 1;
  title: string;
  entries: [string, string][];
}
const key = (name: string) => name.normalize('NFC').toLowerCase();
const metadata = '.nxrpg-paths.json';
const store = '.nxrpg-data';

export class PathMap {
  private physical = new Map<string, string>();
  private children = new Map<string, string[]>();
  readonly files: string[] = [];

  static load(fs: RuntimeFs, game: string, content: string): PathMap | undefined {
    const path = joinPosix(game, metadata);
    const stat = fs.statSync(path);
    if (!stat) {
      if (fs.statSync(joinPosix(game, store))) throw new Error('Missing MV/MZ path map');
      return;
    }
    const bad = (): never => { throw new Error('Invalid MV/MZ path map'); };
    if (stat.size <= 0 || stat.size > 8 * 1024 * 1024 || isDirectoryMode(stat.mode)) return bad();
    const raw = fs.readFileSync(path);
    if (!raw || raw.byteLength !== stat.size) return bad();
    const data: PathMapV1 = JSON.parse(new TextDecoder('utf-8', { fatal: true }).decode(raw));
    if (data?.schemaVersion !== 1 || Object.keys(data).length !== 3 || typeof data.title !== 'string' || !Array.isArray(data.entries)) return bad();
    const prefix = content === game ? '' : content.slice(game.length + 1) + '/';
    if (prefix && (!content.startsWith(game + '/') || prefix.toLowerCase() !== 'www/')) return bad();
    const map = new PathMap();
    const used = new Set<string>();
    const parents = new Set<string>();
    for (const row of data.entries) {
      if (!Array.isArray(row) || row.length !== 2) return bad();
      const [name, alias] = row;
      if (typeof name !== 'string' || /[\\:\x00-\x1f]/.test(name) ||
          name.split('/').some(n => !n || n === '.' || n === '..' || [store, metadata].includes(key(n))) ||
          typeof alias !== 'string' || !/^(?:d[0-9]+|f[0-9]+(?:\.[a-zA-Z0-9_]{1,16})?)$/.test(alias) ||
          used.has(key(alias))) return bad();
      used.add(key(alias));
      if (!name.startsWith(prefix)) continue; // extras outside the content root stay inaccessible
      const rel = name.slice(prefix.length);
      const virtual = joinPosix(content, rel);
      const target = joinPosix(game, store, alias);
      const st = fs.statSync(target);
      if (!st || isDirectoryMode(st.mode) !== alias.startsWith('d') || map.physical.has(key(virtual))) return bad();
      map.physical.set(key(virtual), target);
      if (alias.startsWith('f')) map.files.push(rel);
      const slash = virtual.lastIndexOf('/');
      const parent = virtual.slice(0, slash);
      parents.add(parent);
      const list = map.children.get(key(parent)) ?? [];
      list.push(virtual.slice(slash + 1));
      map.children.set(key(parent), list);
    }
    for (const parent of parents) {
      const dir = map.resolve(parent);
      if (!isDirectoryMode(fs.statSync(dir)?.mode ?? 0)) return bad();
      const listing = fs.readDirSync(dir);
      if (!listing) return bad();
      const existing = new Set(listing.map(key));
      if (map.children.get(key(parent))!.some(n => existing.has(key(n)))) return bad();
      if (dir !== parent) {
        map.children.set(key(dir), map.children.get(key(parent))!);
        map.children.delete(key(parent));
      }
    }
    return map;
  }

  resolve(virtual: string): string { return this.physical.get(key(virtual)) ?? virtual; }
  list(dir: string, names: string[]): string[] {
    return names.filter(n => ![metadata, store].includes(key(n))).concat(this.children.get(key(dir)) ?? []);
  }
}
