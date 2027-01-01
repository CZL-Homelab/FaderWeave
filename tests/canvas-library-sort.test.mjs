// SPDX-License-Identifier: AGPL-3.0-only
import assert from 'node:assert/strict';
import test from 'node:test';
import { catalog } from '../packages/routes/workflow.mjs';
import {
  DEFAULT_LIBRARY_GROUP_MODE, DEFAULT_LIBRARY_SORT_MODE,
  LIBRARY_PREFERENCES_KEY, filterLibrary, libraryEntryLabel, libraryGroups,
  normalizeLibraryPreferences, organizeLibrary, parseLibraryPreferences,
  readLibraryPreferences, serializeLibraryPreferences, sortLibraryEntries,
  writeLibraryPreferences
} from '../apps/studio/canvas-library.mjs';

const entry = (kind, cn, en) => ({ kind, def: { label: [cn, en] } });
const kinds = groups => groups.flatMap(({ entries }) => entries.map(({ kind }) => kind));
const allEntries = () => libraryGroups().flatMap(({ entries }) => entries);

function fakeStorage() {
  return {
    store: {},
    getItem(key) { return Object.hasOwn(this.store, key) ? this.store[key] : null; },
    setItem(key, value) { this.store[key] = String(value); }
  };
}

test('sortLibraryEntries by name uses the displayed label for the language', () => {
  const entries = [
    entry('banana', '香蕉', 'Banana'),
    entry('apple', '苹果', 'Apple'),
    entry('orange', '橙子', 'Orange')
  ];
  assert.deepEqual(sortLibraryEntries(entries, 'name', false).map(({ kind }) => kind),
    ['apple', 'banana', 'orange']);
  assert.deepEqual(sortLibraryEntries(entries, 'name', true).map(({ kind }) => kind),
    ['orange', 'apple', 'banana'], 'zh collation orders by the Chinese label, not the English one');
  assert.equal(libraryEntryLabel(entries[0], true), '香蕉');
  assert.equal(libraryEntryLabel(entries[0], false), 'Banana');
});

test('sortLibraryEntries by name is stable: equal labels keep catalog order', () => {
  const entries = [
    entry('second-gain', '增益', 'Gain'),
    entry('other', '其他', 'Other'),
    entry('first-gain', '增益', 'Gain')
  ];
  assert.deepEqual(sortLibraryEntries(entries, 'name', false).map(({ kind }) => kind),
    ['second-gain', 'first-gain', 'other']);
  assert.deepEqual(sortLibraryEntries(entries, 'name', true).map(({ kind }) => kind),
    ['other', 'second-gain', 'first-gain'],
    'zh collation puts 其他 before 增益 while ties keep catalog order');
});

test('sortLibraryEntries catalog and unknown modes keep order without mutating input', () => {
  const entries = [entry('b', '香蕉', 'Banana'), entry('a', '苹果', 'Apple')];
  assert.deepEqual(sortLibraryEntries(entries, 'catalog', false).map(({ kind }) => kind), ['b', 'a']);
  assert.deepEqual(sortLibraryEntries(entries, 'bogus', false).map(({ kind }) => kind), ['b', 'a']);
  assert.deepEqual(sortLibraryEntries(entries, 'name', false).map(({ kind }) => kind), ['a', 'b']);
  assert.deepEqual(entries.map(({ kind }) => kind), ['b', 'a'], 'input array is not mutated');
  assert.deepEqual(sortLibraryEntries([], 'name', false), []);
  assert.deepEqual(sortLibraryEntries(null, 'name', false), []);
});

test('default modes reproduce libraryGroups and filterLibrary exactly', () => {
  assert.equal(DEFAULT_LIBRARY_GROUP_MODE, 'category');
  assert.equal(DEFAULT_LIBRARY_SORT_MODE, 'catalog');
  assert.deepEqual(organizeLibrary(), filterLibrary(''));
  assert.deepEqual(organizeLibrary('', 'category', 'catalog'), filterLibrary(''));
  assert.deepEqual(organizeLibrary('dynamics', 'category', 'catalog'), filterLibrary('dynamics'));
  assert.deepEqual(organizeLibrary('trim', 'category', 'catalog'), filterLibrary('trim'));
  assert.deepEqual(organizeLibrary('no-such-kind', 'category', 'catalog'), filterLibrary('no-such-kind'));
  assert.deepEqual(kinds(organizeLibrary('', 'category', 'catalog')),
    allEntries().map(({ kind }) => kind), 'catalog order is the current grouped order');
  assert.deepEqual(organizeLibrary('', 'bogus-group', 'bogus-sort'), filterLibrary(''),
    'unknown modes fall back to the defaults');
});

