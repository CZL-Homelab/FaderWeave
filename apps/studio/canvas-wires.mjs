// SPDX-License-Identifier: AGPL-3.0-only
import { canvasId } from '../../packages/routes/workflow.mjs';
import { edgePan } from './canvas-camera.mjs';
import { insertKnot, wirePath, wireSegment } from './canvas-knots.mjs';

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
    const feed=link.from==='src' && racks.get(scope)?.feed;
    const start=feed?token(feed.scope,feed.from):token(scope,link.from);
    return start+'>'+token(scope,link.to)+':'+link.port;
  }
  return {get,toggle,all,wire,bends,flags};
}

// Bend handles are local layout only. Use the same paths for hit testing
// and the minimap, and never send a layout change to the audio engine.
export function canvasWires({board,layer,anchor,visual,links,beginBend,zh}) {
  const {bends}=visual;
  const byArc=new Map(), byNode=new Map(), states=new WeakMap();
  // A copied branch starts on top of its parent. Mark coincident handles
  // without scanning other wires on every drag or changing the hit order.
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
  const points=row=>bends.get(row.key) || [];
  const index=(key,row)=>{
    let rows=byNode.get(key);
    if (!rows) byNode.set(key,rows=new Set());
    rows.add(row);
  };
  for (const row of links) {
    row.key=visual.wire(row.scope,row.link);
    byArc.set(row.group,row);
    index(row.scope+'/'+row.link.from,row);
    if (row.feed) index(row.feed.scope+'/'+row.feed.from,row);
    index(row.scope+'/'+row.link.to,row);
  }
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
  function measure(row,cache) {
    const {link,scope}=row;
    const a=end(row,cache,true), b=end(row,cache,false);
    const knots=points(row);
    return {
      row,a,b,
      d:wirePath(a,b,knots),
      knots,
      hide:[link.from,link.to].some(id=>visual.get(scope+'/'+id).lines) ||
        !!(row.feed && visual.get(row.feed.scope+'/'+row.feed.from).lines)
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
        const sockets=document.createElementNS(layer.namespaceURI,'g');
        for (const input of [true,false]) {
          const socket=document.createElementNS(layer.namespaceURI,'circle');
          socket.classList.add('fx-socket');
          socket.dataset.socket=input?'input':'output';
          socket.setAttribute('cx',input?-16:16);
          socket.setAttribute('r',5);
          const title=document.createElementNS(layer.namespaceURI,'title');
          title.textContent=input?(zh?'拖到输出端更换来源':'Drag to an output to change source'):
            (zh?'拖到输入端新增分支':'Drag to an input to branch');
          socket.append(title);
          sockets.append(socket);
        }
        wrap.append(sockets);
        el=document.createElementNS(layer.namespaceURI,'circle');
        el.classList.add('fx-knot');
        el.dataset.index=String(index);
        el.setAttribute('r',6);
        const label=document.createElementNS(layer.namespaceURI,'title');
        label.textContent=(zh?'移动此线转接点 · ':'Move this cable’s reroute · ')+row.link.from+' → '+
          row.link.to+(row.link.port?' B':' A');
        el.append(label);
        wrap.append(el);
        group.append(wrap);
        handles[index]=el;
        dot=dots[index]={wrap,sockets,x:NaN,y:NaN};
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
    const cache=new Map();
    const plans=rows.map(row=>measure(row,cache));
    for (const plan of plans) apply(plan);
  }
  function set(row,next) {
    if (next.length) bends.set(row.key,next);
    else bends.delete(row.key);
    if (bends.size>512) bends.delete(bends.keys().next().value);
    refresh([row]);
    changed?.();
  }
  function grab(arc,el) {
    const row=byArc.get(arc), wrap=el.closest('.fx-reroute');
    if (!row || !wrap) return;
    const index=Number(wrap.dataset.index), knots=points(row);
    if (!knots[index] || state(row).dots[index]?.wrap!==wrap) return;
    return {key:row.key,knots,index,part:el.dataset.socket};
  }
  // Called only on the remounted board after a validated edit. Resolve the
  // new wire by its actual destination (including Mix B) and instance IDs.
  // A new branch takes a copy of the upstream bends. A new source keeps the
  // grabbed bend and everything downstream. The graph owns the undo entry.
  function inherit({key,knots,index,part},scope,to,port) {
    const row=links.find(r=>r.scope===scope && r.link.to===to && r.link.port===port);
    if (!row || row.key===key || bends.get(key)!==knots) return;
    const source=part==='input';
    if (source) bends.delete(key);
    set(row,source?knots.slice(index):knots.slice(0,index+1));
  }
  // LinkConnector.dragFromLinkSegment starts the branch at the upstream
  // end of this span. The first span has no reroute to inherit.
  function grabSegment(arc,e) {
    const row=byArc.get(arc);
    if (!row || !points(row).length) return;
    const {scope,link}=row;
    const a=anchor(scope,link.from,true), b=anchor(scope,link.to,false,link.port);
    const segment=wireSegment(a,b,points(row),boardPoint(board,e));
    if (segment) return grab(arc,state(row).handles[segment-1]);
  }
  function bend(arc,e,index) {
    const row=byArc.get(arc);
    if (!row) return;
    const knots=points(row);
    const [a,b]=[anchor(row.scope,row.link.from,true),anchor(row.scope,row.link.to,false,row.link.port)];
    const commit=beginBend();
    const next=index===undefined?insertKnot(a,b,knots,boardPoint(board,e)):knots.filter((_,i)=>i!==index);
    set(row,next);
    commit();
  }
  function finish(cancel) {
    if (!move) return;
    pan.stop();
    const {handle,pointer,row,before,commit}=move;
    move=null;
    if (handle.hasPointerCapture(pointer)) handle.releasePointerCapture(pointer);
    if (cancel) set(row,before);
    else commit();
  }
  let move, changed;
  // Reroute drags reuse the shared edge speed curve, like cable drags and
  // card moves. One pending frame only while the held pointer stays near an
  // edge; finish, cancel and dispose all stop it.
  const pan=edgePan(board.closest('.viewport'),e=>{ if (move) drag(e,true); });
  layer.addEventListener('pointerdown',e=>{
    const handle=e.target.closest('.fx-knot');
    if (!handle || move || board.classList.contains('fx-wiring') ||
        knotGesture({button:e.button,shiftKey:e.shiftKey,knot:true})!=='move') return;
    e.stopPropagation();
    e.preventDefault();
    const row=byArc.get(handle.closest('.fx-arc'));
    move={row,handle,commit:beginBend(),before:points(row),index:Number(handle.dataset.index),pointer:e.pointerId};
    handle.setPointerCapture(e.pointerId);
    board.closest('.viewport').focus({preventScroll:true});
  });
  function drag(e,fromPan=false) {
    if (!move || e.pointerId!==move.pointer) return;
    const next=move.before.slice();
    next[move.index]=boardPoint(board,e);
    set(move.row,next);
    if (!fromPan) pan.update(e);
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
  function redraw(changed) {
    if (changed==null) return refresh(links);
    const rows=new Set();
    const ids=typeof changed==='string'?[changed]:changed;
    for (const id of ids) {
      const hit=byNode.get(id);
      if (hit) for (const row of hit) rows.add(row);
    }
    refresh([...rows]);
  }
  function reroutes() {
    const result=[];
    for (const row of links) {
      if (row.group.style.display==='none' || row.group.classList.contains('fx-lines-hidden')) continue;
      points(row).forEach(({x,y},i)=>result.push({key:row.key,index:i,el:state(row).handles[i],pos:[x,y],move(dx,dy) {
        const next=points(row).slice();
        next[i]={x:Math.max(0,Math.min(board.offsetWidth,x+dx)),y:Math.max(0,Math.min(board.offsetHeight,y+dy))};
        set(row,next);
      }}));
    }
    return result;
  }
  return {bend,redraw,reroutes,grab,grabSegment,inherit,subscribe:fn=>{changed=fn;},
    busy:()=>!!move,cancel,dispose(){window.removeEventListener('blur',cancel);changed=null;cancel();}};
}
