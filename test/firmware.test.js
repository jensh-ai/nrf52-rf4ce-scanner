// Runs the firmware's RF4CE target code (target.c, ccm.c, mac.c) on the host
// through test/firmware/harness and checks it against the independent
// JavaScript decoders and OpenSSL. Skipped if the harness cannot be built
// (needs gcc and OpenSSL headers).

import { test } from 'node:test';
import assert from 'node:assert/strict';
import { execFileSync, spawnSync } from 'node:child_process';
import { fileURLToPath } from 'node:url';

import { decodeFrame } from '../src/protocol/decoder.js';
import { SecurityContext, parseEui64 } from '../src/protocol/security.js';
import { concatBytes, fromHex, toHex } from '../src/util/bytes.js';
import { CONTROLLER, macData, nwkHeader, pairRequest, encryptNwk } from './helpers.js';

const dir = fileURLToPath(new URL('./firmware/', import.meta.url));
// Skip only if the tools are missing; a compile error must fail the tests.
const haveTools = spawnSync('sh', ['-c', 'command -v gcc && echo "#include <openssl/evp.h>" | gcc -E -x c - >/dev/null']).status === 0;
let built = false;
if (haveTools) {
	execFileSync('sh', [dir + 'build.sh'], { stdio: 'pipe' });
	built = true;
}

function run(lines) {
	const r = spawnSync(dir + 'harness', { input: lines.join('\n') + '\n', encoding: 'utf8' });
	return r.stdout.trim().split('\n');
}

const CONTROLLER_PAN = 0xabcd;

function discoveryRequest() {
	// MAC: broadcast to PAN 0xffff, from the controller's long address in its PAN.
	const fcf = 0x0001 | (2 << 10) | (3 << 14);
	const nwk = concatBytes([
		nwkHeader({ type: 2 }),
		Uint8Array.of(0x01, 0x0c, 0x03, 0x00),
		new TextEncoder().encode('SAMSUNG'),
		Uint8Array.of(0x12, 0x01, 0x01, 0x09),
	]);
	return concatBytes([
		Uint8Array.of(fcf & 0xff, fcf >> 8, 0x10, 0xff, 0xff, 0xff, 0xff, CONTROLLER_PAN & 0xff, CONTROLLER_PAN >> 8),
		CONTROLLER,
		nwk,
	]);
}

function txFrames(out) {
	return out.filter((l) => l.startsWith('# tx ')).map((l) => fromHex(l.split(' ')[2]));
}

test('firmware target mode pairs, derives the key and answers secured', { skip: !built && 'gcc or OpenSSL headers missing' }, async () => {
	const status = run(['on 15', 'status']).find((l) => l.startsWith('# target on='));
	const ieeeText = /ieee=([0-9a-f:]+)/.exec(status)[1];
	const pan = Number(/pan=(0x[0-9a-f]+)/.exec(status)[1]);
	const target = parseEui64(ieeeText);

	const security = new SecurityContext();
	const disc = discoveryRequest();
	const pair = macData(CONTROLLER, target, pairRequest(2), { pan });
	let out = run(['on 15', 'pair 60', `rx ${toHex(disc)}`, `rx ${toHex(pair)}`]);

	// Discovery response, then pair response and 3 key seeds.
	const tx = txFrames(out);
	assert.equal(tx.length, 5, out.join('\n'));
	const rsp = await decodeFrame({ psdu: tx[0] }, security);
	assert.equal(rsp.command.name, 'Discovery response');
	assert.equal(rsp.mac.dst.text, '88:77:66:55:44:33:22:11');
	assert.equal(rsp.mac.dstPan, CONTROLLER_PAN);
	assert.equal(rsp.command.fields.vendor, 'Samsung');
	assert.deepEqual(rsp.command.fields.deviceTypes, ['Set-top box']);
	assert.deepEqual(rsp.command.fields.profiles, ['ZRC 1.0']);
	assert.equal(rsp.command.fields.node.target, true);

	// The JS observer sees pair request, pair response and seeds like a sniffer would.
	await decodeFrame({ psdu: pair }, security);
	for (const psdu of tx.slice(1)) {
		await decodeFrame({ psdu }, security);
	}
	const paired = out.find((l) => l.startsWith('# target paired'));
	assert.ok(paired, out.join('\n'));
	const key = /key=([0-9a-f]{32})/.exec(paired)[1];
	assert.equal(security.keys.length, 1);
	assert.equal(toHex(security.keys[0].key), key, 'firmware and sniffer derive the same key');

	// Secured ping from the controller (short addresses), then a key press.
	const keyBytes = fromHex(key);
	const ping = macData(0x0001, 0x0000, encryptNwk(keyBytes, nwkHeader({ type: 2, security: true, counter: 100 }),
		Uint8Array.of(0x07, 0x00, 0xde, 0xad, 0xbe, 0xef), CONTROLLER, target), { pan });
	const press = macData(0x0001, 0x0000, encryptNwk(keyBytes, nwkHeader({ type: 1, security: true, counter: 101, profile: 1 }),
		Uint8Array.of(0x01, 0x41), CONTROLLER, target), { pan });
	const bad = Uint8Array.from(press);
	bad[bad.length - 1] ^= 1;
	const bad2 = macData(0x0001, 0x0000, encryptNwk(keyBytes, nwkHeader({ type: 1, security: true, counter: 102, profile: 1 }),
		Uint8Array.of(0x01, 0x41), CONTROLLER, target), { pan });
	bad2[bad2.length - 1] ^= 1;

	out = run(['on 15', 'pair 60', `rx ${toHex(disc)}`, `rx ${toHex(pair)}`,
		`rx ${toHex(ping)}`, `rx ${toHex(press)}`, `rx ${toHex(press)}`, `rx ${toHex(bad2)}`]);

	const pong = txFrames(out)[5];
	const decoded = await decodeFrame({ psdu: pong }, security);
	assert.equal(decoded.decrypted, true);
	assert.equal(decoded.command.name, 'Ping response');
	assert.equal(decoded.command.fields.payload, 0xefbeadde);
	assert.ok(out.some((l) => l.startsWith('# target paired') && l.includes('verified=1')));

	const data = out.filter((l) => l.startsWith('# target data'));
	assert.equal(data.length, 1, 'repeated frame counter is ignored');
	assert.match(data[0], /profile=0x01 counter=101 payload=0141/);
	assert.ok(out.some((l) => l.startsWith('# target mic error')));
});

