// SPDX-License-Identifier: AGPL-3.0-only
import { smartLayout } from '../../third_party/audiorouter/layout.mjs';
import { relatedNodeIds } from '../../third_party/audiorouter/related.mjs';
import { bezierLength, cometKeyframes } from '../../third_party/audiorouter/motion.mjs';
import { graph, trace } from '../../packages/routes/mix.mjs';
import { btn, db, deviceButton, icon, meter, name, pic, role, tag, secondaryLabel } from './ui.mjs';

// Integer-percent domain for the #zoom editor, matching the 0.25..2 zoom()
// steps in app.mjs. Parsing rejects, never clamps: a typo ("24", "201",
// "loud") returns null so the editor restores the previous readout instead
// of silently moving the canvas to a limit the user did not ask for.
export function parseConsoleZoomPercent(raw) {
  const text = String(raw ?? '').trim();
  if (!/^[+-]?\d+%?$/.test(text)) return null;
  const value = Number.parseInt(text, 10);
  if (!Number.isFinite(value) || value < 25 || value > 200) return null;
  return value;
}

// Visibility affects presentation only. Always trace and gate against the full mix.
function shown(context,edge) {
  return !context.strips || context.live ||
    (context.strips.visible(edge.sourceNode) && context.strips.visible(edge.destinationNode));
}

// Presentation state follows the layout, never the saved or live mix.
const workspaces = new WeakMap();
// Preserve geometry across device form commits without reusing the owner
// that authorizes controls, undo entries, or a cached clipboard.
export function carryCanvas(context,next) {
  const ids=new Set([...next.inputs,...next.buses].map(item=>item.id));
  const positions=new Map([...context.positions].filter(([id])=>ids.has(id)));
  const state=workspaces.get(context.positions);
  if (state) {
    const {world,extent,camera,map,flags,bends,canvasLayout,origins,isolate,channelWidth,packed}=state;
    workspaces.set(positions,{world,extent,camera,map,flags,bends,canvasLayout,origins,isolate,channelWidth,packed});
  }
  context.strips?.carry(positions,next);
  return {positions,zoom:context.zoom,scroll:context.scroll};
}
function workspace(context) {
  if (context.live || !context.patch || !context.mix.inputs[0]?.local) return null;
  const {mix,positions,selected} = context;
  const state = workspaces.get(positions) || { isolate:mix.edges.filter(e=>e.enabled).length > 48 };
  const focus = context.strips?.takeFocus();
  if (focus) state.locate = focus;
  const edges = mix.edges.filter(edge=>shown(context,edge));
  if (focus || selected !== state.selected || !edges.some(edge=>edge.id === state.edge)) {
    const adjacent = edges.filter(edge=>edge.sourceNode === selected || edge.destinationNode === selected);
    state.edge = (adjacent.find(edge=>edge.id===focus) || adjacent.find(edge=>edge.enabled) || adjacent[0] || edges[0])?.id;
    state.selected = selected;
  }
  workspaces.set(positions,state);
  return state;
}

function routeEditor({mix,t,lang,strips}, state) {
  if (!state.edge) return `<div class="strip-empty">${t('stripPair')}${strips.button()}</div>`;
  const path = trace(mix).find(edge=>edge.id === state.edge);
  const options = (items,active) => items.filter(item=>!strips || strips.visible(item.id)).map(item =>
    `<option value="${item.id}" ${item === active ? 'selected' : ''}>${tag(item)} · ${name(item,t)}</option>`).join('');
  const action = lang === 'zh' ? (path.enabled ? '断开发送' : '接通发送') : (path.enabled ? 'Disconnect send' : 'Connect send');
  // Numeric-entry binding for #graph-send happens centrally via
  // bindNumericEntries in app.mjs; this markup only opts it in.
  return `<div class="graph-route" role="group" aria-label="${t('connections')}">
    <select id="graph-source" aria-label="${t('inputs')}">${options(mix.inputs,path.input)}</select>
    ${icon('next',15)}
    <select id="graph-bus" aria-label="${t('buses')}">${options(mix.buses,path.bus)}</select>
    <button id="graph-link" data-status="${path.reason}" aria-pressed="${path.enabled}" title="${action}" aria-label="${action} · ${t(path.reason)}">
      <i aria-hidden="true"></i>${t(path.reason)}</button>
    <div class="strip-path-actions">
      <button type="button" data-action="workflow" data-id="${path.id}" class="rack-edit" title="${strips?.classic?t('workflowTitle'):t('addProcessor')}">${icon(strips?.classic?'graph':'plus',15)} ${strips?.classic?'FX':t('addProcessor')}</button>
      ${strips?btn('strip-mixer','mixer',t('stripMixer'),'',`data-id="${path.id}"`):''}
    </div>
    <div class="level-line">
      <input type="range" id="graph-send" min="-60" max="12" step="0.5" value="${path.gain}"
        data-numeric data-numeric-format="db" data-field="send" data-id="${path.id}" aria-label="${t('adjust')}" ${path.enabled ? '' : 'disabled'}>
      <output data-send="${path.id}">${path.enabled ? db(path.gain) + ' dB' : t('disconnected')}</output>
    </div>
  </div>`;
}

