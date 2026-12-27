// SPDX-License-Identifier: AGPL-3.0-only
import { test } from 'node:test';
import assert from 'node:assert/strict';
import { credentialPatterns } from '../scripts/credentials.mjs';

const flagged = text => credentialPatterns.some(([, pattern]) => pattern.test(text));
test('Publication checks catch generic secrets using synthetic in-memory samples', () => {
  const sample = 'X'.repeat(32);
  for (const text of [
    'Authorization: Basic ' + sample, 'Authorization: Bearer ' + sample,
    'postgresql://example:' + sample + '@db.invalid/test',
    'Server=example.invalid;Pwd=' + sample, 'apiKey="' + sample + '"',
    '-----BEGIN ' + 'OPENSSH PRIVATE KEY-----', '-----BEGIN ' + 'PGP PRIVATE KEY BLOCK-----',
    'http://127.0.0.1:1234/#' + sample
  ]) assert.ok(flagged(text));
});

test('Ordinary docs, environment references and public URLs are allowed', () => {
  for (const text of ['https://example.org/docs', 'Authorization: Bearer <redacted>',
    'Basic authorization', 'client_secret = process.env.TEST_VALUE', 'Pwd=$DB_PASSWORD',
    '-----BEGIN PUBLIC KEY-----']) assert.equal(flagged(text), false);
});
