// Liaison USB avec la barrette (Web Serial : Chrome ou Edge sur ordinateur).
// Une commande JSON par ligne ; la barrette répond par des lignes « @{...} ».
'use strict';

const USB_BLOCK = 16384; // taille des blocs confirmés par la barrette

async function sha256Hex(bytes) {
  const digest = new Uint8Array(await crypto.subtle.digest('SHA-256', bytes));
  return Array.from(digest, (b) => b.toString(16).padStart(2, '0')).join('');
}

class HairclipUsb {
  static supported() {
    return Boolean(navigator.serial && navigator.serial.requestPort);
  }

  constructor() {
    this.port = null;
    this.reader = null;
    this.writer = null;
    this.buf = new Uint8Array(0);
    this.pending = null;
    this.queue = Promise.resolve(); // une commande à la fois
    this.onDisconnect = () => {};
    this.onLog = () => {}; // étapes et lignes inattendues, pour le journal du site
  }

  // known : port déjà autorisé lors d'une visite précédente (sinon le navigateur demande de choisir).
  async connect(known) {
    // 0x303a : identifiant USB d'Espressif (ESP32-S3).
    this.port = known || await navigator.serial.requestPort({ filters: [{ usbVendorId: 0x303a }] });
    const info = this.port.getInfo();
    this.onLog(`USB : port choisi (VID 0x${(info.usbVendorId || 0).toString(16)}, PID 0x${(info.usbProductId || 0).toString(16)})`);
    try {
      await this.port.open({ baudRate: 115200, bufferSize: 65536 });
    } catch (err) {
      this.onLog(`USB : ouverture impossible (${err.message}). Un autre onglet ou logiciel utilise peut-être le port.`);
      throw err;
    }
    this.onLog('USB : port ouvert, demande de l’état…');
    // RTS levé + DTR baissé redémarre l'ESP32-S3 : on garde RTS bas, à l'ouverture comme à la fermeture.
    await this.port.setSignals({ requestToSend: false, dataTerminalReady: true }).catch(() => {});
    this.reader = this.port.readable.getReader();
    this.writer = this.port.writable.getWriter();
    navigator.serial.addEventListener('disconnect', (e) => {
      if (e.target === this.port) this.onDisconnect();
    });
    window.addEventListener('pagehide', () => this.close());
    // Si la barrette vient de redémarrer, elle met une seconde à écouter : on redemande.
    let lastErr;
    for (let i = 0; i < 4; i++) {
      try {
        const st = await this.status(2500);
        this.onLog(`USB : la barrette répond (firmware ${st.fw || '?'})`);
        return st;
      } catch (err) {
        lastErr = err;
        this.onLog(`USB : essai ${i + 1}/4 sans réponse (${err.message})`);
      }
    }
    if (this.noise) this.onLog('USB : la barrette envoie des données mais pas les réponses attendues : firmware trop ancien, ou carte en mode flash (écran noir).');
    else this.onLog('USB : aucune donnée reçue. Câble de charge seulement, firmware trop ancien, ou carte figée : appuie sur RST.');
    throw lastErr;
  }

  async close() {
    if (!this.port) return;
    const port = this.port;
    this.port = null;
    try {
      await port.setSignals({ requestToSend: false, dataTerminalReady: false });
      await this.reader.cancel().catch(() => {});
      this.reader.releaseLock();
      this.writer.releaseLock();
      await port.close();
    } catch {}
  }

  get connected() {
    return Boolean(this.port && this.port.readable);
  }

  async fill(timeout) {
    if (!this.pending) this.pending = this.reader.read();
    const timer = new Promise((_, reject) =>
      setTimeout(() => reject(new Error('La barrette ne répond pas en USB.')), timeout));
    const { value, done } = await Promise.race([this.pending, timer]);
    this.pending = null;
    if (done) throw new Error('Barrette débranchée.');
    const merged = new Uint8Array(this.buf.length + value.length);
    merged.set(this.buf);
    merged.set(value, this.buf.length);
    this.buf = merged;
  }

