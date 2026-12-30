import type { Page } from '@playwright/test';

/** An FTMS smart trainer with a heart rate strap in it, being pedalled. Follows the ERG target or the slope. */
export async function addFakeTrainer(page: Page): Promise<void> {
  await page.addInitScript(() => {
    const T: any = (window as any).fakeTrainer = { target: null, grade: null, watts: 0, rpm: 0, bpm: 95, pedalling: true, commands: [], writing: false, asked: 0, hadApi: !!(navigator as any).bluetooth };
    const listening: any = {}, chars: any = {};
    const characteristic = (uuid: number) => chars[uuid] ??= Object.assign(new EventTarget(), {
      value: null as any,
      startNotifications: async () => { listening[uuid] = true; },
      writeValueWithResponse: async (data: any) => {
        if (T.writing) throw new DOMException('GATT operation already in progress.', 'NetworkError');
        T.writing = true;
        await new Promise((done) => setTimeout(done, 60));
        T.writing = false;
        const bytes = new DataView(data.buffer ?? data, data.byteOffset ?? 0, data.byteLength);
        T.commands.push(Array.from({ length: bytes.byteLength }, (_, i) => bytes.getUint8(i)));
        if (bytes.getUint8(0) === 0x05) { T.target = bytes.getInt16(1, true); T.grade = null; }
        if (bytes.getUint8(0) === 0x11) { T.grade = bytes.getInt16(3, true) / 100; T.target = null; }
      },
    });
    const services: any = { 0x1826: [0x2AD2, 0x2AD9], 0x180D: [0x2A37] };
    const missing = () => { throw new DOMException('not on this device', 'NotFoundError'); };
    const gatt: any = {
      connected: false,
      connect: async () => { gatt.connected = true; return gatt; },
      disconnect: () => { gatt.connected = false; },
      getPrimaryService: async (service: number) => services[service]
        ? { getCharacteristic: async (uuid: number) => (services[service].includes(uuid) ? characteristic(uuid) : missing()) } : missing(),
    };
    const device: any = Object.assign(new EventTarget(), { name: 'Fake Trainer', id: 'fake', gatt });
    T.drop = () => { gatt.connected = false; device.dispatchEvent(new Event('gattserverdisconnected')); };
    const notify = (uuid: number, value: DataView) => {
      if (!gatt.connected || !listening[uuid]) return;
      characteristic(uuid).value = value;
      characteristic(uuid).dispatchEvent(new Event('characteristicvaluechanged'));
    };
    setInterval(() => {
      const aim = !T.pedalling ? 0 : T.target ?? 180 + 12 * (T.grade ?? 0);
      T.watts += (aim - T.watts) * 0.3; T.rpm += ((T.pedalling ? 88 : 0) - T.rpm) * 0.4; T.bpm += (95 + T.watts / 4 - T.bpm) * 0.03;
      const bike = new DataView(new ArrayBuffer(8));
      bike.setUint16(0, 0x44, true); bike.setUint16(2, 3200, true); bike.setUint16(4, Math.round(T.rpm * 2), true); bike.setInt16(6, Math.round(T.watts), true);
      notify(0x2AD2, bike);
      const heart = new DataView(new ArrayBuffer(2)); heart.setUint8(1, Math.round(T.bpm)); notify(0x2A37, heart);
    }, 500);
    Object.defineProperty(navigator, 'bluetooth', { configurable: true, value: {
      getAvailability: async () => true, requestDevice: async () => { T.asked++; return device; } } });
  });
}
