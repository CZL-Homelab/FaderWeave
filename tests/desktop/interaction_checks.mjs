// SPDX-License-Identifier: AGPL-3.0-only
import assert from 'node:assert/strict';

async function prepare(page) {
  const get=s=>page.locator(s), view=get('.viewport'),key=k=>page.keyboard.press(k),action=k=>get('[data-action="'+k+'"]').first().click();
  const app=async kind=>{await get('.graph-route [data-action=workflow]').click();await choice(kind);};
  const choice=k=>get('.patch-menu [data-patch="'+k+'"]').click();
  const src=get('.node.src').first(),sink=get('.node.sink').first();
  const fx=get('.fx-card').first(),title=el=>el.locator('.fx-title strong,.node-id strong').first();
  const rect=el=>el.evaluate(n=>[n.offsetWidth,n.offsetHeight,n.style.transform,n.offsetLeft,n.offsetTop]);
  const center=async(el,fx=.5,fy=.5)=>{const b=await el.boundingBox();return [b.x+b.width*fx,b.y+b.height*fy]};
  const drag=async([x,y],[a,b],cancel=false)=>{
    await page.mouse.move(x,y);
    await page.mouse.down();
    await page.mouse.move(a,b,{steps:6});
    if (cancel) await key('Escape');
    await page.mouse.up();
  };
  const changeSize=async(el,dir,dx,dy,cancel=false)=>{
    await el.hover();const grip=el.locator('[data-resize="'+dir+'"]');
    const pos=await center(grip,dir.includes('W')?.23:.77,dir.includes('N')?.23:.77);
    assert.equal(await page.evaluate(([x,y])=>document.elementFromPoint(x,y)?.dataset.resize,pos),dir);
    await drag(pos,[pos[0]+dx,pos[1]+dy],cancel);
  };
  const edges=()=>get('.fx-arc').evaluateAll(rows=>rows.map(r=>[r.dataset.scope,r.dataset.from,r.dataset.to,r.dataset.port].join('/')).sort());
  const mods=async(mod,fn)=>{await page.keyboard.down(mod);try{await fn()}finally{await page.keyboard.up(mod)}};
  const right=el=>el.click({button:'right'});
  await action('graph');
  if(await get('#graph-link').getAttribute('aria-pressed')==='false')await get('#graph-link').click();
  await app('gain');
  await app('gate');
  await action('fit');

  const at=async (line,t=.5)=>line.evaluate((line,t)=>{
    const p=line.getPointAtLength(line.getTotalLength()*t).matrixTransform(line.getScreenCTM());return [p.x,p.y];
  },t);
  return {get,view,key,action,app,choice,src,sink,fx,title,rect,center,drag,changeSize,edges,mods,right,at};
}

async function channels(page) {
  const {get,view,key,action,choice,src,sink,fx,title,rect,center,drag,changeSize,edges,right,at}=await prepare(page);
  const initial=await rect(src),last=await rect(sink);
  const start=await center(title(src));
  await drag(start,[start[0]+13,start[1]+24]);
  assert.notDeepEqual(await rect(src),initial);
  await view.focus();
  await key('Control+z');
  assert.deepEqual(await rect(src),initial);
  await key('Escape');
  const paths=await edges();
  await changeSize(src,'SE',19,31,true);
  assert.deepEqual(await rect(src),initial);
  await changeSize(src,'SE',19,31);
  const large=await rect(src);
  assert.ok(large[0]>initial[0]&&large[1]>initial[1]);
  await key('Control+z');
  assert.deepEqual(await rect(src),initial);
  await key('Control+y');
  assert.deepEqual(await rect(src),large);
  await changeSize(sink,'NW',-14,-19);
  const largeSink=await rect(sink);
  assert.ok(largeSink[0]>last[0] && largeSink[1]>last[1]);
  await action('fit');
  assert.deepEqual(await rect(src),large);
  assert.deepEqual(await rect(sink),largeSink);
  await key('Control+z');
  assert.deepEqual(await rect(sink),last);
  await key('Control+y');
  assert.deepEqual(await rect(sink),largeSink);
  await right(title(src));
  await choice('rename');
  await page.keyboard.insertText('人声 🎤');
  await key('Enter');
  assert.equal(await title(src).innerText(),'人声');
  await key('Control+z');
  assert.notEqual(await title(src).innerText(),'人声');
  await key('Control+y');
  assert.equal(await title(src).innerText(),'人声');
  await title(fx).click();
  await key('F2');
  await page.keyboard.insertText('主音量');
  await key('Enter');
  assert.equal(await title(fx).innerText(),'主音量');
  assert.deepEqual(await edges(),paths);
  await src.locator('.node-id').focus();
  await key('F2');
  await page.keyboard.insertText('cancel');
  await key('Escape');
  assert.equal(await title(src).innerText(),'人声');
  await right(title(fx));
  await choice('style');
  const shape=()=>fx.getAttribute('data-shape'), oldShape=await shape();
  await get('.canvas-shapes [data-shape=card]').click();
  await get('.canvas-hex [type=text]').fill('#ad7244');
  await get('.canvas-dialog [data-apply]').click();
  assert.equal(await shape(),'card');
  await view.focus();
  await key('Control+z');
  assert.equal(await shape(),oldShape);
  await key('Control+y');
  assert.equal(await shape(),'card');
  for (const [channel,selector,end] of [[src,'[data-from=src]',0],[sink,'[data-to=out]',1]]) {
    const port=await center(channel,end?0:1);
    const p=await at(get('.fx-arc'+selector+' .line').first(),end);
    assert.ok(Math.hypot(port[0]-p[0],port[1]-p[1])<1.5,JSON.stringify([port,p]));
  }
}