  // Prochaine réponse de la barrette ; le reste de la ligne série est ignoré.
  async readMessage(timeout = 10000) {
    for (;;) {
      const nl = this.buf.indexOf(10);
      if (nl >= 0) {
        const line = new TextDecoder().decode(this.buf.subarray(0, nl)).trim();
        this.buf = this.buf.slice(nl + 1);
        // Une réponse commence par « @{ ». Si le « @ » s'est perdu en route, on la reconnaît quand même.
        const at = line.indexOf('@{');
        const start = at >= 0 ? at + 1 : line.startsWith('{"') && line.includes('"op"') ? 0 : -1;
        if (start >= 0) {
          try {
            return JSON.parse(line.slice(start));
          } catch {
            this.onLog('USB : réponse illisible (octets perdus sur le câble)');
            continue;
          }
        }
        // Ligne inattendue : texte de démarrage, mode flash, ancien firmware… on la garde au journal.
        if (line && (this.noise = (this.noise || 0) + 1) <= 20) this.onLog(`USB reçu : ${line.slice(0, 160)}`);
        continue;
      }
      await this.fill(timeout);
    }
  }

  async readBytes(n, onProgress) {
    while (this.buf.length < n) {
      await this.fill(10000);
      if (onProgress) onProgress(Math.min(1, this.buf.length / n));
    }
    const out = this.buf.slice(0, n);
    this.buf = this.buf.slice(n);
    return out;
  }

  async expect(op, timeout) {
    for (;;) {
      const msg = await this.readMessage(timeout);
      if (msg.ok === false) throw new Error(msg.error || 'Erreur de la barrette.');
      if (msg.op === op) return msg;
    }
  }

  send(obj) {
    return this.writer.write(new TextEncoder().encode(`${JSON.stringify(obj)}\n`));
  }

  // Les commandes passent l'une après l'autre : deux réponses ne se mélangent jamais.
  run(task) {
    const next = this.queue.then(task, task);
    this.queue = next.catch(() => {});
    return next;
  }

  status(timeout = 10000) {
    return this.run(async () => {
      await this.send({ op: 'status', now: Math.floor(Date.now() / 1000) }); // met la barrette à l'heure
      return this.expect('status', timeout);
    });
  }

  // Le média est vérifié par son empreinte : en cas d'octets perdus, on le redemande.
  async getAsset(hash) {
    for (let attempt = 0; ; attempt++) {
      const bytes = await this.run(async () => {
        await this.send({ op: 'get', hash });
        const head = await this.expect('get');
        return this.readBytes(head.size);
      });
      if (await sha256Hex(bytes) === hash) return bytes.buffer;
      if (attempt >= 2) throw new Error('Média abîmé pendant le transfert USB.');
      this.buf = new Uint8Array(0);
      await new Promise((r) => setTimeout(r, 300));
    }
  }

  // Commande simple : une ligne, une réponse du même nom.
  command(msg, timeout) {
    return this.run(async () => {
      await this.send(msg);
      return this.expect(msg.op, timeout);
    });
  }

  putAsset(bytes, onProgress) {
    return this.putBytes({ op: 'asset' }, bytes, onProgress);
  }

  // Nouveau firmware : la barrette vérifie l'empreinte, répond, puis redémarre.
  putFirmware(bytes, sha256, onProgress) {
    return this.putBytes({ op: 'ota', sha256 }, bytes, onProgress);
  }

  putBytes(msg, bytes, onProgress) {
    return this.run(async () => {
      await this.send({ ...msg, size: bytes.length });
      await this.expect('ready');
      let acked = 0;
      for (let sent = 0; sent < bytes.length; sent += USB_BLOCK) {
        await this.writer.write(bytes.subarray(sent, Math.min(bytes.length, sent + USB_BLOCK)));
        // Attend l'accusé de ce bloc : la barrette écrit en flash au fur et à mesure.
        while (acked < Math.min(bytes.length, sent + USB_BLOCK)) {
          const reply = await this.readMessage(15000);
          if (reply.ok === false) throw new Error(reply.error);
          if (reply.op === 'ack') acked = reply.got;
        }
        if (onProgress) onProgress(acked / bytes.length);
      }
      return this.expect(msg.op, 20000);
    });
  }

  putScene(scene) {
    return this.run(async () => {
      const body = new TextEncoder().encode(JSON.stringify(scene));
      await this.send({ op: 'scene', size: body.length });
      await this.expect('ready');
      await this.writer.write(body);
      return this.expect('scene', 15000);
    });
  }
}

window.HairclipUsb = HairclipUsb;
