// SPDX-License-Identifier: AGPL-3.0-only
import { channels } from '../../packages/routes/mix.mjs';
import { catalog, compileGraph, rackPlan } from '../../packages/routes/workflow.mjs';
import { btn, icon, name, tag } from '../console/ui.mjs';
import { panel as form } from './view.mjs';

export const stripMessages = {
  stripTitle:['通道布局','Channel layout'], stripTool:['布局','Layout'],
  stripCompatibility:['旧版兼容性检查','Legacy compatibility checks'],
  stripLegacy:['仅本次切换到旧版效果窗','Use legacy FX window for this session'],
  stripDensity:['调音台间距','Mixer spacing'], stripRoomy:['宽松','Roomy'], stripCompact:['紧凑','Compact'],
  stripAssigned:['仅看已分配','Assigned only'], stripAll:['全部显示','Show all'],
  stripEmpty:['没有可见的通道','No channels in view'], stripPair:['显示至少一路输入和一路输出，才能在图上接线。','Show an input and an output to patch a cable.'],
  stripHelp:['调音台和节点图同步显示。隐藏不影响声音、接线或快捷键。固定的通道即使未分配也会保留。',
    'Mixer and graph share visibility. Hiding keeps audio, routing and shortcuts intact. Pin a channel to keep it visible without a source.'],
  stripSave:['按通道位置保存在本机，同布局的场景共用。','Saved locally by slot for scenes with the same layout.'],
  stripTrial:['试运行的通道选择仅在本次试运行生效。','Channel choices in a test apply only until it ends.'],
  stripTemporary:['无法保存，本次设置暂时生效。','Storage unavailable. Changes are temporary.'],
  stripHide:['在两个视图中隐藏','Hide in both views'], stripPin:['固定显示','Keep visible'], stripUnpin:['取消固定','Unpin'],
  stripHidden:['已隐藏','hidden'], stripInUse:['已分配','assigned'],
  stripMixer:['在调音台中查看','Show in mixer'], stripDone:['完成','Done'],
  stripGraph:['在节点图中定位','Locate in graph'], stripParallel:['并联','Parallel'], stripBypassed:['已旁路','Bypassed'],
  stripBlocked:['无信号通路','No signal path'], stripDirect:['直通','Direct']
};

// A layout contains only slot ids, never a source, alias, key or audio setting.
// Probes and rehearsals use a temporary copy independent of the real layout.
const key = 'fw.studio.strips.v1';
function read(slot) {
  try {
    const value = localStorage.getItem(slot);
    if (value && value.length <= 1024) return JSON.parse(value);
  } catch { /* Storage may be disabled. */ }
}
function preferences(raw,items) {
  const valid = key => new Set(items.filter(item=>Array.isArray(raw?.[key]) && raw[key].includes(item.id)).map(item=>item.id));
  return {assigned:raw?.assigned===true, hidden:valid('hidden'), pinned:valid('pinned')};
}

// Use the compiled signal path. Notes, idle islands and bypassed processors
// must not appear as active effects. Shared stages are printed only once.
export function stripChain(graph,lang,t,ops=compileGraph(graph)) {
  if (graph.bypass && !graph.feed) return t('stripBypassed');
  if (!ops.length) return t('stripDirect');
  if (ops[0][0]==='silence') return t('stripBlocked');
  const names = ops.map(([kind])=>catalog[kind].label[lang==='zh'?0:1]);
  const parallel = ops.some(([kind,,,a,b])=>kind==='mix' && a>-60 && b>-60);
  return parallel ? t('stripParallel') + ' · ' + names.join(' · ') : names.join(' → ');
}

