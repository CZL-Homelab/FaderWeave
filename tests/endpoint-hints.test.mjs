// SPDX-License-Identifier: AGPL-3.0-only
import assert from 'node:assert/strict';
import { test } from 'node:test';
import { endpointHints } from '../apps/studio/view.mjs';
import { name } from '../apps/console/ui.mjs';

test('Windows receiver names are escaped, display-only, and never inferred from a bus number',()=>{
  const output={key:'o:1',title:'CABLE-A Input (Example)'};
  const mic={key:'i:2',title:'CABLE-A Output (Example)'};
  const mixer={key:'o:3',title:'Voicemeeter In 1 (Example)'};
  const other={key:'i:4',title:'Voicemeeter Out B2 (Example)'};
  const items=[output,mic,mixer,other,{key:'i:5',title:'<bad>',preferred:true}];
  const t=key=>key;
  const {hint,reference}=endpointHints(items,t);
  assert.equal(hint(output),'cablePeer · '+mic.title);
  assert.equal(hint(mixer),'mixerPeer');
  assert.equal(hint(mic),'');
  assert.match(reference,/Voicemeeter Out B2/);
  assert.match(reference,/&lt;bad&gt;<\/bdi> · preferred/);
  assert.doesNotMatch(reference,/Voicemeeter In 1|<bad>|value=|<input/);
  assert.equal(endpointHints([...items,{...mic,key:'i:6'}],t).hint(output),'');
  assert.equal(endpointHints([output,other],t).hint(output),'');
  assert.equal(name({local:true,kind:'physicalOutput',alias:'0',src:mixer.title},t),mixer.title);
  assert.equal(name({local:true,kind:'input',alias:'0',src:mic.title},t),'0');
});
