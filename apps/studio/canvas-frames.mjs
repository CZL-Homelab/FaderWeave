// SPDX-License-Identifier: AGPL-3.0-only
import { cleanStyle, paintStyle, styleEditor } from './canvas-style.mjs';
import { recomputeInsideNodes, overlapBounding } from '../../third_party/litegraph/groups.js';
import { icon } from '../console/ui.mjs';
import { smartSnap } from './canvas-guides.mjs';

const clamp=(value,min,max)=>Math.max(min,Math.min(max,value));
const cardSelector='section.fx-card[data-fx-key]';
const control='input,select,textarea,button,a,[contenteditable],[role=slider],[role=textbox],.fx-port,.fx-controls';
const pad=18, top=48;
const rect=({x,y,w,h})=>[x,y,w,h];
const validId=id=>typeof id==='string' && /^[\w.:-]{1,36}\/[\w.:-]{1,36}$/.test(id);
const validSize=n=>Number.isFinite(n) && n>=0 && n<=100000;
const title=text=>typeof text==='string' ? [...text.normalize('NFC').replace(/[^\p{L}\p{M}\p{N} ._+·()（）&-]/gu,'')
  .trim().replace(/ +/g,' ')].slice(0,36).join('') : '';

// Positions are logical CSS pixels. Keep source names, parameters, bindings and
// transport state out of this local layout, including when the view is filtered.
function layout(key) {
  const points=new Map(), groups=new Map(), styles=new Map();
  const slot=key && 'fw.canvas.v1.'+key;
  try {
    const raw=slot && localStorage.getItem(slot);
    const data=raw && raw.length<=131072 && JSON.parse(raw);
    if (Array.isArray(data?.points)) for (const row of data.points.slice(-512)) {
      if (!Array.isArray(row)) continue;
      const [id,x,y]=row;
      if (validId(id) && validSize(x) && validSize(y)) points.set(id,{x,y});
    }
    if (Array.isArray(data?.styles)) for (const row of data.styles.slice(-512)) {
      if (!Array.isArray(row)) continue;
      const [id,style]=row;
      if (validId(id) || typeof id==='string' && /^@[\w.:-]{1,36}$/.test(id)) styles.set(id,cleanStyle(style));
    }
    if (Array.isArray(data?.groups)) for (const row of data.groups.slice(0,128)) {
      if (!Array.isArray(row?.ids) || !Number.isSafeInteger(row.id) || row.id<1 || row.id>128 || groups.has(row.id)) continue;
      const ids=[...new Set(row.ids.slice(0,512).filter(validId))];
      const g={id:row.id,ids,name:title(row.name),style:cleanStyle(row.style),w:validSize(row.w)?row.w:0,h:validSize(row.h)?row.h:0};
      if (validSize(row.x) && validSize(row.y) && g.w && g.h)
        Object.assign(g,{x:row.x,y:row.y,lower:row.lower===true});
      if (ids.length || g.x!==undefined) groups.set(g.id,g);
    }
  } catch { /* Private browsing or a damaged layout. */ }
  function save() {
    if (!slot) return;
    const rows=[...points].slice(-512).map(([id,{x,y}])=>[id,x,y]);
    try { localStorage.setItem(slot,JSON.stringify({points:rows,groups:[...groups.values()],styles:[...styles].slice(-512)})); }
    catch { /* Keep the current canvas usable without persistence. */ }
  }
  return {points,groups,styles,save};
}

function place(el,{x,y,w,h}) {
  el.style.left=x+'px';
  el.style.top=y+'px';
  if (w!==undefined) el.style.width=w+'px';
  if (h!==undefined) el.style.height=h+'px';
}