async function relink(page) {
  const {get,view,key,action,choice,fx,title,center,drag,edges,mods}=await prepare(page);
  const gate=get('.fx-card[data-kind=gate]');
  const orig=await edges();
  const output=fx.locator('[data-port=out]');
  const input=gate.locator('[data-port=in]');
  await mods('Alt',()=>input.click());
  assert.equal((await edges()).length,2);
  await drag(await center(output),await center(title(gate)));
  assert.deepEqual(await edges(),orig);
  const blank=await center(get('.board'),.44,.81);
  await drag(await center(input),blank);
  assert.deepEqual(await edges(),orig);
  await page.mouse.move(...blank);
  await view.focus();
  await key("Tab");
  await get('.patch-menu input').fill('双路混音');
  await choice('mix');
  await action('fit');
  const dst=get('.fx-card[data-kind=mix]');
  const pair=await dst.getAttribute('data-fx-key');
  const id=pair.split('/')[1];
  const scope=pair.split('/')[0];
  const link=(from,to,port=0)=>[scope,from,to,port].join('/');
  async function dragInput(cancel) {await drag(await center(input),await center(title(dst)),cancel)}
  await dragInput(true);
  assert.deepEqual(await edges(),orig);
  await dragInput(false);
  assert.deepEqual(await edges(),[link('src','n1'),link('n1',id),link('n2','out')].sort());
  await drag(await center(gate.locator('[data-port=out]')),await center(title(dst)));
  assert.ok((await edges()).includes(link('n2',id,1)));
  const full=await edges();
  await drag(await center(output),await center(title(dst)));
  assert.deepEqual(await edges(),full);
  await drag(await center(dst.locator('[data-port=out]')),await center(title(gate)));
  assert.deepEqual(await edges(),full);
  await view.focus();
  await key('Control+z');
  await key('Control+z');
  assert.deepEqual(await edges(),orig);
}

async function transfer(page) {
  const {get,view,key,action,app,choice,fx,title,rect,center,changeSize,edges,right}=await prepare(page);
  await title(fx).click();
  await key('F2');
  await page.keyboard.insertText('跨发送副本');
  await key('Enter');
  await changeSize(fx,'SE',13,22);
  const basic=await rect(fx);
  await get('#graph-source').selectOption({index:1});
  await get('#graph-bus').selectOption({index:1});
  if(await get('#graph-link').getAttribute('aria-pressed')==='false')await get('#graph-link').click();
  await app('compressor');
  await action('fit');
  const paths=await edges();
  assert.equal(paths.length,5);
  await view.focus();
  await key('Control+a');
  await key('Control+c');
  await key('Escape');
  const destination=await get('.node.sink').last().getAttribute('data-node');
  const body=await center(get('.board'),.46,.78);
  await page.mouse.move(...body);
  await right(title(get('.node.sink').last()));
  await choice('paste');
  const copies=get('.fx-card[data-scope="'+destination+'"]');
  assert.equal(await copies.count(),3);
  const clone=copies.filter({hasText:'跨发送副本'});
  assert.equal(await clone.count(),1);
  assert.deepEqual((await rect(clone)).slice(0,2),basic.slice(0,2));
  assert.deepEqual((await edges()).filter(x=>!x.startsWith(destination+'/')),paths);
  assert.equal((await edges()).filter(x=>x.startsWith(destination+'/')&&!x.includes('/src/')).length,1);
  await key('Control+z');
  assert.equal(await copies.count(),0);
  assert.deepEqual(await edges(),paths);
  await key('Control+y');
  assert.equal(await clone.count(),1);
  assert.deepEqual((await rect(clone)).slice(0,2),basic.slice(0,2));
}

