// SPDX-License-Identifier: AGPL-3.0-only
// Local, device-only named group template library. No network or sync paths.
const STORAGE_KEY='fw.studio.templates.v1';
const MAX_TEMPLATES=24;
const MAX_BYTES=512*1024;
const MAX_NAME=36;
const CONTROL=/[\u0000-\u001f\u007f-\u009f\u202a-\u202e\u2066-\u2069]/u;
const encoder=new TextEncoder();
let sequence=0;

const fail=message=>{ throw Error(message); };
const isPlain=value=>value!==null && typeof value==='object' && !Array.isArray(value) &&
  (Object.getPrototypeOf(value)===Object.prototype || Object.getPrototypeOf(value)===null);
const utf8Length=text=>encoder.encode(text).length;
const onlyKeys=(obj,keys)=>isPlain(obj) &&
  Object.keys(obj).length===keys.length && keys.every(key=>Object.hasOwn(obj,key));
const validId=id=>typeof id==='string' && id.length>0 && id.length<=128 && !CONTROL.test(id);

function cleanName(name) {
  if (typeof name!=='string') fail('Template name must be text');
  const clean=name.trim();
  const length=[...clean].length;
  if (!length || length>MAX_NAME || CONTROL.test(clean))
    fail('Template name must be 1-36 characters without control characters');
  return clean;
}

function makeId(entries) {
  const taken=new Set(entries.map(entry=>entry.id));
  for (let attempt=0; attempt<100; attempt++) {
    const random=globalThis.crypto?.randomUUID?.() ??
      `${Date.now().toString(36)}-${Math.random().toString(36).slice(2,10)}`;
    const id=`tpl-${random}-${++sequence}`;
    if (!taken.has(id)) return id;
  }
  fail('Unable to allocate template id');
}

function canonical(validate, data) {
  if (!isPlain(data) || !Object.hasOwn(data,'name')) fail('Invalid template data');
  const name=cleanName(data.name);
  const input={...data,name};
  let result;
  try { result=validate(input); }
  catch (error) {
    if (error instanceof Error) throw error;
    fail(String(error || 'Invalid template'));
  }
  if (!isPlain(result) || typeof result.name!=='string')
    fail('Template validator returned invalid data');
  if (cleanName(result.name)!==name)
    fail('Template validator changed the template name');
  return result;
}

function encode(entries) {
  if (entries.length>MAX_TEMPLATES) fail('Template library limit is 24 templates');
  let text;
  try { text=JSON.stringify(entries); }
  catch { fail('Invalid template library data'); }
  if (utf8Length(text)>MAX_BYTES) fail('Template library size limit is 512 KiB');
  return text;
}

export function templateLibrary(storage,validate) {
  if (!storage || typeof storage.getItem!=='function' || typeof storage.setItem!=='function')
    fail('Template library requires local storage');
  if (typeof validate!=='function') fail('Template validator must be a function');

  function read() {
    const raw=storage.getItem(STORAGE_KEY);
    if (raw===null || raw===undefined) return [];
    if (typeof raw!=='string') fail('Invalid template library storage');
    if (raw.length>MAX_BYTES || utf8Length(raw)>MAX_BYTES) fail('Template library size limit is 512 KiB');
    let parsed;
    try { parsed=JSON.parse(raw); }
    catch { fail('Invalid template library storage'); }
    if (!Array.isArray(parsed) || parsed.length>MAX_TEMPLATES)
      fail('Invalid template library storage');
    const ids=new Set(), names=new Set();
    const entries=parsed.map(entry=>{
      if (!onlyKeys(entry,['id','data']) || !validId(entry.id) || ids.has(entry.id))
        fail('Invalid template library storage');
      const data=canonical(validate,entry.data);
      if (names.has(data.name)) fail('Invalid template library storage: duplicate template name');
      ids.add(entry.id);
      names.add(data.name);
      return {id:entry.id,data};
    });
    return entries;
  }

  function write(entries) {
    const text=encode(entries);
    storage.setItem(STORAGE_KEY,text);
  }

  return {
    list() {
      return read().map(entry=>({id:entry.id,data:entry.data}));
    },
    add(data) {
      const entries=read();
      if (entries.length>=MAX_TEMPLATES) fail('Template library limit is 24 templates');
      const clean=canonical(validate,data);
      if (entries.some(entry=>entry.data.name===clean.name))
        fail('Duplicate template name');
      const id=makeId(entries);
      write([...entries,{id,data:clean}]);
      return id;
    },
    rename(id, name) {
      const entries=read();
      const index=entries.findIndex(entry=>entry.id===id);
      if (index<0) fail('Template not found');
      const updated=canonical(validate,{...entries[index].data,name});
      if (entries.some((entry,i)=>i!==index && entry.data.name===updated.name))
        fail('Duplicate template name');
      entries[index]={id,data:updated};
      write(entries);
      return updated;
    },
    remove(id) {
      const entries=read();
      const index=entries.findIndex(entry=>entry.id===id);
      if (index<0) fail('Template not found');
      entries.splice(index,1);
      write(entries);
    }
  };
}