test('flat grouping drops headers and keeps the requested sort order', () => {
  const flat = organizeLibrary('', 'flat', 'catalog');
  assert.equal(flat.length, 1);
  assert.equal(flat[0].group, null, 'a single ungrouped section has no header');
  assert.deepEqual(flat[0].entries.map(({ kind }) => kind), allEntries().map(({ kind }) => kind));
  const byName = organizeLibrary('', 'flat', 'name', false);
  assert.equal(byName.length, 1);
  assert.equal(byName[0].group, null);
  assert.deepEqual(byName[0].entries, sortLibraryEntries(allEntries(), 'name', false));
  assert.deepEqual(byName[0].entries.map(({ kind }) => kind),
    [...byName[0].entries].sort((a, b) => a.def.label[1].localeCompare(b.def.label[1], 'en'))
      .map(({ kind }) => kind), 'flat + name is sorted by English label across groups');
});

test('category grouping with name sort sorts within groups only', () => {
  const grouped = organizeLibrary('', 'category', 'name', false);
  assert.deepEqual(grouped.map(({ group }) => group),
    libraryGroups().map(({ group }) => group), 'group order is unchanged');
  for (const { entries } of grouped) {
    assert.deepEqual(entries, sortLibraryEntries(entries, 'name', false),
      'each group is internally name-sorted');
    const labels = entries.map(({ def }) => def.label[1]);
    assert.deepEqual(labels, [...labels].sort((a, b) => a.localeCompare(b, 'en')));
  }
  assert.notDeepEqual(kinds(grouped), kinds(organizeLibrary('', 'flat', 'name', false)),
    'within-group sorting is not a global sort');
  const zhGrouped = organizeLibrary('', 'category', 'name', true);
  for (const { entries } of zhGrouped)
    assert.deepEqual(entries, sortLibraryEntries(entries, 'name', true));
});

test('search filter still applies after grouping and sorting', () => {
  assert.deepEqual(kinds(organizeLibrary('trim', 'flat', 'name')), ['gain']);
  assert.deepEqual(kinds(organizeLibrary('齿音', 'flat', 'name')), ['deesser']);
  assert.deepEqual(organizeLibrary('no-such-kind', 'flat', 'name'), []);
  const dynamics = organizeLibrary('dynamics', 'category', 'name', false);
  assert.deepEqual(dynamics.map(({ group }) => group), ['dynamics']);
  assert.deepEqual(dynamics[0].entries, sortLibraryEntries(filterLibrary('dynamics')[0].entries, 'name', false));
  assert.deepEqual(kinds(organizeLibrary('  dynamics  ', 'category', 'catalog')),
    kinds(filterLibrary('dynamics')), 'query trimming matches filterLibrary');
});

test('preference helpers round-trip through storage and reject invalid values', () => {
  const storage = fakeStorage();
  assert.deepEqual(readLibraryPreferences(storage),
    { groupMode: 'category', sortMode: 'catalog' }, 'empty storage gives defaults');
  assert.equal(writeLibraryPreferences(storage, { groupMode: 'flat', sortMode: 'name' }), true);
  assert.equal(typeof storage.store[LIBRARY_PREFERENCES_KEY], 'string');
  assert.deepEqual(readLibraryPreferences(storage), { groupMode: 'flat', sortMode: 'name' });
  assert.deepEqual(parseLibraryPreferences(serializeLibraryPreferences({ groupMode: 'flat', sortMode: 'name' })),
    { groupMode: 'flat', sortMode: 'name' });
  assert.deepEqual(parseLibraryPreferences(serializeLibraryPreferences({ groupMode: 'bogus', sortMode: 'name' })),
    { groupMode: 'category', sortMode: 'name' }, 'invalid stored values normalize, valid ones survive');
  assert.deepEqual(normalizeLibraryPreferences({ groupMode: 'flat' }),
    { groupMode: 'flat', sortMode: 'catalog' });
  assert.deepEqual(parseLibraryPreferences('not json'), { groupMode: 'category', sortMode: 'catalog' });
  assert.deepEqual(parseLibraryPreferences(null), { groupMode: 'category', sortMode: 'catalog' });
  assert.deepEqual(parseLibraryPreferences('{"groupMode":"module","sortMode":"alphabetical"}'),
    { groupMode: 'category', sortMode: 'catalog' },
    'upstream ids that have no local equivalent do not leak into local state');
  storage.store[LIBRARY_PREFERENCES_KEY] = '{broken';
  assert.deepEqual(readLibraryPreferences(storage), { groupMode: 'category', sortMode: 'catalog' });
});