async function marquee(page) {
  const {get,view,key,action,src,fx,title,center,drag,edges,mods,at}=await prepare(page);
  // Scope to the card: the node library's entry carries data-kind too.
  const graph=await edges(),gate=get('.fx-card[data-kind=gate]').first();
  const mid=get('.fx-arc[data-from=n1][data-to=n2] .hit');
  const addBend=async()=>{const p=await at(mid);
  await mods('Alt',()=>page.mouse.click(...p))};
  const [x,y]=await at(mid);
  await mods('Control',()=>drag([x-9,y-9],[x+8,y+9]));
  assert.equal(await get('.fx-arc.canvas-selected').count(),1);
  await key('Escape');
  await addBend();
  const knot=get('.fx-knot');
  assert.equal(await knot.count(),1);
  await view.focus();
  await key('Control+a');
  await key('Control+g');
  await key('Enter');
  await key('Escape');
  const frame=get('.fx-frame');
  const a=await src.boundingBox(),b=await frame.boundingBox();
  const lo=[a.x-7,Math.min(a.y,b.y)-6],hi=[b.x+b.width+8,Math.max(a.y+a.height,b.y+b.height)+7];
  await mods('Control',()=>drag(lo,hi));
  assert.equal(await get('.fx-frame.canvas-selected').count(),1);
  const header=await get('.fx-frame-head').boundingBox(),menu=await get('[data-align-menu]').boundingBox();
  assert.ok(menu.x+menu.width<=header.x || menu.x>=header.x+header.width ||
    menu.y+menu.height<=header.y || menu.y>=header.y+header.height);
  assert.equal(await get('.node.fx-selected').count(),1);
  assert.equal(await get('.fx-card.fx-selected').count(),2);
  assert.equal(await get('.fx-knot.canvas-selected').count(),1);
  assert.equal(await get('.wire.knot-selected').count(),1);
  assert.equal(await get('.fx-arc.canvas-selected').count(),0);
  const all=()=>Promise.all([src,fx,gate,knot,frame].map(el=>el.evaluate(n=>{
    if (n.matches('.fx-knot')) return [+n.getAttribute('cx'),+n.getAttribute('cy')];
    if (!n.matches('.node')) return [n.offsetLeft,n.offsetTop];
    const matrix=new DOMMatrix(n.style.transform);
    return [matrix.e,matrix.f];
  })));
  const before=await all();
  const pos=await center(title(fx));
  await drag(pos,[pos[0]+17,pos[1]+29]);
  const after=await all();
  const delta=([x,y],i)=>[x-before[i][0],y-before[i][1]];
  assert.ok(delta(after[0],0)[1]>12);
  after.forEach((p,i)=>assert.deepEqual(delta(p,i),delta(after[0],0)));
  await key('Control+z');
  assert.deepEqual(await all(),before);
  await key('Control+y');
  assert.deepEqual(await all(),after);
  await key('Escape');
  await action('fit');
  await key('Escape');
  assert.equal(await get('.wire.knot-selected').count(),0);
  const p=await at(mid,.25);
  const line2=get('.fx-arc[data-from=n2] .hit'),q=await at(line2);
  await mods('Control',async()=>{await page.mouse.click(...p);
  await page.mouse.click(...q)});
  assert.equal(await get('.fx-arc.canvas-selected').count(),2);
  await key('Delete');
  assert.equal((await edges()).length,1);
  await key('Control+z');
  assert.deepEqual(await edges(),graph);
}

export async function interactionChecks(create) {
  for (const check of [channels,relink,transfer,marquee]) {
    const page=await create();
    try {
      await check(page);
      assert.equal(await page.evaluate(()=>window.traffic.filter(e=>['mix','start'].includes(e.action)).length),0);
    } finally {
      await page.close();
    }
  }
}
