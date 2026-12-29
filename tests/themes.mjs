// SPDX-License-Identifier: AGPL-3.0-only
// Reuse the same blocked-network browser contexts as the mixer, pad and phone.
import assert from 'node:assert/strict';

const theme = page => page.locator('html').getAttribute('data-theme');
const open = page => page.locator('#appearance').click();
const choose = async (page, selector) => {
  await open(page);
  await page.locator('#theme-picker ' + selector).click();
};
const wait = (page, value) => page.waitForFunction(name => document.documentElement.dataset.theme === name, value);

async function mapSystem(page,light,dark) {
  await choose(page,'[data-choice=pair]');
  await page.selectOption('#theme-light',light);
  await page.selectOption('#theme-dark',dark);
  await page.locator('[data-choice=follow]').click();
}

// Check the painted swatches, including the tinted mute background. The canvas
// resolves both rgb() and color-mix() results to sRGB bytes.
async function checkSamples(picker) {
  const samples = await picker.locator('.theme-sample').evaluateAll(cards => {
    const ctx = document.createElement('canvas').getContext('2d',{willReadFrequently:true});
    const luminance = color => {
      ctx.fillStyle = color;
      ctx.fillRect(0,0,1,1);
      const [r,g,b] = Array.from(ctx.getImageData(0,0,1,1).data, byte => {
        const x = byte / 255;
        return x <= .04045 ? x/12.92 : ((x+.055)/1.055)**2.4;
      });
      return .2126*r + .7152*g + .0722*b;
    };
    const ratio = (a,b) => {
      const hi = luminance(a), lo = luminance(b);
      return (Math.max(hi,lo)+.05)/(Math.min(hi,lo)+.05);
    };
    return cards.map(card => {
      const {backgroundColor:bg,color} = getComputedStyle(card);
      const peak = getComputedStyle(card.querySelector('b'));
      const mute = getComputedStyle(card.querySelector('em'));
      return {bg, text:ratio(color,bg), peak:ratio(peak.color,bg), mute:ratio(mute.color,mute.backgroundColor)};
    });
  });
  assert.equal(new Set(samples.map(card => card.bg)).size,4);
  for (const {text,peak,mute} of samples) assert.ok(Math.min(text,peak,mute) >= 4.5);
  return samples;
}

