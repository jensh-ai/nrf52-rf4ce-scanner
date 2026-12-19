import { test } from 'node:test';
import assert from 'node:assert/strict';
import { randomBytes } from 'node:crypto';

import { parseMac } from '../src/protocol/ieee802154.js';
import { ccmDecrypt } from '../src/protocol/ccm.js';
import { looksLikeRf4ce, parseNwkHeader, parseCommand, parseProfile, PROFILE } from '../src/protocol/rf4ce.js';
import { SecurityContext, deriveLinkKey, parseEui64 } from '../src/protocol/security.js';
import { decodeFrame } from '../src/protocol/decoder.js';
import { concatBytes, eui64Text, fromHex, toHex } from '../src/util/bytes.js';
import { CONTROLLER, TARGET, PAN, macData, nwkHeader, pairRequest, pairResponse, keySeed, encryptNwk, ccmEncrypt } from './helpers.js';

test('802.15.4 data frame with short addresses and PAN ID compression', () => {
	const mac = parseMac(macData(0x0001, 0x0002, Uint8Array.of(0xaa, 0xbb), { seq: 7 }));
	assert.equal(mac.error, undefined);
	assert.equal(mac.typeName, 'Data');
	assert.equal(mac.seq, 7);
	assert.equal(mac.dstPan, PAN);
	assert.equal(mac.srcPan, PAN);
	assert.equal(mac.dst.value, 0x0002);
	assert.equal(mac.src.value, 0x0001);
	assert.deepEqual(Array.from(mac.payload), [0xaa, 0xbb]);
});

test('802.15.4 long addresses keep over-the-air order, text is MSB first', () => {
	const mac = parseMac(macData(CONTROLLER, TARGET, Uint8Array.of(1)));
	assert.deepEqual(mac.src.bytes, CONTROLLER);
	assert.equal(mac.src.text, '88:77:66:55:44:33:22:11');
});

test('802.15.4 ack and truncated frames', () => {
	assert.equal(parseMac(Uint8Array.of(0x02, 0x00, 0x05)).typeName, 'Ack');
	assert.ok(parseMac(Uint8Array.of(0x01)).error);
	assert.ok(parseMac(Uint8Array.of(0x41, 0xcc, 0x01, 0x34)).error);
});

test('reference CCM matches RFC 3610 packet vector #1', () => {
	const key = Uint8Array.from({ length: 16 }, (_, i) => 0xc0 + i);
	const nonce = Uint8Array.from([0x00, 0x00, 0x00, 0x03, 0x02, 0x01, 0x00, 0xa0, 0xa1, 0xa2, 0xa3, 0xa4, 0xa5]);
	const packet = Uint8Array.from({ length: 31 }, (_, i) => i);
	const out = ccmEncrypt(key, nonce, packet.subarray(0, 8), packet.subarray(8), 8);
	assert.equal(toHex(out), '588c979a61c663d2f066d0c2c0f989806d5f6b61dac38417e8d12cfdf926e0');
});

test('CCM* decryption matches the reference CCM with a 4 byte MIC', async () => {
	for (const len of [0, 1, 15, 16, 17, 40]) {
		const key = randomBytes(16);
		const nonce = randomBytes(13);
		const aad = randomBytes(13);
		const plain = randomBytes(len);
		const ct = ccmEncrypt(key, nonce, aad, plain, 4);

		const out = await ccmDecrypt(key, nonce, aad, ct, 4);
		assert.ok(out, `length ${len}`);
		assert.equal(toHex(out), toHex(plain));

		ct[ct.length - 1] ^= 1;
		assert.equal(await ccmDecrypt(key, nonce, aad, ct, 4), null);
	}
});

test('RF4CE heuristic and NWK header', () => {
	const mac = parseMac(macData(1, 2, concatBytes([nwkHeader({ type: 1, counter: 0x01020304, profile: PROFILE.ZRC10 }), Uint8Array.of(0x01, 0x30)])));
	assert.ok(looksLikeRf4ce(mac));
	const nwk = parseNwkHeader(mac.payload);
	assert.equal(nwk.frameCounter, 0x01020304);
	assert.equal(nwk.profileId, PROFILE.ZRC10);
	assert.equal(nwk.headerLength, 6);

	// Protocol version 2 is not RF4CE.
	const other = parseMac(macData(1, 2, Uint8Array.of(0x11, 0, 0, 0, 0, 1, 1)));
	assert.equal(looksLikeRf4ce(other), false);
});

test('pair request fields', () => {
	const cmd = parseCommand(pairRequest(3).subarray(5));
	assert.equal(cmd.error, undefined);
	assert.equal(cmd.name, 'Pair request');
	assert.equal(cmd.fields.vendor, 'Samsung');
	assert.equal(cmd.fields.vendorString, 'SAMSUNG');
	assert.deepEqual(cmd.fields.deviceTypes, ['Remote control']);
	assert.deepEqual(cmd.fields.profiles, ['ZRC 1.0']);
	assert.equal(cmd.fields.keyExchangeTransferCount, 3);
});

test('truncated command is reported, not thrown', () => {
	const cmd = parseCommand(Uint8Array.of(0x03, 0x01));
	assert.equal(cmd.error, 'truncated');
});

test('ZRC 1.0 and ZRC 2.0 key codes', () => {
	const z1 = parseProfile(PROFILE.ZRC10, Uint8Array.of(0x01, 0x41));
	assert.equal(z1.keyName, 'Volume Up');
	assert.equal(z1.keyAction, 'pressed');

	// Actions command: start, payload length 0, bank 0 (CEC), code 0x44 Play
	const z2 = parseProfile(PROFILE.ZRC20, Uint8Array.of(0x06, 0x01, 0x00, 0x00, 0x44));
	assert.equal(z2.command, 'Actions');
	assert.equal(z2.keyName, 'Play');
	assert.equal(z2.keyAction, 'start');
});

