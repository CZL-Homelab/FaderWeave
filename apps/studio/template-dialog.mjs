// SPDX-License-Identifier: AGPL-3.0-only
import { catalog } from '../../packages/routes/workflow.mjs';
import { captureTemplate, validateTemplate } from './canvas-templates.mjs';
import { templateLibrary } from './template-library.mjs';
import { validSizePair } from './canvas-sizing.mjs';
import { cleanStyle } from './canvas-style.mjs';

const min=(list,k)=>Math.min(...list.map(p=>p[k]));
const guard=ok=>{ if (!ok) throw Error('Invalid group'); };
const fields=(obj,allowed)=>obj && typeof obj==='object' && !Array.isArray(obj) &&
  Object.keys(obj).every(k=>allowed.includes(k));
const coordinate=n=>Number.isFinite(n) && n>=0 && n<=100000;

// Parts encode independent racks without storing which send, device or bus
// they came from. A new destination is chosen explicitly for each part.
export function validateGroup(data) {
  guard(fields(data,['version','name','parts','style']) && data.version===1 &&
    Array.isArray(data.parts) && data.parts.length>0 && data.parts.length<=16);
  const {name}=data;
  const parts=data.parts.map(part=>{
    guard(fields(part,['graph','x','y','styles','sizes']) && coordinate(part.x) && coordinate(part.y));
    const {graph}=validateTemplate({version:1,name,graph:part.graph});
    guard(Array.isArray(part.styles) && part.styles.length===graph.nodes.length);
    const value={graph,x:part.x,y:part.y,styles:part.styles.map(cleanStyle)};
    if (Object.hasOwn(part,'sizes')) {
      guard(Array.isArray(part.sizes) && part.sizes.length===graph.nodes.length &&
        part.sizes.every(s=>s===null || validSizePair(s)));
      value.sizes=part.sizes.map(s=>s && s.slice());
    }
    return value;
  });
  return {version:1,name,parts,style:cleanStyle(data.style)};
}

export function captureGroup(racks,frames,keys,name,style) {
  const byScope=new Map(), points=frames.positions(keys);
  const x=min(points,'x'),y=min(points,'y');
  keys.forEach((key,i)=>{
    const [scope,id]=key.split('/');
    if (!byScope.has(scope)) byScope.set(scope,{ids:[],coords:[],styles:[],sizes:[]});
    const part=byScope.get(scope);
    part.ids.push(id);
    part.coords.push(points[i]);
    part.sizes.push(frames.sizeOf?.(key) ?? null);
    part.styles.push(cleanStyle(frames.styleOf(key)));
  });
  const parts=[...byScope].map(([scope,{ids,coords,styles,sizes}])=>({
    graph:captureTemplate(racks.get(scope),ids,coords,name).graph,
    x:min(coords,'x')-x,y:min(coords,'y')-y,styles,...sizes.some(Boolean)?{sizes}:{}
  }));
  return validateGroup({version:1,name,parts,style});
}

