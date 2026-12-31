// SPDX-License-Identifier: AGPL-3.0-only

import { icon } from '../console/ui.mjs';

// Interaction references reviewed 2026-12-31, ComfyUI_frontend contributors
// f139c90ddbb00255dc312dc386aeea0af560311e (GPL-3.0-only)
// src/components/graph/{SelectionToolbox,selectionToolbox/{AlignButton,ToolboxButton}}.vue
// src/composables/{canvas/useSelectionToolboxPosition,graph/useFrameNodes}.ts
// src/renderer/core/canvas/smartGuides/useAlignSelection.ts
// Original DOM controls. No upstream source copied.
const GROUPS = [
  {
    label: ['水平对齐', 'Horizontal alignment'],
    items: [
      { action: 'left', label: ['左对齐', 'Align Left'], icon: 'left' },
      { action: 'center', label: ['水平居中对齐', 'Align Horizontal Centers'], icon: 'center' },
      { action: 'right', label: ['右对齐', 'Align Right'], icon: 'right' }
    ]
  },
  {
    label: ['垂直对齐', 'Vertical alignment'],
    items: [
      { action: 'top', label: ['顶部对齐', 'Align Top'], icon: 'top' },
      { action: 'middle', label: ['垂直居中对齐', 'Align Vertical Centers'], icon: 'middle' },
      { action: 'bottom', label: ['底部对齐', 'Align Bottom'], icon: 'bottom' }
    ]
  },
  {
    label: ['均匀分布', 'Distribute'],
    items: [
      { action: 'distributeX', label: ['水平分布', 'Distribute Horizontally'], icon: 'distributeX' },
      { action: 'distributeY', label: ['垂直分布', 'Distribute Vertically'], icon: 'distributeY' }
    ]
  },
  {
    label: ['统一尺寸', 'Match size'],
    items: [
      { action: 'matchWidth', label: ['匹配宽度', 'Match Width'], icon: 'matchWidth' },
      { action: 'matchHeight', label: ['匹配高度', 'Match Height'], icon: 'matchHeight' }
    ]
  }
];

const ICONS = {
  more: '<path stroke-width="3" d="M5 12h.1M12 12h.1M19 12h.1"/>',
  rename: '<path d="m4 16 12-12 4 4L8 20H4zm9-9 4 4M13 20h7"/>',
  copy: '<rect x="8" y="8" width="12" height="12" rx="2"/><path d="M15 5V4H4v11h1"/>',
  group: '<path d="M3 6h18M3 18h18M6 3v18M18 3v18"/><rect x="10" y="10" width="4" height="4" rx=".5"/>',
  ungroup: '<path d="M3 6h6M3 18h6M6 3v6M6 15v6M15 6h6M15 18h6M18 3v6M18 15v6"/>',
  collapse: '<path d="m7 4 5 5 5-5M7 20l5-5 5 5"/>',
  expand: '<path d="m7 9 5-5 5 5M7 15l5 5 5-5"/>',
  align: '<path d="M4 4v16"/><rect x="8" y="6" width="10" height="4" rx="1"/><rect x="8" y="14" width="7" height="4" rx="1"/>',
  left: '<path d="M4 4v16"/><rect x="8" y="6" width="10" height="4" rx="1"/><rect x="8" y="14" width="7" height="4" rx="1"/>',
  center: '<path d="M12 3v18"/><rect x="5" y="5" width="14" height="4" rx="1"/><rect x="8" y="15" width="8" height="4" rx="1"/>',
  right: '<path d="M20 3v18"/><rect x="6" y="6" width="10" height="4" rx="1"/><rect x="9" y="14" width="7" height="4" rx="1"/>',
  top: '<path d="M3 4h18"/><rect x="5" y="8" width="4" height="10" rx="1"/><rect x="15" y="8" width="4" height="7" rx="1"/>',
  middle: '<path d="M3 12h18"/><rect x="6" y="5" width="4" height="14" rx="1"/><rect x="14" y="8" width="4" height="8" rx="1"/>',
  bottom: '<path d="M3 20h18"/><rect x="5" y="6" width="4" height="10" rx="1"/><rect x="15" y="9" width="4" height="7" rx="1"/>',
  distributeX: '<path d="M3 5v14M21 5v14"/><rect x="6" y="8" width="3" height="8" rx="1"/><rect x="10.5" y="8" width="3" height="8" rx="1"/><rect x="15" y="8" width="3" height="8" rx="1"/>',
  distributeY: '<path d="M5 3h14M5 21h14"/><rect x="8" y="6" width="8" height="3" rx="1"/><rect x="8" y="10.5" width="8" height="3" rx="1"/><rect x="8" y="15" width="8" height="3" rx="1"/>',
  matchWidth: '<path d="M12 3v18" stroke-dasharray="2 3"/><path d="M8 9 4 12l4 3M16 9l4 3-4 3"/><path d="M4 12h5M15 12h5"/>',
  matchHeight: '<path d="M3 12h18" stroke-dasharray="2 3"/><path d="M9 8 12 4l3 4M9 16l3 4 3-4"/><path d="M12 4v5M12 15v5"/>',
  chevron: '<path d="m6 9 6 6 6-6"/>'
};

