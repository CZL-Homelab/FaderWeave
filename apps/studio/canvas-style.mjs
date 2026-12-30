// SPDX-License-Identifier: AGPL-3.0-only
const hex=/^#[0-9a-f]{6}$/i;
const shapes=['round','box','card'];
const colors=['#62d4b5','#63b3ff','#9794ff','#bf88f5','#eb80b7','#f47d78','#ffab61','#f6cf64','#acce6e','#97a4b6'];

export function cleanStyle(value) {
  const result={};
  if (typeof value?.color==='string' && hex.test(value.color)) result.color=value.color.toLowerCase();
  if (shapes.includes(value?.shape)) result.shape=value.shape;
  return result;
}

export function paintStyle(el,value) {
  const {shape,color}=cleanStyle(value);
  if (shape) el.dataset.shape=shape;
  else delete el.dataset.shape;
  if (color) el.style.setProperty('--canvas-tint',color);
  else el.style.removeProperty('--canvas-tint');
  el.toggleAttribute('data-tinted',!!color);
}

// Owned by one mount. Discard an open preview when the scene changes.
export function canvasDialog(viewport,zh) {
  let current;
  function close() {
    if (!current) return;
    const dialog=current;
    current=null;
    dialog.close();
    dialog.remove();
    if (viewport.isConnected) viewport.focus({preventScroll:true});
  }
  function show(title) {
    close();
    const dialog=current=document.createElement('dialog');
    dialog.className='canvas-dialog';
    dialog.setAttribute('aria-labelledby','canvas-dlg-title');
    dialog.innerHTML='<header><h2 id="canvas-dlg-title"></h2><button type="button" data-dismiss>×</button></header><div class="canvas-body"></div>';
    dialog.querySelector('h2').textContent=title;
    const exit=dialog.querySelector('[data-dismiss]');
    exit.setAttribute('aria-label',zh?'关闭':'Close');
    exit.onclick=close;
    dialog.oncancel=e=>{e.preventDefault();close();};
    dialog.addEventListener('close',()=>{if (current===dialog) close();});
    document.body.append(dialog);
    dialog.showModal();
    return dialog.querySelector('.canvas-body');
  }
  return {show,close};
}

export function styleEditor(dialog,zh,title,initial,apply) {
  const tr=(cn,en)=>zh?cn:en;
  const body=dialog.show(title);
  const draft=cleanStyle(initial);
  body.innerHTML=`<div class="canvas-specimen"><strong></strong><i></i><i></i></div>
    <div class="canvas-shapes"></div>
    <div class="canvas-palette"></div>
    <label class="canvas-hex">${tr('自定义颜色','Custom color')}
      <input type="color" aria-label="${tr('调色盘','Color picker')}">
      <input type="text" aria-label="${tr('十六进制颜色','Hex color')}" maxlength="7" autocomplete="off" spellcheck="false">
    </label>
    <footer><button data-reset>${tr('恢复默认','Reset')}</button>
      <button data-apply class="canvas-primary">${tr('应用','Apply')}</button></footer>`;
  const get=s=>body.querySelector(s), sample=get('.canvas-specimen');
  sample.querySelector('strong').textContent=tr('样式预览','Preview');
  const picker=get('[type=color]'),field=get('[type=text]'),done=get('[data-apply]');
  const changed=new Set();
  function refresh() {
    paintStyle(sample,draft);
    picker.value=draft.color || colors[0];
    field.value=draft.color || '';
    field.removeAttribute('aria-invalid');
    field.placeholder=tr('自动','Auto');
    done.disabled=false;
    for (const btn of body.querySelectorAll('[data-swatch]'))
      btn.setAttribute('aria-pressed',String(btn.dataset.swatch===draft.color));
    for (const btn of body.querySelectorAll('button[data-shape]'))
      btn.setAttribute('aria-pressed',String(btn.dataset.shape===(draft.shape || 'round')));
  }
  function pick(color) {
    changed.add('color');
    draft.color=color;
    refresh();
  }
  shapes.forEach((shape,i)=>{
    const btn=document.createElement('button');
    btn.dataset.shape=shape;
    btn.textContent=[tr('圆角','Round'),tr('直角','Box'),tr('对角','Card')][i];
    btn.onclick=()=>{changed.add('shape');draft.shape=shape;refresh();};
    get('.canvas-shapes').append(btn);
  });
  for (const color of colors) {
    const btn=document.createElement('button');
    btn.dataset.swatch=color;
    btn.style.backgroundColor=color;
    btn.title=color;
    btn.setAttribute('aria-label',color);
    btn.onclick=()=>pick(color);
    get('.canvas-palette').append(btn);
  }
  picker.oninput=()=>pick(picker.value);
  field.oninput=()=>{
    const color=field.value.trim();
    if (!color || hex.test(color)) pick(color.toLowerCase());
    else { done.disabled=true; field.setAttribute('aria-invalid','true'); }
  };
  get('[data-reset]').onclick=()=>{
    changed.add('shape');
    delete draft.shape;
    pick('');
  };
  done.onclick=()=>{
    // Changing the shape on a multiselection preserves individual colours.
    apply(value=>cleanStyle({...value,...Object.fromEntries([...changed].map(k=>[k,draft[k]]))}));
    dialog.close();
  };
  refresh();
  get('button[aria-pressed=true]')?.focus();
}
