// SPDX-License-Identifier: AGPL-3.0-only
import { icon, db, esc } from '../console/ui.mjs';

import { catalog } from '../../packages/routes/workflow.mjs';
import { accepts, encodeCard, fields, send, parameter, processor, validLook } from './panel-fields.mjs';

const names = (field,t,fx)=>t(...(fx ? parameter(field,fx.kind).label : fields[field].name));
const label = row=>esc(row.tag)+' · '+esc(row.label);
const processorTag = fx=>(send(fx.scope) ? fx.scope.replace(':',' → ').toUpperCase() : fx.scope.slice(4))+' · '+fx.node;
const processorName = (fx,t)=>t(...catalog[fx.kind].label);

function missing(title,fx,locked,t) {
  const reason=fx ? t('原节点已失效','Original node unavailable') : t('通道绑定已失效','Channel binding expired');
  return `<article class="quick missing"><span>${title}</span><strong>${reason}</strong>
    <small>${locked ? t('请先解锁，再到「编辑」中重新绑定。','Unlock the panel, then rebind in Edit.') :
      t('在「编辑」中重新选择节点或移除此卡。','Choose a node in Edit or remove this card.')}</small></article>`;
}

const waiting = t=>t('等待设备就绪','Waiting for device');
function parameterCard(card,row,t,locked) {
  const {fx,field,id}=card;
  const title=processorName(fx,t)+' · '+names(field,t,fx);
  const source=processorTag(fx);
  if (card.paused) return `<article class="quick missing"><span>${title} · ${source}</span>
    <strong>${waiting(t)}</strong>
    <small>${t('设备就绪后会自动核对原节点。','Studio will recheck this node when the device is ready.')}</small></article>`;
  if (!row) return missing(title+' · '+source,true,locked,t);
  const status=row.muted ? t('节点静音','Node muted') : row.blocked ? t('输出阻断','Output blocked') :
    row.rackBypass ? t('整链旁通','Rack bypassed') :
    row.bypass ? t('节点旁通','Bypassed') : t('设定值','Setting');
  const value=row[field], spec=parameter(field,fx.kind);
  const reading=Number.isFinite(value) ? Number(value.toFixed(5))+(spec.unit===':1' ? ':1' : spec.unit ? ' '+spec.unit : '') :
    t('无数据','No data');
  const locate=t('定位','Locate');
  const short=card.look?.[0];
  return `<article class="quick parameter" data-size="${card.look?.[1] ?? 'm'}" data-id="${id}" data-field="${field}" data-role="status">
    <div class="caption"><strong title="${title}">${short ? esc(short)+' · '+names(field,t,fx) : title}</strong><small>${source}</small></div>
    <div class="setting"><div class="reading"><output>${reading}</output><small>${status} · ${t('只读','View only')}</small></div>
      <button data-locate aria-label="${locate} · ${title} · ${source}" ${locked?'disabled':''}>${locate}${icon('next',14)}</button>
    </div></article>`;
}