export function graphMarkup(context) {
  const {t,motion} = context;
  const state = workspace(context);
  const zh = context.lang === 'zh';
  const focus = zh ? '仅看所选' : 'Trace selection';
  const reset = zh ? '重置缩放为 100%' : 'Reset zoom to 100%';
  const hint = zh ? '右键添加节点 · 双击设置 · 滚轮缩放' : 'Right-click to add · Double-click to edit · Wheel to zoom';
  return `<section id="surface" class="graph-surface${state ? ' graph-workspace' : ''}">
    <div class="graph-tools">
      ${state ? `<button id="graph-isolate" class="tool" aria-pressed="${state.isolate}">${icon('graph',16)}${focus}</button>` : ''}
      <div class="legend"><span>${t('routes')}</span><span>${t('blockedPath')}</span></div>
      ${state ? `<small class="graph-hint">${hint}</small>` : ''}
      <div class="actions">${btn('motion','motion',t('motion'),'',`aria-pressed="${motion}"`)}
        ${btn('arrange','arrange',t('arrange'))}<i class="separator"></i>
        ${btn('out','minus',t('zoomOut'))}
        ${state ? `<button type="button" id="zoom" title="${reset}" aria-label="${reset}">100%</button>` : '<output id="zoom">100%</output>'}
        ${btn('in','plus',t('zoomIn'))}${btn('fit','fit',t('fit'))}</div>
    </div>
    <div class="viewport"${state ? ` tabindex="0" title="${hint}"` : ''}><div class="bounds"><div class="board">
      <svg class="wires" aria-hidden="true"></svg><div class="lights"></div><div class="nodes"></div>
    </div></div></div>
    ${state ? routeEditor(context,state) : ''}
  </section>`;
}

const clamp = (v, min, max) => Math.min(max, Math.max(min, v));
const padding = 32;
const up = '(prefers-reduced-motion: reduce)';
const reduced = matchMedia(up);

