// SPDX-License-Identifier: AGPL-3.0-only
import { canvasId } from '../../packages/routes/workflow.mjs';
import { insertKnot, wirePath } from './canvas-knots.mjs';

export function boardPoint(board,event) {
  const r=board.getBoundingClientRect();
  const at=(n,base,width,size)=>Math.max(0,Math.min(size,Math.round((n-base)*size/(width || 1))));
  return {x:at(event.clientX,r.left,r.width,board.offsetWidth),y:at(event.clientY,r.top,r.height,board.offsetHeight)};
}

// The workspace dies with the scene. Avoid transferring a pin or a bend to
// the next processor that happens to use the same short node address.
export function appearance(state,racks) {
  const flags=state.flags ??= new Map();
  const bends=state.bends ??= new Map();
  const token=(scope,id)=>{
    const n=racks.get(scope)?.nodes.find(item=>item.id===id);
    return scope+'/'+(canvasId(n) ?? id);
  };
  const key=id=>token(...id.split('/'));
  const get=id=>flags.get(key(id)) || {};
  const all=(ids,field)=>ids.every(id=>get(id)[field]);
  function toggle(ids,field) {
    const value=!all(ids,field);
    for (const id of ids) {
      const name=key(id);
      flags.set(name,{...get(id),[field]:value});
      if (flags.size>1024) flags.delete(flags.keys().next().value);
    }
  }
  function wire(scope,link) {
    return token(scope,link.from)+'>'+token(scope,link.to)+':'+link.port;
  }
  return {get,toggle,all,wire,bends};
}

// Bend handles are local layout only. Use the same paths for hit testing
// and the minimap, and never send a layout change to the audio engine.
export function canvasWires({board,layer,anchor,visual,links}) {
  const {bends}=visual;
  const byArc=new Map(links.map(row=>[row.group,row]));
  const points=row=>bends.get(row.key) || [];
  const ends=({scope,link})=>[anchor(scope,link.from,true),anchor(scope,link.to,false,link.port)];
  for (const row of links) row.key=visual.wire(row.scope,row.link);
  let move, changed;
  function paint(row) {
    const {group,link,scope}=row;
    const [a,b]=ends(row);
    const knots=points(row);
    const d=wirePath(a,b,knots);
    for (const line of group.querySelectorAll('path')) line.setAttribute('d',d);
    const hide=[link.from,link.to].some(id=>visual.get(scope+'/'+id).lines);
    group.classList.toggle('fx-lines-hidden',hide);
    const handles=[...group.querySelectorAll('.fx-knot')];
    while (handles.length>knots.length) handles.pop().remove();
    knots.forEach(({x,y},index)=>{
      const el=handles[index] || document.createElementNS(layer.namespaceURI,'circle');
      if (!handles[index]) {
        el.classList.add('fx-knot');
        el.dataset.index=String(index);
        el.setAttribute('r',6);
        group.append(el);
      }
      el.setAttribute('cx',x);
      el.setAttribute('cy',y);
    });
  }
  function set(row,next) {
    if (next.length) bends.set(row.key,next);
    else bends.delete(row.key);
    if (bends.size>512) bends.delete(bends.keys().next().value);
    paint(row);
    changed?.();
  }
  function bend(arc,e,index) {
    const row=byArc.get(arc);
    if (!row) return;
    const knots=points(row);
    const [a,b]=ends(row);
    const next=index===undefined?insertKnot(a,b,knots,boardPoint(board,e)):knots.filter((_,i)=>i!==index);
    set(row,next);
  }
  function finish(cancel) {
    if (!move) return;
    const {handle,pointer,row,before}=move;
    move=null;
    if (handle.hasPointerCapture(pointer)) handle.releasePointerCapture(pointer);
    if (cancel) set(row,before);
  }
  layer.addEventListener('pointerdown',e=>{
    const handle=e.target.closest('.fx-knot');
    if (!handle || e.button!==0 || move) return;
    e.stopPropagation();
    e.preventDefault();
    const row=byArc.get(handle.closest('.fx-arc'));
    move={row,handle,before:points(row),index:Number(handle.dataset.index),pointer:e.pointerId};
    handle.setPointerCapture(e.pointerId);
    board.closest('.viewport').focus({preventScroll:true});
  });
  function drag(e) {
    if (!move || e.pointerId!==move.pointer) return;
    const next=move.before.slice();
    next[move.index]=boardPoint(board,e);
    set(move.row,next);
  }
  layer.addEventListener('pointermove',drag);
  layer.addEventListener('pointerup',e=>{
    if (move?.pointer!==e.pointerId) return;
    drag(e);
    finish(false);
  });
  for (const type of ['pointercancel','lostpointercapture']) layer.addEventListener(type,e=>{
    if (move?.pointer===e.pointerId) finish(true);
  });
  const cancel=()=>finish(true);
  window.addEventListener('blur',cancel);
  return {bend,redraw:()=>links.forEach(paint),subscribe:fn=>{changed=fn;},
    busy:()=>!!move,cancel,dispose(){window.removeEventListener('blur',cancel);changed=null;cancel();}};
}
