// SPDX-License-Identifier: AGPL-3.0-only
import test from 'node:test';
import assert from 'node:assert/strict';
import { readXml, reviewEffects } from '../apps/studio/voicemeeter.mjs';
import { configure, plan, testMix, studioMix, loadScene, saveScene } from '../packages/routes/studio.mjs';
import { assignRacks, compileGraph, emptyGraph, makePreset, withRecorder } from '../packages/routes/workflow.mjs';
import { padPoint } from '../apps/studio/curves.mjs';

const contents=(extra='',send='busa="1"',strip='',bus='')=>`<VBAudioVoicemeeterSettings>
<VoiceMeeterParameters>
<Strip index="1" dblevel="-2" mute="1" ${send} ${strip}/>
<Strip index="2" dblevel="0" mute="0"/>
<Strip index="3" dblevel="0" mute="0" busb="1"/>
<Bus index="1" dblevel="0" mute="0" ${bus}/>
<Bus index="2" dblevel="-1" mute="0"/>
<LabelStrip1>Example &lt;source&gt;</LabelStrip1>
${extra}
</VoiceMeeterParameters></VBAudioVoicemeeterSettings>`;
const decode=(...args)=>readXml(new File([contents(...args)],'scene.xml'),'mix');
const detailed=`
<Strip index="1" ColorPanelx="-0.15" ColorPanely="0.25" audibility_g="3" audibility_c="0"
  denoiser_g="2.5" dn_bypass="0" dn_learn="1"/>
<StripGate index="1" thresin="-42" attack="9" hold="50" release="170" damping="-44" bpsidechain="150"/>
<StripComp index="1" threshold="-14" knee="0.4" gainin="0" gainout="0" attack="6" release="140" comprate="3"/>
<Strip index="1" sendR="4" sendFx1="1" postFx1="0"/>
<Bus index="1" retR="0" retFx1="3"/>
<FXSection freverb="1">
  <VoiceMeeterReverb>
    <ReverbGeneral mute="0" nuPreset="12" wet="1"/>
    <ReverbParam predelay="0.05" decay="1.1" EarlyRefAmount="22"/>
  </VoiceMeeterReverb>
</FXSection>`;
const terms=rack=>rack.nodes.filter(n=>n.values && n.kind!=='note');
const keys=(kind='i',idx=1)=>kind+':'+String(idx).repeat(64);
function bind(mix) {
  return configure(mix,mix.inputs.map((input,i)=>({...input,target:keys('i',i+1)})),
    mix.buses.map((bus,i)=>({...bus,target:keys('o',i+4)})));
}

test('Detailed strips create a single gate, a movable voice pad and a silent wet return when the return is off',async()=>{
  const {mix,effects}=await decode(detailed);
  const rack=mix.racks['in1:A1'];
  assert.deepEqual(terms(rack).map(n=>[n.kind,n.bypass]),[
    ['voiceColor',false],['denoise',false],['gate',false],['compressor',true],['reverb',true]
  ]);
  assert.deepEqual(padPoint(terms(rack)[0],0.4,0.7),[-0.1,0.3]);
  assert.ok(effects.warnings.includes('external') && effects.warnings.includes('noReturn'));
  const report=rack.nodes.filter(n=>n.kind==='note').map(n=>n.text).join(' ');
  assert.match(report,/Denoiser 2.5/);
  assert.match(report,/Reverb 4 × 0/);
  assert.doesNotMatch(report,/source|Example/);
  const draft=bind(mix);
  assert.equal(draft.inputs[0].gate,false);
  assert.equal(draft.inputs[0].mute,true);
  assert.deepEqual(plan(draft).sends[0],[0,0]);
  assert.deepEqual(plan(draft).racks,[[0,0,[
    ['voiceColor',0,0,-0.15,0.25],['denoise',1,0,-45,9],['gate',2,0,-42,9,50,170,-44]
  ]]]);
  assert.deepEqual(plan(testMix(draft)).racks,plan(draft).racks);
  assert.doesNotMatch(JSON.stringify(plan(draft)),/Reverb|External|Denoiser|Example/);
  const restored=loadScene(saveScene(draft,'Synthetic'));
  assert.deepEqual(restored.racks,draft.racks);
  const rebound=configure(draft,draft.inputs.map((item,i)=>i===0?{...item,target:keys('i',6)}:item),draft.buses);
  assert.ok(rebound.inputs[0].mute && !rebound.edges[0].enabled && !rebound.racks);
});

test('Shared returns only attach to existing sends and keep dry gain independent of each wet branch',async()=>{
  const echo=`
    <VoiceMeeterDelay><MultiTapGeneral mute="0" wet="1"/>
      <MultiTapDelay timeratio="1.5" feedback="18"/>
      <MultiTapParam index="1" tapon="0" delay="1" gain="10"/>
      <MultiTapParam index="2" tapon="1" delay="0.2" gain="100"/>
    </VoiceMeeterDelay>`;
  const {mix,effects}=await decode(detailed.replace('retR="0"','retR="5" retD="5"')
    .replace('sendR="4"','sendR="4" postR="0" sendD="6" postD="1"')
    .replace('freverb="1">','freverb="1" fdelay="1">'+echo)
    .replace('audibility_c="0"','audibility_c="3"')
    +'<Bus index="2" retR="9"/>');
  assert.deepEqual(Object.keys(mix.racks),['in1:A1']);
  assert.ok(!mix.edges[1].enabled && mix.inputs[0].mute);
  assert.ok(effects.warnings.includes('post'));
  const ops=compileGraph(mix.racks['in1:A1']);
  assert.deepEqual(ops.slice(3,4),[['compressor',3,0,-14,3,6,140,0,4.8]]);
  assert.equal(ops[4][0],'reverb');
  assert.equal(ops[4].at(-1),100);
  assert.deepEqual(ops.slice(5),[
    ['mix',4,5,0,-13.9794],['delay',6,0,300,18,100],['mix',6,7,0,-10.4576]
  ]);
});