// The canvas stores only presentation coordinates, scoped to this layout.
// No pointer gesture here can issue a command to Hydra.
export function mountGraph(context, choose, commitZoomPercent) {
  const { mix, t } = context;
  const state = workspace(context);
  const positions = context.positions;
  const viewport = document.querySelector('.viewport');
  const surface = viewport.closest('#surface');
  const readout = surface.querySelector('#zoom');
  const zoomIn = surface.querySelector('[data-action="in"]');
  const zoomOut = surface.querySelector('[data-action="out"]');
  const root = viewport.querySelector('.board');
  const nodes = root.querySelector('.nodes');
  const bounds = viewport.querySelector('.bounds');
  const wires = root.querySelector('.wires');
  const lights = root.querySelector('.lights');
  const session = graph(mix);
  if (state && context.strips) {
    session.nodes = session.nodes.filter(item=>context.strips.visible(item.id));
    session.edges = session.edges.filter(edge=>shown(context,edge));
  }
  const dense = session.edges.length > 48;
  if (!state && dense) document.querySelector('.legend').textContent = t('dense');
  const banks = state ? [session.nodes.filter(item=>item.kind==='input'),session.nodes.filter(item=>item.kind!=='input')] : [];
  const rows = state && Math.max(banks[0].length,banks[1].length);
  const packed = state && context.graphTools ? (state.packed ??= rows > 4) : rows > 4;
  const height = packed ? (mix.probe ? 70 : 86) : 98;
  if (packed) root.classList.add('packed');
  const sizes = Object.fromEntries(session.nodes.map(item => [item.id, { width: 230, height }]));
  // Keep patch points in strip order even when an edit changes components.
  const layout = state ? {} : smartLayout(session, sizes);
  if (state) {
    const step = height + (packed ? 13 : 16);
    for (const bank of banks) {
      bank.forEach((item,i)=>{ layout[item.id] = {y:step * (i + (rows-bank.length)/2)}; });
    }
  }
  const related = relatedNodeIds(session, context.selected);
  let width, logicalW, logicalH, laneW, laneH, scale;
  let locations = {};
  let lastSize = '', drag, pan, suppressClick = false;
  const visiblePaths = new Map();

  nodes.innerHTML = session.nodes.map(item => {
    const input = item.kind === 'input';
    const focused = item.id === context.selected;
    const secondary = secondaryLabel(item, t);
    const assign = deviceButton(item,context);
    const outer = assign ? 'div' : 'button', heading = assign ? 'button' : 'span';
    return `<${outer} data-node="${item.id}" data-role="${role(item)}" ${assign ? '' : 'aria-pressed="'+focused+'"'}
      title="${name(item,t)} · ${secondary}" class="node ${assign ? 'device-node' : ''} ${input ? 'src' : 'sink'} ${related.size && !related.has(item.id) ? 'unrelated' : ''}">
      <${heading} class="node-id" ${assign ? 'type="button" id="node-'+item.id.replace('.','-')+'" aria-pressed="'+focused+'"' : ''}>${pic(item)}<span class="node-copy">
        <strong dir="auto">${name(item,t)}</strong>${assign ? '' : `<small dir="auto">${secondary}</small>`}</span>
        <span class="tag">${tag(item)}</span></${heading}>
      ${assign}
      <div class="node-lower">${meter(item)}<output data-gain="${item.id}">${db(item.gain)}</output><small>dB</small></div>
      ${input && item.local ? `<span class="patch-jack" data-plug="${item.id}" title="${t('wiring')}" aria-hidden="true"></span>` : ''}
      ${item.mute || item.solo ? `<span class="node-flag">${item.mute ? 'M' : ''}${item.solo ? 'S' : ''}</span>` : ''}
    </${outer}>`;
  }).join('');

  const elements = new Map([...nodes.children].map(element => [element.dataset.node, element]));
  // A selected send stays editable even if its cable has just been removed.
  function selectPair(source,bus,selected,reveal=false) {
    const edge = mix.edges.find(e=>e.sourceNode === source && e.destinationNode === bus);
    if (!edge) return;
    state.edge = edge.id;
    state.selected = selected;
    if (reveal) state.reveal = selected;
    choose(selected);
  }
  function patch(source,bus) {
    if (state) {
      state.edge = mix.edges.find(e=>e.sourceNode === source && e.destinationNode === bus).id;
      state.selected = context.selected = source;
    }
    context.patch(source,bus,{canvas:true});
  }
  let cable, zoomAt, zoomDrag, displayedScale, zoomEditor;
  const tools = state && context.graphTools?.({viewport,state,choose,session,selectPair,
    // Expand the logical workspace without moving an endpoint or resetting
    // zoom while a Studio card is being resized at the edge of the board.
    grow(w,h) {
      logicalW=Math.max(w,logicalW);
      logicalH=Math.max(h,logicalH);
      root.style.width=logicalW+'px';
      root.style.height=logicalH+'px';
      tools.camera.grow(logicalW,logicalH);
    },
    scaled(value) {
      context.zoom=scale=value;
      showScale(value);
    },
    channelHandles:()=>[...elements.keys()].map(id=>{
      const {x,y,w,h}=locations[id];
      const original=context.positions.get(id);
      function update(nx,ny,nw=w,nh=h) {
        const at=locations[id];
        if (nx===at.x && ny===at.y && nw===at.w && nh===at.h) return;
        place(id,nx,ny,nw,nh);
        if (nx!==x || ny!==y) context.positions.set(id,{x:nx,y:ny,absolute:true});
        else if (original) context.positions.set(id,original);
        else context.positions.delete(id);
        redrawChannel(id);
      }
      return {id:'@'+id,el:elements.get(id),boundingRect:[x,y,w,h],width,height,update,
        move(dx,dy) { update(clamp(x+dx,0,logicalW-w),clamp(y+dy,0,logicalH-h)); }};
    }),
    zoom:(factor,point)=>zoomAt?.(scale*factor,point),busy:()=>!!(drag || cable || pan || zoomDrag)});
  function showScale(value) {
    if (value === displayedScale) return;
    displayedScale = value;
    const text = Math.round(value * 100) + '%';
    if (readout.textContent !== text) {
      readout.textContent = text;
      if (state) {
        const reset = readout.getAttribute('title');
        readout.setAttribute('aria-label',text === '100%' ? reset : text + ' · ' + reset);
      }
    }
    // Keep keyboard focus on the button at the limit. Use the actual scale,
    // since the rounded percentage can be unchanged on either side.
    if (!tools) return;
    if (value >= tools.camera.maxScale) zoomIn.setAttribute('aria-disabled','true');
    else zoomIn.removeAttribute('aria-disabled');
    if (value <= tools.camera.minScale) zoomOut.setAttribute('aria-disabled','true');
    else zoomOut.removeAttribute('aria-disabled');
  }
  function endPatch() {
    if (!cable) return;
    if (cable.scroll) cancelAnimationFrame(cable.scroll);
    cable.path.remove();
    cable.target?.classList.remove('patch-hover','patch-remove');
    root.classList.remove('patching');
    cable = null;
    suppressClick = true;
  }
  function scrollPatch(event) {
    if (!cable || !state) return;
    cancelAnimationFrame(cable.scroll);
    // Stop once a jack is acquired. Scrolling under a stationary pointer
    // could otherwise change which send the user disconnects on release.
    if (cable.target) return;
    const rect = viewport.getBoundingClientRect();
    const delta = (n,a,b) => n < a+30 ? -10 : n > b-30 ? 10 : 0;
    const x = delta(event.clientX,rect.left,rect.right);
    const y = delta(event.clientY,rect.top,rect.bottom);
    if (!x && !y) return;
    cable.scroll = requestAnimationFrame(()=>{
      const left = viewport.scrollLeft, top = viewport.scrollTop;
      viewport.scrollBy(x,y);
      if (left !== viewport.scrollLeft || top !== viewport.scrollTop) {
        patchTo(event);
        scrollPatch(event);
      }
    });
  }
  function patchTo(event) {
    const target = document.elementFromPoint(event.clientX,event.clientY)?.closest('.node.sink');
    const sink = target && nodes.contains(target) ? target : null;
    if (cable.target !== sink) {
      cable.target?.classList.remove('patch-hover','patch-remove');
      cable.target = sink;
      if (sink) {
        const edge = context.mix.edges.find(p => p.sourceNode === cable.id && p.destinationNode === sink.dataset.node);
        const rack=mix.racks?.[edge?.id];
        const replace=rack && (rack.feed || !rack.links.some(l=>l.to==='out'));
        sink.classList.add(edge?.enabled && !replace ? 'patch-remove' : 'patch-hover');
      }
    }
    const box = root.getBoundingClientRect();
    const from = locations[cable.id];
    const x = from.x + from.w, y = from.y + from.h / 2;
    const to = sink && locations[sink.dataset.node];
    const endX = to ? to.x : (event.clientX-box.left)/scale;
    const endY = to ? to.y+to.h/2 : (event.clientY-box.top)/scale;
    const d = Math.max(50, Math.abs(endX-x)/2);
    cable.path.setAttribute('d', `M${x} ${y} C${x+d} ${y} ${endX-d} ${endY} ${endX} ${endY}`);
    cable.path.classList.toggle('removing', Boolean(sink?.classList.contains('patch-remove')));
  }
  function clearLights() {
    // Infinite Web Animations may outlive their removed targets.
    for (const animation of lights.getAnimations({subtree:true})) animation.cancel();
    lights.replaceChildren();
  }
  // A drag changes endpoint geometry only. Keep SVG hit targets, accessible
  // names and unrelated paths alive until the full post-drag reconciliation.
  const direct=new Map();
  function geometry(path,rack) {
    const from=locations[path.sourceNode], to=locations[path.destinationNode];
    const x1=from.x+from.w, y1=from.y+from.h/2;
    const x2=rack?.target.x ?? to.x, y2=rack?.target.y ?? to.y+to.h/2;
    const dx=Math.max(55,Math.abs(x2-x1)*0.52);
    return {x1,y1,x2,y2,line:`M ${x1},${y1} C ${x1+dx},${y1} ${x2-dx},${y2} ${x2},${y2}`};
  }
  function redrawChannel(id) {
    if (lights.childElementCount) clearLights();
    tools.channelMoved(id);
    for (const {group,path,rack} of direct.get(id) || []) {
      const {line,x1,y1,x2,y2}=geometry(path,rack);
      for (const child of group.children) {
        if (child.matches('.arrow')) child.setAttribute('d',`M${x2-19},${y2-4} l8,4 -8,4`);
        else if (child.matches('path')) child.setAttribute('d',line);
        else if (child.matches('.edge-label')) child.setAttribute('transform',`translate(${(x1+x2)/2} ${(y1+y2)/2})`);
      }
    }
  }
  function drawConnections(animate) {
    visiblePaths.clear();
    // A level-only update keeps this canvas mounted. Always read the latest
    // edge gains when a drag, resize or change of motion settings redraws it.
    const isolate = state ? state.isolate : dense;
    const paths = trace(context.mix).filter(path => path.enabled && shown(context,path) && (!isolate || !context.selected
      || context.selected === path.sourceNode || context.selected === path.destinationNode));
    if (state) {
      const near = new Set(paths.flatMap(path=>[path.sourceNode,path.destinationNode]));
      const edge = mix.edges.find(e=>e.id === state.edge);
      for (const [id,node] of elements) {
        const pair = edge?.sourceNode === id || edge?.destinationNode === id;
        node.classList.toggle('paired',pair);
        node.classList.toggle('unrelated',!pair && (isolate ? !near.has(id) : related.size > 0 && !related.has(id)));
      }
      const legend = surface.querySelectorAll('.legend span');
      const count = paths.filter(path=>path.open).length;
      legend[0].textContent = t('open') + ' ' + count;
      legend[1].textContent = t('blockedPath') + ' ' + (paths.length-count);
      // Paint the current cable on top, including at crossings.
      const rank = path => path.id === state.edge ? 2 :
        Number(context.selected === path.sourceNode || context.selected === path.destinationNode);
      paths.sort((a,b)=>rank(a)-rank(b));
    }
    const inserts = tools?.place(paths,locations,width,height,laneW,laneH);
    const labels = [];
    wires.innerHTML = paths.map(path => {
      const rack = inserts?.get(path.id);
      if (rack?.replace) return '';
      const {x1,y1,x2,y2,line}=geometry(path,rack);
      const selected = context.selected === path.sourceNode || context.selected === path.destinationNode;
      const current = state && path.id === state.edge;
      const fade = (related.size && !related.has(path.sourceNode)) || (state && !selected && paths.length > 8);
      if (!rack && path.open && !fade && paths.length <= 32) visiblePaths.set(path.id, { line, path });
      const caption = name(path.input,t) + ' → ' + name(path.bus,t) + ' · ' + t(path.reason) + ' · ';
      const middleX = (x1 + x2) / 2, middleY = (y1 + y2) / 2;
      const space = Math.abs(x2 - x1) > 130 && labels.every(([x,y]) =>
        Math.abs(x - middleX) >= 69 || Math.abs(y - middleY) >= 25);
      const showGain = state ? !rack && current && Math.abs(x2-x1) > 130 :
        paths.length <= 14 && space && !fade && (selected || path.gain !== 0);
      if (showGain) labels.push([middleX,middleY]);
      return `<g data-role="${role(path.bus)}" data-path="${path.id}" class="wire ${current ? 'current' : ''} ${selected ? 'focused' : ''} ${fade ? 'dim' : ''} ${path.open ? '' : 'gated'}">
        <title data-edge-gain="${path.id}" data-caption="${caption}">${caption}${db(path.gain)} dB</title>
        <path d="${line}" class="under"/><path d="${line}" class="line"/>
        <path d="M${x2 - 19},${y2 - 4} l8,4 -8,4" class="arrow"/>
        ${showGain ? `<g class="edge-label" transform="translate(${middleX} ${middleY})">
          <rect x="-32" y="-10" width="64" height="20" rx="6"/>
          <text text-anchor="middle" y="4" data-edge-gain="${path.id}">${db(path.gain)} dB</text></g>` : ''}
        <path d="${line}" data-source="${path.sourceNode}" class="hit"/></g>`;
    }).join('');
    if (tools) {
      direct.clear();
      const edges=new Map(paths.map(p=>[p.id,p]));
      for (const group of wires.children) {
        const path=edges.get(group.dataset.path);
        if (!path) continue;
        const rack=inserts?.get(path.id);
        for (const id of rack?[path.sourceNode]:[path.sourceNode,path.destinationNode]) {
          if (!direct.has(id)) direct.set(id,[]);
          direct.get(id).push({group,path,rack});
        }
      }
    }
    clearLights();
    if (!animate || reduced.matches || !context.motion || document.hidden) return;
    for (const [id, { line, path }] of visiblePaths) {
      const light = document.createElement('i');
      light.dataset.role = role(path.bus);
      light.dataset.edge = id;
      light.dataset.input = path.sourceNode;
      lights.append(light);
      light.animate(cometKeyframes(line), { duration: Math.max(850, bezierLength(line) * 7), iterations: Infinity });
    }
  }

  function place(id, x, y, w=locations[id]?.w ?? width, h=locations[id]?.h ?? height) {
    const point = { x: Math.round(x), y: Math.round(y), w, h };
    const el=elements.get(id);
    if (locations[id]?.w!==w) el.style.width=w+'px';
    if (tools && locations[id]?.h!==h) el.style.height=h+'px';
    locations[id] = point;
    elements.get(id).style.transform = `translate(${point.x}px,${point.y}px)`;
  }

  function resize() {
    // A classic scrollbar changes clientWidth. Measuring the outside box
    // breaks the observer feedback loop when the scaled board just fits.
    const w=tools?viewport.offsetWidth:viewport.clientWidth;
    const h=tools?viewport.offsetHeight:viewport.clientHeight;
    if (!w || !h || lastSize === w + ':' + h) return;
    lastSize = w + ':' + h;
    const contentH = Math.max(0, ...Object.values(layout).map(p => p.y + height));
    // Size the logical workspace once. Neither a zoom nor the inspector
    // opening may change an endpoint relative to cards, bends and frames.
    logicalH = Math.max(state?.world?.h ?? h, tools?.minHeight || 0, contentH + (state ? 36 : padding * 2));
    const normal = clamp(h/logicalH,0.76,1);
    logicalW = state ? Math.max(510,tools?.minWidth || 0,state.world?.w ?? Math.floor(w/normal)) : Math.max(462, w);
    if (tools) state.world={w:logicalW,h:logicalH};
    const compact = logicalW < 630;
    root.classList.toggle('compact', compact);
    width = compact ? Math.round(logicalW * 0.365) : clamp(Math.round(logicalW * 0.285), 216, 290);
    if (tools) width=state.channelWidth ??= width;
    // Extending the scrollable area must not recenter automatic lanes.
    laneW=logicalW;
    laneH=logicalH;
    if (tools && state.extent) {
      logicalW=Math.max(logicalW,state.extent.w);
      logicalH=Math.max(logicalH,state.extent.h);
    }
    const fitted = Math.min(1, w / logicalW, h / logicalH);
    // Very large sessions remain scrollable at a readable scale.
    // A topology edit may expand the world. Preserve the last projection
    // until an explicit Fit/Arrange or a viewport resize in fit mode.
    if (tools && state.camera && !state.fitRequested && !root.style.width &&
        (context.zoom===null || context.zoom==='fit')) context.zoom=state.camera.scale;
    if (tools) delete state.fitRequested;
    scale = context.zoom === 'fit' ? fitted : context.zoom || Math.min(w / logicalW, state ? normal : Math.max(0.72, fitted));
    root.style.width = logicalW + 'px';
    root.style.height = logicalH + 'px';
    if (tools) tools.camera.present(logicalW,logicalH,scale,context.zoom==='fit');
    else {
      bounds.style.width = Math.ceil(logicalW * scale) + 'px';
      bounds.style.height = Math.ceil(logicalH * scale) + 'px';
      root.style.transform = `scale(${scale})`;
    }
    showScale(scale);
    const inset = compact ? 16 : tools?.minWidth ? 28 : Math.round(clamp(laneW * 0.07, padding, 88));
    for (const item of session.nodes) {
      const point = context.positions.get(item.id);
      const x = point ? point.absolute ? point.x : point.x * (logicalW - width) : item.kind === 'input' ? inset : laneW - width - inset;
      const y = point ? point.absolute ? point.y : point.y * (logicalH - height) :
        tools?.align?.(item.id,laneH,height) ?? layout[item.id].y + (laneH - contentH) / 2;
      const size=tools?.channelSize(item.id,width,height);
      const p=tools?.origin('@'+item.id,x,y,size[0],size[1]);
      place(item.id,point?x:p?.x ?? x,point?y:p?.y ?? y,size?.[0] ?? width,size?.[1] ?? height);
    }
    drawConnections(true);
  }

  function move(event) {
    if (!drag || event.pointerId !== drag.pointer) return;
    const dx = (event.clientX - drag.clientX) / scale;
    const dy = (event.clientY - drag.clientY) / scale;
    if (!drag.moved) {
      if (Math.hypot(dx,dy) < 5) return;
      drag.commit=tools?.beginChannelMove?.(drag.id);
      drag.moved=true;
    }
    const proposed={x:drag.x+dx,y:drag.y+dy,w:drag.w,h:drag.h};
    const point=drag.snap?.(proposed,scale,event.shiftKey) ?? proposed;
    const x = clamp(point.x, 12, logicalW - drag.w - 12);
    const y = clamp(point.y, 12, logicalH - drag.h - 12);
    // Clamping must release the held distance as well as hide the guides.
    if (x!==point.x || y!==point.y) drag.snap?.(proposed,scale,true);
    place(drag.id, x, y);
    // A guide can snap a channel back to its initial automatic lane.
    if (drag.snap && locations[drag.id].x===drag.x && locations[drag.id].y===drag.y) {
      if (drag.previous) context.positions.set(drag.id,drag.previous);
      else context.positions.delete(drag.id);
    } else context.positions.set(drag.id, tools ? {x,y,absolute:true} : { x: x / (logicalW - width), y: y / (logicalH - height) });
    if (tools) redrawChannel(drag.id);
    else drawConnections(false);
  }

  nodes.onpointerdown = event => {
    if (event.target.closest('.assign')) return;
    const node = event.target.closest('[data-node]');
    if (!node || event.button !== 0 || drag || cable || pan) return;
    suppressClick = false;
    node.setPointerCapture(event.pointerId);
    const id = node.dataset.node;
    if (event.target.closest('[data-plug]') && context.patch && !context.live) {
      const path = document.createElementNS('http://www.w3.org/2000/svg','path');
      path.classList.add('patch-line');
      wires.append(path);
      root.classList.add('patching');
      cable = {path,id,pointer:event.pointerId,x:event.clientX,y:event.clientY};
      patchTo(event);
      return;
    }
    drag = { id, snap:tools?.channelSnap?.(id), previous:context.positions.get(id), ...locations[id], clientX: event.clientX, clientY: event.clientY, pointer: event.pointerId };
  };
  nodes.onpointermove = event => {
    if (cable?.pointer === event.pointerId) {
      patchTo(event);
      scrollPatch(event);
    }
    else move(event);
  };
  // A normal release loses capture too. Commit only on the matching up,
  // before the browser sends lostpointercapture. A transfer has no up here.
  nodes.onpointerup = event => {
    if (drag?.pointer === event.pointerId) {
      const {moved,commit}=drag;
      drag=null;
      suppressClick=!!moved;
      tools?.clearGuides?.();
      if (moved) {
        drawConnections(true);
        commit?.();
      }
      return;
    }
    if (cable?.pointer !== event.pointerId) return;
    patchTo(event);
    const source = cable.id, sink = cable.target?.dataset.node;
    const moved=Math.hypot(event.clientX-cable.x,event.clientY-cable.y)>5;
    endPatch();
    if (sink) {
      if (!tools?.directDrop?.(source,sink)) patch(source,sink);
    }
    else if (moved) tools?.inputDrop?.(event,source);
  };
  const cancelDrag=()=>{
    if (!drag) return;
    const {id,x,y,previous,pointer,moved}=drag;
    drag=null;
    tools?.clearGuides?.();
    const el=elements.get(id);
    if (el.hasPointerCapture(pointer)) el.releasePointerCapture(pointer);
    suppressClick=true;
    if (!moved) return;
    if (previous) context.positions.set(id,previous);
    else context.positions.delete(id);
    place(id,x,y);
    drawConnections(true);
  };
  const interruptNode = event => {
    if (cable?.pointer === event.pointerId) endPatch();
    if (drag?.pointer === event.pointerId) cancelDrag();
  };
  nodes.onpointercancel = interruptNode;
  nodes.onlostpointercapture = interruptNode;
  nodes.onclick = event => {
    if (event.target.closest('.assign,.node-handle,.canvas-rename')) return;
    const node = event.target.closest('[data-node]');
    if (node && (!suppressClick || event.detail === 0) && !tools?.activate(event,node.dataset.node)) choose(node.dataset.node);
    suppressClick = false;
  };
  wires.onclick = event => {
    if (!state) {
      if (event.target.dataset.source) choose(event.target.dataset.source);
      return;
    }
    const id = event.target.closest('.wire')?.dataset.path;
    const edge = mix.edges.find(item=>item.id === id);
    if (edge && !tools?.activate(event,id)) selectPair(edge.sourceNode,edge.destinationNode,
      context.selected === edge.destinationNode ? edge.destinationNode : edge.sourceNode);
  };

  if (state) {
    const source = surface.querySelector('#graph-source'), bus = surface.querySelector('#graph-bus');
    if (source && bus) {
      source.onchange = () => selectPair(source.value,bus.value,source.value,true);
      bus.onchange = () => selectPair(source.value,bus.value,bus.value,true);
      surface.querySelector('#graph-link').onclick = () => context.patch(source.value,bus.value);
    }
    surface.querySelector('[data-action=fit]')?.addEventListener('click',()=>{ state.fitRequested=true; });
    surface.querySelector('[data-action=arrange]')?.addEventListener('click',()=>{
      delete state.origins;
      delete state.packed;
      delete state.channelWidth;
      delete state.world;
      delete state.extent;
      delete state.camera;
    });
    const filter = surface.querySelector('#graph-isolate');
    filter.onclick = () => {
      state.isolate = !state.isolate;
      filter.setAttribute('aria-pressed',String(state.isolate));
      drawConnections(true);
    };

    zoomAt = (factor,point) => {
      if (!drag && !cable && !pan) tools.camera.zoom(factor,point);
    };
    viewport.addEventListener('wheel',event=>{
      if (event.defaultPrevented) return;
      if (tools.busy() && !tools.sizing()) { event.preventDefault(); return; }
      tools.camera.scroll(event);
    },{passive:false});
    // With a Studio camera, change the scale in place through zoomAt:
    // scaled() already writes context.zoom and reprojects the board, so a
    // typed value or a reset must not remount the view (that discarded
    // the multi-card selection). The plain console mount has no camera,
    // so it keeps the model.zoom + render() commit.
    function applyZoom(target) {
      if (tools?.camera) {
        zoomAt(target / 100);
        readout.focus({ preventScroll: true });
      } else if (typeof commitZoomPercent === 'function') {
        commitZoomPercent(target);
      } else {
        zoomAt(target / 100);
        readout.focus({ preventScroll: true });
      }
    }
    // Direct percent entry replaces the old click-to-reset: a single click
    // (or Enter/Space on the focused readout) opens a text editor pre-filled
    // with the current percent. Only Enter commits, exactly once. Enter with
    // the unchanged value resets to 100% — the former click-to-reset kept in
    // keyboard form — and a double-click resets directly. Esc and blur
    // restore without touching the zoom; invalid or out-of-range input is
    // rejected by parseConsoleZoomPercent, never clamped. Half-typed text
    // never reaches model.zoom or the camera.
    function openZoomEditor() {
      if (zoomEditor) return;
      const parsed = Number.parseInt(readout.textContent, 10);
      const original = Number.isFinite(parsed) ? parsed : 100;
      const editor = (readout.ownerDocument ?? document).createElement('input');
      zoomEditor = editor;
      editor.type = 'text';
      editor.className = 'zoom-editor';
      editor.dataset.zoomEditor = '';
      editor.inputMode = 'numeric';
      editor.autocomplete = 'off';
      editor.spellcheck = false;
      editor.setAttribute('aria-label', readout.getAttribute('aria-label') ?? 'Zoom percent');
      editor.value = String(original);
      readout.before(editor);
      const close = save => {
        if (zoomEditor !== editor) return;
        zoomEditor = null;
        const raw = editor.value;
        editor.remove();
        if (!save) { readout.focus({ preventScroll: true }); return; }
        const pct = parseConsoleZoomPercent(raw);
        if (pct === null) { readout.focus({ preventScroll: true }); return; }
        const target = pct === original ? 100 : pct;
        applyZoom(target);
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
    readout.onclick = openZoomEditor;
    readout.ondblclick = () => {
      if (zoomEditor) { zoomEditor.remove(); zoomEditor = null; }
      applyZoom(100);
    };
    surface.querySelector('.graph-tools').onclick = event => {
      const button = event.target.closest('button');
      if (button !== zoomIn && button !== zoomOut) return;
      event.stopPropagation();
      if (button.getAttribute('aria-disabled') !== 'true') zoomAt(scale + (button === zoomIn ? 0.1 : -0.1));
    };
    viewport.onpointerdown = event => {
      if (drag || cable || pan || zoomDrag) return;
      if (event.button !== 1 && (event.button !== 0 || event.target.closest('.node,.wire,.fx-card,.fx-frame,.fx-sum'))) return;
      if (event.button===1 && event.target.closest('input,textarea')) return;
      event.preventDefault();
      pan = {pointer:event.pointerId, x:event.clientX+viewport.scrollLeft, y:event.clientY+viewport.scrollTop};
      viewport.setPointerCapture(event.pointerId);
      viewport.classList.add('panning');
    };
    viewport.onpointermove = event => {
      if (pan?.pointer !== event.pointerId) return;
      if (pan.free) {
        tools.camera.panBy(event.clientX-pan.x,event.clientY-pan.y);
        pan.x=event.clientX;
        pan.y=event.clientY;
      } else viewport.scrollTo(pan.x-event.clientX,pan.y-event.clientY);
    };
    viewport.onlostpointercapture = event => {
      if (pan?.pointer !== event.pointerId) return;
      pan = null;
      viewport.classList.remove('panning');
    };
  }
  // Space-drag also works from a node title, without grabbing the node.
  const navigation=new AbortController();
  if (tools) {
    const opt={capture:true,signal:navigation.signal};
    let space=false;
    const endZoom=cancel=>{
      if (!zoomDrag) return;
      const {id,initial,point}=zoomDrag;
      zoomDrag=null;
      if (viewport.hasPointerCapture(id)) viewport.releasePointerCapture(id);
      if (cancel) zoomAt(initial,point);
    };
    // Finish a missed release before Studio's viewport listeners check busy().
    // Keep the last drag position, just as on pointerup, and ignore other fingers.
    surface.addEventListener('pointerdown',event=>{
      if (zoomDrag?.id===event.pointerId) endZoom(false);
    },opt);
    navigation.signal.addEventListener('abort',()=>endZoom(false),{once:true});
    viewport.addEventListener('pointermove',event=>{
      if (zoomDrag?.id!==event.pointerId) return;
      if (event.buttons===0) return endZoom(false);
      if (!event.shiftKey || !(event.ctrlKey || event.metaKey)) return;
      const {point,initial}=zoomDrag;
      zoomAt(initial+(point.clientY-event.clientY)/100,point);
    },opt);
    for (const type of ['pointerup','pointercancel','lostpointercapture']) viewport.addEventListener(type,e=>{
      if (zoomDrag?.id===e.pointerId) endZoom(type!=='pointerup');
    },opt);
    window.addEventListener('blur',()=>endZoom(true),{signal:navigation.signal});
    document.addEventListener('keydown',e=>{
      if (e.key==='Escape' && zoomDrag) {
        e.preventDefault();
        e.stopImmediatePropagation();
        return endZoom(true);
      }
      if (e.code!=='Space' || e.ctrlKey || e.altKey || e.metaKey || e.isComposing ||
          e.target.closest('button,dialog,input,textarea,select,[contenteditable],[role=slider]')) return;
      if (e.target!==document.body && !viewport.contains(e.target)) return;
      e.preventDefault();
      space=true;
      root.classList.add('fx-space');
    },opt);
    const releaseSpace=()=>{ space=false;root.classList.remove('fx-space'); };
    document.addEventListener('keyup',e=>{ if (e.code==='Space') releaseSpace(); },opt);
    function endPan() {
      if (!pan) return;
      const {pointer}=pan;
      pan=null;
      viewport.classList.remove('panning');
      if (viewport.hasPointerCapture(pointer)) viewport.releasePointerCapture(pointer);
    }
    window.addEventListener('blur',()=>{releaseSpace();cancelDrag();endPatch();endPan();},{signal:navigation.signal});
    viewport.addEventListener('pointercancel',e=>{if (pan?.pointer===e.pointerId) endPan();},opt);
    document.addEventListener('keydown',e=>{if (e.key==='Escape') cancelDrag();},opt);
    viewport.addEventListener('pointerdown',event=>{
      if (tools.busy()) return;
      if (!space && (event.ctrlKey || event.metaKey) && event.shiftKey && event.button===0 &&
          !event.target.closest('.node,.wire,.fx-card,.fx-frame,.fx-sum,button,input,textarea,select')) {
        event.preventDefault();
        event.stopImmediatePropagation();
        zoomDrag={id:event.pointerId,initial:scale,point:event};
        viewport.setPointerCapture(event.pointerId);
        return;
      }
      const hand=viewport.dataset.tool==='hand';
      if (!((space || hand) && event.button===0 || event.button===1) || drag || cable || pan ||
          event.target.closest('input,textarea,select,[contenteditable]')) return;
      event.stopImmediatePropagation();
      event.preventDefault();
      if (hand) viewport.focus({preventScroll:true});
      pan=hand?{pointer:event.pointerId,x:event.clientX,y:event.clientY,free:true}:
        {pointer:event.pointerId,x:event.clientX+viewport.scrollLeft,y:event.clientY+viewport.scrollTop};
      viewport.setPointerCapture(event.pointerId);
      viewport.classList.add('panning');
    },opt);
  }
  const observer = new ResizeObserver(resize);
  const cancelPatch = event => { if (event.key === 'Escape') endPatch(); };
  document.addEventListener('keydown', cancelPatch);
  observer.observe(viewport);
  const redraw = () => document.hidden ? clearLights() : drawConnections(true);
  document.addEventListener('visibilitychange', redraw);
  reduced.addEventListener('change', redraw);
  resize();
  viewport.scrollLeft = context.scroll.x;
  viewport.scrollTop = context.scroll.y;
  if (state) {
    viewport.onscroll = () => {
      if (positions === context.positions) context.scroll = {x:viewport.scrollLeft,y:viewport.scrollTop};
    };
    if (state.locate) {
      const target=elements.get(state.locate) ?? wires.querySelector(`.wire[data-path="${state.locate}"]`) ?? elements.get(context.selected);
      if (target) {
        const rect=target.getBoundingClientRect(), frame=viewport.getBoundingClientRect();
        viewport.scrollBy(rect.left + rect.width/2 - frame.left - frame.width/2,
          rect.top + rect.height/2 - frame.top - frame.height/2);
        target.classList.add('strip-located');
        (target.querySelector('.node-id:is(button)') ?? (target.matches('button')?target:viewport)).focus({preventScroll:true});
      }
      delete state.locate;
    }
    if (elements.has(state.reveal)) {
      const node = elements.get(state.reveal).getBoundingClientRect();
      const frame = viewport.getBoundingClientRect();
      if (node.left < frame.left || node.right > frame.right || node.top < frame.top || node.bottom > frame.bottom) {
        viewport.scrollBy(node.left + node.width/2 - frame.left - frame.width/2,
          node.top + node.height/2 - frame.top - frame.height/2);
      }
      delete state.reveal;
    }
  }
  return () => {
    if (zoomEditor) { zoomEditor.remove(); zoomEditor = null; }
    endPatch();
    clearLights();
    navigation.abort();
    tools?.dispose();
    document.removeEventListener('keydown', cancelPatch);
    if (positions === context.positions) context.scroll = { x: viewport.scrollLeft, y: viewport.scrollTop };
    observer.disconnect();
    reduced.removeEventListener('change', redraw);
    document.removeEventListener('visibilitychange', redraw);
  };
}
