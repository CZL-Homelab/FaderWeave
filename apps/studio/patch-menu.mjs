// SPDX-License-Identifier: AGPL-3.0-only
import { catalog } from '../../packages/routes/workflow.mjs';
import { icon } from '../console/ui.mjs';

// Search aliases per node kind. Terms stay lowercase and never reach a note,
// a graph value or a remote message; they only widen the local find string.
export const ALIASES={
  voiceColor:['音色','染色','timbre','tone','color'],
  gain:['增益','音量','电平','trim','level','volume','fader'],
  pan:['声像','平衡','左右','balance','stereo','l/r','LR'],
  width:['宽度','立体声','side','stereo','width'],
  mono:['单声道','合并','mono','merge','sum'],
  swap:['交换','对调','swap','l/r','LR'],
  invert:['极性','相位','polarity','phase','invert'],
  mix:['混音','混合','合并','sum','mixer','merge','blend'],
  highpass:['低切','高通','滤波','hp','highpass','filter','rumble','cut'],
  lowpass:['高切','低通','滤波','lp','lowpass','filter','roll'],
  softclip:['饱和','软削波','失真','soft clip','saturation','distortion','clip'],
  eq:['均衡','equalizer','eq','频点','band','bell'],
  lowshelf:['低架','低频','shelf','bass','low','weight'],
  highshelf:['高架','高频','shelf','treble','high','brightness'],
  gate:['门限','噪声门','闸门','gate','noise gate','threshold','attenuate'],
  compressor:['压缩','压限','comp','compressor','dynamics','ratio'],
  limiter:['限幅','限制器','上限','limiter','peak','ceiling'],
  deesser:['齿音','嘶声','sibilance','de-esser','ess','s'],
  denoise:['降噪','噪声','底噪','noise reduction','denoise','clean','floor'],
  delay:['延迟','回声','echo','delay','time','repeat'],
  dualEcho:['双回声','双抽头','dual echo','two-tap','cross','echo'],
  shortIR:['卷积','脉冲响应','混响','房间','convolution','ir','impulse','room'],
  reverb:['混响','空间','大厅','房间','reverb','hall','room','space'],
  chorus:['合唱','变宽','chorus','widening','modulation'],
  flanger:['镶边','梳状','flanger','sweep','comb','modulation'],
  phaser:['移相','相位','phaser','notch','modulation'],
  tremolo:['颤音','振幅','tremolo','pulse','rate'],
  note:['便签','文本','note','text','memo']
};
// Category names are searchable and rendered as section headers.
export const GROUPS={
  tone:['音色','Tone'], level:['电平','Level'], space:['空间','Space'],
  dynamics:['动态','Dynamics'], mix:['混音','Mix'], utility:['实用','Utility']
};

// Keep ARIA references unique across canvases and menu replacements.
let listSeq=0;
function listId(kind) {
  let id;
  do { id='patch-'+kind+'-'+(++listSeq); } while (document.getElementById(id));
  return id;
}

