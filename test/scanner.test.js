import { test } from 'node:test';
import assert from 'node:assert/strict';

import { LineSplitter, parseLine } from '../src/scanner.js';
import { buildPcap } from '../src/pcap.js';

test('frame line', () => {
	const m = parseLine('psdu: 4188 power: -52 lqi: 200 time: 123456 channel: 15');
	assert.equal(m.type, 'frame');
	assert.deepEqual(Array.from(m.psdu), [0x41, 0x88]);
	assert.equal(m.rssi, -52);
	assert.equal(m.lqi, 200);
	assert.equal(m.timeUs, 123456);
	assert.equal(m.channel, 15);
});

test('frame line in the Zephyr sniffer sample format (no channel)', () => {
	const m = parseLine('psdu: 02 power: -32768 lqi: 0 time: 1');
	assert.equal(m.channel, null);
	assert.equal(m.rssi, null);
});

test('replies', () => {
	assert.deepEqual(parseLine('# status channel=20 scan=0 running=1 received=5 dropped=0 overflow=0').status,
		{ channel: 20, scan: 0, running: 1, received: 5, dropped: 0, overflow: 0 });
	assert.equal(parseLine('# error unknown command x').error, 'unknown command x');
	assert.equal(parseLine('# ok channel 15').ok, 'channel 15');
	assert.equal(parseLine('# version rf4ce-scanner 1.0.0').version, 'rf4ce-scanner 1.0.0');
	assert.equal(parseLine('garbage').type, 'unknown');
});

test('line splitter handles chunks and CRLF', () => {
	const s = new LineSplitter();
	const enc = new TextEncoder();
	assert.deepEqual(s.push(enc.encode('# ok sc')), []);
	assert.deepEqual(s.push(enc.encode('an 300\r\n# a\n\n# b')), ['# ok scan 300', '# a']);
	assert.deepEqual(s.push(enc.encode('\n')), ['# b']);
});

test('pcap header and record', () => {
	const pcap = buildPcap([{ psdu: Uint8Array.of(1, 2, 3), wallTimeMs: 1500.25 }]);
	const v = new DataView(pcap.buffer);
	assert.equal(v.getUint32(0, true), 0xa1b2c3d4);
	assert.equal(v.getUint32(20, true), 230);
	assert.equal(v.getUint32(24, true), 1);
	assert.equal(v.getUint32(28, true), 500250);
	assert.equal(v.getUint32(32, true), 3);
	assert.equal(pcap.length, 24 + 16 + 3);
});
