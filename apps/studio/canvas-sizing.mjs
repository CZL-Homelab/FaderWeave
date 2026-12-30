// SPDX-License-Identifier: AGPL-3.0-only
import { arrangePlacements } from '../../third_party/comfyui/arrange.js';
import { resizeBox, hasWestEdge, hasNorthEdge } from '../../third_party/comfyui/cornerResize.js';
import { selectionResizer } from '../../third_party/comfyui/selectionResize.js';
import { buildSnapIndex, resizeEdgesOf, snapResize, thresholdAt } from '../../third_party/comfyui/snapSolver.js';

export const defaultWidth=212;
const minWidth=172;
const limit=4096;
const actions=new Set(['left','center','right','top','middle','bottom','distributeX','distributeY','matchWidth','matchHeight']);
export const corners=['NW','NE','SW','SE'];
export const handles=[...corners,'N','S','W','E'];

export function validSizePair(value) {
  return Array.isArray(value) && value.length===2 && value.every(Number.isSafeInteger) &&
    value[0]>=minWidth && value[0]<=limit && value[1]>=34 && value[1]<=limit;
}

export function sizeHandles(el,kind,zh) {
  const fragment=document.createDocumentFragment();
  for (const dir of kind==='selection'?handles:corners) {
    const span=document.createElement('span');
    span.className='fx-size-handle '+kind+'-handle';
    span.dataset.resize=dir;
    span.title=kind==='selection'?(zh?'拖动调整选区大小':'Drag to resize selection'):
      kind==='node'?(zh?'拖动调整大小 · 双击还原':'Drag to resize · Double-click to reset'):
      (zh?'拖动调整分组大小':'Drag to resize group');
    if (kind==='group' && dir==='SE') span.classList.add('fx-frame-resize');
    fragment.append(span);
  }
  el.append(fragment);
}

export const visualBox=({x,y,w,h},titleHeight=34)=>({x,y,width:w,height:h,titleHeight});
const isCollapsed=c=>c.el.dataset.collapsed==='true';
const pinned=c=>c.el.dataset.pinned==='true';

// Match useAlignSelection. Pinned nodes block distribution. A collapsed
// node still participates in positional alignment but keeps its body size.
export function arrangeSelection(entries) {
  const movable=entries.filter(([,c])=>!pinned(c));
  const resizable=movable.filter(([,c])=>!isCollapsed(c));
  const candidates=action=>action.startsWith('match')?resizable:movable;
  function can(action) {
    if (!actions.has(action)) return false;
    if (action.startsWith('distribute')) return movable.length===entries.length && movable.length>=3;
    return candidates(action).length>=2;
  }
  function run(action) {
    if (action==='reset') return resizable.map(([id,c])=>[id,{...visualBox(c),width:c.normalW ?? defaultWidth,height:c.normalH ?? c.minH}]);
    if (!can(action)) return [];
    const before=new Map(candidates(action).map(([id,c])=>[id,{position:{x:c.x,y:c.y},box:visualBox(c)}]));
    return [...arrangePlacements(before,action)].map(([id,{box}])=>[id,box]);
  }
  return {can,run,resizable:resizable.length>0 && movable.length===entries.length};
}

// Build the snap index and the stretchable slices once per pointer grab.
// The original positions stay immutable throughout a drag, even after a
// minimum is reached or a grid modifier is released.
export function startSizing({entries,dir,area,group,targets,scale,show}) {
  const multi=!group && entries.length>1;
  const start=visualBox(area,group?36:34);
  const west=hasWestEdge(dir) || dir==='W', north=hasNorthEdge(dir) || dir==='N';
  const stretch=multi && selectionResizer(entries.map(([,c])=>({
    ...visualBox(c),...isCollapsed(c)?{moveOnly:true}:{minWidth:c.minW ?? minWidth,minHeight:c.minH}
  })),{
    x:dir.length===2 || dir==='E' || dir==='W'?west?'start':'end':undefined,
    y:dir.length===2 || dir==='N' || dir==='S'?north?'start':'end':undefined
  });
  const edges=resizeEdgesOf(dir);
  let attachment={},index;
  function snap(bounds,min) {
    const box={...bounds,titleHeight:start.titleHeight};
    index??=buildSnapIndex(targets,{edges:true,spacing:false,wires:false,gap:0},
      {movingStart:box,resize:{edges,targets:targets.filter(t=>t.titleHeight===start.titleHeight)}});
    const result=snapResize(index,box,edges,{threshold:thresholdAt(scale(),8),attachment},min);
    attachment=result.attachment;
    show(result.guides);
    return result.box;
  }
  return (dx,dy,grid)=>{
    const x=west?Math.max(dx,-area.x):dx, y=north?Math.max(dy,-area.y):dy;
    if (stretch) return stretch({x,y});
    if (grid) { attachment={};show([]); }
    const round=n=>grid?Math.ceil(n/grid)*grid:n;
    const minAt=()=>({width:round(group?minWidth:entries[0][1].minW ?? minWidth),height:round(group?72:entries[0][1].minH)});
    const b=resizeBox(start,dir,{x,y},{grid,minAt,snap:targets && !grid?snap:undefined});
    const max=group?100000:limit;
    b.width=Math.min(max,Math.round(b.width),west?area.x+area.w:Infinity);
    b.height=Math.min(max,Math.round(b.height),north?area.y+area.h:Infinity);
    if (west) b.x=area.x+area.w-b.width;
    if (north) b.y=area.y+area.h-b.height;
    return [b];
  };
}

export function roundedBox(c,b) {
  const x=Math.max(0,Math.round(b.x)), y=Math.max(0,Math.round(b.y));
  if (isCollapsed(c)) return {x,y,w:c.w,h:c.h};
  return {x,y,w:Math.max(c.minW ?? minWidth,Math.min(limit,Math.round(b.x+b.width)-x)),
    h:Math.max(c.minH,Math.min(limit,Math.round(b.y+b.height)-y))};
}
