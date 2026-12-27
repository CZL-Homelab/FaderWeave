// SPDX-License-Identifier: AGPL-3.0-only
// Passive subset used by settings exports. Build plain records, never document
// nodes. No DTD, namespaces, processing instructions, URLs or entity expansion.
const check = ok => { if (!ok) throw Error('Invalid settings XML'); };
const named = new Map([['lt','<'],['gt','>'],['quot','"'],['apos',"'"],['amp','&']]);
const invalid = /[\u0000-\u0008\u000b\u000c\u000e-\u001f\ud800-\udfff\ufffe\uffff]/u;
function unescapeText(raw) {
  if (!raw.includes('&')) return raw;
  return raw.replace(/&(?:([A-Za-z]{1,4}|#\d{1,7}|#x[\da-fA-F]{1,6});)?/g,(_,key) => {
    check(key);
    if (named.has(key)) return named.get(key);
    check(key.startsWith('#'));
    const code = key.startsWith('#x') ? parseInt(key.slice(2),16) : Number(key.slice(1));
    const char = String.fromCodePoint(code);
    check(!invalid.test(char));
    return char;
  });
}

export function parsePresetXml(source) {
  check(typeof source === 'string' && source.length <= 2 * 1024 * 1024 && !invalid.test(source));
  const data = source.replace(/\r\n?/g,'\n');
  let pos = 0, count = 0;
  const stack = [], name = /[A-Za-z_][A-Za-z0-9_.-]{0,79}/y;
  function take(value) {
    if (!data.startsWith(value,pos)) return false;
    pos += value.length;
    return true;
  }
  function space() {
    const start = pos;
    while (pos < data.length && ' \t\n'.includes(data[pos])) pos++;
    return pos !== start;
  }
  function identifier() {
    name.lastIndex = pos;
    const match = name.exec(data);
    check(match);
    pos = name.lastIndex;
    return match[0];
  }
  function until(end) {
    const start = pos, stop = data.indexOf(end,pos);
    check(stop >= 0);
    pos = stop + end.length;
    return data.slice(start,stop);
  }
  if (take('<?xml')) {
    const header = until('?>');
    check(header.length <= 200 &&
      /^[ \t\n]+version\s*=\s*(?:"1\.0"|'1\.0')(?:\s+encoding\s*=\s*(?:"utf-8"|'utf-8'))?(?:\s+standalone\s*=\s*(?:"(?:yes|no)"|'(?:yes|no)'))?\s*$/i.test(header));
  }
  let root;
  while (pos < data.length) {
    const parent = stack.at(-1);
    if (take('<!--')) {
      const comment = until('-->');
      check(!comment.includes('--') && !comment.endsWith('-'));
    } else if (take('<![CDATA[')) {
      check(parent);
      parent.text += until(']]>');
    } else if (take('</')) {
      check(parent && identifier() === parent.tag);
      space();
      check(take('>'));
      stack.pop();
    } else if (take('<')) {
      check(stack.length < 32 && ++count <= 32768 && (parent || !root));
      const node = {tag:identifier(),attrs:new Map(),children:[],text:''};
      if (parent) parent.children.push(node);
      else root = node;
      for (;;) {
        const separated = space();
        if (take('/>')) break;
        if (take('>')) { stack.push(node); break; }
        check(separated && node.attrs.size < 128);
        const key = identifier();
        check(!node.attrs.has(key) && key !== 'xmlns');
        space();
        check(take('='));
        space();
        const quote = data[pos++];
        check(quote === '"' || quote === "'");
        const raw = until(quote);
        check(!raw.includes('<'));
        node.attrs.set(key,unescapeText(raw.replace(/[\t\n]/g,' ')));
      }
    } else if (!parent) {
      check(space());
    } else {
      const end = data.indexOf('<',pos);
      check(end > pos);
      const raw = data.slice(pos,end);
      check(!raw.includes(']]>'));
      parent.text += unescapeText(raw);
      pos = end;
    }
  }
  check(root && !stack.length);
  return root;
}
