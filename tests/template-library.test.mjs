// SPDX-License-Identifier: AGPL-3.0-only
import test from 'node:test';
import assert from 'node:assert/strict';
import { templateLibrary } from '../apps/studio/template-library.mjs';

const KEY='fw.studio.templates.v1';
const validate=data=>{
  if (!data || typeof data!=='object' || Array.isArray(data) || typeof data.name!=='string')
    throw Error('Invalid template');
  if ('bad' in data && data.bad) throw Error('Rejected by validator');
  return {...data};
};
function memoryStorage(initial={}) {
  const values=new Map(Object.entries(initial));
  const storage={
    getItem:key=>values.has(key) ? values.get(key) : null,
    setItem:(key,value)=>{
      if (storage.failNext) { storage.failNext=false; throw Error('QuotaExceededError'); }
      values.set(key,String(value));
    },
    raw:key=>values.get(key)
  };
  return storage;
}

test('add, list, rename and remove keep bilingual names and transparent fields', () => {
  const storage=memoryStorage();
  const library=templateLibrary(storage,validate);
  assert.deepEqual(library.list(),[]);
  const id=library.add({name:'  人声 · 伴奏避让  ', nodes:[{id:'n1'}], note:'保留'});
  assert.equal(typeof id,'string');
  assert.ok(id.length>0);
  const [entry]=library.list();
  assert.equal(entry.id,id);
  assert.deepEqual(entry.data,{name:'人声 · 伴奏避让',nodes:[{id:'n1'}],note:'保留'});
  library.rename(id,'  Vocal duck  ');
  assert.deepEqual(library.list(),[{id,data:{name:'Vocal duck',nodes:[{id:'n1'}],note:'保留'}}]);
  library.remove(id);
  assert.deepEqual(library.list(),[]);
  assert.equal(storage.raw(KEY),'[]');
  assert.ok(JSON.parse(storage.raw(KEY)).length===0);
});

test('names trim to 36 characters and duplicates are rejected', () => {
  const storage=memoryStorage();
  const library=templateLibrary(storage,validate);
  const id=library.add({name:'甲'.repeat(36)});
  assert.equal(library.list()[0].data.name,'甲'.repeat(36));
  assert.throws(()=>library.add({name:'甲'.repeat(37)}),/name/i);
  assert.throws(()=>library.add({name:'   '}),/name/i);
  assert.throws(()=>library.add({name:'换\n行'}),/name/i);
  assert.throws(()=>library.add({name:`  ${'甲'.repeat(36)}  `}),/duplicate/i);
  const other=library.add({name:'English name'});
  assert.throws(()=>library.rename(other,'甲'.repeat(36)),/duplicate/i);
  assert.deepEqual(library.list().map(item=>item.id),[id,other]);
});

test('rename validates {...data,name} and unknown ids throw', () => {
  const storage=memoryStorage();
  const calls=[];
  let id;
  const library=templateLibrary(storage,data=>{
    calls.push(data);
    if (data.name==='Reject') throw Error('Rejected by validator');
    return {...data};
  });
  id=library.add({name:'First',kind:'group',settings:{muted:true}});
  assert.deepEqual(calls.at(-1),{name:'First',kind:'group',settings:{muted:true}});
  library.rename(id,'Second');
  assert.deepEqual(calls.at(-1),{name:'Second',kind:'group',settings:{muted:true}});
  assert.deepEqual(library.list()[0].data,{name:'Second',kind:'group',settings:{muted:true}});
  assert.throws(()=>library.rename(id,'Reject'),/Rejected/);
  assert.equal(library.list()[0].data.name,'Second');
  assert.throws(()=>library.rename('missing','Name'),/not found/i);
  assert.throws(()=>library.remove('missing'),/not found/i);
});

