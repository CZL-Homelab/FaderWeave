// SPDX-License-Identifier: AGPL-3.0-only
import { icon, tag } from '../console/ui.mjs';
import { platform } from './host.mjs';
import { affectedOutputs, canvasId, catalog, editGraph, presets, processorId } from '../../packages/routes/workflow.mjs';
import { patchMenu, ALIASES } from './patch-menu.mjs';
import { canvasModel } from './canvas-model.mjs';
import { canvasFrames, canvasLayout } from './canvas-frames.mjs';
import { canvasBoard, canvasOrigins } from './canvas-board.mjs';
import { canvasCables } from './canvas-cables.mjs';
import { appearance, boardPoint } from './canvas-wires.mjs';
import { canvasMap } from './canvas-map.mjs';
import { beginVisual } from './canvas-journal.mjs';
import { canvasCamera } from './canvas-camera.mjs';
import { canvasNavigation } from './canvas-navigation.mjs';
import { templateDialog } from './template-dialog.mjs';
import { canvasDialog } from './canvas-style.mjs';
import { canvasLibrary } from './canvas-library.mjs';
import { canvasFindDialog } from './canvas-find-dialog.mjs';
import { anchoredDraftButton, mountAnchoredDraftLayer } from './canvas-anchored-draft.mjs';
import { countHiddenWires, hiddenWiresLabel, linkVisibilityLabel, nextLinkVisibilityMode, parseLinkVisibilityMode } from './canvas-link-visibility.mjs';

const preferenceKey='fw.studio.navigation.v1';
// Global link-visibility mode is a view preference like navigation, not
// scene data: stored locally, never sent to the audio engine.
const linkVisibilityKey='fw.studio.link-visibility.v1';
function linkVisibilitySettings() {
  try {
    const value=JSON.parse(localStorage.getItem(linkVisibilityKey));
    return parseLinkVisibilityMode(typeof value==='string'?value:value?.mode);
  } catch { return parseLinkVisibilityMode(); }
}
function persistLinkVisibility(mode) {
  try { localStorage.setItem(linkVisibilityKey,JSON.stringify({mode})); }
  catch { /* Private browsing or quota: keep the in-memory mode only. */ }
}
// Global link-render mode is a view preference like link visibility,
// not scene data: stored locally, never sent to the audio engine.
// Spline is the default; cycling only repaints wires in the new mode.
const linkRenderKey='fw.studio.link-render-mode.v1';
const LINK_RENDER_MODES=['spline','straight','linear'];
function parseLinkRenderMode(value) {
  return LINK_RENDER_MODES.includes(value) ? value : 'spline';
}
function nextLinkRenderMode(value) {
  const current=parseLinkRenderMode(value);
  return LINK_RENDER_MODES[(LINK_RENDER_MODES.indexOf(current) + 1) % LINK_RENDER_MODES.length];
}
function linkRenderSettings() {
  try {
    const value=JSON.parse(localStorage.getItem(linkRenderKey));
    return parseLinkRenderMode(typeof value==='string'?value:value?.mode);
  } catch { return parseLinkRenderMode(); }
}
function persistLinkRenderMode(mode) {
  try { localStorage.setItem(linkRenderKey,JSON.stringify({mode})); }
  catch { /* Private browsing or quota: keep the in-memory mode only. */ }
}
function linkRenderLabel(mode, zh = false) {
  switch (parseLinkRenderMode(mode)) {
    case 'straight': return zh ? '直线连线' : 'Straight links';
    case 'linear': return zh ? '直角连线' : 'Linear links';
    default: return zh ? '曲线连线' : 'Spline links';
  }
}
function navigationSettings() {
  try {
    const value=JSON.parse(localStorage.getItem(preferenceKey));
    return {mode:value?.mode==='standard'?'standard':'drag',guides:value?.guides!==false};
  } catch { return {mode:'drag',guides:true}; }
}