const glyph = (key, size = 16) =>
  `<svg aria-hidden="true" focusable="false" width="${size}" height="${size}" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="1.8" stroke-linecap="round" stroke-linejoin="round">${ICONS[key] || ''}</svg>`;

const clamp=(x,min,max)=>Math.max(min,Math.min(max,x));
const overlaps=(a,b)=>a.left<b.right && a.right>b.left && a.top<b.bottom && a.bottom>b.top;
const pad=(r,n)=>({left:r.left-n,top:r.top-n,right:r.right+n,bottom:r.bottom+n});
const union=(a,b)=>a?{left:Math.min(a.left,b.left),right:Math.max(a.right,b.right),
  top:Math.min(a.top,b.top),bottom:Math.max(a.bottom,b.bottom)}:b;

// Screen pixels, inside the viewport's client area (excluding scrollbars).
// Try the four sides before docking in a free corner on a crowded canvas.
export function toolbarPosition(area,anchor,w,h,avoid=[]) {
  if (!anchor || !overlaps(area,anchor) || w>area.right-area.left || h>area.bottom-area.top) return;
  const {left,top}=area,right=area.right-w,bottom=area.bottom-h;
  const x=clamp((anchor.left+anchor.right-w)/2,left,right);
  const y=clamp((anchor.top+anchor.bottom-h)/2,top,bottom);
  const candidates=[
    [x,anchor.top-h],[x,anchor.bottom],[anchor.left-w,y],[anchor.right,y],
    [left,top],[right,top],[left,bottom],[right,bottom],
    [x,top],[x,bottom],[left,y],[right,y]
  ];
  for (const [l,t] of candidates) {
    if (l<left || l>right || t<top || t>bottom) continue;
    const box={left:l,top:t,right:l+w,bottom:t+h};
    if (!avoid.some(r=>overlaps(box,r))) return box;
  }
}

let sequence=0;
const focus=el=>el.focus({preventScroll:true});
const enabled=b=>!b.hidden && !b.disabled;
const sameMembers=(a,b)=>a===b || a.size===b.size && [...a].every(item=>b.has(item));

