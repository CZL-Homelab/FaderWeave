// SPDX-License-Identifier: AGPL-3.0-only

// Floating selection toolbar: an alignment trigger and its popover. This module
// owns only its controls and transient listeners. The caller positions and
// hides the root, supplies selection availability and applies arrangement.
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

let sequence = 0;

export function canvasToolbox({zh,run,viewport}) {
  const tr=(cn,en)=>zh?cn:en;
  const id='fx-toolbox-'+(++sequence);
  const el=document.createElement('div');
  el.className='fx-toolbox';
  el.hidden=true;
  const label=tr('对齐与尺寸','Align and size');
  el.innerHTML=`<button type="button" data-align-menu class="fx-toolbox-menu" title="${label}"
    aria-label="${label}" aria-expanded="false" aria-haspopup="dialog" aria-controls="${id}">
    ${glyph('align',17)}${glyph('chevron',11)}</button>
    <div id="${id}" hidden role="dialog" aria-label="${label}" class="fx-toolbox-panel">
      <div class="fx-toolbox-panel-body"></div></div>`;
  const menu=el.firstElementChild,panel=el.lastElementChild;
  const buttons=[];
  for (const group of GROUPS) {
    const box=document.createElement('div');
    box.className='fx-toolbox-group';
    box.setAttribute('role','group');
    box.setAttribute('aria-label',tr(...group.label));
    for (const item of group.items) {
      const b=document.createElement('button');
      b.type='button';
      b.className='fx-toolbox-option';
      b.dataset.arrange=item.action;
      b.title=tr(...item.label);
      b.setAttribute('aria-label',b.title);
      b.innerHTML=glyph(item.icon,17);
      b.onclick=()=>{close();run(item.action);};
      box.append(b);
      buttons.push(b);
    }
    panel.firstElementChild.append(box);
  }
  let session;
  function close() {
    if (!session) return;
    session.abort();
    session=null;
    panel.hidden=true;
    menu.setAttribute('aria-expanded','false');
  }
  function position(r) {
    if (el.hidden) return;
    const v=viewport.getBoundingClientRect(), s=viewport.parentElement.getBoundingClientRect();
    const left=v.left+4, right=v.left+viewport.clientWidth-4;
    const clamp=(v,a,b)=>Math.max(a,Math.min(b,v));
    let x=r.x+r.w/2,top=r.y-54;
    if (r.h && top<v.top+4) {
      if (r.x-68>=left) x=r.x-42;
      else if (r.x+r.w+68<=right) x=r.x+r.w+42;
      else if (r.y+r.h+56<=v.top+viewport.clientHeight) top=r.y+r.h+18;
    }
    const center=clamp(x,left+26,right-26);
    const y=clamp(top,v.top+4,v.top+viewport.clientHeight-38);
    el.style.left=center-s.left+'px';
    el.style.top=y-s.top+'px';
    if (!session) return;
    panel.style.maxWidth=(right-left)+'px';
    const half=panel.offsetWidth/2;
    panel.style.setProperty('--fx-toolbox-shift',clamp(center,left+half,right-half)-center+'px');
    panel.classList.toggle('above',y+panel.offsetHeight+40>v.top+viewport.clientHeight && y-panel.offsetHeight>v.top);
  }
  menu.onclick=()=>{
    if (session) return close();
    session=new AbortController();
    const options={signal:session.signal,capture:true};
    menu.setAttribute('aria-expanded','true');
    panel.hidden=false;
    const rect=menu.getBoundingClientRect();
    position({x:rect.left,w:rect.width,y:rect.top+54});
    const outside=e=>{if (!el.contains(e.target)) close();};
    document.addEventListener('pointerdown',outside,options);
    document.addEventListener('focusin',outside,options);
    buttons.find(b=>!b.disabled)?.focus({preventScroll:true});
  };
  el.onkeydown=e=>{
    if (!session) return;
    const moves={ArrowLeft:-1,ArrowUp:-1,ArrowRight:1,ArrowDown:1};
    if (e.key==='Escape') { close(); menu.focus({preventScroll:true}); }
    else if (Object.hasOwn(moves,e.key)) {
      const enabled=buttons.filter(b=>!b.disabled);
      enabled[(enabled.indexOf(e.target)+moves[e.key]+enabled.length)%enabled.length]?.focus({preventScroll:true});
    } else return;
    e.stopPropagation();
    e.preventDefault();
  };
  function update(can) {
    if (!can) { el.hidden=true;close();return; }
    for (const b of buttons) b.disabled=!can(b.dataset.arrange);
    el.hidden=false;
  }
  viewport.parentElement.append(el);
  return {el,position,update,dispose(){close();el.remove();}};
}
