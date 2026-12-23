import { expect, it } from 'vitest';
import { normalizeStructDividers } from '../src/dom/plugin-parameters';

const declaration = `/*:
 * @param Quest 999
 * @type struct<Quest>
 * @param Quest 1000
 * @parent Additional
 * @type struct<Quest>
 * @param Label
 * @type string
 * @param List
 * @type struct<Quest>[]
 * @param Invalid
 * @type struct<Quest>
 */`;

it('initializes quest slots through a divider without changing real quests or source settings', () => {
  const divider = '-'.repeat(75);
  const source = Object.freeze({ 'Quest 999': '{"id":999}', 'Quest 1000': divider,
    Label: divider, List: divider, Invalid: '-oops', Other: divider });
  const manager = { _parameters: { journal: source } };
  expect(normalizeStructDividers(manager, 'js/plugins/Journal.js?v=2', declaration)).toBe(1);
  const params: Record<string, string> = manager._parameters.journal;
  const quests = new Map();
  for (let id = 901; id <= 1000; id++) {
    const entry = JSON.parse(params[`Quest ${id}`] || 'null');
    if (entry) quests.set(id, entry);
  }
  expect([...quests]).toEqual([[999, { id: 999 }]]);
  expect(params).toEqual({ ...source, 'Quest 1000': 'null' });
  expect(source['Quest 1000']).toBe(divider);
  expect(normalizeStructDividers(manager, 'js/plugins/Journal.js', declaration)).toBe(0);
});

it('leaves other scripts, valid JSON and undeclared dividers alone', () => {
  const source = { 'Quest 999': '-100', 'Quest 1000': '"----"', Other: '----' };
  const manager = { _parameters: { journal: source } };
  for (const name of ['js/plugins/journal.js', 'js/journal.js', 'js/plugins/Other.js']) {
    expect(normalizeStructDividers(manager, name, declaration)).toBe(0);
    expect(manager._parameters.journal).toBe(source);
  }
});
