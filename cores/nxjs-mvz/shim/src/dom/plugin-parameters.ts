// MV/MZ store plugin settings as strings. Some exports put an editor divider
// in an optional struct slot. Only repair a declared single struct, never text,
// array fields, valid JSON, or arbitrary malformed user data.
export function normalizeStructDividers(manager: any, path: string, source: string): number {
  const match = /(?:^|\/)js\/plugins\/([^/?#]+)\.js(?:[?#].*)?$/i.exec(path);
  const table = manager?._parameters;
  if (!match || !table) return 0;
  let key: string;
  try { key = decodeURIComponent(match[1]).toLowerCase(); } catch { return 0; }
  if (!Object.hasOwn(table, key)) return 0;
  const params = table[key];
  if (!params || typeof params !== 'object' || Array.isArray(params)) return 0;
  let candidates: Set<string> | undefined;
  for (const name in params) {
    if (Object.hasOwn(params, name) && typeof params[name] === 'string' && /^-{4,}$/.test(params[name].trim())) {
      (candidates ??= new Set()).add(name);
    }
  }
  if (!candidates || !Object.getOwnPropertyDescriptor(table, key)?.writable) return 0;
  const header = /\/\*:(?=\s)([\s\S]*?)\*\//.exec(source);
  if (!header) return 0;
  let current = '', count = 0;
  let copy: Record<string, string> | undefined;
  for (const line of header[1].split(/\r?\n/)) {
    const tag = /^\s*\*?\s*@(\w+)\b\s*(.*)$/.exec(line);
    if (!tag) continue;
    const value = tag[2].trim();
    if (tag[1] === 'param') current = value;
    else if (tag[1] === 'command' || tag[1] === 'arg' || tag[1] === 'help') current = '';
    else if (tag[1] === 'type' && candidates.has(current) && /^struct<[^<>]+>$/.test(value)) {
      if (!copy) copy = { ...params } as Record<string, string>;
      copy[current] = 'null';
      candidates.delete(current);
      count++;
    }
  }
  if (copy) table[key] = copy;
  return count;
}