export function graphTools(options) {
  const {model,action,drawer,render}=options;
  const edits=canvasModel(options);
  const navigation=navigationSettings();
  let linkVisibilityMode=linkVisibilitySettings();
  let linkRenderMode=linkRenderSettings();
  let lastClick, mounted, arcClick, copied, hand=false;
  model.layoutBusy=()=>mounted?.busy();
  function renderSelection(ids) {
    render();
    mounted?.frames.select(ids);
    mounted?.viewport.focus({preventScroll:true});
  }
  model.refreshLayout=(layout,rows)=>{
    if (mounted?.layout!==layout) return;
    if (rows.changes) return renderSelection(rows.ids);
    mounted.frames.refresh(rows);
    mounted.frames.select(rows.map(([id])=>id));
  };
  function open(id) {
    const {mix,selected}=model;
    const own=mix.edges.filter(e=>e.sourceNode===selected);
    const scope=id || mix.buses.find(b=>b.id===selected)?.id || own.find(e=>e.enabled)?.id || own[0]?.id;
    if (model.view!=='graph' && !model.strips.showGraph(scope)) return;
    mounted?.open(id || mounted.scope() || scope,!id);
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
  function mount({viewport,state,choose,session,busy,zoom,grow,scaled,channelHandles}) {
    const {mix,lang,t}=model;
    const zh=lang==='zh', tr=(cn,en)=>zh?cn:en;
    const board=viewport.querySelector('.board');
    const menu=patchMenu(viewport,zh);
    const dialog=canvasDialog(viewport,zh);
    const node=id=>session.nodes.find(n=>n.id===id);
    const edge=id=>mix.edges.find(e=>e.id===id);
    const shown=e=>e && node(e.sourceNode) && node(e.destinationNode);
    const bus=id=>node(id)?.kind!=='input' && !!node(id);
    const scopeFor=id=>{
      if (bus(id) || shown(edge(id)) || (id && racks.has(id))) return id;
      const pair=edge(state.edge);
      if (shown(pair) && (!id || pair.sourceNode===id)) return pair.id;
      const matches=mix.edges.filter(e=>e.sourceNode===id && shown(e));
      return (matches.find(e=>e.enabled) || matches[0])?.id;
    };
    const title=id=>bus(id)?tr('总线 ','Bus ')+tag(node(id)):
      shown(edge(id))?tag(node(edge(id).sourceNode))+' → '+tag(node(edge(id).destinationNode)):
      tr('节点图','Routing graph');
    const available=()=>!busy() && !model.live && model.mix===mix && viewport.isConnected;
    const canEdit=()=>!hand && available();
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
    viewport.addEventListener('pointerdown',e=>{
      toast.hidden=true;
      // A blank pan can capture the click above the board.
      if (arcClick && (e.button!==0 || !e.target.closest('.fx-arc'))) arcClick=null;
    },true);

    let cursor, updateFrame;
    const pointer=event=>({target:viewport,preventDefault(){},stopPropagation(){},
      clientX:event.clientX,clientY:event.clientY});
    function center() {
      const r=viewport.getBoundingClientRect();
      return pointer({clientX:r.left+viewport.clientWidth/2,clientY:r.top+viewport.clientHeight/2});
    }
    viewport.addEventListener('pointermove',e=>{cursor=pointer(e);});
    viewport.addEventListener('pointerleave',()=>{cursor=null;});
    function command(op,keys,args={},reroute) {
      if (!canEdit()) return;
      // Confirm against the original board. A successful change synchronously
      // remounts the wires, and only that new board can inherit the bends.
      if (reroute) {
        const {wires}=view;
        if (mounted?.wires!==wires || !wires.current(reroute)) return error();
      }
      const scope=keys[0]?.split('/')[0] || scopeFor();
      if (op==='mixer') return model.strips.showMixer(scope);
      if (['pin','collapse','lines'].includes(op)) {
        if (!keys.length) return;
        const end=beginVisual(layout,[visual.flags,layout.points],keys);
        if (op==='pin') frames.remember(keys);
        visual.toggle(keys,op);
        end(model.recordLayout);
        return renderSelection(keys);
      }
      if (['paste','paste-inputs'].includes(op)) {
        if (!scope) return model.strips.open();
        keys=[scope];
        args={...args,point:args.point || boardPoint(board,cursor || center())};
      }
      const capture=op==='copy' || op==='duplicate'?frames.copyLayout(keys):null;
      const meta=['paste','paste-inputs','duplicate','delete','preset'].includes(op)
        ?beginVisual(layout,[layout.styles,layout.labels,layout.groups,layout.sizes,layout.points,visual.bends],keys):null;
      const rewire=visual.bends.size && ['link','unlink','move-link','reroute','fan','feed','direct','add','parallel','delete','preset'].includes(op);
      const previous=rewire && model.past.at(-1);
      const result=edits.change(op,keys,args);
      if (!result && op==='feed') return error(tr(
        '分流未应用。检查是否回接上游，或分流后超过每路 16 个效果、全局 8 个延时类效果的限制。',
        'Branch unchanged. Check for a loop, more than 16 effects per send or more than 8 delay-based effects overall.'));
      if (!result) return error();
      if (op==='copy') copied=capture;
      if (result===true) return;
      if (op==='delete') {
        mounted?.frames.forget(keys);
        mounted?.frames.removeExtras(args);
      }
      if (!mounted) return;
      // The successful graph edit has already rebuilt the board. Attach
      // the new cable geometry only to that edit, never a no-op or a lock.
      if (rewire && model.past.at(-1)!==previous) {
        const end=meta?null:beginVisual(layout,[visual.bends]);
        if (reroute) {
          const to=op==='add'?result[0]?.split('/')[1]:args.to ?? 'out';
          mounted.wires.inherit(reroute,scope,to,args.port ?? 0);
        } else if (op==='fan' && args.replacement!==null) mounted.wires.inheritFan(scope,args,visual);
        visual.retireDetached(model.mix.racks);
        end?.(model.recordLayout,true);
      }
      if (op==='preset') mounted?.frames.forget([...view.cards.keys()].filter(id=>id.startsWith(scope+'/')));
      const select=result.length?result:keys.filter(id=>id.includes('/'));
      const current=mounted?.frames;
      if (!current) return;
      if (result.length && op!=='preset') current.forget(result);
      if (result.length && args.point) {
        const transfer=op==='duplicate'?capture:op==='paste' || op==='paste-inputs'?copied:null;
        if (transfer) {
          current.setSizes(result,transfer.sizes);
          current.setStyles(result,transfer.styles);
          current.setLabels(result,transfer.labels);
        }
        current.placeAt(result,args.point,transfer?.offsets);
      }
      meta?.(model.recordLayout,true);
      current.select(select);

      mounted.viewport.focus({preventScroll:true});
    }
    const racks=new Map(Object.entries(mix.racks || {}).filter(([id])=>bus(id)||shown(edge(id))));
    // A hidden first output does not own the shared FX cards exclusively.
    for (const {feed} of racks.values()) if (feed && !racks.has(feed.scope))
      racks.set(feed.scope,mix.racks[feed.scope]);
    const visual=appearance(state,racks);
    // Read live by canvas-wires measure(), the only place fx-lines-hidden
    // is applied, so every redraw repaints the current mode. Cycling the
    // button only advances this value and redraws wires: no model, edits,
    // selection, focus or card-position change.
    visual.linkVisibility=()=>linkVisibilityMode;
    // Read live by canvas-wires measure() and knot picking, the only
    // places wire geometry is drawn or picked, so every redraw repaints
    // the current mode. Cycling only advances this value and redraws
    // wires: no model, edits, selection, focus or card-position change.
    visual.linkRenderMode=()=>linkRenderMode;
    const slot=mix.probe?'':[mix.layout || 'local',mix.inputs.length,mix.buses.length].join('.');
    const layout=state.canvasLayout??=canvasLayout(slot);
    layout.retarget(slot);
    const origin=canvasOrigins(state,mix,layout,model.positions);
    const view=canvasBoard({origin,board,racks,layout,edge,zh,command,title,state,inspect,session,visual,canPanel:!!model.inUse,
      selectKnot:handle=>{ if (canEdit()) frames.select([handle]); },beginBend:()=>{
      const end=beginVisual(layout,[visual.bends]);
      return ()=>end(model.recordLayout);
    }});
    const map=canvasMap({board,viewport,zh,prefs:state.map ??= {},navigate:(u,v,dy)=>{
      if (!mounted?.busy()) camera.navigateMap(u,v,dy);
    }});
    const updateMap=()=>{
      if (!updateFrame && viewport.isConnected && !document.hidden)
        updateFrame=requestAnimationFrame(()=>{updateFrame=null;map.update();});
    };
    view.wires.subscribe(updateMap);
    function insert(data,keys,point) {
      if (!canEdit() || !frames.canGroup() || keys.some(id=>!bus(id) && !shown(edge(id)))) return false;
      const parts=data.parts.map(({graph})=>({version:1,name:data.name,graph}));
      const result=edits.change('template',keys,{parts});
      if (!result?.length || !mounted) return false;
      const current=mounted.frames;
      const offsets=data.parts.flatMap(p=>p.graph.nodes.map(n=>({x:n.x+p.x,y:n.y+p.y})));
      current.forget(result);
      current.setSizes(result,data.parts.flatMap(p=>p.sizes || p.styles.map(()=>null)));
      current.placeAt(result,point,offsets);
      current.setStyles(result,data.parts.flatMap(p=>p.styles));
      current.select(result);
      current.group(data.name,data.style);
      current.fit(result);
      return true;
    }
    function templates({selection,label,style,at,scope}={}) {
      if (!canEdit() || mounted?.busy()) return;
      menu.close();
      const active=scope || frames.selected()[0]?.split('/')[0] || scopeFor();
      const visible=e=>shown(e) && (!e.enabled || !state.isolate || !model.selected ||
        model.selected===e.sourceNode || model.selected===e.destinationNode);
      const scopes=new Map([...mix.edges.filter(visible),...mix.buses.filter(b=>node(b.id))]
        .map(({id})=>[id,title(id)]));
      templateDialog({dialog,zh,frames,racks,scopes,active,point:boardPoint(board,at || center()),
        insert,selection,label,style});
    }
    function updateHint() {
      const hint=hand?tr('抓手 · 拖动画布 · 按 V 恢复选择','Hand · Drag to pan · V to select'):navigation.mode==='standard'?
        tr('左拖框选 · 滚轮平移 · Ctrl+滚轮缩放','Drag to select · Wheel pans · Ctrl+wheel zooms'):
        tr('右键添加节点 · 双击设置 · 滚轮缩放','Right-click to add · Double-click to edit · Wheel to zoom');
      viewport.title=hint;
      viewport.dataset.navigation=navigation.mode;
      viewport.dataset.tool=hand?'hand':'select';
      // Inert covers native controls and keyboard focus as well as pointer
      // hits. Leave the viewport, minimap and mixer controls accessible.
      board.parentElement.inert=hand;
      viewport.parentElement.querySelector('[data-action=arrange]').disabled=hand;
      const workflow=viewport.parentElement.querySelector('.graph-route [data-action=workflow]');
      if (workflow) workflow.disabled=hand;
      viewport.parentElement.querySelector('.graph-hint').textContent=hint;
    }
    updateHint();
    const nav=canvasNavigation({viewport,zh,preferences:navigation,hand,onTool:next=>{
      if (mounted?.busy() || board.querySelector('[data-dragging="true"]')) return false;
      menu.close();
      lastClick=arcClick=null;
      hand=next;
      updateHint();
      frames.syncSelection();
    },onTemplates:()=>templates(),onChange:()=>{
      updateHint();
      try { localStorage.setItem(preferenceKey,JSON.stringify(navigation)); }
      catch { error(tr('设置只在当前窗口有效。','Settings apply only to this window.')); }
    }});
    const frames=canvasFrames({
      navigation,dialog,channelHandles,channelPositions:model.positions,visual,reroutes:view.wires.reroutes,onTemplate:(selection,label,style)=>templates({selection,label,style}),
      board,viewport,zh,layout,grow,renderSelection,recordLayout:model.recordLayout,
      editable:canEdit,action:command,menu:(e,rows)=>menu.open(e,tr('分组','Group'),rows),
      focus:key=>{ state.fx=key; },fitBounds:target=>camera.fit(target),selectionChanged:updateMap,change:ids=>{view.redraw(ids);updateMap();}
    });
    const camera=canvasCamera({board,viewport,state,navigation,changed:scale=>{
      scaled(scale);
      frames.reproject();
      updateMap();
    }});
    // ComfyUI_frontend f139c90 `Comfy.Canvas.ResetView`, view state only:
    // 100% zoom at the origin. In-flow beside the zoom/Fit cluster, before
    // the non-shrinking `.actions` so it stays inside a narrow viewport.
    // No `data-action`: the global click dispatch must never see it. The
    // handler only calls the camera, so selection and focus stay where
    // the activator left them (a clicked button keeps its own focus).
    const resetViewLabel=tr('复位视图','Reset view');
    const resetViewButton=document.createElement('button');
    resetViewButton.type='button';
    resetViewButton.className='tool fx-reset-view-button';
    resetViewButton.dataset.resetView='';
    resetViewButton.title=resetViewLabel;
    resetViewButton.setAttribute('aria-label',resetViewLabel);
    resetViewButton.innerHTML=icon('reset',16)+resetViewLabel;
    resetViewButton.addEventListener('click',()=>camera.reset());
    const resetViewActions=viewport.parentElement.querySelector('.graph-tools .actions');
    if (resetViewActions?.parentNode) resetViewActions.parentNode.insertBefore(resetViewButton,resetViewActions);
    else viewport.parentElement.querySelector('.graph-tools')?.append(resetViewButton);
    // The persistent node library only ever adds detached drafts through
    // the same command('add') path as the background search menu. A drop
    // on a rack or card stays detached too: the draft scope mechanism
    // decides only which rack owns the node, never a cable.
    const libraryPanel=canvasLibrary({viewport,board,zh,editable:canEdit,add(kind,event){
      const scope=scopeFor() || mix.edges.find(shown)?.id || mix.buses.find(b=>node(b.id))?.id;
      if (!scope) return;
      command('add',[scope],{draft:true,kind,point:event?boardPoint(board,event):undefined});
    }});
    // Choosing a send or bus on the background only decides where a draft
    // lives. Edits to a live path require a wire or an explicit channel action.
    function addMenu(e,scope,rows,args,only=false,reroute) {
      if (!canEdit()) return;
      const draft=!!args.draft;
      const loose=draft || args.branchFrom!==undefined || args.drop;
      const choices=draft?[...new Set([scope,...mix.edges.filter(shown).map(s=>s.id),
        ...mix.buses.filter(b=>node(b.id)).map(b=>b.id)].filter(Boolean))]:[];
      if (!scope && !choices.length) {
        if (only) return model.strips.open();
        return menu.open(e,title(scope),rows);
      }
      const heading=draft?tr('新节点 · 暂不接线','New node · unconnected'):title(scope);
      const scopes=choices.map(id=>[id,title(id)]);
      const point=loose?boardPoint(board,e):null;
      const addLabel=draft?tr('添加未连接节点','Add unconnected node'):
        args.after?tr('插入到全部下游之前','Insert before all outputs'):tr('在线上插入节点','Insert on path');
      menu.open(e,heading,rows,(kind,chosen)=>{
        const path=chosen || scope;
        if (!canEdit() || !path || !(bus(path)||shown(edge(path)))) return;
        command('add',[path],{...args,kind,point},reroute);
      },only,{scopes,addLabel,filter:kind=>kind!=='note' || draft});
    }
    const search=(e,scope,args={},reroute)=>addMenu(e,scope,[],args,true,reroute);
    function sibling(scope,destination) {
      const source=edge(scope)?.sourceNode;
      return source && bus(destination) && mix.edges.find(e=>e.sourceNode===source && e.destinationNode===destination);
    }
    function previewLinks(e,scope,args,grab) {
      const {from,replacement,targets}=args;
      const operation=grab?'reroute':'fan';
      if (!edits.change('preview-'+operation,[scope],args)) return error();
      const text=replacement===null?tr('断开全部下游','Disconnect all outputs'):from+' → '+replacement;
      const outputs=()=>affectedOutputs(mix,scope,targets);
      const affected=outputs(), labels=mix.buses.filter(bus=>affected.includes(bus.id)).map(tag);
      const ports=targets.map(({to,port})=>to+' '+(port?'B':'A'));
      const review=[
        tr('目标端口 · ','Target ports · ')+ports.join(tr('、',', ')),
        labels.length?tr('涉及的输出 · ','Affected outputs · ')+labels.join(tr('、',', ')):
          tr('尚未连接到输出','No connected outputs')
      ];
      const confirm=grab?tr('确认换源 · ','Confirm source change · '):tr('确认修改 ','Confirm changes to ');
      const commit=()=>{
        // Another send can start or stop tapping this rack while its own
        // wiring is unchanged. Never apply a different impact than reviewed.
        if (outputs().join()!==affected.join()) return error(tr(
          '受影响的输出已变化，请重新预览连线。','Affected outputs changed. Review the cables again.'));
        command(operation,[scope],args,grab);
      };
      menu.open(e,title(scope)+' · '+text,[
        ['confirm-'+operation,confirm+targets.length+tr(' 条连线',targets.length===1?' link':' links'),commit,'cable'],
        ['cancel',tr('取消','Cancel'),()=>{},'close']
      ],undefined,false,{review});
    }
    const cables=canvasCables({board,view,racks,edge,sibling,editable:canEdit,command,error,
      previewFan:(e,{scope,id:from},replacement,targets)=>{
        const source=editGraph(racks.get(scope)), {feed}=source;
        const feedId=feed && canvasId(racks.get(feed.scope)?.nodes.find(n=>n.id===feed.from));
        previewLinks(e,scope,{scope,source,feedId,from,replacement,targets});
      },
      previewReroute:(e,args,grab)=>previewLinks(e,args.scope,args,grab),
      search:(e,scope,args,reroute)=>search(e,scope,{...args,drop:true},reroute)});
    function previewPaste(e,scope) {
      const links=edits.upstream(scope);
      if (!links.length) return error(tr('当前路径与复制时不一致，或没有外部输入。','Source path changed or there are no external inputs.'));
      const point=boardPoint(board,e);
      const rows=links.map(l=>l.from+' → '+l.to+' '+(l.port?'B':'A'));
      menu.open(e,title(scope)+' · '+tr('保留上游','Keep inputs'),[
        ['paste-inputs',tr('接入并粘贴 · ','Connect & paste · ')+rows.join(', '),()=>command('paste-inputs',[scope],{point}),'cable'],
        ['cancel',tr('取消','Cancel'),()=>{},'close']
      ]);
    }
    function reveal(key,index) {
      const card=view.cards.get(key);
      if (!card || card.hidden) return false;
      if (Number.isInteger(index)) nav.select();
      if (Number.isInteger(index) && visual.get(key).collapse) {
        command('collapse',[key]);
        return mounted?.viewport!==viewport && mounted?.reveal(key,index);
      }
      frames.select(key);
      frames.fit([key]);
      const target=Number.isInteger(index) && card.querySelector('[data-fx-param="'+index+'"]');
      (target || card).focus({preventScroll:true});
      return true;
    }
    // Live snapshot for find-existing-nodes: one descriptor per rendered
    // card, from view.cards (existence + card.hidden) and its rack node
    // (kind, text). Titles use the card's displayed name (a renamed label
    // wins), the other language's catalog label and the patch-menu
    // aliases widen the search. The descriptor id is the card key, so a
    // `locate` action commits straight into reveal(key) below. Hidden
    // cards are flagged visible:false and the pure core excludes them;
    // nothing here edits, commands or records layout.
    function findSnapshot() {
      const out=[];
      for (const [key,card] of view.cards) {
        if (!card || typeof card!=='object') continue;
        const slash=key.lastIndexOf('/');
        if (slash<=0) continue;
        const scope=key.slice(0,slash), id=key.slice(slash+1);
        const found=racks.get(scope)?.nodes.find(n=>n.id===id);
        if (!found || typeof found.kind!=='string' || !found.kind || !Object.hasOwn(catalog,found.kind)) continue;
        const def=catalog[found.kind];
        const display=card.querySelector?.('.fx-title strong')?.textContent?.trim() || '';
        const custom=layout.labels?.get(key);
        out.push({
          id:key, kind:found.kind,
          title:display || (zh?def.label[0]:def.label[1]),
          label:custom || (found.text?String(found.text):(zh?def.label[1]:def.label[0])),
          aliases:[...(ALIASES[found.kind] ?? []), ...(found.label?[String(found.label)]:[]), ...(custom && custom!==display ? [custom] : [])],
          visible:!card.hidden,
          locked:found.locked===true || card.dataset?.locked==='true'
        });
      }
      return out;
    }
    // Navigation only: the dialog rebuilds the snapshot on open and at
    // commit, and a stale commit never reaches reveal. A hit reveals
    // with no index (select + fit + focus card) exactly as before.
    const findDialog=canvasFindDialog({viewport,zh,getSnapshot:findSnapshot,onLocate:key=>reveal(key)});
    // Anchored reroute drafts: session-only, one end on an existing output
    // port, free end unconnected. The standalone layer intercepts port
    // presses in capture phase only while armed (see the audit note in
    // canvas-anchored-draft.mjs); a commit still goes through the
    // validated command('link') path below, gated by a fresh snapshot.
    let anchoredButton;
    const anchoredDrafts=mountAnchoredDraftLayer(board,{zh,editable:canEdit,linkRenderMode:()=>linkRenderMode,
      onStateChange:()=>anchoredButton?.sync(),
      anchor:(scope,id)=>{ try { return view.anchor(scope,id,true,0); } catch { return null; } },
      getSnapshot:scope=>{ const graph=racks.get(scope); return graph ?
        {nodes:graph.nodes.map(n=>({id:n.id,kind:n.kind})),links:graph.links} : undefined; },
      onCommit:plan=>command('link',[plan.scope],{from:plan.from,to:plan.to,port:plan.port})});
    anchoredButton=anchoredDraftButton({viewport,zh,
      isArmed:()=>anchoredDrafts.armed(),onToggle:()=>anchoredDrafts.toggle()});
    // Global link-visibility cycle (ComfyUI f139c90 linkVisibilityMode).
    // In-flow toolbar button, before the non-shrinking .actions cluster
    // so it stays inside a narrow viewport. Cycling only advances the
    // view mode and redraws wires; it never commands, edits or focuses.
    // The hidden-count chip sits beside it, in the same flow, and is
    // present only while the global mode actually hides a wire. Both
    // controls cycle through the one `cycle` below; neither ever
    // touches audio, mutes, bypass states, routes or scenes.
    let linkVisibilityCleanup=null;
    {
      const workspace=viewport.closest?.('.graph-workspace');
      const toolsEl=workspace?.querySelector?.('.graph-tools');
      const doc=viewport.ownerDocument || document;
      if (toolsEl && doc?.createElement) {
        const lifetime=new AbortController();
        const button=doc.createElement('button');
        button.type='button';
        button.className='tool fx-link-visibility-button';
        button.dataset.linkVisibilityButton='';
        const chip=doc.createElement('button');
        chip.type='button';
        chip.className='tool fx-link-visibility-count';
        chip.dataset.linkVisibilityCount='';
        let previousFocus=null;
        let originalRedraw=null, wrappedRedraw=null;
        const sync=()=>{
          button.dataset.linkVisibility=linkVisibilityMode;
          const label=linkVisibilityLabel(linkVisibilityMode,zh);
          button.textContent=label;
          button.title=tr('点击切换连线显示：全部 / 隐藏隐藏节点 / 全部隐藏（仅外观）',
            'Click to cycle link visibility: all / hide hidden nodes / all hidden (view only)');
          button.setAttribute('aria-label',label+' · '+tr('点击切换连线显示','Click to cycle link visibility'));
        };
        // Recompute from live board state only: `.fx-arc` wire elements
        // for the descriptors and `.fx-card` datasets for endpoint
        // hiddenness. No cached snapshot is kept between redraws.
        const refreshChip=()=>{
          const endpointStates=new Map();
          for (const card of board.querySelectorAll?.('.fx-card') ?? []) {
            const key=card.dataset?.fxKey;
            if (key) endpointStates.set(key,{...card.dataset, hidden:card.hidden===true});
          }
          const wires=[];
          for (const arc of board.querySelectorAll?.('.fx-arc') ?? []) {
            const {scope,from,to,feed}=arc.dataset ?? {};
            if (!scope || !from || !to) continue;
            let wire={scope,from,to};
            if (feed) {
              const slash=feed.lastIndexOf('/');
              if (slash>0) wire={...wire,feed:{scope:feed.slice(0,slash),from:feed.slice(slash+1)}};
            }
            wires.push(wire);
          }
          const count=countHiddenWires(wires,linkVisibilityMode,endpointStates);
          if (!count) {
            if (chip.isConnected) {
              const hadFocus=doc.activeElement===chip;
              chip.remove();
              // Appearing/disappearing must not strand keyboard focus
              // on <body>; hand it to the neighbouring cycle control.
              if (hadFocus) button.focus({preventScroll:true});
            }
            return;
          }
          if (!chip.isConnected) {
            const parent=button.parentNode;
            if (parent) parent.insertBefore(chip,button.nextSibling);
            else toolsEl.append(chip);
          }
          chip.dataset.linkVisibility=linkVisibilityMode;
          chip.dataset.hiddenCount=String(count);
          const label=hiddenWiresLabel(count,zh);
          if (chip.textContent!==label) chip.textContent=label;
          chip.title=tr('点击切换连线显示：全部 / 隐藏隐藏节点 / 全部隐藏（仅外观）— 连线仅因视图隐藏，未移除、未静音',
            'Click to cycle link visibility: all / hide hidden nodes / all hidden (view only) — wires are hidden by view, not removed or muted');
          chip.setAttribute('aria-label',label+' · '+tr('点击切换连线显示','Click to cycle link visibility'));
        };
        // Single source of truth for cycling, shared by button and chip.
        // The redraw goes through the wrapped `view.wires.redraw`, which
        // refreshes the chip from live state after repainting the wires.
        const cycle=()=>{
          linkVisibilityMode=nextLinkVisibilityMode(linkVisibilityMode);
          persistLinkVisibility(linkVisibilityMode);
          sync();
          view.wires.redraw();
          // A pointer cycle must not steal focus from the card or viewport
          // that had it; keyboard activation keeps focus on the control
          // used (or, if the chip vanished, on the visibility button).
          if (previousFocus && previousFocus!==button && previousFocus!==chip &&
              previousFocus.isConnected && previousFocus!==doc.body)
            previousFocus.focus({preventScroll:true});
          previousFocus=null;
        };
        for (const control of [button,chip]) {
          control.addEventListener('pointerdown',()=>{ previousFocus=doc.activeElement; },{signal:lifetime.signal});
          control.addEventListener('click',cycle,{signal:lifetime.signal});
        }
        const actions=toolsEl.querySelector('.actions');
        if (actions && actions.parentNode===toolsEl) actions.parentNode.insertBefore(button,actions);
        else toolsEl.append(button);
        // Hook the existing redraw point only: every wires redraw
        // (mode cycle, bend, move, frame change) repaints visibility
        // and then refreshes the chip from the fresh DOM state.
        if (typeof view.wires?.redraw==='function') {
          originalRedraw=view.wires.redraw;
          wrappedRedraw=(...args)=>{ const result=originalRedraw(...args); refreshChip(); return result; };
          view.wires.redraw=wrappedRedraw;
        }
        sync();
        refreshChip();
        linkVisibilityCleanup=()=>{
          lifetime.abort();
          if (wrappedRedraw && view.wires?.redraw===wrappedRedraw) view.wires.redraw=originalRedraw;
          button.remove(); chip.remove();
        };
      }
    }
    // Global link-render cycle (ComfyUI f139c90 LinkRenderType). In-flow
    // toolbar button, before the non-shrinking .actions cluster so it
    // stays inside a narrow viewport, with the current mode in its
    // label. Cycling only advances the view mode and redraws wires; it
    // never commands, edits, changes selection/focus or touches audio,
    // mutes, bypass states, routes or scenes. No shortcut.
    let linkRenderCleanup=null;
    {
      const workspace=viewport.closest?.('.graph-workspace');
      const toolsEl=workspace?.querySelector?.('.graph-tools');
      const doc=viewport.ownerDocument || document;
      if (toolsEl && doc?.createElement) {
        const lifetime=new AbortController();
        const button=doc.createElement('button');
        button.type='button';
        button.className='tool fx-link-render-mode-button';
        button.dataset.linkRenderModeButton='';
        let previousFocus=null;
        const sync=()=>{
          button.dataset.linkRenderMode=linkRenderMode;
          const label=linkRenderLabel(linkRenderMode,zh);
          button.textContent=label;
          button.title=tr('点击切换连线绘制：曲线 / 直线 / 直角（仅外观）','Click to cycle link rendering: spline / straight / linear (view only)');
          button.setAttribute('aria-label',label+' · '+tr('点击切换连线绘制','Click to cycle link rendering'));
        };
        const cycle=()=>{
          linkRenderMode=nextLinkRenderMode(linkRenderMode);
          persistLinkRenderMode(linkRenderMode);
          sync();
          view.wires.redraw();
          // The anchored-draft overlay paints its own preview through
          // wirePath; repaint it in the new mode now, without waiting
          // for pointer movement. render() is view-only: it touches
          // neither the draft store, the anchor, nor focus.
          anchoredDrafts.render();
          // A pointer cycle must not steal focus from the card or
          // viewport that had it; keyboard activation keeps focus on
          // the control used.
          if (previousFocus && previousFocus!==button && previousFocus.isConnected && previousFocus!==doc.body)
            previousFocus.focus({preventScroll:true});
          previousFocus=null;
        };
        button.addEventListener('pointerdown',()=>{ previousFocus=doc.activeElement; },{signal:lifetime.signal});
        button.addEventListener('click',cycle,{signal:lifetime.signal});
        const actions=toolsEl.querySelector('.actions');
        if (actions && actions.parentNode===toolsEl) actions.parentNode.insertBefore(button,actions);
        else toolsEl.append(button);
        sync();
        linkRenderCleanup=()=>{ lifetime.abort(); button.remove(); };
      }
    }
    function library(scope,draft=false) {
      nav.select();
      if (!scope && !draft) return model.strips.open();
      if (draft) return search(center(),scope,{draft:true});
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
    function follow(scope,id) {
      if (view.cards.has(scope+'/'+id)) return reveal(scope+'/'+id);
      const route=edge(scope);
      const target=id==='src'?route?.sourceNode:(route?.destinationNode || scope);
      const el=target?board.querySelector('[data-node="'+target+'"]'):board.querySelector('.fx-sum[data-scope="'+scope+'"]');
      if (!el) return;
      el.scrollIntoView({block:'center',inline:'center'});
      (el.querySelector('button.node-id') || el).focus({preventScroll:true});
    }
    function context(e) {
      if (hand) return e.preventDefault();
      if (!canEdit() || cables.busy() || e.target.closest('textarea,input,.fx-frame')) return;
      lastClick=arcClick=null;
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
      const feed=arc?.dataset.from==='src' && racks.get(scope)?.feed;
      const wire=arc && {to:arc.dataset.to,port:Number(arc.dataset.port)};
      const knot=e.target.closest('.fx-knot');
      const port=e.target.closest('.fx-port')?.dataset.port;
      const incoming=port && port!=='out' && racks.get(scope)?.links.find(l=>l.to===fx?.id && l.port===(port==='b'?1:0));
      if (knot && e.altKey) {
        e.preventDefault();
        return view.wires.bend(arc,e,Number(knot.dataset.index));
      }
      const args=wire || (port==='out'?{branchFrom:fx.id}:port?{to:fx.id,port:port==='b'?1:0}:
        effect?{after:fx.id}:!id || fx?{draft:true}:{});
      const count=ids.length>1?' · '+ids.length:'';
      const run=cmd=>()=>command(cmd,ids);
      const rows=[
        incoming && ['unlink',tr('断开此输入','Disconnect input'),()=>command('unlink',[scope],incoming),'cable'],
        arc && ['upstream',tr('定位上游','Go to upstream'),()=>follow(feed?.scope || scope,feed?.from || arc.dataset.from),'undo'],
        arc && ['downstream',tr('定位下游','Go to downstream'),()=>follow(scope,arc.dataset.to),'next'],
        arc && [knot?'remove-knot':'bend',knot?tr('删除转接点','Remove reroute'):tr('新增转接点 · Alt+单击','Add reroute · Alt+click'),
          ()=>view.wires.bend(arc,e,knot?Number(knot.dataset.index):undefined),'cable'],
        effect && ['edit',tr('节点参数','Node settings'),()=>reveal(key,0),'settings'],
        effect && ['bypass',(fx.bypass?tr('启用','Enable'):tr('旁路','Bypass'))+count,run(fx.bypass?'enable':'bypass'),'pulse'],
        effect && ['mute',(fx.muted?tr('恢复信号','Unmute'):tr('静音节点','Mute'))+count,run(fx.muted?'unmute':'mute'),'input'],
        effect && fx.kind!=='mix' && ['parallel',tr('并联干湿分支','Parallel dry / wet'),()=>command('parallel',[key]),'layers'],
        !!ids.length && ['group',tr('为所选节点分组 · Ctrl+G','Group selection · Ctrl+G'),()=>frames.group(),'layers'],
        fx && ['pin',(visual.all(ids,'pin')?tr('取消固定 · P','Unpin · P'):tr('固定位置 · P','Pin · P'))+count,run('pin'),'pin'],
        fx && ['collapse',(visual.all(ids,'collapse')?tr('展开 · Alt+C','Expand · Alt+C'):tr('折叠 · Alt+C','Collapse · Alt+C'))+count,run('collapse'),'layers'],
        effect && ['lines',(visual.all(ids,'lines')?tr('显示连线 · L','Show links · L'):tr('隐藏连线 · L','Hide links · L'))+count,run('lines'),'cable'],
        (fx || item) && ['rename',tr('重命名节点 · F2','Rename node · F2'),()=>frames.renameCard(key || '@'+item.id),'settings'],
        (fx || item) && ['style',tr('节点外观…','Node style…')+(fx?count:''),()=>frames.editStyle(fx || frames.allSelected().includes('@'+item.id)?frames.allSelected():['@'+item.id]),'settings'],
        (fx || item) && ['size-reset',tr('还原节点大小','Reset node size')+count,()=>frames.arrange('reset',fx?frames.allSelected():['@'+item.id]),'fit'],
        fx && ['template',tr('所选存为模板…','Save selection as template…')+count,()=>templates({selection:ids}),'save'],
        (!id || item || cable || arc) && ['templates',tr('分组模板…','Group templates…'),()=>templates({at:e,scope}),'layers'],
        fx && ['copy',tr('复制 · Ctrl+C','Copy · Ctrl+C')+count,run('copy'),'layers'],
        scope && edits.canPaste() && ['paste',tr('粘贴 · Ctrl+V','Paste · Ctrl+V'),()=>command('paste',[scope],{point:boardPoint(board,e)}),'plus'],
        scope && edits.upstream(scope).length>0 && ['preview-inputs',tr('预览带输入粘贴','Preview paste with inputs'),()=>previewPaste(e,scope),'layers'],
        item && ['settings',tr('通道设置','Channel settings'),()=>inspect(item.id),'settings'],
        item?.kind==='input' && ['send-preview',t('sendPreview'),()=>{
          if (available()) action('send-preview',item.id);
        },'pulse'],
        item && ['device',tr('选择音频设备','Select device'),()=>action('pick-device',item.id),'cable'],
        platform.player && !mix.probe && item?.target===platform.player.id &&
          ['media',tr('媒体播放器','Media player'),()=>action('media-player'),'music'],
        id && ['mixer',tr('在调音台中查看','Show in mixer'),()=>model.strips.showMixer(id),'mixer'],
        effect && model.inUse && fx.values.length>0 && ['panel',tr('添加到副屏','Add to panel'),()=>command('panel',[key]),'deck'],
        item && ['hide',tr('隐藏此通道','Hide channel'),()=>model.strips.hide(item.id),'layers'],
        !id && !model.inUse && ['devices',tr('输入与输出设置','Inputs and outputs'),()=>action('devices'),'cable'],
        !id && ['new-frame',tr('添加分组','Add group'),()=>frames.addFrame(boardPoint(board,e)),'layers'],
        !id && ['layout',tr('布局与可见通道','Layout and visibility'),()=>model.strips.open(),'layers'],
        !id && ['arrange',t('arrange'),()=>document.querySelector('.graph-tools [data-action=arrange]').click(),'arrange'],
        !id && ['fit',t('fit'),()=>document.querySelector('.graph-tools [data-action=fit]').click(),'fit'],
        ...(id?outputMenu(scope):[]),
        id && scope && !fx && ['presets',tr('替换为预设…','Replace with preset…'),()=>menu.open(e,title(scope),
          presets.map(p=>[p.id,tr(...p.label),()=>command('preset',[scope],{id:p.id}),'pulse'])),'layers'],
        id && racks.has(scope) && !fx && ['chain',racks.get(scope).bypass?tr('启用整条链','Enable chain'):tr('旁路整条链','Bypass chain'),()=>command('chain',[scope]),'pulse'],
        feed && ['direct',tr('换回输入直连','Replace with direct input'),()=>command('direct',[scope]),'cable'],
        arc && ['unlink',tr('断开此连接','Remove link'),()=>command('unlink',[scope],wire),'cable'],
        (cable || arc && edge(scope)?.enabled) && ['disconnect',tr('断开发送','Disconnect send'),()=>{
          const route=edge(scope);
          if (canEdit() && route?.enabled) model.patch(route.sourceNode,route.destinationNode,{canvas:true});
        },'cable'],
        fx && ['delete',tr('删除所选 · Delete','Delete selection · Delete')+count,run('delete'),'close']
      ];
      addMenu(e,scope,rows,args);
    }
    viewport.oncontextmenu=context;
    viewport.ondblclick=e=>{
      if (!canEdit() || e.target.closest('.node,.fx-card,.wire,.fx-frame,.fx-sum,button,input,textarea')) return;
      search(e,scopeFor(),{draft:true});
    };
    board.addEventListener('click',e=>{
      const prev=arcClick;
      arcClick=null;
      const arc=e.target.closest('.fx-arc');
      if (!arc || !canEdit() || e.shiftKey || e.target.closest('.fx-reroute')) return;
      const {scope,to,port}=arc.dataset;
      if (e.altKey) return view.wires.bend(arc,e);
      // ComfyUI f139c90d uses a 300 ms window and three times its 6 px
      // click drift. Distant points on a long wire are separate clicks.
      const gap=prev && e.timeStamp-prev.time;
      if (prev?.mix===mix && prev.scope===scope && prev.to===to && prev.port===port &&
          prev.button===e.button && gap>0 && gap<300 && Math.hypot(e.clientX-prev.x,e.clientY-prev.y)<=18) {
        search(e,scope,{to,port:Number(port)});
        return;
      }
      arcClick={scope,to,port,mix,button:e.button,time:e.timeStamp,x:e.clientX,y:e.clientY};
      frames.select([arc]);
      viewport.focus({preventScroll:true});
    });
    const inputDrop=(e,source)=>{
      const scope=scopeFor(source);
      const hit=document.elementFromPoint(e.clientX,e.clientY);
      if (!scope || !hit || !board.contains(hit) || hit.closest('.node,.fx-frame,.fx-sum,.wire')) return;
      const body=hit.closest('.fx-card');
      const target=hit.closest('.fx-port') || (body && [...body.querySelectorAll('.fx-port:not([data-port=out])')].find(el=>{
        const id=body.dataset.scope;
        return !racks.get(id)?.links.some(l=>l.to===body.dataset.fxKey.split('/')[1] && l.port===(el.dataset.port==='b'?1:0));
      }));
      if (!target) {
        if (!hit.closest('.fx-card')) search(e,scope,{branchFrom:'src'});
        return;
      }
      const card=target.closest('.fx-card'), id=card.dataset.scope;
      if (target.dataset.port==='out') return error(tr(
        '未应用：不能把输入接到输出端口。请改拖到目标节点的输入端（A 或 B）；若要从输出端分支，请从该输出端拖出。',
        'Not applied: an input cannot connect to an output port. Drop it on a target input (A or B); to branch from an output, drag from that output.'));
      const route=edge(id);
      if (!route) {
        if (!bus(id)) return error();
        const inputLabel=tag(node(source)), busLabel=tag(node(id));
        return error(tr(
          `未应用：这是作用于整个 ${busLabel} 总线的总线级效果。若要只给 ${inputLabel} 加前端增益，请先在调音台建立 ${inputLabel} → ${busLabel} 送出，再在该送出中添加增益；若要调整整个总线，请调整 ${busLabel} 总线电平。`,
          `Not applied: this is a bus-wide effect on all of ${busLabel}. To add front-end gain only to ${inputLabel}, first create the ${inputLabel} → ${busLabel} send in the mixer, then add the gain in that send; to adjust the whole bus, change the ${busLabel} bus level.`));
      }
      if (route.sourceNode!==source) {
        const inputLabel=tag(node(source)), ownerLabel=tag(node(route.sourceNode)), busLabel=tag(node(route.destinationNode));
        return error(tr(
          `未应用：这个节点属于 ${ownerLabel} → ${busLabel} 的送出，不属于 ${inputLabel}。请先在调音台建立 ${inputLabel} → ${busLabel} 送出，再在该送出中添加增益；或切换到 ${ownerLabel} 的送出图。`,
          `Not applied: this node belongs to the ${ownerLabel} → ${busLabel} send, not ${inputLabel}. First create the ${inputLabel} → ${busLabel} send in the mixer and add gain in that send, or open ${ownerLabel}'s send graph.`));
      }
      command('link',[id],{from:'src',to:card.dataset.fxKey.split('/')[1],port:target.dataset.port==='b'?1:0});
    };
    viewport.addEventListener('keydown',e=>{
      if (e.defaultPrevented || e.isComposing || e.keyCode===229 || e.target.closest('input,textarea,select,button,[contenteditable],[role=slider],.fx-xy')) return;
      const mod=e.ctrlKey || e.metaKey, k=e.key.toLowerCase();
      if (view.wires.busy() && k==='escape') { e.preventDefault(); view.wires.cancel(); return; }
      if (!available() || cables.busy() || frames.busy() || view.wires.busy()) return;
      if (hand && !((!e.altKey && ['.','f','0'].includes(k)) || (e.altKey && ['=','-'].includes(k)))) return;
      const ids=frames.selected();
      const path=ids[0]?.split('/')[0] || scopeFor();
      if (mod) {
        if (e.shiftKey && !e.altKey && k==='v') {
          e.preventDefault();
          if (!e.repeat) previewPaste(cursor || center(),path);
        }
        return;
      }
      if (e.shiftKey) return;
      if (e.altKey && ['=','-'].includes(k)) {
        e.preventDefault();
        return zoom(k==='='?1.15:1/1.15);
      }
      const op=e.altKey?(k==='c'?'collapse':null):({p:'pin',l:'lines'})[k];
      if (op && ids.length) {
        e.preventDefault();
        if (!e.repeat) command(op,ids);
        return;
      }
      if (e.altKey) return;
      if (['.','f','0'].includes(k)) {
        e.preventDefault();
        // A click on #zoom now opens the percent editor, and committing
        // remounts the view (dropping multi-card selection). The '0' key
        // is the direct reset, so set the camera scale in place, as
        // zoomAt(1) used to do.
        if (k==='0') camera.zoom(1);
        else if (!e.repeat) frames.fitSelection();
      }
      if (k==='tab' && e.target===viewport) {
        e.preventDefault();
        search(cursor || center(),path,{draft:true});
      }
    });
    viewport.parentElement.querySelector('[data-action=arrange]')?.addEventListener('click',()=>frames.reset());
    mounted={viewport,frames,layout,wires:view.wires,reveal,busy:()=>busy()||cables.busy()||frames.busy()||view.wires.busy(),scope:()=>scopeFor(),open:library};
    function directDrop(source,destination) {
      const send=mix.edges.find(e=>e.sourceNode===source && e.destinationNode===destination);
      const graph=racks.get(send?.id);
      if (!graph || (!graph.feed && graph.links.some(l=>l.to==='out'))) return false;
      command('direct',[send.id]);
      return true;
    }
    return {origin,activate,inputDrop,directDrop,camera,channelSize:frames.channelSize,sizing:frames.sizing,busy:mounted.busy,navigation,channelSnap:frames.channelSnap,clearGuides:frames.clearGuides,align:view.align,minWidth:view.minWidth,minHeight:view.minHeight,
      beginChannelMove(id) {
        const end=beginVisual(layout,[model.positions],['@'+id]);
        return ()=>end(model.recordLayout);
      },
      channelMoved(id) {
        view.channelMoved(id);
        updateMap();
      },
      place(...args) {
        const result=view.place(...args);
        frames.refresh();
        updateMap();
        return result;
      },
      dispose() {
        if (mounted?.viewport===viewport) mounted=null;
        resetViewButton.remove();
        menu.close();
        nav.dispose();
        camera.dispose();
        dialog.close();
        view.wires.dispose();
        cables.dispose();
        libraryPanel.dispose();
        findDialog.dispose();
        anchoredDrafts.dispose();
        anchoredButton.dispose();
        linkVisibilityCleanup?.();
        linkRenderCleanup?.();
        frames.dispose();
        cancelAnimationFrame(updateFrame);
        map.dispose();
      }
    };
  }
  return {mount,open,locate};
}
