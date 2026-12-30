// SPDX-License-Identifier: AGPL-3.0-only
import { platform } from './host.mjs';
import { channels } from '../../packages/routes/mix.mjs';
import { configure } from '../../packages/routes/studio.mjs';
import { db, esc, icon, name, tag } from '../console/ui.mjs';
import { command, panel as dialog } from './view.mjs';
import { readXml, mapButtons, reviewEffects } from './voicemeeter.mjs';
import { catalog as processors } from '../../packages/routes/workflow.mjs';
import { isGlobalKey } from './macros.mjs';

export function mountImport({model,panel,show,scan,accept}) {
  const text = (zh,en) => model.lang === 'zh' ? zh : en;
  const active = () => panel.open && panel.dataset.form === 'import' && !model.live && !model.inUse;
  let files, matched, confirmation, effectsOnly, reviewed;
  const optedIn = new Set();
  function cancel() { files = matched = reviewed = null; effectsOnly = confirmation = false; optedIn.clear(); }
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
    if (active() && event.target.id==='vm-effects-only') {
      effectsOnly=event.target.checked;
      confirmation=false;
      matched=null;
      optedIn.clear();
      draw();
      panel.querySelector('#vm-effects-only')?.focus();
      return;
    }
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

  function effectReview({mix,effects},update) {
    if (!effectsOnly && !effects.rows.length && !effects.controls.size && !effects.warnings.length) return '';
    const messages={
      noReturn:text('返回为零或未开启，湿声已旁路','Zero return or effect off. Wet signal bypassed'),
      post:text('推子前发送近似为推子后发送','Pre-fader sends approximated after the fader'),
      makeup:text('未复制自动补偿','Auto makeup omitted'),
      taps:text('多抽头只取首个启用抽头，C5 不启用','First active tap only. C5 stays off'),
      pitch:text('变调与消原唱仅供核对','Pitch and karaoke for review only'),
      limit:text('超出范围的限幅值仅供核对','Unsupported limiter thresholds for review only'),
      surround:text('仅近似左右平衡，未还原环绕声','Stereo balance only. Surround omitted'),
      channels:text('不同左右声道和多声道 EQ 仅供核对','Split and multichannel EQ for review only'),
      shape:text('仅转换参数均衡频段','Only parametric EQ bands converted'),
      offset:text('未套用独立声道的延时与增益','Per-channel delay and trim omitted'),
      stripGate:text('超出节点范围的噪声门留在输入端','Wide-range gate kept on the input'),
      clipped:text('部分参数已限制到节点范围','Some values limited to node ranges'),
      external:text('外部效果保持断开','External FX stay disconnected'),
      unrouted:text('未接线的输入不创建发送效果','No send effects on unrouted inputs'),
      budget:text('超出效果图容量，整组节点未导入。完整导入只保留基础通道设置。','FX budget exceeded. Full import keeps the basic channel settings without graphs.'),
      layout:text('请先打开同一布局的场景。','Open a scene with the same layout first.'),
      noMatch:text('没有可对照的效果路径。','No matching effect paths.')
    };
    const scopeTitle=id=>{
      const [src,bus]=id.split(':');
      const item=channels(mix).find(x=>x.id===src);
      return tag(item)+(bus?' → '+bus:'');
    };
    const chosen=id=>!effectsOnly || update.scopes.includes(id);
    const lines=effects.rows.map(({id,notes})=>{
      const nodes=mix.racks?.[id]?.nodes.filter(n=>processors[n.kind] && n.kind!=='note')??[];
      const parts=nodes.map(n=>`<span data-bypass="${n.bypass}">${esc(text(...processors[n.kind].label))}${n.bypass?' · '+text('旁路','Bypass'):''}</span>`);
      const status=chosen(id)&&nodes.length ? '' : text('仅核对','Review only');
      return `<div class="vm-fx-row"><b>${esc(scopeTitle(id))}</b><div>
        <div class="vm-fx-nodes">${status}${parts.join('')}</div>
        <small>${notes.map(esc).join(' · ')}</small></div></div>`;
    }).join('');
    const warnings=effects.warnings.map(key=>messages[key]).join(' · ');
    const scopes=update.scopes.map(scopeTitle).join('   ·   ');
    const conflict=update.conflicts.map(scopeTitle).join(' · ');
    return `<section class="vm-fx">
      <label class="vm-keep"><input type="checkbox" id="vm-effects-only" ${effectsOnly?'checked':''}>
        ${text('仅更新效果，保留当前接线和快捷键','Update effects only. Keep routing and shortcuts.')}</label>
      ${effectsOnly?`<p>${text('仅替换同布局、同编号、同别名且接线一致的整条效果链，保留设备、推子、静音和宏。跳过已断音的效果图和录音节点。','Replace whole chains with matching layout, slot, alias and sends. Keep devices, faders, mutes and macros. Skip closed graphs and recorder nodes.')}</p>
        ${scopes?`<div class="vm-fx-scope">${text('将更新','Update')}　${esc(scopes)}</div>`:''}
        ${update.reason?`<p class="vm-attention">${messages[update.reason]}</p>`:''}
        ${conflict?`<p class="vm-attention">${text('已跳过','Skipped')}　${esc(conflict)}</p>`:''}`:''}
      <details><summary>${text('效果节点与原参数','Effect nodes and source values')} · ${effects.nodes}</summary>
        ${lines}</details>
      <p>${text('在已启用的发送上分别生成节点。音色、降噪、动态、EQ 和空间处理均为近似。原值见便签。之后新接的发送需另加效果。','Each enabled send gets independent nodes. Tone, denoising, dynamics, EQ and space are approximations. See notes for source values. Add effects separately on future sends.')}</p>
      ${warnings?`<small>${warnings}</small>`:''}
    </section>`;
  }
  function review(preset,update) {
    const {mix,hints,vban,repaired}=preset;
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
      ${effectReview(preset,update)}
      ${hints.size && !effectsOnly ? `<div class="vm-match">${command('vm-match','cable',text('匹配设备','Match devices'))}
        <span>${matched ? `✓ ${matched.size} / ${hints.size}　` : ''}${text('仅匹配名称唯一且完全相同的物理设备，应用时绑定。','Only unique, exact physical device names bind on Apply.')}</span>
        ${matched?.size ? command('vm-unmatch','close',text('取消匹配','Clear')) : ''}</div>` : ''}
      <p>${text('完整导入时，VAIO 和 B 总线需手动分配应用、回采或已有线缆。录音、MIDI 和 VBAN 不导入。','On full import, assign VAIO and B buses to apps, loopback or existing cables. Recording, MIDI and VBAN are omitted.')}</p>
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
    const source = !effectsOnly && files.buttons?.result;
    const update=preset && reviewEffects(model.mix,preset);
    const mapped = source && mapButtons(preset?.mix ?? model.mix,source);
    const ready = effectsOnly ? Boolean(update?.mix) :
      Object.values(files).every(entry=>entry.result) && Boolean(preset || mapped?.buttons.length);
    return {preset,mapped,ready,update};
  }
  function draw() {
    const {t} = model;
    const {preset,mapped,ready,update} = candidate();
    reviewed=effectsOnly ? JSON.stringify(model.mix) : null;
    confirmation=false;
    const failed = Object.values(files).some(entry=>entry.error);
    const reading = Object.values(files).some(entry=>entry.pending);
    const status = failed ? text('无法读取所选文件。请核对文件类型、UTF-8 编码、2 MiB 上限和通道设置。','Check file type, UTF-8 encoding, the 2 MiB limit and channel settings.') :
      reading ? text('正在解析…','Reading…') : '';
    show('import',dialog('Voicemeeter　·　' + t('importXml'),t,
      `<p>${effectsOnly?text('只更新当前草稿的效果。忽略宏文件。保持停机，保存场景后才写入本机。','Update draft effects only. The button file is ignored. Audio stays stopped until a reviewed start. Save a scene to keep changes.'):
        text('可分开选择两个文件。混音设置将替换当前草稿，导入后保持停机，保存场景后才会写入本机。','Choose either file or both. Mixer settings replace the draft. Audio stays stopped. Save a scene to keep changes.')}</p>
       <div class="vm-files">${picker('mix',text('混音设置','Mixer settings'),'Voicemeeter XML','mixer')}
        ${picker('buttons','MacroButtons','MacroButtonConfig.xml','matrix')}</div>
       ${status ? `<p class="vm-attention" role="status">${status}</p>` : ''}
       ${preset ? review(preset,update) : ''}
       ${mapped ? preview(mapped) : ''}`,
       command('cancel-panel','close',t('cancel')) + command('apply-import','check',effectsOnly?text('更新效果','Update FX'):text('应用导入','Apply import'),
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
      if (id === 'mix') { matched = null; effectsOnly=false; }
      confirmation = false;
      draw();
    } else if (key === 'vm-match') {
      if (effectsOnly || !files.mix?.result) return true;
      confirmation = false;
      scan('import');
    } else if (key === 'vm-unmatch') {
      confirmation = false;
      matched = null;
      draw();
    } else if (key === 'apply-import') {
      const {preset,mapped,ready,update} = candidate();
      if (!ready) return true;
      if (effectsOnly) {
        const state=JSON.stringify(model.mix);
        if (reviewed!==state) {
          draw();
          return true;
        }
        if (confirmation!==state) {
          confirmation=state;
          const area=panel.querySelector('#form-error');
          area.hidden=false;
          area.textContent=text('再次点击「更新效果」以替换所列路径的现有效果链。','Click Update FX again to replace the listed chains.');
          area.scrollIntoView({block:'nearest'});
        } else accept(update.mix,true,true);
        return true;
      }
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