export function quickCards({panel,rows},t) {
  if (!panel.cards.length) return `<section>${icon('deck',38)}
    <h1>${t('从一颗静音键开始','Start with one mute button')}</h1>
    <p>${t('点击「编辑」添加通道控件、发送或 Studio 状态。每套布局最多放 8 项。','Choose Edit to add channel controls, sends or Studio status. Each layout holds up to eight.')}</p></section>`;
  return panel.cards.map(card=>{
    const {id,field,readOnly,fx,look}=card;
    const row = rows.find(r=>r.id===id);
    if (fx) return parameterCard(card,row,t,panel.locked);
    const name = names(field,t);
    if (!row) return missing(name,false,panel.locked,t);
    const system = id==='studio';
    const title = system ? name : send(id) ? esc(row.tag) : label(row);
    const heading = look?.[0] ? esc(look[0]) : system ? name : send(id) ? esc(row.tag) : esc(row.label);
    let value, hint = name;
    if (field === 'mute') {
      const state = row.mute ? t('已静音','Muted') : t('未静音','Unmuted');
      const action = row.mute ? t('解除静音','Unmute') : t('静音','Mute');
      value = readOnly ? `<strong class="reading">${state}</strong>` :
        `<button data-cmd="mute" aria-pressed="${row.mute}" aria-label="${title} · ${action}">
          ${icon('mute',20)}${row.mute ? state : action}</button>`;
    } else if (field === 'gain') {
      const gain = `<output>${db(row.gain)} <small>dB</small></output>`;
      // Pre-fill with a parseable form of the displayed value; -60 dB
      // renders as −∞ but is entered as -60.
      // Pre-fill from the raw value (up to 2 decimals) so Enter on an unchanged
      // entry never rounds the gain; the read-only output keeps db() formatting.
      const shown = row.gain <= -60 ? '-60' : String(Number(row.gain.toFixed(2)));
      const entry = `<input class="gain-entry" data-gain-entry type="text" inputmode="decimal" autocomplete="off" spellcheck="false" value="${shown}" aria-label="${title} · ${t('增益','Gain')}" ${readOnly ? 'disabled' : ''}>`;
      value = readOnly ? `<div class="reading">${gain}</div>` :
        `<div class="trim">
          <button data-cmd="down" aria-label="${title} −1 dB" ${row.gain<=-60?'disabled':''}>${icon('minus')}</button>
          ${entry}<small>dB</small>
          <button data-cmd="up" aria-label="${title} +1 dB" ${row.gain>=12?'disabled':''}>${icon('plus')}</button>
        </div>`;
    } else if (field === 'paths') {
      value = `<div class="reading">${row.paths.join(' / ')} ${t('条已通','open')}</div>`;
    } else if (field === 'send') {
      const {open,enabled,gain} = row.send;
      const gate = !enabled ? t('已关闭','Off') : open ? t('已通','Open') : t('被阻断','Blocked');
      value = `<div class="reading">${gate} · ${db(gain)} dB</div>`;
    } else if (field === 'effects') {
      const {total,bypassed,bypass,muted,blocked} = row.effects;
      const state = blocked ? t('输出阻断','Output blocked') : bypass ? t('整链旁通','Rack bypassed') : !total ? t('无处理器','No processors') :
        total+t(' 个节点',' nodes')+(muted ? ' · '+muted+t(' 个静音',' muted') : '')+
        (!muted || bypassed ? ' · '+bypassed+t(' 个旁通',' bypassed') : '');
      value = `<div class="reading">${state}</div>`;
    } else if (field === 'keys') {
      const {active,busy,missing} = row.keys ?? {};
      const summary = !row.keys ? t('不可用','Unavailable') : row.keys==='pending' ? t('等待确认','Pending') :
        active+t(' 已注册',' active')+' · '+busy+t(' 冲突',' conflicts')+(missing?t(' · 待分配',' · Unassigned'):'');
      value = `<div class="reading" data-alert="${!!(busy || missing)}">${summary}</div>`;
    } else if (field === 'record') {
      value = `<div class="take"><strong></strong><time></time></div>`;
    } else if (field === 'load') {
      value = `<div class="peak"><span></span><div class="level" aria-hidden="true"><i></i></div></div>`;
    } else if (field === 'reduction') {
      // Input-side compressor reading; the deck fills the bar and text.
      value = `<div class="peak"><span></span><div class="level" aria-hidden="true"><i></i></div></div>`;
    } else {
      hint = row.input ? t('静音前','Pre-mute') : t('输出','Output');
      if (field==='clip') value = `<div class="reading risk"></div>`;
      else if (field==='stereo') value = `<div class="stereo">${['L','R'].map(side=>
        `<div><b>${side}</b><div class="level" aria-hidden="true"><i></i></div><span></span></div>`).join('')}</div>`;
      else value = `<div class="peak"><span></span><div class="level" aria-hidden="true"><i></i></div></div>`;
    }
    const caption = system ? (look?.[0] ? name : 'Studio') :
      send(id) && !look?.[0] ? name : esc(row.tag)+' · '+hint;
    return `<article class="quick ${field==='mute' && row.mute?'muted':''}" data-size="${look?.[1] ?? 'm'}" data-role="${esc(row.role ?? 'status')}" data-id="${id}" data-field="${field}">
      <div class="caption"><strong dir="auto" title="${title}">${heading}</strong>
        <small>${caption}${readOnly && fields[field].write?t(' · 只读',' · View'):''}</small></div>
      ${value}</article>`;
  }).join('');
}

export function panelTools({panel},t) {
  const layouts = [t('会议','Meeting'),t('游戏','Game'),t('直播','Stream')];
  if (panel.editing) return `<strong>${layouts[panel.index]}</strong>
    <button data-edit="undo" title="${t('撤销布局修改','Undo layout change')}" disabled>${icon('undo')}</button>
    <button data-panel="cancel">${t('取消','Cancel')}</button>
    <button data-panel="save" class="primary">${icon('check')}${t('完成','Done')}</button>`;
  return layouts.map((name,i)=>`<button data-layout="${i}" aria-pressed="${panel.index===i}">${name}</button>`).join('') +
    `<button data-panel="edit">${icon('settings',16)}${t('编辑','Edit')}</button>`;
}

