// SPDX-License-Identifier: AGPL-3.0-only
import test from 'node:test';
import assert from 'node:assert/strict';
import { interviewMix } from '../apps/studio/interview.mjs';
import { compareAllListeners, listenerAllComparison, listenerMessages } from '../apps/studio/listener-routes.mjs';
import { signalMessages } from '../apps/studio/signals.mjs';
import { messages } from '../apps/studio/messages.mjs';
import { translator } from '../apps/console/i18n.mjs';
import { plan, studioMix } from '../packages/routes/studio.mjs';

const open=mix=>{mix.edges.forEach(edge=>{edge.enabled=true;});return mix;};
const pair=(result,left,right)=>result.pairs.find(p=>p.left===left && p.right===right);

test('all listeners at once: guest pairs differ only by exclusion, programme pairs match',()=>{
  const mix=open(interviewMix()), before=structuredClone(mix), dry=plan(mix);
  const result=compareAllListeners(mix);
  assert.equal(result.trial,true);
  assert.deepEqual(result.columns.map(col=>col.id),['bus.A1','bus.A2','bus.A3','bus.A4']);
  assert.equal(result.rows.length,5);
  assert.equal(result.pairs.length,6); // 4 choose 2
  assert.deepEqual([pair(result,'bus.A1','bus.A2').differences,pair(result,'bus.A1','bus.A2').exclusionOnly],[0,false]);
  assert.deepEqual([pair(result,'bus.A3','bus.A4').differences,pair(result,'bus.A3','bus.A4').exclusionOnly],[2,true]);
  // Programme vs a guest: the guest's own input and the OBS return (risk vs
  // return) move, but every send, reason and level stays identical.
  assert.deepEqual([pair(result,'bus.A1','bus.A3').differences,pair(result,'bus.A1','bus.A3').exclusionOnly],[2,true]);
  assert.deepEqual(result.exclusions,[
    {id:'bus.A1',excluded:[],risks:['in4']},
    {id:'bus.A2',excluded:[],risks:['in4']},
    {id:'bus.A3',excluded:['in2','in4'],risks:[]},
    {id:'bus.A4',excluded:['in3','in4'],risks:[]},
  ]);
  assert.deepEqual(result.rows.map(row=>[row.id,row.varied,row.exclusionOnly]),[
    ['in1',false,false],['in2',true,true],['in3',true,true],['in4',true,true],['in5',false,false]]);
  assert.deepEqual(mix,before);
  assert.deepEqual(plan(mix),dry);
});

test('a real send difference is not reported as exclusion-only',()=>{
  const mix=open(studioMix(4,3,true));
  assert.ok(compareAllListeners(mix).pairs.every(p=>p.differences===0));
  mix.edges[1].gain=-12; // in1 -> bus.A2 only
  const result=compareAllListeners(mix);
  assert.equal(result.trial,false);
  assert.deepEqual(result.rows.map(row=>row.varied),[true,false,false,false]);
  assert.deepEqual(result.rows.map(row=>row.exclusionOnly),[false,false,false,false]);
  assert.deepEqual([pair(result,'bus.A1','bus.A2').differences,pair(result,'bus.A1','bus.A2').exclusionOnly],[1,false]);
  assert.ok(result.pairs.filter(p=>p.differences).every(p=>!p.exclusionOnly));
  // No Interview policy: nothing is an exclusion, and mixed sources stay opaque.
  assert.ok(result.exclusions.every(col=>col.excluded.length===0 && col.risks.length===0));
});

test('invalid, single-output or missing matrices cannot be summarised',()=>{
  assert.equal(compareAllListeners(null),null);
  assert.equal(compareAllListeners(studioMix(2,1,true)),null);
  const broken=interviewMix(); broken.edges[1].gain=13;
  assert.equal(compareAllListeners(broken),null);
  const {html}=listenerAllComparison({mix:broken,t:key=>key},{},false);
  assert.equal(html,'');
});

