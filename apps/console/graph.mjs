// SPDX-License-Identifier: AGPL-3.0-only
import { smartLayout } from '../../third_party/audiorouter/layout.mjs';
import { relatedNodeIds } from '../../third_party/audiorouter/related.mjs';
import { bezierLength, cometKeyframes } from '../../third_party/audiorouter/motion.mjs';
import { graph, trace } from '../../packages/routes/mix.mjs';
import { btn, db, meter, name, pic, role, tag, secondaryLabel } from './ui.mjs';

export function graphMarkup({ t, motion }) {
  return `<section id="surface" class="graph-surface">
    <div class="graph-tools">
      <div class="legend"><span>${t('routes')}</span><span>${t('blockedPath')}</span></div>
      <div class="actions">${btn('motion','motion',t('motion'),'',`aria-pressed="${motion}"`)}
        ${btn('arrange','arrange',t('arrange'))}<i class="separator"></i>
        ${btn('out','minus',t('zoomOut'))}<output id="zoom">100%</output>
        ${btn('in','plus',t('zoomIn'))}${btn('fit','fit',t('fit'))}</div>
    </div>
    <div class="viewport"><div class="bounds"><div class="board">
      <svg class="wires" aria-hidden="true"></svg><div class="lights"></div><div class="nodes"></div>
    </div></div></div>
  </section>`;
}

const clamp = (v, min, max) => Math.min(max, Math.max(min, v));
const height = 98;
const padding = 32;
const up = '(prefers-reduced-motion: reduce)';
const reduced = matchMedia(up);

