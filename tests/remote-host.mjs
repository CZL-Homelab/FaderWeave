// SPDX-License-Identifier: AGPL-3.0-only
// Opt-in, hidden Windows integration. Never start a normal Studio or access a NIC.
// The ephemeral loopback certificate is pinned only inside the disposable browser.
import { chromium } from 'playwright-core';
import { createServer } from 'node:net';
import { execFileSync } from 'node:child_process';
import { once } from 'node:events';
import { createHash, X509Certificate } from 'node:crypto';
import { mkdtemp, readFile, rm, writeFile } from 'node:fs/promises';
import { join } from 'node:path';
import { tmpdir } from 'node:os';
import assert from 'node:assert/strict';

const bind='127.0.0.1';
const folder=await mkdtemp(join(tmpdir(),'fw-rehearsal-'));
let host,browser,stage='prerequisites';
try {
  const packaged=process.env.FW_TEST_PACKAGE;
  if (packaged && !/^FaderWeave-\d+\.\d+\.\d+(?:-dev)?(?:-preview)?-x64-[a-f0-9]{8}$/.test(packaged)) throw Error();
  const base=packaged?'../dist/desktop/'+packaged+'/':'../';
  const {launch}=await import(base+'services/remote-launcher.mjs');
  const probe=createServer().listen(0,bind);
  await once(probe,'listening');
  const {port}=probe.address();
  await new Promise(resolve=>probe.close(resolve));
  stage='test certificate';
  await writeFile(join(folder,'openssl.cnf'),'[req]\ndistinguished_name=dn\n[dn]\n');
  execFileSync('openssl',['req','-config','openssl.cnf','-x509','-newkey','rsa:2048','-sha256','-nodes','-days','1',
    '-subj','/CN='+bind,'-addext','subjectAltName=IP:'+bind,'-keyout','key.pem','-out','cert.pem'],
    {cwd:folder,windowsHide:true,stdio:'ignore',timeout:15000});
  const cert=await readFile(join(folder,'cert.pem')),key=await readFile(join(folder,'key.pem'));
  const pin=createHash('sha256').update(new X509Certificate(cert).publicKey.export({type:'spki',format:'der'})).digest('base64');
  stage='browser';
  browser=await chromium.launch({channel:process.env.FW_BROWSER||'chrome',headless:true,
    args:['--disable-background-networking','--disable-sync','--disable-component-update',
      '--ignore-certificate-errors-spki-list='+pin]});
  const phone=await browser.newPage({viewport:{width:390,height:844},hasTouch:true,isMobile:true,locale:'zh-CN'});
  phone.setDefaultTimeout(5500);
  const views=[],acks=[],errors=[];
  let grant,frames=0,unexpected=false;
  const allowed={
    ready:'epoch,type',start:'epoch,run,type',stop:'epoch,type',
    approve:'device,epoch,ids,run,type',ack:'device,epoch,ok,seq,type',
    view:'epoch,lang,mode,revision,rows,run,type',meters:'epoch,peaks,revision,type'
  };
  const invitation=Promise.withResolvers();
  stage='isolated host';
  host=launch({bind,port,cert,key},{isolated:true,observe(direction,data){
    if (direction==='in' && data.type==='invitation') invitation.resolve(data.url);
    if (direction!=='out') return;
    if (Object.keys(data).sort().join()!==allowed[data.type]) unexpected=true;
    if (data.type==='approve') grant=data.ids;
    if (data.type==='view') views.push(data);
    if (data.type==='ack') acks.push(data.ok);
    if (data.type==='meters') {
      frames++;
      if (!Array.isArray(data.peaks) || data.peaks.length!==9 ||
          !data.peaks.every(n=>n===null || Number.isFinite(n))) unexpected=true;
    }
  }});
  const url=await Promise.race([invitation.promise,host.done,
    new Promise((_,reject)=>setTimeout(reject,15000).unref())]);
  if (typeof url==='number') {
    stage='isolated host exit '+url;
    throw Error();
  }
  assert.equal(new URL(url).origin,'https://'+bind+':'+port);
  stage='QR round trip';
  if (process.argv.includes('--decode')) {
    // Optional independent decoder. Only the canvas pixels go through stdin.
    const qr=await browser.newPage();
    const origin='https://studio.faderweave.invalid';
    await qr.route('**/*',async route=>{
      const u=new URL(route.request().url());
      if (u.origin!==origin) return route.abort();
      if (u.pathname==='/') return route.fulfill({contentType:'text/html',body:'<canvas></canvas>'});
      if (!/^\/(?:apps|packages|third_party|adapters)\/[\w./-]+\.m?js$/.test(u.pathname)) return route.abort();
      const body=await readFile(new URL('..'+u.pathname,import.meta.url));
      return route.fulfill({contentType:'text/javascript',body});
    });
    await qr.goto(origin);
    const png=await qr.evaluate(async link=>{
      const {paintInvite}=await import('/apps/studio/remote.mjs');
      const canvas=document.querySelector('canvas');
      await paintInvite(canvas,link);
      return canvas.toDataURL().split(',')[1];
    },url);
    const decoded=execFileSync('python',['-c',
      'import io,sys,zxingcpp\nfrom PIL import Image\nprint(zxingcpp.read_barcode(Image.open(io.BytesIO(sys.stdin.buffer.read()))).text)'],
      {input:Buffer.from(png,'base64'),encoding:'utf8',windowsHide:true,timeout:4000,stdio:['pipe','pipe','ignore']});
    assert.ok(decoded.trim()===url);
    await qr.close();
  }
  stage='phone';
  phone.on('pageerror',()=>errors.push(true));
  phone.on('request',req=>{if (new URL(req.url()).origin!==new URL(url).origin) errors.push(true);});
  await phone.goto(url,{waitUntil:'domcontentloaded'});
  await phone.locator('#device-name').fill('Test handset');
  assert.ok(!new URL(phone.url()).hash);
  stage='pair';
  await phone.locator('#pair').tap();
  await phone.locator('body[data-state="ready"]').waitFor();
  assert.deepEqual(grant,['in2']);
  const button=(action,id='in2')=>phone.locator('[data-row="'+id+'"] [data-action="'+action+'"]');
  assert.ok(await button('mute','in1').isDisabled());
  const original=views[0].rows.find(row=>row.id==='in2');
  stage='gain +1';
  await button('up').tap();
  await phone.waitForFunction(()=>!document.querySelector('[data-row="in2"] [data-action="down"]').disabled);
  assert.equal(views.at(-1).rows.find(row=>row.id==='in2').gain,original.gain+1);
  stage='gain -1';
  await button('down').tap();
  await phone.waitForFunction(()=>!document.querySelector('[data-row="in2"] [data-action="mute"]').disabled);
  assert.equal(views.at(-1).rows.find(row=>row.id==='in2').gain,original.gain);
  stage='isolated mute';
  await button('mute').tap();
  assert.equal(await host.done,0);
  stage='companion projection';
  assert.equal(views.at(-1).mode,'probe');
  assert.equal(views[0].rows.length,9);
  // A ducked guest preview was active during approval. No preview values,
  // PCM, assignments or panel-only state may enter the companion pipe.
  assert.equal(unexpected,false);
  for (const view of views) {
    assert.equal(view.rows.length,9);
    for (const row of view.rows)
      assert.equal(Object.keys(row).sort().join(),'gain,id,input,label,mute,open,role,tag,total');
  }
  for (const row of views.at(-1).rows) {
    const prev=views[0].rows.find(item=>item.id===row.id);
    assert.equal(row.mute,row.id==='in2'?true:prev.mute);
    assert.equal(row.gain,prev.gain);
  }
  assert.ok(frames>0);
  assert.deepEqual(acks,[true,true,true]);
  assert.equal(errors.length,0);
  console.log('Isolated Studio / HTTPS / phone PASS · 9 rows · 1 grant · background meters · 3 confirmed edits'+
    (process.argv.includes('--decode')?' · decoded QR':''));
} catch {
  // Browser diagnostics can include the invite. Only print the failed stage.
  console.error('Isolated remote integration failed at '+stage);
  process.exitCode=1;
} finally {
  host?.disconnect();
  await browser?.close();
  await rm(folder,{recursive:true,force:true});
}
