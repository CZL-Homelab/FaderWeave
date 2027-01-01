// SPDX-License-Identifier: AGPL-3.0-only
// Run in the head before the first paint, including the offline file. No access
// to mixer state, the desktop bridge or the phone session.
(() => {
  'use strict';
  const { surface } = document.currentScript.dataset;
  const phone = surface === 'phone';
  const pad = surface === 'pad';
  const studioKey = 'fw.theme';
  const bypassKey='fw.studio.bypass.v1';
  const key = phone ? 'fw.phone.theme' : pad ? 'fw.pad.theme' : studioKey;
  const fallback = phone ? 'system' : pad ? 'inherit' : 'graphite';
  const palettes = ['graphite', 'daylight', 'amber', 'contrast'];
  const defaults = ['daylight','graphite'];
  // Keep the original system preference and the portable accent JSON intact.
  // A local mapping may only refer to two built-in palettes.
  function systemPair(value) {
    if (value==='system') return defaults;
    if (phone || typeof value!=='string' || value.length>32 || !value.startsWith('system:')) return;
    const pair=value.slice(7).split(':');
    if (pair.length===2 && pair.every(name=>palettes.includes(name))) return pair;
  }
  // Loaded in the head before stylesheets. These are the most demanding
  // normal/selected surfaces and the text used on filled accent buttons.
  // The browser suite compares them with the rendered palette values.
  const bases = {
    graphite:['#63e1ba','#2e363e','#191d21','#081816'],
    daylight:['#07539f','#d9e4f2','#ffffff','#ffffff'],
    amber:['#f9c478','#473831','#271f1b','#331e0b'],
    contrast:['#9afaff','#303030','#090909','#000000']
  };
  const maxBytes = 1024;
  const rgb = hex=>[1,3,5].map(i=>parseInt(hex.slice(i,i+2),16));
  function luminance(channels) {
    const [r,g,b] = channels.map(byte=>{
      const c = byte/255;
      return c<=.04045 ? c/12.92 : ((c+.055)/1.055)**2.4;
    });
    return .2126*r+.7152*g+.0722*b;
  }
  function ratio(a,b) {
    const x=luminance(a), y=luminance(b);
    return (Math.max(x,y)+.05)/(Math.min(x,y)+.05);
  }
  function readable(base,accent) {
    const [,selected,surface,ink] = bases[base].map(rgb);
    const color = rgb(accent);
    const tint = weight=>surface.map((c,i)=>Math.round(c+(color[i]-c)*weight));
    return [selected,surface,ink,tint(.1)].every(bg=>ratio(color,bg)>=4.5) &&
      [selected,surface,tint(.1)].every(bg=>ratio(tint(.76),bg)>=3);
  }
  function validate(data) {
    if (!data || typeof data!=='object' || Array.isArray(data) || Object.keys(data).length!==4 ||
        data.v!==1 || !palettes.includes(data.base) || typeof data.name!=='string' ||
        !/^[\p{L}\p{N}][\p{L}\p{M}\p{N} _-]{0,23}$/u.test(data.name) || data.name!==data.name.trim() ||
        typeof data.accent!=='string' || !/^#[0-9a-f]{6}$/i.test(data.accent) ||
        !readable(data.base,data.accent)) return null;
    return {v:1,name:data.name,base:data.base,accent:data.accent.toLowerCase()};
  }
  function parse(raw) {
    // The flat format has exactly four separators. No accepted value may
    // contain a colon. Reject duplicate keys before JSON.parse folds them.
    if (typeof raw!=='string' || raw.length>maxBytes || new TextEncoder().encode(raw).length>maxBytes ||
        raw.split(':').length!==5) return null;
    try { return validate(JSON.parse(raw)); } catch { return null; }
  }
  const serialize = value=>typeof value==='string' ? value : JSON.stringify(value);
  function read(name, defaultChoice) {
    try {
      const value = localStorage.getItem(name);
      if (palettes.includes(value) || systemPair(value)) return value;
      if (!phone && value) return parse(value) ?? defaultChoice;
    } catch { /* Optional preferences. */ }
    return defaultChoice;
  }
  const root = document.documentElement;
  const isStudio=root.dataset.mode==='studio' && !phone && !pad;
  const initialBypass={color:'#b68aff',opacity:28};
  let bypass=initialBypass;
  function showBypass(value) {
    root.style.setProperty('--bypass',value.color);
    root.style.setProperty('--bypass-opacity',value.opacity+'%');
  }
  if (isStudio) {
    try {
      const stored=JSON.parse(localStorage.getItem(bypassKey));
      if (typeof stored?.color==='string' && /^#[a-f0-9]{6}$/i.test(stored.color) &&
          Number.isInteger(stored.opacity) && stored.opacity>=10 && stored.opacity<=60)
        bypass={color:stored.color,opacity:stored.opacity};
    } catch { /* Use the built-in canvas tint. */ }
    showBypass(bypass);
  }
  const light = matchMedia('(prefers-color-scheme: light)');
  let studio = pad && read(studioKey,'graphite');
  let saved = read(key,fallback), undo, picker;
  const preference = () => saved === 'inherit' ? studio : saved;
  const resolve = choice => systemPair(choice)?.[light.matches ? 0 : 1] ?? choice.base ?? choice;

  function apply(choice) {
    const name = resolve(choice);
    if (root.dataset.theme !== name) root.dataset.theme = name;
    if (choice.accent) root.style.setProperty('--a',choice.accent);
    else root.style.removeProperty('--a');
  }
  function browserColor() {
    const meta = document.querySelector('meta[name=theme-color]');
    if (meta) meta.content = getComputedStyle(root).getPropertyValue('--bg').trim();
  }
  function sync() {
    if (!picker?.preview) {
      apply(preference());
      if (document.readyState !== 'loading') browserColor();
    }
    picker?.refresh();
  }
  function follow() {
    if (systemPair(preference())) light.addEventListener('change', sync);
    else light.removeEventListener('change', sync);
    sync();
  }
  follow();
  document.addEventListener('DOMContentLoaded', browserColor, { once:true });
  // Keep Studio's latest confirmed choice even during an override. Returning
  // to inheritance or cancelling a preview must not restore a stale palette.
  window.addEventListener('storage', event => {
    const own = event.key === key || event.key === null;
    const parent = pad && (event.key === studioKey || event.key === null);
    if (!own && !parent) return;
    try {
      if (event.storageArea !== localStorage) return;
    } catch { return; }
    if (parent) studio = read(studioKey,'graphite');
    if (own) {
      saved = read(key,fallback);
      undo = undefined;
    }
    if (own || saved === 'inherit') follow();
  });

  function open() {
    const zh = root.lang.startsWith('zh');
    const text = (cn,en) => zh ? cn : en;
    const names = zh ? ['石墨','晴昼','暖夜','高对比度'] : ['Graphite','Daylight','Amber','High contrast'];
    const dialog = document.createElement('dialog');
    dialog.id = 'theme-picker';
    if (pad) dialog.className = 'pad-theme';
    dialog.setAttribute('aria-labelledby','theme-title');
    dialog.setAttribute('aria-describedby','theme-hint');
    // These examples are fixed, even when a mix or an observer is running.
    const sample = `<span>A2 <b>−9.6 dBFS</b></span><i></i>
      <span><span>${text('主麦','Mic')}</span><em>
        <svg aria-hidden="true" viewBox="0 0 24 24" width="15" height="15" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round">
          <path d="M3 3l18 18M9 5a3 3 0 0 1 6 0v5M9 9v2a3 3 0 0 0 4 3M5 10v1a7 7 0 0 0 11 6m3-6v-1M12 18v4m-3 0h6"/>
        </svg>${text('已静音','Muted')}</em></span>`;
    dialog.innerHTML = `<div class="theme-row">
        <h2 id="theme-title">${pad ? text('小窗外观','Panel theme') : text('外观','Appearance')}</h2>
        <button data-choice="system">${text('跟随系统','Use system')}</button>
      </div>
      <p class="theme-forced">${text('系统强制颜色已开启，退出后显示所选配色。','Forced colors are active. Your palette will appear when they turn off.')}</p>
      <div class="theme-grid">${palettes.map((name,i) => `
        <button data-palette="${name}">
          <span class="theme-sample" data-theme="${name}" aria-hidden="true">${sample}</span>
          <span class="theme-name">${names[i]}</span>
        </button>`).join('')}
      </div>
      <p id="theme-hint">${text('卡片使用模拟读数。点选即应用，方向键预览，Enter 确认，Esc 取消。','Sample readings. Click to apply, use arrows to preview, Enter to save or Esc to cancel.')}</p>
      <div class="theme-row">
        <button data-choice="undo">${text('撤销','Undo')}</button>
        <button data-choice="reset">${pad ? text('跟随主窗口','Follow Studio') : text('恢复默认','Restore default')}</button>
        <button data-choice="cancel">${text('取消','Cancel')}</button>
      </div>
      <p role="status"></p>`;
    const cards = [...dialog.querySelectorAll('[data-palette]')];
    const button = choice => dialog.querySelector('[data-choice=' + choice + ']');
    const options = palettes.map((name,i)=>`<option value="${name}">${names[i]}</option>`).join('');
    function systemPanel() {
      const group=document.createElement('div');
      group.className='system-theme';
      group.innerHTML=`<button data-choice="pair" aria-expanded="false" aria-controls="theme-pair">
          ${text('设置明暗配色','Light and dark palettes')}</button>
        <div id="theme-pair" hidden>
          <div class="theme-row">
            <label>${text('系统浅色','System light')}<select id="theme-light">${options}</select></label>
            <label>${text('系统深色','System dark')}<select id="theme-dark">${options}</select></label>
          </div>
          <p>${text('选色仅预览。应用后随系统明暗切换。','Preview a palette here. Apply to follow your system.')}</p>
          <button data-choice="follow">${text('应用并跟随系统','Apply and follow system')}</button>
        </div>`;
      dialog.querySelector('#theme-hint').after(group);
      const editor=group.querySelector('#theme-pair');
      const inputs=[...editor.querySelectorAll('select')];
      function toggle(open) {
        if (open) custom.hide();
        editor.hidden=!open;
        button('pair').setAttribute('aria-expanded',String(open));
        picker.preview=undefined;
        sync();
        if (open) {
          const pair=systemPair(preference()) ?? defaults;
          inputs.forEach((select,index)=>{ select.value=pair[index]; });
          inputs[0].focus();
        }
      }
      button('pair').onclick=()=>toggle(editor.hidden);
      editor.onchange=event=>{
        picker.preview=event.target.value;
        apply(picker.preview);
        refresh();
      };
      button('follow').onclick=()=>{
        const pair=inputs.map(select=>select.value);
        if (pair.every(name=>palettes.includes(name)))
          commit(pair.every((name,i)=>name===defaults[i]) ? 'system' : 'system:'+pair.join(':'));
      };
      return {hide() { if (!editor.hidden) toggle(false); }};
    }
    function customPanel() {
      const custom = document.createElement('div');
      custom.className = 'custom-theme';
      const themeLabel = text('自定义强调色','Custom accent');
      custom.innerHTML = `<button type="button" data-choice="custom" aria-expanded="false" aria-controls="theme-editor"></button>
        <div id="theme-editor" hidden>
          <div class="theme-inputs">
            <label>${text('名称','Name')}<input id="theme-name" type="text" maxlength="24" autocomplete="off"></label>
            <label>${text('底色','Base')}<select id="theme-base">${options}</select></label>
            <label>${text('强调色','Accent')}<span><input id="theme-color" type="color" aria-label="${text('选择强调色','Pick accent')}">
              <input id="theme-hex" type="text" maxlength="7" autocomplete="off" spellcheck="false" aria-label="${text('十六进制颜色','Hex color')}"></span></label>
          </div>
          <p>${text('仅预览。名称限 24 字，文字对比度至少 4.5∶1。','Preview only. Up to 24 characters. Text contrast must reach 4.5∶1.')}</p>
          <div class="theme-row">
            <input type="file" id="theme-file" accept=".json,application/json" hidden>
            <button data-choice="import">${text('导入','Import')}</button>
            <button data-choice="json" aria-expanded="false" aria-controls="theme-data">JSON</button>
            <a id="theme-export" download="FaderWeave-theme.json">${text('导出','Export')}</a>
            <button data-choice="apply">${text('应用','Apply')}</button>
          </div>
          <div id="theme-data" hidden>
            <label>JSON · 1 KiB<textarea id="theme-json" rows="4" maxlength="${maxBytes+1}" spellcheck="false"></textarea></label>
            <button data-choice="read">${text('预览 JSON','Preview JSON')}</button>
          </div>
        </div>`;
      dialog.querySelector('#theme-hint').after(custom);
      const el = name=>custom.querySelector('#theme-'+name);
      const editor = el('editor'), file = el('file'), data = el('data'), json = el('json');
      const base = el('base'), name = el('name'), color = el('color'), hex = el('hex');
      const download = el('export'), status = dialog.querySelector('[role=status]');
      const invalid = text('主题无效。请检查名称、十六进制颜色和对比度。','Invalid theme. Check its name, hex color and contrast.');
      let draft, ticket=0;
      function caption() {
        const active = typeof preference()==='object' ? preference().name : '';
        button('custom').textContent = themeLabel+(active?' · '+active:'');
      }
      function preview(value) {
        ++ticket;
        draft = value;
        button('apply').disabled = !draft;
        download.hidden = !draft;
        status.textContent = draft ? '' : invalid;
        if (draft) {
          const raw = JSON.stringify(draft,null,2);
          download.href = 'data:application/json;charset=utf-8,'+encodeURIComponent(raw);
          json.value = raw;
        } else download.removeAttribute('href');
        picker.preview = draft ?? undefined;
        apply(draft ?? preference());
        refresh();
      }
      function populate(value) {
        if (value) {
          name.value = value.name;
          base.value = value.base;
          color.value = hex.value = value.accent;
        }
        preview(value);
      }
      function toggle(open) {
        ++ticket;
        if (open) system.hide();
        editor.hidden = !open;
        button('custom').setAttribute('aria-expanded',String(open));
        if (open) {
          const current = picker.preview ?? preference();
          const base = resolve(current);
          populate(typeof current==='object' ? current : {
            v:1,name:text('我的主题','My theme'),base,accent:bases[base][0]
          });
          name.focus();
          name.select();
        } else {
          picker.preview = undefined;
          status.textContent = '';
          sync();
        }
      }
      custom.addEventListener('input',event=>{
        const target = event.target;
        if (target===json) {
          ++ticket;
          button('apply').disabled = true;
          download.hidden = true;
          status.textContent = text('先预览 JSON，再应用。','Preview the JSON before applying.');
          return;
        }
        if (target===file) return;
        if (target===base) color.value = hex.value = bases[base.value][0];
        if (target===color) hex.value = color.value;
        if (/^#[0-9a-f]{6}$/i.test(hex.value)) color.value = hex.value;
        preview(validate({v:1,base:base.value,name:name.value,accent:hex.value}));
      });
      file.addEventListener('change',async()=>{
        const chosen = file.files[0];
        if (!chosen) return;
        file.value = '';
        const request = ++ticket;
        let result = null;
        if (chosen.size<=maxBytes) {
          try { result = parse(await chosen.text()); } catch { /* Invalid or unavailable. */ }
        }
        if (request===ticket && dialog.open) populate(result);
      });
      custom.addEventListener('click',event=>{
        const action = event.target.closest('button')?.dataset.choice;
        if (action==='custom') toggle(editor.hidden);
        if (action==='apply' && draft && !button('apply').disabled) commit(draft);
        if (action==='import') file.click();
        if (action==='read') populate(parse(json.value));
        if (action==='json') {
          data.hidden = !data.hidden;
          button('json').setAttribute('aria-expanded',String(!data.hidden));
          if (!data.hidden) { json.focus(); json.select(); }
        }
      });
      return {caption,hide() { if (!editor.hidden) toggle(false); }};
    }
    const custom = phone ? null : customPanel();
    const system = phone ? null : systemPanel();
    if (isStudio) {
      const panel=document.createElement('details');
      panel.className='theme-bypass';
      panel.innerHTML=`<summary>${text('画布 · 旁路外观','Canvas · Bypass appearance')}</summary>
        <div class="theme-row">
          <label>${text('遮罩颜色','Tint')} <input id="bypass-color" type="color"></label>
          <label>${text('不透明度','Opacity')} <input id="bypass-opacity" type="range" min="10" max="60"><output></output></label>
          <span class="bypass-example">${text('已旁路','Bypassed')}</span>
        </div>
        <div class="theme-row">
          <button type="button" data-bypass-reset>${text('恢复默认','Reset')}</button>
          <button type="button" data-bypass-apply>${text('应用旁路外观','Apply bypass style')}</button>
        </div>`;
      dialog.querySelector('#theme-hint').after(panel);
      const color=panel.querySelector('#bypass-color'), opacity=panel.querySelector('#bypass-opacity');
      const readout=panel.querySelector('output');
      const draft=()=>({color:color.value,opacity:Number(opacity.value)});
      function preview(value) {
        color.value=value.color;
        opacity.value=value.opacity;
        readout.textContent=opacity.value+'%';
        showBypass(value);
      }
      // Direct percent entry next to the slider: click the readout to edit
      // the opacity. Enter commits through the same preview path as a drag;
      // Esc/blur restore, and out-of-range or unparsable input is rejected,
      // never clamped. The dialog stays a draft until Apply.
      readout.title=text('点击输入百分比','Click to enter a percent');
      readout.tabIndex=0;
      readout.setAttribute('role','button');
      readout.setAttribute('aria-label',text('不透明度','Opacity')+' · '+text('点击输入','click to edit'));
      function openOpacityEditor() {
        if (panel.querySelector('.bypass-opacity-editor')) return;
        const editor=document.createElement('input');
        editor.type='text'; editor.className='bypass-opacity-editor';
        editor.inputMode='numeric'; editor.autocomplete='off'; editor.spellcheck=false;
        editor.value=String(opacity.value);
        editor.setAttribute('aria-label',readout.getAttribute('aria-label'));
        readout.replaceWith(editor);
        const close=save=>{
          if (!editor.isConnected) return;
          editor.replaceWith(readout);
          if (save) {
            const value=Number(editor.value.trim());
            if (Number.isInteger(value) && value>=10 && value<=60) {
              opacity.value=String(value);
              // Same bubbling input as a drag: panel.oninput previews it.
              opacity.dispatchEvent(new Event('input',{bubbles:true}));
            }
          }
          readout.focus({preventScroll:true});
        };
        editor.addEventListener('keydown',event=>{
          if (event.isComposing || event.keyCode===229) return;
          if (event.key==='Enter') { event.preventDefault(); close(true); }
          else if (event.key==='Escape') { event.preventDefault(); close(false); }
        });
        editor.addEventListener('blur',()=>close(false));
        editor.focus({preventScroll:true});
        editor.select?.();
      }
      readout.onclick=openOpacityEditor;
      readout.onkeydown=event=>{
        if (event.key==='Enter' || event.key===' ') { event.preventDefault(); openOpacityEditor(); }
      };
      panel.oninput=()=>preview(draft());
      panel.querySelector('[data-bypass-reset]').onclick=()=>preview(initialBypass);
      panel.querySelector('[data-bypass-apply]').onclick=()=>{
        bypass=draft();
        try { localStorage.setItem(bypassKey,JSON.stringify(bypass)); }
        catch {
          dialog.querySelector('[role=status]').textContent=text('仅当前窗口有效。','Applies to this window only.');
          return;
        }
        close();
      };
      preview(bypass);
    }
    function refresh() {
      custom?.caption();
      button('system').setAttribute('aria-pressed', String(!!systemPair(saved)));
      if (pad) button('reset').setAttribute('aria-pressed', String(saved === 'inherit'));
      button('undo').disabled = !undo;
      const confirmed = resolve(preference());
      const current = picker.preview ? resolve(picker.preview) : confirmed;
      for (const card of cards) {
        card.tabIndex = card.dataset.palette === current ? 0 : -1;
        card.setAttribute('aria-pressed', String(card.dataset.palette === confirmed));
      }
    }
    function close() {
      const preview = picker.preview;
      if (isStudio) showBypass(bypass);
      dialog.close();
      dialog.remove();
      picker = undefined;
      if (preview) sync();
      document.getElementById('appearance')?.focus({preventScroll:true});
    }
    function commit(next, reverting = false) {
      if (serialize(next) !== serialize(saved)) {
        undo = reverting ? undefined : saved;
        saved = next;
        picker.preview = undefined;
        follow();
        try {
          if (saved === 'inherit') localStorage.removeItem(key);
          else localStorage.setItem(key,serialize(saved));
        } catch {
          dialog.querySelector('[role=status]').textContent = text(
            '本地存储不可用。此次更改只对当前窗口有效。','Storage unavailable. This change applies only to this window.');
          button('cancel').textContent = text('关闭','Close');
          return;
        }
      }
      close();
    }
    dialog.addEventListener('cancel', event => {
      event.preventDefault();
      close();
    });
    dialog.addEventListener('click', event => {
      if (event.target === dialog) {
        const rect = dialog.getBoundingClientRect();
        if (event.clientX < rect.left || event.clientX > rect.right || event.clientY < rect.top || event.clientY > rect.bottom) close();
        return;
      }
      const target = event.target.closest('button');
      if (!target) return;
      if (target.dataset.palette) return commit(target.dataset.palette);
      switch (target.dataset.choice) {
        case 'system': return commit(systemPair(saved) ? resolve(saved) : 'system');
        case 'reset': return commit(fallback);
        case 'undo': if (undo) commit(undo,true); break;
        case 'cancel': close(); break;
      }
    });
    dialog.addEventListener('keydown', event => {
      const index = cards.indexOf(event.target);
      if (index < 0 || event.ctrlKey || event.altKey || event.metaKey) return;
      const delta = { ArrowLeft:-1, ArrowRight:1, ArrowUp:-2, ArrowDown:2 }[event.key];
      if (!delta) return;
      event.preventDefault();
      const card = cards[(index + delta + cards.length) % cards.length];
      custom?.hide();
      system?.hide();
      picker.preview = card.dataset.palette;
      apply(picker.preview);
      refresh();
      card.focus();
    });
    picker = { refresh };
    refresh();
    document.body.append(dialog);
    cards.find(card => card.tabIndex === 0).autofocus = true;
    dialog.showModal();
  }
  document.addEventListener('click', event => {
    if (!picker && event.target.closest('#appearance')) open();
  });
})();
