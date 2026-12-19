// AES-128 CCM* decryption with WebCrypto.
//
// WebCrypto has no CCM mode, so it is built from its parts: the payload is
// AES-CTR, the MIC is a CBC-MAC, computed as the last block of AES-CBC with a
// zero IV (WebCrypto appends one PKCS#7 padding block, which is ignored).

import { concatBytes } from '../util/bytes.js';

const L = 2;	// length field size, fixed by the RF4CE and Zigbee profiles
const BLOCK = 16;

const keyCache = new Map();

async function importKey(keyBytes, algorithm) {
	const id = `${algorithm}:${Array.from(keyBytes).join(',')}`;
	let key = keyCache.get(id);
	if (!key) {
		key = await crypto.subtle.importKey('raw', keyBytes, { name: algorithm }, false, ['encrypt']);
		keyCache.set(id, key);
	}
	return key;
}

function counterBlock(nonce, index) {
	const block = new Uint8Array(BLOCK);
	block[0] = L - 1;
	block.set(nonce, 1);
	block[14] = (index >> 8) & 0xff;
	block[15] = index & 0xff;
	return block;
}

function padToBlock(bytes) {
	const rest = bytes.length % BLOCK;
	return rest ? concatBytes([bytes, new Uint8Array(BLOCK - rest)]) : bytes;
}

async function cbcMac(keyBytes, data) {
	const key = await importKey(keyBytes, 'AES-CBC');
	const out = new Uint8Array(await crypto.subtle.encrypt({ name: 'AES-CBC', iv: new Uint8Array(BLOCK) }, key, data));
	return out.subarray(data.length - BLOCK, data.length);
}

async function ctr(keyBytes, nonce, firstIndex, data) {
	const key = await importKey(keyBytes, 'AES-CTR');
	const counter = counterBlock(nonce, firstIndex);
	return new Uint8Array(await crypto.subtle.encrypt({ name: 'AES-CTR', counter, length: 8 * L }, key, data));
}

// Decrypt and authenticate. `input` is ciphertext followed by the MIC.
// Returns the plaintext, or null if the MIC does not match.
export async function ccmDecrypt(keyBytes, nonce, aad, input, micLength) {
	if (nonce.length !== 15 - L) {
		throw new Error(`CCM* nonce must be ${15 - L} bytes`);
	}
	if (micLength < 4 || micLength > 16 || micLength % 2 || input.length < micLength) {
		return null;
	}
	const ciphertext = input.subarray(0, input.length - micLength);
	const mic = input.subarray(input.length - micLength);

	const plaintext = ciphertext.length ? await ctr(keyBytes, nonce, 1, ciphertext) : new Uint8Array(0);
	const s0 = await ctr(keyBytes, nonce, 0, new Uint8Array(micLength));

	const b0 = new Uint8Array(BLOCK);
	b0[0] = (aad.length ? 0x40 : 0) | (((micLength - 2) / 2) << 3) | (L - 1);
	b0.set(nonce, 1);
	b0[14] = (plaintext.length >> 8) & 0xff;
	b0[15] = plaintext.length & 0xff;

	const parts = [b0];
	if (aad.length) {
		parts.push(padToBlock(concatBytes([Uint8Array.of(aad.length >> 8, aad.length & 0xff), aad])));
	}
	parts.push(padToBlock(plaintext));
	const tag = await cbcMac(keyBytes, concatBytes(parts));

	for (let i = 0; i < micLength; i++) {
		if ((tag[i] ^ s0[i]) !== mic[i]) {
			return null;
		}
	}
	return plaintext;
}