export async function checkThemes(page) {
  const picker = page.locator('#theme-picker');
  const press = key => page.keyboard.press(key);
  const stored = () => page.evaluate(() => localStorage.getItem('fw.theme'));
  await page.emulateMedia({colorScheme:'light'});
  assert.equal(await theme(page),'graphite');
  await page.locator('.strip[data-id=in2] .mute').click();
  const mute = await page.locator('.strip[data-id=in2] .mute').elementHandle();
  const requests = [];
  const track = req => requests.push(req.resourceType());
  page.on('request',track);
  await open(page);
  assert.equal(await picker.locator('[data-palette]').count(),4);
  const samples = await checkSamples(picker);
  assert.equal(await picker.locator(':focus').getAttribute('data-palette'),'graphite');
  await press('ArrowRight');
  assert.equal(await theme(page),'daylight');
  assert.equal(await page.evaluate(() => getComputedStyle(document.body).backgroundColor),samples[1].bg);
  assert.equal(await stored(),null);
  await press('Escape');
  assert.equal(await theme(page),'graphite');
  assert.ok(await page.locator('#appearance').evaluate(el => el === document.activeElement));
  await open(page);
  await press('ArrowDown');
  await press('Enter');
  assert.equal(await stored(),'amber');
  await choose(page,'[data-choice=system]');
  assert.equal(await theme(page),'daylight');
  await open(page);
  await press('ArrowDown');
  await page.emulateMedia({colorScheme:'dark'});
  assert.equal(await theme(page),'contrast');
  await page.mouse.click(2,2);
  assert.equal(await theme(page),'graphite');
  assert.equal(await stored(),'system');
  await page.emulateMedia({colorScheme:'light'});
  await wait(page,'daylight');
  await choose(page,'[data-choice=undo]');
  assert.equal(await theme(page),'amber');
  await choose(page,'[data-choice=pair]');
  await page.selectOption('#theme-dark','contrast');
  assert.equal(await theme(page),'contrast');
  assert.equal(await stored(),'amber');
  await picker.locator('[data-choice=custom]').click();
  assert.ok(await picker.locator('#theme-pair').isHidden());
  await picker.locator('[data-choice=pair]').click();
  assert.ok(await picker.locator('#theme-editor').isHidden());
  await press('Escape');
  assert.equal(await theme(page),'amber');
  await mapSystem(page,'contrast','amber');
  assert.equal(await theme(page),'contrast');
  assert.equal(await stored(),'system:contrast:amber');
  await page.emulateMedia({colorScheme:'dark'});
  await wait(page,'amber');
  await choose(page,'[data-choice=undo]');
  await page.emulateMedia({colorScheme:'light'});
  assert.equal(await stored(),'amber');
  await mapSystem(page,'contrast','amber');
  assert.ok(await mute.evaluate(el => el.isConnected && el.getAttribute('aria-pressed') === 'true'));
  assert.deepEqual(requests,[]);
  page.off('request',track);

  await page.reload();
  await page.waitForSelector('.strip');
  assert.equal(await theme(page),'contrast');
  await page.emulateMedia({colorScheme:'dark'});
  await wait(page,'amber');
  await choose(page,'[data-choice=system]');
  await page.emulateMedia({colorScheme:'light'});
  assert.equal(await stored(),'amber');
  assert.equal(await theme(page),'amber');
  await page.locator('[data-action=lang]').click();
  await page.setViewportSize({width:320,height:568});
  await open(page);
  assert.equal(await picker.locator('h2').textContent(),'Appearance');
  await picker.locator('[data-choice=pair]').click();
  assert.ok(await picker.evaluate(el => el.scrollWidth <= el.clientWidth && el.offsetWidth <= innerWidth));
  await picker.locator('[data-palette=contrast]').click();
  await page.emulateMedia({forcedColors:'active'});
  await open(page);
  assert.ok(await picker.locator('.theme-forced').isVisible());
  await press('Escape');
  await page.locator('.strip[data-id=in2] .mute').click();
  await page.locator('[data-action=graph]').click();
  const dash = await page.locator('.wire.gated .line').first().evaluate(el => getComputedStyle(el).strokeDasharray);
  assert.notEqual(dash,'none');
  await page.emulateMedia({forcedColors:'none'});
  assert.equal(await theme(page),'contrast');
  await choose(page,'[data-choice=reset]');
  assert.equal(await stored(),'graphite');
  await page.evaluate(() => localStorage.setItem('fw.theme','system:amber:unknown'));
  await page.reload();
  assert.equal(await theme(page),'graphite');
  await page.evaluate(() => localStorage.setItem('fw.theme','unknown'));
  await page.reload();
  assert.equal(await theme(page),'graphite');
  await page.addInitScript(() => {
    Object.defineProperty(window,'localStorage',{ get() { throw new DOMException('Blocked','SecurityError'); } });
  });
  await page.reload();
  await choose(page,'[data-palette=daylight]');
  assert.equal(await theme(page),'daylight');
  assert.ok(await picker.locator('[role=status]').isVisible());
  await press('Escape');
  assert.equal(await theme(page),'daylight');
}

