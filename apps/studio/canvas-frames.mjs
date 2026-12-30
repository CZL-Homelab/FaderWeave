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

export function canvasFrames({viewport,board,zh,key,change,menu,focus,editable,action,selectionChanged,zoom}) {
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
  const effectIds=ids=>visible(ids).filter(id=>cards.get(id).el.dataset.kind!=='note');
  const pinned=id=>cards.get(id)?.el.dataset.pinned==='true';
  const nodeState=id=>{
    const data=cards.get(id).el.dataset;
    return {muted:data.muted==='true',bypass:data.bypass==='true'};
  };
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
    selectionChanged?.();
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
  function fit(ids=selected(),scale=false) {
    if (typeof ids==='string') ids=[ids];
    if (!visible(ids).length) return;
    if (scale && zoom) {
      const r=extent(ids);
      const target=Math.min(1.5,viewport.clientWidth/(r.w+88),viewport.clientHeight/(r.h+88));
      zoom(target*width/board.getBoundingClientRect().width);
    }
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
    selectionChanged?.();
    refocus();
    rename(groups.get(id));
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
    const fx=effectIds(ids);
    if (editable() && fx.length) rows.push(
      ['enable',tr('启用可见效果','Enable visible effects'),()=>batch('enable',fx),'check'],
      ['bypass',tr('旁路可见效果','Bypass visible effects'),()=>batch('bypass',fx),'pulse'],
      ['mute',tr('静音可见效果','Mute visible effects'),()=>batch('mute',fx),'mute'],
      ['unmute',tr('取消静音可见效果','Unmute visible effects'),()=>batch('unmute',fx),'mute']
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
      const fx=effectIds(ids), states=fx.map(nodeState);
      const muted=states.filter(s=>s.muted).length, bypassed=states.filter(s=>s.bypass).length;
      const mixedMute=!!fx.length && muted>0 && muted<fx.length;
      const mixedBypass=!!fx.length && bypassed>0 && bypassed<fx.length;
      const mixed=mixedMute || mixedBypass;
      const hidden=g.ids.length-ids.length;
      const box=document.createElement('div');
      box.className='fx-frame';
      box.dataset.frameId=g.id;
      box.dataset.effects=String(fx.length);
      box.dataset.hidden=String(hidden);
      box.dataset.mixed=String(mixed);
      box.dataset.muted=String(muted>0);
      box.dataset.bypassed=String(bypassed>0);
      box.dataset.mixedBypass=String(mixedBypass);
      box.dataset.mixedMute=String(mixedMute);
      const head=document.createElement('div');
      head.className='fx-frame-head';
      head.tabIndex=0;
      head.role='group';
      head.dataset.mixed=String(mixed);
      head.dataset.effects=String(fx.length);
      head.title=tr('拖动整组 · 双击改名 · 右键更多','Drag group · Double-click to rename · Right-click for more');
      const name=document.createElement('span'), count=document.createElement('small');
      name.className='fx-frame-name';
      name.textContent=name.title=label(g);
      count.textContent=String(fx.length)+(hidden?' +'+hidden+tr('隐',' hidden'):'');
      count.title=tr('可见效果 ','Visible effects ')+fx.length+(hidden?tr(' · 隐藏成员 ',' · hidden members ')+hidden:'');
      head.append(name,count);
      if (mixed) {
        const badge=document.createElement('small');
        badge.className='fx-frame-mixed';
        badge.textContent=tr('混合','Mixed');
        badge.title=tr('可见效果状态不一致','Visible effects have mixed states');
        head.append(badge);
      }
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
        return button;
      }
      if (editable() && fx.length) {
        const bypass=tool('toggle-bypass','pulse',tr('旁路或还原先前状态','Bypass or restore previous states'));
        bypass.dataset.mixed=String(mixedBypass);
        bypass.setAttribute('aria-pressed',String(!!fx.length && bypassed===fx.length));
        const mute=tool('toggle-mute','mute',tr('静音或还原先前状态','Mute or restore previous states'));
        mute.dataset.mixed=String(mixedMute);
        mute.setAttribute('aria-pressed',String(!!fx.length && muted===fx.length));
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
    if (editable && !editable()) return;
    if (board.classList.contains('fx-space')) return;
    if (drag || e.button!==0 || !width || !height || !cards.size || board.classList.contains('patching')) return;
    const target=e.target;
    if (target.closest(control)) return;
    const g=frameOf(target);
    const id=target.closest(cardSelector)?.dataset.fxKey;
    const ctrl=e.ctrlKey || e.metaKey;
    const add=ctrl || e.shiftKey;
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
      if (e.altKey && !ctrl && !e.shiftKey) kind='duplicate';
    } else {
      if (target.closest('.node,.wire,[data-node],.fx-card')) return;
      if (ctrl && e.shiftKey) return;
      if (!add || e.altKey) { clear(); return; } // Let the host pan on an unmodified drag.
      kind='box';
      handle=viewport;
      if (!e.shiftKey) clear();
    }
    const ids=selected();
    const movable=ids.filter(k=>!pinned(k));
    if (kind==='move' && (pinned(id) || !movable.length)) { refocus(); return; }
    consume(e);
    refocus();
    handle.setPointerCapture(e.pointerId);
    drag={kind,g,handle,id,add,ids,previous,initial:point(e),pointer:e.pointerId,
      clientX:e.clientX,clientY:e.clientY,
      rect:g?bounds(g):extent(kind==='duplicate'?ids:movable),startW:g?.w,startH:g?.h,
      positions:movable.map(k=>[k,cards.get(k).x,cards.get(k).y])};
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
      const hits=[];
      for (const [id,c] of cards)
        if (c.x<x+w && c.y<y+h && c.x+c.w>x && c.y+c.h>y) hits.push(id);
      let ids;
      if (e.altKey) {
        marquee.dataset.mode='remove';
        const remove=new Set(hits);
        ids=d.previous.filter(id=>!remove.has(id));
      } else if (e.shiftKey) {
        marquee.dataset.mode='add';
        ids=[...new Set([...d.previous,...hits])];
      } else {
        marquee.dataset.mode='replace';
        ids=hits;
      }
      choose(ids,false);
      return;
    }
    if (d.kind==='resize') {
      d.g.w=clamp(r.w+dx,0,width-r.x);
      d.g.h=clamp(r.h+dy,0,height-r.y);
      positionFrames();
      return;
    }
    const snap=(v,pos)=>e.shiftKey?Math.round((pos+v)/16)*16-pos:v;
    const x=clamp(snap(dx,r.x),-r.x,width-r.x-r.w);
    const y=clamp(snap(dy,r.y),-r.y,height-r.y-r.h);
    if (d.kind==='duplicate') {
      d.point={x:r.x+x,y:r.y+y};
      marquee.dataset.mode='copy';
      marquee.hidden=false;
      place(marquee,{...r,...d.point});
      return;
    }
    for (const [id,left,upper] of d.positions) {
      const c=cards.get(id);
      c.x=left+x;
      c.y=upper+y;
      place(c.el,{x:c.x,y:c.y});
    }
    positionFrames();
    change();
  }
  function restorePositions(d) {
    for (const [id,x,y] of d.positions || []) {
      const c=cards.get(id);
      if (!c) continue;
      c.x=x;
      c.y=y;
      place(c.el,{x,y});
    }
  }
  function finish(cancel=false) {
    const d=drag;
    if (!d) return;
    drag=null;
    cancelAnimationFrame(pending);
    marquee.hidden=true;
    delete marquee.dataset.mode;
    suppressed=d.moved || d.add;
    if (d.handle.hasPointerCapture(d.pointer)) d.handle.releasePointerCapture(d.pointer);
    if (cancel) {
      choose(d.previous,false);
      if (d.kind==='resize') { d.g.w=d.startW; d.g.h=d.startH; }
      if (d.kind==='move' || d.kind==='duplicate') restorePositions(d);
      positionFrames();
      if (d.kind==='move' && d.moved) change();
    } else if (d.kind==='box') {
      if (selection.size) focus(selected().at(-1));
    } else if (d.kind==='duplicate') {
      restorePositions(d);
      positionFrames();
      if (d.moved && d.point && editable()) action('duplicate',d.ids,{point:d.point});
    } else if (d.moved) {
      if (d.kind==='move') for (const [id] of d.positions) {
        const {x,y}=cards.get(id);
        points.delete(id);
        points.set(id,{x,y});
      }
      save();
    } else if (d.id && !d.add && selection.size>1) select(d.id);
  }
  function shortcut(e) {
    if (e.defaultPrevented || e.isComposing || e.target.closest(control) || board.classList.contains('patching')) return;
    const code=e.key.toLowerCase(), mod=e.ctrlKey || e.metaKey;
    const g=frameOf(e.target);
    if (code==='escape' && (drag || selection.size)) {
      consume(e);
      if (drag) finish(true); else clear();
      return;
    }
    if (e.altKey || drag || (!cards.size && !(mod && code==='v'))) return;
    if (g && (code==='enter' || code==='f2')) { consume(e); rename(g); return; }
    const ids=selected();
    let command;
    if (mod && !e.shiftKey) {
      if (code==='a') { consume(e); choose([...cards.keys()]); return; }
      if (code==='b' || code==='m') {
        const fx=effectIds(ids);
        if (!fx.length) return;
        const bypass=code==='b';
        const all=fx.every(id=>nodeState(id)[bypass?'bypass':'muted']);
        consume(e);
        if (!e.repeat) batch(bypass?(all?'enable':'bypass'):(all?'unmute':'mute'),ids);
        return;
      }
      command={g:'group',c:'copy',v:'paste'}[code];
    } else if (mod && e.shiftKey && code==='g') command='ungroup';
    else if (!mod && !e.shiftKey && ['delete','backspace'].includes(code)) command='delete';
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
  function placeAt(ids,{x,y}={}) {
    if (!Array.isArray(ids)) ids=ids?[ids]:[];
    const movable=visible(ids).filter(id=>!pinned(id));
    if (!movable.length || !Number.isFinite(x) || !Number.isFinite(y)) return;
    const r=extent(movable);
    let dx=x-r.x, dy=y-r.y;
    if (width && height) {
      dx=clamp(dx,-r.x,Math.max(-r.x,width-r.x-r.w));
      dy=clamp(dy,-r.y,Math.max(-r.y,height-r.y-r.h));
    }
    let changed=false;
    for (const id of movable) {
      const c=cards.get(id);
      const nx=c.x+dx, ny=c.y+dy;
      if (nx!==c.x || ny!==c.y) changed=true;
      c.x=nx;
      c.y=ny;
      place(c.el,{x:nx,y:ny});
      points.delete(id);
      points.set(id,{x:nx,y:ny});
    }
    positionFrames();
    save();
    if (changed) change();
  }
  function reset() {
    finish(true);
    for (const id of points.keys()) if (!pinned(id)) points.delete(id);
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
  function remember(ids) {
    for (const id of visible(ids)) {
      const {x,y}=cards.get(id);
      points.set(id,{x,y});
    }
    save();
  }
  return {refresh,dispose,selected,group,clear,fit,select,reset,forget,placeAt,remember,busy:()=>!!drag};
}