export function stripView({model,panel,show,close,render}) {
  let classic = false, pending;
  const branches=new Map();
  let compact = read(key) === 'compact';
  let layout, prefs, owner, lastSelection, focus, storageFailed;
  const visible = new Set();
  const reveal = new Set();
  const active = () => !model.live && !!model.mix;
  const items = () => channels(model.mix);
  const find = id => items().find(item=>item.id===id);

  function refresh() {
    if (!active()) return;
    const mix = model.mix;
    branches.clear();
    if (Object.values(mix.racks || {}).some(g=>g.feed)) {
      for (const [input,bus,ops] of rackPlan(mix)) {
        const id=mix.edges[input*mix.buses.length+bus]?.id;
        if (mix.racks[id]?.feed) branches.set(id,ops);
      }
    }
    if (owner !== model.positions) {
      if (panel.open && panel.dataset.form==='strip-layout') close();
      owner = model.positions;
      layout = key + '.' + (mix.layout || 'custom') + '.' + mix.inputs.length + '.' + mix.buses.length;
      const saved=mix.probe ? null : read(layout);
      const carried=!saved && pending?.owner===owner;
      prefs = preferences(carried?pending.prefs:saved,items());
      pending=null;
      if (carried && !mix.probe) {
        try { localStorage.setItem(layout,JSON.stringify({assigned:prefs.assigned,hidden:[...prefs.hidden],pinned:[...prefs.pinned]})); }
        catch { /* Keep local visibility for this session. */ }
      }
      lastSelection = focus = null;
      reveal.clear();
    } else if (lastSelection && model.selected !== lastSelection && find(model.selected) && !visible.has(model.selected)) {
      // A diagnostic or output summary may explicitly select a hidden source.
      reveal.clear();
      reveal.add(model.selected);
    }
    visible.clear();
    for (const item of items()) {
      const id = item.id;
      if (reveal.has(id) || prefs.pinned.has(id) ||
          (!prefs.hidden.has(id) && (!prefs.assigned || item.target))) visible.add(id);
    }
    if (!visible.has(model.selected)) model.selected = visible.values().next().value ?? null;
    lastSelection = model.selected;
    if (panel.open && panel.dataset.form==='strip-menu') close();
  }
  function save(density=false) {
    reveal.clear();
    try {
      if (density) localStorage.setItem(key,JSON.stringify(compact?'compact':'roomy'));
      else if (!model.mix.probe) localStorage.setItem(layout,JSON.stringify({
        assigned:prefs.assigned,hidden:[...prefs.hidden],pinned:[...prefs.pinned]
      }));
    } catch { storageFailed = true; }
    render();
  }
  function button() {
    const {t} = model;
    const hidden = items().filter(item=>!visible.has(item.id));
    const assigned = hidden.filter(item=>item.target).length;
    const hint = t('stripTitle') + (hidden.length ? ` · ${hidden.length} ${t('stripHidden')} · ${assigned} ${t('stripInUse')}` : '');
    const label = `<span>${t('stripTool')}</span>` + (hidden.length ? `<b>${visible.size}/${items().length}</b>` : '');
    return btn('strip-layout','deck',hint,label,`aria-haspopup="dialog" data-filtered="${assigned?'assigned':hidden.length?'yes':'no'}"`);
  }
  function open() {
    if (!active()) return;
    const {t,mix} = model;
    const bank = (title,rows) => `<section class="strip-list">
      <h3>${t(title)}<span>${rows.filter(item=>visible.has(item.id)).length} / ${rows.length}</span></h3>
      ${rows.map(item=>{
        const pinned=prefs.pinned.has(item.id);
        return `<div data-role="${item.role}" data-visible="${visible.has(item.id)}">
          <label><input type="checkbox" data-strip="${item.id}" ${visible.has(item.id)?'checked':''}>
            <b>${tag(item)}</b><span dir="auto" title="${name(item,t)}">${name(item,t)}</span>
            ${item.target?`<i class="dot" title="${t('stripInUse')}"></i>`:''}</label>
          ${btn('strip-pin','pin',t(pinned?'stripUnpin':'stripPin')+' · '+tag(item),'',`data-id="${item.id}" aria-pressed="${pinned}"`)}
        </div>`;
      }).join('')}</section>`;
    const density = (label,mode,tight) => `<button class="tool" data-action="strip-density" data-id="${mode}"
        aria-pressed="${compact===tight}">${icon(tight?'deck':'mixer',16)}${t(label)}</button>`;
    show('strip-layout',form(t('stripTitle'),t,`
      <div class="strip-options">
        <div class="strip-spacing" role="group" aria-label="${t('stripDensity')}">
          ${density('stripRoomy','roomy',false)}${density('stripCompact','compact',true)}
        </div>
        <button data-action="strip-assigned" aria-pressed="${prefs.assigned}">${t('stripAssigned')}</button>
        <button data-action="strip-all">${t('stripAll')}</button>
      </div>
      <p>${t('stripHelp')}</p>
      <div class="strip-banks">${bank('inputs',mix.inputs)}${bank('buses',mix.buses)}</div>
      <details class="strip-compatibility" ${classic?'open':''}><summary>${t('stripCompatibility')}</summary>
        <button type="button" data-action="strip-classic" aria-pressed="${classic}">${t('stripLegacy')}</button>
      </details>`,
      `<small class="push" role="status">${t(storageFailed?'stripTemporary':mix.probe?'stripTrial':'stripSave')}</small>
       <button class="primary" data-action="cancel-panel">${t('stripDone')}</button>`));
  }
  function update(element,density=false) {
    const top=panel.scrollTop;
    save(density);
    open();
    panel.scrollTop=top;
    const {strip,action,id}=element.dataset;
    const target = strip ? `[data-strip="${strip}"]` : `[data-action="${action}"]` + (id?`[data-id="${id}"]`:'');
    panel.querySelector(target)?.focus({preventScroll:true});
  }

  function hide(id) {
    if (!active() || !find(id)) return;
    prefs.pinned.delete(id);
    prefs.hidden.add(id);
    save();
    document.querySelector('#bar [data-action=strip-layout]')?.focus({preventScroll:true});
  }
  function pin(id) {
    prefs.hidden.delete(id);
    if (prefs.pinned.has(id)) prefs.pinned.delete(id);
    else prefs.pinned.add(id);
  }

  panel.addEventListener('change',event=>{
    if (!active() || !panel.open || panel.dataset.form!=='strip-layout') return;
    const box=event.target, id=box.dataset.strip;
    if (!id || !find(id)) return;
    if (box.checked) {
      prefs.hidden.delete(id);
      if (prefs.assigned && !find(id).target) prefs.pinned.add(id);
    } else {
      prefs.hidden.add(id);
      prefs.pinned.delete(id);
    }
    update(box);
  });
  document.addEventListener('contextmenu',event=>{
    if (!active() || document.querySelector('dialog[open]')) return;
    const strip=event.target.closest('.desk .strip');
    if (!strip) return;
    event.preventDefault();
    const id=strip.dataset.id, {t}=model;
    const row=find(id);
    if (!row) return;
    const pinText=t(prefs.pinned.has(id)?'stripUnpin':'stripPin');
    const target = event.target.closest('.send-pad')?.dataset.id || id;
    show('strip-menu',form(`${tag(row)} · ${name(row,t)}`,t,
      btn('strip-graph','graph',t('stripGraph'),t('stripGraph'),`data-id="${target}"`) +
      btn('strip-pin','pin',pinText,pinText,`data-id="${id}"`) +
      btn('strip-hide','minus',t('stripHide'),t('stripHide'),`data-id="${id}"`) +
      btn('strip-layout','deck',t('stripTitle'),t('stripTitle'))));
    const rect=strip.getBoundingClientRect();
    const x=event.clientX || rect.left, y=event.clientY || rect.top;
    panel.style.setProperty('--menu-x',Math.max(8,Math.min(x,innerWidth-panel.offsetWidth-8))+'px');
    panel.style.setProperty('--menu-y',Math.max(8,Math.min(y,innerHeight-panel.offsetHeight-8))+'px');
    panel.querySelector('[data-action="strip-graph"]').focus();
  });
  panel.addEventListener('click',event=>{
    if (panel.dataset.form==='strip-menu' && event.target===panel) close();
  });

  function locate(id,view) {
    if (!active()) return false;
    const edge=model.mix.edges.find(edge=>edge.id===id);
    const selected=edge?.sourceNode ?? id;
    if (!find(selected)) return false;
    reveal.clear();
    reveal.add(selected);
    if (edge) reveal.add(edge.destinationNode);
    model.view=view;
    model.selected=lastSelection=selected;
    focus=view==='graph'?id:null;
    document.body.classList.remove('inspecting');
    render();
    if (view==='mixer') {
      const strip=document.querySelector('.desk .strip.selected');
      const target=edge?strip.querySelector(`.send-pad[data-id="${id}"]`):strip;
      strip.scrollIntoView({block:'nearest',inline:'center'});
      target?.classList.add('strip-located');
      // A repeated Enter/Space must not toggle a send on arrival.
      strip.querySelector('.strip-head')?.focus({preventScroll:true});
      if (edge) {
        const row=document.querySelector(`.details [data-strip-send="${id}"]`);
        if (row) {
          row.classList.add('strip-located');
          const area=row.closest('.inspector');
          area.scrollTop+=row.getBoundingClientRect().top-area.getBoundingClientRect().top-area.clientHeight/2+row.offsetHeight/2;
        }
      }
    }
    return true;
  }
  function jump(id,title) {
    const label=model.t('stripGraph') + ' · ' + title;
    return `<button type="button" class="strip-jump" data-action="strip-graph" data-id="${id}"
      aria-label="${label}" title="${label}">${icon('graph',15)}</button>`;
  }
  function summary(id) {
    const graph=model.mix.racks?.[id];
    if (!graph) return '';
    return `<small class="strip-chain">${icon('graph',13)}<span>${stripChain(graph,model.lang,model.t,branches.get(id))}</span></small>`;
  }
  function handle(action,id,button) {
    if (!active() || !action.startsWith('strip-')) return false;
    const menu=panel.open && panel.dataset.form==='strip-menu';
    if (menu) close();
    switch (action) {
      case 'strip-layout': open(); break;
      case 'strip-graph': locate(id,'graph'); break;
      case 'strip-mixer': locate(id,'mixer'); break;
      case 'strip-hide': hide(id); break;
      case 'strip-pin':
        if (find(id)) {
          pin(id);
          if (menu) save();
          else update(button);
        }
        break;
      case 'strip-all': case 'strip-assigned':
        prefs.assigned=action==='strip-assigned' && !prefs.assigned;
        prefs.hidden.clear();
        update(button);
        break;
      case 'strip-classic':
        classic=!classic;
        render();
        open();
        break;
      case 'strip-density':
        compact=id==='compact';
        update(button,true);
        break;
      default: return false;
    }
    return true;
  }
  return {
    button, refresh, open, hide, handle, jump, summary,
    carry(positions,next) {
      if (owner===model.positions && prefs && !next.probe && (prefs.assigned || prefs.hidden.size || items().some(i=>i.target)))
        pending={owner:positions,prefs:{assigned:prefs.assigned,hidden:[...prefs.hidden],pinned:[...prefs.pinned]}};
    },
    get classic() { return classic; },
    get compact() { return compact; },
    visible:id=>visible.has(id),
    takeFocus() { const target=focus; focus=null; return target; },
    showMixer:id=>locate(id,'mixer'), showGraph:id=>locate(id,'graph')
  };
}