test('unsecured pairing reports plain data and vendor frames', { skip: !built && 'gcc or OpenSSL headers missing' }, async () => {
	const status = run(['on 15', 'status']).find((l) => l.startsWith('# target on='));
	const target = parseEui64(/ieee=([0-9a-f:]+)/.exec(status)[1]);
	const pan = Number(/pan=(0x[0-9a-f]+)/.exec(status)[1]);
	const pair = macData(CONTROLLER, target, pairRequest(36), { pan });
	const key = macData(0x0001, 0x0000, concatBytes([nwkHeader({ type: 1, counter: 7, profile: 2 }),
		fromHex('05010200040000000000')]), { pan });
	const vendor = macData(0x0001, 0x0000, concatBytes([nwkHeader({ type: 3, counter: 8, profile: 1 }),
		fromHex('ef10042800410' + '1')]), { pan });
	const out = run(['on 15', 'pair 60', 'horizon', `rx ${toHex(discoveryRequest())}`, `rx ${toHex(pair)}`,
		`rx ${toHex(key)}`, `rx ${toHex(key)}`, `rx ${toHex(vendor)}`]);

	const tx = txFrames(out);
	assert.equal(tx.length, 2, 'discovery and pair response, no key seeds');
	const rsp = await decodeFrame({ psdu: tx[1] }, new SecurityContext());
	assert.equal(rsp.command.name, 'Pair response');
	assert.equal(rsp.nwk.channelDesignator, 15, 'pair response names channel 15');
	assert.equal(rsp.command.fields.node.security, false);
	assert.ok(out.some((l) => l.startsWith('# target paired') && l.includes('secured=0')), out.join('\n'));

	const data = out.filter((l) => l.startsWith('# target data'));
	assert.equal(data.length, 2, 'repeated frame counter is ignored');
	assert.match(data[0], /type=1 profile=0x02 counter=7 payload=05010200040000000000 secured=0$/);
	assert.match(data[1], /type=3 profile=0x01 counter=8 payload=0428004101 secured=0 vendor=0x10ef$/);
});

test('key frames become USB HID reports', { skip: !built && 'gcc or OpenSSL headers missing' }, async () => {
	const status = run(['on 15', 'status']).find((l) => l.startsWith('# target on='));
	const target = parseEui64(/ieee=([0-9a-f:]+)/.exec(status)[1]);
	const pan = Number(/pan=(0x[0-9a-f]+)/.exec(status)[1]);
	const pair = macData(CONTROLLER, target, pairRequest(36), { pan });
	let counter = 10;
	const frame = (profile, hex) => `rx ${toHex(macData(0x0001, 0x0000,
		concatBytes([nwkHeader({ type: 1, counter: counter++, profile }), fromHex(hex)]), { pan }))}`;
	const out = run(['on 15', 'pair 60', 'horizon', `rx ${toHex(discoveryRequest())}`, `rx ${toHex(pair)}`,
		frame(2, '05010220140000000000'),	// right Shift+Q
		frame(1, '0121'), frame(1, '0221'),	// 1 held with Shift+Q
		frame(2, '05010200000000000000'),	// Q released
		frame(1, '0321'),			// 1 released
		frame(1, '0141'), frame(1, '0341'),	// Volume up
		frame(1, '01ff'),			// unknown CEC code: nothing
		frame(1, '0172'), 'time 1400', 'time 1600',	// red, release frame lost
	]);
	assert.deepEqual(out.filter((l) => l.startsWith('hid ')), [
		'hid 012000140000000000',
		'hid 012000141e00000000',
		'hid 0100001e0000000000',
		'hid 010000000000000000',
		'hid 02e900',
		'hid 020000',
		'hid 0100003b0000000000',
		'hid 010000000000000000',
	]);
});

