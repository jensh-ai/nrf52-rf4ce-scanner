import { test } from 'node:test';
import assert from 'node:assert/strict';

import { WebUsbDevice, WebUsbCdcStream, WebUsbVendorStream } from '../src/transport/webusb.js';

// Minimal USBDevice stand-in: CDC (interfaces 0/1), HID (2), vendor (3).
function fakeDevice({ vendor = true } = {}) {
	const bulk = (n) => [
		{ endpointNumber: n, direction: 'in', type: 'bulk', packetSize: 64 },
		{ endpointNumber: n, direction: 'out', type: 'bulk', packetSize: 64 },
	];
	const interfaces = [
		{ interfaceNumber: 0, alternates: [{ interfaceClass: 0x02, endpoints: [] }] },
		{ interfaceNumber: 1, alternates: [{ interfaceClass: 0x0a, endpoints: bulk(2) }] },
		{ interfaceNumber: 2, alternates: [{ interfaceClass: 0x03, endpoints: [] }] },
	];
	if (vendor) {
		interfaces.push({ interfaceNumber: 3, alternates: [{ interfaceClass: 0xff, endpoints: bulk(4) }] });
	}
	const log = [];
	const incoming = [new TextEncoder().encode('# version rf4ce-scanner 1.8.0\n')];
	const device = {
		opened: false,
		configuration: { interfaces },
		configurations: [{ interfaces }],
		log,
		async open() { this.opened = true; },
		async close() { this.opened = false; log.push('close'); },
		async selectConfiguration() {},
		async claimInterface(n) { log.push(`claim ${n}`); },
		async controlTransferOut(setup) { log.push(`ctrl ${setup.requestType} ${setup.request} ${setup.value} ${setup.index}`); return { status: 'ok' }; },
		async transferOut(ep, data) { log.push(`out ${ep} ${new TextDecoder().decode(data)}`); return { status: 'ok' }; },
		async transferIn(ep) {
			if (!this.opened) {
				throw new Error('closed');
			}
			const data = incoming.shift();
			if (!data) {
				await new Promise((r) => setTimeout(r, 5));
				return { status: 'ok', data: new DataView(new ArrayBuffer(0)) };
			}
			log.push(`in ${ep}`);
			return { status: 'ok', data: new DataView(data.buffer) };
		},
	};
	return device;
}

test('the vendor interface is preferred and opened with the vendor request', async () => {
	const device = fakeDevice();
	const usb = new WebUsbDevice(device);
	assert.equal(usb.hasVendorLink(), true);
	const stream = usb.stream();
	assert.ok(stream instanceof WebUsbVendorStream);

	const received = [];
	stream.addEventListener('data', (e) => received.push(new TextDecoder().decode(e.detail)));
	await stream.open();
	await stream.write(new TextEncoder().encode('status\n'));
	await new Promise((r) => setTimeout(r, 20));
	await stream.close();

	assert.deepEqual(device.log.filter((l) => !l.startsWith('in')), [
		'claim 3',
		'ctrl vendor 1 1 3',
		'out 4 status\n',
		'ctrl vendor 1 0 3',
		'close',
	]);
	assert.ok(device.log.includes('in 4'));
	assert.equal(received.join(''), '# version rf4ce-scanner 1.8.0\n');
});

test('without a vendor interface the CDC stream is used (older firmware)', () => {
	const usb = new WebUsbDevice(fakeDevice({ vendor: false }));
	assert.equal(usb.hasVendorLink(), false);
	assert.ok(usb.stream() instanceof WebUsbCdcStream);
});
