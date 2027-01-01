// SPDX-License-Identifier: AGPL-3.0-only
import { catalog } from '../../packages/routes/workflow.mjs';
import { captureTemplate } from './canvas-templates.mjs';
import { templateLibrary } from './template-library.mjs';
import { validateGroup, compareRevisions, compareRevisionsStructural, filterRevision } from './template-revisions.mjs';
import { cleanStyle } from './canvas-style.mjs';

export { validateGroup };

// This view only receives decoded library snapshots. It has no storage,
// graph transaction, destination picker or placement callback.
function revisionPreview(body,base,entries,zh,tr) {
  const saved=[...body.childNodes];
  const get=s=>body.querySelector(s);
  body.innerHTML=`<div class="template-preview">
    <div class="canvas-list"><h3>${tr('V1 修订对比','Compare V1 revisions')}</h3>
      <button type="button" data-template-back>${tr('返回模板库','Back to templates')}</button></div>
    <p>${tr('基准','Original')} · <strong data-template-base></strong></p>
    <label>${tr('对比版本','Compare with')}<select data-template-candidate></select></label>
    <p data-template-hint></p>
    <div class="revision-controls">
      <label>${tr('对应方式','Matching')}<select data-template-match>
        <option value="structural">${tr('结构对应','Structural')}</option>
        <option value="id">${tr('按本地 ID','By local ID')}</option></select></label>
      <div data-template-same-capture-box><label><input type="checkbox" data-template-same-capture>
        ${tr('假设同次捕获','Assume same capture')}</label></div>
      <label>${tr('查看范围','Show changes in')}<select data-template-part></select></label>
      <label><input type="checkbox" data-template-hide-layout>${tr('隐藏布局和样式','Hide layout and style')}</label>
    </div>
    <p role="status"></p>
    <h4>${tr('字段变化','Field changes')}</h4><ul data-template-fields></ul>
    <h4>${tr('内部连线','Internal wires')}</h4><ul data-template-wires></ul>
    <div data-template-ambiguous-box><h4>${tr('对应不确定','Uncertain correspondences')}</h4>
      <ul data-template-ambiguous></ul></div>
  </div>`;
  get('[data-template-base]').textContent=base.data.name;
  const picker=get('[data-template-candidate]');
  for (const entry of entries) if (entry.id!==base.id) picker.add(new Option(entry.data.name,entry.id));
  const language=zh?0:1;
  const label=kind=>catalog[kind].label[language];
  const section=n=>n?tr('分段 ','Section ')+n:tr('分组','Group');
  const action=added=>added?tr('新增','Added'):tr('移除','Removed');
  const titles={style:tr('样式','Style'),size:tr('尺寸','Size'),x:'X',y:'Y',
    muted:tr('静音','Mute'),bypass:tr('旁路','Bypass'),text:tr('便签','Note'),color:tr('颜色','Color')};
  const shapes={round:tr('圆角','Round'),box:tr('方形','Box'),card:tr('卡片','Card')};
  const colors={amber:tr('琥珀','Amber'),mint:tr('薄荷','Mint'),rose:tr('玫瑰','Rose'),blue:tr('蓝色','Blue')};
  function value(field,v) {
    const fallback=tr('默认','Default');
    if (v==null) return fallback;
    if (field==='style') return [shapes[v.shape],v.color].filter(Boolean).join(' ') || fallback;
    if (field==='size') return v.join(' × ');
    if (field==='text') return JSON.stringify(v);
    if (field==='color') return colors[v];
    if (typeof v==='boolean') return v?tr('开','On'):tr('关','Off');
    return String(v);
  }
  const hintFor=mode=>mode==='id'
    ? tr('只读预览。按分段顺序和段内节点 ID 对比。保存顺序变更可能导致错配。',
      'Read only. Matches section order and local node IDs. Saving in a different order can change the matches.')
    : tr('只读预览。按节点类型和有向端口拓扑做保守结构对应；无法唯一对应时标记为需人工确认，不按名称或坐标猜测。',
      'Read only. Matches nodes conservatively by kind and directed port topology. Uncertain correspondences are flagged for manual confirmation instead of being guessed from names or coordinates.');
  function describe({id,matchedId,field,kind,before,after}) {
    if (matchedId && matchedId!==id) id=id+' → '+matchedId;
    if (field==='section') return action(after);
    if (field==='node') return action(!!after)+' '+id+' · '+label(after || before);
    if (field==='kind') return id+' · '+tr('类型变化','Type changed')+' · '+label(before)+' → '+label(after);
    const prefix=id?id+' · '+label(kind)+' · ':'';
    if (field==='values') return prefix+catalog[kind].params.flatMap(({label,unit},i)=>
      before[i]===after[i]?[]:[label[language]+' '+before[i]+' → '+after[i]+(unit?' '+unit:'')]).join(' · ');
    return prefix+titles[field]+' · '+value(field,before)+' → '+value(field,after);
  }
  function render(list,rows,total,format,emptyText) {
    list.replaceChildren();
    // One text block per section keeps even a full library view small.
    const groups=new Map();
    for (const row of rows) {
      if (!groups.has(row.part)) groups.set(row.part,[]);
      groups.get(row.part).push(format(row));
    }
    for (const [part,lines] of groups) {
      const item=document.createElement('li'),heading=document.createElement('strong');
      heading.textContent=section(part);
      item.append(heading,lines.join('\n'));
      list.append(item);
    }
    if (!rows.length) {
      const item=document.createElement('li');
      item.textContent=emptyText ?? (total?tr('当前筛选下无结果','No matching changes'):tr('无变化','No changes'));
      list.append(item);
    }
  }
  const part=get('[data-template-part]'),hide=get('[data-template-hide-layout]'),
    modeSelect=get('[data-template-match]'),hint=get('[data-template-hint]'),
    sameCapture=get('[data-template-same-capture]');
  let diff;
  const compute=()=>{
    const candidate=entries.find(e=>e.id===picker.value);
    diff=modeSelect.value==='id'
      ? compareRevisions(base.data,candidate.data)
      : compareRevisionsStructural(base.data,candidate.data,
          {assumeSameCapture:sameCapture.checked});
    hint.textContent=hintFor(modeSelect.value);
  };
  function update() {
    const scope=part.value===''?null:Number(part.value);
    const filtered=filterRevision(diff,scope,hide.checked);
    const {fields,wires}=filtered;
    const ambiguous=filtered.ambiguous ?? [];
    render(get('[data-template-fields]'),fields,diff.fields.length,describe);
    render(get('[data-template-wires]'),wires,diff.wires.length,w=>action(w.change==='added')+' '+
      w.from+' → '+w.to+' · '+tr('输入 ','Input ')+(w.port?'B':'A'));
    get('[data-template-ambiguous-box]').style.display=Array.isArray(diff.ambiguous)?'':'none';
    get('[data-template-same-capture-box]').style.display=modeSelect.value==='structural'?'':'none';
    render(get('[data-template-ambiguous]'),ambiguous,diff.ambiguous?.length ?? 0,
      row=>label(row.kind)+' · '+row.before.join(', ')+' ↔ '+row.after.join(', ')+' · '+
        tr('需人工确认','Needs manual confirmation'),
      tr('无不确定对应','No uncertain correspondences'));
    const count=(shown,total)=>scope===null && !hide.checked?shown:shown+' / '+total;
    const f=count(fields.length,diff.fields.length),w=count(wires.length,diff.wires.length);
    get('[role=status]').textContent=tr(`字段 ${f} 项 · 连线 ${w} 项`,`Field changes ${f} · Wire changes ${w}`)+
      (Array.isArray(diff.ambiguous)?tr(` · 对应不确定 ${count(ambiguous.length,diff.ambiguous.length)} 项`,
        ` · Uncertain ${count(ambiguous.length,diff.ambiguous.length)}`):'');
  }
  // Local comparisons must not commit an unfinished fader edit in the document.
  get('.template-preview').onchange=event=>event.stopPropagation();
  part.onchange=hide.onchange=update;
  modeSelect.onchange=sameCapture.onchange=()=>{ compute(); update(); };
  picker.onchange=()=>{
    const candidate=entries.find(e=>e.id===picker.value);
    compute();
    part.replaceChildren(new Option(tr('全部','All'),''),new Option(section(0),'0'));
    const sections=Math.max(base.data.parts.length,candidate.data.parts.length);
    for (let i=1;i<=sections;i++) part.add(new Option(section(i),String(i)));
    part.value='';
    hide.checked=false;
    update();
  };
  get('[data-template-back]').onclick=()=>{
    body.replaceChildren(...saved);
    get('[data-template-compare]').focus();
  };
  picker.onchange();
  picker.focus();
}

const min=(list,k)=>Math.min(...list.map(p=>p[k]));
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
      ${entries.length<2?'<p>'+tr('保存第二份模板后可对比修订。','Save a second template to compare revisions.')+'</p>':''}
      <footer class="template-actions"><button type="button" data-template-compare>${tr('对比修订','Compare revisions')}</button>
        <button class="canvas-primary" data-template-insert>${tr('放置到画布','Place on canvas')}</button></footer>`;
    const compare=get('[data-template-compare]');
    compare.disabled=entries.length<2;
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
      compare.onclick=()=>{
        confirm=false;
        remove.textContent=tr('删除','Delete');
        revisionPreview(body,entry,entries,zh,tr);
      };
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
