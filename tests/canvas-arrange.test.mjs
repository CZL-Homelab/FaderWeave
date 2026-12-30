// SPDX-License-Identifier: AGPL-3.0-only
// Pure Node regression tests for the ComfyUI arrange, selection resize and
// corner resize ports. Synthetic geometry only.
// 画布排列、多选缩放与四角缩放的纯 Node 回归测试，仅使用合成几何数据。
import assert from 'node:assert/strict';
import test from 'node:test';
import {
  ALIGNED_EPSILON,
  alignBoxes,
  arrangePlacements,
  boxesOf,
  evenGap,
  laneBox,
  lanesAlong,
  placeBox,
  spaceEvenly,
} from '../third_party/comfyui/arrange.js';
import { selectionResizer } from '../third_party/comfyui/selectionResize.js';
import {
  GROUP_RESIZE_REACH,
  clampToMinimum,
  hasNorthEdge,
  hasWestEdge,
  resizeBox,
  resizeCornerAt,
  resizeFromCorner,
} from '../third_party/comfyui/cornerResize.js';

const geometry = (boxes) => boxes.map(({ x, y, width, height }) => [x, y, width, height]);
const closeBoxes = (boxes) => boxes.map(({ x, y, width, height }) => ({
  x: Math.round(x * 1e6) / 1e6,
  y: Math.round(y * 1e6) / 1e6,
  width: Math.round(width * 1e6) / 1e6,
  height: Math.round(height * 1e6) / 1e6,
}));
const cornerOf = (box, corner) => {
  const right = box.x + box.width;
  const bottom = box.y + box.height;
  return { NW: [box.x, box.y], NE: [right, box.y], SW: [box.x, bottom], SE: [right, bottom] }[corner];
};

test('corners, opposite anchoring, grid and minimum size', () => {
  const rect = [100, 200, 120, 80];
  assert.equal(GROUP_RESIZE_REACH, 10);
  assert.deepEqual(
    [[100, 200], [220, 200], [100, 280], [220, 280]].map(([x, y]) => resizeCornerAt(rect, x, y)),
    ['NW', 'NE', 'SW', 'SE'],
  );
  assert.equal(resizeCornerAt(rect, 105, 205), 'NW');
  assert.equal(resizeCornerAt(rect, 105.1, 205), undefined);
  assert.equal(resizeCornerAt(rect, 160, 240), undefined);
  assert.equal(resizeCornerAt([0, 0, 40, 12], 2, 2), undefined);
  assert.deepEqual(
    ['NW', 'NE', 'SW', 'SE'].map((corner) => [hasWestEdge(corner), hasNorthEdge(corner)]),
    [[true, true], [false, true], [true, false], [false, false]],
  );

  const start = { x: 100, y: 200, width: 120, height: 80 };
  const cases = [
    ['NW', -30, 20, { x: 70, y: 220, width: 150, height: 60 }, 'SE'],
    ['NE', 30, -20, { x: 100, y: 180, width: 150, height: 100 }, 'SW'],
    ['SW', -30, 20, { x: 70, y: 200, width: 150, height: 100 }, 'NE'],
    ['SE', 30, -20, { x: 100, y: 200, width: 150, height: 60 }, 'NW'],
  ];
  for (const [corner, dx, dy, expected, opposite] of cases) {
    const out = resizeFromCorner(start, corner, dx, dy);
    assert.deepEqual(out, expected);
    assert.deepEqual(cornerOf(out, opposite), cornerOf(start, opposite));
  }
  assert.deepEqual(resizeFromCorner(start, 'SE', 17, 13, 10), { x: 100, y: 200, width: 140, height: 90 });
  assert.deepEqual(resizeFromCorner(start, 'SE', 17, 13, 10, 'ceil'), { x: 100, y: 200, width: 140, height: 100 });
  assert.deepEqual(resizeFromCorner(start, 'NW', -17, -13, 10), { x: 80, y: 190, width: 140, height: 90 });
  assert.deepEqual(
    resizeFromCorner({ x: 105, y: 205, width: 96, height: 91 }, 'NW', -2, -2, 10),
    { x: 100, y: 200, width: 101, height: 96 },
  );

  assert.deepEqual(clampToMinimum({ x: 40, y: 60, width: 50, height: 30 }, 'NW', 80, 50), { x: 10, y: 40, width: 80, height: 50 });
  assert.deepEqual(clampToMinimum({ x: 40, y: 60, width: 50, height: 30 }, 'SE', 80, 50), { x: 40, y: 60, width: 80, height: 50 });
  const seen = [];
  const reflowed = resizeBox({ x: 0, y: 0, width: 100, height: 60 }, 'NW', { x: 17, y: 13 }, {
    grid: 10,
    minAt: (width) => { seen.push(width); return { width: 50, height: 50 }; },
    snap: (box) => ({ ...box, width: 90, height: 20 }),
  });
  assert.deepEqual(reflowed, { x: 20, y: -20, width: 90, height: 50 });
  assert.deepEqual(seen, [80, 90]);
  assert.deepEqual(
    resizeBox({ x: 0, y: 0, width: 50, height: 50 }, 'SE', { x: 0.4, y: 0.6 }, { minAt: () => ({ width: 1, height: 1 }) }),
    { x: 0, y: 0, width: 50.4, height: 50.6 },
  );
});