export function templateDialog({dialog,zh,frames,racks,scopes,active,point,insert,selection,label,style}) {
  const tr=(cn,en)=>zh?cn:en;
  const body=dialog.show(selection?tr('保存分组模板','Save group template'):tr('分组模板','Group templates'));
  const get=s=>body.querySelector(s);
  const privacy=tr('仅保存在本机，包含参数、便签、尺寸、样式和内部连线。不会保存设备或外部连接。',
    'Saved locally with settings, notes, sizes, styles and internal wires. Devices and external connections are excluded.');
  const unavailable=tr('无法读取本机模板，请检查本地存储。原数据已保留。','Cannot read local templates. Check storage. Existing data was preserved.');
  let library,entries;
  try {
    library=templateLibrary(localStorage,validateGroup);
    entries=library.list();
  } catch { body.textContent=unavailable;return; }

  function edit(entry) {
    body.innerHTML=`<form><label>${tr('名称','Name')}
      <input type="text" required maxlength="36" autocomplete="off" data-template-name></label>
      <p></p><output role="alert"></output><footer><button class="canvas-primary" data-template-save>${tr('保存','Save')}</button></footer></form>`;
    get('p').textContent=privacy;
    const field=get('input');
    field.value=entry?.data.name || label || '';
    field.focus();
    field.select();
    get('form').onsubmit=e=>{
      e.preventDefault();
      const name=field.value.trim().normalize('NFC');
      if (!name || entries.some(item=>item.id!==entry?.id && item.data.name===name)) {
        get('output').textContent=tr('请输入未使用的名称。','Enter a unique name.');
        return;
      }
      try {
        if (entry) library.rename(entry.id,name);
        else library.add(captureGroup(racks,frames,selection,name,style));
      } catch {
        get('output').textContent=tr('未保存。请检查名称和存储空间，最多 24 个模板、共 512 KiB。',
          'Not saved. Check the name and storage. Up to 24 templates, 512 KiB total.');
        return;
      }
      if (entry) browse(entry.id);
      else dialog.close();
    };
  }
  function browse(selected) {
    try { entries=library.list(); }
    catch { body.textContent=unavailable;return; }
    if (!entries.length) {
      body.innerHTML=`<p>${tr('选择效果节点后右键保存，也可以右键分组标题保存可见成员。',
        'Right-click selected effects or a group title to save the visible nodes.')}</p><p>${privacy}</p>`;
      return;
    }
    body.innerHTML=`<div class="canvas-list"><select data-template-list aria-label="${tr('模板','Template')}"></select>
      <button data-template-rename>${tr('改名','Rename')}</button><button data-template-delete>${tr('删除','Delete')}</button></div>
      <div class="canvas-parts"></div>
      <p>${tr('每部分选择一条不同的发送或总线。放置后仅保留内部连线，手动接入才会影响声音。',
        'Choose a different send or bus per section. Only internal links are copied. Connect the draft to use it.')}</p>
      <output role="alert"></output>
      <footer><button class="canvas-primary" data-template-insert>${tr('放置到画布','Place on canvas')}</button></footer>`;
    const list=get('[data-template-list]'),remove=get('[data-template-delete]'),place=get('[data-template-insert]');
    for (const {id,data} of entries) list.add(new Option(data.name,id));
    if (selected) list.value=selected;
    function display() {
      const entry=entries.find(item=>item.id===list.value);
      const {data}=entry;
      get('output').textContent='';
      get('.canvas-parts').replaceChildren();
      const targets=data.parts.map(({graph},i)=>{
        const row=document.createElement('label');
        const names=graph.nodes.map(n=>catalog[n.kind].label[zh?0:1]);
        row.textContent=(i+1)+' · '+names.join(' · ');
        const select=document.createElement('select');
        select.dataset.templateTarget=i;
        select.add(new Option(tr('选择目标…','Select destination…'),''));
        for (const [id,name] of scopes) select.add(new Option(name,id));
        if (!i && scopes.has(active)) select.value=active;
        row.append(select);
        get('.canvas-parts').append(row);
        return select;
      });
      const ids=()=>targets.map(s=>s.value);
      function check() {
        const values=ids();
        place.disabled=values.includes('') || new Set(values).size!==values.length;
        targets.forEach(s=>{
          for (const option of s.options)
            option.disabled=!!option.value && s.value!==option.value && values.includes(option.value);
        });
      }
      for (const select of targets) select.onchange=check;
      check();
      let confirm=false;
      remove.textContent=tr('删除','Delete');
      remove.onclick=()=>{
        if (!confirm) {
          confirm=true;
          remove.textContent=tr('确认删除','Confirm delete');
          return;
        }
        try {library.remove(entry.id);browse();}
        catch {get('output').textContent=unavailable;}
      };
      get('[data-template-rename]').onclick=()=>edit(entry);
      place.onclick=()=>{
        check();
        if (place.disabled) return;
        if (!insert(data,ids(),point)) {
          get('output').textContent=tr('没有放置。请检查录音保护、分组和节点数量上限。','Nothing placed. Check recording locks and group or node limits.');
          return;
        }
        dialog.close();
      };
    }
    list.onchange=display;
    display();
    list.focus();
  }
  if (selection) edit();
  else browse();
}