test('the all-listeners preview is compiled once, like the pairwise view',()=>{
  const mix=open(interviewMix()); let reads=0; const racks=mix.racks;
  Object.defineProperty(mix,'racks',{configurable:true,enumerable:true,get(){reads+=1;return racks;}});
  const {rows,pairs}=compareAllListeners(mix);
  assert.equal(reads,1);
  assert.equal(rows.length,mix.inputs.length);
  assert.equal(pairs.length,6);
});

test('the rendered overview shows every output, pair flags and the honest notes',()=>{
  const mix=open(interviewMix());
  for (const item of [...mix.inputs,...mix.buses]) item.alias='Same <img>';
  const t=translator('en',{...messages,...signalMessages});
  const before=structuredClone(mix);
  const {summary,html}=listenerAllComparison({mix,t},{},false);
  assert.match(summary,/Differing across listeners 3 \/ 5/);
  assert.match(summary,/With warnings 1/); // in4 carries listenerRisk on A1/A2
  assert.deepEqual([...html.matchAll(/data-listener-all-pair="(bus\.A\d:bus\.A\d)"/g)].map(m=>m[1]),
    ['bus.A1:bus.A2','bus.A1:bus.A3','bus.A1:bus.A4','bus.A2:bus.A3','bus.A2:bus.A4','bus.A3:bus.A4']);
  assert.match(html,/data-listener-all-pair="bus\.A3:bus\.A4"[^<]*· 2 [^<]*Exclusion only/);
  assert.match(html,/data-listener-all="in2"[\s\S]*Exclude self/);
  assert.match(html,/data-listener-all="in4"[\s\S]*Return not isolated/);
  assert.match(html,/data-listener-all="in4"[\s\S]*Exclude entire OBS return/);
  assert.match(html,/data-listener-preview data-id="in1"/);
  assert.match(html,/Sound at the receiver is unverified/);
  assert.match(html,/Guest previews exclude self/);
  assert.doesNotMatch(html,/<img>|<b>Guest/);
  assert.deepEqual(mix,before);
});

test('the differences-only filter keeps varied and warned rows only',()=>{
  const mix=open(interviewMix());
  const {html}=listenerAllComparison({mix,t:key=>key},{},true);
  assert.deepEqual([...html.matchAll(/data-listener-all="(in\d)"/g)].map(m=>m[1]),['in2','in3','in4']);
  assert.doesNotMatch(html,/data-listener-all="in[15]"/);
  // A missing device warns every row, so the filter keeps them all.
  assert.equal(listenerAllComparison({mix,t:key=>key},{error:'missingDevice'},true)
    .html.match(/data-listener-all="in\d"/g).length,5);
});

test('non-trial outputs render as unverifiable, never as isolated',()=>{
  const mix=open(studioMix(5,4));
  mix.inputs[2].target='a:42:3'; mix.inputs[3].target='l:'+'d'.repeat(64);
  const {html}=listenerAllComparison({mix,t:key=>key},{},false);
  assert.match(html,/listenerUnverified/);
  assert.match(html,/listenerWhole/);
  assert.match(html,/listenerUnknown/);
  assert.doesNotMatch(html,/a:42:3|[a-f]{64}|listenerSelf|listenerReturn/);
  assert.ok(compareAllListeners(mix).exclusions.every(col=>col.excluded.length===0));
});

test('new overview strings stay aligned in English and Simplified Chinese',()=>{
  for (const key of ['listenerAll','listenerAllChanged','listenerExclusionOnly','listenerAllMatch'])
    assert.equal(listenerMessages[key].length,2,key);
  assert.equal(translator('en',signalMessages)('listenerAll'),'All listeners');
  assert.equal(translator('zh',signalMessages)('listenerAll'),'全部听众');
  assert.equal(translator('en',signalMessages)('listenerExclusionOnly'),'Exclusion only');
  assert.equal(translator('zh',signalMessages)('listenerExclusionOnly'),'仅隔离差异');
});
