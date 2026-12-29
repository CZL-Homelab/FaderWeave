// SPDX-License-Identifier: AGPL-3.0-only
import { db, esc, name, tag } from '../console/ui.mjs';
import { cleanName } from '../../packages/routes/studio.mjs';
import { captureLevels, compareLevels, levelTargets, putLevels, readLevels, snapshotLimit, temporary } from '../../packages/routes/snapshots.mjs';

export const snapshotMessages = {
  snapshots:['局部快照','Level snapshots'], snapNew:['新建快照','New snapshot'],
  snapName:['命名，例如「开会」','Name, e.g. Meeting'], snapSave:['保存所选电平','Save selected levels'],
  snapHint:['只保存推子和已连接的发送电平。含应用或测试信号的快照仅本轮有效。','Saves faders and connected send levels only. Snapshots containing apps or test signals last for this run.'],
  snapPreview:['当前 → 快照 · 勾选要调整的电平。静音、设备、接线、效果和快捷键保持不变。','Current → saved. Check the levels to change. Mutes, devices, routing, effects and keys stay unchanged.'],
  snapApply:['应用勾选项','Apply selected'], snapUndo:['撤销上次应用','Undo last recall'],
  snapStale:['目标失效','Stale target'], snapRun:['仅本轮','This run'],
  snapCheck:['请选择有效电平并使用新名称，最多 16 个快照。','Choose valid levels and a new name. Limit 16 snapshots.'],
  snapEmpty:['请先分配设备或开始内存测试。','Assign devices or start a silent test first.'],
  snapConflict:['目标或电平已变化，本次未写入。请重新预览。','Target or level changed. Nothing applied. Preview again.'],
  snapDone:['电平已更新','Levels updated'], snapDelete:['删除快照','Delete snapshot'],
  snapRefresh:['重新预览','Refresh preview']
};

const storage='fw.studio.levels.v1';
export function mountSnapshots({model,state:session,panel,apply,editing}) {
  const el=selector=>panel.querySelector(selector);
  const current=()=>({...session,switching:model.switching,unavailable:model.unavailable});
  let saved,selected,preview=[],undo;
  function reset() {
    saved=saved?.filter(item=>!temporary(item));
    if (selected && temporary(selected)) selected=null;
    undo=null;
    preview=[];
  }
  function message(key) {
    el('#form-error').hidden=false;
    el('#form-error').textContent=model.t(key);
  }
  function write(next,local) {
    if (local) {
      try { localStorage.setItem(storage,JSON.stringify(next.filter(item=>!temporary(item)))); }
      catch { message('storageError'); return false; }
    }
    saved=next;
    return true;
  }
  function open() {
    if (!saved) {
      try { saved=readLevels(localStorage.getItem(storage)); } catch { saved=[]; }
    }
    const {mix,t}=model;
    const state=current();
    const choices=[...levelTargets(mix,state).keys()];
    const source=selected || captureLevels(mix,state,'+',choices);
    preview=compareLevels(mix,state,source?.rows ?? []);
    const list=preview.map(({id,parts,before,gain},index)=>{
      const stale=before===null, same=selected && before===gain;
      const title=parts.map(item=>tag(item)+' · '+name(item,t)).join(' → ') || esc(id);
      const value=stale ? t('snapStale') : db(before)+(selected?' → '+db(gain):'')+' dB';
      return `<label class="snap-row ${stale?'blocked':''}">
        <input type="checkbox" data-snapshot="${id}" value="${index}" ${stale || same?'disabled':selected?'checked':''}>
        <span>${title}</span><span>${value}</span></label>`;
    }).join('');
    const menu=saved.map((item,index)=>`<option value="${index}" ${item===selected?'selected':''}>
      ${esc(item.title)}${temporary(item)?' · '+t('snapRun'):''}</option>`).join('');
    el('.signal-page').innerHTML=`<div class="signal-fields"><label>${t('snapshots')}
      <select id="snap-list"><option value="">${t('snapNew')}</option>${menu}</select></label></div>
      <p>${t(selected?'snapPreview':'snapHint')}</p>
      <div class="snap-list">${list || t('snapEmpty')}</div>
      <div class="signal-actions">${selected ?
        `<button class="primary" data-action="snap-apply">${t('snapApply')}</button>
         <button data-action="snap-refresh">${t('snapRefresh')}</button>
         <button data-action="snap-delete">${t('snapDelete')}</button>` :
        `<input id="snap-name" maxlength="40" autocomplete="off" aria-label="${t('snapName')}" placeholder="${t('snapName')}">
         <button class="primary" data-action="snap-save">${t('snapSave')}</button>`}
        ${undo?.length?`<button data-action="snap-undo">${t('snapUndo')}</button>`:''}</div>
        <output role="status" class="snap-result"></output>`;
    el('#form-error').hidden=true;
  }
  panel.addEventListener('change',({target})=>{
    if (target.id!=='snap-list') return;
    selected=saved[target.value];
    open();
    el('#snap-list').focus();
  });
  function handle(key,id,button) {
    if (!key.startsWith('snap-')) return false;
    const state=current();
    const rows=[...panel.querySelectorAll('[data-snapshot]:checked')].map(field=>preview[field.value]);
    if (key==='snap-save') {
      const title=cleanName(el('#snap-name').value);
      if (!title || !rows.length || saved.length>=snapshotLimit || saved.some(item=>item.title===title)) {
        message('snapCheck'); return true;
      }
      const fresh=captureLevels(model.mix,state,title,rows.map(row=>row.id));
      if (!fresh || compareLevels(model.mix,state,rows).some((row,i)=>row.before!==rows[i].before)) {
        message('snapConflict'); return true;
      }
      if (write([fresh,...saved],!temporary(fresh))) { selected=fresh; open(); }
    } else if (key==='snap-delete') {
      if (!button.dataset.confirm) {
        button.dataset.confirm='1';
        button.textContent=model.t('confirmDelete');
      } else if (write(saved.filter(item=>item!==selected),!temporary(selected))) { selected=null; open(); }
    } else if (key==='snap-apply' || key==='snap-undo') {
      const reverse=key==='snap-undo', patch=reverse ? undo : rows;
      if (!patch?.length) { message('snapCheck'); return true; }
      let result;
      if (!editing()) apply(()=>{ result=putLevels(model.mix,state,patch); });
      if (!result) { message('snapConflict'); return true; }
      undo=reverse ? null : result;
      open();
      el('.snap-result').textContent=model.t('snapDone');
      el('#snap-list').focus();
    } else if (key==='snap-refresh') open();
    return true;
  }
  return {open,handle,reset,invalidate(){ undo=null; preview=[]; }};
}
