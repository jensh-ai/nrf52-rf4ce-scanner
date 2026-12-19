// Builders for synthetic 802.15.4 / RF4CE frames used by the tests.

import { createCipheriv } from 'node:crypto';
import { concatBytes } from '../src/util/bytes.js';

export const CONTROLLER = Uint8Array.from([0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77, 0x88]);
export const TARGET = Uint8Array.from([0xa1, 0xa2, 0xa3, 0xa4, 0xa5, 0xa6, 0xa7, 0xa8]);
export const PAN = 0x1234;

function u16(v) {
	return Uint8Array.of(v & 0xff, v >> 8);
}

function u32(v) {
	return Uint8Array.of(v & 0xff, (v >> 8) & 0xff, (v >> 16) & 0xff, (v >>> 24) & 0xff);
}

// Data frame with PAN ID compression; addresses: number (short) or 8 bytes (long).
export function macData(src, dst, payload, { seq = 1, pan = PAN } = {}) {
	const mode = (a) => (typeof a === 'number' ? 2 : 3);
	const addr = (a) => (typeof a === 'number' ? u16(a) : a);
	const fcf = 0x0001 | 0x0040 | (mode(dst) << 10) | (1 << 12) | (mode(src) << 14);
	return concatBytes([u16(fcf), Uint8Array.of(seq), u16(pan), addr(dst), addr(src), payload]);
}

// NWK header: frame type 1 data / 2 command, protocol version 1.
export function nwkHeader({ type, security = false, counter = 1, profile = null }) {
	const fcf = type | (security ? 0x04 : 0) | (1 << 3);
	const parts = [Uint8Array.of(fcf), u32(counter)];
	if (profile !== null) {
		parts.push(Uint8Array.of(profile));
	}
	return concatBytes(parts);
}

export function pairRequest(transferCount) {
	return concatBytes([
		nwkHeader({ type: 2 }),
		Uint8Array.of(0x03),	// command: pair request
		u16(0xfffe),	// nwk address
		Uint8Array.of(0x0c),	// node capabilities: security, channel normalization
		u16(0x0003),	// vendor: Samsung
		new TextEncoder().encode('SAMSUNG'),
		Uint8Array.of(0x12, 0x01, 0x01),	// app caps: 1 device type, 1 profile; remote, ZRC 1.0
		Uint8Array.of(transferCount),
	]);
}

export function pairResponse(allocated, own) {
	return concatBytes([
		nwkHeader({ type: 2 }),
		Uint8Array.of(0x04, 0x00),
		u16(allocated),
		u16(own),
		Uint8Array.of(0x0f),
		u16(0x0003),
		new TextEncoder().encode('SAMSUNG'),
		Uint8Array.of(0x12, 0x09, 0x01),
	]);
}

export function keySeed(sequence, seed) {
	return concatBytes([nwkHeader({ type: 2 }), Uint8Array.of(0x06, sequence), seed]);
}

// Reference CCM* encryption with Node's OpenSSL, independent of src/.
export function encryptNwk(key, header, plaintext, srcIeee, dstIeee) {
	const counter = header.subarray(1, 5);
	const nonce = concatBytes([srcIeee, counter, Uint8Array.of(0x05)]);
	const aad = concatBytes([header.subarray(0, 1), counter, dstIeee]);
	const cipher = createCipheriv('aes-128-ccm', key, nonce, { authTagLength: 4 });
	cipher.setAAD(aad, { plaintextLength: plaintext.length });
	const ct = concatBytes([cipher.update(plaintext), cipher.final()]);
	return concatBytes([header, ct, cipher.getAuthTag()]);
}
