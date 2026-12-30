// SPDX-License-Identifier: AGPL-3.0-only
// Pure Node tests for smart alignment guides. Synthetic geometry only.
// 智能对齐参考线纯 Node 测试，仅使用合成几何数据。
import assert from 'node:assert/strict';
import test from 'node:test';
import { smartSnap } from '../apps/studio/canvas-guides.mjs';

test('snaps both axes and emits guides covering both boxes', () => {
  const rect = { x: 100, y: 100, w: 40, h: 30 };
  const target = { x: 103, y: 98, w: 80, h: 50 };
  const out = smartSnap(rect, [target], 1);
  assert.equal(out.dx, 3);
  assert.equal(out.dy, -2);
  assert.equal(out.guides.length, 2);
  assert.deepEqual(out.guides[0], {
    axis: 'x', at: 103, from: 98, to: 148
  });
  assert.deepEqual(out.guides[1], {
    axis: 'y', at: 98, from: 103, to: 183
  });
});

test('returns zero deltas and no guides without usable targets', () => {
  const rect = { x: 10, y: 20, w: 30, h: 40 };
  assert.deepEqual(smartSnap(rect, [], 1), { dx: 0, dy: 0, guides: [] });
  assert.deepEqual(smartSnap(rect, null, 1), { dx: 0, dy: 0, guides: [] });
  assert.deepEqual(smartSnap(rect, [{ x: 500, y: 500, w: 30, h: 40 }], 1), { dx: 0, dy: 0, guides: [] });
  assert.deepEqual(smartSnap(rect, [null, { x: NaN, y: 0, w: 1, h: 1 }], 1), { dx: 0, dy: 0, guides: [] });
});

test('snaps center to center and cross edges', () => {
  const rect = { x: 100, y: 100, w: 40, h: 40 };
  const center = smartSnap(rect, [{ x: 111, y: 111, w: 20, h: 20 }], 1);
  assert.equal(center.dx, 1);
  assert.equal(center.dy, 1);

  // Moving right edge meets target left edge. 移动盒右缘吸附目标盒左缘。
  const cross = smartSnap({ x: 60, y: 0, w: 100, h: 20 }, [{ x: 162, y: 100, w: 50, h: 20 }], 1);
  assert.equal(cross.dx, 2);
  assert.equal(cross.dy, 0);
  assert.equal(cross.guides.length, 1);
  assert.equal(cross.guides[0].axis, 'x');
});

test('respects zoom scale and the six screen pixel threshold', () => {
  const rect = { x: 0, y: 0, w: 10, h: 10 };
  // At 2x, 3 world units is exactly 6 screen pixels and snaps.
  const edge = smartSnap(rect, [{ x: 3, y: 100, w: 10, h: 10 }], 2);
  assert.equal(edge.dx, 3);
  // At 4x, 1.5 world units is exactly 6 screen pixels and snaps.
  const exact = smartSnap(rect, [{ x: 1.5, y: 100, w: 10, h: 10 }], 4);
  assert.equal(exact.dx, 1.5);
  // Beyond the threshold no snap happens. 超出阈值不吸附。
  const outside = smartSnap(rect, [{ x: -20, y: 100, w: 10, h: 10 }], 1);
  assert.equal(outside.dx, 0);
  assert.deepEqual(outside.guides, []);
  // Invalid scales fall back to 1x. 无效缩放回退到 1 倍。
  for (const scale of [0, -2, NaN, Infinity, undefined, '2']) {
    assert.equal(smartSnap(rect, [{ x: 2, y: 100, w: 10, h: 10 }], scale).dx, 2);
  }
});

test('keeps the nearest alignment and breaks ties stably', () => {
  const rect = { x: 100, y: 100, w: 40, h: 40 };
  const near = smartSnap(rect, [
    { x: 105, y: 200, w: 40, h: 40 },
    { x: 101, y: 200, w: 40, h: 40 }
  ], 1);
  assert.equal(near.dx, 1);

  // Equal distance either side: the earlier candidate wins. 等距时保留更早的候选项。
  const tie = smartSnap(rect, [
    { x: 96, y: 200, w: 40, h: 40 },
    { x: 104, y: 200, w: 40, h: 40 }
  ], 1);
  assert.equal(tie.dx, -4);
  assert.equal(tie.guides[0].at, 96);

  // Edge and center share the same distance: the edge pair wins.
  // 边缘与中心等距时优先边缘配对。
  const edgeVsCenter = smartSnap({ x: 0, y: 0, w: 40, h: 40 }, [
    { x: 2, y: 100, w: 40, h: 40 }
  ], 1);
  assert.equal(edgeVsCenter.dx, 2);
  assert.equal(edgeVsCenter.guides[0].at, 2);
});

test('handles negative extents and guards non-finite input without mutation', () => {
  const rect = { x: 0, y: 0, w: 20, h: 20 };
  const target = { x: -2, y: 0, w: -20, h: 20 };
  const frozen = Object.freeze({ ...target });
  const out = smartSnap(rect, [null, { x: NaN, y: 0, w: 1, h: 1 }, frozen], 1);
  // Negative width is treated as its magnitude, giving edges -2..18.
  // 负宽度按绝对值处理，得到 -2..18 的边缘。
  assert.equal(out.dx, -2);
  assert.deepEqual(frozen, { x: -2, y: 0, w: -20, h: 20 });

  for (const bad of [null, undefined, {}, { x: NaN, y: 0, w: 1, h: 1 }, { x: 0, y: Infinity, w: 1, h: 1 }]) {
    assert.deepEqual(smartSnap(bad, [frozen], 1), { dx: 0, dy: 0, guides: [] });
  }
  // Non-finite guide coordinates never leak out. 参考线坐标始终有限。
  const guarded = smartSnap({ x: 0, y: 0, w: 10, h: 10 }, [
    { x: 1, y: NaN, w: 10, h: 10 },
    { x: -Infinity, y: 1, w: 10, h: 10 }
  ], 1);
  assert.deepEqual(guarded, { dx: 0, dy: 0, guides: [] });
});

test('guide spans include the moved box and the matched target', () => {
  const out = smartSnap({ x: 100, y: 100, w: 20, h: 20 }, [{ x: 102, y: 98, w: 60, h: 10 }], 1);
  assert.equal(out.dx, 2);
  assert.equal(out.dy, -2);
  assert.deepEqual(out.guides[0], { axis: 'x', at: 102, from: 98, to: 118 });
  assert.deepEqual(out.guides[1], { axis: 'y', at: 98, from: 102, to: 162 });
});
