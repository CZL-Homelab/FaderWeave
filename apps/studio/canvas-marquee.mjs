// SPDX-License-Identifier: AGPL-3.0-only
import { applyMarqueeSelection, resolveClickSelection, resolveMarqueeSelection } from '../../third_party/comfyui/selectionIntent.js';
import { itemsInRect, marqueeSelectsLinks } from '../../third_party/litegraph/marquee.js';
import { boundsIntersect } from '../../third_party/comfyui/layoutMath.js';

export function toggleItem(current,item,modifiers) {
  const next=new Set(current);
  const intent=resolveClickSelection({hasItem:true,isSelected:next.has(item),modifiers});
  if (intent==='remove') next.delete(item);
  if (intent==='add') next.add(item);
  return [...next];
}

// Local copy of the unexported `segmentTouchesBounds` semantics in
// third_party/comfyui/layoutMath.js (Liang-Barsky clipping, non-finite
// endpoint guard, edge/corner-touching inclusion). Kept in lockstep by
// the differential tests in tests/canvas-marquee.test.mjs, which compare
// this against polylineIntersectsBounds([a, b], box) from third_party.
// Do not import or modify third_party for this; hitWire streams samples
// instead of materialising a polyline, so it needs the per-segment test.
export function segmentTouchesBounds(a, b, bounds) {
  if (!Number.isFinite(a.x) || !Number.isFinite(a.y) || !Number.isFinite(b.x) || !Number.isFinite(b.y)) return false;
  const left = bounds.x;
  const right = bounds.x + bounds.width;
  const top = bounds.y;
  const bottom = bounds.y + bounds.height;
  let tMin = 0;
  let tMax = 1;
  const dx = b.x - a.x;
  const dy = b.y - a.y;
  const clips = [
    [-dx, a.x - left],
    [dx, right - a.x],
    [-dy, a.y - top],
    [dy, bottom - a.y]
  ];
  for (const [p, q] of clips) {
    if (p === 0) {
      if (q < 0) return false;
      continue;
    }
    const t = q / p;
    if (p < 0) tMin = Math.max(tMin, t);
    else tMax = Math.min(tMax, t);
    if (tMin > tMax) return false;
  }
  return true;
}

// Wire paths are already in graph coordinates. Only sample paths that
// overlap the rectangle, once on release. A box around empty curve space
// must not cut a cable. Studio uses one or more cubic Bezier segments.
//
// Streaming: sample exactly as the previous Array.from version did
// (count = max(2, min(2048, ceil(length / 3))), samples at
// length * i / count for i = 0..count, in the same order) but keep only
// the previous sample and test each consecutive segment as soon as its
// second endpoint is known. Return on the first touching segment;
// return false only after every segment has been checked. No point
// array is retained, and a hit on the segment ending at sample k
// costs k + 1 getPointAtLength calls instead of count + 1.
export function hitWire(path,box) {
  const bounds=path.getBBox();
  if (!boundsIntersect(bounds,box)) return false;
  const length=path.getTotalLength();
  const count=Math.max(2,Math.min(2048,Math.ceil(length/3)));
  let previous=path.getPointAtLength(0);
  for (let i=1;i<=count;i++) {
    const current=path.getPointAtLength(length*i/count);
    if (segmentTouchesBounds(previous,current,box)) return true;
    previous=current;
  }
  return false;
}

export function marqueeHits(cards,boxes,bounds,reroutes) {
  return {
    _nodes:[...cards].map(([id,{x,y,w,h}])=>({id,boundingRect:[x,y,w,h]})),
    groups:[...boxes.keys()].map(g=>{
      const {x,y,w,h}=bounds(g);
      return {id:g,_bounding:[x,y,w,h]};
    }),
    reroutes:reroutes().map(({el,pos})=>({id:el,pos}))
  };
}

export function selectMarquee(graph,r,previous,e,board) {
  const candidates=itemsInRect(graph,r);
  const hits=new Set(Array.from(candidates,item=>item.id));
  const intent=resolveMarqueeSelection(e);
  const selectedItems=applyMarqueeSelection(intent,previous,hits);
  if (board && marqueeSelectsLinks({selectedItems},e)) {
    const [x,y,width,height]=r;
    for (const arc of board.querySelectorAll('.wire:not(.fx-lines-hidden)')) {
      if (arc.style.display==='none' || !arc.getClientRects().length) continue;
      const line=arc.querySelector('.line');
      if (line && hitWire(line,{x,y,width,height})) selectedItems.add(arc);
    }
  }
  return {ids:[...selectedItems],mode:intent==='subtract'?'remove':intent};
}
