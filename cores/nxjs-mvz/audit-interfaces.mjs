// Offline inventory. Parse source only, never import or execute a game script.
import ts from 'typescript';
import fs from 'node:fs';
import path from 'node:path';
import { fileURLToPath } from 'node:url';

const root = path.resolve(process.argv[2] ?? '.');
const summary = process.argv.includes('--summary');
const base = path.join(root, fs.existsSync(path.join(root, 'www/js')) ? 'www/js' : 'js');
if (!fs.existsSync(base) || !fs.statSync(base).isDirectory()) {
  console.error('找不到 js 目录。请选择已解压的 MV/MZ 游戏根目录或 www 文件夹。');
  process.exit(2);
}
const here = fileURLToPath(new URL('./shim/src/', import.meta.url));
const members = new Map();
const parents = new Map();
const targets = new Map(Object.entries({ document: 'ShimDocument', navigator: 'navigator',
  canvas: 'ShimCanvas', xhr: 'NxRpgXMLHttpRequest', fs: 'fsModule', path: 'pathModule',
  process: 'process', nw: 'nw', localStorage: 'storageShim', sessionStorage: 'sessionStorage' }));
const collect = (name, nodes) => {
  const names = members.get(name) ?? new Set();
  for (const node of nodes) if (node.name) names.add(node.name.getText());
  members.set(name, names);
};
function walk(node, visit) {
  visit(node);
  ts.forEachChild(node, child => { walk(child, visit); });
}
for (const area of ['dom', 'vfs', 'nwjs', 'storage']) {
  const file = ts.createSourceFile('shim.ts', fs.readFileSync(path.join(here, area, 'index.ts'), 'utf8'), ts.ScriptTarget.Latest, true);
  walk(file, node => {
    if (ts.isClassDeclaration(node) && node.name) {
      collect(node.name.text, node.members);
      const parent = node.heritageClauses?.[0]?.types[0]?.expression.getText();
      if (parent) parents.set(node.name.text, parent);
    }
    if (ts.isVariableDeclaration(node) && node.initializer && ts.isObjectLiteralExpression(node.initializer)) {
      collect(node.name.getText(), node.initializer.properties);
    }
    if (ts.isBinaryExpression(node) && ts.isObjectLiteralExpression(node.right) && ts.isPropertyAccessExpression(node.left)) {
      collect(node.left.name.text, node.right.properties);
    }
  });
}
function declared(name, key) {
  for (let cls = name; cls; cls = parents.get(cls)) if (members.get(cls)?.has(key)) return true;
  return false;
}
// Constructor parameter properties and runtime-generated callback methods.
members.get('ShimDocument').add('title');
for (const key of [...members.get('fsModule')]) if (key.endsWith('Sync')) members.get('fsModule').add(key.slice(0, -4));
let enabled;
try {
  const source = fs.readFileSync(path.join(base, 'plugins.js'), 'utf8');
  const rows = JSON.parse(source.slice(source.indexOf('=') + 1).trim().replace(/;$/, ''));
  enabled = new Set(rows.filter(row => row.status).map(row => row.name.toLowerCase() + '.js'));
} catch { /* Nonstandard manifest: include every script. */ }
const files = [];
function list(dir) {
  for (const entry of fs.readdirSync(dir, { withFileTypes: true })) {
    const file = path.join(dir, entry.name);
    if (entry.isDirectory()) list(file);
    else if (entry.isFile() && /\.js$/i.test(entry.name)) files.push(file);
  }
}
list(base);
const installed = new Set(files.map(f => path.relative(base, f).replaceAll('\\', '/').toLowerCase()));
const missingPlugins = [...(enabled ?? [])].filter(f => !installed.has(`plugins/${f}`));
// Browserify and similar bundles inject a local require function.
function localRequire(node) {
  for (let p = node.parent; p; p = p.parent) {
    if (ts.isFunctionLike(p) && p.parameters.some(arg => ts.isIdentifier(arg.name) && arg.name.text === 'require')) return true;
  }
  return false;
}
const modules = new Map();
const supported = new Set(['fs', 'fs/promises', 'path', 'process', 'nw.gui']);
const found = new Map();
const parseErrors = [];
let skipped = 0;
for (const file of files.sort()) {
  const relative = path.relative(base, file).replaceAll('\\', '/');
  if (enabled && relative.startsWith('plugins/') && !enabled.has(relative.slice(8).toLowerCase()) && !process.argv.includes('--all')) {
    skipped++;
    continue;
  }
  const src = ts.createSourceFile('game.js', fs.readFileSync(file, 'utf8'), ts.ScriptTarget.Latest, true, ts.ScriptKind.JS);
  if (src.parseDiagnostics.length) parseErrors.push({ file: relative, code: src.parseDiagnostics[0].code });
  const location = node => `${relative}:${src.getLineAndCharacterOfPosition(node.getStart()).line + 1}`;
  walk(src, node => {
    if (ts.isCallExpression(node) && ts.isIdentifier(node.expression) && node.expression.text === 'require' &&
        node.arguments.length && ts.isStringLiteralLike(node.arguments[0])) {
      const module = node.arguments[0].text.replace(/^node:/, '');
      if (!supported.has(module) && !modules.has(module) && !localRequire(node)) modules.set(module, location(node));
    }
    if (!ts.isPropertyAccessExpression(node) && !ts.isElementAccessExpression(node)) return;
    const key = ts.isPropertyAccessExpression(node) ? node.name.text : ts.isStringLiteralLike(node.argumentExpression) ? node.argumentExpression.text : null;
    if (!key) return;
    const expr = node.expression;
    const name = ts.isPropertyAccessExpression(expr) && expr.name.text === '_canvas' ? 'canvas' :
      ts.isPropertyAccessExpression(expr) && ts.isIdentifier(expr.expression) && expr.expression.text === 'window' ? expr.name.text :
      ts.isIdentifier(expr) ? expr.text : ts.isCallExpression(expr) && ts.isIdentifier(expr.expression) &&
      expr.expression.text === 'require' && expr.arguments.length && ts.isStringLiteralLike(expr.arguments[0]) ? expr.arguments[0].text : '';
    if (!targets.has(name)) return;
    const call = ts.isCallExpression(node.parent) && node.parent.expression === node;
    const id = `${name}.${key}`;
    if (!found.has(id)) found.set(id, { api: id, declared: declared(targets.get(name), key),
      first: location(node), references: 0 });
    if (call && !found.get(id).calledAt) found.get(id).calledAt = location(node);
    found.get(id).references++;
  });
}
const inventory = [...found.values()].sort((a, b) => a.api.localeCompare(b.api));
const uncertain = inventory.filter(i => !i.declared);
const review = uncertain.filter(i => i.calledAt && !['path.charAt', 'path.lastIndexOf', 'path.split', 'path.substr',
  'path.replace', 'path.match', 'path.push', 'xhr.toString'].includes(i.api));
