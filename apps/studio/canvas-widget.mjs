// SPDX-License-Identifier: AGPL-3.0-only
import { catalog } from '../../packages/routes/workflow.mjs';
import { esc, icon } from '../console/ui.mjs';
import { padPoint } from './curves.mjs';

const colors=['amber','mint','rose','blue'];
const types={tone:'pulse',dynamics:'settings',utility:'layers',mix:'mixer',space:'motion',level:'input'};
const limited=(value,p)=>Math.max(p.min,Math.min(p.max,Number(value.toFixed(5))));
const stepped=(v,p)=>limited(p.min+Math.round((v-p.min)/p.step)*p.step,p);
const display=(value,p)=>Number(value.toFixed(4))+(p.unit?(p.unit===':1'?'':' ')+p.unit:'');
const stop=e=>e.stopPropagation();

// All positions are local, before the parent's translate/scale. The 34 px
// handle and 24 px port row put the cable anchors at y=46. A mixer adds
// a second inlet 22 px lower and centers its outlet between the two. Collapsed
// cards keep the title and the port row, so the anchors at y=46 never move.
export function widgetHeight(node,collapsed=false) {
  if (node.kind==='note') return collapsed?34:154;
  if (collapsed) return 58+(node.kind==='mix'?22:0);
  return 68+catalog[node.kind].params.length*29+(node.kind==='mix'?22:node.kind==='voiceColor'?105:0);
}

// No global listeners or timers. While the pointer is held, only repaint
// this control. A cancelled gesture never enters the graph's undo history.
function gesture(el,move,restore,commit) {
  let start;
  function finish(save) {
    if (!start) return;
    const id=start.pointerId;
    start=null;
    delete el.dataset.dragging;
    if (el.hasPointerCapture(id)) el.releasePointerCapture(id);
    if (save) commit();
    else restore();
  }
  el.addEventListener('pointerdown',e=>{
    if (start || e.button!==0 || !e.isPrimary) return;
    e.stopPropagation();
    e.preventDefault();
    el.focus({preventScroll:true});
    if (!el.isConnected) return;
    el.setPointerCapture(e.pointerId);
    start=e;
    el.dataset.dragging='true';
    move(e,start);
  });
  el.addEventListener('pointermove',e=>{
    if (start?.pointerId===e.pointerId) move(e,start);
  });
  el.addEventListener('pointerup',e=>{
    if (start?.pointerId!==e.pointerId) return;
    move(e,start);
    finish(true);
  });
  for (const type of ['pointercancel','lostpointercapture']) el.addEventListener(type,e=>{
    if (start?.pointerId===e.pointerId) finish(false);
  });
  el.addEventListener('blur',()=>finish(false));
  el.addEventListener('keydown',e=>{
    if (!start) return;
    if (e.key==='Escape' || e.key==='F8') finish(false);
    if (e.key!=='F8') {
      e.preventDefault();
      e.stopImmediatePropagation();
    }
  },true);
}

