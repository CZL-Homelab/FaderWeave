// SPDX-License-Identifier: AGPL-3.0-only
import { platform } from './host.mjs';
import { channels } from '../../packages/routes/mix.mjs';
import { configure } from '../../packages/routes/studio.mjs';
import { db, esc, icon, name, tag } from '../console/ui.mjs';
import { command, panel as dialog } from './view.mjs';
import { readXml, mapButtons } from './voicemeeter.mjs';
import { isGlobalKey } from './macros.mjs';

export function mountImport({model,panel,show,scan,accept}) {
  const text = (zh,en) => model.lang === 'zh' ? zh : en;
  const active = () => panel.open && panel.dataset.form === 'import' && !model.live && !model.inUse;
  let files, matched, confirmation;
  const optedIn = new Set();
  function cancel() { files = matched = null; confirmation = false; optedIn.clear(); }
  function open() {
    if (model.live || model.inUse) return;
    cancel();
    files = {};
    draw();
  }
  function picker(kind,title,hint,glyph) {
    const entry = files[kind];
    return `<div class="vm-file" data-ready="${!!entry?.result}">
      <label>${icon(glyph,20)}<span><strong>${title}</strong><small dir="auto">${esc(entry?.name || hint)}</small></span>
        <input id="vm-${kind}" type="file" accept=".xml,application/xml,text/xml" aria-label="${title}"></label>
      ${entry ? command('clear-file','close','','data-id="'+kind+'" aria-label="'+model.t('remove')+'"') : ''}
      </div>`;
  }
  // The file handle stays inside the change event. A late read cannot populate
  // a different dialog or replace the user's more recent file choice.
  panel.addEventListener('change',async event => {
    if (active() && event.target.matches('input[data-global-key]')) {
      const key = event.target.dataset.globalKey;
      if (event.target.checked) optedIn.add(key);
      else optedIn.delete(key);
      confirmation = false;
      return;
    }
    const kind = { 'vm-mix':'mix', 'vm-buttons':'buttons' }[event.target.id];
    if (!active() || !kind) return;
    const file = event.target.files?.[0];
    if (!file) return;
    const entry = {name:file.name, pending:true};
    files[kind] = entry;
    optedIn.clear();
    confirmation = false;
    if (kind === 'mix') matched = null;
    draw();
    try { entry.result = await readXml(file,kind); }
    catch { entry.error = true; }
    entry.pending = false;
    if (active() && files[kind] === entry) draw();
  });

  function review({mix,hints,vban,repaired}) {
    const {t} = model;
    const lane = item => {
      const destinations = mix.edges.filter(e => e.sourceNode === item.id && e.enabled)
        .map(e=>e.destinationNode.slice(4)).join(' ');
      const flags = ['solo','mono','swap','gate','compressor'].filter(k=>item[k]).map(k=>t(k));
      const device = hints.get(item.id);
      const badge = matched?.has(item.id) ? '✓ ' : '';
      const note = [...flags,destinations,device && badge + device].filter(Boolean).join(' · ');
      return `<div class="vm-lane" data-role="${item.role}" data-channel="${item.id}">
        <b>${tag(item)}</b><span><strong dir="auto">${name(item,t)}</strong>${note ? `<small dir="auto">${esc(note)}</small>` : ''}</span>
        <em>${item.mute ? t('mute') : ''}</em><code>${db(item.gain)}</code></div>`;
    };
    const sends = mix.edges.filter(e=>e.enabled).length;
    return `<div class="vm-summary"><strong>${mix.layout} · ${mix.inputs.length} × ${mix.buses.length}</strong>
      <span>${sends} ${text('条发送','sends')}　·　dB</span></div>
      <div class="vm-banks"><div>${mix.inputs.map(lane).join('')}</div><div>${mix.buses.map(lane).join('')}</div></div>
      ${hints.size ? `<div class="vm-match">${command('vm-match','cable',text('匹配设备','Match devices'))}
        <span>${matched ? `✓ ${matched.size} / ${hints.size}　` : ''}${text('仅匹配名称唯一且完全相同的物理设备，应用时绑定。','Only unique, exact physical device names bind on Apply.')}</span>
        ${matched?.size ? command('vm-unmatch','close',text('取消匹配','Clear')) : ''}</div>` : ''}
      <p>${text('VAIO 和 B 总线需手动分配应用、回采或已有线缆。噪声门与压缩为近似处理。未导入降噪、EQ、空间效果、录音、MIDI 和 VBAN。','Assign VAIO and B buses to apps, loopback or existing cables. Gate and compression are approximations. Denoising, EQ, spatial effects, recording, MIDI and VBAN are omitted.')}</p>
      ${vban ? `<p class="vm-attention">${text('原设置启用了 VBAN。网络音频路径会保持断开。','VBAN was enabled. Network audio paths stay disconnected.')}</p>` : ''}
      ${repaired ? `<small>${text('已在内存中合并重复的参数起始标签。原文件未改动。','A repeated parameter opening tag was repaired in memory only.')}</small>` : ''}`;
  }
  function preview(result) {
    const {buttons,skipped,unbound} = result;
    return `<div class="vm-summary"><strong>MacroButtons · ${buttons.length}</strong>
      <span>${text('跳过','Skipped')} ${skipped}　·　${text('未沿用快捷键','Keys omitted')} ${unbound}</span></div>
      ${buttons.map(b=>`<div class="vm-binding"><kbd>${b.key || '—'}</kbd><strong>${esc(b.title)}</strong>
        <code>${esc(b.request)}</code>${platform.shortcuts && isGlobalKey(b.key) ? `<label><input type="checkbox" data-global-key="${b.key}"
          ${optedIn.has(b.key) ? 'checked' : ''}>${text('全局','Global')}</label>` : ''}</div>`).join('')}
      <p>${platform.shortcuts ? text('勾选「全局」后，混音或静音试运行时可在游戏和会议中使用。默认仅窗口内生效。','Select Global to use a shortcut in other apps while mixing or testing. Default is window-only.') :
        text('快捷键仅在窗口内生效。','Shortcuts work while Studio is focused.')} ${text('应用后替换宏组，忽略初始化和外部命令。','Apply replaces the button bank. Initialization and external commands are ignored.')}</p>`;
  }
  function candidate() {
    const preset = files.mix?.result;
    const source = files.buttons?.result;
    const mapped = source && mapButtons(preset?.mix ?? model.mix,source);
    const ready = Object.values(files).every(entry=>entry.result) && Boolean(preset || mapped?.buttons.length);
    return {preset,mapped,ready};
  }
  function draw() {
    const {t} = model;
    const {preset,mapped,ready} = candidate();
    const failed = Object.values(files).some(entry=>entry.error);
    const reading = Object.values(files).some(entry=>entry.pending);
    const status = failed ? text('无法读取所选文件。请核对文件类型、UTF-8 编码、2 MiB 上限和通道设置。','Check file type, UTF-8 encoding, the 2 MiB limit and channel settings.') :
      reading ? text('正在解析…','Reading…') : '';
    show('import',dialog('Voicemeeter　·　' + t('importXml'),t,
      `<p>${text('可分开选择两个文件。混音设置将替换当前草稿，导入后保持停机，保存场景后才会写入本机。','Choose either file or both. Mixer settings replace the draft. Audio stays stopped. Save a scene to keep changes.')}</p>
       <div class="vm-files">${picker('mix',text('混音设置','Mixer settings'),'Voicemeeter XML','mixer')}
        ${picker('buttons','MacroButtons','MacroButtonConfig.xml','matrix')}</div>
       ${status ? `<p class="vm-attention" role="status">${status}</p>` : ''}
       ${preset ? review(preset) : ''}
       ${mapped ? preview(mapped) : ''}`,
       command('cancel-panel','close',t('cancel')) + command('apply-import','check',text('应用导入','Apply import'),
         'class="primary"' + (ready ? '' : ' disabled'))));
  }
  function catalog(devices) {
    const {mix,hints} = files.mix.result;
    matched = new Map();
    const used = new Set();
    for (const item of channels(mix)) {
      const prefix = item.kind === 'input' ? 'i:' : 'o:';
      const matches = devices.filter(d=>d.key.startsWith(prefix) && d.title === hints.get(item.id));
      if (matches.length !== 1) continue;
      const device = matches[0];
      if (used.has(device.key)) {
        for (const [id,d] of matched) if (d.key === device.key) matched.delete(id);
      } else matched.set(item.id,device);
      used.add(device.key);
    }
    draw();
  }
  function handle(key,id) {
    if (key === 'import-vm') { open(); return true; }
    if (!active()) return false;
    if (key === 'clear-file') {
      optedIn.clear();
      delete files[id];
      if (id === 'mix') matched = null;
      confirmation = false;
      draw();
    } else if (key === 'vm-match') {
      confirmation = false;
      scan('import');
    } else if (key === 'vm-unmatch') {
      confirmation = false;
      matched = null;
      draw();
    } else if (key === 'apply-import') {
      const {preset,mapped,ready} = candidate();
      if (!ready) return true;
      if (!confirmation && (model.dirty || model.mix.macros?.length)) {
        confirmation = true;
        const area = panel.querySelector('#form-error');
        area.hidden = false;
        area.textContent = preset ? model.t('discard') : text('再次点击以替换当前宏组。','Click again to replace current buttons.');
        area.scrollIntoView({block:'nearest'});
        return true;
      }
      let next = structuredClone(preset?.mix ?? model.mix);
      if (preset && matched?.size) {
        const bind = item => {
          const device = matched.get(item.id);
          return device ? {...item,target:device.key,src:device.title} : item;
        };
        next = configure(next,next.inputs.map(bind),next.buses.map(bind));
      }
      if (mapped) next.macros = mapButtons(next,files.buttons.result).buttons.map(button=>
        isGlobalKey(button.key) && optedIn.has(button.key) ? {...button,global:true} : button);
      accept(next,!!preset);
    } else return false;
    return true;
  }
  return {handle,cancel,catalog};
}
