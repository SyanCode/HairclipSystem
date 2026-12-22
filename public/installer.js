// Installe le firmware par câble, depuis le navigateur (Web Serial), avec esptool-js d'Espressif.
// Le firmware vient de la branche « firmware » du dépôt GitHub, déposé là par la CI.
const SOURCE = 'https://raw.githubusercontent.com/SyanCode/HairclipSystem/firmware';
// Morceaux de l'image complète à écrire. La zone 0x9000-0xE000 est sautée : elle contient la clé de la
// barrette, ses réseaux Wi-Fi et ses réglages.
export const PARTS = [[0x0, 0x9000], [0xe000, 0x10000], [0x10000, Infinity]];

export function split(image) {
  if (image.length <= 0x10000 || image[0] !== 0xe9 || image[0x10000] !== 0xe9) throw new Error('Fichier de firmware inattendu, réessaie plus tard.');
  return PARTS.map(([from, to]) => ({ address: from, data: image.slice(from, Math.min(to, image.length)) }));
}

const $ = (id) => document.getElementById(id);
const say = (text, bad = false) => {
  $('msg').textContent = text;
  $('msg').classList.toggle('error', bad);
};
const log = (text) => { $('log').textContent += text; };

async function install() {
  let transport;
  $('install').disabled = true;
  $('done').hidden = true;
  $('log').textContent = '';
  try {
    // Le choix du port d'abord : le navigateur ne l'accepte que juste après un clic.
    const port = await navigator.serial.requestPort({ filters: [{ usbVendorId: 0x303a }] });
    say('Téléchargement…');
    const [{ ESPLoader, Transport }, latest] = await Promise.all([
      import('/vendor/esptool.js'),
      fetch(`${SOURCE}/latest.json`, { cache: 'no-cache' }).then((r) => (r.ok ? r.json() : Promise.reject(new Error('Firmware introuvable, réessaie plus tard.')))),
    ]);
    const res = await fetch(`${SOURCE}/full-${latest.version}.bin`);
    if (!res.ok) throw new Error('Firmware introuvable, réessaie plus tard.');
    const parts = split(new Uint8Array(await res.arrayBuffer()));

    say('Connexion à la carte…');
    transport = new Transport(port, false);
    const loader = new ESPLoader({
      transport,
      baudrate: 921600,
      terminal: { clean() {}, write: log, writeLine: (t) => log(`${t}\n`) },
    });
    const chip = await loader.main();
    if (!/S3/.test(chip)) throw new Error(`Cette carte est une ${chip}, il faut une ESP32-S3 (LilyGO T-Display-S3).`);

    const total = parts.reduce((n, p) => n + p.data.length, 0);
    $('progress').hidden = false;
    if ($('erase').checked) say('Effacement, puis installation…');
    await loader.writeFlash({
      fileArray: parts,
      flashMode: 'keep',
      flashFreq: 'keep',
      flashSize: 'keep',
      eraseAll: $('erase').checked,
      compress: true,
      reportProgress: (i, written, size) => {
        const before = parts.slice(0, i).reduce((n, p) => n + p.data.length, 0);
        const p = (before + (written / size) * parts[i].data.length) / total;
        $('progressBar').style.transform = `scaleX(${p})`;
        say(`Installation de la ${latest.version} : ${Math.round(p * 100)} %. Ne débranche pas.`);
      },
    });
    await loader.after('hard_reset').catch(() => {});
    say('C’est installé. Appuie sur RST si l’écran reste noir.');
    $('done').hidden = false;
  } catch (err) {
    log(`\n${err.stack || err}\n`);
    if (err.name === 'NotFoundError') say('');
    else if (/connect|sync|timeout|open/i.test(err.message)) say('La carte ne répond pas. Refais l’étape 2, ferme les autres onglets qui l’utilisent, puis réessaie.', true);
    else say(err.message, true);
  } finally {
    if (transport) await transport.disconnect().catch(() => {});
    $('progress').hidden = true;
    $('install').disabled = false;
  }
}

if (typeof document !== 'undefined') {
  const ok = Boolean(navigator.serial);
  $('unsupported').hidden = ok;
  $('install').disabled = !ok;
  $('install').addEventListener('click', install);
}
