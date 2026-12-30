// SPDX-License-Identifier: AGPL-3.0-only
import { applyMarqueeSelection, resolveClickSelection, resolveMarqueeSelection } from '../../third_party/comfyui/selectionIntent.js';
import { itemsInRect, marqueeSelectsLinks } from '../../third_party/litegraph/marquee.js';
import { boundsIntersect, polylineIntersectsBounds } from '../../third_party/comfyui/layoutMath.js';

export function toggleItem(current,item,modifiers) {
  const next=new Set(current);
  const intent=resolveClickSelection({hasItem:true,isSelected:next.has(item),modifiers});
  if (intent==='remove') next.delete(item);
  if (intent==='add') next.add(item);
  return [...next];
}

// Wire paths are already in graph coordinates. Only sample paths that
// overlap the rectangle, once on release. A box around empty curve space
// must not cut a cable. Studio uses one or more cubic Bezier segments.
export function hitWire(path,box) {
  const bounds=path.getBBox();
  if (!boundsIntersect(bounds,box)) return false;
  const length=path.getTotalLength();
  const count=Math.max(2,Math.min(2048,Math.ceil(length/3)));
  const points=Array.from({length:count+1},(_,i)=>path.getPointAtLength(length*i/count));
  return polylineIntersectsBounds(points,box);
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