// The draft has no audio callbacks. An integer ref retains the original
// binding through a reorder, even when that card cannot currently resolve.
export function layoutEditor(panel,favorites,t) {
  let state = {flow:panel.flow,cards:panel.cards.map((card,ref)=>({...card,ref}))};
  const history = [];
  const selected = yes=>yes ? 'selected' : '';
  const disabled = yes=>yes ? 'disabled' : '';
  const duplicate = (id,field)=>state.cards.some(c=>c.id===id && c.field===field);
  let starred, source = panel.pick, kind, processors = [], nodes=[], query='', typing;
  const find = id=>processors.find(node=>node.id===id);
  const canAdd = ()=>state.cards.length<8 && !!source && (!processor(source) || !!find(source));
  function kinds(id) {
    const fx=find(id);
    const list = Object.keys(fields).filter(field=>accepts(field,id) && (!fx || parameter(field,fx.kind)));
    if (!list.includes(kind)) kind = list[0];
    return list.map(field=>`<option value="${field}" ${selected(kind===field)}>${names(field,t,fx)}</option>`).join('');
  }
  function choose(id,field) {
    source = id;
    kind = field;
    return kinds(id);
  }
  function options(list,id) {
    return list.map(r=>`<option value="${r.id}" ${selected(id===r.id)}>${label(r)}</option>`).join('');
  }
  function filter(value,refresh=false) {
    query=value.slice(0,64);
    const words=query.trim().toLowerCase().split(/\s+/);
    const list=nodes.filter(row=>words.every(word=>row.search.includes(word)));
    // On a host refresh, never turn a suspended processor selection into
    // the first channel's mute. A new search or explicit selection can move it.
    if (refresh && processor(source) && !find(source)) return {
      empty:!list.length,disabled:true,kinds:'',
      source:`<option value="" selected disabled>${t('原节点暂不可用','Original node unavailable')}</option>`+options(list,source)
    };
    if (!list.some(node=>node.id===source)) source=list[0]?.id;
    const empty=!list.length;
    return {empty,source:empty ? `<option value="">${t('没有匹配节点','No matches')}</option>` : options(list,source),
      kinds:empty ? '' : kinds(source),disabled:!canAdd()};
  }
  function render(rows,choices=[],saved=panel.cards) {
    processors=choices;
    starred = rows.filter(r=>favorites.has(r.id));
    nodes = [...rows.map(({id,tag,label})=>({id,tag,label})),{id:'studio',tag:'Studio',label:t('全局状态','Status')}];
    const inputs = rows.filter(r=>r.id.startsWith('in'));
    const outputs = rows.filter(r=>r.id.startsWith('bus.'));
    for (const input of inputs) for (const output of outputs) {
      nodes.push({id:input.id+':'+output.id.slice(4),tag:input.tag+' → '+output.tag,label:input.label+' → '+output.label});
    }
    for (const fx of processors) nodes.push({id:fx.id,tag:processorTag(fx),label:processorName(fx,t),kind:fx.kind});
    for (const row of nodes) row.search=[row.tag,row.label,row.kind,...(row.kind ? catalog[row.kind].label : [])].join(' ').toLowerCase();
    const matches=filter(query,true);
    const bindings=(id,field,fx)=>options(nodes.filter(node=>accepts(field,node.id) && (!fx || fx.kind===node.kind)),id);
    const {flow,cards} = state;
    // Even if Edit opened during a swap, recheck retained cards by their
    // original index. Do not replace local choices, order or undo history.
    for (const card of cards) if (card.fx && Number.isInteger(card.ref)) {
      card.id=saved[card.ref]?.id ?? null;
      card.paused=saved[card.ref]?.paused;
    }
    const full = cards.length >= 8;
    const up = t('上移','Move up'), down = t('下移','Move down'), remove = t('移除','Remove');
    return `<div id="editor">
      <input type="search" id="panel-search" maxlength="64" autocomplete="off" spellcheck="false"
        value="${esc(query)}" aria-label="${t('搜索节点','Find a node')}" placeholder="${t('搜索通道、发送或效果节点','Find a channel, send or effect')}">
      <div class="add-box">
        <label>${t('节点','Node')}<select id="source" ${disabled(matches.empty)}>${matches.source}</select></label>
        <label>${t('控件','Field')}<select id="kind" ${disabled(matches.empty)}>${matches.kinds}</select></label>
        <button data-edit="add" class="primary" title="${t('添加卡片','Add card')}" ${disabled(matches.disabled)}>${icon('plus',21)}</button>
      </div>
      <div class="arrange"><strong>${cards.length} / 8</strong>
        ${starred.length ? `<button data-edit="stars" ${disabled(full)}>${icon('star',16)}${t('常用静音','Starred mutes')}</button>` : ''}
        <select id="flow" aria-label="${t('排列','Flow')}">
          <option value="list" ${selected(flow==='list')}>${t('竖排','List')}</option>
          <option value="row" ${selected(flow==='row')}>${t('单行','Row')}</option>
          <option value="grid" ${selected(flow==='grid')}>${t('网格','Grid')}</option>
        </select>
      </div>
      <ol>${cards.map(({id,field,readOnly,fx,paused,look=['','m']},i)=>`<li data-pos="${i}">
        <div class="binding"><strong draggable="${cards.length>1}" title="${t('拖动换序，也可使用上下箭头','Drag to reorder or use the arrows')}">${i+1} · ${names(field,t,fx)}</strong>
          <select aria-label="${i+1} · ${names(field,t,fx)}" data-edit="bind" ${disabled(id==='studio')}>
            ${id && (!fx || find(id)) ? '' : `<option value="" selected disabled>${paused ? waiting(t) : t('待重新绑定','Rebind in Edit')}${fx ? ' · '+processorName(fx,t)+' '+processorTag(fx) : ''}</option>`}${bindings(id,field,fx)}
          </select>
        </div>
        <div class="card-look">
          <input data-edit="short" maxlength="12" autocomplete="off" spellcheck="false" value="${esc(look[0])}"
            aria-invalid="${!validLook(look)}" aria-label="${i+1} · ${t('卡片短名','Card name')}" placeholder="${t('短名（可留空）','Short name (optional)')}">
          <select data-edit="size" aria-label="${i+1} · ${t('卡片尺寸','Card size')}">
            <option value="s" ${selected(look[1]==='s')}>${t('小号','Small')}</option>
            <option value="m" ${selected(look[1]==='m')}>${t('标准','Standard')}</option>
            <option value="l" ${selected(look[1]==='l')}>${t('大号','Large')}</option>
          </select>
        </div>
        <div class="reorder">
          <label><input type="checkbox" data-edit="readOnly" ${readOnly?'checked':''} ${disabled(!fields[field].write)}>${t('仅查看','View only')}</label>
          <button data-edit="earlier" title="${up}" ${disabled(i===0)}>${icon('down')}</button>
          <button data-edit="later" title="${down}" ${disabled(i===cards.length-1)}>${icon('down')}</button>
          <button data-edit="remove" title="${remove}">${icon('trash')}</button>
        </div></li>`).join('')}</ol>
      <p>${t('编辑时暂停小窗调音。移除卡片不会更改混音。','Pad controls pause while editing. Removing a card leaves your mix unchanged.')}</p>
    </div>`;
  }
  function change(el,source,kind,destination) {
    const cmd = el.dataset.edit;
    if (cmd!=='short') typing=undefined;
    if (cmd === 'undo') {
      if (history.length) state = history.pop();
      return;
    }
    const next = {flow:state.flow,cards:state.cards.slice()};
    const {cards} = next;
    const i = Number(el.closest('li')?.dataset.pos);
    function bind(id,card) {
      const fx=find(id);
      return {...card,id,ref:id,...(fx ? {fx} : {})};
    }
    function add(id,field) {
      if (cards.length < 8 && !duplicate(id,field)) cards.push(bind(id,{field,readOnly:!fields[field].write}));
    }
    if (Number.isInteger(destination)) {
      if (i===destination || !cards[i] || !cards[destination]) return;
      cards.splice(destination,0,cards.splice(i,1)[0]);
    }
    else if (cmd === 'add') {
      if (!canAdd()) return;
      add(source,kind);
    }
    else if (cmd === 'stars') starred.forEach(r=>add(r.id,'mute'));
    else if (el.id === 'flow') next.flow = el.value;
    else if (cmd === 'remove') cards.splice(i,1);
    else if (cmd === 'earlier' || cmd === 'later') {
      const j = i+(cmd === 'earlier' ? -1 : 1);
      [cards[i],cards[j]] = [cards[j],cards[i]];
    } else if (cmd === 'bind') {
      if (!duplicate(el.value,cards[i].field)) {
        const old=cards[i];
        // A display alias for the old target must not label its replacement.
        cards[i] = bind(el.value,{...old,look:old.look ? ['',old.look[1]] : undefined});
      }
    } else if (cmd==='short' || cmd==='size') {
      const [title,size]=cards[i].look ?? ['','m'];
      cards[i]={...cards[i],look:cmd==='short' ? [el.value,size] : [title,el.value]};
    } else if (cmd === 'readOnly') cards[i] = {...cards[i],readOnly:el.checked};
    if (JSON.stringify(next) === JSON.stringify(state)) return t('已添加此控件','Already in this layout');
    if (cmd!=='short' || typing!==i) {
      if (history.length === 12) history.shift();
      history.push(state);
    }
    if (cmd==='short') typing=i;
    state = next;
  }
  function save() {
    return {flow:state.flow,cards:state.cards.map(encodeCard)};
  }
  const valid=()=>state.cards.every(card=>!card.look || validLook(card.look));
  return {render,filter,choose,change,save,valid,canAdd,canUndo:()=>history.length>0};
}
