// SPDX-License-Identifier: AGPL-3.0-only
import { esc, tag } from '../console/ui.mjs';
import { catalog } from '../../packages/routes/workflow.mjs';
import { patchMenu } from './patch-menu.mjs';

// Follow actual wires back from the output. An unpatched processor is an
// editable draft, never a connected insert. The editor owns the full topology.
export function rackOutline(graph) {
  const entries=[], seen=new Set(), incoming=new Map();
  for (const link of graph.links) {
    if (!incoming.has(link.to)) incoming.set(link.to,[]);
    incoming.get(link.to)[link.port]=link.from;
  }
  const indexed=new Map(graph.nodes.map(n=>[n.id,n]));
  function visit(id) {
    if (seen.has(id)) return;
    seen.add(id);
    incoming.get(id)?.forEach(visit);
    const node=indexed.get(id);
    if (catalog[node.kind]) entries.push(node);
  }
  visit('out');
  const notes=graph.nodes.filter(n=>n.kind==='note');
  return {entries,notes,parallel:entries.some(n=>n.kind==='mix'),
    spare:graph.nodes.filter(n=>catalog[n.kind] && n.kind!=='note' && !seen.has(n.id)).length};
}

export function graphTools({model,editor,action,drawer}) {
  let lastClick;
  return ({viewport,state,choose,session,busy})=>{
    const {mix,lang,t}=model; // Capture the mounted revision.
    const zh=lang==='zh', tr=(cn,en)=>zh?cn:en;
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
      edge(id)?tag(node(edge(id).sourceNode))+' → '+tag(node(edge(id).destinationNode)):
      tr('节点图','Routing graph');
    const canEdit=()=>!busy() && !model.live && model.mix===mix && viewport.isConnected;
    const inspect=id=>{
      choose(id);
      drawer(true);
      const aside=document.querySelector('#channel-drawer');
      aside.scrollTop=0;
      aside.querySelector('button:not([hidden]):not([disabled])')?.focus({preventScroll:true});
    };
    // Clicking a channel replaces its DOM element. Match the second click
    // by stable id instead of relying on dblclick surviving that replacement.
    function activate(event,id) {
      if (event.detail===0) { lastClick=null; return false; }
      const prev=lastClick;
      lastClick={id,mix,x:event.clientX,y:event.clientY,time:event.timeStamp};
      if (prev?.id!==id || prev.mix!==mix || event.timeStamp-prev.time>430 ||
          Math.hypot(event.clientX-prev.x,event.clientY-prev.y)>5) return false;
      lastClick=null;
      if (edge(id)) editor.open(id);
      else inspect(id);
      return true;
    }
    function context(event) {
      if (!canEdit()) return;
      lastClick=null;
      const fx=event.target.closest('[data-fx-scope]')?.dataset;
      const rack=event.target.closest('[data-rack-scope]')?.dataset.rackScope;
      const item=node(event.target.closest('[data-node]')?.dataset.node);
      const cable=event.target.closest('[data-path]')?.dataset.path;
      const id=rack || cable || item?.id;
      const scope=scopeFor(id);
      const open=intent=>{ if (canEdit() && scope) editor.open(scope,intent); };
      const commands=[
        fx?.fxNode && ['edit',tr('节点参数','Node settings'),()=>open({node:fx.fxNode}),'settings'],
        item && !fx && ['settings',tr('通道设置','Channel settings'),()=>inspect(item.id),'settings'],
        item && !fx && ['device',tr('选择音频设备','Select device'),()=>action('pick-device',item.id),'cable'],
        item?.target==='m:player' && ['media',tr('媒体播放器','Media player'),()=>action('media-player'),'music'],
        scope && ['workflow',tr('编辑效果图','Edit FX graph'),()=>open(),'graph'],
        id && model.strips && ['mixer',tr('在调音台中查看','Show in mixer'),()=>model.strips.showMixer(id),'mixer'],
        item && !fx && model.strips && ['hide',tr('隐藏此通道','Hide channel'),()=>model.strips.hide(item.id),'layers'],
        !id && !model.inUse && ['devices',tr('输入与输出设置','Inputs and outputs'),()=>action('devices'),'cable'],
        !id && model.strips && ['layout',tr('布局与可见通道','Layout and visibility'),()=>model.strips.open(),'layers'],
        !id && ['arrange',t('arrange'),()=>document.querySelector('.graph-tools [data-action=arrange]').click(),'arrange'],
        !id && ['fit',t('fit'),()=>document.querySelector('.graph-tools [data-action=fit]').click(),'fit'],
        cable && !fx && ['disconnect',tr('断开发送','Disconnect send'),()=>{
          const route=edge(cable);
          if (canEdit() && route?.enabled) model.patch(route.sourceNode,route.destinationNode);
        },'cable']
      ];
      menu.open(event,title(scope),commands,scope ? kind=>open({kind,node:fx?.fxNode}) : null);
    }
    viewport.oncontextmenu=context;
    viewport.ondblclick=event=>{
      if (!event.target.closest('.node,.wire,.route-inserts section')) context(event);
    };
    viewport.addEventListener('keydown',event=>{
      if (event.key==='Enter' && event.target===viewport) context(event);
    });
    const racks=new Map();
    for (const [id,graph] of Object.entries(mix.racks || {})) {
      if (bus(id) || shown(edge(id))) racks.set(id,{...rackOutline(graph),graph});
    }
    const layer=document.createElement('div');
    layer.className='route-inserts';
    viewport.querySelector('.nodes').after(layer);
    layer.onclick=e=>{
      const entry=e.target.closest('[data-fx-scope]')?.dataset;
      const scope=e.target.closest('[data-rack-scope]')?.dataset.rackScope;
      if (scope && canEdit()) editor.open(scope,{node:entry?.fxNode});
    };
    function chip(scope,label,value,node='',off=false,tone='',info=value) {
      return '<button type="button" data-fx-scope="'+esc(scope)+'" data-fx-node="'+esc(node)+'"'+
        ' data-tone="'+tone+'"'+(off?' class="is-dry"':'')+' title="'+esc(title(scope)+' · '+label+' · '+info)+'"><b>'+
        esc(label)+'</b><small>'+esc(value)+'</small></button>';
    }
    function content(scope,outline) {
      const {graph,entries,notes,spare,parallel}=outline;
      const dry=tr('旁路','Bypass');
      const items=entries.map(n=>{
        const spec=catalog[n.kind];
        const params=n.values.map((v,i)=>v+(spec.params[i]?.unit||''));
        const value=n.kind==='voiceColor' ? n.values.join(', ') : params[0] || tr('启用','On');
        const off=graph.bypass || n.bypass;
        return chip(scope,tr(...spec.label),off?dry:value,n.id,off,spec.group,
          (off?dry+' · ':'')+params.join(' / '));
      });
      if (notes.length) items.push(chip(scope,tr('参数说明','Notes'),String(notes.length),notes[0].id));
      if (spare) items.push(chip(scope,tr('未接线','Unpatched'),String(spare)));
      if (!items.length) items.push(chip(scope,'FX',graph.bypass?dry:tr('编辑','Edit')));
      const mode=parallel?tr(' · 含并联',' · Parallel'):'';
      if (items.length>9) items.splice(8,items.length-8,chip(scope,'+ '+(items.length-8),tr('查看全部','Show all')));
      outline.height=22+Math.ceil(items.length/3)*46;
      return '<div class="insert-head">'+esc(title(scope)+mode)+'</div><div class="insert-items">'+items.join('')+'</div>';
    }
    // A compact rack sits on its own cable. Reserve one lane for each rack
    // before computing fit. A bus rack belongs to the sum, not to each send.
    let room=0;
    for (const [scope,outline] of racks) {
      const card=outline.card=document.createElement('section');
      card.dataset.rackScope=scope;
      if (bus(scope)) {
        card.className='insert-bus';
        card.innerHTML=chip(scope,'FX · '+outline.entries.length,outline.graph.bypass?tr('旁路','Bypass'):tr('总线','Bus'),'',outline.graph.bypass);
      } else {
        card.className='insert-send';
        card.innerHTML=content(scope,outline);
        if (edge(scope).enabled) room+=outline.height+14;
      }
      layer.append(card);
    }
    // Sort first, then clamp each centre while reserving space for the rest.
    // This keeps crossing cables editable without a timer or a collision loop.
    function place(paths,locations,width,height,w,h) {
      const visible=new Set(paths.map(p=>p.id));
      const lanes=[];
      for (const [scope,{card,height:size}] of racks) {
        if (bus(scope)) {
          const loc=locations[scope];
          card.style.transform='translate('+Math.round(loc.x+width-92)+'px,'+Math.round(loc.y-10)+'px)';
        } else {
          card.hidden=!visible.has(scope);
          if (card.hidden) continue;
          const path=edge(scope);
          const mid=(locations[path.sourceNode].y+locations[path.destinationNode].y+height)/2;
          lanes.push({scope,card,mid,size});
        }
      }
      const points=new Map();
      const span=Math.min(410,w-2*width-2*Math.min(88,.07*w)-54);
      let top=7, reserved=lanes.reduce((sum,lane)=>sum+lane.size+14,0);
      lanes.sort((a,b)=>a.mid-b.mid).forEach(({scope,card,mid,size})=>{
        const y=Math.round(Math.min(Math.max(top+size/2,mid),h-reserved+7+size/2));
        top=y+size/2+14;
        reserved-=size+14;
        card.style.width=span+'px';
        card.style.transform='translate('+Math.round((w-span)/2)+'px,'+(y-size/2)+'px)';
        card.classList.toggle('current',state.edge===scope);
        points.set(scope,{y,left:Math.round((w-span)/2),right:Math.round((w+span)/2)});
      });
      return points;
    }
    return {activate,dispose:menu.close,minWidth:room?1120:0,minHeight:room,place};
  };
}
