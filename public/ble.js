// Liaison Bluetooth avec la barrette (Web Bluetooth : Chrome ou Edge sur ordinateur et Android ;
// sur iPhone, l'appli Bluefy). Même protocole que le câble USB, transporté par le service
// « UART » BLE : on réutilise donc tout HairclipUsb, seul le transport change.
'use strict';

const BLE_SERVICE = '6e400001-b5a3-f393-e0a9-e50e24dcca9e';
const BLE_RX = '6e400002-b5a3-f393-e0a9-e50e24dcca9e'; // on écrit ici
const BLE_TX = '6e400003-b5a3-f393-e0a9-e50e24dcca9e'; // la barrette notifie ici

class HairclipBle extends HairclipUsb {
  static supported() {
    return Boolean(navigator.bluetooth && navigator.bluetooth.requestDevice);
  }

  constructor() {
    super();
    this.device = null;
    this.chunks = [];
    this.wake = null;
    this.chunk = 180;
  }

  async connect(token = '') {
    this.device = await navigator.bluetooth.requestDevice({
      filters: [{ services: [BLE_SERVICE] }, { namePrefix: 'Hairclip' }],
      optionalServices: [BLE_SERVICE],
    });
    this.onLog(`Bluetooth : ${this.device.name || 'barrette'} choisie, connexion…`);
    this.device.addEventListener('gattserverdisconnected', () => {
      this.onLog('Bluetooth : déconnectée');
      this.port = null;
      this.onDisconnect();
    });
    const server = await this.device.gatt.connect();
    const svc = await server.getPrimaryService(BLE_SERVICE);
    this.rx = await svc.getCharacteristic(BLE_RX);
    const tx = await svc.getCharacteristic(BLE_TX);
    tx.addEventListener('characteristicvaluechanged', (e) => {
      const v = e.target.value;
      this.chunks.push(new Uint8Array(v.buffer.slice(v.byteOffset, v.byteOffset + v.byteLength)));
      if (this.wake) this.wake();
    });
    await tx.startNotifications();
    this.port = this.device; // « connecté » pour la classe USB

    // Le lecteur et l'écrivain imitent ceux d'un port série.
    this.reader = {
      read: () =>
        new Promise((resolve) => {
          const take = () => resolve({ value: this.chunks.shift(), done: false });
          if (this.chunks.length) take();
          else this.wake = () => { this.wake = null; take(); };
        }),
      cancel: async () => {},
      releaseLock() {},
    };
    this.writer = {
      // Écritures confirmées : la barrette ralentit le téléphone si elle n'arrive pas à suivre.
      write: async (bytes) => {
        for (let i = 0; i < bytes.length; i += this.chunk) await this.rx.writeValueWithResponse(bytes.slice(i, i + this.chunk));
      },
      releaseLock() {},
    };

    // Autorisation : la clé si ce téléphone est déjà associé, sinon un appui sur BOOT.
    this.onLog(token ? 'Bluetooth : connexion avec la clé de la barrette…' : 'Bluetooth : appuie sur BOOT sur la barrette pour accepter ce téléphone.');
    await this.run(async () => {
      await this.send({ op: 'auth', token });
      return this.expect('auth', 25000);
    });
    const st = await this.status(5000);
    this.onLog(`Bluetooth : la barrette répond (firmware ${st.fw || '?'})`);
    return st;
  }

  async close() {
    if (this.device && this.device.gatt.connected) this.device.gatt.disconnect();
    this.port = null;
  }

  get connected() {
    return Boolean(this.device && this.device.gatt.connected);
  }

  async fill(timeout) {
    if (!this.pending) this.pending = this.reader.read();
    const timer = new Promise((_, reject) => setTimeout(() => reject(new Error('La barrette ne répond pas en Bluetooth.')), timeout));
    const { value } = await Promise.race([this.pending, timer]);
    this.pending = null;
    const merged = new Uint8Array(this.buf.length + value.length);
    merged.set(this.buf);
    merged.set(value, this.buf.length);
    this.buf = merged;
  }
}

window.HairclipBle = HairclipBle;
