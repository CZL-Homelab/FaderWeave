// SPDX-License-Identifier: AGPL-3.0-only
import { icon } from '../console/ui.mjs';

let sequence = 0;

// A compact toolbar entry for local canvas preferences. This module owns only
// its controls and listeners; pointer gestures and preference storage stay with
// the caller.
export function canvasNavigation({ viewport, zh, preferences, onTemplates, onChange, hand=false, onTool } = {}) {
  const inert = () => ({ dispose() {} });
  if (!viewport || typeof viewport.closest !== 'function') return inert();
  const workspace = viewport.closest('.graph-workspace');
  const tools = workspace && typeof workspace.querySelector === 'function'
    ? workspace.querySelector('.graph-tools') : null;
  if (!workspace || !tools) return inert();

  const doc = viewport.ownerDocument || (typeof document !== 'undefined' ? document : null);
  if (!doc || typeof doc.createElement !== 'function') return inert();

  const tr = (cn, en) => zh ? cn : en;
  const prefs = preferences && typeof preferences === 'object' ? preferences : {};
  const id = `canvas-navigation-${++sequence}`;
  const cleanups = [];
  let open = false;
  let disposed = false;

  function listen(target, type, fn, options) {
    if (!target || typeof target.addEventListener !== 'function') return;
    target.addEventListener(type, fn, options);
    cleanups.push(() => target.removeEventListener?.(type, fn, options));
  }

  const root = doc.createElement('div');
  root.className = 'canvas-nav';
  root.dataset.canvasNavigation = '';

  // ComfyUI's Select / Hand switch is independent of the wheel preference.
  // Keep this menu local to the graph. A remount keeps the active tool but
  // never writes a lock into a saved scene or the navigation preference.
  const tool = doc.createElement('button');
  tool.type = 'button';
  tool.className = 'tool canvas-nav-button canvas-tool';
  tool.dataset.canvasTool = '';
  tool.setAttribute('aria-haspopup','menu');
  tool.setAttribute('aria-expanded','false');
  tool.setAttribute('aria-controls',id+'-tool');
  const toolsMenu = doc.createElement('div');
  toolsMenu.id = id+'-tool';
  toolsMenu.hidden = true;
  toolsMenu.className = 'canvas-tool-menu';
  toolsMenu.setAttribute('role','menu');
  toolsMenu.setAttribute('aria-label',tr('画布工具','Canvas tool'));
  const choices = [tr('选择','Select'),tr('抓手','Hand')].map((label,index)=>{
    const item=doc.createElement('button');
    const key=index?'H':'V';
    item.type='button';
    item.dataset.tool=index?'hand':'select';
    item.setAttribute('role','menuitemradio');
    item.setAttribute('aria-label',label);
    item.setAttribute('aria-keyshortcuts',key);
    item.innerHTML=icon(index?'hand':'cursor',16)+label+'<kbd>'+key+'</kbd>';
    listen(item,'click',()=>chooseTool(!!index));
    toolsMenu.append(item);
    return item;
  });
  function syncTool() {
    const current=choices[Number(hand)];
    tool.dataset.canvasTool=current.dataset.tool;
    tool.title=toolsMenu.getAttribute('aria-label')+' · '+current.getAttribute('aria-label')+' (V / H)';
    tool.setAttribute('aria-label',tool.title);
    tool.innerHTML=icon(hand?'hand':'cursor',16)+icon('down',12);
    for (const item of choices) {
      item.tabIndex=item===current?0:-1;
      item.setAttribute('aria-checked',String(item===current));
    }
  }
  function toolMenu(show) {
    toolsMenu.hidden=!show;
    tool.setAttribute('aria-expanded',String(show));
    if (show) {
      setOpen(false);
      choices[Number(hand)].focus({preventScroll:true});
    }
  }
  function chooseTool(next) {
    toolMenu(false);
    setOpen(false);
    if (next!==hand && onTool?.(next)===false) return;
    hand=next;
    templates.disabled=hand;
    syncTool();
    viewport.focus({preventScroll:true});
  }
  listen(tool,'click',()=>toolMenu(toolsMenu.hidden));
  listen(tool,'keydown',e=>{
    if (e.key==='ArrowDown' || e.key==='ArrowUp') {
      e.preventDefault();
      toolMenu(true);
    }
  });
  listen(toolsMenu,'keydown',e=>{
    if (e.key==='Escape') {
      e.preventDefault();
      e.stopPropagation();
      toolMenu(false);
      tool.focus({preventScroll:true});
    } else if (e.key==='ArrowDown' || e.key==='ArrowUp') {
      e.preventDefault();
      const next=choices[e.target===choices[0]?1:0];
      next.focus({preventScroll:true});
    }
  });
  listen(toolsMenu,'focusout',e=>{
    if (!toolsMenu.contains(e.relatedTarget) && e.relatedTarget!==tool) toolMenu(false);
  });
  listen(doc,'keydown',e=>{
    if (e.defaultPrevented || e.isComposing || e.keyCode===229 || e.ctrlKey || e.metaKey || e.altKey || e.shiftKey ||
        e.target.closest('input,textarea,select,dialog,[contenteditable],.patch-menu') ||
        (e.target!==doc.body && !workspace.contains(e.target)) || doc.querySelector('dialog[open]')) return;
    const key=e.key.toLowerCase();
    if (key!=='h' && key!=='v') return;
    e.preventDefault();
    if (!e.repeat) chooseTool(key==='h');
  });

  const templates = doc.createElement('button');
  templates.type = 'button';
  templates.className = 'tool canvas-nav-button canvas-nav-templates';
  templates.dataset.canvasTemplates = '';
  const templateLabel = tr('模板', 'Templates');
  templates.textContent = templateLabel;
  templates.title = templateLabel;
  templates.setAttribute('aria-label', templateLabel);

  const settings = doc.createElement('button');
  settings.type = 'button';
  settings.className = 'tool canvas-nav-button canvas-nav-settings';
  settings.dataset.canvasSettings = '';
  settings.setAttribute('aria-haspopup', 'dialog');
  settings.setAttribute('aria-expanded', 'false');
  settings.setAttribute('aria-controls', id);
  const settingsLabel = tr('画布设置', 'Canvas settings');
  settings.textContent = tr('设置', 'Settings');
  settings.title = settingsLabel;
  settings.setAttribute('aria-label', settingsLabel);

  const panel = doc.createElement('div');
  panel.className = 'canvas-nav-panel';
  panel.id = id;
  panel.hidden = true;
  panel.setAttribute('role', 'dialog');
  panel.setAttribute('aria-label', settingsLabel);

  const heading = doc.createElement('div');
  heading.className = 'canvas-nav-heading';
  heading.textContent = settingsLabel;
  heading.setAttribute('aria-hidden', 'true');

  const form = doc.createElement('div');
  form.className = 'canvas-nav-body';

  const modeGroup = doc.createElement('div');
  modeGroup.className = 'canvas-nav-group';
  modeGroup.setAttribute('role', 'radiogroup');
  const modeLabel = tr('导航方式', 'Navigation');
  modeGroup.setAttribute('aria-label', modeLabel);

  const modeTitle = doc.createElement('div');
  modeTitle.className = 'canvas-nav-label';
  modeTitle.textContent = modeLabel;

  function modeOption(value, label, hint, checked) {
    const row = doc.createElement('label');
    row.className = 'canvas-nav-option';
    row.dataset.canvasMode = value;

    const input = doc.createElement('input');
    input.type = 'radio';
    input.name = id + '-mode';
    input.value = value;
    input.checked = checked;

    const copy = doc.createElement('span');
    copy.className = 'canvas-nav-copy';

    const name = doc.createElement('strong');
    name.textContent = label;

    const detail = doc.createElement('small');
    detail.textContent = hint;

    copy.append(name, detail);
    row.append(input, copy);
    listen(input, 'change', () => {
      if (!input.checked) return;
      prefs.mode = value;
      sync();
      onChange?.();
    });
    return { row, input };
  }

  const currentMode = () => prefs.mode === 'standard' ? 'standard' : 'drag';
  const standard = modeOption(
    'standard',
    tr('标准', 'Standard'),
    tr('左拖框选 · 滚轮平移 · Ctrl+滚轮缩放', 'Drag to select · Wheel pans · Ctrl+wheel zooms'),
    currentMode() === 'standard'
  );
  const drag = modeOption(
    'drag',
    tr('拖动', 'Drag'),
    tr('左拖平移 · 滚轮缩放', 'Drag to pan · Wheel zooms'),
    currentMode() === 'drag'
  );

  const shared = doc.createElement('p');
  shared.className = 'canvas-nav-note';
  shared.textContent = tr('空格 / 中键拖动始终平移', 'Space / middle drag always pans');

  modeGroup.append(modeTitle, standard.row, drag.row, shared);

  const guidesRow = doc.createElement('label');
  guidesRow.className = 'canvas-nav-option canvas-nav-guides';
  guidesRow.dataset.canvasGuidesOption = '';
  const guidesInput = doc.createElement('input');
  guidesInput.type = 'checkbox';
  guidesInput.dataset.canvasGuides = '';
  guidesInput.checked = prefs.guides !== false;
  const guidesCopy = doc.createElement('span');
  guidesCopy.className = 'canvas-nav-copy';
  const guidesName = doc.createElement('strong');
  guidesName.textContent = tr('对齐参考线', 'Alignment guides');
  guidesCopy.append(guidesName);
  guidesRow.append(guidesInput, guidesCopy);
  listen(guidesInput, 'change', () => {
    prefs.guides = !!guidesInput.checked;
    sync();
    onChange?.();
  });

  form.append(modeGroup, guidesRow);
  panel.append(heading, form);
  root.append(tool, toolsMenu, templates, settings, panel);

  const actions = tools.querySelector('.actions');
  if (actions) actions.prepend(root);
  else tools.append(root);

  function sync() {
    const mode = currentMode();
    standard.input.checked = mode === 'standard';
    drag.input.checked = mode === 'drag';
    guidesInput.checked = prefs.guides !== false;
    templates.disabled=hand;
    root.dataset.mode = mode;
    root.dataset.guides = String(prefs.guides !== false);
  }

  function setOpen(next, restoreFocus = false) {
    if (open === next) return;
    open = next;
    panel.hidden = !open;
    settings.setAttribute('aria-expanded', String(open));
    root.classList.toggle('canvas-nav-open', open);
    if (open) {
      sync();
      panel.querySelector('input:checked')?.focus({preventScroll:true});
    }
    else if (restoreFocus) settings.focus?.({ preventScroll: true });
  }

  listen(templates, 'click', () => {
    if (disposed) return;
    setOpen(false);
    onTemplates?.();
  });
  listen(settings, 'click', event => {
    event.preventDefault?.();
    toolMenu(false);
    setOpen(!open);
  });
  listen(doc, 'pointerdown', event => {
    if (!toolsMenu.hidden && !toolsMenu.contains(event.target) && !tool.contains(event.target)) toolMenu(false);
    if (!open || disposed) return;
    const target = event?.target;
    if (target && root.contains?.(target)) return;
    setOpen(false);
  });
  listen(root,'focusout',event=>{
    if (open && event.relatedTarget && !root.contains(event.relatedTarget)) setOpen(false);
  });
  listen(doc, 'keydown', event => {
    if (!open || disposed || event?.key !== 'Escape') return;
    event.preventDefault?.();
    event.stopPropagation?.();
    setOpen(false, true);
  });

  syncTool();
  sync();

  return {
    select() { if (hand) chooseTool(false); },
    dispose() {
      if (disposed) return;
      disposed = true;
      open = false;
      for (const cleanup of cleanups.splice(0)) cleanup();
      root.remove?.();
      if (root.parentNode && typeof root.parentNode.removeChild === 'function')
        root.parentNode.removeChild(root);
    }
  };
}
