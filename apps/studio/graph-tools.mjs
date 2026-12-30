// SPDX-License-Identifier: AGPL-3.0-only
import { tag } from '../console/ui.mjs';
import { presets, processorId } from '../../packages/routes/workflow.mjs';
import { patchMenu } from './patch-menu.mjs';
import { canvasModel } from './canvas-model.mjs';
import { canvasFrames } from './canvas-frames.mjs';
import { canvasBoard } from './canvas-board.mjs';
import { canvasCables } from './canvas-cables.mjs';
import { canvasMap } from './canvas-map.mjs';

export function graphTools(options) {
  const {model,action,drawer}=options;
  const edits=canvasModel(options);
  let lastClick, mounted, arcClick;
  function open(id) {
    const {mix,selected}=model;
    const own=mix.edges.filter(e=>e.sourceNode===selected);
    const scope=id || mix.buses.find(b=>b.id===selected)?.id ||
      own.find(e=>e.enabled)?.id || own[0]?.id || mix.edges[0]?.id;
    if (model.view!=='graph' && !model.strips.showGraph(scope)) return;
    mounted?.open(id || mounted.scope() || scope);
  }
  function locate(target) {
    if (model.live || !model.inUse) return 'stale';
    const node=model.mix?.racks?.[target.scope]?.nodes.find(n=>n.id===target.node);
    if (!node || node.kind!==target.kind || processorId(node)!==target.id ||
        !Number.isFinite(node.values[target.index])) return 'stale';
    if (document.querySelector('dialog[open]') || mounted?.busy()) return 'busy';
    if (!model.strips.showGraph(target.scope)) return 'stale';
    return mounted?.reveal(target.scope+'/'+target.node,target.index)?'located':'stale';
  }
  function mount({viewport,state,choose,session,busy,selectPair}) {
    const {mix,lang,t}=model;
    const zh=lang==='zh', tr=(cn,en)=>zh?cn:en;
    const board=viewport.querySelector('.board');
    const menu=patchMenu(viewport,zh);
    const node=id=>session.nodes.find(n=>n.id===id);
    const edge=id=>mix.edges.find(e=>e.id===id);
    const shown=e=>e && node(e.sourceNode) && node(e.destinationNode);
    const bus=id=>node(id)?.kind!=='input' && !!node(id);
    const scopeFor=id=>{
      if (bus(id) || shown(edge(id))) return id;
      const pair=edge(state.edge);
      if (shown(pair) && (!id || pair.sourceNode===id)) return pair.id;
      const matches=mix.edges.filter(e=>e.sourceNode===id && shown(e));
      return (matches.find(e=>e.enabled) || matches[0])?.id;
    };
    const title=id=>bus(id)?tr('总线 ','Bus ')+tag(node(id)):
      shown(edge(id))?tag(node(edge(id).sourceNode))+' → '+tag(node(edge(id).destinationNode)):
      tr('节点图','Routing graph');
    const canEdit=()=>!busy() && !model.live && model.mix===mix && viewport.isConnected;
    const inspect=id=>{
      choose(id);
      drawer(true);
      const aside=document.querySelector('#channel-drawer');
      aside.scrollTop=0;
      aside.querySelector('button:not([hidden]):not([disabled])')?.focus({preventScroll:true});
    };
    const toast=document.createElement('output');
    toast.className='fx-feedback';
    toast.hidden=true;
    viewport.parentElement.append(toast);
    const error=(text=tr('未应用。请检查反馈环路、端口、录音锁或节点上限。','No change. Check cycles, ports, recording locks or node limits.'))=>{
      toast.hidden=false;
      toast.textContent=text;
    };
    toast.onclick=()=>{ toast.hidden=true; };
    viewport.addEventListener('pointerdown',()=>{ toast.hidden=true; },true);

    function command(op,keys,args) {
      if (!canEdit()) return;
      const scope=keys[0]?.split('/')[0] || scopeFor();
      if (op==='mixer') return model.strips.showMixer(scope);
      if (['copy','paste'].includes(op) && keys.some(k=>k.split('/')[0]!==scope))
        return error(tr('请在同一发送或总线上复制、粘贴。','Copy and paste within a single send or bus.'));
      if (!keys.length && op==='paste' && scope) keys=[scope];
      const result=edits.change(op,keys,args);
      if (!result) return error();
      if (result===true) return;
      if (op==='delete') mounted?.frames.forget(keys);
      if (!mounted) return;
      if (op==='preset') mounted?.frames.forget([...view.cards.keys()].filter(id=>id.startsWith(scope+'/')));
      const select=result.length?result:keys.filter(id=>id.includes('/'));
      const current=mounted?.frames;
      if (!current) return;
      current.select(select);
      if (result.length) current.fit(result);
      if (result.length===1) mounted.reveal(result[0]);
      mounted.viewport.focus({preventScroll:true});
    }
    const racks=new Map(Object.entries(mix.racks || {}).filter(([id])=>bus(id)||shown(edge(id))));
    const view=canvasBoard({board,racks,edge,zh,command,title,state,inspect,session,canPanel:!!model.inUse});
    const map=canvasMap({board,viewport,zh});
    const frames=canvasFrames({
      board,viewport,zh,key:mix.probe?'':[mix.layout || 'local',mix.inputs.length,mix.buses.length].join('.'),
      editable:canEdit,action:command,menu:(e,rows)=>menu.open(e,tr('分组','Group'),rows),
      focus:key=>{ state.fx=key; },change:()=>{view.redraw();map.update();}
    });
    const search=(e,scope,args={})=>{
      if (canEdit() && scope) menu.open(e,title(scope),[],kind=>command('add',[scope],{kind,...args}),true);
    };
    const cables=canvasCables({board,view,edge,editable:canEdit,command,search,error});
    function reveal(key,index) {
      const card=view.cards.get(key);
      if (!card || card.hidden) return false;
      frames.select(key);
      frames.fit([key]);
      const target=Number.isInteger(index) && card.querySelector('[data-fx-param="'+index+'"]');
      (target || card).focus({preventScroll:true});
      return true;
    }
    function library(scope) {
      if (!scope) return model.strips.open();
      const r=viewport.getBoundingClientRect();
      const e={preventDefault(){},stopPropagation(){},target:viewport,clientX:r.left+Math.max(4,r.width/2-145),clientY:r.top+24};
      search(e,scope);
    }
    // Channel selection mounts new DOM. Double-click detection must survive it.
    function activate(event,id) {
      if (event.detail===0) { lastClick=null; return false; }
      const prev=lastClick;
      lastClick={id,mix,x:event.clientX,y:event.clientY,time:event.timeStamp};
      if (prev?.id!==id || prev.mix!==mix || event.timeStamp-prev.time>430 ||
          Math.hypot(event.clientX-prev.x,event.clientY-prev.y)>5) return false;
      lastClick=null;
      if (edge(id)) search(event,id);
      else inspect(id);
      return true;
    }
    const outputMenu=scope=>{
      if (!bus(scope)) return [];
      const rec=edits.recorder, status=rec.status(scope);
      const tap=racks.get(scope)?.nodes.some(n=>n.id==='rec');
      return [
        !tap && ['record-tap',tr('添加录音节点','Add WAV tap'),()=>command('record-tap',[scope]),'plus'],
        status.canStart && ['record',tr('录制 WAV…','Record WAV…'),()=>rec.start(scope),'pulse'],
        status.canStop && ['stop',tr('停止录音','Stop recording'),()=>rec.stop(scope),'pulse'],
        tap && !status.active && ['remove-tap',tr('移除录音节点','Remove WAV tap'),()=>command('remove-tap',[scope]),'close']
      ];
    };
    for (const [scope,graph] of racks) {
      if (!graph.nodes.some(n=>n.id==='rec')) continue;
      const parent=board.querySelector('[data-node="'+scope+'"]');
      if (!parent) continue;
      const tap=document.createElement('button');
      tap.className='fx-tap';
      tap.textContent='● WAV';
      tap.onclick=e=>menu.open(e,title(scope),outputMenu(scope));
      tap.onpointerdown=e=>e.stopPropagation();
      parent.append(tap);
    }
    function context(e) {
      if (!canEdit() || cables.busy() || e.target.closest('textarea,input,.fx-frame')) return;
      lastClick=null;
      const card=e.target.closest('.fx-card'), arc=e.target.closest('.fx-arc');
      const item=node(e.target.closest('[data-node]')?.dataset.node);
      const cable=e.target.closest('[data-path]')?.dataset.path;
      const id=card?.dataset.scope || arc?.dataset.scope || e.target.closest('.fx-sum')?.dataset.scope || cable || item?.id;
      const scope=scopeFor(id);
      const key=card?.dataset.fxKey;
      if (key && !frames.selected().includes(key)) frames.select(key);
      const ids=frames.selected();
      const fx=key && racks.get(scope).nodes.find(n=>n.id===key.split('/')[1]);
      const effect=fx && fx.kind!=='note';
      const wire=arc && {to:arc.dataset.to,port:Number(arc.dataset.port)};
      const add=scope?kind=>command('add',[scope],{kind,...(wire || (effect?{after:fx.id}:{}))}):null;
      const run=cmd=>()=>command(cmd,ids);
      const rows=[
        effect && ['edit',tr('节点参数','Node settings'),()=>reveal(key,0),'settings'],
        effect && ['bypass',fx.bypass?tr('启用 · Ctrl+B','Enable · Ctrl+B'):tr('旁路 · Ctrl+B','Bypass · Ctrl+B'),run('toggle-bypass'),'pulse'],
        effect && ['mute',fx.muted?tr('恢复信号 · Ctrl+M','Unmute · Ctrl+M'):tr('静音节点 · Ctrl+M','Mute · Ctrl+M'),run('toggle-mute'),'input'],
        effect && fx.kind!=='mix' && ['parallel',tr('并联干湿分支','Parallel dry / wet'),()=>command('parallel',[key]),'layers'],
        !!ids.length && ['group',tr('为所选节点分组 · Ctrl+G','Group selection · Ctrl+G'),()=>frames.group(),'layers'],
        fx && ['copy',tr('复制 · Ctrl+C','Copy · Ctrl+C'),run('copy'),'layers'],
        scope && edits.canPaste() && ['paste',tr('粘贴 · Ctrl+V','Paste · Ctrl+V'),()=>command('paste',[scope]),'plus'],
        item && ['settings',tr('通道设置','Channel settings'),()=>inspect(item.id),'settings'],
        item && ['device',tr('选择音频设备','Select device'),()=>action('pick-device',item.id),'cable'],
        item?.target==='m:player' && ['media',tr('媒体播放器','Media player'),()=>action('media-player'),'music'],
        id && ['mixer',tr('在调音台中查看','Show in mixer'),()=>model.strips.showMixer(id),'mixer'],
        effect && model.inUse && fx.values.length>0 && ['panel',tr('添加到副屏','Add to panel'),()=>command('panel',[key]),'deck'],
        item && ['hide',tr('隐藏此通道','Hide channel'),()=>model.strips.hide(item.id),'layers'],
        !id && !model.inUse && ['devices',tr('输入与输出设置','Inputs and outputs'),()=>action('devices'),'cable'],
        !id && ['layout',tr('布局与可见通道','Layout and visibility'),()=>model.strips.open(),'layers'],
        !id && ['arrange',t('arrange'),()=>document.querySelector('.graph-tools [data-action=arrange]').click(),'arrange'],
        !id && ['fit',t('fit'),()=>document.querySelector('.graph-tools [data-action=fit]').click(),'fit'],
        ...outputMenu(scope),
        scope && !fx && ['presets',tr('替换为预设…','Replace with preset…'),()=>menu.open(e,title(scope),
          presets.map(p=>[p.id,tr(...p.label),()=>command('preset',[scope],{id:p.id}),'pulse'])),'layers'],
        racks.has(scope) && !fx && ['chain',racks.get(scope).bypass?tr('启用整条链','Enable chain'):tr('旁路整条链','Bypass chain'),()=>command('chain',[scope]),'pulse'],
        arc && ['unlink',tr('断开此连接','Remove link'),()=>command('unlink',[scope],wire),'cable'],
        (cable || arc && edge(scope)?.enabled) && ['disconnect',tr('断开发送','Disconnect send'),()=>{
          const route=edge(scope);
          if (canEdit() && route?.enabled) model.patch(route.sourceNode,route.destinationNode);
        },'cable'],
        fx && ['delete',tr('删除所选 · Delete','Delete selection · Delete'),run('delete'),'close']
      ];
      menu.open(e,title(scope),rows,add);
    }
    viewport.oncontextmenu=context;
    viewport.ondblclick=e=>{
      if (!canEdit() || e.target.closest('.node,.fx-card,.wire,.fx-frame,.fx-sum,button,input,textarea')) return;
      search(e,scopeFor());
    };
    board.addEventListener('click',e=>{
      const arc=e.target.closest('.fx-arc');
      if (!arc || !canEdit()) return;
      const {scope,to,port}=arc.dataset, route=edge(scope);
      if (arcClick?.mix===mix && arcClick.scope===scope && arcClick.to===to &&
          arcClick.port===port && e.timeStamp-arcClick.time<430) {
        arcClick=null;
        search(e,scope,{to,port:Number(port)});
        return;
      }
      arcClick={scope,to,port,mix,time:e.timeStamp};
      if (route && state.edge!==scope) selectPair(route.sourceNode,route.destinationNode,route.sourceNode);
      else if (!route) inspect(scope);
    });
    const inputDrop=(e,source)=>{
      const scope=scopeFor(source);
      const hit=document.elementFromPoint(e.clientX,e.clientY);
      if (!scope || !hit || !board.contains(hit) || hit.closest('.node,.fx-frame,.fx-sum,.wire')) return;
      const target=hit.closest('.fx-port');
      if (!target) {
        if (!hit.closest('.fx-card')) search(e,scope,{after:'src'});
        return;
      }
      const card=target.closest('.fx-card'), id=card.dataset.scope;
      if (target.dataset.port==='out' || edge(id)?.sourceNode!==source) return error();
      command('link',[id],{from:'src',to:card.dataset.fxKey.split('/')[1],port:target.dataset.port==='b'?1:0});
    };
    viewport.addEventListener('keydown',e=>{
      if (e.defaultPrevented || e.ctrlKey || e.metaKey || e.altKey || e.target.closest('input,textarea,select,button,[role=slider]')) return;
      if (e.key==='.' && !e.shiftKey) {
        e.preventDefault();
        if (frames.selected().length) frames.fit();
        else viewport.parentElement.querySelector('[data-action=fit]').click();
      }
      if (e.key==='Tab' && !e.shiftKey && e.target===viewport && scopeFor()) {
        e.preventDefault();
        library(scopeFor());
      }
    });
    viewport.parentElement.querySelector('[data-action=arrange]')?.addEventListener('click',()=>frames.reset());
    mounted={viewport,frames,reveal,busy:()=>busy()||cables.busy(),scope:()=>scopeFor(),open:library};
    return {activate,inputDrop,align:view.align,minWidth:view.minWidth,minHeight:view.minHeight,
      place(...args) {
        const result=view.place(...args);
        frames.refresh();
        map.update();
        return result;
      },
      dispose() {
        if (mounted?.viewport===viewport) mounted=null;
        menu.close();
        cables.dispose();
        frames.dispose();
        map.dispose();
      }
    };
  }
  return {mount,open,locate};
}
