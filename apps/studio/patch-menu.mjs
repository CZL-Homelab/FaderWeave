// SPDX-License-Identifier: AGPL-3.0-only
import { catalog } from '../../packages/routes/workflow.mjs';
import { icon } from '../console/ui.mjs';

// Owned by the mounted canvas (a dialog in the FX editor). Every action closes
// the menu first: a command may replace that canvas and all its listeners.
export function patchMenu(canvas,zh) {
  const tr=(cn,en)=>zh?cn:en;
  let dismiss;
  function close() { dismiss?.(); }
  function open(event,title,commands,insert,searchOnly=false) {
    event.preventDefault();
    event.stopPropagation();
    close();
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
      box.replaceChildren(head);
      if (insert) button('add',tr('添加节点','Add node'),library,'plus');
      for (const row of commands) if (row) button(...row);
      position();
      box.querySelector('button')?.focus({preventScroll:true});
    }
    function library() {
      box.replaceChildren(head);
      button('back',tr('返回菜单','Back to menu'),home,'layers');
      const search=document.createElement('input');
      search.type='search';
      search.placeholder=tr('搜索节点…','Search nodes…');
      search.setAttribute('aria-label',search.placeholder);
      box.append(search);
      const list=document.createElement('div');
      list.className='patch-results';
      box.append(list);
      for (const [kind,{label,hint}] of Object.entries(catalog)) {
        const el=button(kind,tr(...label),()=>insert(kind),'plus',tr(...hint));
        el.dataset.find=[kind,...label,...hint].join(' ').toLowerCase();
        list.append(el);
      }
      const empty=document.createElement('p');
      empty.textContent=tr('没有匹配的节点','No matching nodes');
      empty.hidden=true;
      list.append(empty);
      search.oninput=()=>{
        for (const el of list.querySelectorAll('button')) el.hidden=!el.dataset.find.includes(search.value.trim().toLowerCase());
        empty.hidden=!!list.querySelector('button:not([hidden])');
      };
      position();
      search.focus({preventScroll:true});
    }
    on(document,'pointerdown',e=>{ if (!box.contains(e.target)) close(); },true);
    on(document,'focusin',e=>{ if (!box.contains(e.target)) close(); },true);
    on(window,'blur',close);
    on(window,'resize',close);
    on(canvas,'scroll',close);
    on(box,'contextmenu',e=>e.preventDefault());
    on(box,'keydown',e=>{
      if (e.key==='F8') { close(); return; }
      if (e.ctrlKey || e.metaKey || e.altKey || e.isComposing) return;
      e.stopPropagation();
      if (e.key==='Escape') { e.preventDefault(); exit(); return; }
      if (e.key==='Enter' && e.target.type==='search') {
        e.preventDefault();
        box.querySelector('.patch-results button:not([hidden])')?.click();
        return;
      }
      const buttons=[...box.querySelectorAll('button:not([hidden]),input')];
      const i=buttons.indexOf(e.target);
      if (e.key==='Tab' || e.key==='ArrowUp' || e.key==='ArrowDown') {
        e.preventDefault();
        const next=e.key==='ArrowUp' || (e.key==='Tab' && e.shiftKey) ? -1:1;
        buttons[(i+next+buttons.length)%buttons.length].focus();
      }
    });
    parent.append(box);
    if (searchOnly && insert) library(); else home();
  }
  return {open,close};
}