test('Only the current stereo EQ bank is compiled. Mismatched channels are held for review',async()=>{
  const cells=(type,i,db)=>`<${type} index="1" channel="${i}" cell="1" EQon="1" EQtype="0" Q="1.8" freq="600" dblevel="${db}"/>`;
  const xml=`<Strip index="3" EQGain1="1" EQGain2="-2" EQGain3="3" Panel3Dx="0" Panel3Dy="0"/>
    <VoiceMeeterBUSEQ>${cells('Bus',1,4)}${cells('Bus',2,4)}</VoiceMeeterBUSEQ>
    <VoiceMeeterBUSEQMem>${cells('Bus',1,16)}</VoiceMeeterBUSEQMem>
    <VoiceMeeterStripEQ>${cells('Strip',1,-4)}${cells('Strip',2,4)}</VoiceMeeterStripEQ>`;
  const {mix,effects}=await decode(xml,undefined,'EQon="1"','EQon="1"');
  assert.deepEqual(compileGraph(mix.racks['in3:B1']),[
    ['lowshelf',0,0,120,1],['eq',1,0,1000,-2,1],['highshelf',2,0,8000,3]
  ]);
  assert.deepEqual(compileGraph(mix.racks['bus.A1']),[['eq',0,0,600,4,1.8]]);
  assert.ok(effects.warnings.includes('channels'));
  assert.ok(!mix.racks['in1:A1']);
  const disabled=await decode(xml,undefined,'EQon="0"','EQon="0"');
  assert.deepEqual(compileGraph(disabled.mix.racks['bus.A1']),[]);
});

test('Effects-only migration is a local copy, matching both endpoints and every outgoing send', async()=>{
  const preset=await decode(detailed);
  const current=bind((await decode()).mix);
  current.inputs[0].mute=false;
  current.inputs[0].gate=true;
  current.inputs[0].gain=-8;
  current.edges[0].gain=-5;
  current.macros=[{title:'control'}];
  assignRacks(current,{'in3:B1':makePreset('voice'),'in1:A1':makePreset('echo')});
  const original=structuredClone(current);
  const result=reviewEffects(current,preset);
  assert.deepEqual(result.scopes,['in1:A1']);
  assert.deepEqual(current,original);
  assert.deepEqual(result.mix.racks['in3:B1'],current.racks['in3:B1']);
  assert.deepEqual(plan(result.mix).sends,plan(current).sends);
  assert.deepEqual(result.mix.macros,current.macros);
  assert.equal(result.mix.inputs[0].gate,false);
  assert.equal(result.mix.inputs[0].target,current.inputs[0].target);
  assert.equal(reviewEffects(studioMix(),preset).reason,'layout');
  for (const change of [
    m=>{m.inputs[0].alias='Renamed';},m=>{m.buses[0].alias='Changed';},
    m=>{m.edges[0].enabled=false;},m=>{m.edges[1].enabled=true;},
    m=>{const closed=emptyGraph();closed.links=[];assignRacks(m,{'in1:A1':closed});}
  ]) {
    const copy=structuredClone(current);
    change(copy);
    const rejected=reviewEffects(copy,preset);
    assert.equal(rejected.mix,null);
    assert.deepEqual(rejected.conflicts,['in1']);
  }
});

test('Effects-only migration never replaces a recorder tap or remaps incompatible bus sources',async()=>{
  const preset=await decode(`<VoiceMeeterBUSEQ>
    <Bus index="1" channel="1" cell="1" EQon="1" EQtype="0" freq="1300" Q="2" dblevel="3"/>
    </VoiceMeeterBUSEQ>`,undefined,'','EQon="1"');
  const current=(await decode()).mix;
  assert.deepEqual(reviewEffects(current,preset).scopes,['bus.A1']);
  const changed=structuredClone(current);
  changed.inputs[0].alias='Other';
  assert.equal(reviewEffects(changed,preset).mix,null);
  assignRacks(current,{'bus.A1':withRecorder(emptyGraph())});
  assert.equal(reviewEffects(current,preset).mix,null);
});

test('Malformed or oversized FX definitions do not create partial chains or silently downgrade the effects-only mode',async()=>{
  for(const bad of [detailed.replace('0.25','NaN'),detailed.replace('dn_bypass="0"','dn_bypass="2"'),
    detailed+'<Strip index="1" sendR="5"/>',detailed+'<StripGate index="1" thresin="-22"/>',
    '<VoiceMeeterStripEQ><Strip index="1" channel="1" cell="10"/></VoiceMeeterStripEQ>'])
    await assert.rejects(decode(bad));
  const lines=Array.from({length:8},(_,i)=>`<Strip index="${i+1}" dblevel="0" mute="1" busa="1" busa2="1" busb="1"/>
    <Strip index="${i+1}" ColorPanelx="0.2" ColorPanely="0.6" audibility_g="1" denoiser_g="1"/>
    <Bus index="${i+1}" dblevel="-4" mute="0"/>`).join('');
  const p=await readXml(new File(['<VBAudioVoicemeeterSettings><VoiceMeeterParameters>'+lines+
    '</VoiceMeeterParameters></VBAudioVoicemeeterSettings>'],'stress.xml'),'mix');
  assert.ok(!p.mix.racks && p.mix.inputs.every(n=>n.gate && n.mute));
  assert.ok(p.effects.warnings.includes('budget'));
  assert.equal(reviewEffects(p.mix,p).reason,'budget');
});
