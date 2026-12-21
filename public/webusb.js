// Câble USB depuis un téléphone Android (WebUSB dans Chrome). Le port série du web (Web Serial)
// n'existe que sur ordinateur ; ici on parle directement à l'interface « port série USB » (CDC-ACM)
// de la barrette. Même protocole que HairclipUsb : seul le transport change.
// Sur iPhone, aucun navigateur n'a accès à l'USB : rien à faire de ce côté.
'use strict';

class HairclipWebUsb extends HairclipUsb {
  static supported() {
    return !HairclipUsb.supported() && Boolean(navigator.usb && navigator.usb.requestDevice);
  }

  async connect() {
    this.dev = await navigator.usb.requestDevice({ filters: [{ vendorId: 0x303a }] });
    this.onLog(`USB (téléphone) : ${this.dev.productName || 'barrette'} choisie (PID 0x${this.dev.productId.toString(16)})`);
    await this.dev.open();
    if (!this.dev.configuration) await this.dev.selectConfiguration(1);
    // Interface de commande (classe 2) et interface de données (classe 10) du port série USB.
    const ifaces = this.dev.configuration.interfaces;
    const comm = ifaces.find((i) => i.alternates[0].interfaceClass === 2);
    const data = ifaces.find((i) => i.alternates[0].interfaceClass === 10);
    if (!data) throw new Error('Cette barrette ne présente pas de port série USB.');
    if (comm) await this.dev.claimInterface(comm.interfaceNumber).catch(() => {});
    await this.dev.claimInterface(data.interfaceNumber);
    const eps = data.alternates[0].endpoints;
    this.epIn = eps.find((e) => e.direction === 'in').endpointNumber;
    this.epOut = eps.find((e) => e.direction === 'out').endpointNumber;
    if (comm) {
      const idx = comm.interfaceNumber;
      // 115200 bauds, 8N1, puis DTR levé et RTS bas (RTS levé redémarrerait la carte).
      const coding = new Uint8Array([0x00, 0xc2, 0x01, 0x00, 0, 0, 8]);
      await this.dev.controlTransferOut({ requestType: 'class', recipient: 'interface', request: 0x20, value: 0, index: idx }, coding).catch(() => {});
      await this.dev.controlTransferOut({ requestType: 'class', recipient: 'interface', request: 0x22, value: 0x01, index: idx }).catch(() => {});
    }
    this.port = this.dev;
    this.reader = {
      read: async () => {
        for (;;) {
          const r = await this.dev.transferIn(this.epIn, 4096);
          if (r.status === 'ok' && r.data && r.data.byteLength) {
            return { value: new Uint8Array(r.data.buffer, r.data.byteOffset, r.data.byteLength), done: false };
          }
          if (r.status === 'stall') await this.dev.clearHalt('in', this.epIn);
        }
      },
      cancel: async () => {},
      releaseLock() {},
    };
    this.writer = {
      write: async (bytes) => {
        for (let i = 0; i < bytes.length; i += 16384) await this.dev.transferOut(this.epOut, bytes.slice(i, i + 16384));
      },
      releaseLock() {},
    };
    navigator.usb.addEventListener('disconnect', (e) => {
      if (e.device === this.dev) {
        this.port = null;
        this.onDisconnect();
      }
    });
    this.onLog('USB (téléphone) : port ouvert, demande de l’état…');
    let lastErr;
    for (let i = 0; i < 4; i++) {
      try {
        const st = await this.status(2500);
        this.onLog(`USB (téléphone) : la barrette répond (firmware ${st.fw || '?'})`);
        return st;
      } catch (err) {
        lastErr = err;
        this.onLog(`USB (téléphone) : essai ${i + 1}/4 sans réponse (${err.message})`);
      }
    }
    throw lastErr;
  }

  async close() {
    if (this.dev && this.dev.opened) await this.dev.close().catch(() => {});
    this.port = null;
  }

  get connected() {
    return Boolean(this.dev && this.dev.opened);
  }
}

window.HairclipWebUsb = HairclipWebUsb;