export function canvasWidget({scope,node,zh,muted,bypassed,blocked,canPanel=true,change,action,collapsed=false,pinned=false}) {
  const tr=(cn,en)=>zh?cn:en;
  const {kind}=node;
  const note=kind==='note', mixer=kind==='mix', xy=kind==='voiceColor';
  const spec=catalog[kind], name=tr(...spec.label);
  const card=document.createElement('section');
  card.className='fx-card';
  card.dataset.fxKey=scope+'/'+node.id;
  card.dataset.kind=kind;
  card.dataset.group=spec.group;
  card.dataset.pinned=String(!!pinned);
  card.dataset.collapsed=String(!!collapsed);
  const baseHeight=widgetHeight(node,collapsed);
  card.style.height=baseHeight+'px';
  // External layout may set inline width/height; expose the baseline so CSS
  // can clamp resizing and grow only the flexible content.
  card.style.setProperty('--fx-base-height',baseHeight+'px');
  card.setAttribute('aria-label',name+' · '+scope);
  card.tabIndex=0;
  const by=selector=>card.querySelector(selector);
  const bypass=node.bypass===true;
  const button=(cmd,title,face,extra='')=>
    `<button type="button" data-fx-action="${cmd}" title="${esc(title)}" aria-label="${esc(title)}" ${extra}>${face}</button>`;
  const power='<svg width="14" height="14" viewBox="0 0 20 20" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" aria-hidden="true"><path d="M10 2v8M5.7 4.8a7 7 0 1 0 8.6 0"/></svg>';
  const title=`<div class="fx-title">
    ${icon(note?'layers':types[spec.group],15)}
    <strong title="${esc(tr(...spec.hint)+' · '+tr('双击折叠或展开','Double-click to collapse or expand'))}">${esc(name)}</strong>
    ${note?'':button('bypass',tr('旁路此节点','Bypass this node'),power,'aria-pressed="'+bypass+'"')}
    ${button('pin',tr(pinned?'取消固定此节点':'固定此节点',pinned?'Unpin this node':'Pin this node'),icon('pin',14),'aria-pressed="'+!!pinned+'"')}
    ${button('delete',tr('删除节点','Delete node'),icon('close',14))}
  </div>`;
  // Double-clicking the title toggles collapse. Title buttons stop their own
  // double-clicks, so they never collapse the card by accident.
  const toggleCollapse=()=>by('.fx-title').addEventListener('dblclick',e=>{
    e.stopPropagation();
    action('collapse');
  });

  // A commit can replace the entire board. Search from the nearest surviving
  // ancestor and never steal keyboard focus from a newly opened dialog.
  function edit(fn,selector) {
    if (!card.isConnected) return;
    const path=[];
    if (selector) for (let el=card.parentElement;el;el=el.parentElement) path.push(el);
    fn();
    if (!selector) return;
    const owner=path.find(el=>el.isConnected);
    const key=CSS.escape(card.dataset.fxKey);
    const target=owner?.querySelector(`.fx-card[data-fx-key="${key}"][data-kind="${kind}"] ${selector}`);
    if (target && (document.activeElement===document.body || document.activeElement===target.closest('.viewport')))
      target.focus({preventScroll:true});
    return target;
  }
  function bindButtons() {
    for (const btn of card.querySelectorAll('[data-fx-action]')) {
      const {fxAction:cmd,color}=btn.dataset;
      btn.addEventListener('pointerdown',e=>{
        e.stopPropagation();
        // Editing a note rebuilds the board on blur. Keep its swatch alive
        // through the click so one tap can both finish the note and color it.
        if (color && e.button===0) e.preventDefault();
      });
      btn.addEventListener('dblclick',stop);
      btn.addEventListener('click',e=>{
        e.stopPropagation();
        const target='[data-fx-action="'+cmd+'"]'+(color?'[data-color="'+color+'"]':'');
        if (color && document.activeElement===by('textarea')) {
          const current=edit(()=>by('textarea').blur(),target);
          // A remounted board rejects commands from the old viewport.
          if (current!==btn) return current?.click();
        }
        edit(()=>color?action(cmd,color):action(cmd),cmd==='delete'?null:target);
      });
    }
  }
  if (note) {
    const current=colors.includes(node.color)?node.color:'amber';
    card.dataset.color=current;
    const names=zh?['琥珀','薄荷','玫瑰','蓝色']:['Amber','Mint','Rose','Blue'];
    const hint=tr('输入便签，离开或 Ctrl+Enter 保存，Esc 取消','Write a note. Blur or Ctrl+Enter to save, Esc to cancel.');
    card.innerHTML=title+`<textarea class="fx-note" maxlength="640" aria-label="${esc(name)}" title="${hint}"
      placeholder="${tr('写下用途或提醒…','Write a note…')}"></textarea>
      <div class="fx-swatches">${colors.map((color,i)=>button('color',names[i],'',
        'data-color="'+color+'" aria-pressed="'+(color===current)+'"')).join('')}</div>`;
    const area=by('textarea');
    area.value=node.text??'';
    for (const type of ['pointerdown','click','dblclick','wheel']) area.addEventListener(type,stop);
    area.addEventListener('keydown',e=>{
      if (e.key==='F8') return;
      e.stopPropagation();
      if (e.isComposing || e.keyCode===229) return;
      if (e.key==='Escape' || (e.key==='Enter' && (e.ctrlKey || e.metaKey))) {
        e.preventDefault();
        if (e.key==='Escape') area.value=node.text??'';
        area.blur();
      }
    });
    area.addEventListener('blur',()=>{
      const value=area.value.replace(/[\u0000-\u0008\u000b\u000c\u000e-\u001f\u007f\u202a-\u202e\u2066-\u2069]/gu,'');
      if (value!==(node.text??'')) edit(()=>change(value));
    });
    bindButtons();
    toggleCollapse();
    if (collapsed) { area.hidden=true; by('.fx-swatches').hidden=true; }
    return card;
  }

  card.dataset.muted=String(!!muted);
  card.dataset.bypass=String(bypass);
  card.dataset.chainBypass=String(!!bypassed);
  card.dataset.blocked=String(!!blocked);
  const status=muted?tr('节点静音','Node muted'):blocked?tr('输出阻断','Output blocked'):
    bypassed?tr('整链旁通','Rack bypassed'):bypass?tr('节点旁通','Bypassed'):tr('启用','Active');
  const toggle=muted?tr('解除节点静音','Unmute node'):tr('静音节点','Mute node');
  const port=(key,label)=>`<button type="button" class="fx-port" data-port="${key}" aria-label="${label}" title="${label}"></button>`;
  const io=`<div class="fx-io">
    <span class="fx-inlet">${mixer?'A<br>B':'IN'}</span>
    ${button('toggle-mute',toggle+' · '+status,status,'class="fx-state" aria-pressed="'+!!muted+'"')}
    ${button('mixer',tr('在调音台中查看','Show in mixer'),icon('mixer',14))}
    ${canPanel && spec.params.length?button('panel',tr('添加到副屏','Add to control pad'),icon('deck',15)):''}
    <span class="fx-outlet">OUT</span>
  </div>
  ${mixer?port('a',tr('输入 A','Input A'))+port('b',tr('输入 B','Input B')):port('in',tr('输入','Input'))}
  ${port('out',tr('输出','Output'))}`;
  const xyHint=tr('拖动或用方向键调整，Enter 输入数值（Shift 加速，Shift+Enter 输入第二轴）','Drag or use arrow keys. Enter to type a value. (Shift for larger steps; Shift+Enter edits the second axis)');
  const pad=xy?`<div class="fx-xy" data-fx-xy tabindex="0" role="group" title="${xyHint}" aria-label="${xyHint}">
    <div class="fx-grid" aria-hidden="true">
      <span>${tr('厚重','Warm')}</span><span>${tr('清亮','Bright')}</span>
      <i></i></div></div>`:'';
  const tip=tr('左右拖动，Shift 精调。单击或按 Enter 输入数值','Drag horizontally. Shift for precision. Click or press Enter to type.');
  const rows=spec.params.map((p,i)=>{
    const label=tr(...p.label);
    const arrow=dir=>`<button type="button" class="fx-step" data-index="${i}" data-dir="${dir}"
      aria-label="${esc((dir===1?tr('增加','Increase '):tr('减少','Decrease '))+label)}">${icon('next',12)}</button>`;
    return `<div class="fx-row">${arrow(-1)}
      <div class="fx-value" data-fx-param="${i}" role="slider" tabindex="0" aria-label="${esc(label)}"
        aria-valuemin="${p.min}" aria-valuemax="${p.max}" title="${esc(label)} · ${tip}">
        <span>${esc(label)}</span><b></b>
      </div>
      <input class="fx-entry" type="text" inputmode="decimal" data-fx-number="${i}" hidden maxlength="24"
        autocomplete="off" spellcheck="false" aria-label="${esc(label)}" title="${p.min} … ${p.max}">
      ${arrow(1)}</div>`;
  }).join('');
  card.innerHTML=title+io+`<div class="fx-controls">${pad}${rows}</div>`;
  bindButtons();
  toggleCollapse();
  const controls=by('.fx-controls');
  if (collapsed) controls.hidden=true;
  for (const type of ['click','dblclick','pointerdown']) controls.addEventListener(type,stop);
  const values=node.values.slice();
  const surface=by('.fx-xy');
  const fields=Array.from(card.querySelectorAll('.fx-value'));
  function paint(i,value) {
    values[i]=value;
    const field=fields[i], p=spec.params[i];
    const shown=display(value,p);
    field.lastElementChild.textContent=shown;
    field.setAttribute('aria-valuenow',String(value));
    field.setAttribute('aria-valuetext',shown);
    field.style.setProperty('--progress',100*(value-p.min)/(p.max-p.min)+'%');
    if (surface) {
      surface.style.setProperty('--fx-x',(values[0]+0.5)*100+'%');
      surface.style.setProperty('--fx-y',(1-values[1])*100+'%');
      surface.setAttribute('aria-label',xyHint+' · X '+values[0]+' · Y '+values[1]);
    }
  }
  const openEditors=[];
  if (surface) {
    const grid=by('.fx-grid');
    const preview=pair=>pair.forEach((v,i)=>paint(i,v));
    const submit=()=>{
      if (values.some((v,i)=>v!==node.values[i])) edit(()=>change(values.slice()),'.fx-xy');
    };
    gesture(surface,e=>{
      const rect=grid.getBoundingClientRect();
      if (rect.width && rect.height)
        preview(padPoint(node,(e.clientX-rect.left)/rect.width,(e.clientY-rect.top)/rect.height));
    },()=>preview(node.values),submit);
    surface.addEventListener('dblclick',e=>{
      e.stopPropagation();
      openEditors[0]?.();
    });
    surface.addEventListener('keydown',e=>{
      if (e.key==='Enter') {
        e.preventDefault();
        e.stopPropagation();
        openEditors[e.shiftKey?1:0]?.();
        return;
      }
      if (!['ArrowLeft','ArrowRight','ArrowDown','ArrowUp'].includes(e.key)) return;
      e.preventDefault();
      e.stopPropagation();
      const i=Number(e.key==='ArrowUp' || e.key==='ArrowDown');
      const dir=e.key==='ArrowUp' || e.key==='ArrowRight'?1:-1;
      const p=spec.params[i];
      paint(i,limited(values[i]+dir*p.step*(e.shiftKey?10:1),p));
      submit();
    });
  }
  fields.forEach((field,i)=>{
    const row=field.parentElement, input=row.querySelector('.fx-entry'), p=spec.params[i];
    const target='[data-fx-param="'+i+'"]';
    const initial=node.values[i];
    paint(i,initial);
    const reset=()=>paint(i,initial);
    function submit(value,focus=target) {
      paint(i,value);
      if (value!==initial) edit(()=>change(i,value),focus);
    }
    let returnToPad=false;
    function enter(fromPad=false) {
      if (!input.hidden) return;
      returnToPad=fromPad;
      field.hidden=true;
      input.hidden=false;
      input.value=String(values[i]);
      input.removeAttribute('aria-invalid');
      input.focus({preventScroll:true});
      input.select();
    }
    openEditors[i]=()=>enter(true);
    function leave(save,focus) {
      if (input.hidden) return;
      const raw=input.value.trim().replace(',','.');
      const number=/^[+-]?(?:\d+\.?\d*|\.\d+)$/.test(raw)?Number(raw):NaN;
      const valid=Number.isFinite(number) && number>=p.min && number<=p.max;
      if (save && !valid && focus) {
        input.setAttribute('aria-invalid','true');
        input.select();
        return;
      }
      const padReturn=returnToPad;
      returnToPad=false;
      input.hidden=true;
      field.hidden=false;
      if (focus) (padReturn?surface:field).focus({preventScroll:true});
      if (save && valid && number!==initial) submit(stepped(number,p),focus?(padReturn?'.fx-xy':target):null);
      else reset();
    }
    input.addEventListener('input',()=>input.removeAttribute('aria-invalid'));
    input.addEventListener('blur',()=>leave(true,false));
    input.addEventListener('keydown',e=>{
      if (e.key==='F8') return;
      e.stopPropagation();
      if (e.isComposing || e.keyCode===229) return;
      if (e.key==='Enter' || e.key==='Escape') {
        e.preventDefault();
        leave(e.key==='Enter',true);
      }
    });
    let dragging=false;
    field.addEventListener('keydown',e=>{
      const key=e.key;
      if (key==='Enter' || key===' ') {
        e.preventDefault();
        e.stopPropagation();
        enter();
        return;
      }
      if (!['ArrowLeft','ArrowRight','ArrowDown','ArrowUp','Home','End','PageUp','PageDown'].includes(key)) return;
      e.preventDefault();
      e.stopPropagation();
      const dir=key==='ArrowRight'||key==='ArrowUp'||key==='PageUp'?1:-1;
      const steps=e.shiftKey || key.startsWith('Page') ? 10 : 1;
      submit(key==='Home'?p.min:key==='End'?p.max:limited(initial+dir*p.step*steps,p));
    });
    for (const arrow of row.querySelectorAll('.fx-step')) arrow.addEventListener('click',e=>{
      const step=p.step*(e.shiftKey?10:1);
      submit(limited(initial+Number(arrow.dataset.dir)*step,p),'.fx-step[data-index="'+i+'"][data-dir="'+arrow.dataset.dir+'"]');
    });
    gesture(field,(e,start)=>{
      const dx=e.clientX-start.clientX;
      if (e===start) dragging=false;
      if (Math.abs(dx)<3) return reset();
      dragging=true;
      const unit=start.shiftKey?p.step/3:Math.max(p.step/4,(p.max-p.min)/220);
      paint(i,stepped(initial+dx*unit,p));
    },reset,()=>dragging?submit(values[i]):enter());
  });
  return card;
}
