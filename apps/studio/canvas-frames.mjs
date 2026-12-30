// SPDX-License-Identifier: AGPL-3.0-only
import { icon } from '../console/ui.mjs';

const clamp=(value,min,max)=>Math.max(min,Math.min(max,value));
const cardSelector='section.fx-card[data-fx-key]';
const control='input,select,textarea,button,a,[contenteditable],[role=slider],[role=textbox],.fx-port,.fx-controls';
const pad=18, top=48;
const validId=id=>typeof id==='string' && /^[\w.:-]{1,36}\/[\w.:-]{1,36}$/.test(id);
const validSize=n=>Number.isFinite(n) && n>=0 && n<=100000;
const title=text=>typeof text==='string' ? [...text.normalize('NFC').replace(/[^\p{L}\p{M}\p{N} ._+·()（）&-]/gu,'')
  .trim().replace(/ +/g,' ')].slice(0,36).join('') : '';

// Positions are logical CSS pixels. Keep source names, parameters, bindings and
// transport state out of this local layout, including when the view is filtered.
function layout(key) {
  const points=new Map(), groups=new Map();
  const slot=key && 'fw.canvas.v1.'+key;
  try {
    const raw=slot && localStorage.getItem(slot);
    const data=raw && raw.length<=131072 && JSON.parse(raw);
    if (Array.isArray(data?.points)) for (const row of data.points.slice(-512)) {
      if (!Array.isArray(row)) continue;
      const [id,x,y]=row;
      if (validId(id) && validSize(x) && validSize(y)) points.set(id,{x,y});
    }
    const assigned=new Set();
    if (Array.isArray(data?.groups)) for (const row of data.groups.slice(0,128)) {
      if (!Array.isArray(row?.ids) || !Number.isSafeInteger(row.id) || row.id<1 || row.id>128 || groups.has(row.id)) continue;
      const ids=[...new Set(row.ids.slice(0,512).filter(id=>validId(id) && !assigned.has(id)))];
      if (!ids.length || assigned.size+ids.length>512) continue;
      ids.forEach(id=>assigned.add(id));
      groups.set(row.id,{id:row.id,ids,name:title(row.name),w:validSize(row.w)?row.w:0,h:validSize(row.h)?row.h:0});
    }
  } catch { /* Private browsing or a damaged layout. */ }
  function save() {
    if (!slot) return;
    const rows=[...points].slice(-512).map(([id,{x,y}])=>[id,x,y]);
    try { localStorage.setItem(slot,JSON.stringify({points:rows,groups:[...groups.values()]})); }
    catch { /* Keep the current canvas usable without persistence. */ }
  }
  return {points,groups,save};
}

function place(el,{x,y,w,h}) {
  el.style.left=x+'px';
  el.style.top=y+'px';
  if (w!==undefined) el.style.width=w+'px';
  if (h!==undefined) el.style.height=h+'px';
}

