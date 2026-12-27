// SPDX-License-Identifier: AGPL-3.0-only
import test from 'node:test';
import assert from 'node:assert/strict';
import { parsePresetXml } from '../packages/routes/preset-xml.mjs';
import { mapButtons, readXml } from '../apps/studio/voicemeeter.mjs';
import { testMix, plan } from '../packages/routes/studio.mjs';

test('XML stays passive. Decode references once and keep CDATA as text', () => {
  const root = parsePresetXml(`<?xml version="1.0" encoding='UTF-8'?>
    <!-- note --><Root name="a &amp; b" __proto__="literal">
      <Label>&lt;img&gt; &amp;lt; &#x1f3a7; &#65;<![CDATA[ <script> ]]></Label>
      <Icon data='&quot;&apos;'/>
    </Root>`);
  assert.equal(root.attrs.get('name'),'a & b');
  assert.equal(root.attrs.get('__proto__'),'literal');
  assert.equal(root.children[0].text,'<img> &lt; 🎧 A <script> ');
  assert.equal(root.children[1].attrs.get('data'),'"\'');
});

test('Refuse directives, external entities, invalid markup and resource exhaustion', () => {
  for (const text of [
    '', 'text', '<a/>text', '<a>', '<a></b>', '</a>', '<x/><y/>', '<a></a></a>',
    '<a b="1" b="2"/>','<a b=unquoted/>','<a b=""c=""/>','<a b="</a>"/>',
    '<a>&bad;</a>', '<a>&#0;</a>', '<a>&#xD800;</a>', '<a>&#x110000;</a>',
    '<a>&amp</a>', '<a>]]></a>', '<a><!-- -- --></a>', '<a><![CDATA[x</a>',
    '<?xml-stylesheet href="ignored"?><a/>','<?xml version="1.0" encoding="latin1"?><a/>',
    '<!DOCTYPE a [<!ENTITY x SYSTEM "file:///ignored">]><a>&x;</a>', '<svg xmlns="urn:ignored"/>',
    '<x>'.repeat(33)+'</x>'.repeat(33), '<a>'+'<b/>'.repeat(32768)+'</a>',
    '<a '+Array.from({length:129},(_,i)=>'x'+i+'="0"').join(' ')+'/>'
  ]) assert.throws(()=>parsePresetXml(text));
});

const file = body => new File([body],'settings.xml');
function preset(n,m,send) {
  const rows = Array.from({length:n},(_,i)=>
    `<Strip index="${i+1}" ${send}="1" dblevel="-5" mute="0" layer${m}="-4"/>`).reverse().join('');
  const buses = Array.from({length:m},(_,i)=>`<Bus index="${i+1}" dblevel="-2" mute="0"/>`).join('');
  return `<VBAudioVoicemeeterSettings><VoiceMeeterParameters>
    ${rows}${buses}<LabelVirtualStrip1>音源 &amp; Test</LabelVirtualStrip1>
    <VoiceMeeterBUSEQ><Bus index="1" dblevel="10" mute="1"/></VoiceMeeterBUSEQ>
    </VoiceMeeterParameters></VBAudioVoicemeeterSettings>`;
}
test('Export layouts keep bus order, virtual labels and absolute layers in a stopped draft', async () => {
  for (const [n,m,physical,layout,send,last] of [
    [3,2,2,'Standard','busb','B1'], [5,5,3,'Banana','busb2','B2'], [8,8,5,'Potato','busb3','B3']
  ]) {
    const {mix,repaired}=await readXml(file(preset(n,m,send)),'mix');
    assert.equal(repaired,false);
    assert.equal(mix.layout,layout);
    assert.equal(mix.inputs[physical].alias,'音源 & Test');
    assert.equal(mix.buses.at(-1).code,last);
    assert.equal(mix.edges.filter(e=>e.enabled).length,n);
    assert.ok(plan(mix).sends.every(([l,r])=>l===0 && r===0));
    assert.equal(plan(testMix(mix)).sends.at(-1)[0],10**(-6/20));
  }
});

test('Only the repeated parameters opener can be repaired, only for mixer exports', async () => {
  const token = '<VoiceMeeterParameters>';
  const xml = preset(5,5,'busa');
  const doubled = xml.replace(token,token+'\r\n'+token);
  assert.ok((await readXml(file(doubled),'mix')).repaired);
  for (const input of [xml.replace(token,token.repeat(3)),doubled.slice(0,-2),
    xml.replace('index="1"','index="2"'),xml.replace('dblevel="-5"','dblevel="30"'),
    new Uint8Array([255,255]),preset(4,4,'busa')]) {
    await assert.rejects(readXml(file(input),'mix'));
  }
});

test('Unsafe macros are skipped whole and conflicting shortcuts remain click-only',async () => {
  const {mix} = await readXml(file(preset(5,5,'busb')),'mix');
  const source = await readXml(file(`<VBAudioVoicemeeterMacroButtonMap><MacroButtonConfiguration>
    ${[0,1,2,3].map(i=>`<MacroButton type="1" key="54" ctrl="1">
      <MB_InitRequest>Strip[0].Mute=1;</MB_InitRequest>
      <MB_OnRequest>Strip[${i}].Mute=1;${i===2?'System.Run("ignored");':''}</MB_OnRequest>
      <MB_OffRequest>Strip[${i}].${i===3?'Solo':'Mute'}=0;</MB_OffRequest>
    </MacroButton>`).join('')}
    </MacroButtonConfiguration></VBAudioVoicemeeterMacroButtonMap>`),'buttons');
  const {buttons,skipped,unbound} = mapButtons(mix,source);
  assert.deepEqual(buttons.map(b=>b.key),['Ctrl+F2','']);
  assert.equal(skipped,2);
  assert.equal(unbound,1);
  assert.equal(mix.inputs[0].mute,false);
});