// Owned by the mounted canvas (a dialog in the FX editor). Every action closes
// the menu first: a command may replace that canvas and all its listeners.
export function patchMenu(canvas,zh) {
  const tr=(cn,en)=>zh?cn:en;
  let dismiss;
  function close() { dismiss?.(); }
  function open(event,title,commands,insert,searchOnly=false,options={}) {
    event.preventDefault();
    event.stopPropagation();
    close();
    // Batch rewiring confirmations pass their already-localized review lines
    // here. Keep only real strings; every line renders verbatim, never HTML.
    const review=Array.isArray(options.review)?options.review.filter(line=>typeof line==='string' && line!==''):[];
    const reviewId=review.length?listId('review'):null;
    const parent=canvas.closest('dialog') || document.body;
    const box=document.createElement('div');
    box.className='patch-menu';
    box.role='group';
    box.setAttribute('aria-label',title);
    const head=document.createElement('strong');
    head.textContent=head.title=title;
    box.append(head);
    const controller=new AbortController();
    const on=(target,type,fn,capture=false)=>target.addEventListener(type,fn,{capture,signal:controller.signal});
    const previous=event.target.closest('button,[tabindex]') || canvas;
    dismiss=()=>{
      controller.abort();
      box.remove();
      dismiss=null;
    };
    const exit=()=>{
      close();
      if (previous.isConnected) previous.focus({preventScroll:true});
      else canvas.focus({preventScroll:true});
    };
    let navigateResults,selectResult;
    function position() {
      const rect=previous.getBoundingClientRect();
      const x=event.clientX || rect.left+14, y=event.clientY || rect.top+14;
      box.style.left=Math.max(8,Math.min(x,innerWidth-box.offsetWidth-10))+'px';
      box.style.top=Math.max(8,Math.min(y,innerHeight-box.offsetHeight-10))+'px';
    }
    function button(key,label,run,glyph='next',hint='') {
      const el=document.createElement('button');
      el.type='button';
      el.dataset.patch=key;
      el.innerHTML=icon(glyph,16);
      el.append(document.createTextNode(label));
      if (hint) el.title=hint;
      el.onclick=e=>{
        e.stopPropagation();
        if (key!=='add' && key!=='back') exit();
        run();
      };
      box.append(el);
      return el;
    }
    function home() {
      navigateResults=selectResult=null;
      box.replaceChildren(head);
      // The review list sits between the title and the buttons on the home
      // layer only; the search layer keeps its own shape.
      let reviewList=null;
      if (reviewId) {
        reviewList=document.createElement('div');
        reviewList.dataset.patchReview='';
        reviewList.id=reviewId;
        for (const line of review) {
          const row=document.createElement('p');
          row.textContent=line;
          reviewList.append(row);
        }
        box.append(reviewList);
      }
      let first=null,addButton=null;
      if (insert) addButton=button('add',options.addLabel || tr('添加节点','Add node'),library,'plus');
      for (const row of commands) if (row) {
        const action=button(...row);
        first ??= action;
      }
      // The first command row is the confirmation action; describe it with the
      // review list so assistive tech reads the scope before confirming.
      if (reviewList) (first||addButton)?.setAttribute('aria-describedby',reviewList.id);
      position();
      box.querySelector('button')?.focus({preventScroll:true});
    }
    function library() {
      box.replaceChildren(head);
      if (!searchOnly) button('back',tr('返回菜单','Back to menu'),home,'layers');
      let scope;
      if (options.scopes?.length) {
        scope=document.createElement('select');
        scope.setAttribute('aria-label',tr('放入发送或总线','Target send or bus'));
        for (const [value,text] of options.scopes) scope.add(new Option(text,value));
        box.append(scope);
      }
      const search=document.createElement('input');
      search.type='search';
      search.placeholder=tr('搜索节点…','Search nodes…');
      search.setAttribute('aria-label',search.placeholder);
      box.append(search);
      const list=document.createElement('div');
      list.className='patch-results';
      list.id=listId('results');
      list.setAttribute('role','listbox');
      list.setAttribute('aria-label',search.placeholder);
      search.setAttribute('role','combobox');
      search.setAttribute('aria-autocomplete','list');
      search.setAttribute('aria-expanded','true');
      search.setAttribute('aria-controls',list.id);
      box.append(list);
      const allow=typeof options.filter==='function'?options.filter:()=>true;
      // Group candidates by their first appearance, keeping catalog order.
      const grouped=new Map();
      for (const [kind,def] of Object.entries(catalog)) {
        if (!allow(kind)) continue;
        const key=def.group??'utility';
        if (!grouped.has(key)) grouped.set(key,[]);
        grouped.get(key).push([kind,def]);
      }
      const sections=[];
      for (const [group,entries] of grouped) {
        const header=document.createElement('div');
        header.className='patch-group';
        const meta=GROUPS[group];
        header.textContent=meta?tr(...meta):group;
        list.append(header);
        const buttons=[];
        for (const [kind,def] of entries) {
          const el=button(kind,tr(...def.label),()=>insert(kind,scope?.value),'plus',tr(...def.hint));
          el.id=list.id+'-'+kind;
          el.setAttribute('role','option');
          el.setAttribute('aria-selected','false');
          el.dataset.find=[kind,...def.label,...def.hint,
            ...(ALIASES[kind]??[]),...(meta??[group])].join(' ').toLowerCase();
          list.append(el);
          buttons.push(el);
        }
        sections.push({header,buttons});
      }
      const empty=document.createElement('p');
      empty.textContent=tr('没有匹配的节点','No matching nodes');
      empty.hidden=true;
      list.append(empty);
      const visible=[];
      let index=-1;
      const select=next=>{
        if (next===index) return;
        if (index>=0) visible[index].setAttribute('aria-selected','false');
        index=next;
        if (index<0) return search.removeAttribute('aria-activedescendant');
        visible[index].setAttribute('aria-selected','true');
        search.setAttribute('aria-activedescendant',visible[index].id);
      };
      selectResult=(target,hover=false)=>{
        const option=target.closest('[role=option]:not([hidden])');
        const next=visible.indexOf(option);
        if (hover && next<0) return;
        select(next);
        if (hover && list.contains(document.activeElement) && document.activeElement!==option)
          option.focus({preventScroll:true});
      };
      // Keep typing in search while arrows move only the active option.
      navigateResults=step=>{
        if (!step) return visible[index<0?0:index]?.click();
        const next=index<0 ? (step>0 ? 0 : visible.length-1) : index+step;
        if (next<0 || next>=visible.length) return;
        select(next);
        visible[next].scrollIntoView?.({block:'nearest'});
      };
      const apply=()=>{
        select(-1);
        list.scrollTop=0;
        visible.length=0;
        const q=search.value.trim().toLowerCase();
        for (const {header,buttons} of sections) {
          const start=visible.length;
          for (const el of buttons) {
            el.hidden=q?!el.dataset.find.includes(q):false;
            if (!el.hidden) visible.push(el);
          }
          header.hidden=visible.length===start;
        }
        empty.hidden=visible.length>0;
      };
      search.oninput=apply;
      search.onblur=()=>select(-1);
      apply();
      position();
      search.focus({preventScroll:true});
    }
    on(document,'pointerdown',e=>{ if (!box.contains(e.target)) close(); },true);
    on(document,'focusin',e=>{ if (!box.contains(e.target)) close(); },true);
    // A view change may remove the focused search or command. Leave an
    // explicit move to another control alone.
    const dismissOnViewChange=()=>box.contains(document.activeElement)?exit():close();
    on(window,'blur',dismissOnViewChange);
    on(window,'resize',dismissOnViewChange);
    on(canvas,'scroll',dismissOnViewChange);
    on(box,'contextmenu',e=>e.preventDefault());
    if (insert) {
      // Delegate once across library rebuilds. Scrolling can change the hit
      // target without moving the pointer away from the last coordinates.
      let lastX=event.clientX,lastY=event.clientY;
      on(box,'pointermove',e=>{
        if (e.pointerType==='touch' || e.buttons || (e.clientX===lastX && e.clientY===lastY)) return;
        lastX=e.clientX;
        lastY=e.clientY;
        selectResult?.(e.target,true);
      });
      on(box,'focusin',e=>selectResult?.(e.target));
    }
    on(box,'keydown',e=>{
      if (e.key==='F8') { close(); return; }
      e.stopPropagation();
      if (e.ctrlKey || e.metaKey || e.altKey || e.isComposing || e.keyCode===229) return;
      if (e.key==='Escape') {
        e.preventDefault();
        // Step down one layer at a time; only the last Esc restores focus.
        if (!searchOnly && navigateResults) home(); else exit();
        return;
      }
      const step=e.key==='ArrowUp'?-1:e.key==='ArrowDown'?1:0;
      if (e.target.type==='search' && (step || e.key==='Enter')) {
        e.preventDefault();
        navigateResults(step);
        return;
      }
      if (e.target.tagName==='SELECT' && e.key!=='Tab') return;
      if (e.key==='Tab' || step) {
        e.preventDefault();
        const buttons=[...box.querySelectorAll('button:not([hidden]),input,select')];
        const i=buttons.indexOf(e.target);
        const next=step || (e.shiftKey?-1:1);
        buttons[(i+next+buttons.length)%buttons.length].focus();
      }
    });
    parent.append(box);
    if (searchOnly && insert) library(); else home();
  }
  return {open,close};
}
