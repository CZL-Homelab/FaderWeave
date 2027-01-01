// SPDX-License-Identifier: AGPL-3.0-only

// This describes entry points, never an approved source or a device binding.
// A host advertising either entry still needs the same reviewed player slot.
export function describePlayer(data) {
  if (!data || typeof data!=='object' || Object.getPrototypeOf(data)!==Object.prototype ||
      Reflect.ownKeys(data).length!==4) return null;
  const fields=Object.getOwnPropertyDescriptors(data);
  const {kind,id,file,https}=fields;
  if (kind?.value!=='player' || id?.value!=='m:player' ||
      typeof file?.value!=='boolean' || typeof https?.value!=='boolean' ||
      !(file.value || https.value)) return null;
  return Object.freeze({kind:kind.value,id:id.value,file:file.value,https:https.value});
}

// Match the Windows directUrl checks before foreground approval. Return only
// a category. Never include the typed URL or claim anything about the server.
export function directLinkIssue(value) {
  if (typeof value!=='string' || !value) return 'missing';
  if (value.length>2048) return 'length';
  if (!value.startsWith('https://')) return 'scheme';
  if (/[^!-~]|[\\@#]/.test(value)) return 'characters';
  const slash=value.indexOf('/',8);
  const host=value.slice(8,slash<0?undefined:slash);
  if (host.includes(':')) return 'port';
  if (host.length>253 || !host.includes('.') || !host.split('.').every(label=>
    /^[a-z0-9-]{1,63}$/i.test(label) && !label.startsWith('-') && !label.endsWith('-'))) return 'host';
  return slash<0 || slash===value.length-1 ? 'path' : '';
}
