// SPDX-License-Identifier: AGPL-3.0-only
import { canvasId } from '../../packages/routes/workflow.mjs';
import { edgePan, lostPrimaryButton, withinClickDrift } from './canvas-camera.mjs';
import { MAX_POINTS, insertKnot, normalizeKnots, wirePath, wireSegment } from './canvas-knots.mjs';
import { shouldHideWire, wireEndpointHidden } from './canvas-link-visibility.mjs';

// Like canvasId, unique for this editor lifetime. Store the number on each
// branch so independently cloned journal deltas retain the same identity.
let nextShared=0;

// ComfyUI_frontend f139c90, LGraphCanvas case 'reroute' and RerouteSlot.
// The center moves, Shift on the center acts like the right socket, and
// the left socket seeks a new output. Studio uses SVG and its audio editor.
export function knotGesture(hit={}) {
  const {button=0,shiftKey=false,knot=false,part='body'}=hit||{};
  if (button!==0 || !knot) return null;
  if (part==='input') return 'source';
  if (part==='output') return 'branch';
  return shiftKey ? 'branch' : 'move';
}

// Keep the grab offset in board space. Round and clamp only the final
// center, since the pointer itself can be outside the board.
function boardPointer(board,event) {
  const r=board.getBoundingClientRect(),width=board.offsetWidth,height=board.offsetHeight;
  return {x:(event.clientX-r.left)*width/(r.width || 1),y:(event.clientY-r.top)*height/(r.height || 1),width,height};
}

export function boardPoint(board,event,dx=0,dy=0) {
  const {x,y,width,height}=boardPointer(board,event);
  return {x:Math.max(0,Math.min(width,Math.round(x+dx))),y:Math.max(0,Math.min(height,Math.round(y+dy)))};
}

