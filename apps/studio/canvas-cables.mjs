// SPDX-License-Identifier: AGPL-3.0-only
import { canvasId, editGraph } from '../../packages/routes/workflow.mjs';
import { findFreeSlot } from '../../third_party/litegraph/slots.js';
import { edgePan, lostPrimaryButton, withinClickDrift } from './canvas-camera.mjs';
import { spline } from './canvas-board.mjs';
import { knotGesture } from './canvas-wires.mjs';

// As in LiteGraph connect(), a new link replaces the occupied input only.
// An FX output may also fan out to a sibling destination on the same strip.
export function canvasCables({board,view,racks,edge,sibling,editable,command,search,error,previewFan,previewReroute}) {
  const abort=new AbortController();
  const on=(el,type,fn,capture=false)=>el.addEventListener(type,fn,{signal:abort.signal,capture});
  let drag, armed, armedHandle, marks=[];
  const pan=edgePan(board.closest('.viewport'),e=>{ if (drag) drawGhost(drag,e); });

  const read=el=>{
    const port=el?.closest?.('.fx-port');
    if (!port) return;
    const card=port.closest('.fx-card');
    if (!card) return;
    const scope=card.dataset.scope;
    const key=card.dataset.fxKey || '';
    const id=key.startsWith(scope+'/') && key.slice(scope.length+1);
    if (!scope || !id) return;
    return {scope,id,out:port.dataset.port==='out',port:port.dataset.port==='b'?1:0};
  };
  const same=(a,b)=>!!a && !!b && a.scope===b.scope && a.id===b.id &&
    a.out===b.out && (a.out || a.port===b.port);

  const linksOf=scope=>racks.get(scope)?.links ?? [];
  function incoming(scope,to,port) {
    return linksOf(scope).find(link=>link.to===to && (link.port??0)===port);
  }
  function hasPath(scope,from,to) {
    if (!from || !to) return false;
    if (from===to) return true;
    const links=linksOf(scope), seen=new Set([from]), queue=[from];
    for (let i=0;i<queue.length;i++) {
      for (const link of links) {
        if (link.from!==queue[i]) continue;
        if (link.to===to) return true;
        if (!seen.has(link.to)) { seen.add(link.to); queue.push(link.to); }
      }
    }
    return false;
  }
  function normalLink(a,b) {
    if (!a || !b || a.scope!==b.scope || a.out===b.out) return null;
    const out=a.out ? a : b, input=a.out ? b : a;
    if (out.id===input.id || out.id==='out' || input.id==='src' || out.id==='rec' || input.id==='rec') return null;
    if (hasPath(a.scope,input.id,out.id)) return null;
    return {from:out.id,to:input.id,port:input.port};
  }
  // Moving the input plug keeps the old source when dropped on another input,
  // and re-sources the old destination when dropped on an output.
  function moveLink(d,target) {
    if (!target || target.scope!==d.scope) return null;
    const from=target.out ? target.id : d.oldFrom;
    const to=target.out ? d.oldTo : target.id;
    const port=target.out ? d.oldPort : target.port;
    if (!from || !to || from===to || from==='out' || to==='src') return null;
    const occupied=incoming(d.scope,to,port);
    if (occupied && (to!==d.oldTo || port!==d.oldPort)) return null;
    if (hasPath(d.scope,to,from)) return null;
    return {from,to,port};
  }

  const outgoing=origin=>linksOf(origin.scope).filter(l=>l.from===origin.id && l.to!=='rec');
  const acceptsFan=(origin,target)=>target?.out && target.scope===origin.scope && target.id!==origin.id &&
    outgoing(origin).every(l=>!hasPath(origin.scope,l.to,target.id));
  // A moving input keeps its old port available so dropping it back cancels.
  const isOccupied=(d,endpoint)=>{
    const link=incoming(endpoint.scope,endpoint.id,endpoint.port);
    if (!link) return false;
    return !(d?.mode==='move' && endpoint.id===d.oldTo && endpoint.port===d.oldPort &&
      link.from===d.oldFrom);
  };
  const outputOf=card=>{
    const el=card.querySelector('.fx-port[data-port="out"]');
    const endpoint=read(el);
    return endpoint?.out ? {endpoint,el} : null;
  };
  const bodyOf=card=>{
    if (!card) return;
    const scope=card.dataset.scope;
    const key=card.dataset.fxKey || '';
    const id=key.startsWith(scope+'/') && key.slice(scope.length+1);
    if (!scope || !id) return;
    return {kind:'body',scope,id,card};
  };
  // Preview and release share this resolver. An explicit port always wins;
  // a compatible node body connects to a free input first.
  function resolveTarget(d,target) {
    if (!d || !target || target.scope!==d.scope) return null;
    if (d.shared || d.mode==='fan') {
      const out=target.kind==='body' ? outputOf(target.card) : target.out ? {endpoint:target,el:null} : null;
      if (!out || out.endpoint.scope!==d.scope) return null;
      if (!d.shared) return acceptsFan(d.origin,out.endpoint) ? {plan:'fan',...out} : null;
      const replacement=out.endpoint.id;
      if (replacement===d.oldFrom || replacement==='out' || replacement==='rec' ||
          !d.shared.source.nodes.some(n=>n.id===replacement && n.kind!=='note') ||
          d.shared.targets.some(link=>hasPath(d.scope,link.to,replacement))) return null;
      return {plan:'reroute',...out};
    }
    if (target.kind==='body') {
      const {card}=target;
      if (!card || card.dataset.kind==='note') return null;
      if (!d.origin.out && d.mode!=='move') {
        const out=outputOf(card);
        const plan=out && normalLink(d.origin,out.endpoint);
        return plan ? {plan,endpoint:out.endpoint,el:out.el} : null;
      }
      const inputs=[];
      for (const el of card.querySelectorAll('.fx-port')) {
        const endpoint=read(el);
        if (endpoint && !endpoint.out) inputs.push({type:'audio',endpoint,el});
      }
      const slot=findFreeSlot(inputs,item=>isOccupied(d,item.endpoint),{returnObj:true});
      if (slot===-1) return null;
      const plan=d.mode==='move' ? moveLink(d,slot.endpoint) : normalLink(d.origin,slot.endpoint);
      return plan ? {plan,endpoint:slot.endpoint,el:slot.el} : null;
    }
    const plan=d.mode==='move' ? moveLink(d,target) : normalLink(d.origin,target);
    return plan ? {plan,endpoint:target,el:null} : null;
  }
  function clearMarks() {
    for (const el of marks) el.classList.remove('fx-legal','fx-target','fx-armed');
    marks=[];
  }
  function mark(el,classes) {
    if (!el) return;
    for (const name of classes) el.classList.add(name);
    marks.push(el);
  }
  function paint() {
    clearMarks();
    board.classList.toggle('fx-wiring',!!((drag && !drag.pending) || armed));
    const active=drag && !drag.pending ? drag : null;
    if (!active && !armed) return;
    const handle=active ? active.handle : armedHandle;
    if (handle?.isConnected) mark(handle,['fx-armed']);
    const ctx=active || {scope:armed.scope,origin:armed,out:armed.out,id:armed.id,port:armed.port,mode:'normal'};
    for (const port of board.querySelectorAll('.fx-port')) {
      const endpoint=read(port);
      if (!endpoint) continue;
      if (resolveTarget(ctx,endpoint)) mark(port,['fx-legal','fx-target']);
    }
    if (ctx.mode==='normal' && ctx.origin.out && edge(ctx.scope)) {
      for (const el of board.querySelectorAll('.node.sink,.fx-sum')) {
        if (sibling?.(ctx.scope,el.dataset.node || el.dataset.scope)) mark(el,['fx-target']);
      }
    }
    if (!active) return;
    for (const card of board.querySelectorAll('.fx-card')) {
      if (card.dataset.scope!==ctx.scope) continue;
      const resolved=resolveTarget(ctx,bodyOf(card));
      if (!resolved) continue;
      mark(card,['fx-target']);
      if (resolved.el?.isConnected) mark(resolved.el,['fx-legal','fx-target']);
    }
  }
  function release(handle,pointer) {
    try {
      if (handle?.hasPointerCapture?.(pointer)) handle.releasePointerCapture(pointer);
    } catch { /* Synthetic or already released pointers. */ }
  }
  function finishDrag() {
    pan.stop();
    const current=drag;
    if (!current) return;
    drag=null;
    current.ghost?.remove();
    release(current.handle,current.pointer);
    paint();
    return current;
  }
  function cancel() {
    pan.stop();
    if (drag) {
      drag.ghost?.remove();
      release(drag.handle,drag.pointer);
      drag=null;
    }
    armed=null;
    armedHandle=null;
    paint();
  }
  function drawGhost(d,e) {
    if (!d.ghost) {
      d.ghost=document.createElementNS(view.layer.namespaceURI,'path');
      d.ghost.classList.add('fx-ghost');
      view.layer.append(d.ghost);
    }
    const box=board.getBoundingClientRect();
    if (!box.width || !box.height) return;
    const b={x:(e.clientX-box.left)*board.offsetWidth/box.width,
      y:(e.clientY-box.top)*board.offsetHeight/box.height};
    if (d.reroute) {
      const a=d.reroute.knots[d.reroute.index];
      d.ghost.setAttribute('d',d.origin.out?spline(a,b):spline(b,a));
    } else if (d.mode==='move') {
      const a=view.anchor(d.scope,d.oldFrom,true,0);
      d.ghost.setAttribute('d',spline(a,b));
    } else {
      const a=view.anchor(d.scope,d.origin.id,d.origin.out,d.origin.port);
      d.ghost.setAttribute('d',d.origin.out?spline(a,b):spline(b,a));
    }
  }
  function targetAt(e,d=drag) {
    if (!d) return;
    const el=document.elementFromPoint(e.clientX,e.clientY);
    const port=el?.closest?.('.fx-port');
    if (port) return read(port);
    const body=bodyOf(el?.closest?.('.fx-card'));
    if (body) return body;
    const {scope,out,mode}=d;
    const route=edge(scope);
    const id=el?.closest?.('[data-node]')?.dataset.node || el?.closest?.('.fx-sum')?.dataset.scope;
    if (mode==='normal' && out && route && id && id!==route.destinationNode) {
      const send=sibling?.(scope,id);
      if (send) return {send};
    }
    if ((mode==='move' || out) && id===(route?.destinationNode || scope))
      return {id:'out',port:0,scope,out:false};
    // With a shared feed, 'src' is the tapped effect, not the hardware
    // channel under the pointer. Replacing that feed has its own command.
    if (mode==='source' && route && id===route.sourceNode && racks.get(scope)?.feed) return;
    if ((mode==='move' || mode==='fan' || !out) &&
        (id && id===route?.sourceNode || el?.closest?.('.fx-sum')?.dataset.scope===scope))
      return {id:'src',scope,out:true};
  }

  function connectClick(from,to) {
    armed=null;
    armedHandle=null;
    paint();
    if (same(from,to)) return;
    const plan=normalLink(from,to);
    if (!plan) return error();
    command('link',[from.scope],{from:plan.from,to:plan.to,port:plan.port});
  }

  function start(e) {
    // As in LinkConnector.dragFromReroute / dragFromRerouteToOutput
    // (ComfyUI_frontend f139c90), the socket fixes the direction. A branch
    // uses the actual upstream output, while a source edit is scoped to the
    // destination's rack. Never treat a shared feed as a local processor.
    const socket=e.target.closest('.fx-socket');
    const knot=socket || e.target.closest('.fx-knot');
    const arc=(socket || e.shiftKey) && e.target.closest('.fx-arc');
    const handle=socket || arc || e.target.closest('.fx-port');
    if (!handle || e.button!==0) return;
    if (arc && view.wires.busy()) return;
    const reroute=arc && (knot ? view.wires.grab(arc,knot) : view.wires.grabSegment(arc,e));
    if (knot && !reroute) return;
    if (socket && (e.altKey || e.ctrlKey || e.metaKey)) return;
    const source=reroute && knotGesture({knot:true,part:reroute.part,shiftKey:e.shiftKey})==='source';
    const feed=arc && arc.dataset.from==='src' && racks.get(arc.dataset.scope)?.feed;
    const origin=source?{scope:arc.dataset.scope,id:arc.dataset.to,out:false,port:Number(arc.dataset.port)}:
      arc?{scope:feed?.scope || arc.dataset.scope,id:feed?.from || arc.dataset.from,out:true,port:0}:read(handle);
    if (!origin) return;
    if (!editable()) {
      if (drag || armed) cancel();
      return;
    }
    if (drag) return;
    e.preventDefault();
    e.stopPropagation();

    if (e.altKey) {
      cancel();
      if (origin.out && (e.ctrlKey || e.metaKey) && outgoing(origin).length) {
        previewFan(e,origin,null,outgoing(origin));
      } else if (!origin.out) {
        const link=incoming(origin.scope,origin.id,origin.port);
        if (link) command('unlink',[origin.scope],{to:origin.id,port:origin.port});
      }
      return;
    }
    if (armed && same(armed,origin)) {
      cancel();
      return;
    }

    let pending;
    if (armed) {
      if (!reroute) pending=armed;
      armed=null;
      armedHandle=null;
    }
    const link=!origin.out ? incoming(origin.scope,origin.id,origin.port) : undefined;
    if (source && (!link || link.from!==arc.dataset.from || link.to==='rec')) return;
    let shared;
    if (source && reroute.members!==undefined) {
      // LinkConnector._connectOutputToReroute uses the point's target inputs,
      // not every link on its source. Keep geometry out of the signal edit.
      const {members,key}=reroute, {scope}=origin;
      if (!Array.isArray(members) || members.length>linksOf(scope).length ||
          !members.some(m=>m?.key===key && m.to===link.to && m.port===link.port) ||
          members.some(m=>m?.scope!==scope || m.from!==link.from)) return error();
      if (members.length>1) {
        const targets=members.map(({scope,from,to,port})=>({scope,from,to,port}));
        shared={scope,...link,targets,source:editGraph(racks.get(scope))};
        if (feed) shared.feedId=canvasId(racks.get(feed.scope)?.nodes.find(n=>n.id===feed.from));
      }
    }
    // Plain dragging an occupied input reroutes that cable; Shift keeps its
    // previous move/fan shortcuts.
    const mode=source ? 'source' : pending || arc ? 'normal' : link ? 'move' :
      e.shiftKey && origin.out && outgoing(origin).length ? 'fan' : 'normal';
    try { handle.setPointerCapture?.(e.pointerId); } catch { /* Synthetic pointers. */ }
    drag={scope:origin.scope,origin,out:origin.out,id:origin.id,port:origin.port,
      mode,reroute,shared,oldFrom:link?.from,oldTo:link?.to,oldPort:link?.port,
      pending,handle,pointer:e.pointerId,clientX:e.clientX,clientY:e.clientY,ghost:null,moved:false,
      modified:e.shiftKey || e.ctrlKey || e.metaKey};
    // Like LGraphCanvas, only Shift on a cable segment previews immediately.
    // Ports and reroutes keep their highlights while waiting for a drag.
    if (arc && !knot && !pending) drawGhost(drag,e);
    paint();
  }
  function move(e) {
    if (!drag || e.pointerId!==drag.pointer) return;
    if (lostPrimaryButton(e)) return cancel();
    if (!drag.moved && withinClickDrift(drag,e)) return;
    drag.moved=true;
    if (drag.pending) {
      drag.pending=null;
      drag.mode='normal';
      paint();
    }
    drawGhost(drag,e);
    if (targetAt(e)) pan.stop();
    else pan.update(e);
  }
  function end(e) {
    if (!drag || e.pointerId!==drag.pointer) return;
    e.preventDefault();
    e.stopPropagation();
    if (e.button!==0) return cancel();
    const d=drag;
    const moved=d.moved || !withinClickDrift(d,e);
    // Only plain taps start or complete click-to-connect. A modifier held
    // on press still allows its drag even if the key comes up first.
    if (!moved && d.modified) {
      finishDrag();
      return;
    }
    if (d.pending && !moved) {
      const from=d.pending;
      const to=d.origin;
      finishDrag();
      connectClick(from,to);
      return;
    }
    if (!moved) {
      const origin=d.origin, handle=d.handle;
      finishDrag();
      if (!d.reroute && d.mode!=='fan' && !handle.classList.contains('fx-arc')) {
        armed=origin;
        armedHandle=handle;
        paint();
      }
      return;
    }
    if (d.pending) {
      d.pending=null;
      d.mode='normal';
    }
    const target=targetAt(e,d);
    const resolved=target && !target.send ? resolveTarget(d,target) : null;
    const origin=d.origin, mode=d.mode, scope=d.scope;
    const oldFrom=d.oldFrom, oldTo=d.oldTo, oldPort=d.oldPort;
    finishDrag();
    if (!editable()) return;
    if (d.shared) {
      if (!target) return;
      if (!resolved || !view.wires.current(d.reroute)) return error();
      return previewReroute(e,{...d.shared,replacement:resolved.endpoint.id},d.reroute);
    }
    if (target?.send) return command(origin.id==='src'?'direct':'feed',[target.send.id],{scope,from:origin.id},d.reroute);
    if (mode==='fan') {
      if (resolved) previewFan(e,origin,resolved.endpoint.id,outgoing(origin));
      else if (target) error();
      return;
    }
    if (mode==='move' || mode==='source') {
      if (!target) return;
      if (!resolved) return error();
      const plan=resolved.plan;
      if (plan.from===oldFrom && plan.to===oldTo && plan.port===oldPort) return;
      command('move-link',[scope],{oldFrom,oldTo,oldPort,...plan},d.reroute);
      return;
    }
    if (target) {
      if (!resolved) return error();
      const plan=resolved.plan;
      if (d.reroute && incoming(scope,plan.to,plan.port)?.from===plan.from) return;
      command('link',[scope],plan,d.reroute);
      return;
    }
    const hit=document.elementFromPoint(e.clientX,e.clientY);
    if (hit && board.contains(hit) && !hit.closest('.node,.fx-card,.wire,.fx-frame,.fx-sum,.fx-tap'))
      search(e,scope,origin.out ? {branchFrom:origin.id} : {to:origin.id,port:origin.port},d.reroute);
    else error();
  }

  on(board,'pointerdown',start);
  on(board,'pointermove',move);
  on(board,'pointerup',end);
  on(board,'pointercancel',e=>{if (drag?.pointer===e.pointerId) cancel();});
  on(board,'lostpointercapture',e=>{if (drag?.pointer===e.pointerId) cancel();});
  on(document,'pointerdown',e=>{
    if (!armed) return;
    if (e.target?.closest?.('.fx-port') && e.button===0) return;
    const side=e.target?.closest?.('[data-node],.fx-sum');
    const first=armed, send=edge(first.scope);
    cancel();
    if (!side || !board.contains(side) || e.button!==0 || !editable() || e.target.closest('select,.fx-tap')) return;
    const id=side.dataset.node || side.dataset.scope;
    const target=first.out && id===(send?.destinationNode || first.scope) ? {id:'out',out:false,port:0} :
      !first.out && ((id && id===send?.sourceNode) || side.dataset.scope===first.scope) ? {id:'src',out:true}:null;
    e.preventDefault();
    e.stopImmediatePropagation();
    const other=first.out && send && !target && sibling?.(first.scope,id);
    if (other) return command('feed',[other.id],{scope:first.scope,from:first.id});
    if (!target) error();
    else connectClick(first,{...target,scope:first.scope});
  },true);
  on(document,'keydown',e=>{
    if (e.key!=='Escape' || !(drag || armed)) return;
    e.preventDefault();
    e.stopImmediatePropagation();
    cancel();
  },true);
  on(window,'blur',cancel);
  return {busy:()=>!!(drag || armed),dispose(){abort.abort();cancel();}};
}