export function canvasFrames({viewport,board,zh,key,change,menu,focus,editable,action,selectionChanged,zoom,navigation,onTemplate,dialog,channelHandles,reroutes}) {
  const tr=(cn,en)=>zh?cn:en;
  const nav=navigation || {mode:'drag',guides:true};
  const {points,groups,styles,save}=layout(key);
  const channels=new Map([...board.querySelectorAll('.node[data-node]')].map(el=>['@'+el.dataset.node,el]));
  for (const [id,el] of channels) if (styles.has(id)) paintStyle(el,styles.get(id));
  const cards=new Map(), boxes=new Map();
  const defaults=new WeakMap();
  const lifetime=new AbortController();
  const on=(el,type,fn)=>el.addEventListener(type,fn,{capture:true,signal:lifetime.signal});
  const layer=document.createElement('div');
  layer.className='fx-frame-layer';
  const guideLayer=document.createElement('div');
  guideLayer.className='fx-guides';
  guideLayer.hidden=true;
  guideLayer.setAttribute('aria-hidden','true');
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
    for (const [group,box] of boxes) {
      const ids=visible(group.ids);
      box.classList.toggle('fx-frame-active',ids.length>0 && ids.every(id=>selection.has(id)));
    }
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
  function wrap(g) {
    if (!visible(g.ids).length) return;
    const c=extent(g.ids);
    // Near the top edge put the title below the cards, keeping their controls reachable.
    const lower=c.y<top && c.y+c.h+top<=height;
    const x=Math.max(0,c.x-pad), y=Math.max(0,c.y-(lower?pad:top));
    const w=clamp(Math.max(c.x+c.w+pad-x,g.w),0,width-x);
    const h=clamp(Math.max(c.y+c.h+(lower?top:pad)-y,g.h),0,height-y);
    Object.assign(g,{x,y,w,h,lower});
  }
  function bounds(g) {
    const w=Math.min(width,g.w),h=Math.min(height,g.h);
    return {x:clamp(g.x,0,width-w),y:clamp(g.y,0,height-h),w,h,lower:g.lower};
  }
  // Migrate legacy ID lists once. Afterwards the frame is independent of its
  // contents. Read membership at geometry boundaries, never per pointer move.
  function recompute() {
    if (!groups.size) return;
    const nodes=[...cards].map(([id,c])=>({id,boundingRect:rect(c)}));
    for (const g of groups.values()) {
      if (g.x===undefined) wrap(g);
      if (g.x===undefined) continue;
      const unavailable=g.ids.filter(id=>!cards.has(id));
      const inside=recomputeInsideNodes(rect(bounds(g)),nodes,[],[]);
      g.ids=[...unavailable,...Array.from(inside,n=>n.id)];
    }
  }
  // Freeze all positions for the gesture. This also catches cards just
  // dropped in a frame, fully enclosed frames, channels and cable bends.
  function contents(g) {
    const children=[...boxes.keys()].map(group=>({group,boundingRect:rect(bounds(group))}));
    const items=recomputeInsideNodes(rect(bounds(g)),channelHandles(),reroutes(),children);
    const moved=[{group:g},...items].map(item=>{
      if (!item.group) return item;
      const {group}=item,{x,y}=bounds(group);
      return {move:(dx,dy)=>{group.x=x+dx;group.y=y+dy;}};
    });
    return (dx,dy,only=false)=>moved.forEach(({move},i)=>only && i?move(0,0):move(dx,dy));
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
    selectionChanged?.();
    refocus();
  }
  function setStyles(ids,values) {
    ids.forEach((id,i)=>{
      const el=cards.get(id)?.el || channels.get(id);
      const style=cleanStyle(values[i]);
      if (Object.keys(style).length) styles.set(id,style);
      else styles.delete(id);
      if (el) paintStyle(el,style);
    });
    save();
  }
  function editStyle(ids,g) {
    const heading=g?tr('分组外观','Group style'):tr('节点外观','Node style')+(ids.length>1?' · '+ids.length:'');
    styleEditor(dialog,zh,heading,g?g.style:styles.get(ids[0]),update=>{
      if (g) {
        g.style=update(g.style);
        drawFrames();
        save();
      } else setStyles(ids,ids.map(id=>update(styles.get(id))));
      selectionChanged?.();
    });
  }
  function group(name,style) {
    const ids=selected();
    if (!ids.length || ids.length>512) return;
    const same=[...groups.values()].find(g=>g.ids.length===ids.length && g.ids.every(id=>selection.has(id)));
    if (same && typeof name!=='string') { refocus(); return; }
    if (groups.size>=128) return;
    remember(ids);
    let id=1;
    while (groups.has(id)) ++id;
    const preset=typeof name==='string';
    groups.set(id,{id,ids,name:preset?title(name):'',style:cleanStyle(style),w:0,h:0});
    drawFrames();
    save();
    selectionChanged?.();
    refocus();
    if (!preset) rename(groups.get(id));
  }
  function addFrame({x,y}) {
    if (groups.size>=128) return;
    let id=1;
    while (groups.has(id)) ++id;
    const w=Math.min(352,width),h=Math.min(230,height);
    const g={id,ids:[],name:'',x:clamp(x,0,width-w),y:clamp(y,0,height-h),w,h};
    groups.set(id,g);
    drawFrames();
    save();
    selectionChanged?.();
    rename(g);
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
    rows.push(['style',tr('分组外观…','Group style…'),()=>editStyle(ids,g),'settings']);
    if (ids.length) rows.push(['wrap',tr('贴合组内节点','Fit group to nodes'),
      ()=>{ g.w=g.h=0; wrap(g);drawFrames();save();selectionChanged?.(); },'fit']);
    if (ids.length && onTemplate) rows.push(['template',tr('保存可见成员为模板…','Save visible nodes as template…'),
      ()=>onTemplate(ids,label(g),g.style),'save']);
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
    recompute();
    boxes.clear();
    layer.replaceChildren();
    for (const g of groups.values()) {
      const ids=visible(g.ids);
      if (g.x===undefined || (!ids.length && g.ids.length)) continue;
      const fx=effectIds(ids), states=fx.map(nodeState);
      const muted=states.filter(s=>s.muted).length, bypassed=states.filter(s=>s.bypass).length;
      const mixedMute=!!fx.length && muted>0 && muted<fx.length;
      const mixedBypass=!!fx.length && bypassed>0 && bypassed<fx.length;
      const mixed=mixedMute || mixedBypass;
      const hidden=g.ids.length-ids.length;
      const box=document.createElement('div');
      box.className='fx-frame';
      paintStyle(box,g.style);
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
  function clearGuides() {
    if (guideLayer.childNodes.length) guideLayer.replaceChildren();
    guideLayer.hidden=true;
  }
  function showGuides(guides) {
    clearGuides();
    if (!Array.isArray(guides) || !guides.length) return;
    const fragment=document.createDocumentFragment();
    guideLayer.style.setProperty('--guide-width',1.5/boardScale()+'px');
    for (const guide of guides) {
      if (!guide || !['x','y'].includes(guide.axis) || !Number.isFinite(guide.at) ||
          !Number.isFinite(guide.from) || !Number.isFinite(guide.to)) continue;
      const line=document.createElement('i');
      line.className='fx-guide fx-guide-'+guide.axis;
      line.dataset.axis=guide.axis;
      const near=Math.min(guide.from,guide.to), far=Math.max(guide.from,guide.to);
      if (guide.axis==='x') {
        line.style.left=guide.at+'px';
        line.style.top=near+'px';
        line.style.height=(far-near)+'px';
      } else {
        line.style.left=near+'px';
        line.style.top=guide.at+'px';
        line.style.width=(far-near)+'px';
      }
      fragment.append(line);
    }
    if (!fragment.childNodes.length) return;
    guideLayer.append(fragment);
    guideLayer.hidden=false;
  }
  function boardScale() {
    const r=board.getBoundingClientRect();
    return width && r.width ? r.width/width : 1;
  }
  function snapTargets(exclude,channel) {
    const targets=[];
    for (const [id,c] of cards)
      if (!exclude.has(id)) targets.push({x:c.x,y:c.y,w:c.w,h:c.h});
    const br=board.getBoundingClientRect(), scale=boardScale();
    if (!br.width || !scale) return targets;
    for (const el of channels.values()) {
      if (el.dataset.node===channel) continue;
      const r=el.getBoundingClientRect();
      if (!(r.width>0) || !(r.height>0)) continue;
      targets.push({x:(r.left-br.left)/scale,y:(r.top-br.top)/scale,w:r.width/scale,h:r.height/scale});
    }
    return targets;
  }
  function point(e) {
    const r=board.getBoundingClientRect();
    return {x:(e.clientX-r.left)*width/r.width,y:(e.clientY-r.top)*height/r.height};
  }
  function start(e) {
    suppressed=false;
    if (editable && !editable()) return;
    if (board.classList.contains('fx-space')) return;
    if (drag || e.button!==0 || !width || !height || board.classList.contains('patching')) return;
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
      if (nav.mode==='standard' || (ctrl && e.altKey)) {
        kind='box';
        handle=viewport;
        if (!e.shiftKey && !e.altKey) clear();
      } else {
        if (!add || e.altKey) { clear(); return; } // Let the host pan on an unmodified drag.
        kind='box';
        handle=viewport;
        if (!e.shiftKey) clear();
      }
    }
    const ids=selected();
    const movable=ids.filter(k=>!pinned(k));
    if (!g && kind==='move' && (pinned(id) || !movable.length)) { refocus(); return; }
    consume(e);
    refocus();
    handle.setPointerCapture(e.pointerId);
    clearGuides();
    const targets=kind==='move' && nav.guides!==false ? snapTargets(new Set(ids)) : null;
    drag={kind,g,handle,id,add,ids,previous,initial:point(e),pointer:e.pointerId,
      clientX:e.clientX,clientY:e.clientY,
      rect:g?bounds(g):extent(kind==='duplicate'?ids:movable),startW:g?.w,startH:g?.h,
      targets,box:kind==='move'?(g?bounds(g):extent(movable)):null,affected:movable.slice(),
      carry:g && kind==='move'?contents(g):null,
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
        if (overlapBounding([x,y,w,h],rect(c))) hits.push(id);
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
      clearGuides();
      d.g.w=clamp(r.w+dx,172,width-r.x);
      d.g.h=clamp(r.h+dy,72,height-r.y);
      positionFrames();
      selectionChanged?.();
      return;
    }
    const snap=(v,pos)=>e.shiftKey?Math.round((pos+v)/16)*16-pos:v;
    let x=snap(dx,r.x), y=snap(dy,r.y), guides=null;
    if (d.kind==='move' && !e.shiftKey && d.targets && nav.guides!==false && d.box) {
      const snapResult=smartSnap({x:d.box.x+x,y:d.box.y+y,w:d.box.w,h:d.box.h},d.targets,boardScale());
      if (Number.isFinite(snapResult?.dx)) x+=snapResult.dx;
      if (Number.isFinite(snapResult?.dy)) y+=snapResult.dy;
      guides=snapResult?.guides;
    }
    const snappedX=x, snappedY=y;
    x=clamp(x,-r.x,width-r.x-r.w);
    y=clamp(y,-r.y,height-r.y-r.h);
    if (d.kind==='duplicate') {
      clearGuides();
      d.point={x:r.x+x,y:r.y+y};
      marquee.dataset.mode='copy';
      marquee.hidden=false;
      place(marquee,{...r,...d.point});
      return;
    }
    showGuides(guides?.filter(line=>line.axis==='x'?x===snappedX:y===snappedY));
    const frameOnly=d.g && (e.ctrlKey || e.metaKey);
    d.carry?.(x,y,frameOnly);
    if (frameOnly) x=y=0;
    for (const [id,left,upper] of d.positions) {
      const c=cards.get(id);
      c.x=clamp(left+x,0,width-c.w);
      c.y=clamp(upper+y,0,height-c.h);
      place(c.el,{x:c.x,y:c.y});
    }
    if (d.g) positionFrames();
    change(d.affected);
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
    clearGuides();
    marquee.hidden=true;
    delete marquee.dataset.mode;
    suppressed=d.moved || d.add;
    if (d.handle.hasPointerCapture(d.pointer)) d.handle.releasePointerCapture(d.pointer);
    if (cancel) {
      choose(d.previous,false);
      if (d.kind==='resize') { d.g.w=d.startW; d.g.h=d.startH; }
      if (d.moved) d.carry?.(0,0);
      if (d.kind==='move' || d.kind==='duplicate') restorePositions(d);
      positionFrames();
      if (d.kind==='move' && d.moved) change(d.affected);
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
      if (groups.size) {
        drawFrames();
        selectionChanged?.();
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
  window.addEventListener('blur',()=>finish(true),{signal:lifetime.signal});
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
    if (!board.contains(guideLayer)) board.append(guideLayer);
    if (!board.contains(marquee)) board.append(marquee);
    width=board.offsetWidth;
    height=board.offsetHeight;
    if (!width || !height) return;
    const next=new Map();
    for (const el of board.querySelectorAll(cardSelector)) {
      const id=el.dataset.fxKey;
      if (!validId(id) || !el.offsetWidth || !el.offsetHeight) continue;
      const old=points.get(id), current=cards.get(id);
      if (current?.el!==el && styles.has(id)) paintStyle(el,styles.get(id));
      const left=el.offsetLeft,upper=el.offsetTop;
      if (current?.el!==el || current.x!==left || current.y!==upper) defaults.set(el,{x:left,y:upper});
      const pos=old ?? defaults.get(el);
      const x=clamp(pos.x,0,width-el.offsetWidth);
      const y=clamp(pos.y,0,height-el.offsetHeight);
      next.set(id,{el,x,y,w:el.offsetWidth,h:el.offsetHeight,reposition:x!==left || y!==upper});
    }
    cards.clear();
    const movedIds=[];
    for (const [id,c] of next) {
      cards.set(id,c);
      if (!c.reposition) continue;
      movedIds.push(id);
      place(c.el,{x:c.x,y:c.y});
    }
    selection=new Set(visible(selected()));
    drawFrames();
    if (movedIds.length) change(movedIds);
  }
  function placeAt(ids,{x,y}={},offsets) {
    if (!Array.isArray(ids)) ids=ids?[ids]:[];
    const movable=visible(ids).filter(id=>!pinned(id));
    if (!movable.length || !Number.isFinite(x) || !Number.isFinite(y)) return;
    clearGuides();
    const r=extent(movable);
    const relative=new Map(ids.map((id,i)=>[id,offsets?.[i]]));
    const next=movable.map(id=>{
      const c=cards.get(id);
      const p=relative.get(id);
      const left=Number.isFinite(p?.x)?p.x:c.x-r.x;
      const top=Number.isFinite(p?.y)?p.y:c.y-r.y;
      return {id,c,left,top};
    });
    const dx=clamp(x,0,Math.max(0,width-Math.max(...next.map(v=>v.left+v.c.w))));
    const dy=clamp(y,0,Math.max(0,height-Math.max(...next.map(v=>v.top+v.c.h))));
    const changedIds=[];
    for (const {id,c,left,top} of next) {
      const nx=clamp(dx+left,0,width-c.w),ny=clamp(dy+top,0,height-c.h);
      if (nx!==c.x || ny!==c.y) changedIds.push(id);
      c.x=nx;
      c.y=ny;
      place(c.el,{x:nx,y:ny});
      points.delete(id);
      points.set(id,{x:nx,y:ny});
    }
    if (groups.size) drawFrames();
    save();
    if (changedIds.length) change(changedIds);
  }
  function reset() {
    finish(true);
    for (const id of points.keys()) if (!pinned(id)) points.delete(id);
    for (const g of groups.values()) if (visible(g.ids).length) { delete g.x; delete g.y; g.w=g.h=0; }
    save();
    refresh();
  }
  // A later insertion can reuse the cable address of a deleted card. Only
  // an accepted deletion should forget membership, never hiding or filtering.
  function forget(ids) {
    const gone=new Set(ids);
    for (const id of gone) {
      points.delete(id);
      if (styles.delete(id) && cards.has(id)) paintStyle(cards.get(id).el);
      selection.delete(id);
    }
    for (const [id,g] of groups) {
      if (!g.ids.length) continue;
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
    guideLayer.remove();
    marquee.remove();
  }
  function remember(ids) {
    for (const id of visible(ids)) {
      const {x,y}=cards.get(id);
      points.set(id,{x,y});
    }
    save();
  }
  function channelSnap(id) {
    if (!nav.guides) return;
    const targets=snapTargets(new Set(),id);
    return (rect,scale,skip)=>{
      if (skip) { clearGuides();return rect; }
      const {dx,dy,guides}=smartSnap(rect,targets,scale);
      showGuides(guides);
      return {x:rect.x+dx,y:rect.y+dy};
    };
  }
  return {refresh,dispose,selected,group,clear,fit,select,reset,forget,placeAt,remember,busy:()=>!!drag,
    addFrame,channelSnap,clearGuides,editStyle,setStyles,styleOf:id=>styles.get(id),
    canGroup:()=>groups.size<128,
    positions:ids=>ids.map(id=>{const {x,y}=cards.get(id);return {x,y};})};
}