export function canvasFrames({viewport,board,zh,key,change,menu,focus,editable,action}) {
  const tr=(cn,en)=>zh?cn:en;
  const {points,groups,save}=layout(key);
  const cards=new Map(), boxes=new Map();
  const defaults=new WeakMap();
  const lifetime=new AbortController();
  const on=(el,type,fn)=>el.addEventListener(type,fn,{capture:true,signal:lifetime.signal});
  const layer=document.createElement('div');
  layer.className='fx-frame-layer';
  const marquee=document.createElement('div');
  marquee.className='fx-marquee';
  marquee.hidden=true;
  let selection=new Set(), width=0, height=0, drag, pending, suppressed=false;
  const visible=ids=>ids.filter(id=>cards.has(id));
  const selected=()=>[...selection];
  const label=g=>g.name || tr('分组 ','Group ')+g.id;
  const refocus=()=>viewport.focus({preventScroll:true});

  function highlight() {
    for (const [id,{el}] of cards) el.classList.toggle('fx-selected',selection.has(id));
    for (const [group,box] of boxes) box.classList.toggle('fx-frame-active',visible(group.ids).every(id=>selection.has(id)));
  }
  function choose(ids,notify=true) {
    selection=new Set(visible(ids));
    highlight();
    if (notify && selection.size) focus(selected().at(-1));
  }
  function select(ids) { choose(Array.isArray(ids)?ids:[ids]); }
  function clear() { choose([]); }
  function extent(ids) {
    let x=width,y=height,right=0,bottom=0;
    for (const id of ids) {
      const c=cards.get(id);
      if (!c) continue;
      x=Math.min(x,c.x);
      y=Math.min(y,c.y);
      right=Math.max(right,c.x+c.w);
      bottom=Math.max(bottom,c.y+c.h);
    }
    return {x,y,w:right-x,h:bottom-y};
  }
  function fit(ids=selected()) {
    if (typeof ids==='string') ids=[ids];
    if (!visible(ids).length) return;
    const {x,y,w,h}=extent(ids);
    const area=viewport.getBoundingClientRect(), rect=board.getBoundingClientRect();
    if (!width || !height) return;
    viewport.scrollBy(rect.left+(x+w/2)*rect.width/width-area.left-viewport.clientWidth/2,
      rect.top+(y+h/2)*rect.height/height-area.top-viewport.clientHeight/2);
  }
  function bounds(g) {
    const c=extent(g.ids);
    // Near the top edge put the title below the cards, keeping their controls reachable.
    const lower=c.y<top && c.y+c.h+top<=height;
    const x=Math.max(0,c.x-pad), y=Math.max(0,c.y-(lower?pad:top));
    const w=clamp(Math.max(c.x+c.w+pad-x,g.w),0,width-x);
    const h=clamp(Math.max(c.y+c.h+(lower?top:pad)-y,g.h),0,height-y);
    return {x,y,w,h,lower};
  }
  function positionFrames() {
    for (const [g,box] of boxes) {
      const r=bounds(g);
      box.classList.toggle('fx-frame-lower',r.lower);
      place(box,r);
    }
  }
  function remove(g) {
    groups.delete(g.id);
    drawFrames();
    save();
    refocus();
  }
  function group() {
    const ids=selected();
    if (!ids.length || ids.length>512) return;
    const same=[...groups.values()].find(g=>g.ids.length===ids.length && g.ids.every(id=>selection.has(id)));
    if (same) { refocus(); return; }
    // A node belongs to at most one frame. Keep any unselected siblings intact.
    if (groups.size>=128 && ![...groups.values()].some(g=>g.ids.every(id=>selection.has(id)))) return;
    for (const [id,g] of groups) {
      g.ids=g.ids.filter(k=>!selection.has(k));
      if (!g.ids.length) groups.delete(id);
    }
    let id=1;
    while (groups.has(id)) ++id;
    groups.set(id,{id,ids,name:'',w:0,h:0});
    drawFrames();
    save();
    refocus();
  }
  function rename(g) {
    const el=boxes.get(g)?.querySelector('.fx-frame-name');
    if (!el || el.hidden) return;
    const input=document.createElement('input');
    input.className='fx-frame-rename';
    input.setAttribute('aria-label',tr('分组名称','Group name'));
    input.maxLength=36;
    input.autocomplete='off';
    input.value=label(g);
    el.hidden=true;
    el.after(input);
    function finish(commit) {
      input.onblur=null;
      if (commit && boxes.get(g)?.contains(input)) {
        g.name=title(input.value);
        el.textContent=el.title=label(g);
        save();
      }
      input.remove();
      el.hidden=false;
    }
    input.onblur=()=>finish(true);
    input.onkeydown=e=>{
      if (e.isComposing || !['Escape','Enter'].includes(e.key)) return;
      e.preventDefault();
      e.stopPropagation();
      finish(e.key==='Enter');
      refocus();
    };
    input.focus({preventScroll:true});
    input.select();
  }
  function batch(cmd,ids) {
    if (!lifetime.signal.aborted && (cmd==='copy' || editable()) && (ids.length || cmd==='paste')) action(cmd,ids);
  }
  function commands(e,g) {
    e.preventDefault();
    e.stopPropagation();
    const ids=visible(g.ids);
    choose(ids);
    const rows=[
      ['rename',tr('重命名分组','Rename group'),()=>rename(g),'settings'],
      ['fit',tr('定位分组','Center group'),()=>fit(ids),'fit']
    ];
    if (editable()) rows.push(
      ['bypass',tr('整组旁路','Bypass group'),()=>batch('bypass',ids),'pulse'],
      ['enable',tr('启用整组','Enable group'),()=>batch('enable',ids),'check'],
      ['toggle-mute',tr('切换整组静音','Toggle group mute'),()=>batch('toggle-mute',ids),'mute']
    );
    rows.push(['ungroup',tr('解散分组','Ungroup'),()=>remove(g),'layers']);
    menu(e,rows);
  }
  function drawFrames() {
    boxes.clear();
    layer.replaceChildren();
    for (const g of groups.values()) {
      const ids=visible(g.ids);
      if (!ids.length) continue;
      const box=document.createElement('div');
      box.className='fx-frame';
      box.dataset.frameId=g.id;
      const head=document.createElement('div');
      head.className='fx-frame-head';
      head.tabIndex=0;
      head.role='group';
      head.title=tr('拖动整组 · 双击改名 · 右键更多','Drag group · Double-click to rename · Right-click for more');
      const name=document.createElement('span'), count=document.createElement('small');
      name.className='fx-frame-name';
      name.textContent=name.title=label(g);
      count.textContent=ids.length;
      head.append(name,count);
      function tool(cmd,glyph,hint) {
        const button=document.createElement('button');
        button.type='button';
        button.dataset.frameAction=cmd;
        button.title=hint;
        button.setAttribute('aria-label',hint);
        button.innerHTML=icon(glyph,15);
        button.onclick=e=>{
          e.stopPropagation();
          if (cmd==='menu') return commands(e,g);
          choose(ids);
          refocus();
          batch(cmd,ids);
        };
        head.append(button);
      }
      if (editable()) {
        tool('toggle-bypass','pulse',tr('旁路或恢复整组','Bypass or restore group')+' · Ctrl+B');
        tool('toggle-mute','mute',tr('静音或恢复整组','Mute or restore group')+' · Ctrl+M');
      }
      tool('menu','settings',tr('分组菜单','Group menu'));
      const handle=document.createElement('span');
      handle.className='fx-frame-resize';
      handle.title=tr('拖动调整分组大小','Drag to resize group');
      box.append(head,handle);
      boxes.set(g,box);
      layer.append(box);
    }
    positionFrames();
    highlight();
  }

  const frameOf=target=>groups.get(Number(target.closest('.fx-frame')?.dataset.frameId));
  const consume=e=>{ e.preventDefault(); e.stopImmediatePropagation(); };
  function point(e) {
    const r=board.getBoundingClientRect();
    return {x:(e.clientX-r.left)*width/r.width,y:(e.clientY-r.top)*height/r.height};
  }
  function start(e) {
    suppressed=false;
    if (board.classList.contains('fx-space')) return;
    if (drag || e.button!==0 || !width || !height || !cards.size || board.classList.contains('patching')) return;
    const target=e.target;
    if (target.closest(control)) return;
    const g=frameOf(target);
    const id=target.closest(cardSelector)?.dataset.fxKey;
    const add=e.ctrlKey || e.metaKey || e.shiftKey;
    const previous=selected();
    let kind='move', handle;
    if (g) {
      handle=target.closest('.fx-frame-head,.fx-frame-resize');
      if (!handle) return;
      if (handle.classList.contains('fx-frame-resize')) kind='resize';
      choose(visible(g.ids));
    } else if (cards.has(id)) {
      if (add && selection.has(id)) {
        consume(e);
        choose(previous.filter(k=>k!==id));
        refocus();
        suppressed=true;
        return;
      }
      if (!selection.has(id)) choose(add?[...previous,id]:[id]);
      handle=target.closest('.fx-title');
      if (!handle) {
        if (add) { consume(e); suppressed=true; refocus(); }
        return;
      }
    } else {
      if (target.closest('.node,.wire,[data-node],.fx-card')) return;
      if (!add) { clear(); return; } // Let the host pan on an unmodified drag.
      kind='box';
      handle=viewport;
      if (!e.shiftKey) clear();
    }
    consume(e);
    refocus();
    handle.setPointerCapture(e.pointerId);
    const ids=selected();
    drag={kind,g,handle,id,add,ids,previous,initial:point(e),pointer:e.pointerId,
      clientX:e.clientX,clientY:e.clientY,rect:g?bounds(g):extent(ids),startW:g?.w,startH:g?.h,
      positions:ids.map(k=>[k,cards.get(k).x,cards.get(k).y])};
  }
  function move(e) {
    const d=drag;
    if (!d.moved && Math.hypot(e.clientX-d.clientX,e.clientY-d.clientY)<4) return;
    d.moved=true;
    const p=point(e);
    const dx=Math.round(p.x-d.initial.x),dy=Math.round(p.y-d.initial.y);
    const r=d.rect;
    if (d.kind==='box') {
      const x=Math.min(p.x,d.initial.x),y=Math.min(p.y,d.initial.y);
      const w=Math.abs(p.x-d.initial.x),h=Math.abs(p.y-d.initial.y);
      marquee.hidden=false;
      place(marquee,{x,y,w,h});
      const ids=[...d.ids];
      for (const [id,c] of cards)
        if (c.x<x+w && c.y<y+h && c.x+c.w>x && c.y+c.h>y) ids.push(id);
      choose(ids,false);
      return;
    }
    if (d.kind==='resize') {
      d.g.w=clamp(r.w+dx,0,width-r.x);
      d.g.h=clamp(r.h+dy,0,height-r.y);
      positionFrames();
      return;
    }
    const x=clamp(dx,-r.x,width-r.x-r.w);
    const y=clamp(dy,-r.y,height-r.y-r.h);
    for (const [id,left,upper] of d.positions) {
      const c=cards.get(id);
      c.x=left+x;
      c.y=upper+y;
      place(c.el,{x:c.x,y:c.y});
    }
    positionFrames();
    change();
  }
  function finish(cancel=false) {
    const d=drag;
    if (!d) return;
    drag=null;
    cancelAnimationFrame(pending);
    marquee.hidden=true;
    suppressed=d.moved || d.add;
    if (d.handle.hasPointerCapture(d.pointer)) d.handle.releasePointerCapture(d.pointer);
    if (cancel) {
      choose(d.previous,false);
      if (d.kind==='resize') { d.g.w=d.startW; d.g.h=d.startH; }
      if (d.kind==='move') for (const [id,x,y] of d.positions) {
        const c=cards.get(id);
        c.x=x;
        c.y=y;
        place(c.el,{x,y});
      }
      positionFrames();
      if (d.kind==='move' && d.moved) change();
    } else if (d.kind==='box') {
      if (selection.size) focus(selected().at(-1));
    } else if (d.moved) {
      if (d.kind==='move') for (const id of d.ids) {
        const {x,y}=cards.get(id);
        points.delete(id);
        points.set(id,{x,y});
      }
      save();
    } else if (d.id && !d.add && selection.size>1) select(d.id);
  }
  function shortcut(e) {
    if (e.defaultPrevented || e.isComposing || e.altKey || e.target.closest(control) || board.classList.contains('patching')) return;
    const code=e.key.toLowerCase(), mod=e.ctrlKey || e.metaKey;
    const g=frameOf(e.target);
    if (code==='escape' && (drag || selection.size)) {
      consume(e);
      if (drag) finish(true); else clear();
      return;
    }
    if (drag || (!cards.size && !(mod && code==='v'))) return;
    if (g && (code==='enter' || code==='f2')) { consume(e); rename(g); return; }
    const ids=selected();
    let command;
    if (mod && !e.shiftKey) {
      if (code==='a') { consume(e); choose([...cards.keys()]); return; }
      command={g:'group',b:'toggle-bypass',m:'toggle-mute',c:'copy',v:'paste'}[code];
    } else if (mod && e.shiftKey && code==='g') command='ungroup';
    else if (!mod && !e.shiftKey && code==='delete') command='delete';
    if (!command || (!ids.length && command!=='paste')) return;
    consume(e);
    if (e.repeat) return;
    if (command==='group') return group();
    if (command==='ungroup') {
      const current=[...boxes.keys()].find(item=>visible(item.ids).every(id=>selection.has(id)) && visible(item.ids).length===ids.length);
      if (current) remove(current);
      return;
    }
    batch(command,ids);
  }
  on(viewport,'keydown',shortcut);
  on(viewport,'pointerdown',start);
  on(viewport,'pointermove',e=>{
    if (e.pointerId!==drag?.pointer) return;
    consume(e);
    cancelAnimationFrame(pending);
    pending=requestAnimationFrame(()=>move(e));
  });
  on(viewport,'pointerup',e=>{
    if (e.pointerId!==drag?.pointer) return;
    consume(e);
    move(e);
    finish();
  });
  for (const type of ['pointercancel','lostpointercapture']) on(viewport,type,e=>{
    if (e.pointerId===drag?.pointer) finish(true);
  });
  on(window,'blur',()=>finish(true));
  on(viewport,'click',e=>{
    if (suppressed && e.detail) consume(e);
    suppressed=false;
  });
  on(viewport,'contextmenu',e=>{
    const g=frameOf(e.target);
    if (g && !e.target.closest('input')) { consume(e); commands(e,g); }
  });
  on(viewport,'dblclick',e=>{
    const g=frameOf(e.target);
    if (g && !e.target.closest(control)) { consume(e); rename(g); }
  });
  on(viewport,'focusin',e=>{
    const g=frameOf(e.target);
    if (g && e.target.matches('.fx-frame-head')) choose(visible(g.ids));
    const id=e.target.dataset.fxKey;
    if (cards.has(id) && !selection.has(id)) select(id);
  });

  function refresh() {
    if (lifetime.signal.aborted || drag) return;
    if (!board.contains(layer)) board.prepend(layer);
    if (!board.contains(marquee)) board.append(marquee);
    width=board.offsetWidth;
    height=board.offsetHeight;
    if (!width || !height) return;
    const next=new Map();
    for (const el of board.querySelectorAll(cardSelector)) {
      const id=el.dataset.fxKey;
      if (!validId(id) || !el.offsetWidth || !el.offsetHeight) continue;
      const old=points.get(id), current=cards.get(id);
      const left=el.offsetLeft,upper=el.offsetTop;
      if (current?.el!==el || current.x!==left || current.y!==upper) defaults.set(el,{x:left,y:upper});
      const pos=old ?? defaults.get(el);
      const x=clamp(pos.x,0,width-el.offsetWidth);
      const y=clamp(pos.y,0,height-el.offsetHeight);
      next.set(id,{el,x,y,w:el.offsetWidth,h:el.offsetHeight,reposition:x!==left || y!==upper});
    }
    cards.clear();
    let moved=false;
    for (const [id,c] of next) {
      cards.set(id,c);
      if (!c.reposition) continue;
      moved=true;
      place(c.el,{x:c.x,y:c.y});
    }
    selection=new Set(visible(selected()));
    drawFrames();
    if (moved) change();
  }
  function reset() {
    finish(true);
    points.clear();
    for (const g of groups.values()) g.w=g.h=0;
    save();
    refresh();
  }
  // A later insertion can reuse the cable address of a deleted card. Only
  // an accepted deletion should forget membership, never hiding or filtering.
  function forget(ids) {
    const gone=new Set(ids);
    for (const id of gone) {
      points.delete(id);
      selection.delete(id);
    }
    for (const [id,g] of groups) {
      g.ids=g.ids.filter(k=>!gone.has(k));
      if (!g.ids.length) groups.delete(id);
    }
    drawFrames();
    save();
  }
  function dispose() {
    lifetime.abort();
    finish(true);
    clear();
    layer.remove();
    marquee.remove();
  }
  return {refresh,dispose,selected,group,clear,fit,select,reset,forget};
}
