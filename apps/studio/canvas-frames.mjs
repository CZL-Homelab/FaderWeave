// SPDX-License-Identifier: AGPL-3.0-only
import { cleanStyle, paintStyle, styleEditor } from './canvas-style.mjs';
import { cleanLabel, editLabel } from './canvas-labels.mjs';
import { beginVisual, restoreVisual } from './canvas-journal.mjs';
import { marqueeHits, selectMarquee, toggleItem } from './canvas-marquee.mjs';
import { resolveClickSelection } from '../../third_party/comfyui/selectionIntent.js';
import { createBounds } from '../../third_party/litegraph/navigation.js';
import { getAllNestedItems, orderGroups, recomputeInsideNodes } from '../../third_party/litegraph/groups.js';
import { icon } from '../console/ui.mjs';
import { gapElement, startGuideDrag } from './canvas-guides.mjs';
import { arrangeSelection, defaultWidth, roundedBox, sizeHandles, startSizing, validSizePair, visualBox } from './canvas-sizing.mjs';
import { edgePan, lostPrimaryButton, withinClickDrift } from './canvas-camera.mjs';
import { canvasToolbox } from './canvas-toolbox.mjs';

const clamp=(value,min,max)=>Math.max(min,Math.min(max,value));
const cardSelector='section.fx-card[data-fx-key]';
const control='input,select,textarea,button,a,[contenteditable],[role=slider],[role=textbox],.fx-port,.fx-row,.fx-xy';
const pad=18, top=48;
const rect=({x,y,w,h})=>[x,y,w,h];
const validId=id=>typeof id==='string' && /^[\w.:-]{1,36}\/[\w.:-]{1,36}$/.test(id);
const channelId=id=>typeof id==='string' && /^@[\w.:-]{1,36}$/.test(id);
const validSize=n=>Number.isFinite(n) && n>=0 && n<=100000;
const title=text=>typeof text==='string' ? [...text.normalize('NFC').replace(/[^\p{L}\p{M}\p{N} ._+·()（）&-]/gu,'')
  .trim().replace(/ +/g,' ')].slice(0,36).join('') : '';

// Shift+Arrow moves the whole card selection by one snap step, mirroring
// ComfyUI_frontend f139c90 useCoreCommands.ts
// Comfy.Canvas.MoveSelectedNodes.{Up,Down,Left,Right} (versionAdded 1.22.2),
// which moves selected nodes by the snap-to-grid GridSize. Studio's grid
// step is the existing 16 logical pixels already used when Shift snaps a
// drag (and a resize) in move() below -- no new step is introduced.
// Position-only: the move goes through paint()/record() into the same
// layout history as a drag, changing only layout points. It never touches
// audio, mutes, bypass, routes, permissions or saved scenes. The move
// commits on key release (see the keyup listener); Escape does not cancel
// it, and Ctrl+Z / Ctrl+Y are the reversal path.
export const MOVE_SNAP_STEP=16;
export function selectionMoveDelta(key,step=MOVE_SNAP_STEP) {
  switch (key) {
    case 'ArrowLeft': return {x:-step,y:0};
    case 'ArrowRight': return {x:step,y:0};
    case 'ArrowUp': return {x:0,y:-step};
    case 'ArrowDown': return {x:0,y:step};
    default: return null;
  }
}
// Card ids that may move, in selection order, de-duplicated. Channel rows
// (@...) are not cards and pinned cards stay put, matching a drag's
// movable filter.
export function movableCardIds(ids,isPinned) {
  const seen=new Set(),out=[];
  for (const id of ids ?? []) {
    if (typeof id!=='string' || channelId(id) || seen.has(id) || isPinned?.(id)) continue;
    seen.add(id);out.push(id);
  }
  return out;
}
// Paint-ready [id,box] entries shifted by delta and clamped to the board,
// exactly as a drag clamps each card.
export function selectionMovePlan(entries,delta,bounds) {
  return entries.map(({id,x,y,width,height})=>[id,{
    x:clamp(x+delta.x,0,Math.max(0,bounds.width-width)),
    y:clamp(y+delta.y,0,Math.max(0,bounds.height-height)),width,height}]);
}

// Positions are logical CSS pixels. Keep source names, parameters, bindings and
// transport state out of this local layout, including when the view is filtered.
export function canvasLayout(key) {
  const points=new Map(), groups=new Map(), styles=new Map(), sizes=new Map(), labels=new Map();
  let slot=key && 'fw.canvas.v1.'+key;
  try {
    const raw=slot && localStorage.getItem(slot);
    const data=raw && raw.length<=131072 && JSON.parse(raw);
    if (Array.isArray(data?.points)) for (const row of data.points.slice(-512)) {
      if (!Array.isArray(row)) continue;
      const [id,x,y]=row;
      if (validId(id) && validSize(x) && validSize(y)) points.set(id,{x,y});
    }
    if (Array.isArray(data?.labels)) for (const row of data.labels.slice(-512)) {
      if (!Array.isArray(row) || !(validId(row[0]) || channelId(row[0]))) continue;
      const name=cleanLabel(row[1]);
      if (name) labels.set(row[0],name);
    }
    if (Array.isArray(data?.sizes)) for (const row of data.sizes.slice(-512)) {
      if (Array.isArray(row) && (validId(row[0]) || channelId(row[0])) && validSizePair(row[1])) sizes.set(row[0],row[1]);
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
      if (row.pinned===true) g.pinned=true;
      if (validSize(row.x) && validSize(row.y) && g.w && g.h)
        Object.assign(g,{x:row.x,y:row.y,lower:row.lower===true});
      if (ids.length || g.x!==undefined) groups.set(g.id,g);
    }
  } catch { /* Private browsing or a damaged layout. */ }
  function save() {
    if (!slot) return;
    const rows=[...points].filter(([id])=>validId(id)).slice(-512).map(([id,{x,y}])=>[id,x,y]);
    try { localStorage.setItem(slot,JSON.stringify({points:rows,labels:[...labels].slice(-512),sizes:[...sizes].slice(-512),groups:[...groups.values()],styles:[...styles].slice(-512)})); }
    catch { /* Keep the current canvas usable without persistence. */ }
  }
  function restore(rows) {
    if (rows.changes) {
      restoreVisual(rows);
      save();
      return;
    }
    for (const [id,p,size] of rows) {
      points.set(id,p);
      if (size) sizes.set(id,size);
      else sizes.delete(id);
    }
    save();
  }
  // A camera remount must reuse the same automatic lanes. Adopt edited
  // dimensions as lane constraints only when explicitly arranging again.
  return {points,groups,styles,sizes,labels,laneSizes:new Map(sizes),save,restore,
    retarget(key) {
      const next=key && 'fw.canvas.v1.'+key;
      if (next!==slot) { slot=next; save(); }
    }};
}

function place(el,{x,y,w,h}) {
  el.style.left=x+'px';
  el.style.top=y+'px';
  if (w!==undefined) el.style.width=w+'px';
  if (h!==undefined) el.style.height=h+'px';
}

