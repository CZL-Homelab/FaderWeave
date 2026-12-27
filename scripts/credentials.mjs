// SPDX-License-Identifier: AGPL-3.0-only
// Local publication checks for text files. Return reasons only. Never send a
// candidate credential to a network service or print the matching value.
export const credentialPatterns = [
  ['private key', /-----BEGIN (?:[A-Z0-9 ]+ )?(?:PRIVATE KEY|PRIVATE KEY BLOCK)-----/],
  ['possible access token', /\b(?:gh[pousr]_|github_pat_|sk-[a-z]*-?|AKIA|xox[baprs]-)[A-Za-z0-9_-]{16,}/],
  ['literal bearer value', /\bBearer[ \t]+[A-Za-z0-9_.-]{18,}/i],
  ['literal basic authorization', /\bauthorization["']?\s*[:=]\s*["']?Basic[ \t]+[A-Za-z0-9+/]{8,}={0,2}(?=[\s'"]|$)/i],
  ['local launch link', /127\.0\.0\.1:\d+\/#[-_\w]{20}/],
  ['URL with credentials', /\b[a-z][a-z0-9+.-]{1,24}:\/\/[^\s/:@]+:[^\s/@]+@/i],
  ['literal database password', /(?:^|;)[ \t]*(?:Password|Pwd)[ \t]*=[ \t]*[^; \t\r\n$]{5,}/im],
  ['literal key assignment', /\b(?:api[_-]?key|client[_-]?secret|access[_-]?token)["']?\s*[:=]\s*["'][-_a-z0-9+/=]{16,}["']/i]
];