export async function checkPadTheme(page,pad,screenshot) {
  const before = await page.evaluate(() => window.traffic.length);
  const graph = await page.locator('.board').elementHandle();
  const lock = pad.locator('#lock');
  const stored = () => pad.evaluate(() => localStorage.getItem('fw.pad.theme'));
  await lock.click();
  await open(page);
  await page.keyboard.press('ArrowRight');
  assert.equal(await theme(page),'daylight');
  assert.equal(await theme(pad),'graphite');
  await page.keyboard.press('Enter');
  await wait(pad,'daylight');
  await choose(page,'[data-choice=undo]');
  await wait(pad,'graphite');

  // Studio commits during a panel preview are visible only after cancellation.
  await open(pad);
  assert.equal(await pad.locator('[data-choice=reset]').getAttribute('aria-pressed'),'true');
  await pad.keyboard.press('ArrowDown');
  assert.equal(await theme(pad),'amber');
  assert.equal(await theme(page),'graphite');
  assert.equal(await stored(),null);
  await choose(page,'[data-palette=daylight]');
  await pad.waitForSelector('[data-palette=daylight][aria-pressed=true]');
  assert.equal(await theme(pad),'amber');
  await pad.keyboard.press('Escape');
  await wait(pad,'daylight');
  assert.ok(await pad.locator('#appearance').evaluate(el => el === document.activeElement));

  await open(pad);
  await pad.keyboard.press('ArrowDown');
  await pad.keyboard.press('Enter');
  assert.equal(await stored(),'contrast');
  assert.equal(await page.evaluate(() => localStorage.getItem('fw.theme')),'daylight');
  await choose(page,'[data-palette=amber]');
  assert.equal(await theme(pad),'contrast');
  await choose(pad,'[data-choice=reset]');
  await wait(pad,'amber');
  assert.equal(await stored(),null);
  await choose(pad,'[data-choice=undo]');
  assert.equal(await theme(pad),'contrast');

  await pad.emulateMedia({colorScheme:'light'});
  await choose(pad,'[data-choice=system]');
  await wait(pad,'daylight');
  assert.equal(await stored(),'system');
  assert.equal(await theme(page),'amber');
  await pad.emulateMedia({colorScheme:'dark'});
  await wait(pad,'graphite');
  await choose(pad,'[data-choice=reset]');
  await wait(pad,'amber');
  await choose(page,'[data-choice=system]');
  await wait(pad,'graphite');
  await pad.emulateMedia({colorScheme:'light'});
  await wait(pad,'daylight');
  await mapSystem(page,'contrast','amber');
  await wait(pad,'contrast');
  await choose(pad,'[data-choice=pair]');
  assert.equal(await pad.inputValue('#theme-light'),'contrast');
  assert.equal(await pad.inputValue('#theme-dark'),'amber');
  await pad.selectOption('#theme-dark','daylight');
  await pad.emulateMedia({colorScheme:'dark'});
  assert.equal(await theme(pad),'daylight');
  assert.equal(await stored(),null);
  await pad.keyboard.press('Escape');
  await wait(pad,'amber');
  await mapSystem(pad,'amber','contrast');
  await wait(pad,'contrast');
  await choose(page,'[data-palette=daylight]');
  assert.equal(await stored(),'system:amber:contrast');
  assert.equal(await theme(pad),'contrast');
  await choose(pad,'[data-choice=reset]');
  await wait(pad,'daylight');
  await choose(page,'[data-choice=reset]');
  await wait(pad,'graphite');
  await pad.emulateMedia({colorScheme:null});
  // A preview and an independent override both stay local to the pad.
  const waitAccent = (p,value)=>p.waitForFunction(value=>
    getComputedStyle(document.documentElement).getPropertyValue('--a').trim()===value,value);
  await editTheme(page);
  await page.fill('#theme-hex',custom.accent);
  assert.equal(await accent(pad),'#63e1ba');
  await page.locator('[data-choice=apply]').click();
  await waitAccent(pad,custom.accent);
  await editTheme(pad);
  await pad.fill('#theme-name','Ice');
  await pad.fill('#theme-hex','#96d5ff');
  await pad.mouse.move(1,1);
  await screenshot?.(pad,'panel-theme');
  await pad.locator('[data-choice=apply]').click();
  await choose(page,'[data-palette=amber]');
  assert.equal(await accent(pad),'#96d5ff');
  await choose(pad,'[data-choice=reset]');
  await waitAccent(pad,'#f9c478');
  await choose(page,'[data-choice=reset]');
  await waitAccent(pad,'#63e1ba');
  assert.equal(await lock.getAttribute('aria-pressed'),'true');
  await lock.click();
  assert.ok(await graph.evaluate(el => el.isConnected));
  assert.equal(await page.evaluate(() => window.traffic.length),before);
}

export async function checkPhoneTheme(page) {
  const before = await page.evaluate(() => fixture.requests.length);
  const meter = await page.locator('[data-row=in1] meter').elementHandle();
  await page.emulateMedia({colorScheme:'light'});
  await open(page);
  assert.equal(await page.locator('#theme-file,#theme-export,#theme-pair').count(),0);
  await page.keyboard.press('Escape');
  await wait(page,'daylight');
  await choose(page,'[data-palette=amber]');
  await page.emulateMedia({colorScheme:'dark'});
  assert.equal(await theme(page),'amber');
  assert.deepEqual(await page.evaluate(() => Object.keys(localStorage)),['fw.phone.theme']);
  assert.equal(await page.evaluate(() => fixture.requests.length),before);
  assert.ok(await meter.evaluate(el => el.isConnected));
  await choose(page,'[data-choice=reset]');
  assert.equal(await theme(page),'graphite');
}

const custom = {v:1,name:'鸢尾 Iris',base:'graphite',accent:'#b799ff'};
const accent = page=>page.evaluate(()=>getComputedStyle(document.documentElement).getPropertyValue('--a').trim());
const editTheme = async page=>{
  await open(page);
  await page.locator('[data-choice=custom]').click();
};
const importTheme = (page,raw)=>page.locator('#theme-file').setInputFiles({
  name:'example.json',mimeType:'application/json',buffer:Buffer.from(raw)
});

