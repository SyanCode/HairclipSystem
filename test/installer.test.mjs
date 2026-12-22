import { test } from 'node:test';
import assert from 'node:assert';
import { readFileSync } from 'node:fs';

const code = readFileSync(new URL('../public/installer.js', import.meta.url), 'utf8');
const { split } = await import(`data:text/javascript,${encodeURIComponent(code)}`);

test('l’installeur n’écrit jamais sur la clé et les réglages (0x9000-0xE000)', () => {
  const image = new Uint8Array(0x20000);
  image[0] = image[0x10000] = 0xe9;
  const parts = split(image);
  for (const { address, data } of parts) assert.ok(address + data.length <= 0x9000 || address >= 0xe000);
  assert.equal(parts.reduce((n, p) => n + p.data.length, 0), 0x20000 - 0x5000);
  assert.throws(() => split(new Uint8Array(0x20000)));
});