export function canvasToolbox({zh,viewport,board,cards,boxes,bounds,editable,control,run,commands}) {
  const tr=(cn,en)=>zh?cn:en;
  const doc=viewport.ownerDocument,host=viewport.parentElement;
  const map=host.querySelector('.canvas-map');
  const hint=!viewport.hasAttribute('aria-description') &&
    tr('选中后按 Alt+F10 打开选区工具栏','With a selection, press Alt+F10 for the selection toolbar.');
  if (hint) viewport.setAttribute('aria-description',hint);
  const lifetime=new AbortController();
  const make=(tag,cls,parent,role)=>{
    const node=doc.createElement(tag);
    node.className=cls;
    if (role) node.setAttribute('role',role);
    parent.append(node);
    return node;
  };
  const el=make('div','fx-toolbox',host);
  el.hidden=true;
  const row=make('div','fx-toolbox-row',el,'toolbar');
  row.setAttribute('aria-keyshortcuts','Alt+F10');
  row.setAttribute('aria-description',tr('方向键切换工具，Esc 返回画布','Use arrow keys to move between tools. Esc returns to the canvas.'));
  const count=make('span','fx-toolbox-count',row);
  count.setAttribute('aria-hidden','true');
  const panel=make('div','fx-toolbox-panel',el,'dialog');
  panel.hidden=true;
  panel.id='fx-toolbox-'+(++sequence);
  const body=make('div','fx-toolbox-panel-body',panel);
  const actions=new Map(),options=[];
  let context,frame,session,crowded=false;
  const available=()=>context && !el.hidden && !doc.hidden && editable() &&
    !board.matches('.patching,.fx-wiring') && !lifetime.signal.aborted;

  function button(parent,cls) {
    const b=make('button',cls,parent);
    b.type='button';
    b.tabIndex=-1;
    return b;
  }
  function label(b,title,face) {
    if (b.title===title) return;
    b.title=title;
    b.setAttribute('aria-label',title);
    b.innerHTML=face;
  }
  // If the whole row would cover controls, leave a single entry point.
  // The row still has its natural dimensions when visibility is hidden.
  const reveal=button(el,'fx-toolbox-reveal');
  reveal.hidden=true;
  reveal.tabIndex=0;
  reveal.setAttribute('aria-keyshortcuts','Alt+F10');
  row.id=panel.id+'-row';
  reveal.setAttribute('aria-controls',row.id);
  label(reveal,tr('选区工具栏','Selection toolbar')+' · Alt+F10',glyph('more'));
  function compact(on) {
    if (row.classList.contains('compact')===on) return;
    row.classList.toggle('compact',on);
    if (!on && doc.activeElement===reveal) focus(tools.find(b=>b.tabIndex===0));
    reveal.hidden=!on;
  }
  function enter() {
    if (!available()) return;
    compact(false);
    if (!row.contains(doc.activeElement)) focus(tools.find(b=>b.tabIndex===0));
  }
  reveal.onclick=enter;
  function tool(key,cn,en,face) {
    const b=button(row,'fx-toolbox-option');
    b.dataset.selectionAction=key;
    if (face) label(b,tr(cn,en),face);
    actions.set(key,b);
    b.onclick=()=>{
      if (!available() || !reveal.hidden || !enabled(b)) return;
      close();
      // The command can open an editor or replace this entire mount.
      focus(viewport);
      commands[key](frame);
    };
    return b;
  }
  tool('fit','缩放到所选节点','Fit selected nodes',icon('fit',17));
  const rename=tool('rename');
  const style=tool('style');
  const menu=tool('align','对齐与尺寸','Align and size',glyph('align',17)+glyph('chevron',11));
  menu.classList.add('fx-toolbox-menu');
  menu.dataset.alignMenu='';
  menu.setAttribute('aria-expanded','false');
  menu.setAttribute('aria-haspopup','dialog');
  menu.setAttribute('aria-controls',panel.id);
  panel.setAttribute('aria-label',menu.title);
  tool('group','为所选节点分组','Group selected nodes',glyph('group'));
  tool('ungroup','解散分组并保留节点','Ungroup and keep nodes',glyph('ungroup'));
  tool('copy','复制所选效果和便签','Copy selected effects and notes',glyph('copy'));
  const pin=tool('pin');
  const collapse=tool('collapse');
  const remove=tool('delete');
  tool('clear','清除选择','Clear selection',icon('close',16));

  for (const group of GROUPS) {
    const box=make('div','fx-toolbox-group',body,'group');
    box.setAttribute('aria-label',tr(...group.label));
    for (const item of group.items) {
      const b=button(box,'fx-toolbox-option');
      b.dataset.arrange=item.action;
      label(b,tr(...item.label),glyph(item.icon,17));
      b.onclick=()=>{
        if (!session || !available() || !context.can?.(item.action)) return;
        close();
        focus(viewport);
        run(item.action);
      };
      options.push(b);
    }
  }
  const tools=[...actions.values()];
  function rove(buttons,target) {
    for (const b of buttons) b.tabIndex=b===target?0:-1;
  }
  function close() {
    if (!session) return;
    session.abort();
    session=null;
    panel.hidden=true;
    menu.setAttribute('aria-expanded','false');
  }
  function hide() {
    const focused=el.contains(doc.activeElement);
    close();
    if (el.hidden) return;
    if (focused) focus(viewport);
    el.hidden=true;
  }
  function open(last=false) {
    if (session || !available() || !reveal.hidden || !enabled(menu)) return;
    session=new AbortController();
    const outside=e=>{
      if (panel.contains(e.target) || menu.contains(e.target)) return;
      if (e.type==='pointerdown' && tools.includes(e.target) && enabled(e.target)) focus(e.target);
      close();
    };
    const opt={signal:session.signal,capture:true};
    doc.addEventListener('pointerdown',outside,opt);
    doc.addEventListener('focusin',outside,opt);
    // Capturing blur here would also close on focus moving into the panel.
    doc.defaultView.addEventListener('blur',close,{signal:session.signal});
    menu.setAttribute('aria-expanded','true');
    panel.hidden=false;
    positionPanel();
    focus(options.filter(enabled).at(last?-1:0));
  }
  menu.onclick=()=>session?close():open();

  el.addEventListener('focusout',e=>{
    if (crowded && !el.contains(e.relatedTarget)) compact(true);
  },{signal:lifetime.signal});
  el.addEventListener('focusin',e=>{
    const inside=panel.contains(e.target);
    const list=inside?options:tools;
    if (!list.includes(e.target)) return;
    rove(list,e.target);
    const scroller=inside?body:row;
    if (scroller.scrollHeight>scroller.clientHeight || scroller.scrollWidth>scroller.clientWidth)
      e.target.scrollIntoView({block:'nearest',inline:'nearest',behavior:'instant'});
  },{signal:lifetime.signal});
  viewport.addEventListener('keydown',e=>{
    if (e.key!=='F10' || !e.altKey || e.shiftKey || e.ctrlKey || e.metaKey || e.repeat ||
        e.defaultPrevented || e.isComposing || e.keyCode===229 || e.target.closest(control) || !available()) return;
    e.preventDefault();
    e.stopPropagation();
    enter();
  },{signal:lifetime.signal});
  el.addEventListener('keydown',e=>{
    if (e.defaultPrevented || e.isComposing || e.keyCode===229 || e.key==='F8') return;
    if (e.key==='Tab' && session) {
      focus(menu);
      close();
      return; // Native Tab leaves the whole toolbar in either direction.
    }
    if ((e.ctrlKey || e.metaKey) && !e.altKey && ['z','y'].includes(e.key.toLowerCase())) {
      close();
      focus(viewport);
      return; // Let Studio's existing graph undo/redo handler run.
    }
    if (e.ctrlKey || e.metaKey || e.altKey || e.shiftKey) return;
    const inside=panel.contains(e.target);
    if (e.key==='Escape') {
      if (session) { focus(menu);close(); }
      else focus(viewport);
    } else if (e.target===reveal) {
      return;
    } else if (e.target===menu && ['ArrowDown','ArrowUp'].includes(e.key)) {
      open(e.key==='ArrowUp');
    } else if (['ArrowLeft','ArrowRight','ArrowUp','ArrowDown','Home','End'].includes(e.key)) {
      const list=(inside?options:tools).filter(enabled);
      const step=e.key==='ArrowLeft' || e.key==='ArrowUp'?-1:1;
      const index=e.key==='Home'?0:e.key==='End'?list.length-1:
        (list.indexOf(e.target)+step+list.length)%list.length;
      focus(list[index]);
    } else if (!e.repeat || (e.key!=='Enter' && e.key!==' ')) return;
    e.preventDefault();
    e.stopPropagation();
  },{signal:lifetime.signal});

  function update(next) {
    if (!next) {
      context=frame=null;
      hide();
      return;
    }
    const {selection,extras,selectedFrame,copyCount,can,canGroup}=next;
    const n=selection.size;
    const onlyExtra=!n && extras.size===1 && extras.values().next().value;
    const group=selectedFrame || (boxes.has(onlyExtra)?onlyExtra:null);
    const active=doc.activeElement;
    // Resize refreshes the set object even when no member has changed.
    const changed=!context || frame!==group || !sameMembers(context.selection,selection) ||
      !sameMembers(context.extras,extras) || context.copyCount!==copyCount;
    if (changed) close();
    context=next;
    frame=group;
    const total=frame?1:n+extras.size;
    count.textContent=String(total);
    count.title=tr('已选 '+total+' 项','Selected items · '+total)+' · Alt+F10';
    row.setAttribute('aria-label',tr('选区工具栏','Selection toolbar')+' · '+count.title);
    const cardsOnly=!!n && n===copyCount && !frame && !extras.size;
    const withGroups=!!extras.size && n===copyCount && [...extras].every(item=>boxes.has(item));
    const allExtra=selector=>!n && !!extras.size && [...extras].every(v=>
      v.isConnected && v.matches(selector) && v.getClientRects().length);
    const links=allExtra('.fx-arc'),knots=allExtra('.fx-knot');
    const visible={
      fit:n && !frame,rename:frame || total===1 && n,style:n || frame,
      align:can,group:canGroup && !frame,ungroup:frame,
      copy:copyCount && !frame,pin:frame || withGroups || cardsOnly,collapse:cardsOnly,
      delete:cardsOnly || links || knots,clear:true
    };
    for (const [key,b] of actions) b.hidden=!visible[key];
    label(rename,frame?tr('重命名分组','Rename group'):tr('重命名节点','Rename node'),glyph('rename'));
    label(style,frame?tr('分组外观','Group style'):tr('节点外观','Node style'),icon('palette',17));
    label(remove,links?tr('删除所选效果连线','Delete selected FX links'):
      knots?tr('移除所选转接点','Remove selected reroutes'):tr('删除所选效果和便签','Delete selected effects and notes'),icon('trash',16));
    if (frame) {
      label(pin,frame.pinned?tr('取消固定分组','Unpin group'):tr('固定分组','Pin group'),icon('pin',16));
      pin.setAttribute('aria-pressed',String(!!frame.pinned));
    } else if (withGroups) {
      const flags=[...extras,...selection].map(item=>boxes.has(item)?!!item.pinned:cards.get(item).el.dataset.pinned==='true');
      label(pin,tr('切换所选项的固定状态','Toggle pins on selected items'),icon('pin',16));
      pin.setAttribute('aria-pressed',flags.every(Boolean)?'true':flags.some(Boolean)?'mixed':'false');
    } else if (cardsOnly) {
      const all=field=>[...selection].every(id=>cards.get(id).el.dataset[field]==='true');
      const pinned=all('pinned'),collapsed=all('collapsed');
      label(pin,pinned?tr('取消固定','Unpin positions'):tr('固定位置','Pin positions'),icon('pin',16));
      pin.removeAttribute('aria-pressed');
      label(collapse,collapsed?tr('展开节点','Expand nodes'):tr('折叠节点','Collapse nodes'),glyph(collapsed?'expand':'collapse'));
    }
    for (const b of options) b.disabled=!can?.(b.dataset.arrange);
    menu.disabled=!options.some(enabled);
    if (menu.disabled) close();
    const tab=(!changed && tools.find(b=>enabled(b) && b.tabIndex===0)) ||
      tools.find(b=>enabled(b) && b!==remove);
    rove(tools,tab);
    if (el.contains(active) && active!==reveal && (changed || !enabled(active) || panel.contains(active) && !session)) {
      focus(session?options.find(enabled):tab);
    }
  }

  function area() {
    const {left,top}=viewport.getBoundingClientRect();
    return pad({left,top,right:left+viewport.clientWidth,bottom:top+viewport.clientHeight},-4);
  }
  function positionPanel() {
    const a=area(),root=el.getBoundingClientRect(),trigger=menu.getBoundingClientRect();
    const above=root.top-a.top-6,below=a.bottom-root.bottom-6;
    panel.style.maxWidth=a.right-a.left+'px';
    const upward=above>=body.scrollHeight+14 || above>below;
    const room=Math.min(a.bottom-a.top,Math.max(44,upward?above:below));
    body.style.maxHeight=room-14+'px';
    const y=upward?root.top-6-panel.offsetHeight:root.bottom+6;
    panel.style.top=clamp(y,a.top,a.bottom-panel.offsetHeight)-root.top+'px';
    const x=(trigger.left+trigger.right-panel.offsetWidth)/2;
    panel.style.left=clamp(x,a.left,a.right-panel.offsetWidth)-root.left+'px';
  }
  // Only read DOM geometry for the viewport, floating UI and a wire-only
  // selection. All card and frame coordinates come from the existing layout.
  function position(r,b,scale) {
    if (!context || doc.hidden) return;
    const project=({x,y,w,h})=>({left:b.left+x*scale,top:b.top+y*scale,
      right:b.left+(x+w)*scale,bottom:b.top+(y+h)*scale});
    const a=area(),avoid=[];
    let anchor=r?pad(project(r),context.can?20:10):null;
    if (context.can) {
      // The four edges are continuous resize targets, not just corner grips.
      const inner=project(r);
      avoid.push({...anchor,bottom:inner.top},{...anchor,top:inner.bottom},
        {...anchor,right:inner.left},{...anchor,left:inner.right});
    }
    for (const g of boxes.keys()) {
      const box=bounds(g);
      if (g===frame || context.extras.has(g)) anchor=union(anchor,pad(project(box),10));
      avoid.push(pad(project({...box,y:box.lower?box.y+box.h-36:box.y,h:36}),4));
    }
    if (!anchor) {
      for (const item of context.extras) {
        if (item.isConnected && item.getClientRects().length) anchor=union(anchor,pad(item.getBoundingClientRect(),12));
      }
    }
    if (!anchor || !overlaps(a,anchor) || a.right-a.left<48 || a.bottom-a.top<36) return hide();
    if (map && !map.hidden) avoid.push(pad(map.getBoundingClientRect(),4));
    const obstacles=avoid.slice();
    for (const card of cards.values()) {
      const rect=pad(project(card),6);
      if (overlaps(a,rect)) obstacles.push(rect);
    }
    const s=host.getBoundingClientRect();
    el.hidden=false;
    row.style.maxWidth=a.right-a.left+'px';
    const w=el.offsetWidth,h=el.offsetHeight;
    const full=toolbarPosition(a,anchor,w,h,obstacles);
    crowded=!full;
    const next=full || toolbarPosition(a,anchor,w,h,avoid) || toolbarPosition(a,anchor,w,h);
    if (!next) return hide();
    if (crowded) {
      const small=toolbarPosition(a,anchor,36,36,obstacles);
      reveal.style.left=(small?small.left-next.left:0)+'px';
      reveal.style.top=(small?small.top-next.top:0)+'px';
      reveal.classList.toggle('focus-only',!small);
    }
    compact(crowded && !row.contains(doc.activeElement) && !session);
    el.style.left=next.left-s.left-host.clientLeft+'px';
    el.style.top=next.top-s.top-host.clientTop+'px';
    if (session) positionPanel();
  }

  return {el,update,position,get active(){return !!context;},dispose(){
    lifetime.abort();
    close();
    if (viewport.getAttribute('aria-description')===hint) viewport.removeAttribute('aria-description');
    context=frame=null;
    el.remove();
  }};
}