export async function checkCustomTheme(page,standalone=false) {
  const saved = ()=>page.evaluate(()=>localStorage.getItem('fw.theme'));
  const start = await saved();
  const requests = [];
  const track = req=>requests.push(req.resourceType());
  page.on('request',track);
  await editTheme(page);
  await importTheme(page,JSON.stringify(custom));
  await page.waitForFunction(value=>document.documentElement.style.getPropertyValue('--a')===value,custom.accent);
  assert.equal(await saved(),start);
  await page.keyboard.press('Escape');
  assert.notEqual(await accent(page),custom.accent);
  if (standalone) {
    await editTheme(page);
    await page.selectOption('#theme-base','graphite');
    await page.fill('#theme-hex',custom.accent);
    await page.locator('[data-choice=apply]').click();
    assert.equal(await accent(page),custom.accent);
    assert.deepEqual(requests,[]);
    page.off('request',track);
    return;
  }
  await editTheme(page);
  const apply = page.locator('[data-choice=apply]');
  const error = page.locator('#theme-picker [role=status]');
  const bad = [
    'null','{',' '.repeat(1024)+JSON.stringify(custom),
    ...[{v:2},{base:'system'},{base:'__proto__'},{name:'<script>'},{name:'a'.repeat(25)},
      {accent:'#181818'},{accent:'#ffffff',base:'daylight'},{accent:'url(example)'},
      {accent:'#fff;display:none'},{accent:'#ffffff00'},{style:'color:red'},{extra:true}]
      .map(change=>JSON.stringify({...custom,...change})),
    JSON.stringify(custom).replace('{','{"v":2,')
  ];
  for (const raw of bad) {
    await page.fill('#theme-hex','#96d5ff');
    assert.equal(await accent(page),'#96d5ff');
    await importTheme(page,raw);
    await error.waitFor();
    assert.ok(await apply.isDisabled());
    assert.equal(await saved(),start);
    assert.ok(await page.locator('#theme-export').isHidden());
    assert.equal(await accent(page),'#63e1ba');
  }
  // Verify the input and tint bounds against the actual stylesheet, including
  // the foreground on filled buttons. A palette change must update both.
  for (const [base,expected] of [
    ['daylight',['#07539f','#d9e4f2','#fff','#fff']],
    ['amber',['#f9c478','#473831','#271f1b','#331e0b']],
    ['contrast',['#9afaff','#303030','#090909','#000']],
    ['graphite',['#63e1ba','#2e363e','#191d21','#081816']]
  ]) {
    await page.selectOption('#theme-base',base);
    assert.deepEqual(await page.evaluate(()=>{
      const css=getComputedStyle(document.documentElement);
      return ['--a','--selected','--surface','--on-accent'].map(key=>css.getPropertyValue(key).trim());
    }),expected);
  }
  await page.fill('#theme-hex',custom.accent);
  await page.fill('#theme-name',custom.name);
  assert.equal(await saved(),start);
  const [download]=await Promise.all([
    page.waitForEvent('download'),page.locator('#theme-export').click()
  ]);
  const bytes=[];
  for await (const chunk of await download.createReadStream()) bytes.push(chunk);
  const raw=Buffer.concat(bytes).toString('utf8');
  assert.ok(Buffer.byteLength(raw)<=1024);
  assert.deepEqual(JSON.parse(raw),custom);
  await apply.click();
  assert.deepEqual(JSON.parse(await saved()),custom);
  assert.deepEqual(requests,[]);
  page.off('request',track);
  await page.reload();
  await page.waitForSelector('.strip');
  assert.equal(await accent(page),custom.accent);
  await page.emulateMedia({forcedColors:'active'});
  assert.notEqual(await accent(page),custom.accent);
  await page.emulateMedia({forcedColors:'none'});
  assert.equal(await accent(page),custom.accent);
  await page.setViewportSize({width:320,height:568});
  await editTheme(page);
  await page.locator('[data-choice=json]').click();
  assert.deepEqual(JSON.parse(await page.inputValue('#theme-json')),custom);
  await page.fill('#theme-json',JSON.stringify({...custom,accent:'#96d5ff'}));
  assert.ok(await apply.isDisabled());
  await page.locator('[data-choice=read]').click();
  assert.equal(await accent(page),'#96d5ff');
  assert.ok(await page.locator('#theme-picker').evaluate(el=>el.scrollWidth<=el.clientWidth));
  await apply.click();
  await choose(page,'[data-choice=undo]');
  assert.equal(await accent(page),custom.accent);
  await choose(page,'[data-choice=reset]');
  assert.equal(await accent(page),'#63e1ba');
  await page.evaluate(()=>localStorage.setItem('fw.theme','{"v":1,"base":"daylight","accent":"#ffffff","name":"Bad"}'));
  await page.reload();
  assert.equal(await theme(page),'graphite');
}