// The canvas stores only presentation coordinates, scoped to this layout.
// No pointer gesture here can issue a command to Hydra.
export function mountGraph(context, choose) {
  const { mix, t } = context;
  const viewport = document.querySelector('.viewport');
  const root = viewport.querySelector('.board');
  const nodes = root.querySelector('.nodes');
  const bounds = viewport.querySelector('.bounds');
  const wires = root.querySelector('.wires');
  const lights = root.querySelector('.lights');
  const session = graph(mix);
  const dense = session.edges.length > 48;
  if (dense) document.querySelector('.legend').textContent = t('dense');
  const sizes = Object.fromEntries(session.nodes.map(item => [item.id, { width: 230, height }]));
  const layout = smartLayout(session, sizes);
  const related = relatedNodeIds(session, context.selected);
  let width, logicalW, logicalH, scale;
  let locations = {};
  let lastSize = '', drag, suppressClick = false;
  const visiblePaths = new Map();

  nodes.innerHTML = session.nodes.map(item => {
    const input = item.kind === 'input';
    const focused = item.id === context.selected;
    const secondary = secondaryLabel(item, t);
    return `<button data-node="${item.id}" data-role="${role(item)}" aria-pressed="${focused}"
      title="${name(item,t)} · ${secondary}" class="node ${input ? 'src' : 'sink'} ${related.size && !related.has(item.id) ? 'unrelated' : ''}">
      <span class="node-id">${pic(item)}<span class="node-copy">
        <strong dir="auto">${name(item,t)}</strong><small dir="auto">${secondary}</small></span>
        <span class="tag">${tag(item)}</span></span>
      <div class="node-lower">${meter(item)}<output data-gain="${item.id}">${db(item.gain)}</output><small>dB</small></div>
      ${input && item.local ? `<span class="patch-jack" data-plug="${item.id}" title="${t('wiring')}" aria-hidden="true"></span>` : ''}
      ${item.mute || item.solo ? `<span class="node-flag">${item.mute ? 'M' : ''}${item.solo ? 'S' : ''}</span>` : ''}
    </button>`;
  }).join('');

  const elements = new Map([...nodes.children].map(element => [element.dataset.node, element]));
  let cable;
  function endPatch() {
    if (!cable) return;
    cable.path.remove();
    cable.target?.classList.remove('patch-hover','patch-remove');
    root.classList.remove('patching');
    cable = null;
    suppressClick = true;
  }
  function patchTo(event) {
    const target = document.elementFromPoint(event.clientX,event.clientY)?.closest('.node.sink');
    const sink = target && nodes.contains(target) ? target : null;
    if (cable.target !== sink) {
      cable.target?.classList.remove('patch-hover','patch-remove');
      cable.target = sink;
      if (sink) {
        const edge = context.mix.edges.find(p => p.sourceNode === cable.id && p.destinationNode === sink.dataset.node);
        sink.classList.add(edge?.enabled ? 'patch-remove' : 'patch-hover');
      }
    }
    const box = root.getBoundingClientRect();
    const from = locations[cable.id];
    const x = from.x + width, y = from.y + height / 2;
    const to = sink && locations[sink.dataset.node];
    const endX = to ? to.x : (event.clientX-box.left)/scale;
    const endY = to ? to.y+height/2 : (event.clientY-box.top)/scale;
    const d = Math.max(50, Math.abs(endX-x)/2);
    cable.path.setAttribute('d', `M${x} ${y} C${x+d} ${y} ${endX-d} ${endY} ${endX} ${endY}`);
    cable.path.classList.toggle('removing', Boolean(sink?.classList.contains('patch-remove')));
  }
  function drawConnections(animate) {
    visiblePaths.clear();
    // A level-only update keeps this canvas mounted. Always read the latest
    // edge gains when a drag, resize or change of motion settings redraws it.
    const paths = trace(context.mix).filter(path => path.enabled && (!dense || !context.selected
      || context.selected === path.sourceNode || context.selected === path.destinationNode));
    const labels = [];
    wires.innerHTML = paths.map(path => {
      const from = locations[path.sourceNode], to = locations[path.destinationNode];
      const x1 = from.x + width, y1 = from.y + height / 2, x2 = to.x, y2 = to.y + height / 2;
      const dx = Math.max(55, Math.abs(x2 - x1) * 0.52);
      const line = `M ${x1},${y1} C ${x1 + dx},${y1} ${x2 - dx},${y2} ${x2},${y2}`;
      const selected = context.selected === path.sourceNode || context.selected === path.destinationNode;
      const fade = related.size && !related.has(path.sourceNode);
      if (path.open && !fade && paths.length <= 32) visiblePaths.set(path.id, { line, path });
      const caption = name(path.input,t) + ' → ' + name(path.bus,t) + ' · ' + t(path.reason) + ' · ';
      const middleX = (x1 + x2) / 2, middleY = (y1 + y2) / 2;
      const space = Math.abs(x2 - x1) > 130 && labels.every(([x,y]) =>
        Math.abs(x - middleX) >= 69 || Math.abs(y - middleY) >= 25);
      const showGain = paths.length <= 14 && space && !fade && (selected || path.gain !== 0);
      if (showGain) labels.push([middleX,middleY]);
      return `<g data-role="${role(path.bus)}" class="wire ${selected ? 'focused' : ''} ${fade ? 'dim' : ''} ${path.open ? '' : 'gated'}">
        <title data-edge-gain="${path.id}" data-caption="${caption}">${caption}${db(path.gain)} dB</title>
        <path d="${line}" class="under"/><path d="${line}" class="line"/>
        <path d="M${x2 - 19},${y2 - 4} l8,4 -8,4" class="arrow"/>
        ${showGain ? `<g class="edge-label" transform="translate(${middleX} ${middleY})">
          <rect x="-32" y="-10" width="64" height="20" rx="6"/>
          <text text-anchor="middle" y="4" data-edge-gain="${path.id}">${db(path.gain)} dB</text></g>` : ''}
        <path d="${line}" data-source="${path.sourceNode}" class="hit"/></g>`;
    }).join('');
    lights.replaceChildren();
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

  function place(id, x, y) {
    const point = { x: Math.round(x), y: Math.round(y) };
    locations[id] = point;
    elements.get(id).style.transform = `translate(${point.x}px,${point.y}px)`;
  }

  function resize() {
    const { clientWidth: w, clientHeight: h } = viewport;
    if (!w || !h || lastSize === w + ':' + h) return;
    lastSize = w + ':' + h;
    logicalW = Math.max(462, w);
    const compact = logicalW < 630;
    root.classList.toggle('compact', compact);
    width = compact ? Math.round(logicalW * 0.365) : clamp(Math.round(logicalW * 0.285), 216, 290);
    const contentH = Math.max(0, ...Object.values(layout).map(p => p.y + height));
    logicalH = Math.max(h, contentH + padding * 2);
    const fitted = Math.min(1, w / logicalW, h / logicalH);
    // Very large sessions remain scrollable at a readable scale.
    scale = context.zoom === 'fit' ? fitted : context.zoom || Math.min(w / logicalW, Math.max(0.72, fitted));
    bounds.style.width = Math.ceil(logicalW * scale) + 'px';
    bounds.style.height = Math.ceil(logicalH * scale) + 'px';
    root.style.width = logicalW + 'px';
    root.style.height = logicalH + 'px';
    root.style.transform = `scale(${scale})`;
    document.getElementById('zoom').textContent = Math.round(scale * 100) + '%';
    const inset = compact ? 16 : Math.round(clamp(logicalW * 0.07, padding, 88));
    for (const item of session.nodes) {
      const point = context.positions.get(item.id);
      const x = point ? point.x * (logicalW - width) : item.kind === 'input' ? inset : logicalW - width - inset;
      const y = point ? point.y * (logicalH - height) : layout[item.id].y + (logicalH - contentH) / 2;
      elements.get(item.id).style.width = width + 'px';
      place(item.id, x, y);
    }
    drawConnections(true);
  }

  function move(event) {
    if (!drag || event.pointerId !== drag.pointer) return;
    const dx = (event.clientX - drag.clientX) / scale;
    const dy = (event.clientY - drag.clientY) / scale;
    if (!drag.moved && Math.hypot(dx,dy) < 5) return;
    drag.moved = true;
    const x = clamp(drag.x + dx, 12, logicalW - width - 12);
    const y = clamp(drag.y + dy, 12, logicalH - height - 12);
    place(drag.id, x, y);
    context.positions.set(drag.id, { x: x / (logicalW - width), y: y / (logicalH - height) });
    drawConnections(false);
  }

  nodes.onpointerdown = event => {
    const node = event.target.closest('[data-node]');
    if (!node || event.button !== 0 || drag || cable) return;
    suppressClick = false;
    node.setPointerCapture(event.pointerId);
    const id = node.dataset.node;
    if (event.target.closest('[data-plug]') && context.patch && !context.live) {
      const path = document.createElementNS('http://www.w3.org/2000/svg','path');
      path.classList.add('patch-line');
      wires.append(path);
      root.classList.add('patching');
      cable = {path, id, pointer:event.pointerId};
      patchTo(event);
      return;
    }
    drag = { id, ...locations[id], clientX: event.clientX, clientY: event.clientY, pointer: event.pointerId };
  };
  nodes.onpointermove = event => {
    if (cable?.pointer === event.pointerId) patchTo(event);
    else move(event);
  };
  nodes.onpointerup = event => {
    if (cable?.pointer !== event.pointerId) return;
    patchTo(event);
    const source = cable.id, sink = cable.target?.dataset.node;
    endPatch();
    if (sink) context.patch(source,sink);
  };
  nodes.onlostpointercapture = event => {
    if (cable?.pointer === event.pointerId) endPatch();
    if (drag?.pointer !== event.pointerId) return;
    suppressClick = drag.moved;
    drag = null;
    if (suppressClick) drawConnections(true);
  };
  nodes.onclick = event => {
    const node = event.target.closest('[data-node]');
    if (node && (!suppressClick || event.detail === 0)) choose(node.dataset.node);
    suppressClick = false;
  };
  wires.onclick = event => { if (event.target.dataset.source) choose(event.target.dataset.source); };
  const observer = new ResizeObserver(resize);
  const cancelPatch = event => { if (event.key === 'Escape') endPatch(); };
  document.addEventListener('keydown', cancelPatch);
  observer.observe(viewport);
  const redraw = () => drawConnections(true);
  document.addEventListener('visibilitychange', redraw);
  reduced.addEventListener('change', redraw);
  resize();
  viewport.scrollLeft = context.scroll.x;
  viewport.scrollTop = context.scroll.y;
  return () => {
    endPatch();
    document.removeEventListener('keydown', cancelPatch);
    context.scroll = { x: viewport.scrollLeft, y: viewport.scrollTop };
    observer.disconnect();
    reduced.removeEventListener('change', redraw);
    document.removeEventListener('visibilitychange', redraw);
  };
}