export function canvasFrames({viewport,board,zh,layout,recordLayout,renderSelection,grow,change,menu,focus,editable,action,selectionChanged,fitBounds,navigation,onTemplate,dialog,channelHandles,channelPositions,visual,reroutes}) {
  const tr=(cn,en)=>zh?cn:en;
  const nav=navigation || {mode:'drag',guides:true};
  const {points,groups,styles,sizes,labels,save}=layout;
  const renameTargets=new WeakMap();
  const startVisual=(maps,ids=[])=>beginVisual(layout,maps,ids);
  const channels=new Map([...board.querySelectorAll('.node[data-node]')].map(el=>['@'+el.dataset.node,el]));
  for (const [id,el] of channels) {
    if (styles.has(id)) paintStyle(el,styles.get(id));
    el.classList.add('channel-sized');
    sizeHandles(el,'node',zh);
    applyLabel(id,el);
  }
  const cards=new Map(), boxes=new Map();
  const defaults=new WeakMap();
  const lifetime=new AbortController();
  const on=(el,type,fn)=>el.addEventListener(type,fn,{capture:true,signal:lifetime.signal});
  const layer=document.createElement('div');
  layer.className='fx-frame-layer';
  const guideLayer=document.createElement('div');
  guideLayer.className='fx-guides';
  guideLayer.style.overflow='clip';
  guideLayer.hidden=true;
  guideLayer.setAttribute('aria-hidden','true');
  const outline=document.createElement('div');
  outline.className='fx-selection-bounds';
  outline.hidden=true;
  sizeHandles(outline,'selection',zh);
  // Selection toolbar integration. Resolve targets here, against the current
  // selection, and use the same edits and journal as shortcuts and menus.
  const toolbox=canvasToolbox({zh,viewport,board,cards,boxes,bounds,editable,control,run:arrange,commands:{
    fit:fitSelection,
    rename:g=>g?rename(g):renameCard(selection.values().next().value),
    style:g=>editStyle([...selection],g),
    group:()=>group(),ungroup:g=>selectedFrame===g?remove(g):removeMixed([]),clear,
    copy:()=>batch('copy',selected()),
    pin:togglePins,
    collapse:()=>batch('collapse',selected()),
    delete:()=>extras.size?removeMixed([]):batch('delete',selected())
  }});
  const marquee=document.createElement('div');
  marquee.className='fx-marquee';
  marquee.hidden=true;
  const pan=edgePan(viewport,e=>{ if (drag?.pointer===e.pointerId) move(e); });
  let selectedFrame, selection=new Set(), width=0, height=0, drag, blankPress, pending, suppressed=false;
  const visible=ids=>ids.filter(id=>cards.has(id));
  const effectIds=ids=>visible(ids).filter(id=>!channelId(id) && cards.get(id).el.dataset.kind!=='note');
  const pinned=id=>cards.get(id)?.el.dataset.pinned==='true';
  const nodeState=id=>{
    const data=cards.get(id).el.dataset;
    return {muted:data.muted==='true',bypass:data.bypass==='true'};
  };
  let extras=new Set();
  const selected=()=>[...selection].filter(id=>!channelId(id));
  // A header selects one frame. Its projected cards are for Studio controls,
  // not independent selections when Shift adds another item.
  const snapshot=()=>selectedFrame?[selectedFrame]:[...selection,...extras];
  const label=g=>g.name || tr('分组 ','Group ')+g.id;
  const pinLabel=g=>g.pinned?tr('取消固定此分组','Unpin this group'):tr('固定此分组','Pin this group');
  const refocus=()=>viewport.focus({preventScroll:true});

  function applyLabel(id,el) {
    const heading=el.querySelector(channelId(id)?'.node-copy strong':'.fx-title strong');
    if (!heading) return;
    if (!renameTargets.has(heading)) renameTargets.set(heading,heading.textContent);
    if (!heading.isContentEditable) heading.textContent=labels.get(id) || renameTargets.get(heading);
  }
  function renameCard(id) {
    const el=cards.get(id)?.el;
    const heading=el?.querySelector(channelId(id)?'.node-copy strong':'.fx-title strong');
    if (!heading || !editable()) return;
    editLabel({el:heading,value:labels.get(id) ?? heading.textContent,zh,signal:lifetime.signal,commit:value=>{
      if (!el.isConnected || !editable()) return;
      const end=startVisual([labels],[id]);
      if (value && value!==renameTargets.get(heading)) labels.set(id,value);
      else labels.delete(id);
      applyLabel(id,el);
      save();
      end(recordLayout);
    }});
  }
  function channelSize(id,w,h) {
    const override=sizes.get('@'+id);
    return override?[Math.max(210,override[0]),Math.max(Math.min(86,h),override[1])]:[w,h];
  }
  function write(c,positionOnly=false) {
    if (c.handle) c.handle.update(c.x,c.y,c.w,c.h);
    else place(c.el,positionOnly?{x:c.x,y:c.y}:c);
  }
  function selectedCards(ids=[...selection]) {
    return visible(ids).map(id=>[id,cards.get(id)]);
  }
  function positionSelection() {
    if (viewport.ownerDocument.hidden || outline.hidden && !toolbox.active) return;
    const r=selection.size?extent(selection):null, b=board.getBoundingClientRect();
    const scale=boardScale(b);
    if (!outline.hidden) {
      const gap=10/scale;
      place(outline,{x:r.x-gap,y:r.y-gap,w:r.w+gap*2,h:r.h+gap*2});
      outline.style.setProperty('--grip',Math.min(14/scale,16)+'px');
      outline.style.setProperty('--hair',1/scale+'px');
    }
    if (toolbox.active) toolbox.position(r,b,scale);
  }
  function syncSelection() {
    outline.hidden=!!selectedFrame || selection.size<2 || drag?.kind==='box';
    const plan=outline.hidden?null:arrangeSelection(selectedCards());
    if (plan) outline.classList.toggle('locked',!plan.resizable);
    if (drag || !(selection.size || extras.size || selectedFrame) || !editable()) toolbox.update(null);
    else {
      const ids=selected();
      toolbox.update({selection,extras,selectedFrame,can:plan?.can,copyCount:ids.length,
        canGroup:selection.size>1 && groups.size<128 && ids.length<=512 && !matchingGroup(ids)});
    }
    positionSelection();
  }
  function geometry(entries) {
    return entries.map(([id,{x,y,w,h}])=>[id,{x,y},sizes.get(id),w,h]);
  }
  function expand(w,h) {
    if (w<=width && h<=height) return;
    width=Math.max(width,Math.ceil(w));
    height=Math.max(height,Math.ceil(h));
    grow(width,height);
  }
  function paint(entries) {
    const changed=[];
    for (const [id,box] of entries) {
      const c=cards.get(id);
      const r=roundedBox(c,box);
      if (r.x===c.x && r.y===c.y && r.w===c.w && r.h===c.h) continue;
      Object.assign(c,r);
      write(c);
      changed.push(id);
    }
    if (changed.length) {
      const r=extent(changed);
      expand(r.x+r.w,r.y+r.h);
      change(changed);
      positionSelection();
    }
  }
  function record(before) {
    const changed=before.filter(([id,p,,w,h])=>{
      const c=cards.get(id);
      return c && (c.w!==w || c.h!==h || c.x!==p.x || c.y!==p.y);
    });
    if (!changed.length) return;
    for (const [id] of changed) {
      const {x,y,w,h,el,minH,normalH,normalW}=cards.get(id);
      points.delete(id);
      points.set(id,{x,y});
      if (el.dataset.collapsed!=='true') {
        sizes.delete(id);
        if (w!==(normalW ?? defaultWidth) || h!==(normalH ?? minH)) sizes.set(id,[w,h]);
      }
    }
    const after=geometry(selectedCards(changed.map(([id])=>id)));
    recordLayout?.(layout,changed,after);
    drawFrames();
    save();
    selectionChanged?.();
  }
  function arrange(action,ids=[...selection]) {
    if (drag || !editable()) return;
    const entries=selectedCards(ids);
    const moves=arrangeSelection(entries).run(action);
    if (!moves.length) return;
    const before=geometry(entries);
    paint(moves);
    record(before);
    refocus();
  }
  function sizeStart(e,handle,g,id) {
    if (g?.pinned) return consume(e);
    const entries=selectedCards(id?[id]:[...selection]);
    if (!g && !arrangeSelection(entries).resizable) return;
    const ids=entries.map(([k])=>k);
    const area=g?bounds(g):extent(ids);
    const multi=handle.classList.contains('selection-handle');
    const previous=snapshot(),previousFrame=selectedFrame;
    if (id && !selection.has(id)) select(id);
    consume(e);
    refocus();
    // Keep both native clicks on the same node corner so dblclick reaches it.
    const capture=id?handle:viewport;
    capture.setPointerCapture(e.pointerId);
    const targets=multi || !nav.guides?null:snapTargets(new Set(g?[]:ids)).map(t=>visualBox(t,t.channel?0:34));
    if (targets) for (const group of boxes.keys()) {
      if (group!==g) targets.push(visualBox(bounds(group),36));
    }
    handle.classList.add('active');
    const dir=handle.dataset.resize;
    drag={kind:'size',g,end:g?startVisual([groups]):null,grip:handle,entries,ids,previous,previousFrame,rect:area,initial:point(e),before:geometry(entries),
      pointer:e.pointerId,handle:capture,clientX:e.clientX,clientY:e.clientY,
      resize:startSizing({entries,area,group:g,dir,targets,scale:boardScale,show:showGuides})};
    if (multi) {
      // The outline has a fixed screen gap. Include the actual grab offset
      // from each moving edge so a zoom keeps off-centre grabs in place too.
      const {x,y,w,h}=area;
      drag.grab={x:drag.initial.x-(dir.includes('W')?x:x+w),
        y:drag.initial.y-(dir.includes('N')?y:y+h)};
    }
    toolbox.update(null);
  }
  function sizeMove(d,dx,dy,grid) {
    const next=d.resize(dx,dy,grid);
    if (d.g) {
      const b=next[0];
      Object.assign(d.g,{x:b.x,y:b.y,w:Math.min(b.width,width-b.x),h:Math.min(b.height,height-b.y)});
      positionFrames();
      selectionChanged?.();
    } else {
      paint(d.ids.map((id,i)=>[id,next[i]]));
    }
  }
  function sizeFinish(d,cancel) {
    d.grip.classList.remove('active');
    if (cancel) {
      if (d.g) { Object.assign(d.g,d.rect);positionFrames(); }
      else paint(d.before.map(([id,{x,y},,w,h])=>[id,{x,y,width:w,height:h}]));
      restoreSelection(d);
    } else if (d.moved) {
      if (d.g) { drawFrames();save();d.end(recordLayout);selectionChanged?.(); }
      else record(d.before);
    }
    syncSelection();
  }
  function highlight() {
    syncSelection();
    for (const [id,{el}] of cards) el.classList.toggle('fx-selected',selection.has(id));
    for (const [group,box] of boxes) {
      const ids=visible(group.ids);
      const explicit=selectedFrame===group || extras.has(group);
      box.classList.toggle('fx-frame-active',explicit || ids.length>0 && ids.every(id=>selection.has(id)));
      box.classList.toggle('canvas-selected',explicit);
    }
  }
  // The toolbar and marquee count one item. Keep its per-cable SVG
  // handles highlighted together, whichever one received the press.
  const handles=el=>el?.matches?.('.fx-knot') && reroutes.handles?.(el) || [el];
  const canonical=el=>handles(el)[0] ?? el;
  function choose(ids,notify=true,frame) {
    selectedFrame=frame;
    selection=new Set(visible(ids));
    const next=new Set(ids.filter(v=>typeof v!=='string' && (boxes.has(v) || v?.isConnected)).map(canonical));
    // Mark only wires whose reroutes changed. Avoid a descendant query
    // in style matching for every wire on every pointer move.
    const changed=new Set();
    const mark=(el,on)=>{
      if (!el.classList) return;
      el.classList.toggle('canvas-selected',on);
      el.classList.toggle('fx-selected',on);
      if (el.matches('.fx-knot')) changed.add(el.closest('.wire'));
    };
    for (const el of extras) if (!next.has(el)) for (const hit of handles(el)) mark(hit,false);
    for (const el of next) if (!extras.has(el)) for (const hit of handles(el)) mark(hit,true);
    for (const wire of changed) wire?.classList.toggle('knot-selected',!!wire.querySelector('.fx-knot.canvas-selected'));
    extras=next;
    highlight();
    if (notify && selected().length) focus(selected().at(-1));
    selectionChanged?.();
  }
  function restoreSelection({previous,previousFrame}) {
    if (previousFrame) choose(visible(previousFrame.ids),false,previousFrame);
    else choose(previous,false);
  }
  // Layout history outlives this DOM mount. Frame IDs are integers, distinct
  // from card/channel strings. Never turn a restored header into a selection
  // of deletable processors or keep an old frame object in the journal.
  function select(ids) {
    const items=Array.isArray(ids)?ids:[ids];
    if (items.length===1 && Number.isInteger(items[0])) {
      const frame=groups.get(items[0]);
      if (boxes.has(frame)) return choose(visible(frame.ids),true,frame);
    }
    choose(items.map(id=>Number.isInteger(id)?groups.get(id):id));
  }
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
  // Period and the selection toolbar share LiteGraph's positionable items.
  // Links alone have no position. Explicit Locate below keeps its scale.
  function* positionable(onlySelected) {
    if (onlySelected && boxes.has(selectedFrame)) {
      yield {boundingRect:rect(bounds(selectedFrame))};
      return;
    }
    for (const id of onlySelected?selection:cards.keys()) yield {boundingRect:rect(cards.get(id))};
    if (onlySelected && !extras.size) return;
    for (const g of boxes.keys()) if (!onlySelected || extras.has(g))
      yield {boundingRect:rect(bounds(g))};
    for (const {el,pos:[x,y]} of reroutes()) if (el?.isConnected && (!onlySelected || extras.has(el))) {
      const r=Number(el.getAttribute('r'));
      yield {boundingRect:[x-r,y-r,2*r,2*r]};
    }
  }
  function fitSelection() {
    const target=createBounds(positionable(true)) ?? createBounds(positionable(false));
    if (target) fitBounds(target);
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
  function wrap(g,target=g) {
    if (!visible(g.ids).length) return;
    const c=extent(g.ids);
    // Near the top edge put the title below the cards, keeping their controls reachable.
    const lower=c.y<top && c.y+c.h+top<=height;
    const x=Math.max(0,c.x-pad), y=Math.max(0,c.y-(lower?pad:top));
    const w=clamp(Math.max(c.x+c.w+pad-x,g.w),0,width-x);
    const h=clamp(Math.max(c.y+c.h+(lower?top:pad)-y,g.h),0,height-y);
    Object.assign(target,{x,y,w,h,lower});
  }
  function bounds(g) {
    const w=Math.min(width,g.w),h=Math.min(height,g.h);
    return {x:clamp(g.x,0,width-w),y:clamp(g.y,0,height-h),w,h,lower:g.lower};
  }
  // Migrate legacy ID lists once. Afterwards the frame is independent of its
  // contents. Read membership at geometry boundaries, never per pointer move.
  function recompute() {
    if (!groups.size) return [];
    const nodes=[...cards].filter(([id])=>!channelId(id)).map(([id,c])=>({id,boundingRect:rect(c)}));
    const frames=[];
    for (const g of groups.values()) {
      if (g.x===undefined) wrap(g);
      if (g.x===undefined) continue;
      const unavailable=g.ids.filter(id=>!cards.has(id));
      const boundingRect=rect(bounds(g));
      const inside=recomputeInsideNodes(boundingRect,nodes,[],[]);
      g.ids=[...unavailable,...Array.from(inside,n=>n.id)];
      if (inside.size || !unavailable.length) frames.push({group:g,boundingRect});
    }
    return orderGroups(frames);
  }
  // Freeze all positions for the gesture. This also catches cards just
  // dropped in a frame, fully enclosed frames, channels and cable bends.
  function contents(g) {
    const children=[...boxes.keys()].map(group=>({group,pinned:group.pinned,boundingRect:rect(bounds(group))}));
    const knots=reroutes();
    const nodes=new Map();
    for (const [id,c] of cards) nodes.set(id,{id,pinned:pinned(id),boundingRect:rect(c)});
    // A standalone channel drag can happen between two frame gestures.
    for (const handle of channelHandles()) {
      const c=cards.get(handle.id);
      if (!c) continue;
      const [x,y,w,h]=handle.boundingRect;
      Object.assign(c,{handle,x,y,w,h});
      nodes.get(handle.id).boundingRect=handle.boundingRect;
    }
    const primary=new Set(),covered=new Set();
    if (!selectedFrame) for (const id of selection) if (!pinned(id)) primary.add(nodes.get(id));
    for (const k of knots) if (extras.has(k.el)) primary.add(k);
    // Strict enclosure means the same pass finds every level. Only explicit
    // frames need a child list, even in a stack of 128 nested frames.
    for (const child of children) {
      if (child.pinned || child.group!==g && !extras.has(child.group)) continue;
      primary.add(child);
      if (covered.has(child)) continue;
      child.children=recomputeInsideNodes(child.boundingRect,nodes.values(),knots,children);
      for (const item of child.children) if (item.group) covered.add(item);
    }
    const moved=getAllNestedItems(primary);
    const objects=[],ids=[],direct=new Set();
    for (const item of moved) {
      if (item.group || item.pos) objects.push(item);
      else {
        ids.push(item.id);
        if (primary.has(item)) direct.add(item.id);
      }
    }
    function move(dx,dy,only=false) {
      const updates=new Map();
      for (const item of objects) {
        const x=only && !primary.has(item)?0:dx,y=only && !primary.has(item)?0:dy;
        if (item.group) {
          item.group.x=clamp(item.boundingRect[0]+x,0,width-item.boundingRect[2]);
          item.group.y=clamp(item.boundingRect[1]+y,0,height-item.boundingRect[3]);
        } else item.move(x,y,updates);
      }
      reroutes.flush?.(updates);
    }
    const selectionIds=selectedFrame?[selectedFrame.id]:[...selection,...children.filter(item=>extras.has(item.group)).map(item=>item.group.id)];
    return {move,moved:objects,primary,ids,direct,selectionIds};
  }
  function positionFrames() {
    for (const [g,box] of boxes) {
      const r=bounds(g);
      box.classList.toggle('fx-frame-lower',r.lower);
      place(box,r);
    }
  }
  function removeMixed(ids) {
    if (!editable()) return;
    const links=[],frames=[],knots=[];
    for (const v of extras) {
      if (boxes.has(v)) frames.push(v.id);
      if (!v.isConnected) continue;
      if (v.matches('.fx-arc')) {
        const {scope,from,to,port}=v.dataset;
        links.push({scope,from,to,port:Number(port)});
      }
    }
    for (const k of reroutes()) if (extras.has(k.el)) knots.push(...(k.members ?? [{key:k.key,index:k.index}]));
    // Native devices and send switches have explicit controls. Marquee
    // deletion can remove inserts, their wires, bends and visual frames.
    if (links.length || ids.length) return action('delete',ids,{links,frames,knots});
    const end=startVisual([groups,visual.bends]);
    // Retire selection on every arc before removing or reusing its handles.
    clear();
    removeExtras({frames,knots});
    end(recordLayout);
  }
  function removeExtras({frames=[],knots=[]}) {
    if (!frames.length && !knots.length) return;
    for (const id of frames) groups.delete(id);
    for (const key of new Set(knots.map(k=>k.key))) {
      const pts=visual.bends.get(key);
      if (!pts) continue;
      const cut=new Set(knots.filter(k=>k.key===key).map(k=>k.index));
      const rest=pts.filter((_,i)=>!cut.has(i));
      if (rest.length) visual.bends.set(key,rest);
      else visual.bends.delete(key);
    }
    drawFrames();
    save();
    change();
    selectionChanged?.();
  }
  function remove(g) {
    const end=startVisual([groups],[g.id]);
    groups.delete(g.id);
    end(recordLayout);
    if (selectedFrame===g) clear();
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
      const end=startVisual([g?groups:styles],ids);
      if (g) {
        g.style=update(g.style);
        drawFrames();
        save();
      } else setStyles(ids,ids.map(id=>update(styles.get(id))));
      end(recordLayout);
      selectionChanged?.();
    });
  }
  function matchingGroup(ids) {
    return [...groups.values()].find(g=>g.ids.length===ids.length && g.ids.every(id=>selection.has(id)));
  }
  function group(name,style) {
    const ids=selected();
    if (!selection.size || ids.length>512) return;
    const end=startVisual([groups],ids);
    if (typeof name!=='string' && matchingGroup(ids)) { refocus(); return; }
    if (groups.size>=128) return;
    remember(ids);
    let id=1;
    while (groups.has(id)) ++id;
    const preset=typeof name==='string';
    const created={id,ids,name:preset?title(name):'',style:cleanStyle(style),w:0,h:0};
    groups.set(id,created);
    if (selection.size!==ids.length) wrap({...created,ids:[...selection]},created);
    drawFrames();
    if (!preset) end(recordLayout);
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
    const end=startVisual([groups]);
    groups.set(id,g);
    drawFrames();
    end(recordLayout);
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
        const end=startVisual([groups]);
        g.name=title(input.value);
        end(recordLayout);
        el.textContent=el.title=label(g);
        el.parentElement.setAttribute('aria-label',el.title);
        save();
      }
      input.remove();
      el.hidden=false;
    }
    input.onblur=()=>finish(true);
    input.onkeydown=e=>{
      if (e.isComposing || e.keyCode===229 || !['Escape','Enter'].includes(e.key)) return;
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
  function showPin(g,box,head,pin) {
    const hadGrips=box.dataset.pinned==='false';
    box.dataset.pinned=String(!!g.pinned);
    head.title=g.pinned?tr('分组已固定 · 双击改名 · 右键更多','Group pinned · Double-click to rename · Right-click for more'):
      tr('拖动整组 · 双击改名 · 右键更多','Drag group · Double-click to rename · Right-click for more');
    if (pin) {
      pin.title=pinLabel(g)+' · P';
      pin.setAttribute('aria-label',pinLabel(g));
      pin.setAttribute('aria-pressed',box.dataset.pinned);
    }
    if (g.pinned && hadGrips) for (const grip of box.querySelectorAll('.group-handle')) grip.remove();
    if (!g.pinned && !hadGrips) sizeHandles(box,'group',zh);
  }
  // Comfy.Canvas.ToggleSelected.Pin flips each explicit item. A header's
  // projected processors are only a target for group audio controls.
  function togglePins(frame,keepFocus=false) {
    if (drag || lifetime.signal.aborted || !editable() || board.matches('.patching,.fx-wiring')) return;
    const targets=frame?[frame]:[...extras].filter(item=>boxes.has(item));
    if (!targets.length) return batch('pin',selected());
    if (frame && !boxes.has(frame)) return;
    const ids=frame?[]:selected();
    const keys=targets.map(g=>g.id);
    if (!frame) keys.push(...selection);
    const end=startVisual(ids.length?[groups,points,visual.flags]:[groups],keys);
    for (const g of targets) {
      if (g.pinned) delete g.pinned;
      else Object.assign(g,bounds(g),{pinned:true});
    }
    for (const id of ids) visual.toggle([id],'pin');
    if (ids.length) remember(ids);
    else save();
    end(recordLayout);
    if (ids.length) return renderSelection(keys);
    // Pinning a frame alone changes no geometry. Keep the header and
    // keyboard focus alive without rebuilding membership or sibling frames.
    for (const g of targets) {
      const box=boxes.get(g);
      showPin(g,box,box.querySelector('.fx-frame-head'),box.querySelector('[data-frame-pin]'));
    }
    if (frame) choose(visible(frame.ids),true,frame);
    else syncSelection();
    if (!keepFocus) refocus();
  }
  function commands(e,g) {
    e.preventDefault();
    e.stopPropagation();
    const ids=visible(g.ids);
    choose(ids,true,g);
    const rows=[
      editable() && ['pin',pinLabel(g)+' · P',()=>togglePins(g),'pin'],
      ['rename',tr('重命名分组','Rename group'),()=>rename(g),'settings'],
      ['fit',tr('定位分组','Center group'),()=>fit(ids),'fit']
    ];
    rows.push(['style',tr('分组外观…','Group style…'),()=>editStyle(ids,g),'settings']);
    if (ids.length && !g.pinned) rows.push(['wrap',tr('贴合组内节点','Fit group to nodes'),
      ()=>{
        if (g.pinned) return;
        const end=startVisual([groups]);
        g.w=g.h=0;
        wrap(g);drawFrames();save();end(recordLayout);selectionChanged?.();
      },'fit']);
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
    const ordered=recompute();
    boxes.clear();
    layer.replaceChildren();
    for (const {group:g} of ordered) {
      const ids=visible(g.ids);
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
      const name=document.createElement('span'), count=document.createElement('small');
      name.className='fx-frame-name';
      name.textContent=name.title=label(g);
      head.setAttribute('aria-label',name.title);
      count.textContent=String(fx.length)+(hidden?' +'+hidden+tr('隐',' hidden'):'');
      count.title=tr('可见效果 ','Visible effects ')+fx.length+(hidden?tr(' · 隐藏成员 ',' · hidden members ')+hidden:'');
      head.append(name,count);
      if (mixed) {
        const badge=document.createElement('small');
        badge.className='fx-frame-mixed';
        badge.textContent=tr('混合','Mixed');
        badge.title=tr('可见效果状态不一致','Visible effects have mixed states');
        head.append(badge);
        head.setAttribute('aria-description',count.title+' · '+badge.title);
      } else head.setAttribute('aria-description',count.title);
      function tool(cmd,glyph,hint) {
        const button=document.createElement('button');
        button.type='button';
        button.dataset.frameAction=cmd;
        if (hint) {
          button.title=hint;
          button.setAttribute('aria-label',hint);
        }
        button.innerHTML=icon(glyph,15);
        button.onclick=e=>{
          e.stopPropagation();
          if (cmd==='menu') return commands(e,g);
          if (cmd==='pin') return togglePins(g,e.detail===0);
          choose(ids);
          refocus();
          batch(cmd,ids);
        };
        head.append(button);
        return button;
      }
      // Hand mode uses an inert board. A refresh while panning must not
      // discard the controls needed when Select takes over again.
      const canEdit=editable() || viewport.dataset.tool==='hand';
      const pin=canEdit && tool('pin','pin');
      if (pin) {
        pin.dataset.framePin='';
        pin.setAttribute('aria-keyshortcuts','P');
      }
      if (canEdit && fx.length) {
        const bypass=tool('toggle-bypass','pulse',tr('旁路或还原先前状态','Bypass or restore previous states'));
        bypass.dataset.mixed=String(mixedBypass);
        bypass.setAttribute('aria-pressed',String(!!fx.length && bypassed===fx.length));
        const mute=tool('toggle-mute','mute',tr('静音或还原先前状态','Mute or restore previous states'));
        mute.dataset.mixed=String(mixedMute);
        mute.setAttribute('aria-pressed',String(!!fx.length && muted===fx.length));
      }
      tool('menu','settings',tr('分组菜单','Group menu'));
      box.append(head);
      showPin(g,box,head,pin);
      boxes.set(g,box);
      layer.append(box);
    }
    if (selectedFrame) {
      if (boxes.has(selectedFrame)) selection=new Set(visible(selectedFrame.ids));
      else selectedFrame=undefined;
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
    const scale=boardScale();
    guideLayer.style.setProperty('--guide-width',1.5/scale+'px');
    for (const guide of guides) {
      if (guide?.kind==='gap') {
        fragment.append(gapElement(guide,scale));
        continue;
      }
      if (guide?.kind==='size') {
        const line=document.createElement('i');
        line.className='fx-guide measure';
        const n=guide.to-guide.from;
        place(line,guide.axis==='x'?{x:guide.from,y:guide.cross,w:n,h:2}:{x:guide.cross,y:guide.from,w:2,h:n});
        fragment.append(line);
        continue;
      }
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
  function boardScale(r=board.getBoundingClientRect()) {
    return width && r.width ? r.width/width : 1;
  }
  function snapTargets(exclude) {
    const targets=[];
    for (const [id,c] of cards)
      if (!channelId(id) && !exclude.has(id)) targets.push({x:c.x,y:c.y,w:c.w,h:c.h});
    const br=board.getBoundingClientRect(), scale=boardScale();
    if (!br.width || !scale) return targets;
    for (const el of channels.values()) {
      if (exclude.has('@'+el.dataset.node)) continue;
      const r=el.getBoundingClientRect();
      if (!(r.width>0) || !(r.height>0)) continue;
      targets.push({channel:true,x:(r.left-br.left)/scale,y:(r.top-br.top)/scale,w:r.width/scale,h:r.height/scale});
    }
    return targets;
  }
  function point(e) {
    const r=board.getBoundingClientRect();
    return {x:(e.clientX-r.left)*width/r.width,y:(e.clientY-r.top)*height/r.height,scale:boardScale(r)};
  }
  function start(e) {
    suppressed=false;
    // In drag navigation ComfyUI handles Ctrl/Cmd marquee before its
    // read-only check. In Hand the inert board can only target the viewport.
    if (editable && !editable() && !(viewport.dataset.tool==='hand' && e.target===viewport &&
        nav.mode==='drag' && (e.ctrlKey || e.metaKey) && !e.altKey && !e.shiftKey)) return;
    if (board.classList.contains('fx-space')) return;
    if (drag || blankPress || e.button!==0 || !width || !height || board.classList.contains('patching')) return;
    const target=e.target;
    const channel=target.closest('.node[data-node]');
    if (target.closest(control) && !target.closest('.node-id') && !target.closest('.node-handle')) return;
    if (target.closest('[contenteditable],.assign,.patch-jack,.fx-tap')) return;
    const g=frameOf(target);
    const id=channel?'@'+channel.dataset.node:target.closest(cardSelector)?.dataset.fxKey;
    const grip=target.closest('.fx-size-handle');
    if (grip) return sizeStart(e,grip,g,id);
    const ctrl=e.ctrlKey || e.metaKey;
    const add=ctrl || e.shiftKey;
    const previous=snapshot(),previousFrame=selectedFrame;
    const knot=target.closest('.fx-knot'),wire=target.closest('.wire');
    if ((knot || wire) && ctrl) {
      consume(e);
      choose(toggleItem(previous,canonical(knot || wire),e),false);
      suppressed=true;
      refocus();
      return;
    }
    if (channel && !add && !(selection.has(id) && previous.length>1)) {
      clear();
      return;
    }
    let kind='move', handle, clickSelection;
    if (g) {
      handle=target.closest('.fx-frame-head');
      if (!handle) return;
      // Ctrl can still drag just the frame. A pinned frame cannot start
      // that drag, so its modified click can resolve immediately like Shift.
      if (add && (!ctrl || (g.pinned && previous.length))) {
        consume(e);
        choose(toggleItem(previous,g,e),false);
        refocus();
        return;
      }
      if (!extras.has(g)) choose(visible(g.ids),!ctrl,g);
      if (g.pinned) { consume(e); refocus(); return; }
    } else if (!channel && cards.has(id) && nav.mode==='drag' && ctrl && !e.altKey && !e.shiftKey) {
      // ComfyUI f139c90 _setupNodeSelectionDrag defers the click to
      // pointerup. Keep the original selection (including a frame) for Esc.
      kind='box';
      handle=viewport;
      clickSelection=toggleItem(previous,id,e);
    } else if (cards.has(id)) {
      if (selectedFrame) choose([id]);
      if (add && (selection.has(id) || channel)) {
        // Only a click applies the press-time toggle. A movable FX card keeps
        // its selection for drag. LiteGraph reserves Ctrl/Cmd for a marquee
        // in Drag navigation, so leave that gesture alone here.
        clickSelection=toggleItem(previous,id,e);
        if (channel || previousFrame || pinned(id) || cards.get(id).el.dataset.kind==='note' ||
            e.altKey || (ctrl && nav.mode!=='standard')) {
          consume(e);
          choose(clickSelection);
          refocus();
          suppressed=true;
          return;
        }
      }
      if (!selection.has(id)) choose(add?toggleItem(previous,id,e):[id]);
      handle=target.closest('.fx-title') || cards.get(id).el;
      if (!channel && e.altKey && !ctrl && !e.shiftKey) kind='duplicate';
    } else {
      if (target.closest('.node,.wire,[data-node],.fx-card')) return;
      if (ctrl && e.shiftKey) return;
      if (nav.mode!=='standard' && !ctrl && (!e.shiftKey || e.altKey)) {
        // Observe only. The host captures in bubble and stays busy until
        // lostpointercapture, even for a click with no movement.
        if (previous.length) blankPress={pointer:e.pointerId,clientX:e.clientX,clientY:e.clientY};
        return;
      }
      // Like _setupNodeSelectionDrag, keep the initial selection until a
      // rectangle forms or the release modifiers resolve an empty click.
      kind='box';
      handle=viewport;
    }
    const ids=kind==='box' ? [] : kind==='duplicate' ? selected() : [...selection];
    const compound=kind==='move' && (g || extras.size);
    const carry=compound?contents(g):null;
    const movable=carry?.ids ?? ids.filter(k=>!pinned(k));
    if (!g && kind==='move' && (pinned(id) || !movable.length)) { refocus(); return; }
    consume(e);
    refocus();
    handle.setPointerCapture(e.pointerId);
    clearGuides();
    toolbox.update(null);
    // Use the same frozen union for edge clamping even with guides disabled.
    const guides=kind==='move' && (carry || nav.guides!==false) ? startGuideDrag(cards,boxes.keys(),bounds,movable,carry) : null;
    drag={kind,g,handle,id,add,ids,previous,previousFrame,clickSelection,initial:point(e),pointer:e.pointerId,
      end:compound?startVisual([groups,points,channelPositions,visual.bends],carry.selectionIds):null,
      candidates:kind==='box'?marqueeHits(cards,boxes,bounds,reroutes):null,
      clientX:e.clientX,clientY:e.clientY,
      rect:g?bounds(g):extent(kind==='duplicate'?ids:movable),
      before:kind==='move' && !compound?geometry(selectedCards(movable)):null,
      guides,carry,affected:movable.slice(),
      positions:movable.map(k=>[k,cards.get(k).x,cards.get(k).y])};
  }
  function move(e) {
    const d=drag;
    if (!d.moved) {
      if (withinClickDrift(d,e)) return;
      d.moved=true;
      if (d.handle.matches('.fx-title,.fx-card')) {
        d.cursor=d.handle.style.cursor || '';
        d.handle.style.cursor='grabbing';
      }
    }
    const p=point(e);
    if (d.grab && p.scale!==d.initial.scale) {
      const change=1-d.initial.scale/p.scale;
      p.x+=d.grab.x*change;
      p.y+=d.grab.y*change;
    }
    const dx=Math.round(p.x-d.initial.x),dy=Math.round(p.y-d.initial.y);
    const explicitOnly=!!(d.carry && (e.ctrlKey || e.metaKey));
    const scene=d.guides?.(explicitOnly);
    const r=scene?.rect ?? d.rect;
    if (d.kind==='box') {
      const x=Math.min(p.x,d.initial.x),y=Math.min(p.y,d.initial.y);
      const w=Math.abs(p.x-d.initial.x),h=Math.abs(p.y-d.initial.y);
      marquee.hidden=false;
      place(marquee,{x,y,w,h});
      d.boxRect=[x,y,w,h];
      d.mods={shiftKey:e.shiftKey,altKey:e.altKey};
      const result=selectMarquee(d.candidates,d.boxRect,d.previous,d.mods);
      marquee.dataset.mode=result.mode;
      choose(result.ids,false);
      return;
    }
    if (d.kind==='size') return sizeMove(d,dx,dy,e.shiftKey?MOVE_SNAP_STEP:0);
    const snap=(v,pos)=>e.shiftKey?Math.round((pos+v)/MOVE_SNAP_STEP)*MOVE_SNAP_STEP-pos:v;
    let x=snap(dx,r.x), y=snap(dy,r.y), guides=null;
    if (scene && nav.guides!==false) {
      const result=scene.snap({...r,x:r.x+x,y:r.y+y},boardScale(),e.shiftKey,
        {x:r.x+(p.x-d.initial.x),y:r.y+(p.y-d.initial.y)});
      x+=result.dx;
      y+=result.dy;
      guides=result.guides;
    }
    const snappedX=x, snappedY=y;
    x=clamp(x,-r.x,width-r.x-r.w);
    y=clamp(y,-r.y,height-r.y-r.h);
    // The hardware transform and DOM offsets use integer logical pixels.
    // Give reroutes and frames the identical delta at fractional zoom.
    x=Math.round(x);
    y=Math.round(y);
    if (d.kind==='duplicate') {
      clearGuides();
      d.point={x:r.x+x,y:r.y+y};
      marquee.dataset.mode='copy';
      marquee.hidden=false;
      place(marquee,{...r,...d.point});
      return;
    }
    if (scene && (x!==Math.round(snappedX) || y!==Math.round(snappedY))) {
      scene.reset();
      guides=null;
    }
    showGuides(guides);
    for (const [id,left,upper] of d.positions) {
      const c=cards.get(id);
      const move=!explicitOnly || d.carry.direct.has(id);
      c.x=move?clamp(left+x,0,width-c.w):left;
      c.y=move?clamp(upper+y,0,height-c.h):upper;
      write(c,true);
    }
    // A cable can have both its anchor card and its reroutes in this drag.
    // Read the final card position when painting the shared geometry.
    d.carry?.move(x,y,explicitOnly);
    if (d.carry) positionFrames();
    if (!outline.hidden) positionSelection();
    change(d.affected);
  }
  function restorePositions(d) {
    for (const [id,x,y] of d.positions || []) {
      const c=cards.get(id);
      if (!c) continue;
      c.x=x;
      c.y=y;
      write(c,true);
    }
  }
  function finish(cancel=false,release) {
    if (blankPress) {
      const down=blankPress;
      blankPress=null;
      if (cancel || down.moved || release.button!==0 || !withinClickDrift(down,release) ||
          resolveClickSelection({hasItem:false,modifiers:release})!=='clear') return;
      // Pointer capture also delivers releases just outside the viewport.
      const r=viewport.getBoundingClientRect();
      if (release.clientX>=r.left && release.clientX<r.right && release.clientY>=r.top && release.clientY<r.bottom) clear();
      return;
    }
    const d=drag;
    if (!d) return;
    drag=null;
    if (d.cursor!==undefined) d.handle.style.cursor=d.cursor;
    pan.stop();
    cancelAnimationFrame(pending);
    clearGuides();
    marquee.hidden=true;
    delete marquee.dataset.mode;
    suppressed=d.moved || d.add;
    if (d.handle.hasPointerCapture(d.pointer)) d.handle.releasePointerCapture(d.pointer);
    if (d.kind==='size') return sizeFinish(d,cancel);
    if (cancel) {
      restoreSelection(d);
      if (d.kind==='move' || d.kind==='duplicate') restorePositions(d);
      if (d.moved) d.carry?.move(0,0);
      positionFrames();
      if (d.kind==='move' && d.moved) change(d.affected);
    } else if (d.kind==='box') {
      if (d.boxRect) choose(selectMarquee(d.candidates,d.boxRect,d.previous,d.mods,board).ids);
      else if (d.id) {
        // A move past the click threshold can return before the first paint.
        if (d.clickSelection && release.button===0)
          choose(release.ctrlKey || release.metaKey || release.shiftKey ? d.clickSelection : [d.id]);
      } else if (resolveClickSelection({hasItem:false,modifiers:release})==='clear') clear();
    } else if (d.kind==='duplicate') {
      restorePositions(d);
      positionFrames();
      if (d.moved && d.point && editable()) action('duplicate',d.ids,{point:d.point});
    } else if (d.moved && d.before) {
      record(d.before);
    } else if (d.moved) {
      if (d.kind==='move') for (const [id,left,upper] of d.positions) {
        const {x,y}=cards.get(id);
        if (channelId(id) || x===left && y===upper) continue;
        points.delete(id);
        points.set(id,{x,y});
      }
      if (groups.size) {
        drawFrames();
        selectionChanged?.();
      }
      save();
      d.end?.(recordLayout);
    } else if (d.clickSelection && release.button===0) {
      return choose(d.clickSelection);
    } else if (d.g && d.add && d.previous.length && (release.ctrlKey || release.metaKey)) {
      choose(toggleItem(d.previous,d.g,release),false);
    } else if (d.id && !d.add && selection.size>1) select(d.id);
    syncSelection();
  }
  // Shift+Arrow card move. Card selections only: a frame header
  // (selectedFrame) or extra wire/knot extras move through the compound
  // drag path, never here, so a frame box cannot desync from its cards.
  // Pinned cards are filtered by movableCardIds; if none move, this is a
  // no-op with no history entry. Selection and DOM focus are left
  // untouched: paint()/record() rewrite only card positions and layout
  // history.
  function moveSelection(delta) {
    if (!delta || drag || blankPress || selectedFrame || extras.size || !editable() || !width || !height) return false;
    const entries=selectedCards(movableCardIds(selected(),pinned));
    if (!entries.length) return false;
    const before=geometry(entries);
    paint(selectionMovePlan(entries.map(([id,c])=>({id,x:c.x,y:c.y,width:c.w,height:c.h})),delta,{width,height}));
    record(before);
    return true;
  }
  function selectionMoveIntent(e) {
    if (!e || e.defaultPrevented || e.isComposing || e.keyCode===229 ||
        e.ctrlKey || e.metaKey || e.altKey || !e.shiftKey || drag || blankPress ||
        viewport.dataset.tool==='hand' || board.classList.contains('patching')) return null;
    if (e.target?.closest?.(control)) return null;
    return selectionMoveDelta(e.key);
  }
  function hasMovableSelection() {
    return !selectedFrame && !extras.size && editable() &&
      movableCardIds(selected(),pinned).length>0;
  }
  function shortcut(e) {
    if (e.defaultPrevented || e.isComposing || e.keyCode===229 || board.classList.contains('patching')) return;
    // Suppress viewport scrolling while a Shift+Arrow move is held; the
    // move itself commits on keyup. No movable card: leave the key alone.
    if (selectionMoveIntent(e) && hasMovableSelection()) return consume(e);
    const code=e.key.toLowerCase(), mod=e.ctrlKey || e.metaKey;
    if (e.repeat && (code==='enter' || code===' ') && e.target.matches('[data-frame-pin]')) return consume(e);
    if (!drag && !mod && !e.altKey && code==='f2' && e.target.matches('.node-id')) {
      const node=e.target.closest('.node');
      if (node) { consume(e); renameCard('@'+node.dataset.node); return; }
    }
    if (e.target.closest(control)) return;
    const g=frameOf(e.target) || selectedFrame;
    if (code==='escape' && (drag || selection.size || selectedFrame || extras.size)) {
      consume(e);
      if (drag || blankPress) finish(true); else clear();
      return;
    }
    if (viewport.dataset.tool==='hand') return;
    if (e.altKey || drag || blankPress) return;
    if (!mod && !e.shiftKey && code==='p' && (g || [...extras].some(item=>boxes.has(item)))) {
      consume(e);
      if (!e.repeat) togglePins(g);
      return;
    }
    if (g && ((!mod && !e.shiftKey && ['delete','backspace'].includes(code)) || (mod && e.shiftKey && code==='g'))) {
      consume(e);
      if (!e.repeat) remove(g);
      return;
    }
    if (!g && !cards.size && !extras.size && !(mod && code==='v')) return;
    if (g && (code==='enter' || code==='f2')) { consume(e); rename(g); return; }
    const ids=selected();
    if (!mod && code==='f2' && selection.size===1) {
      consume(e);renameCard([...selection][0]);return;
    }
    let command;
    if (mod && !e.shiftKey) {
      if (code==='a') { consume(e); choose([...cards.keys()].filter(id=>!channelId(id))); return; }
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
    if (!command || (!ids.length && command!=='paste' && !(command==='group' && selection.size) && !(command==='delete' && extras.size))) return;
    consume(e);
    if (e.repeat) return;
    if (command==='group') return group();
    if (command==='ungroup') {
      const current=[...boxes.keys()].find(item=>visible(item.ids).every(id=>selection.has(id)) && visible(item.ids).length===ids.length);
      if (current) remove(current);
      return;
    }
    if (command==='delete' && extras.size) return removeMixed(ids);
    batch(command,ids);
  }
  function missingRelease(e) {
    // Flush only an unpainted held move. Hover cannot start or extend a drag.
    if (drag.last && pending!==undefined) move(drag.last);
    // Duplicating processors requires an explicit drop.
    if (drag.kind==='duplicate' && drag.moved) return finish(true);
    const {ctrlKey,metaKey,shiftKey}=e;
    finish(false,{button:0,ctrlKey,metaKey,shiftKey});
  }
  on(viewport,'scroll',positionSelection);
  on(viewport,'keydown',shortcut);
  // Commit a Shift+Arrow selection move on key release, one history entry
  // per press. Escape does not cancel it; Ctrl+Z undoes it.
  on(viewport,'keyup',e=>{
    const delta=selectionMoveIntent(e);
    if (delta) { consume(e); moveSelection(delta); }
  });
  on(viewport,'pointerdown',start);
  on(viewport,'pointermove',e=>{
    if (e.pointerId===blankPress?.pointer) {
      if (lostPrimaryButton(e)) return finish(true);
      blankPress.moved ||= !withinClickDrift(blankPress,e);
      return;
    }
    if (e.pointerId!==drag?.pointer) return;
    consume(e);
    if (lostPrimaryButton(e)) return missingRelease(e);
    // A pointer can cross the threshold and return before the next paint.
    if (drag.clickSelection && !withinClickDrift(drag,e)) drag.clickSelection=null;
    cancelAnimationFrame(pending);
    drag.last=e;
    pending=requestAnimationFrame(()=>{
      pending=undefined;
      move(e);
      if (drag?.moved && ['move','duplicate'].includes(drag.kind)) pan.update(e);
    });
  });
  on(viewport,'pointerup',e=>{
    if (e.pointerId===blankPress?.pointer) return finish(false,e);
    if (e.pointerId!==drag?.pointer) return;
    consume(e);
    if (e.button>0) return missingRelease(e);
    move(e);
    finish(false,e);
  });
  for (const type of ['pointercancel','lostpointercapture']) on(viewport,type,e=>{
    if (e.pointerId===drag?.pointer || e.pointerId===blankPress?.pointer) finish(true);
    else if (type==='lostpointercapture' && extras.has(e.target)) positionSelection();
  });
  window.addEventListener('blur',()=>finish(true),{signal:lifetime.signal});
  on(viewport,'click',e=>{
    if (e.target.closest('.node-handle') || suppressed && e.detail) consume(e);
    suppressed=false;
  });
  on(viewport,'contextmenu',e=>{
    const g=frameOf(e.target);
    if (g && !e.target.closest('input')) { consume(e); commands(e,g); }
  });
  on(viewport,'dblclick',e=>{
    if (e.target.closest('.node-handle')) {
      consume(e);
      const channel=e.target.closest('[data-node]');
      return arrange('reset',[channel?'@'+channel.dataset.node:e.target.closest(cardSelector).dataset.fxKey]);
    }
    const g=frameOf(e.target);
    if (g && !e.target.closest(control)) { consume(e); rename(g); }
  });
  on(viewport,'focusin',e=>{
    const g=frameOf(e.target);
    if (g && e.target.matches('.fx-frame-head')) choose(visible(g.ids),true,g);
    const id=e.target.dataset.fxKey;
    if (cards.has(id) && (!selection.has(id) || selectedFrame)) select(id);
  });

  function refresh(rows) {
    if (lifetime.signal.aborted || drag) return;
    if (!board.contains(layer)) board.prepend(layer);
    if (!board.contains(guideLayer)) board.append(guideLayer);
    if (!board.contains(marquee)) board.append(marquee);
    if (!board.contains(outline)) board.append(outline);
    width=board.offsetWidth;
    height=board.offsetHeight;
    if (!width || !height) return;
    const next=new Map();
    for (const handle of channelHandles()) {
      const {id,el,width:normalW,height:normalH}=handle;
      const [x,y,w,h]=handle.boundingRect;
      const pos=rows?.find(r=>r[0]===id)?.[1];
      const [cw,ch]=channelSize(id.slice(1),normalW,normalH);
      const c={el,handle,x:pos?.x ?? x,y:pos?.y ?? y,w:cw,h:ch,normalW,normalH,minH:Math.min(86,normalH),minW:210};
      next.set(id,c);
      expand(c.x+cw,c.y+ch);
      if (pos || cw!==w || ch!==h) write(c);
    }
    const elements=board.querySelectorAll(cardSelector);
    const resized=new Set();
    let right=width,bottom=height;
    // Keep a pinned frame in place when Arrange or a remount shrinks the lanes.
    for (const g of groups.values()) if (g.pinned && g.x!==undefined) {
      right=Math.max(right,g.x+g.w);
      bottom=Math.max(bottom,g.y+g.h);
    }
    for (const el of elements) {
      const id=el.dataset.fxKey;
      const size=sizes.get(id),pos=points.get(id) ?? layout.origins?.get(id);
      if (el.dataset.collapsed==='true') {
        if (pos && !el.hidden) {
          right=Math.max(right,pos.x+el.offsetWidth);
          bottom=Math.max(bottom,pos.y+el.offsetHeight);
        }
        continue;
      }
      const w=size?.[0] ?? defaultWidth;
      const h=Math.max(size?.[1] || 0,parseInt(el.style.getPropertyValue('--fx-base-height'),10));
      if (el.style.height!==h+'px' || (el.style.width || defaultWidth+'px')!==w+'px') {
        el.style.width=w+'px';
        el.style.height=h+'px';
        resized.add(id);
      }
      if (pos && !el.hidden) {
        right=Math.max(right,pos.x+w);
        bottom=Math.max(bottom,pos.y+h);
      }
    }
    expand(right,bottom);
    for (const el of elements) {
      const id=el.dataset.fxKey;
      if (!validId(id) || !el.offsetWidth || !el.offsetHeight) continue;
      const old=points.get(id), current=cards.get(id);
      if (current?.el!==el) applyLabel(id,el);
      if (current?.el!==el && styles.has(id)) paintStyle(el,styles.get(id));
      const left=el.offsetLeft,upper=el.offsetTop;
      if (current?.el!==el || current.x!==left || current.y!==upper) defaults.set(el,{x:left,y:upper});
      const pos=old ?? defaults.get(el);
      const x=clamp(pos.x,0,width-el.offsetWidth);
      const y=clamp(pos.y,0,height-el.offsetHeight);
      const minH=parseInt(el.style.getPropertyValue('--fx-base-height'),10);
      next.set(id,{el,x,y,minH,w:el.offsetWidth,h:el.offsetHeight,reposition:resized.has(id) || x!==left || y!==upper});
    }
    cards.clear();
    const movedIds=[];
    for (const [id,c] of next) {
      cards.set(id,c);
      if (!c.reposition) continue;
      movedIds.push(id);
      place(c.el,{x:c.x,y:c.y});
    }
    selection=new Set(visible([...selection]));
    drawFrames();
    if (movedIds.length) change(movedIds);
  }
  function copyLayout(keys) {
    const ids=[...new Set(keys.map(id=>id.split('/')[0]))].flatMap(scope=>keys.filter(id=>id.startsWith(scope+'/')));
    if (!ids.length || ids.some(id=>!cards.has(id))) return;
    const {x,y}=extent(ids);
    return {sizes:ids.map(id=>sizes.get(id)),styles:ids.map(id=>styles.get(id)),labels:ids.map(id=>labels.get(id)),offsets:ids.map(id=>({x:cards.get(id).x-x,y:cards.get(id).y-y}))};
  }
  function setLabels(ids,values) {
    ids.forEach((id,i)=>{
      const value=cleanLabel(values[i]);
      if (value) labels.set(id,value);
      else labels.delete(id);
      const el=cards.get(id)?.el;
      if (el) applyLabel(id,el);
    });
    save();
  }
  function setSizes(ids,values) {
    let changed=false;
    ids.forEach((id,i)=>{
      if (!validSizePair(values[i])) return;
      sizes.set(id,values[i].slice());
      changed=true;
    });
    if (changed) refresh();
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
    expand(Math.max(...next.map(v=>v.left+v.c.w)),Math.max(...next.map(v=>v.top+v.c.h)));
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
    layout.laneSizes=new Map(sizes);
    for (const id of points.keys()) if (!pinned(id)) points.delete(id);
    for (const g of groups.values()) if (!g.pinned && visible(g.ids).length) { delete g.x; delete g.y; g.w=g.h=0; }
    save();
    refresh();
  }
  // A later insertion can reuse the cable address of a deleted card. Only
  // an accepted deletion should forget membership, never hiding or filtering.
  function forget(ids) {
    const gone=new Set(ids);
    let resized=false;
    for (const id of gone) {
      points.delete(id);
      layout.laneSizes.delete(id);
      labels.delete(id);
      if (sizes.delete(id) && cards.has(id)) resized=true;
      if (styles.delete(id) && cards.has(id)) paintStyle(cards.get(id).el);
      selection.delete(id);
    }
    for (const [id,g] of groups) {
      if (!g.ids.length) continue;
      g.ids=g.ids.filter(k=>!gone.has(k));
      if (!g.ids.length) groups.delete(id);
    }
    if (resized) refresh();
    else drawFrames();
    save();
  }
  function dispose() {
    lifetime.abort();
    finish(true);
    clear();
    layer.remove();
    guideLayer.remove();
    marquee.remove();
    outline.remove();
    toolbox.dispose();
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
    const scene=startGuideDrag(cards,boxes.keys(),bounds,['@'+id])();
    if (!scene) return;
    return (rect,scale,skip)=>{
      const {dx,dy,guides}=scene.snap(rect,scale,skip || !nav.guides);
      showGuides(guides);
      return {x:rect.x+dx,y:rect.y+dy};
    };
  }
  return {refresh,dispose,syncSelection,sizing:()=>drag?.kind==='size',
    reproject() {
      if ((drag?.kind==='size' || drag?.guides) && drag.last) move(drag.last);
      positionSelection();
    },
    channelSize,renameCard,setLabels,removeExtras,selected,allSelected:()=>[...selection],arrange,copyLayout,setSizes,sizeOf:id=>sizes.get(id),group,clear,fit,fitSelection,select,reset,forget,placeAt,remember,busy:()=>!!drag,
    addFrame,channelSnap,clearGuides,editStyle,setStyles,styleOf:id=>styles.get(id),
    canGroup:()=>groups.size<128,
    positions:ids=>ids.map(id=>{const {x,y}=cards.get(id);return {x,y};})};
}