const unsupportedModules = [...modules].map(([name, first]) => ({ name, first }));
const report = { files: files.length - skipped, skipped, parseErrors, missingPlugins, unsupportedModules, review, inventory };
if (summary) {
  // Do not emit terminal controls from game-supplied filenames or literals.
  const line = text => console.log(text.replace(/[\u0000-\u001f\u007f-\u009f]/g, '?'));
  line(`已检查 ${report.files} 个脚本，跳过 ${skipped} 个未启用或未列出的脚本。`);
  if (!enabled) line('未识别标准插件清单，已检查整个 js 目录。');
  for (const file of missingPlugins) line(`缺少已启用的插件文件  ${file}`);
  for (const e of parseErrors) line(`无法完整解析  ${e.file}  TS${e.code}`);
  for (const entry of unsupportedModules) line(`需核对模块  ${entry.name}  ${entry.first}`);
  for (const entry of review) line(`需核对调用  ${entry.api}  ${entry.calledAt}`);
  if (!missingPlugins.length && !parseErrors.length && !unsupportedModules.length && !review.length && report.files) {
    line('受检范围内未发现优先核查项。');
  }
  if (!report.files) line('没有找到可检查的 JS 文件。');
  line(`另有 ${uncertain.length - review.length} 个同名变量或属性候选，可用 JSON 模式查看。`);
  line('扫描不执行游戏。条件分支、动态调用和同名变量可能导致误报或漏报，实际兼容性仍需运行验证。');
} else console.log(JSON.stringify(report, null, 2));
if (!report.files || parseErrors.length || missingPlugins.length) process.exitCode = 1;