test('multi-selection fixed gaps, minimums and move-only boxes', () => {
  const pair = [
    { x: 0, y: 0, width: 100, height: 40, minWidth: 20, minHeight: 20 },
    { x: 150, y: 0, width: 100, height: 40, minWidth: 20, minHeight: 20 },
  ];
  assert.deepEqual(closeBoxes(selectionResizer(pair, { x: 'end' })({ x: -60, y: 0 })), [
    { x: 0, y: 0, width: 70, height: 40 },
    { x: 120, y: 0, width: 70, height: 40 },
  ]);
  assert.deepEqual(closeBoxes(selectionResizer(pair, { x: 'start' })({ x: 60, y: 0 })), [
    { x: 60, y: 0, width: 70, height: 40 },
    { x: 180, y: 0, width: 70, height: 40 },
  ]);
  const floors = [
    { x: 0, y: 0, width: 100, height: 40, minWidth: 80, minHeight: 20 },
    { x: 110, y: 0, width: 100, height: 40, minWidth: 20, minHeight: 20 },
  ];
  assert.deepEqual(closeBoxes(selectionResizer(floors, { x: 'end' })({ x: -999, y: 0 })), [
    { x: 0, y: 0, width: 80, height: 40 },
    { x: 90, y: 0, width: 20, height: 40 },
  ]);
  const rows = [
    { x: 0, y: 0, width: 40, height: 100, minWidth: 20, minHeight: 30 },
    { x: 0, y: 110, width: 40, height: 100, minWidth: 20, minHeight: 30 },
  ];
  assert.deepEqual(closeBoxes(selectionResizer(rows, { y: 'end' })({ x: 0, y: -999 })), [
    { x: 0, y: 0, width: 40, height: 30 },
    { x: 0, y: 40, width: 40, height: 30 },
  ]);
  const moved = [
    { x: 0, y: 0, width: 100, height: 40, minWidth: 20, minHeight: 20 },
    { x: 120, y: 0, width: 40, height: 40, moveOnly: true },
    { x: 180, y: 0, width: 100, height: 40, minWidth: 20, minHeight: 20 },
  ];
  assert.deepEqual(closeBoxes(selectionResizer(moved, { x: 'start' })({ x: 40, y: 0 })), [
    { x: 40, y: 0, width: 80, height: 40 },
    { x: 140, y: 0, width: 40, height: 40 },
    { x: 200, y: 0, width: 80, height: 40 },
  ]);
});

test('ten alignment actions, reference and metadata', () => {
  const boxes = [
    { x: 0, y: 0, width: 100, height: 60, titleHeight: 20 },
    { x: 150, y: 100, width: 40, height: 100, titleHeight: 10 },
    { x: 300, y: 220, width: 80, height: 40, titleHeight: 30 },
  ];
  const expected = {
    left: [[0, 0, 100, 60], [0, 100, 40, 100], [0, 220, 80, 40]],
    center: [[140, 0, 100, 60], [170, 100, 40, 100], [150, 220, 80, 40]],
    right: [[280, 0, 100, 60], [340, 100, 40, 100], [300, 220, 80, 40]],
    top: [[0, 0, 100, 60], [150, 10, 40, 100], [300, -10, 80, 40]],
    middle: [[0, 100, 100, 60], [150, 80, 40, 100], [300, 110, 80, 40]],
    bottom: [[0, 200, 100, 60], [150, 160, 40, 100], [300, 220, 80, 40]],
    matchWidth: [[0, 0, 100, 60], [150, 100, 100, 100], [300, 220, 100, 40]],
    matchHeight: [[0, 0, 100, 110], [150, 100, 40, 100], [300, 220, 80, 120]],
    distributeX: [[0, 0, 100, 60], [180, 100, 40, 100], [300, 220, 80, 40]],
    distributeY: [[0, 0, 100, 60], [150, 90, 40, 100], [300, 220, 80, 40]],
  };
  for (const [action, rows] of Object.entries(expected)) {
    const out = alignBoxes(boxes, action);
    assert.deepEqual(geometry(out), rows, action);
    assert.deepEqual(out.map((box) => box.titleHeight), [20, 10, 30], action);
  }
  const reference = { x: 500, y: 600, width: 100, height: 80, titleHeight: 40 };
  assert.deepEqual(geometry(alignBoxes(boxes, 'right', reference)), [[500, 0, 100, 60], [560, 100, 40, 100], [520, 220, 80, 40]]);
  assert.deepEqual(geometry(alignBoxes(boxes, 'top', reference)), [[0, 620, 100, 60], [150, 630, 40, 100], [300, 610, 80, 40]]);
  assert.deepEqual(geometry(alignBoxes(boxes, 'distributeX', reference)), expected.distributeX);
  const single = { x: 10, y: 10, width: 50, height: 50, titleHeight: 20 };
  assert.strictEqual(alignBoxes([single], 'left')[0], single);
  assert.deepEqual(geometry(alignBoxes([single], 'matchHeight', { x: 100, y: 200, width: 100, height: 80, titleHeight: 30 })), [[10, 10, 50, 70]]);
});

