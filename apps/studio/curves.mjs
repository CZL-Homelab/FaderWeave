// SPDX-License-Identifier: AGPL-3.0-only
import { catalog } from '../../packages/routes/workflow.mjs';
import { esc } from '../console/ui.mjs';

export const isBand = n=>['eq','lowshelf','highshelf'].includes(n?.kind);
const hasPad = node=>isBand(node) || node.kind==='voiceColor' || (catalog[node.kind].group==='space' && node.values.length>=2);
const fraction = (v,p)=>(v-p.min)/(p.max-p.min);
const hzX = hz=>Math.log10(hz/20)/3;
const hzAt = x=>20*1000**x;
const warp = hz=>Math.tan(Math.PI*hz/48000);
const bins = Array.from({length:361},(_,i)=>warp(hzAt(i/360)));

// Same 48 kHz trapezoidal state-variable filter as effects.cpp. Evaluate
// the transfer function at s = j tan(pi f / Fs) / g, without sampling audio.
function response({kind,values:[hz,db,q]}) {
  const a = 10**(db/40);
  const g = warp(hz)*(kind==='eq' ? 1 : kind==='lowshelf' ? 1/Math.sqrt(a) : Math.sqrt(a));
  const k = q ? 1/(q*a) : Math.SQRT2;
  const low = kind==='lowshelf' ? a*a : 1;
  const high = kind==='highshelf' ? a*a : 1;
  const mid = k*(q ? a*a : a);
  return frequency=>{
    const r = frequency/g;
    return 10*Math.log10(((low-high*r*r)**2+(mid*r)**2)/((1-r*r)**2+(k*r)**2));
  };
}

// Include the unique upstream path. Stop at the first downstream fork so
// parallel signals are never plotted as equalizers connected in series.
function bands(graph,node) {
  const find = id=>graph.nodes.find(n=>n.id===id);
  const list = [node];
  for (;;) {
    const prev = find(graph.links.find(l=>l.to===list[0].id)?.from);
    if (!isBand(prev)) break;
    list.unshift(prev);
  }
  for (;;) {
    const outlets = graph.links.filter(l=>l.from===list.at(-1).id);
    const next = outlets.length===1 && find(outlets[0].to);
    if (!isBand(next)) break;
    list.push(next);
  }
  return list;
}

function trace(filters) {
  return bins.map((freq,i)=>{
    const db = filters.reduce((sum,fn)=>sum+fn(freq),0);
    return (i?'L':'M')+i+' '+(90-5*db).toFixed(2);
  }).join(' ');
}

export function padMarkup(graph,node,tr) {
  if (!hasPad(node)) return '';
  const eq = isBand(node);
  const {params,group} = catalog[node.kind];
  const list = eq ? bands(graph,node) : [node];
  const axes = params.slice(0,2).map(p=>esc(tr(...p.label)));
  const hint = tr('拖动或用方向键调整，Shift 加速；Enter 输入数值，Shift+Enter 输入纵轴',
    'Drag or use arrow keys. Shift for larger steps. Press Enter to type a value, Shift+Enter for the vertical axis.');
  const title = list.some(n=>n.muted) ? tr('节点静音','Node muted') :
    eq ? tr('串联频响','EQ response') : tr('双轴控制','XY pad');
  const keys = list.length>1 ? `<div class="wf-bands">${list.map((item,i)=>
    `<button type="button" data-wf-band="${item.id}" aria-pressed="${item.id===node.id}"
      title="${esc(tr(...catalog[item.kind].label))} · ${item.id}">${i+1}</button>`).join('')}</div>` : '';
  return `<div class="wf-chart" data-tone="${group}">
    <div class="wf-chart-head"><b>${title}</b><span>${eq?'48 kHz':axes[0]+' × '+axes[1]}</span></div>
    <div class="wf-plot">
      <div class="wf-pad" data-wf-pad="${eq?'eq':'xy'}" tabindex="0" role="group" title="${hint}"
        aria-label="${title} · X ${axes[0]} · Y ${axes[1]} · ${hint}" aria-describedby="wf-read">
        ${eq ? `<svg viewBox="0 0 360 180" preserveAspectRatio="none" aria-hidden="true">
          <path class="wf-grid" d="${[50,100,200,500,1000,2000,5000,10000].map(hz=>'M'+(360*hzX(hz))+' 0V180').join(' ')} M0 45H360M0 135H360"/>
          <path class="wf-zero" d="M0 90H360"/><path class="wf-fill"/><path class="wf-trace"/>
        </svg>
        <span class="wf-top">+18</span><span class="wf-mid">0</span><span class="wf-base">−18</span>
        <div class="wf-axis"><span>20</span><span>200</span><span>2k</span><span>20k</span></div>` :
        `<span class="wf-top">${params[1].max}</span><span class="wf-base">${params[1].min}</span>
        <div class="wf-axis"><span>${params[0].min}</span><span>${params[0].max}</span></div>
        <i class="wf-cross"></i>`}
        ${list.map((n,i)=>`<i class="wf-dot" data-wf-handle="${n.id}" data-picked="${n.id===node.id}" data-off="${n.bypass || graph.bypass || !!n.muted}">
          ${list.length>1?i+1:''}</i>`).join('')}
      </div>
    </div>
    <div id="wf-read" aria-live="polite"></div>${keys}
  </div>`;
}

export function paintPad(pad,graph,node) {
  if (!pad) return;
  const eq = isBand(node);
  const {params} = catalog[node.kind];
  const list = eq ? bands(graph,node) : [node];
  const format = (v,i)=>Number(v.toFixed(4))+' '+params[i].unit;
  pad.closest('.wf-chart').querySelector('#wf-read').textContent = node.values.slice(0,2).map(format).join('   /   ');
  if (eq) {
    // A muted series has no transfer curve. Keep the editable handles, but
    // do not present its settings as a live 0 dB (dry) response.
    const curve = list.some(n=>n.muted) ? '' : trace(list.filter(n=>!n.bypass && !graph.bypass).map(response));
    pad.querySelector('.wf-trace').setAttribute('d',curve);
    pad.querySelector('.wf-fill').setAttribute('d',curve ? curve+' L360 90 H0Z' : '');
  }
  for (const n of list) {
    const [x,y] = n.values;
    const dot = pad.querySelector(`[data-wf-handle="${n.id}"]`);
    const left = (eq ? hzX(x) : fraction(x,params[0]))*100+'%';
    const top = (1-fraction(y,params[1]))*100+'%';
    dot.style.left = left;
    dot.style.top = top;
    if (!eq) {
      pad.style.setProperty('--wf-cross-x',left);
      pad.style.setProperty('--wf-cross-y',top);
    }
  }
}

// Snap once, at the same increments as the inspector's sliders.
export function padPoint(node,x,y) {
  const next = node.values.slice();
  catalog[node.kind].params.slice(0,2).forEach((p,i)=>{
    const raw = !i && isBand(node) ? hzAt(x) : p.min+(i?1-y:x)*(p.max-p.min);
    const value = p.min+Math.round((raw-p.min)/p.step)*p.step;
    next[i] = Math.max(p.min,Math.min(p.max,Number(value.toFixed(5))));
  });
  return next;
}