test('saved state restores box mode, overrides and pairing', { skip: !built && 'gcc or OpenSSL headers missing' }, async () => {
	const status = run(['on 20', 'status']).find((l) => l.startsWith('# target on='));
	const target = parseEui64(/ieee=([0-9a-f:]+)/.exec(status)[1]);
	const pan = Number(/pan=(0x[0-9a-f]+)/.exec(status)[1]);
	const pair = macData(CONTROLLER, target, pairRequest(36), { pan });
	const key = macData(0x0001, 0x0000, concatBytes([nwkHeader({ type: 1, counter: 7, profile: 2 }),
		fromHex('05010200040000000000')]), { pan });
	const out = run(['on 20', 'pair 60', 'horizon', `rx ${toHex(discoveryRequest())}`, `rx ${toHex(pair)}`,
		'save', 'restore', 'status', `rx ${toHex(key)}`]);
	assert.ok(out.includes('saved pairs=1 on=1 channel=20'), out.join('\n'));
	assert.ok(out.includes('restore 0'));
	const after = out.slice(out.indexOf('restore 0'));
	assert.ok(after.some((l) => l.startsWith('# target on=1 channel=20')), after.join('\n'));
	assert.ok(after.some((l) => l.startsWith('# target response vendor=auto caps=0x03')));
	assert.ok(after.some((l) => l.startsWith('# target paired') && l.includes('secured=0')));
	assert.ok(after.some((l) => l.startsWith('# target data') && l.includes('payload=05010200040000000000')));
});

test('response overrides replace the mirrored values', { skip: !built && 'gcc or OpenSSL headers missing' }, async () => {
	const out = run(['on 15', 'pair 60', 'ovr', `rx ${toHex(discoveryRequest())}`, 'status']);
	const rsp = await decodeFrame({ psdu: txFrames(out)[0] }, new SecurityContext());
	assert.equal(rsp.command.fields.vendor, 'Samsung');
	assert.equal(rsp.command.fields.vendorString, 'SAMSUNG');
	assert.equal(rsp.command.fields.userString, 'SMT-G7400');
	assert.equal(rsp.command.fields.node.channelNormalization, true);
	assert.ok(out.some((l) => l.startsWith('# target response vendor=0x0003:SAMSUNG caps=0x0f devtype=auto profiles=auto user=534d542d4737343030')), out.join('\n'));
});

test('sweep moves to the next variant after a discovery round and stops at a pair request', { skip: !built && 'gcc or OpenSSL headers missing' }, async () => {
	const status = run(['on 15', 'status']).find((l) => l.startsWith('# target on='));
	const target = parseEui64(/ieee=([0-9a-f:]+)/.exec(status)[1]);
	const pan = Number(/pan=(0x[0-9a-f]+)/.exec(status)[1]);
	const disc = `rx ${toHex(discoveryRequest())}`;
	const out = run(['on 15', 'sweep 0',
		'time 2000', disc, 'time 3000', disc, 'time 3500',	// round 1, still running
		'time 7000',	// 3.5 s silence: round ends, step 1
		'time 8000', disc,	// round 2 answered with variant 1
		`rx ${toHex(macData(CONTROLLER, target, pairRequest(0), { pan }))}`]);
	const steps = out.filter((l) => l.startsWith('# target sweep step='));
	assert.deepEqual(steps.map((l) => /name=(\S+)/.exec(l)[1]), ['caps-0f', 'zrc10-only']);
	assert.ok(out.includes('# target round end requests=2'), out.join('\n'));
	const tx = txFrames(out);
	const first = await decodeFrame({ psdu: tx[0] }, new SecurityContext());
	const third = await decodeFrame({ psdu: tx[2] }, new SecurityContext());
	assert.equal(first.command.fields.node.channelNormalization, true);
	assert.deepEqual(third.command.fields.profiles, ['ZRC 1.0']);
	assert.ok(out.includes('# target sweep hit step=1 name=zrc10-only'), out.join('\n'));
	assert.ok(out.some((l) => l.startsWith('# target paired')));
});
