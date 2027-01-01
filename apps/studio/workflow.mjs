// SPDX-License-Identifier: AGPL-3.0-only
import { esc, icon } from '../console/ui.mjs';
import { catalog, createNode, validateGraph, compileGraph, bypassBlocked, onOutputPath, presets, makePreset, arrange,
  withRecorder, withoutRecorder, editGraph, sameGraph, processorId } from '../../packages/routes/workflow.mjs';
import { editCanvas } from './canvas-edit.mjs';
import { patchMenu } from './patch-menu.mjs';
import { isBand, padMarkup, paintPad, padPoint } from './curves.mjs';

const W = 200, H = 128;
const clamp = (n,min,max)=>Math.max(min,Math.min(max,n));
// Integer-percent domain for the .wf-zoom reset/readout editor, matching
// the 0.025..2.2 clamp inside zoom() below. Parsing rejects, never clamps:
// a typo ("2", "221", "loud") returns null so the editor restores the
// previous scale instead of silently moving to a limit.
export function parseWorkflowZoomPercent(raw) {
  const text = String(raw ?? '').trim();
  if (!/^[+-]?\d+%?$/.test(text)) return null;
  const value = Number.parseInt(text, 10);
  if (!Number.isFinite(value) || value < 3 || value > 220) return null;
  return value;
}
const coordinate = n=>clamp(Math.round(n),-4096,8192);
const ordinary = node=>node && !['source','output','note','mix','recorder'].includes(node.kind);
const ports = node=>node.kind === 'mix' ? [0,1] : ['source','note','recorder'].includes(node.kind) ? [] : [0];
const linkId = link=>link.to+':'+link.port;
const nodeIn = (graph,id)=>graph.nodes.find(n=>n.id===id);
const inputOf = (graph,id,port=0)=>graph.links.find(l=>l.to===id && l.port===port);
const outputsOf = (graph,id)=>graph.links.filter(l=>l.from===id);
const notes = ['amber','mint','rose','blue'];
const groups = {
  level:['增益与声像','Gain & pan'], tone:['音色','Tone'], dynamics:['动态','Dynamics'],
  space:['空间','Space'], utility:['工具','Tools'], mix:['分支与混合','Routing']
};
const curves = {
  tone:'M2 17h4c4 0 4-11 8-11h8', level:'M3 18 21 6M7 7v6m-3-3h6m4 6h6',
  dynamics:'M3 20 13 9l8-3M4 5h6m-3-3v6', space:'M3 8v8m5-13v18m5-15v12m5-10v8m4-6v4',
  utility:'M3 12h5l4-8 4 16 3-8h3', mix:'M3 5h3c7 0 5 7 12 7h3M3 19h3c7 0 5-7 12-7',
  note:'M4 3h16v12l-6 6H4zM14 21v-6h6M8 8h8m-8 4h4',
  recorder:'M12 2a10 10 0 1 0 0 20 10 10 0 1 0 0-20M12 8a4 4 0 1 0 0 8 4 4 0 1 0 0-8',
  power:'M12 3v9m-5-6a8.5 8.5 0 1 0 10 0', search:'M17 10a7 7 0 1 1-14 0 7 7 0 0 1 14 0zm-2 5 6 6',
  panel:'M3 4h18v16H3zM14 4v16', left:'M20 12H4m6-6-6 6 6 6', right:'M4 12h16m-6-6 6 6-6 6'
};
function glyph(kind,size=17) {
  if (!Object.hasOwn(curves,kind)) return icon(kind,size);
  return `<svg aria-hidden="true" width="${size}" height="${size}" viewBox="0 0 24 24" fill="none" stroke="currentColor"
    stroke-width="1.8" stroke-linejoin="round" stroke-linecap="round"><path d="${curves[kind]}"/></svg>`;
}
function point(node,port) {
  return {x:node.x+(port==='out'?W:0),y:node.y+(node.kind==='mix' && port!=='out' ? (port===0 ? 65 : 100) : 82)};
}
function path(a,b) {
  const d = clamp(Math.abs(b.x-a.x)*0.5,44,400);
  return `M${a.x},${a.y} C${a.x+d},${a.y} ${b.x-d},${b.y} ${b.x},${b.y}`;
}
function place(graph,pos) {
  const x = coordinate(pos.x);
  for (let i=0; i<=2*graph.nodes.length; i++) {
    const y = coordinate(pos.y + Math.ceil(i/2)*(i%2?1:-1)*(H+26));
    if (graph.nodes.every(n=>Math.abs(n.x-x)>=W+14 || Math.abs(n.y-y)>=H+14)) return {x,y};
  }
  return {x,y:coordinate(pos.y)};
}
export function positionRecorder(next,prior) {
  const output=nodeIn(next,'out');
  const position=prior && prior.x>=output.x+W+24 ? prior : {x:output.x+280,y:output.y};
  return withRecorder(next,place(next,position));
}
function between(graph,edge) {
  const a = nodeIn(graph,edge.from), b = nodeIn(graph,edge.to);
  // Open a gap in a tightly spaced column without rearranging the whole patch.
  if (b.x-a.x>W && b.x-a.x<2*W+88) {
    const threshold = b.x;
    for (const node of graph.nodes) if (node.kind!=='note' && node.x>=threshold) node.x = coordinate(node.x+280);
  }
  return place(graph,{x:(a.x+b.x)/2,y:(a.y+b.y)/2});
}
function acceptsSignal(node,port) {
  if (node.muted) return false;
  if (node.bypass) return port===0;
  return !['gain','mix'].includes(node.kind) || node.values[port]>-60;
}
function reachable(graph) {
  const seen = new Set(['src']);
  for (let i=0; i<graph.nodes.length; i++) {
    const size = seen.size;
    for (const edge of graph.links) {
      if (seen.has(edge.from) && acceptsSignal(nodeIn(graph,edge.to),edge.port)) seen.add(edge.to);
    }
    if (size===seen.size) break;
  }
  return seen;
}