// The workspace dies with the scene. Avoid transferring a pin or a bend to
// the next processor that happens to use the same short node address.
export function appearance(state,racks) {
  const flags=state.flags ??= new Map();
  const bends=state.bends ??= new Map();
  const token=(scope,id,graphs=racks)=>{
    const n=graphs.get(scope)?.nodes.find(item=>item.id===id);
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
  function wire(scope,link,graphs=racks) {
    const feed=link.from==='src' && graphs.get(scope)?.feed;
    const start=feed?token(feed.scope,feed.from,graphs):token(scope,link.from,graphs);
    return start+'>'+token(scope,link.to,graphs)+':'+link.port;
  }
  // Only undo may restore a detached cable's old chain. Check all racks,
  // including hidden sends and their upstream taps, at edit boundaries.
  function retireDetached(graphs) {
    if (!bends.size) return;
    const current=new Map(Object.entries(graphs ?? {}));
    const detached=new Set(bends.keys());
    for (const [scope,graph] of current) for (const link of graph.links)
      detached.delete(wire(scope,link,current));
    for (const key of detached) bends.delete(key);
  }
  return {get,toggle,all,wire,bends,flags,retireDetached,links:scope=>racks.get(scope)?.links ?? []};
}

// Bend handles are local layout only. Use the same paths for hit testing
// and the minimap, and never send a layout change to the audio engine.
export function canvasWires({board,layer,anchor,visual,links,beginBend,selectKnot,zh}) {
  const {bends}=visual;
  // Global link-render mode is view state only (see graph-tools): it
  // changes only the drawn path and the geometry picking uses, never
  // endpoints, knots, selection or routing. Read live per paint/pick,
  // like linkVisibility, so a cycle redraws every wire at once.
  const renderMode=()=>typeof visual.linkRenderMode==='function'?visual.linkRenderMode():visual.linkRenderMode;
  const byArc=new Map(), byNode=new Map(), byKey=new Map(), states=new WeakMap();
  // Stacking is a visual cue only. Even two cables from the same output
  // can cross at exactly the same coordinates without sharing a reroute.
  const stacks=new Map();
  function stack(dot,key) {
    if (dot.at===key) return;
    const old=stacks.get(dot.at);
    if (old) {
      old.delete(dot);
      if (!old.size) stacks.delete(dot.at);
      else if (old.size===1) old.values().next().value.wrap.classList.remove('fx-stacked');
    }
    dot.at=key;
    if (!key) return;
    let next=stacks.get(key);
    if (!next) stacks.set(key,next=new Set());
    if (next.size===1) next.values().next().value.wrap.classList.add('fx-stacked');
    dot.wrap.classList.toggle('fx-stacked',next.size>0);
    next.add(dot);
  }
  // One legal point list for painting, handles and picking: illegal
  // or over-cap entries never get a handle or a segment index.
  const points=row=>normalizeKnots(bends.get(row.key));
  const linksOf=scope=>visual.links?.(scope) ?? links.filter(r=>r.scope===scope).map(r=>r.link);
  const index=(key,row)=>{
    let rows=byNode.get(key);
    if (!rows) byNode.set(key,rows=new Set());
    rows.add(row);
  };
  for (const row of links) {
    row.key=visual.wire(row.scope,row.link);
    byKey.set(row.key,row);
    byArc.set(row.group,row);
    index(row.scope+'/'+row.link.from,row);
    if (row.feed) index(row.feed.scope+'/'+row.feed.from,row);
    index(row.scope+'/'+row.link.to,row);
  }
  // A filtered send may still supply another rack. Its own output link
  // has no SVG row in that view, but still belongs to its reroute chain.
  for (const scope of new Set(links.map(r=>r.scope))) {
    const link=linksOf(scope).find(l=>l.to==='out');
    if (!link) continue;
    const key=visual.wire(scope,link);
    if (!byKey.has(key)) byKey.set(key,{key,scope,link});
  }
  // ComfyUI_frontend f139c90, reroute-chain-store: derive membership from
  // the current links. Rebuild only at structural edits and full redraws,
  // never during pointer motion. Detached undo geometry isn't a live link.
  const chains=new Map();
  const identity=(row,p)=>p?.shared && row.scope+'/'+row.link.from+'#'+p.shared;
  function rebuild() {
    chains.clear();
    if (!bends.size) return;
    for (const row of byKey.values()) points(row).forEach((p,index)=>{
      const id=identity(row,p);
      if (!id) return;
      if (!chains.has(id)) chains.set(id,[]);
      chains.get(id).push({row,index});
    });
  }
  rebuild();
  const through=(row,index)=>chains.get(identity(row,points(row)[index])) ?? [{row,index}];
  const visible=row=>row.group && row.group.style.display!=='none' && !row.group.classList.contains('fx-lines-hidden');
  function state(row) {
    let s=states.get(row);
    if (!s) {
      s={d:null,hide:false,paths:[...row.group.querySelectorAll('path')],handles:[],dots:[]};
      states.set(row,s);
    }
    return s;
  }
  // Cache each endpoint for the duration of a paint pass so fan-out and shared
  // cards are measured once, even when only a few nodes moved.
  const end=(row,cache,out)=>{
    const {scope,link}=row;
    const id=out?link.from:link.to, port=out?0:link.port;
    const key=scope+'/'+id+'|'+(out?'o':'i')+'|'+port;
    if (cache.has(key)) return cache.get(key);
    const at=anchor(scope,id,out,port);
    cache.set(key,at);
    return at;
  };
  // Endpoint card state for the global link-visibility mode, read once
  // per paint pass. A missing card (src/out without a feed) is ordinary.
  const cardDataset=(hidden,key)=>{
    if (hidden.has(key)) return hidden.get(key);
    let dataset=null;
    try {
      const selector='.fx-card[data-fx-key="'+(typeof CSS!=='undefined' && CSS.escape?CSS.escape(key):key)+'"]';
      const el=board.querySelector(selector);
      // Merge the element's real `hidden` flag into the dataset view:
      // hideHidden hides only genuinely hidden cards, never muted or
      // bypassed ones (their signal still flows).
      dataset=el?{...el.dataset, hidden:el.hidden===true}:null;
    } catch { dataset=null; }
    hidden.set(key,dataset);
    return dataset;
  };
  function measure(row,cache,hidden) {
    const {link,scope}=row;
    const a=end(row,cache,true), b=end(row,cache,false);
    const knots=points(row);
    // This is the only place `fx-lines-hidden` is applied, so the global
    // mode must be decided here: a redraw (bend, move, remount) then
    // repaints the same visibility instead of resurrecting hidden wires.
    // Per-scope `lines` hide wins over every global mode (see
    // canvas-link-visibility.mjs); showAll reveals bypassed/muted cards.
    const scopeHidden=[link.from,link.to].some(id=>visual.get(scope+'/'+id).lines) ||
      !!(row.feed && visual.get(row.feed.scope+'/'+row.feed.from).lines);
    const endpointHidden=wireEndpointHidden({scope,from:link.from,to:link.to,feed:row.feed},
      key=>cardDataset(hidden,key));
    const mode=typeof visual.linkVisibility==='function'?visual.linkVisibility():visual.linkVisibility;
    return {
      row,a,b,
      d:wirePath(a,b,knots,renderMode()),
      knots,
      hide:shouldHideWire({mode,scopeHidden,endpointHidden})
    };
  }
  function apply({row,a,b,d,knots,hide}) {
    const {group}=row;
    const s=state(row);
    if (s.d!==d) {
      for (const line of s.paths) line.setAttribute('d',d);
      s.d=d;
    }
    if (s.hide!==hide) {
      group.classList.toggle('fx-lines-hidden',hide);
      s.hide=hide;
    }
    const {handles,dots}=s;
    while (handles.length>knots.length) {
      const dot=dots.pop();
      stack(dot,null);
      dot.wrap.remove();
      handles.pop();
    }
    knots.forEach(({x,y},index)=>{
      let el=handles[index], dot=dots[index];
      if (!el) {
        const wrap=document.createElementNS(layer.namespaceURI,'g');
        wrap.classList.add('fx-reroute');
        wrap.dataset.index=String(index);
        const sockets=document.createElementNS(layer.namespaceURI,'g'), hints=[];
        for (const input of [true,false]) {
          const socket=document.createElementNS(layer.namespaceURI,'circle');
          socket.classList.add('fx-socket');
          socket.dataset.socket=input?'input':'output';
          socket.setAttribute('cx',input?-16:16);
          socket.setAttribute('r',5);
          const title=document.createElementNS(layer.namespaceURI,'title');
          hints.push(title);
          socket.append(title);
          sockets.append(socket);
        }
        wrap.append(sockets);
        el=document.createElementNS(layer.namespaceURI,'circle');
        el.classList.add('fx-knot');
        el.dataset.index=String(index);
        el.setAttribute('r',6);
        const label=document.createElementNS(layer.namespaceURI,'title');
        el.append(label);
        wrap.append(el);
        group.append(wrap);
        handles[index]=el;
        dot=dots[index]={wrap,sockets,label,hints,x:NaN,y:NaN};
      }
      const count=chains.get(identity(row,knots[index]))?.length ?? 1;
      if (dot.count!==count) {
        dot.count=count;
        dot.wrap.classList.toggle('fx-shared',count>1);
        const [input,output]=dot.hints;
        dot.label.textContent=count>1?
          (zh?'移动共享转接点 · 影响 '+count+' 条连线':'Move shared reroute · affects '+count+' links'):
          (zh?'移动此线转接点 · ':'Move this cable’s reroute · ')+row.link.from+' → '+row.link.to+(row.link.port?' B':' A');
        input.textContent=count>1?
          (zh?'拖到输出端，为 '+count+' 条连线更换来源':'Drag to an output to change the source of all '+count+' links'):
          (zh?'拖到输出端更换来源':'Drag to an output to change source');
        output.textContent=count>1?
          (zh?'拖到输入端新增分支，保留原有 '+count+' 条连线':'Drag to an input to branch and keep all '+count+' links'):
          (zh?'拖到输入端新增分支':'Drag to an input to branch');
      }
      stack(dot,hide || group.style.display==='none'?null:x+','+y);
      // A standard card gap is only 44px wide, with a 10px port on each
      // side. Move both sockets slightly up and in near a port so the card
      // above this SVG cannot intercept a press. No DOM reads on hover.
      const tight=(Math.abs(x-a.x)<31 && Math.abs(y-a.y)<20) ||
        (Math.abs(x-b.x)<31 && Math.abs(y-b.y)<20);
      if (dot.tight!==tight) {
        dot.wrap.classList.toggle('fx-tight',tight);
        dot.tight=tight;
      }
      if (dot.x!==x || dot.y!==y) {
        el.setAttribute('cx',x);
        el.setAttribute('cy',y);
        dot.sockets.setAttribute('transform','translate('+x+' '+y+')');
        dot.x=x;
        dot.y=y;
      }
    });
  }
  function refresh(rows) {
    if (!rows.length) return;
    const cache=new Map(), hidden=new Map();
    const plans=rows.map(row=>measure(row,cache,hidden));
    for (const plan of plans) apply(plan);
  }
  function includePeers(rows,updates) {
    for (const row of updates.keys()) for (const p of points(row)) {
      for (const hit of chains.get(identity(row,p)) ?? []) rows.add(hit.row);
    }
  }
  // Apply all point edits on a cable before painting its paths. One batch
  // may span multiple branches, several selected knots and hidden links.
  function flush(updates,structure=false) {
    if (!updates.size) return;
    const rows=new Set(updates.keys());
    if (structure) includePeers(rows,updates);
    for (const [row,next] of updates) {
      if (next.length) bends.set(row.key,next);
      else bends.delete(row.key);
    }
    if (structure) {
      // The live graph is bounded well below 512 links. Retire old keys
      // first so an insertion cannot evict part of a live shared chain.
      if (bends.size>512) for (const key of bends.keys()) {
        if (!byKey.has(key)) bends.delete(key);
        if (bends.size<=512) break;
      }
      rebuild();
      includePeers(rows,updates);
    }
    refresh([...rows].filter(row=>row.group));
    changed?.();
  }
  function member({row,index}) {
    const {key,scope,link:{from,to,port}}=row;
    return {key,knots:points(row),index,scope,from,to,port};
  }
  const captures=new WeakMap();
  function grab(arc,el) {
    const row=byArc.get(arc), wrap=el.closest('.fx-reroute');
    if (!row || !wrap) return;
    const index=Number(wrap.dataset.index), knots=points(row);
    if (!knots[index] || state(row).dots[index]?.wrap!==wrap) return;
    const result={key:row.key,knots,index,part:el.dataset.socket};
    const hits=through(row,index);
    if (hits.length>1) result.members=hits.map(member);
    captures.set(result,JSON.stringify(result));
    return result;
  }
  // Recheck the live rack at the old canvas boundary, before committing
  // a preview. Both replaced arrays and in-place geometry edits are stale.
  function current(grab) {
    const row=byKey.get(grab?.key);
    if (!row || disposed || row.group?.isConnected===false ||
        !captures.has(grab) || captures.get(grab)!==JSON.stringify(grab)) return false;
    const expected=new Map((grab.members ?? [grab]).map(m=>[m.key,m]));
    const id=grab.knots[grab.index].shared;
    for (const link of linksOf(row.scope)) {
      if (link.from!==row.link.from || link.to==='rec') continue;
      const key=visual.wire(row.scope,link),knots=bends.get(key);
      if (!knots) continue;
      const index=id?knots.findIndex(p=>p.shared===id):key===grab.key?grab.index:-1;
      if (index<0) continue;
      const m=expected.get(key);
      if (!m || m.knots!==knots || m.index!==index) return false;
      expected.delete(key);
    }
    return !expected.size;
  }
  // Called only on the remounted board after a validated edit. Resolve
  // every destination (including Mix B) before migrating a single key.
  function inherit(grab,scope,to,port) {
    const {key,knots,index,part,members}=grab;
    if (bends.get(key)!==knots || !knots[index] || members?.some(m=>bends.get(m.key)!==m.knots)) return;
    const destination=(to,port)=>{
      const link=linksOf(scope).find(l=>l.to===to && l.port===port);
      return link && byKey.get(visual.wire(scope,link));
    };
    const updates=new Map();
    if (part==='input') {
      const targets=members?.length>1?members:[{key,knots,index,scope,to,port}];
      const rows=targets.map(m=>destination(m.to,m.port));
      if (targets.some((m,i)=>m.scope!==scope || !rows[i] || rows[i].key===m.key ||
          rows[i].link.from!==rows[0].link.from)) return;
      for (const [i,m] of targets.entries()) {
        bends.delete(m.key);
        updates.set(rows[i],m.knots.slice(m.index));
      }
    } else {
      const row=destination(to,port), parent=byKey.get(key);
      if (!row || row.key===key) return;
      const prefix=knots.slice(0,index+1);
      if (parent?.scope===scope) {
        if (parent.link.from!==row.link.from) return;
        const shared=prefix.map(p=>p.shared?p:{...p,shared:++nextShared});
        updates.set(parent,[...shared,...knots.slice(index+1)]);
        updates.set(row,shared);
      } else {
        // Feed and direct-send branches cross racks. Copy positions only.
        updates.set(row,prefix.map(({x,y})=>({x,y})));
      }
    }
    flush(updates,true);
  }
  // Moving an entire output preserves the whole chain on every branch.
  // The old and new racks can have different feed identities for 'src'.
  function inheritFan(scope,{replacement,targets},previous) {
    const updates=new Map();
    for (const link of targets) {
      const knots=bends.get(previous.wire(scope,link));
      const row=byKey.get(visual.wire(scope,{...link,from:replacement}));
      if (knots && row) updates.set(row,knots);
    }
    flush(updates,true);
  }
  // LinkConnector.dragFromLinkSegment starts the branch at the upstream
  // end of this span. The first span has no reroute to inherit.
  function grabSegment(arc,e) {
    const row=byArc.get(arc);
    if (!row || !points(row).length) return;
    const {scope,link}=row;
    const a=anchor(scope,link.from,true), b=anchor(scope,link.to,false,link.port);
    const segment=wireSegment(a,b,points(row),boardPoint(board,e),renderMode());
    const handle=state(row).handles[segment-1];
    if (handle) return grab(arc,handle);
  }
  function bend(arc,e,index) {
    const row=byArc.get(arc);
    if (!row) return;
    const knots=points(row), updates=new Map();
    if (index===undefined) {
      const a=anchor(row.scope,row.link.from,true), b=anchor(row.scope,row.link.to,false,row.link.port);
      const p=boardPoint(board,e);
      const next=insertKnot(a,b,knots,p,renderMode()), at=next.indexOf(p);
      if (at<0) return;
      // The segment entering a shared knot belongs to every chain through
      // that knot. Refuse the whole insertion if any chain is already full.
      const hits=through(row,at);
      if (hits.some(hit=>points(hit.row).length>=MAX_POINTS-2)) return;
      if (hits.length>1) p.shared=++nextShared;
      for (const hit of hits) updates.set(hit.row,hit.row===row?next:points(hit.row).toSpliced(hit.index,0,p));
    } else {
      if (!knots[index]) return;
      for (const hit of through(row,index)) updates.set(hit.row,points(hit.row).toSpliced(hit.index,1));
    }
    const commit=beginBend();
    flush(updates,true);
    commit();
  }
  function finish(cancel) {
    if (!move) return;
    pan.stop();
    const {handle,pointer,before,commit,dirty}=move;
    move=null;
    if (handle.hasPointerCapture(pointer)) handle.releasePointerCapture(pointer);
    if (cancel) {
      if (dirty) flush(before);
      return;
    }
    // Clicks and completed drags select once. Only a displacement enters history.
    if (dirty) commit();
    if (handle.isConnected) selectKnot?.(handle);
  }
  let move, changed, disposed=false;
  // Reroute drags reuse the shared edge speed curve, like cable drags and
  // card moves. One pending frame only while the held pointer stays near an
  // edge; finish, cancel and dispose all stop it.
  const viewport=board.closest('.viewport');
  const pan=edgePan(viewport,drag);
  layer.addEventListener('pointerdown',e=>{
    const handle=e.target.closest('.fx-knot');
    if (disposed || !handle || move || e.ctrlKey || e.metaKey || board.classList.contains('fx-wiring') ||
        knotGesture({button:e.button,shiftKey:e.shiftKey,knot:true})!=='move') return;
    e.stopPropagation();
    e.preventDefault();
    const row=byArc.get(handle.closest('.fx-arc'));
    const index=Number(handle.dataset.index);
    const origin=row && points(row)[index];
    if (!origin) return;
    const at=boardPointer(board,e);
    move={hits:through(row,index),handle,pointer:e.pointerId,clientX:e.clientX,clientY:e.clientY,
      origin,dx:origin.x-at.x,dy:origin.y-at.y};
    handle.setPointerCapture(e.pointerId);
    viewport.focus({preventScroll:true});
  });
  function drag(e,fromPointerMove=false) {
    const d=move;
    if (!d || e.pointerId!==d.pointer) return;
    if (fromPointerMove && lostPrimaryButton(e)) return finish(false);
    // As in CanvasPointer, test drift in client pixels only until drag
    // starts. A release may be the first event to cross the threshold.
    if (!d.before) {
      if (withinClickDrift(d,e)) return;
      d.before=new Map(d.hits.map(({row})=>[row,points(row)]));
    }
    if (fromPointerMove) pan.update(e);
    const p=boardPoint(board,e,d.dx,d.dy),updates=new Map();
    const atOrigin=p.x===d.origin.x && p.y===d.origin.y;
    for (const {row,index} of d.hits) {
      const previous=points(row)[index];
      if (!previous || previous.x===p.x && previous.y===p.y) continue;
      const initial=d.before.get(row);
      // A round trip must preserve the array identity checked by current().
      updates.set(row,atOrigin?initial:initial.toSpliced(index,1,{...initial[index],...p}));
    }
    if (!updates.size) return;
    d.commit??=beginBend();
    d.dirty=!atOrigin;
    flush(updates);
  }
  layer.addEventListener('pointermove',e=>drag(e,true));
  layer.addEventListener('pointerup',e=>{
    if (move?.pointer!==e.pointerId) return;
    if (!(e.button>0)) drag(e);
    finish(false);
  });
  for (const type of ['pointercancel','lostpointercapture']) layer.addEventListener(type,e=>{
    if (move?.pointer===e.pointerId) finish(true);
  });
  const cancel=()=>finish(true);
  window.addEventListener('blur',cancel);
  // Until release the old selection is still active. Handle these keys
  // before frame shortcuts can delete it or consume Escape instead of cancelling.
  function duringMove(e) {
    if (!move || e.target!==viewport || e.defaultPrevented || e.isComposing || e.keyCode===229) return;
    if (e.key==='Escape') cancel();
    else if (e.key!=='Delete' && e.key!=='Backspace') return;
    e.preventDefault();
    e.stopImmediatePropagation();
  }
  viewport.addEventListener('keydown',duringMove,{capture:true});
  function redraw(changed) {
    if (changed==null) { rebuild(); return refresh(links); }
    const rows=new Set();
    const ids=typeof changed==='string'?[changed]:changed;
    for (const id of ids) {
      const hit=byNode.get(id);
      if (hit) for (const row of hit) rows.add(row);
    }
    refresh([...rows]);
  }
  function handles(hits) {
    return hits.filter(({row})=>visible(row)).map(({row,index})=>state(row).handles[index]);
  }
  // One selectable item per chain point, with an SVG handle on every arc.
  // Freeze membership and positions once for a group or marquee gesture.
  function reroutes() {
    const result=[],seen=new Set();
    for (const row of links) {
      if (!visible(row)) continue;
      points(row).forEach(({x,y},index)=>{
        const hits=through(row,index);
        if (seen.has(hits)) return;
        seen.add(hits);
        const el=state(row).handles[index];
        result.push({key:row.key,index,el,pos:[x,y],
          members:hits.map(hit=>({key:hit.row.key,index:hit.index})),
          move(dx,dy,batch) {
            const updates=batch ?? new Map();
            const at={x:Math.max(0,Math.min(board.offsetWidth,x+dx)),y:Math.max(0,Math.min(board.offsetHeight,y+dy))};
            for (const {row,index} of hits) {
              const next=updates.get(row) ?? points(row).slice();
              next[index]={...next[index],...at};
              updates.set(row,next);
            }
            if (!batch) flush(updates);
          }});
      });
    }
    return result;
  }
  reroutes.handles=el=>{
    const row=byArc.get(el.closest('.fx-arc'));
    return row?handles(through(row,Number(el.dataset.index))):[el];
  };
  reroutes.flush=flush;
  return {bend,redraw,reroutes,grab,grabSegment,current,inherit,inheritFan,subscribe:fn=>{changed=fn;},
    busy:()=>!!move,cancel,dispose(){
      disposed=true;
      window.removeEventListener('blur',cancel);
      viewport.removeEventListener('keydown',duringMove,{capture:true});
      changed=null;
      cancel();
    }};
}
