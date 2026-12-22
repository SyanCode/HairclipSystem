// Lance le vrai serveur sur un dossier temporaire et joue le rôle de la barrette et du site.
const { test, before, after } = require('node:test');
const assert = require('node:assert');
const { spawn } = require('node:child_process');
const fs = require('node:fs');
const os = require('node:os');
const path = require('node:path');

const PORT = 7199;
const id = 'aabbccddeeff';
const auth = { Authorization: `Bearer ${'0123456789abcdef'.repeat(2)}`, 'Content-Type': 'application/json' };
const dir = fs.mkdtempSync(path.join(os.tmpdir(), 'hairclip-'));
let server;

const call = async (method, route, body) => {
  const res = await fetch(`http://localhost:${PORT}/api/d/${id}/${route}`, { method, headers: auth, body: body && JSON.stringify(body) });
  return { status: res.status, body: await res.json().catch(() => null) };
};
const hello = (query = '') => call('POST', `hello?mv=3900&v=1${query}`, { fw: '0.17.0' });

before(async () => {
  server = spawn(process.execPath, [path.join(__dirname, '../server/index.js')], { env: { ...process.env, PORT, DATA_DIR: dir }, stdio: 'ignore' });
  for (let i = 0; i < 50; i++) {
    if (await fetch(`http://localhost:${PORT}/`).then(() => true, () => false)) return;
    await new Promise((r) => setTimeout(r, 100));
  }
  throw new Error('le serveur ne démarre pas');
});
after(() => {
  server.kill();
  fs.rmSync(dir, { recursive: true, force: true });
});

test('scène : les nouveaux champs sont gardés, le reste est nettoyé', async () => {
  await hello('&ota=1');
  const put = await call('PUT', 'scene', {
    autoOff: 60,
    slides: [{ fx: 'snow', emoji: { E000: 'x' }, text: { content: 'Noël ❤', size: 4 } }, { fx: 'inconnu', text: { size: 99 } }],
  });
  assert.equal(put.status, 200);
  const { scene } = (await call('GET', 'status')).body;
  assert.equal(scene.autoOff, 60);
  assert.equal(scene.slides[0].fx, 'snow');
  assert.equal(scene.slides[0].text.size, 4);
  assert.equal(scene.slides[0].text.content, 'Noël ❤');
  assert.equal(scene.slides[1].fx, 'none');
  assert.ok(scene.slides[1].text.size <= 4);
});

test('poll : la scène ne part que si elle a changé', async () => {
  const { version } = (await call('GET', 'status')).body;
  assert.ok((await call('GET', `poll?v=${version - 1}`)).body.scene);
});

test('mise à jour : refusée si invalide, sinon transmise une seule fois', async () => {
  const good = { v: '0.18.0', size: 1000, sha256: 'a'.repeat(64) };
  await hello('&ota=1');
  assert.equal((await call('POST', 'update', { ...good, v: '../x' })).status, 400);
  assert.equal((await call('POST', 'update', { ...good, sha256: 'z' })).status, 400);
  assert.equal((await call('POST', 'update', { ...good, size: -1 })).status, 400);
  const { version } = (await call('GET', 'status')).body;
  const waiting = call('GET', `poll?v=${version}&ota=1`);
  await new Promise((r) => setTimeout(r, 200));
  assert.equal((await call('POST', 'update', good)).status, 200);
  const reply = (await waiting).body;
  assert.deepEqual(reply.update, good);
  assert.equal(reply.scene, undefined);
  assert.equal((await call('GET', `poll?v=${version - 1}&ota=1`)).body.update, undefined);
});

test('mauvaise clé refusée', async () => {
  const res = await fetch(`http://localhost:${PORT}/api/d/${id}/status`, { headers: { Authorization: `Bearer ${'f'.repeat(32)}` } });
  assert.equal(res.status, 401);
});