test('malformed storage is rejected without being overwritten', () => {
  const samples=[
    '{broken',
    '{}',
    JSON.stringify([{id:'x'}]),
    JSON.stringify([{id:'',data:{name:'A'}}]),
    JSON.stringify([{id:'x',data:{name:'A'}},{id:'x',data:{name:'B'}}]),
    JSON.stringify([{id:'x',data:{name:'A'}},{id:'y',data:{name:'A'}}]),
    JSON.stringify([{id:'x',data:{name:'A'},extra:true}]),
    JSON.stringify(Array.from({length:25},(_,i)=>({id:`i${i}`,data:{name:`N${i}`}})))
  ];
  for (const raw of samples) {
    const storage=memoryStorage({[KEY]:raw});
    const library=templateLibrary(storage,validate);
    assert.throws(()=>library.list());
    assert.throws(()=>library.add({name:'New'}));
    assert.equal(storage.raw(KEY),raw);
  }
  const storage=memoryStorage({[KEY]:JSON.stringify([{id:'x',data:{name:'A',bad:true}}])});
  const library=templateLibrary(storage,validate);
  assert.throws(()=>library.list(),/Rejected/);
  assert.equal(storage.raw(KEY),JSON.stringify([{id:'x',data:{name:'A',bad:true}}]));
});

test('24-entry and 512 KiB limits preserve old data on overflow', () => {
  const storage=memoryStorage();
  const library=templateLibrary(storage,validate);
  for (let i=0;i<24;i++) library.add({name:`Template ${i}`});
  const full=storage.raw(KEY);
  assert.throws(()=>library.add({name:'One too many'}),/24|limit/i);
  assert.equal(storage.raw(KEY),full);
  assert.equal(library.list().length,24);

  const large=memoryStorage();
  const big=templateLibrary(large,validate);
  const id=big.add({name:'Small'});
  const before=large.raw(KEY);
  assert.throws(()=>big.add({name:'Huge',payload:'x'.repeat(512*1024)}),/512|size/i);
  assert.equal(large.raw(KEY),before);
  assert.deepEqual(big.list().map(item=>item.id),[id]);

  const corrupt=memoryStorage({[KEY]:'[]'+' '.repeat(512*1024)});
  assert.throws(()=>templateLibrary(corrupt,validate).list(),/512|size/i);
  assert.equal(corrupt.raw(KEY),'[]'+' '.repeat(512*1024));
});

test('storage write failures propagate without corrupting old data', () => {
  const storage=memoryStorage();
  const library=templateLibrary(storage,validate);
  const id=library.add({name:'Keep'});
  const before=storage.raw(KEY);
  storage.failNext=true;
  assert.throws(()=>library.add({name:'Lost'}),/Quota/);
  assert.equal(storage.raw(KEY),before);
  storage.failNext=true;
  assert.throws(()=>library.rename(id,'Renamed'),/Quota/);
  assert.equal(storage.raw(KEY),before);
  assert.deepEqual(library.list(),[{id,data:{name:'Keep'}}]);
});

test('validator must return a canonical object with the requested name', () => {
  const storage=memoryStorage();
  const missing=templateLibrary(storage,()=>({ok:true}));
  assert.throws(()=>missing.add({name:'A'}),/validator/i);
  assert.equal(storage.raw(KEY),undefined);
  const changed=templateLibrary(storage,data=>({...data,name:'Other'}));
  assert.throws(()=>changed.add({name:'A'}),/name/i);
  const none=templateLibrary(storage,()=>null);
  assert.throws(()=>none.add({name:'A'}),/validator/i);
  assert.throws(()=>templateLibrary(storage,null),/validator/i);
});

test('ids are unique and list results are detached from storage', () => {
  const storage=memoryStorage();
  const library=templateLibrary(storage,validate);
  const first=library.add({name:'A',nested:{items:[1]}});
  const second=library.add({name:'B'});
  assert.notEqual(first,second);
  const listed=library.list();
  listed[0].data.name='Mutated';
  listed[0].data.nested.items.push(2);
  listed.push({id:'fake',data:{name:'Fake'}});
  assert.deepEqual(library.list(),[
    {id:first,data:{name:'A',nested:{items:[1]}}},
    {id:second,data:{name:'B'}}
  ]);
});
