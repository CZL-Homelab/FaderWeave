// SPDX-License-Identifier: AGPL-3.0-only
import assert from 'node:assert/strict';

// The fitted width 1764 * (966 / 1764) rounds above 966. With space-taking
// scrollbars the old clientWidth feedback loop changed size every frame.
export async function cameraChecks(page,frames=12) {
  const get=s=>page.locator(s),key=k=>page.keyboard.press(k);
  const btn=a=>get('[data-action='+a+']').first().click();
  const view=get('.viewport');
  const append=async kind=>{
    await get('.graph-route [data-action=workflow]').click();
    await get('[data-patch='+kind+']').click();
  };
  const enable=async()=>{
    if (await get('#graph-link').getAttribute('aria-pressed')==='false') await get('#graph-link').click();
  };
  await btn('graph');
  await enable();
  for (const kind of ['voiceColor','gate','eq','compressor']) await append(kind);
  await btn('fit');
  async function steady() {
    const states=await view.evaluate(async (el,n)=>{
      const board=el.querySelector('.board'),sample=[];
      for (let i=0;i<n+5;i++) {
        await new Promise(requestAnimationFrame);
        if (i<5) continue;
        const card=board.querySelector('.fx-frame,.fx-card').getBoundingClientRect();
        sample.push([el.clientWidth,el.clientHeight,el.scrollWidth,el.scrollHeight,
          board.offsetWidth,board.offsetHeight,document.querySelector('.canvas-map').hidden,
          document.querySelector('#zoom').textContent,card.x,card.y].join('/'));
      }
      return [...new Set(sample)];
    },frames);
    assert.equal(states.length,1,states.join(' vs '));
    return states[0];
  }
  await view.evaluate(el=>{
    el.style.cssText='flex:none!important;scrollbar-width:auto;width:966px;height:440px';
  });
  const state=await steady();
  assert.match(state,/^966\/440\/966\/440\/1764\/740\/true\/55%/);
  for (const w of [967,973]) {
    await view.evaluate((el,w)=>el.style.width=w+'px',w);
    await steady();
  }
  await view.evaluate(el=>el.removeAttribute('style'));
  await get('#graph-source').selectOption({index:1});
  await get('#graph-bus').selectOption({index:1});
  await enable();
  await append('gain');
  await view.focus();
  await key('Tab');
  await get('[data-patch=note]').click();
  await btn('fit');
  await view.focus();
  await key('Control+a');
  await key('Control+g');
  await key('Enter');
  await key('Escape');
  const move=async (el,dx,dy)=>{
    const b=await el.boundingBox();
    const x=b.x+b.width*.35,y=b.y+b.height/2;
    await page.mouse.move(x,y);
    await page.mouse.down();
    await page.mouse.move(x+dx,y+dy,{steps:4});
    await page.mouse.up();
  };
  await move(get('.node.src .node-id').first(),12,22);
  await move(get('.node.sink .node-id').first(),-16,-9);
  await move(get('.fx-card[data-kind=voiceColor] .fx-title strong'),7,16);
  await move(get('.fx-card[data-kind=gain] .fx-title strong'),-12,9);
  await key('Escape');
  const layout=()=>view.evaluate(el=>[...el.querySelectorAll('.board,.node,.fx-card,.fx-frame,.wire .line')].map(c=>
    c.matches('path')?c.getAttribute('d'):[c.offsetLeft,c.offsetTop,c.offsetWidth,c.offsetHeight,c.matches('.node')?c.style.transform:null]));
  const before=await layout();
  assert.ok(await get('.fx-frame').count());
  const drift=await view.evaluate(el=>{
    const board=el.querySelector('.board'),v=el.getBoundingClientRect();
    const x=Math.floor(v.x+v.width*.36),y=Math.floor(v.y+v.height*.44);
    const coord=()=>{
      const b=board.getBoundingClientRect();
      return [(x-b.x)*board.offsetWidth/b.width,(y-b.y)*board.offsetHeight/b.height];
    };
    const base=coord();
    let worst=0;
    for (const deltaY of [-120,120,120,-120]) for(let i=0;i<8;i++) {
      el.dispatchEvent(new WheelEvent('wheel',{bubbles:true,cancelable:true,deltaY,clientX:x,clientY:y}));
      const next=coord();
      worst=Math.max(worst,Math.hypot(next[0]-base[0],next[1]-base[1]));
    }
    return worst;
  });
  assert.ok(drift<0.1,'pointer drift in graph pixels: '+drift);
  assert.deepEqual(await layout(),before);
  // The '0' key resets the camera scale in place (a #zoom click now opens
  // the percent editor), which redraws the map as a click used to.
  await key('0');
  await get('.canvas-map').waitFor();
  // A native scrollbar alone cannot centre a point five pixels from the
  // minimap edge. Include a drag across both axes and one wheel event.
  const map=get('.canvas-map-board'), mr=await map.boundingBox();
  const edge={x:Math.round(mr.x+5),y:Math.round(mr.y+9)};
  const far={x:Math.round(mr.x+mr.width-7),y:Math.round(mr.y+mr.height-5)};
  const checkCentre=async (point,scale)=>{
    const [dx,dy,factor]=await map.evaluate((el,p)=>{
      const m=el.getBoundingClientRect(),v=document.querySelector('.viewport').getBoundingClientRect();
      const board=document.querySelector('.board'),b=board.getBoundingClientRect();
      return [b.x+(p.x-m.x)*b.width/m.width-v.x-v.width/2,
        b.y+(p.y-m.y)*b.height/m.height-v.y-v.height/2,b.width/board.offsetWidth];
    },point);
    assert.ok(Math.max(Math.abs(dx),Math.abs(dy))<1.1,'minimap centre drift '+[dx,dy]);
    assert.ok(Math.abs(factor-scale)<0.001,'minimap scale '+factor);
  };
  await page.mouse.move(edge.x,edge.y);
  await page.mouse.down();
  await checkCentre(edge,1);
  await page.mouse.move(far.x,far.y,{steps:5});
  await page.mouse.up();
  await checkCentre(far,1);
  await page.mouse.wheel(0,-120);
  await page.waitForFunction(()=>document.querySelector('#zoom').textContent==='110%');
  await checkCentre(far,1.1);
  assert.deepEqual(await layout(),before);
  await btn('fit');
  await get('#zoom').click();
  for (const action of ['details','hide-details','fit']) {
    if (action==='details') {
      await get('.node.src .node-id').first().dblclick();
      assert.ok(await get('#channel-drawer').isVisible());
    } else if (action==='hide-details') {
      await key('Escape');
      assert.ok(await get('#channel-drawer').isHidden());
    } else await btn(action);
    await steady();
    assert.deepEqual(await layout(),before);
  }
  assert.equal(await page.evaluate(()=>window.traffic.filter(e=>['mix','start'].includes(e.action)).length),0);
  await page.close();
}
