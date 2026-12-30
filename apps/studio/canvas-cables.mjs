// SPDX-License-Identifier: AGPL-3.0-only
import { spline } from './canvas-board.mjs';

// A cable end can only move inside the same send or bus. Cross-route edits
// go through the normal mixer patch and device checks.
export function canvasCables({board,view,edge,editable,command,search,error}) {
  const abort=new AbortController();
  const on=(el,type,fn)=>el.addEventListener(type,fn,{signal:abort.signal});
  let drag;
  const read=el=>{
    const card=el?.closest('.fx-card');
    if (!card) return;
    return {scope:card.dataset.scope,id:card.dataset.fxKey.split('/')[1],
      out:el.dataset.port==='out',port:el.dataset.port==='b'?1:0};
  };
  const endAt=e=>{
    const el=document.elementFromPoint(e.clientX,e.clientY);
    const port=el?.closest('.fx-port');
    if (port) return read(port);
    const id=el?.closest('[data-node]')?.dataset.node;
    const {scope,out}=drag;
    const route=edge(scope);
    if (out && id===(route?.destinationNode || scope)) return {id:'out',port:0,scope,out:false};
    if (!out && (id && id===route?.sourceNode || el?.closest('.fx-sum')?.dataset.scope===scope))
      return {id:'src',scope,out:true};
  };
  function cancel() {
    if (!drag) return;
    const {handle,pointer,ghost}=drag;
    drag=null;
    ghost.remove();
    if (handle.hasPointerCapture(pointer)) handle.releasePointerCapture(pointer);
    board.classList.remove('fx-wiring');
  }
  function start(e) {
    const handle=e.target.closest('.fx-port');
    if (!handle || e.button!==0 || !editable() || drag) return;
    e.preventDefault();
    e.stopPropagation();
    const origin=read(handle);
    const ghost=document.createElementNS(view.layer.namespaceURI,'path');
    ghost.classList.add('fx-ghost');
    view.layer.append(ghost);
    board.classList.add('fx-wiring');
    handle.setPointerCapture(e.pointerId);
    drag={...origin,ghost,handle,pointer:e.pointerId,x:e.clientX,y:e.clientY};
    move(e);
  }
  function move(e) {
    if (!drag || e.pointerId!==drag.pointer) return;
    const {scope,id,out,port,ghost}=drag;
    const a=view.anchor(scope,id,out,port), box=board.getBoundingClientRect();
    const b={x:(e.clientX-box.left)*board.offsetWidth/box.width,y:(e.clientY-box.top)*board.offsetHeight/box.height};
    ghost.setAttribute('d',out?spline(a,b):spline(b,a));
  }
  function end(e) {
    if (!drag || e.pointerId!==drag.pointer) return;
    const first=drag, last=endAt(e);
    cancel();
    if (!editable() || Math.hypot(first.x-e.clientX,first.y-e.clientY)<4) return;
    const {scope}=first;
    if (!last) {
      const hit=document.elementFromPoint(e.clientX,e.clientY);
      if (board.contains(hit) && !hit.closest('.node,.fx-card,.wire,.fx-frame,.fx-sum'))
        search(e,scope,first.out?{after:first.id}:{to:first.id,port:first.port});
      else error();
      return;
    }
    if (scope!==last.scope || first.out===last.out || first.id===last.id) return error();
    const [a,b]=first.out?[first,last]:[last,first];
    command('link',[scope],{from:a.id,to:b.id,port:b.port});
  }
  on(board,'pointerdown',start);
  on(board,'pointermove',move);
  on(board,'pointerup',end);
  on(board,'lostpointercapture',e=>{if (drag?.pointer===e.pointerId) cancel();});
  on(document,'keydown',e=>{if (e.key==='Escape') cancel();});
  on(window,'blur',cancel);
  return {busy:()=>!!drag,dispose(){abort.abort();cancel();}};
}
