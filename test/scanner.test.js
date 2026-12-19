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

test('target mode lines', () => {
	const tx = parseLine('# tx 41880102 err=-42');
	assert.deepEqual(Array.from(tx.tx.psdu), [0x41, 0x88, 0x01, 0x02]);
	assert.equal(tx.tx.err, -42);
	const paired = parseLine('# target paired controller=88:77:66:55:44:33:22:11 target=f4:ce:36:c3:11:22:33:44 short=0x0001 pan=0x1a2b secured=1 verified=0 key=00112233445566778899aabbccddeeff');
	assert.equal(paired.target.event, 'paired');
	assert.equal(paired.target.fields.key, '00112233445566778899aabbccddeeff');
	assert.equal(paired.target.fields.controller, '88:77:66:55:44:33:22:11');
	const state = parseLine('# target on=1 channel=15 pan=0x1a2b short=0x0000 ieee=f4:ce:36:c3:11:22:33:44 pairing=42');
	assert.equal(state.target.event, 'state');
	assert.equal(state.target.fields.pairing, '42');
});

test('hid lines', () => {
	const sent = parseLine('# hid report=012000140000000000 err=0');
	assert.deepEqual(Array.from(sent.hid.report), [1, 0x20, 0, 0x14, 0, 0, 0, 0, 0]);
	assert.equal(sent.hid.err, 0);
	assert.deepEqual(parseLine('# hid enabled=0').hid, { enabled: 0 });
});

test('sweep lines', () => {
	const step = parseLine('# target sweep step=2 of=11 name=zid-only');
	assert.equal(step.target.event, 'sweep');
	assert.deepEqual(step.target.flags, []);
	assert.equal(step.target.fields.name, 'zid-only');
	const hit = parseLine('# target sweep hit step=1 name=zrc10-only');
	assert.deepEqual(hit.target.flags, ['hit']);
	assert.deepEqual(parseLine('# target sweep done').target.flags, ['done']);
	assert.equal(parseLine('# target round end requests=30').target.fields.requests, '30');
});

test('timing line', () => {
	const tm = parseLine('# target timing rsp=0 first=100 gap=20 tries=16 retry=10 alloc=auto seeds=long,short seedack=off seedhop=on power=-15');
	assert.equal(tm.target.fields.power, '-15');
	assert.equal(tm.target.fields.seeds, 'long,short');
	assert.equal(tm.target.fields.seedack, 'off');
	assert.equal(tm.target.event, 'timing');
	assert.equal(tm.target.fields.first, '100');
	assert.equal(tm.target.fields.alloc, 'auto');
	assert.equal(parseLine('# target channel=20 seed=1').target.fields.channel, '20');
});