test('overlapping lanes, distribution, gaps, spacing and placements', () => {
  const box = (x, y, width, height, titleHeight = 5) => ({ x, y, width, height, titleHeight });
  const a1 = box(0, 0, 40, 20), a2 = box(10, 30, 50, 20), b = box(100, 0, 30, 20), c = box(220, 0, 50, 20);
  assert.deepEqual(alignBoxes([a1, a2, b, c], 'distributeX').map((item) => item.x), [0, 10, 125, 220]);
  assert.deepEqual(
    lanesAlong(new Map([['a', a1], ['b', b], ['c', a2], ['d', box(200, 0, 60, 20)], ['e', box(215, 0, 20, 20)]]), 'x'),
    [['a', 'c'], ['b'], ['d', 'e']],
  );
  assert.deepEqual(lanesAlong(new Map([['l', box(0, 0, 40, 20)], ['t', box(20, 0, 40, 20)]]), 'x'), [['l', 't']]);
  assert.deepEqual(lanesAlong(new Map([['l', box(0, 0, 40, 20)], ['p', box(20.5, 0, 40, 20)]]), 'x'), [['l'], ['p']]);
  assert.deepEqual(lanesAlong(new Map([['o', box(0, 0, 200, 20)], ['i', box(75, 0, 20, 20)]]), 'x'), [['o', 'i']]);
  assert.deepEqual(alignBoxes([box(0, 0, 80, 30), box(20, 40, 60, 30)], 'distributeX').map((item) => item.x), [0, 20]);
  assert.deepEqual(alignBoxes([box(300, 0, 20, 10, 2), box(100, 0, 20, 10, 2), box(0, 0, 20, 10, 2)], 'distributeX').map((item) => item.x), [300, 150, 0]);
  assert.deepEqual(laneBox([box(10, 20, 30, 40), box(50, 5, 10, 20), box(0, 30, 20, 10)], 'x'), { x: 0, y: 20, width: 60, height: 40, titleHeight: 5 });

  assert.equal(ALIGNED_EPSILON, 0.5);
  const a = { x: 0, y: 0, width: 100, height: 50, titleHeight: 10 };
  const b2 = { x: 120, y: 70, width: 40, height: 30, titleHeight: 10 };
  const c2 = { x: 180, y: 120, width: 60, height: 20, titleHeight: 10 };
  assert.equal(evenGap([a, b2, c2], 'x'), 20);
  assert.equal(evenGap([a, b2, c2], 'y'), 20);
  assert.equal(evenGap([a, b2, { ...c2, x: 180.4 }], 'x'), 20);
  assert.equal(evenGap([a, b2, { ...c2, x: 180.6 }], 'x'), undefined);
  assert.equal(evenGap([a, { ...b2, x: 110 }, c2], 'x'), undefined);
  assert.equal(evenGap([a], 'x'), undefined);
  const d = { x: 10, y: 5, width: 50, height: 20, titleHeight: 4 };
  const e = { x: 100, y: 5, width: 30, height: 20, titleHeight: 6 };
  const f = { x: 200, y: 5, width: 70, height: 20, titleHeight: 8 };
  assert.deepEqual(spaceEvenly([d, e, f], 'x', 20).map((item) => item.x), [10, 80, 130]);
  assert.deepEqual(spaceEvenly([d, e, f], 'x', 20, 'end').map((item) => item.x), [80, 150, 200]);

  const placements = new Map([
    ['n1', { position: { x: 100, y: 200 }, box: { x: 110, y: 220, width: 100, height: 60, titleHeight: 20 } }],
    ['n2', { position: { x: 50, y: 300 }, box: { x: 40, y: 310, width: 40, height: 100, titleHeight: 10 } }],
  ]);
  const right = arrangePlacements(placements, 'right');
  assert.deepEqual(right.get('n2'), { position: { x: 180, y: 300 }, box: { x: 170, y: 310, width: 40, height: 100, titleHeight: 10 } });
  const bottom = arrangePlacements(placements, 'bottom', { x: 0, y: 0, width: 10, height: 100, titleHeight: 5 });
  assert.deepEqual(bottom.get('n1'), { position: { x: 100, y: 20 }, box: { x: 110, y: 40, width: 100, height: 60, titleHeight: 20 } });
  assert.equal(boxesOf(bottom).get('n1'), bottom.get('n1').box);
  assert.deepEqual(placeBox(placements.get('n1'), { x: 25, y: 10, width: 60, height: 30, titleHeight: 5 }).position, { x: 15, y: -10 });
});