test('link key is the folded XOR of all key seeds', () => {
	const seeds = [randomBytes(80), randomBytes(80), randomBytes(80)];
	const key = deriveLinkKey(seeds);
	const expected = new Uint8Array(16);
	for (const s of seeds) {
		for (let i = 0; i < 80; i++) {
			expected[i % 16] ^= s[i];
		}
	}
	assert.equal(toHex(key), toHex(expected));
});

function seedFrames(seeds) {
	return seeds.map(([seq, seed]) => macData(TARGET, CONTROLLER, keySeed(seq, seed)));
}

test('pairing capture yields the key and decrypts a secured key press', async () => {
	const security = new SecurityContext();
	const events = [];
	security.addEventListener('pairing', (e) => events.push(e.detail.state));

	const s0 = randomBytes(80);
	const s1lost = randomBytes(80);
	const s1 = randomBytes(80);
	const s2 = randomBytes(80);
	const frames = [
		macData(CONTROLLER, TARGET, pairRequest(2)),
		macData(TARGET, CONTROLLER, pairResponse(0x0001, 0x0000)),
		// Seed 1 is sent twice; the retransmission replaces the first copy.
		...seedFrames([[0, s0], [1, s1lost], [1, s1], [2, s2]]),
	];
	for (const psdu of frames) {
		await decodeFrame({ psdu }, security);
	}
	assert.deepEqual(events, ['started', 'response', 'seed', 'seed', 'seed', 'seed', 'key']);
	assert.equal(security.keys.length, 1);
	const key = deriveLinkKey([s0, s1, s2]);
	assert.equal(toHex(security.keys[0].key), toHex(key));

	// Secured ZRC 1.0 "Channel Up pressed", controller -> target, short addresses.
	const header = nwkHeader({ type: 1, security: true, counter: 42, profile: PROFILE.ZRC10 });
	const secured = encryptNwk(key, header, Uint8Array.of(0x01, 0x30), CONTROLLER, TARGET);
	const record = await decodeFrame({ psdu: macData(0x0001, 0x0000, secured) }, security);
	assert.equal(record.kind, 'key');
	assert.equal(record.decrypted, true);
	assert.equal(record.profile.keyName, 'Channel Up');

	// Without the key the frame stays encrypted.
	const plain = await decodeFrame({ psdu: macData(0x0001, 0x0000, secured) }, new SecurityContext());
	assert.equal(plain.encrypted, true);
});

test('keys survive a JSON round trip', () => {
	const a = new SecurityContext();
	a.addKey({ key: randomBytes(16), controller: CONTROLLER, target: TARGET, source: 'manual', label: 'x' });
	const b = new SecurityContext();
	b.load(JSON.parse(JSON.stringify(a.toJSON())));
	assert.equal(toHex(b.keys[0].key), toHex(a.keys[0].key));
	assert.equal(eui64Text(b.keys[0].controller), eui64Text(CONTROLLER));
});

test('EUI-64 entry is MSB first', () => {
	assert.deepEqual(parseEui64('88:77:66:55:44:33:22:11'), CONTROLLER);
});

// Captured from a Horizon remote (Samsung KWR153703) on channel 11; the
// firmware then still appended the radio's RSSI/LQI bytes, removed here.
test('real Horizon remote frame: secured ZRC 1.0 with reserved bit 5', async () => {
	const psdu = Uint8Array.from(Buffer.from('61885b15707117014b2d5824060001755312601ffe', 'hex'));
	const mac = parseMac(psdu);
	assert.equal(mac.dstPan, 0x7015);
	assert.equal(mac.dst.value, 0x1771);
	assert.equal(mac.src.value, 0x4b01);
	assert.ok(mac.ackRequest);
	assert.ok(looksLikeRf4ce(mac));
	const nwk = parseNwkHeader(mac.payload);
	assert.equal(nwk.security, true);
	assert.equal(nwk.reservedBit, true);
	assert.equal(nwk.frameCounter, 0x00062458);
	assert.equal(nwk.profileId, PROFILE.ZRC10);
	// 2 bytes ciphertext (command + key code) and the 4-byte MIC
	assert.equal(nwk.body.length, 6);
	const record = await decodeFrame({ psdu }, new SecurityContext());
	assert.equal(record.kind, 'rf4ce');
	assert.equal(record.encrypted, true);
});

test('Horizon frames captured from the real remote', async () => {
	const decode = (hex) => decodeFrame({ psdu: fromHex(hex) }, new SecurityContext());
	// Keyboard side, letter H, then release (ZID).
	const h = await decode('6188976d4900000100293125060002050102000b0000000000');
	assert.equal(h.kind, 'key');
	assert.equal(h.profile.key, 'H');
	assert.equal(h.profile.keyAction, 'pressed');
	const up = await decode('6188986d490000010029322506000205010200000000000000');
	assert.equal(up.profile.keyAction, 'released');
	// Front side, digit 1 pressed (ZRC 1.0).
	const one = await decode('6188e66d49000001002980250600010121');
	assert.equal(one.profile.keyName, 'Digit 1');
	// UEI vendor notice after Vol+.
	const vol = await decode('6188d16d49000001002b6b25060001ef100428004101');
	assert.match(vol.summary, /^UEI notice: Volume Up/);
	// Malformed ZID payload is reported, not thrown.
	assert.equal(parseProfile(PROFILE.ZID, Uint8Array.of(0x05, 0x01)).command, 'Command 0x05');
});