export function mountWorkflow(root,api) {
  const zh = api.lang === 'zh';
  const tr = (cn,en)=>zh ? cn : en;
  const local = pair=>pair[zh?0:1];
  const scope = api.scopes.find(item=>item.id===api.scope);
  const listeners = new AbortController();
  const on = (el,type,fn,options={})=>el.addEventListener(type,fn,{...options,signal:listeners.signal});
  const $ = query=>root.querySelector(query);
  const control = (key,label,mark='',options='',visible=false)=>
    `<button type="button" data-wf="${key}" title="${esc(label)}" aria-label="${esc(label)}" ${options}>${mark ? glyph(mark) : ''}${visible || !mark ? esc(label) : ''}</button>`;
  const title = tr('效果工作流','FX workflow');
  const noteTitle = tr('便签','Note');
  const source = tr('输入','Source'), output = tr('输出','Output');
  const bus = scope.kind==='bus';
  const recorder = tr('录音机','Recorder');
  const start = tr('开始录音','Start recording'), stop = tr('停止录音','Stop recording');
  const name = node=>node.kind==='source' ? source : node.kind==='output' ? output :
    node.kind==='recorder' ? recorder : local(catalog[node.kind].label);
  const group = node=>node.kind==='note' ? 'note' : catalog[node.kind]?.group || node.kind;
  const byId = id=>nodeIn(graph,id);
  const selectedEdge = ()=>graph.links.find(l=>linkId(l)===edgeId);
  const option = item=>`<option value="${esc(item.id)}" ${item.id===scope.id?'selected':''}>${item.used?'● ':''}${esc(item.label)}</option>`;
  const scopeList = ['bus','send'].map(kind=>{
    const items = api.scopes.filter(item=>item.kind===kind);
    return items.length ? `<optgroup label="${kind==='bus' ? tr('总线','Buses') : tr('发送','Sends')}">${items.map(option).join('')}</optgroup>` : '';
  }).join('');
  let graph = editGraph(api.graph);
  let blocked = false;
  let selected = '', edgeId = '', gesture, armed, hover, timer;
  let tx = 0, ty = 0, scale = 1, fitted = true, zoomEditor;
  const count = ()=>graph.nodes.filter(n=>catalog[n.kind] && n.kind!=='note').length;
  const bypass = tr('旁路','Bypass');
  const muted = tr('节点静音','Node muted');
  const muteLabel = node=>node.muted ? tr('解除节点静音','Unmute node') : tr('静音节点','Mute node');
  const hint = tr('滚轮缩放 · 拖动空白平移 · 点击连线插入','Wheel to zoom · Drag to pan · Click a cable to insert');
  root.setAttribute('aria-labelledby','wf-title');
  root.dataset.recPhase = 'idle';
  root.innerHTML = `
    <div class="wf-head">
      <h2 id="wf-title">${icon('graph',21)}${title}</h2>
      <select id="wf-scope" aria-label="${tr('插入位置','Insert on')}">${scopeList}</select>
      <div class="wf-history">${control('undo',tr('撤销','Undo')+' · Ctrl+Z','undo',api.canUndo?'':'disabled')}
        ${control('redo',tr('重做','Redo')+' · Ctrl+Shift+Z','redo',api.canRedo?'':'disabled')}</div>
      <div class="wf-compare" role="group" aria-label="${tr('对比效果','Compare')}">
        ${control('dry',tr('A 原声','A Dry'))}${control('wet',tr('B 处理','B FX'))}
      </div>
      ${control('close',tr('完成','Done'),'check','class="wf-done"',true)}
    </div>
    <div class="wf-main">
      <section class="wf-library" id="wf-library">
        <div class="wf-heading"><h3>${tr('效果库','Effects')}</h3>${control('note',noteTitle,'note','',true)}</div>
        <label class="wf-query">${glyph('search')}<input type="search" id="wf-search" autocomplete="off"
          aria-label="${tr('搜索效果','Search effects')}" placeholder="${tr('搜索效果','Search effects')}"><kbd>/</kbd></label>
        <div class="wf-choice"></div>
        <div class="wf-presets">
          <label for="wf-preset">${tr('工作流模板','Templates')}</label>
          <div><select id="wf-preset">${presets.map(p=>`<option value="${esc(p.id)}">${esc(local(p.label))}</option>`).join('')}</select>
            ${control('preset',tr('套用','Apply'),'','')}</div>
          <small>${tr('替换当前工作流，可撤销。','Replaces this workflow. Undo available.')}</small>
        </div>
      </section>
      <div class="wf-stage">
        <div class="wf-canvas" tabindex="0" aria-label="${tr('效果画布','Effects canvas')}">
          <div class="wf-world">
            <svg class="wf-wires" width="1" height="1" aria-hidden="true"></svg>
            <div class="wf-nodes"></div>
          </div>
        </div>
        <div class="wf-tools">
          ${control('library',tr('效果库','Effects'),'layers','aria-controls="wf-library"',true)}
          ${control('arrange',tr('自动布局','Arrange'),'arrange')}
          ${bus ? control('recorder',recorder,'recorder','',true) : ''}
          ${control('inspect',tr('参数','Inspector'),'panel','aria-controls="wf-inspector"',true)}
        </div>
        <div class="wf-zoom">${control('out',tr('缩小','Zoom out'),'minus')}
          ${control('reset','100%')}${control('in',tr('放大','Zoom in'),'plus')}
          ${control('fit',tr('适应画布','Fit')+' · F','fit')}</div>
        <div class="wf-toast" role="status" hidden></div>
      </div>
      <section class="wf-inspector" id="wf-inspector"></section>
    </div>
    <div class="wf-foot"><strong class="wf-status"></strong><span class="wf-count"></span><small>${hint}</small></div>`;
  const canvas = $('.wf-canvas'), world = $('.wf-world'), nodes = $('.wf-nodes'), wires = $('.wf-wires');
  const inspector = $('#wf-inspector'), library = $('#wf-library'), search = $('#wf-search');
  const small = ()=>root.clientWidth<=1020;
  const floating = ()=>root.clientWidth<=900;
  // Recording transport lives in the host. The graph only contains an immutable
  // post-limiter connection. A clock tick must never replace a focused control.
  const transport = ()=>bus && api.record?.() || {};
  const busy = state=>state.active || ['selecting','opening','recording','finishing'].includes(state.phase);
  function refreshRecorder() {
    if (!bus) return;
    const present = !!byId('rec');
    const tool = $('[data-wf=recorder]');
    tool.title = present ? tr('定位录音机','Show recorder') : tr('添加录音机','Add recorder');
    const state = present ? transport() : {};
    root.dataset.recPhase = state.phase || 'idle';
    if (!present) return;
    const recording = !!state.canStop || !!busy(state);
    const label = state.label || tr('待机','Idle');
    for (const el of root.querySelectorAll('.wf-rec-time')) {
      if (el.textContent !== state.time) el.textContent = state.time || '00:00:00';
    }
    for (const el of root.querySelectorAll('.wf-rec-label')) {
      if (el.textContent!==label) el.textContent = label;
      el.title = label;
    }
    const toggle = $('[data-wf=rec-toggle]');
    toggle.disabled = recording ? !state.canStop : !state.canStart;
    toggle.title = recording ? stop : start;
    toggle.setAttribute('aria-label',toggle.title);
    toggle.classList.toggle('wf-stop',recording);
    const begin = $('[data-wf=rec-start]'), end = $('[data-wf=rec-stop]');
    if (!begin) return;
    begin.hidden = recording;
    begin.disabled = recording || !state.canStart;
    end.hidden = !recording;
    end.disabled = !state.canStop;
    $('[data-wf=delete]').disabled = recording;
    const message = $('.wf-rec-message');
    if (message.textContent!==(state.message||'')) message.textContent = state.message||'';
    message.hidden = !state.message;
  }
  on(root,'recordchange',refreshRecorder);
  function side(panel,visible) {
    if (visible && floating()) {
      if (panel===library) inspector.hidden = true;
      else library.hidden = true;
    }
    panel.hidden = !visible;
    $('[data-wf=library]').setAttribute('aria-expanded',String(!library.hidden));
    $('[data-wf=inspect]').setAttribute('aria-expanded',String(!inspector.hidden));
  }
  side(library,!small());
  side(inspector,!floating());
  on(matchMedia('(max-width:1020px)'),'change',()=>side(library,!small()));
  on(matchMedia('(max-width:900px)'),'change',()=>side(inspector,!floating()));
  function message(value) {
    const area = $('.wf-toast');
    clearTimeout(timer);
    area.hidden = !value;
    area.textContent = value;
    if (value) timer = setTimeout(()=>area.hidden=true,3600);
  }
  function palette() {
    const query = search.value.toLowerCase().trim();
    const entries = Object.entries(catalog).filter(([kind,entry])=>kind!=='note' &&
      [kind,...entry.label,...entry.hint].some(word=>word.toLowerCase().includes(query)));
    const section = Object.entries(groups).map(([key,label])=>{
      const list = entries.filter(([,item])=>item.group===key);
      if (!list.length) return '';
      return `<h4>${local(label)}</h4>${list.map(([kind,item])=>
        `<button data-wf-add="${kind}" data-tone="${key}" title="${esc(local(item.hint))}">
          <i>${glyph(key,18)}</i><span>${esc(local(item.label))}</span>${icon('plus',14)}</button>`).join('')}`;
    }).join('');
    $('.wf-choice').innerHTML = section || `<p>${tr('没有匹配的效果','No effects found')}</p>`;
  }

  function transform() {
    world.style.transform = `translate(${tx}px,${ty}px) scale(${scale})`;
    canvas.style.backgroundPosition = `${tx}px ${ty}px`;
    const pitch = scale < 0.55 ? scale*48 : scale*24;
    canvas.style.backgroundSize = `${pitch}px ${pitch}px`;
    $('[data-wf=reset]').textContent = Math.round(scale*100)+'%';
  }
  function center(node) {
    tx = canvas.clientWidth/2-(node.x+W/2)*scale;
    ty = canvas.clientHeight/2-(node.y+H/2)*scale;
    fitted = false;
    transform();
  }
  function fit() {
    const xs = graph.nodes.map(n=>n.x), ys = graph.nodes.map(n=>n.y);
    const x = Math.min(...xs), y = Math.min(...ys);
    const width = Math.max(...xs)+W-x, height = Math.max(...ys)+H-y;
    scale = clamp(Math.min((canvas.clientWidth-58)/width,(canvas.clientHeight-146)/height),0.025,1.05);
    tx = (canvas.clientWidth-width*scale)/2 - x*scale;
    ty = (canvas.clientHeight-height*scale)/2 - y*scale;
    fitted = true;
    transform();
  }
  function zoom(value,x=canvas.clientWidth/2,y=canvas.clientHeight/2) {
    const next = clamp(value,0.025,2.2);
    tx = x-(x-tx)*next/scale;
    ty = y-(y-ty)*next/scale;
    scale = next;
    fitted = false;
    transform();
  }
  // Direct percent entry on the .wf-zoom reset readout (transform() keeps
  // its text at the live percent). Click or Enter opens a text editor
  // pre-filled with that percent; only Enter commits, exactly once, through
  // the local zoom(pct / 100), re-anchored at the canvas centre like the
  // in/out steps. Enter with the unchanged value is a no-op — the reset
  // control still resets via command('reset') / zoom(1), and '0'. Esc and
  // blur restore without touching the scale; invalid or out-of-range input
  // is rejected by parseWorkflowZoomPercent, never clamped. Half-typed text
  // never reaches scale.
  function openZoomEditor() {
    if (zoomEditor) return;
    const readout = $('[data-wf=reset]');
    if (!readout) return;
    const parsed = Number.parseInt(readout.textContent, 10);
    const original = Number.isFinite(parsed) ? parsed : Math.round(scale * 100);
    const editor = (readout.ownerDocument ?? document).createElement('input');
    zoomEditor = editor;
    editor.type = 'text';
    editor.className = 'wf-zoom-editor';
    editor.dataset.wfZoomEditor = '';
    editor.inputMode = 'numeric';
    editor.autocomplete = 'off';
    editor.spellcheck = false;
    editor.setAttribute('aria-label', tr('缩放百分比','Zoom percent'));
    editor.value = String(original);
    readout.before(editor);
    const close = save => {
      if (zoomEditor !== editor) return;
      zoomEditor = null;
      const raw = editor.value;
      editor.remove();
      if (!save) { readout.focus({ preventScroll: true }); return; }
      const pct = parseWorkflowZoomPercent(raw);
      if (pct === null) { readout.focus({ preventScroll: true }); return; }
      if (pct === original) { readout.focus({ preventScroll: true }); return; }
      zoom(pct / 100);
      readout.focus({ preventScroll: true });
    };
    editor.addEventListener('keydown', event => {
      // Never commit mid-IME-composition: the candidate is not yet text.
      if (event.isComposing || event.keyCode === 229) return;
      if (event.key === 'Enter') { event.preventDefault(); event.stopPropagation(); close(true); }
      else if (event.key === 'Escape') { event.preventDefault(); event.stopPropagation(); close(false); }
    });
    editor.addEventListener('blur', () => close(false));
    editor.focus({ preventScroll: true });
    editor.select?.();
  }
  function screen(e) {
    const rect = canvas.getBoundingClientRect();
    return {x:e.clientX-rect.left,y:e.clientY-rect.top};
  }
  function logical(pos) { return {x:(pos.x-tx)/scale,y:(pos.y-ty)/scale}; }
  function display(param,value) {
    return Number(value.toFixed(5)) + (param.unit ? ' '+param.unit : '');
  }
  function nodeSummary(node) {
    if (node.kind==='recorder') return '<strong class="wf-rec-time"></strong><small class="wf-rec-label"></small>';
    if (node.kind==='source' || node.kind==='output') {
      const label = node.kind==='source' ? scope.source : scope.output;
      return `<strong dir="auto" title="${esc(label)}">${esc(label)}</strong><small>${tr('立体声','Stereo')} · L / R</small>`;
    }
    if (node.kind==='note') return `<span dir="auto">${esc(node.text || tr('点击编辑便签','Select to write a note'))}</span>`;
    if (node.muted) return `<strong>${glyph('mute',19)} ${muted}</strong>`;
    if (node.kind==='mix') return node.values.map((value,i)=>
      `<div class="wf-mix-level"><b>${i?'B':'A'}</b><strong>${esc(display(catalog.mix.params[i],value))}</strong></div>`).join('');
    const param = catalog[node.kind].params[0];
    const summary = param ? display(param,node.values[0]) : tr('立体声','Stereo');
    const band = isBand(node) && (display(catalog[node.kind].params[1],node.values[1]) +
      (node.kind==='eq' ? ' · Q '+node.values[2] : ''));
    const caption = node.bypass ? bypass : band || (param ? local(param.label) : tr('已启用','Enabled'));
    // Live gain reduction is filled in by the host from real DSP state;
    // empty until a reading arrives, and No data while unavailable.
    const reading = node.kind==='compressor' ? '<small class="wf-gr" data-gr></small>' : '';
    return `<strong>${esc(summary)}</strong><small>${esc(caption)}</small>${reading}`;
  }
  function port(node,id) {
    const sending = id==='out';
    const label = sending ? output : source+(node.kind==='mix' ? (id===0?' A':' B') : '');
    const connected = sending ? outputsOf(graph,node.id).length>0 : !!inputOf(graph,node.id,id);
    return `<button type="button" data-wf-port="${id}" class="wf-port ${connected?'linked':''}"
      aria-label="${esc(name(node)+' · '+label)}" title="${esc(label)}"></button>`;
  }
  function card(node) {
    const effect = ordinary(node) || node.kind==='mix';
    const sink = node.id==='rec';
    const mark = node.kind==='source' ? 'input' : node.kind==='output' ? 'monitor' : group(node);
    return `<article class="wf-card" data-wf-node="${node.id}" data-kind="${node.kind}" data-tone="${group(node)}"
      data-color="${esc(node.color||'amber')}" data-bypass="${!!node.bypass}" data-muted="${!!node.muted}">
      <div class="wf-node-top"><button class="wf-pick" type="button" title="${esc(name(node))}">${glyph(mark,19)}
        <strong>${esc(name(node))}</strong></button>
        ${effect ? control('node-power',bypass,'power',`aria-pressed="${!!node.bypass}"`) : ''}
        ${sink ? `<button type="button" data-wf="rec-toggle" aria-label="${start}" disabled></button>` : ''}
      </div>
      <div class="wf-body">${nodeSummary(node)}</div>
      ${ports(node).map(id=>port(node,id)).join('')}
      ${['note','output','recorder'].includes(node.kind)?'':port(node,'out')}
      ${sink || (node.id==='out' && byId('rec')) ? '<i class="wf-rec-jack" aria-hidden="true"></i>' : ''}
    </article>`;
  }
  function drawLinks() {
    const seen = reachable(graph);
    // Paint short inserts last so their plus buttons stay above long parallel sends.
    const length = link=>Math.abs(byId(link.to).x-byId(link.from).x);
    wires.innerHTML = [...graph.links].sort((a,b)=>length(b)-length(a)).map(link=>{
      const from = byId(link.from), to = byId(link.to);
      const a = point(from,'out'), b = point(to,link.port), id = linkId(link);
      const d = path(a,b);
      if (to.id==='rec') return `<path d="${d}" class="wf-rec-wire" aria-hidden="true"/>`;
      const off = !seen.has(from.id) || !acceptsSignal(to,link.port);
      const plus = Math.abs(a.x-b.x)>50 || Math.abs(a.y-b.y)>64;
      return `<g data-wf-link="${id}" data-tone="${group(from)}" class="${off?'wf-silent':''}">
        <path d="${d}" class="wf-under"/><path d="${d}" class="wf-line"/><path d="${d}" class="wf-hit"/>
        ${plus ? `<g class="wf-plus" transform="translate(${(a.x+b.x)/2} ${(a.y+b.y)/2})">
          <circle r="14"/><path d="M-5 0h10M0 -5v10"/></g>` : ''}
      </g>`;
    }).join('');
    if (graph.bypass && !blocked) {
      const d = path(point(byId('src'),'out'),point(byId('out'),0));
      wires.insertAdjacentHTML('beforeend',`<path d="${d}" class="wf-dry"/>`);
    }
    highlight();
  }
  function highlight() {
    for (const card of nodes.children) {
      const active = card.dataset.wfNode===selected;
      card.classList.toggle('wf-selected',active);
      card.querySelector('.wf-pick').setAttribute('aria-pressed',String(active));
    }
    for (const g of wires.querySelectorAll('[data-wf-link]')) {
      g.classList.toggle('wf-selected',g.dataset.wfLink===edgeId);
    }
  }
  function move(card,node) {
    card.style.transform = `translate(${node.x}px,${node.y}px)`;
  }
  function paint(keepInspector=false) {
    blocked = bypassBlocked(graph);
    root.dataset.bypass = String(graph.bypass);
    $('[data-wf=dry]').setAttribute('aria-pressed',String(graph.bypass));
    $('[data-wf=wet]').setAttribute('aria-pressed',String(!graph.bypass));
    nodes.innerHTML = graph.nodes.map(card).join('');
    graph.nodes.forEach((node,i)=>move(nodes.children[i],node));
    drawLinks();
    paintRoute();
    $('.wf-count').textContent = count() + ' / 16 ' + tr('效果','FX') + '　·　' + graph.links.length + tr(' 条连线',' cables');
    if (!keepInspector) inspect();
    else refreshRecorder();
  }
  on(root,'routechange',paintRoute);
  function paintRoute() {
    const connected = graph.bypass ? !blocked : compileGraph(graph)[0]?.[0]!=='silence';
    const status = $('.wf-status');
    status.classList.toggle('wf-warning',!scope.active || !connected);
    status.textContent = !scope.active ? tr('路由未接通','Route closed') : blocked ? tr('输出阻断','Output blocked') :
      graph.bypass ? tr('原声直通','Dry path') :
      connected ? tr('输出已连接','Output connected') : tr('未连通，输出静音','No path · Output silent');
  }

  function inlet(node,port) {
    const current = inputOf(graph,node.id,port)?.from;
    const options = graph.nodes.filter(n=>n.id!==node.id && !['note','output','recorder'].includes(n.kind));
    const label = tr('信号来源','Signal from') + (node.kind==='mix' ? (port===0?' A':' B') : '');
    return `<label class="wf-field">${label}<select data-wf-input="${port}">
      <option value="">${tr('未连接','Disconnected')}</option>
      ${options.map(n=>`<option value="${n.id}" ${current===n.id?'selected':''}>${esc(name(n))} · ${n.id}</option>`).join('')}</select></label>`;
  }
  function parameter(node,p,i) {
    const label = esc(local(p.label));
    const limits = `min="${p.min}" max="${p.max}" step="${p.step}" value="${node.values[i]}"`;
    return `<div class="wf-param">
      <label for="wf-p${i}">${label}</label>
      <div><input type="number" data-wf-number="${i}" aria-label="${label}" ${limits}><small>${esc(p.unit||'')}</small></div>
      <input type="range" id="wf-p${i}" data-wf-range="${i}" ${limits}
       aria-valuetext="${esc(display(p,node.values[i]))}" title="${tr('双击恢复默认值','Double-click for default')}">
    </div>`;
  }
  function adjacent(node,later) {
    if (!ordinary(node)) return;
    const links = outputsOf(graph,node.id);
    const id = later ? links.length===1 && links[0].to : inputOf(graph,node.id)?.from;
    const next = id && byId(id);
    if (ordinary(next) && (later || outputsOf(graph,next.id).length===1)) return next;
  }
  function parallelReady(node) {
    return ordinary(node) && !!inputOf(graph,node.id) && outputsOf(graph,node.id).length>0;
  }
  function inspect() {
    const node = byId(selected), edge = selectedEdge();
    const remove = control('delete',tr('删除','Delete'),'trash','class="wf-delete"',true);
    const heading = label=>`<div class="wf-heading"><h3>${esc(label)}</h3>${control('deselect',tr('返回概览','Overview'),'layers')}</div>`;
    if (edge) {
      inspector.innerHTML = heading(tr('选中的连线','Selected cable'))+
        `<div class="wf-endpoints">${esc(name(byId(edge.from)))} ${icon('next',15)} ${esc(name(byId(edge.to)))}</div>
        <p>${tr('从效果库选择节点，将它插入这条连线。','Choose an effect from the library to insert it on this cable.')}</p>
        ${control('insert',tr('插入效果','Insert effect'),'plus','class="wf-major"',true)}
        ${control('delete',tr('断开连接','Disconnect'),'cable','class="wf-delete"',true)}`;
    } else if (!node) {
      inspector.innerHTML = `<h3>${tr('工作流概览','Overview')}</h3>
        <p>${scope.kind==='send' ? tr('此发送独立处理，位于静音与发送增益之后、总线合并之前。',
          'This send is processed after mute and send gain, before bus summing.') :
          tr('此总线在合并后、限幅之前处理。','This bus is processed after summing, before limiting.')}</p>
        <div class="wf-index">${graph.nodes.map(n=>`<button data-wf-find="${n.id}" data-tone="${group(n)}">
          ${glyph(n.muted?'mute':n.kind==='source'?'input':n.kind==='output'?'monitor':group(n))}<span>${esc(name(n))}${n.muted?' · '+muted:''}</span><small>${n.id}</small></button>`).join('')}</div>
        <p>${tr('拖动接口或依次点击两个接口来连线。一个输出可同时送往多个节点。',
          'Drag between ports or click them in turn. An output can feed several nodes.')}</p>`;
    } else if (node.kind==='recorder') {
      inspector.innerHTML = heading(recorder)+`
        <div class="wf-rec-panel">
          <small class="wf-rec-label" role="status"></small>
          <strong class="wf-rec-time"></strong>
          <span>${tr('立体声 WAV','Stereo WAV')}</span>
          ${control('rec-start',start,'','disabled')}
          ${control('rec-stop',stop,'','disabled hidden')}
        </div>
        <p class="wf-rec-message" role="status"></p>
        <div class="wf-rec-source"><small>${tr('总线输出 · 限幅后','Bus output · Post-limiter')}</small>
          <strong dir="auto">${esc(scope.output)}</strong></div>
        <p>${tr('固定连接到此总线。添加节点或载入模板不会自动录音。',
          'Fixed to this bus. Adding the node or loading a template never starts recording.')}</p>`+remove;
    } else if (node.kind==='note') {
      inspector.innerHTML = heading(noteTitle)+`<textarea id="wf-text" aria-label="${noteTitle}" maxlength="640" rows="8"
          dir="auto" placeholder="${tr('记录这段处理的用途…','Describe this patch…')}">${esc(node.text)}</textarea>
        <div class="wf-swatches">${notes.map((color,i)=>`<button data-wf-color="${color}" data-color="${color}"
          aria-label="${zh ? ['琥珀','薄荷','玫瑰','蓝色'][i]:color}" aria-pressed="${(node.color||'amber')===color}"></button>`).join('')}</div>`+remove;
    } else {
      const def = catalog[node.kind];
      const actions = def ? `<p>${esc(local(def.hint))}</p>
        <div class="wf-order">
          ${control('bypass',bypass,'power',`aria-pressed="${node.bypass}"`,true)}
          ${control('mute',muteLabel(node),'mute',`aria-pressed="${!!node.muted}"`,true)}</div>
        ${api.pick && def.params.length ? control('panel',tr('添加到悬浮窗','Add to panel'),'plus','class="wf-major"',true) : ''}
        ${padMarkup(graph,node,tr)}
        <div class="wf-params">${def.params.map((p,i)=>parameter(node,p,i)).join('')}</div>` :
        `<p dir="auto">${esc(node.kind==='source'?scope.source:scope.output)}</p>`;
      const order = ordinary(node) ? `<div class="wf-order">
        ${control('earlier',tr('前移','Earlier'),'left',adjacent(node,false)?'':'disabled',true)}
        ${control('later',tr('后移','Later'),'right',adjacent(node,true)?'':'disabled',true)}</div>` : '';
      const branch = parallelReady(node) ? control('parallel',tr('并行混合原声','Parallel dry / wet'),'mix','class="wf-major"',true) : '';
      inspector.innerHTML = heading(name(node)) + actions + ports(node).map(p=>inlet(node,p)).join('') + order + branch + (def ? remove : '');
      for (const range of inspector.querySelectorAll('[data-wf-range]')) colorRange(range);
      paintPad($('.wf-pad'),graph,node);
    }
    inspector.scrollTop = 0;
    refreshRecorder();
  }
  function colorRange(input) {
    const amount = (Number(input.value)-Number(input.min))/(Number(input.max)-Number(input.min));
    input.style.setProperty('--wf-fill',(amount*100)+'%');
  }

  function select(id='',edge='') {
    selected = id;
    edgeId = edge;
    highlight();
    inspect();
  }
  function commit(next,id=selected,keep=false) {
    unplug();
    try { validateGraph(next); }
    catch {
      paint();
      message(tr('无法保存。请检查环路、参数和节点数量。','Check for cycles, invalid settings or too many nodes.'));
      return false;
    }
    if (sameGraph(next,graph)) return true;
    if (!api.save(editGraph(next),scope.id)) {
      paint();
      message(tr('未应用改动，请检查工作流容量。','Edit not applied. Check the workflow limits.'));
      return false;
    }
    graph = next;
    edgeId = '';
    selected = id;
    $('[data-wf=undo]').disabled = false;
    $('[data-wf=redo]').disabled = true;
    message('');
    paint(keep);
    return true;
  }
  function editNode(id,fn,keep=false) {
    const next = editGraph(graph);
    fn(nodeIn(next,id));
    commit(next,id,keep);
  }
  function toggle(node,field) {
    if (!node || !catalog[node.kind] || node.kind==='note') return;
    const cmd = field==='mute' ? (node.muted?'unmute':'mute') : (node.bypass?'enable':'bypass');
    commit(editCanvas(graph,cmd,[node.id]),node.id);
  }
  function add(kind,at) {
    if (!Object.hasOwn(catalog,kind)) return;
    const next = editGraph(graph);
    const note = kind==='note';
    const anchor = byId(selected);
    const right = outputsOf(graph,selected).filter(edge=>edge.to!=='rec');
    const canSend = anchor && !['output','recorder','note'].includes(anchor.kind);
    const splice = note || at ? null : selectedEdge() ||
      (right.length===1 ? right[0] : canSend ? null : inputOf(graph,'out'));
    const mid = at || logical({x:canvas.clientWidth/2,y:canvas.clientHeight/2});
    const pos = splice ? between(next,splice) : place(next,{x:mid.x-W/2,y:mid.y-H/2});
    const node = createNode(next,kind,pos.x,pos.y);
    next.nodes.push(node);
    if (splice) {
      const cable = inputOf(next,splice.to,splice.port);
      next.links.push({from:cable.from,to:node.id,port:0});
      cable.from = node.id;
    } else if (!note && !at && canSend) {
      next.links.push({from:anchor.id,to:node.id,port:0});
    }
    if (!commit(next,node.id)) return;
    if (small()) side(library,false);
    if (note || !floating()) side(inspector,true);
    fit();
    if (note) $('#wf-text').focus();
  }
  function remove() {
    const node = byId(selected), edge = selectedEdge();
    if (node?.id==='rec') {
      const state = transport();
      if (bus && !busy(state) && !state.canStop && commit(withoutRecorder(graph),'')) fit();
      return;
    }
    const next = editGraph(graph);
    if (edge) next.links = next.links.filter(link=>linkId(link)!==edgeId);
    else if (node && catalog[node.kind]) {
      // Removing an insert reconnects its previous input to every destination.
      // As with bypass, a mixer falls back to its A input.
      const from = inputOf(next,selected)?.from;
      next.nodes = next.nodes.filter(n=>n.id!==selected);
      next.links = next.links.filter(l=>l.to!==selected && (l.from!==selected || from));
      for (const link of next.links) if (link.from===selected) link.from = from;
    } else return;
    if (onOutputPath(graph,[edge?.to ?? selected])) next.guardBypass = true;
    commit(next,'');
  }
  function parallel(node) {
    if (!parallelReady(node)) return;
    const next = editGraph(graph);
    const after = outputsOf(next,node.id);
    const pos = between(next,after[0]);
    const mixer = createNode(next,'mix',pos.x,pos.y);
    // Leave a clear lane for the dry path, keeping the user's other nodes in place.
    const wet = nodeIn(next,node.id);
    const others = {nodes:next.nodes.filter(n=>n!==wet)};
    Object.assign(wet,place(others,{x:wet.x,y:wet.y+208}));
    next.nodes.push(mixer);
    for (const edge of after) edge.from = mixer.id;
    next.links.push({from:inputOf(next,node.id).from,to:mixer.id,port:0},{from:node.id,to:mixer.id,port:1});
    if (commit(next,mixer.id)) fit();
  }
  function reorder(node,later) {
    const neighbor = adjacent(node,later);
    if (!neighbor) return;
    const next = editGraph(graph);
    const swap = id=>id===node.id ? neighbor.id : id===neighbor.id ? node.id : id;
    for (const edge of next.links) {
      edge.from = swap(edge.from);
      edge.to = swap(edge.to);
    }
    for (const n of next.nodes) {
      const before = byId(swap(n.id));
      n.x = before.x;
      n.y = before.y;
    }
    commit(next);
  }
  function connect(from,to,port) {
    if (to==='rec' || from==='out' || from==='rec') return;
    const next = editGraph(graph);
    next.links = next.links.filter(l=>l.to!==to || l.port!==port);
    if (from) next.links.push({from,to,port});
    if (onOutputPath(graph,[to])) next.guardBypass = true;
    commit(next,to);
  }
  function parameterEdit(input,save,reset=false) {
    const i = Number(input.dataset.wfRange ?? input.dataset.wfNumber);
    const node = byId(selected);
    const p = catalog[node.kind].params[i];
    const range = $(`[data-wf-range="${i}"]`), number = $(`[data-wf-number="${i}"]`);
    const numeric = input.valueAsNumber;
    if (!save && input===number && !input.validity.valid) return;
    range.value = reset ? p.initial : Number.isFinite(numeric) ? numeric : node.values[i];
    const value = range.valueAsNumber;
    if (input===range || save) number.value = value;
    range.setAttribute('aria-valuetext',display(p,value));
    colorRange(range);
    const preview = {...node,values:node.values.with(i,value)};
    paintPad($('.wf-pad'),graph,preview);
    if (save) editNode(selected,n=>{ n.values[i]=value; },true);
  }
  // Single sync point for pad drags and arrow keys: range, number input,
  // aria-valuetext, fill and the pad readout all update together, so the
  // inspector never shows a stale value for the two pad params.
  function padPreview(values,save) {
    const node = byId(selected);
    for (let i=0;i<2;i++) {
      const range = $(`[data-wf-range="${i}"]`);
      range.value = $(`[data-wf-number="${i}"]`).value = values[i];
      range.setAttribute('aria-valuetext',display(catalog[node.kind].params[i],values[i]));
      colorRange(range);
    }
    paintPad($('.wf-pad'),graph,{...node,values});
    if (save) editNode(selected,n=>{n.values=values;},true);
  }
  function dragPad(e) {
    const box = gesture.pad.getBoundingClientRect();
    const x = (e.clientX-gesture.dx-box.left)/box.width;
    const y = (e.clientY-gesture.dy-box.top)/box.height;
    gesture.values = padPoint(byId(selected),x,y);
    padPreview(gesture.values,false);
  }
  on(inspector,'pointerdown',e=>{
    const pad = e.target.closest('.wf-pad');
    if (!pad || gesture || e.button) return;
    e.preventDefault();
    unplug();
    pad.focus({preventScroll:true});
    const handle = e.target.closest('[data-wf-handle]');
    if (handle && handle.dataset.wfHandle!==selected) select(handle.dataset.wfHandle);
    const current = $('.wf-pad');
    current.focus({preventScroll:true});
    const dot = current.querySelector('[data-picked=true]').getBoundingClientRect();
    gesture = {pointer:e.pointerId,pad:current,dx:handle ? e.clientX-dot.left-dot.width/2 : 0,
      dy:handle ? e.clientY-dot.top-dot.height/2 : 0};
    current.setPointerCapture(e.pointerId);
    if (!handle) dragPad(e);
  });
  on(inspector,'pointermove',e=>{
    if (gesture?.pad && gesture.pointer===e.pointerId) dragPad(e);
  });
  on(inspector,'pointerup',e=>{
    if (gesture?.pad && gesture.pointer===e.pointerId) {
      const {values} = release();
      if (values) padPreview(values,true);
    }
  });
  on(inspector,'lostpointercapture',e=>{
    if (gesture?.pad && gesture.pointer===e.pointerId) abortGesture();
  });
  on(root,'input',event=>{
    const field = event.target;
    if (field===search) palette();
    if (field.matches('[data-wf-range],[data-wf-number]')) parameterEdit(field,false);
  });
  on(root,'change',event=>{
    const field = event.target;
    if (field.id==='wf-scope') return api.select(field.value);
    if (field.id==='wf-text') editNode(selected,n=>{ n.text=field.value; },true);
    if (field.matches('[data-wf-input]')) connect(field.value,selected,Number(field.dataset.wfInput));
    if (field.matches('[data-wf-range],[data-wf-number]')) parameterEdit(field,true);
  });
  on(inspector,'dblclick',event=>{
    if (event.target.matches('[data-wf-range]')) parameterEdit(event.target,true,true);
  });
  function libraryFocus() {
    side(library,true);
    search.focus();
    search.select();
  }
  function chooseNode(id,locate=false) {
    unplug();
    select(id);
    if (id) {
      side(inspector,true);
      if (locate) center(byId(id));
    }
  }
  api.busy=()=>{
    if (gesture || armed) return true;
    const active=document.activeElement;
    if (!inspector.contains(active)) return false;
    const node=byId(selected);
    if (active.id==='wf-text') return active.value!==node?.text;
    const i=active.dataset.wfNumber ?? active.dataset.wfRange;
    return i!==undefined && active.valueAsNumber!==node?.values?.[i];
  };
  api.reveal=target=>{
    const node=byId(target.node);
    if (!node || target.scope!==scope.id || processorId(node)!==target.id ||
        node.kind!==target.kind || !catalog[node.kind].params[target.index]) return false;
    if (small()) side(library,false);
    scale=Math.max(scale,.8);
    chooseNode(node.id,true);
    if (floating()) { tx-=inspector.offsetWidth/2; transform(); }
    const input=inspector.querySelector('[data-wf-number="'+target.index+'"]');
    const item=input.closest('.wf-param');
    item.tabIndex=-1;
    item.setAttribute('role','group');
    item.setAttribute('aria-label',name(node)+' · '+input.getAttribute('aria-label'));
    item.scrollIntoView({block:'nearest',inline:'nearest'});
    // Land on the group. Arrow keys should not adjust a live knob on arrival.
    item.focus({preventScroll:true});
    return true;
  };
  const attachRecorder=next=>positionRecorder(next,byId('rec'));
  function recordControl(key) {
    if (!bus) return;
    if (key==='recorder') {
      const exists = !!byId('rec');
      if (!exists && !commit(attachRecorder(graph),'rec')) return;
      if (small()) side(library,false);
      chooseNode('rec',exists || floating());
      if (!exists && !floating()) fit();
      return;
    }
    if (!byId('rec')) return;
    const state = transport();
    if (key!=='rec-start' && state.canStop) api.stopRecord();
    else if (key!=='rec-stop' && state.canStart && !busy(state)) api.startRecord();
  }
  function command(key) {
    const node = byId(selected);
    switch (key) {
      case 'undo': if (!$('[data-wf=undo]').disabled) api.undo(); break;
      case 'redo': if (!$('[data-wf=redo]').disabled) api.redo(); break;
      case 'close': api.close(); break;
      case 'recorder': case 'rec-start': case 'rec-stop': case 'rec-toggle': recordControl(key); break;
      case 'dry': commit({...graph,bypass:true,guardBypass:true}); break;
      case 'wet': commit({...graph,bypass:false}); break;
      case 'library': side(library,library.hidden); break;
      case 'inspect': side(inspector,inspector.hidden); break;
      case 'insert': libraryFocus(); break;
      case 'fit': fit(); break;
      case 'in': zoom(scale*1.18); break;
      case 'out': zoom(scale/1.18); break;
      case 'reset': zoom(1); break;
      case 'arrange': if (commit(arrange(graph))) fit(); break;
      case 'preset': {
        const next = makePreset($('#wf-preset').value);
        if (commit(bus && byId('rec') ? attachRecorder(next) : next,'')) {
          const bands = graph.nodes.filter(isBand);
          chooseNode(bands.length>=3 ? bands[Math.floor((bands.length-1)/2)].id : '');
          if (small()) side(library,false);
          fit();
        }
        break;
      }
      case 'note': add('note'); break;
      case 'panel':
        if (!api.pick?.(node)) message(tr('请先核对当前通道和效果节点。','Check channel assignments and the current processor.'));
        break;
      case 'bypass': case 'mute': toggle(node,key); break;
      case 'deselect': select(); break;
      case 'delete': remove(); break;
      case 'parallel': parallel(node); break;
      case 'earlier': case 'later': reorder(node,key==='later'); break;
    }
  }

  // Mouse, pen and keyboard all resolve a pair of ports through connect().
  // Dropping in empty space never removes an existing connection.
  function address(port) {
    const id = port.closest('[data-wf-node]').dataset.wfNode;
    const value = port.dataset.wfPort;
    return {id,port:value==='out' ? value : Number(value),el:port};
  }
  function unplug() {
    armed?.el.classList.remove('wf-armed');
    hover?.classList.remove('wf-target');
    armed = hover = null;
    $('.wf-ghost')?.remove();
    $('.wf-foot small').textContent = hint;
  }
  function arm(el) {
    unplug();
    armed = address(el);
    el.classList.add('wf-armed');
    $('.wf-foot small').textContent = tr('选择另一端接口 · Esc 取消','Choose the other port · Esc cancels');
    const line = document.createElementNS('http://www.w3.org/2000/svg','path');
    line.classList.add('wf-ghost');
    wires.append(line);
  }
  function endWire(el) {
    const other = el && address(el);
    const a = armed;
    unplug();
    if (!a || !other || a.id===other.id || (a.port==='out')===(other.port==='out')) return;
    const [src,dst] = a.port==='out' ? [a,other] : [other,a];
    connect(src.id,dst.id,dst.port);
  }
  function pickPort(el) {
    if (armed?.el===el) unplug();
    else if (armed && (armed.port==='out')!==(el.dataset.wfPort==='out')) endWire(el);
    else arm(el);
  }
  function portAt(e) {
    const el = document.elementFromPoint(e.clientX,e.clientY)?.closest('[data-wf-port]');
    return el && nodes.contains(el) ? el : null;
  }
  function ghost(e) {
    const el = portAt(e);
    const target = el && address(el);
    const ok = target && target.id!==armed.id && (target.port==='out')!==(armed.port==='out');
    hover?.classList.remove('wf-target');
    hover = ok ? el : null;
    hover?.classList.add('wf-target');
    const a = point(byId(armed.id),armed.port);
    const b = ok ? point(byId(target.id),target.port) : logical(screen(e));
    $('.wf-ghost').setAttribute('d',armed.port==='out' ? path(a,b) : path(b,a));
  }
  function release() {
    const g = gesture;
    gesture = null;
    const target = g?.pad || canvas;
    if (g && target.hasPointerCapture(g.pointer)) target.releasePointerCapture(g.pointer);
    canvas.classList.remove('wf-panning');
    return g;
  }
  function abortGesture() {
    const g = release();
    unplug();
    if (g?.original) { graph = g.original; paint(); }
    if (g?.pad) padPreview(byId(selected).values,false);
  }
  const menu=patchMenu(canvas,zh);
  api.enter=({kind,node}={})=>{
    if (node && byId(node)) {
      if (small()) side(library,false);
      scale=Math.max(scale,.8);
      chooseNode(node,true);
    }
    if (kind) {
      add(kind);
      if (selected) chooseNode(selected,true);
    }
  };
  function context(e) {
    if (gesture || armed) { e.preventDefault(); return; }
    const id=e.target.closest('[data-wf-node]')?.dataset.wfNode;
    const link=e.target.closest('[data-wf-link]')?.dataset.wfLink;
    const node=byId(id);
    const cable=graph.links.find(entry=>linkId(entry)===link);
    const at=logical(screen(e));
    const act=key=>()=>{ select(id,link); command(key); };
    const title=node ? name(node) : cable ? name(byId(cable.from))+' → '+name(byId(cable.to)) :
      tr('空白处 · 添加未接线节点','Canvas · Add unconnected node');
    menu.open(e,title,[
      node && ['settings',tr('节点参数','Node settings'),()=>chooseNode(id,true),'settings'],
      node && catalog[node.kind] && node.kind!=='note' &&
        ['bypass',node.bypass?tr('启用节点','Enable node'):tr('旁路节点','Bypass node'),act('bypass'),'pulse'],
      node && catalog[node.kind] && node.kind!=='note' &&
        ['mute',muteLabel(node),act('mute'),'mute'],
      parallelReady(node) && ['parallel',tr('创建干湿并联','Add parallel blend'),act('parallel'),'graph'],
      adjacent(node,false) && ['earlier',tr('前移一位','Move earlier'),act('earlier'),'undo'],
      adjacent(node,true) && ['later',tr('后移一位','Move later'),act('later'),'redo'],
      !node && !cable && ['arrange',tr('自动布局','Arrange'),act('arrange'),'arrange'],
      !node && !cable && ['fit',tr('适应窗口','Fit view'),fit,'fit'],
      api.mixer && ['mixer',tr('在调音台中查看','Show in mixer'),api.mixer,'mixer'],
      (cable || (node && catalog[node.kind])) &&
        ['delete',cable?tr('断开连线','Disconnect'):tr('删除节点','Delete node'),act('delete'),'trash']
    ],node?.kind==='recorder'?null:kind=>{
      select(id,link);
      add(kind,node || cable ? undefined : at);
      if (selected && !small()) side(inspector,true);
    });
  }
  on(canvas,'contextmenu',context);
  on(canvas,'dblclick',e=>{
    // Pointer capture routes dblclick to the canvas even over a card.
    const hit=document.elementFromPoint(e.clientX,e.clientY);
    if (!hit || !canvas.contains(hit) || hit.closest('[data-wf-port],[data-wf]') || gesture || armed) return;
    const id=hit.closest('[data-wf-node]')?.dataset.wfNode;
    if (id) { scale=Math.max(scale,.8); chooseNode(id,true); }
    else if (!hit.closest('[data-wf-link]')) context(e);
  });
  on(canvas,'pointerdown',e=>{
    if (gesture || e.button>1) return;
    if (!e.button && e.target.closest('[data-wf],[data-wf-link]')) return;
    const port = !e.button && e.target.closest('[data-wf-port]');
    const card = !e.button && e.target.closest('[data-wf-node]');
    if (!port) unplug();
    gesture = {pointer:e.pointerId,port,card,x:e.clientX,y:e.clientY,tx,ty};
    if (!card) canvas.classList.add('wf-panning');
    e.preventDefault();
    canvas.setPointerCapture(e.pointerId);
    canvas.focus({preventScroll:true});
  });
  on(canvas,'pointermove',e=>{
    const g = gesture;
    if (!g) { if (armed) ghost(e); return; }
    if (g.pointer!==e.pointerId) return;
    const dx = e.clientX-g.x, dy = e.clientY-g.y;
    if (!g.moved && Math.hypot(dx,dy)<4) return;
    if (!g.moved) {
      if (g.port) arm(g.port);
      else if (g.card) { g.original = graph; graph = editGraph(graph); }
      g.moved = true;
    }
    if (g.port) ghost(e);
    else if (g.card) {
      const node = byId(g.card.dataset.wfNode), original = nodeIn(g.original,node.id);
      node.x = coordinate(original.x+dx/scale);
      node.y = coordinate(original.y+dy/scale);
      move(g.card,node);
      drawLinks();
    } else {
      fitted = false;
      tx = g.tx+dx;
      ty = g.ty+dy;
      transform();
    }
  });
  on(canvas,'pointerup',e=>{
    if (gesture?.pointer!==e.pointerId) return;
    const g = release();
    if (g.port) { if (g.moved) endWire(portAt(e)); else pickPort(g.port); }
    else if (g.card) {
      if (g.moved) {
        const next = graph;
        graph = g.original;
        if (commit(next,g.card.dataset.wfNode)) fitted = false;
      } else chooseNode(g.card.dataset.wfNode);
    } else if (!g.moved) select();
  });
  on(canvas,'lostpointercapture',e=>{ if (gesture?.pointer===e.pointerId) abortGesture(); });
  on(window,'blur',abortGesture);
  on(canvas,'wheel',e=>{
    e.preventDefault();
    if (gesture) return;
    const {x,y} = screen(e);
    zoom(scale*Math.exp(-clamp(e.deltaY*(e.deltaMode?16:1),-260,260)*0.0015),x,y);
  },{passive:false});
  on(root,'click',e=>{
    const el = e.target.closest('button,[data-wf-link]');
    if (!el || gesture || el.disabled) return;
    const d = el.dataset;
    if (d.wfPort!==undefined) { if (!e.detail) pickPort(el); return; }
    if (el.classList.contains('wf-pick')) {
      if (!e.detail) chooseNode(el.closest('[data-wf-node]').dataset.wfNode);
      return;
    }
    unplug();
    if (d.wfAdd) add(d.wfAdd);
    else if (d.wfBand) {
      chooseNode(d.wfBand);
      $(`[data-wf-band="${selected}"]`)?.focus({preventScroll:true});
    }
    else if (d.wfColor) editNode(selected,n=>{n.color=d.wfColor;});
    else if (d.wfFind) chooseNode(d.wfFind,true);
    else if (d.wfLink) { select('',d.wfLink); libraryFocus(); }
    else if (d.wf==='node-power') {
      const id = el.closest('[data-wf-node]').dataset.wfNode;
      toggle(byId(id),'bypass');
    } else if (d.wf === 'reset') openZoomEditor();
    else command(d.wf);
  });
  on(root,'keydown',e=>{
    if (e.isComposing || e.keyCode===229 || e.altKey || e.metaKey || e.key==='F8') return;
    const key = e.key.toLowerCase();
    const field = e.target.matches('textarea,input:not([type=range]),select');
    if (key==='escape' && (gesture || armed)) abortGesture();
    else if (e.target?.matches?.('[data-wf=reset]') && key==='enter') openZoomEditor();
    else if (e.target===search && key==='enter') {
      const first = $('[data-wf-add]');
      if (first) add(first.dataset.wfAdd);
    } else if (gesture || field) return;
    else if (e.ctrlKey && key==='z') command(e.shiftKey?'redo':'undo');
    else if (e.ctrlKey) return;
    else if (key==='/') libraryFocus();
    else if (key==='f') fit();
    else if (key==='0') zoom(1);
    else if (key==='delete') remove();
    else if (key==='b' && !e.repeat) command('bypass');
    else if (key==='enter' && e.target.matches('.wf-pad')) {
      // Enter-to-type: hand off to the inspector number input for the
      // focused axis (Shift+Enter = second param), so typing reuses
      // parameterEdit's validity rules via the input/change handlers.
      const input = inspector.querySelector(`[data-wf-number="${e.shiftKey ? 1 : 0}"]`);
      if (input) { input.focus({preventScroll:true}); input.select(); }
    }
    else if (key.startsWith('arrow') && e.target.matches('.wf-pad')) {
      const node = byId(selected), values = node.values.slice();
      const i = key==='arrowleft' || key==='arrowright' ? 0 : 1;
      const p = catalog[node.kind].params[i];
      const direction = key==='arrowleft' || key==='arrowdown' ? -1 : 1;
      const step = isBand(node) && !i ? Math.max(1,Math.round(values[i]*.02)) : p.step;
      values[i] = clamp(Number((values[i]+direction*step*(e.shiftKey?10:1)).toFixed(5)),p.min,p.max);
      padPreview(values,true);
    }
    else if (key.startsWith('arrow') && e.target.classList.contains('wf-pick')) {
      const id = e.target.closest('[data-wf-node]').dataset.wfNode;
      const amount = e.shiftKey ? 32 : 8;
      editNode(id,n=>{
        n.x = coordinate(n.x+(key==='arrowleft'?-amount:key==='arrowright'?amount:0));
        n.y = coordinate(n.y+(key==='arrowup'?-amount:key==='arrowdown'?amount:0));
      });
      $(`[data-wf-node="${id}"] .wf-pick`)?.focus({preventScroll:true});
    } else return;
    e.preventDefault();
    e.stopPropagation();
  });
  const observer = new ResizeObserver(()=>{ if (fitted) fit(); });
  observer.observe(canvas);
  palette();
  paint();
  fit();
  return ()=>{
    if (zoomEditor) { zoomEditor.remove(); zoomEditor = null; }
    menu.close();
    listeners.abort();
    observer.disconnect();
    clearTimeout(timer);
    release();
  };
}
