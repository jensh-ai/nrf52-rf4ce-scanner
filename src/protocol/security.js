// RF4CE network security: link key from the key seed exchange, CCM*
// decryption of secured frames.
//
// During pairing the target sends n + 1 key seed commands (80 bytes each,
// in plaintext). A seed that is not acknowledged is sent again with the same
// sequence number and new content, so for each sequence number the last
// received seed counts. The link key is the XOR of all seeds, folded into
// 16 bytes by XORing its five 16-byte blocks.

import { ccmDecrypt } from './ccm.js';
import { KEY_SEED_LENGTH, MIC_LENGTH, NWK_CMD } from './rf4ce.js';
import { concatBytes, equalBytes, eui64Text, fromHex, toHex } from '../util/bytes.js';

const KEY_LENGTH = 16;
const SECURITY_LEVEL = 0x05;	// ENC-MIC-32, the only level RF4CE uses

export function deriveLinkKey(seeds) {
	const combined = new Uint8Array(KEY_SEED_LENGTH);
	for (const seed of seeds) {
		for (let i = 0; i < KEY_SEED_LENGTH; i++) {
			combined[i] ^= seed[i];
		}
	}
	const key = new Uint8Array(KEY_LENGTH);
	for (let block = 0; block < KEY_SEED_LENGTH / KEY_LENGTH; block++) {
		for (let i = 0; i < KEY_LENGTH; i++) {
			key[i] ^= combined[block * KEY_LENGTH + i];
		}
	}
	return key;
}

// Nonce and additional data for a secured NWK frame. Addresses and the frame
// counter are used in over-the-air byte order.
export function securityInputs(nwkPayload, srcIeee, dstIeee) {
	const counter = nwkPayload.subarray(1, 5);
	const nonce = concatBytes([srcIeee, counter, Uint8Array.of(SECURITY_LEVEL)]);
	const aad = concatBytes([nwkPayload.subarray(0, 1), counter, dstIeee]);
	return { nonce, aad };
}

export async function decryptNwk(key, nwkPayload, headerLength, srcIeee, dstIeee) {
	const { nonce, aad } = securityInputs(nwkPayload, srcIeee, dstIeee);
	return ccmDecrypt(key, nonce, aad, nwkPayload.subarray(headerLength), MIC_LENGTH);
}

function longAddress(address) {
	return address?.mode === 'long' ? address.bytes : null;
}

export class SecurityContext extends EventTarget {
	constructor() {
		super();
		// { key, controller, target, source, label }
		this.keys = [];
		// Pairing in progress: controller/target EUI-64, expected seed count
		this.pairing = null;
	}

	#emit(type, detail) {
		this.dispatchEvent(new CustomEvent(type, { detail }));
	}

	addKey(entry) {
		if (this.keys.some((k) => equalBytes(k.key, entry.key) && equalBytes(k.controller, entry.controller) && equalBytes(k.target, entry.target))) {
			return false;
		}
		this.keys.push(entry);
		this.#emit('keys', this.keys);
		return true;
	}

	removeKey(index) {
		this.keys.splice(index, 1);
		this.#emit('keys', this.keys);
	}

	// Feed every plaintext network command seen on air, with its MAC header.
	observeCommand(mac, cmd) {
		const src = longAddress(mac.src);
		const dst = longAddress(mac.dst);

		if (cmd.id === NWK_CMD.PAIR_REQ && src && dst && !cmd.error) {
			// Pair request: controller -> target, both with long addresses.
			this.pairing = {
				controller: src,
				target: dst,
				expected: cmd.fields.keyExchangeTransferCount + 1,
				seeds: new Map(),
			};
			this.#emit('pairing', { state: 'started', ...this.#pairingInfo() });
			return;
		}

		if (cmd.id === NWK_CMD.PAIR_RSP && this.pairing && !cmd.error) {
			this.pairing.status = cmd.fields.status;
			this.#emit('pairing', { state: 'response', ...this.#pairingInfo() });
			return;
		}

		if (cmd.id === NWK_CMD.KEY_SEED && this.pairing && !cmd.error) {
			const p = this.pairing;
			// Seeds go from the target to the controller.
			if (src && !equalBytes(src, p.target)) {
				return;
			}
			p.seeds.set(cmd.fields.sequence, cmd.fields.seed);
			this.#emit('pairing', { state: 'seed', sequence: cmd.fields.sequence, ...this.#pairingInfo() });
			this.#tryDerive();
		}
	}

	#pairingInfo() {
		const p = this.pairing;
		return {
			controller: eui64Text(p.controller),
			target: eui64Text(p.target),
			expected: p.expected,
			received: p.seeds?.size ?? 0,
		};
	}

	#tryDerive() {
		const p = this.pairing;
		const seeds = [];
		for (let i = 0; i < p.expected; i++) {
			if (!p.seeds.has(i)) {
				return;
			}
			seeds.push(p.seeds.get(i));
		}
		const key = deriveLinkKey(seeds);
		// A retransmitted last seed replaces the key derived before it.
		this.keys = this.keys.filter((k) => !(k.source === 'pairing' && equalBytes(k.controller, p.controller) && equalBytes(k.target, p.target)));
		this.addKey({ key, controller: p.controller, target: p.target, source: 'pairing' });
		this.#emit('pairing', { state: 'key', key: toHex(key), ...this.#pairingInfo() });
	}

	// Try every known key on a secured frame. Short MAC addresses are resolved
	// by trying the controller/target pair of each key in both directions.
	async decrypt(mac, nwk) {
		const payload = mac.payload;
		const src = longAddress(mac.src);
		const dst = longAddress(mac.dst);

		for (const entry of this.keys) {
			const pairs = [
				[entry.controller, entry.target],
				[entry.target, entry.controller],
			].filter(([s, d]) => (!src || equalBytes(src, s)) && (!dst || equalBytes(dst, d)));
			for (const [s, d] of pairs) {
				const plain = await decryptNwk(entry.key, payload, nwk.headerLength, s, d);
				if (plain) {
					return { plain, entry, src: s, dst: d };
				}
			}
		}
		return null;
	}

	toJSON() {
		return this.keys.map((k) => ({
			key: toHex(k.key),
			controller: toHex(k.controller),
			target: toHex(k.target),
			source: k.source,
			label: k.label ?? '',
		}));
	}

	load(list) {
		for (const k of list ?? []) {
			try {
				const entry = {
					key: fromHex(k.key),
					controller: fromHex(k.controller),
					target: fromHex(k.target),
					source: k.source ?? 'manual',
					label: k.label ?? '',
				};
				if (entry.key.length === KEY_LENGTH && entry.controller.length === 8 && entry.target.length === 8) {
					this.addKey(entry);
				}
			} catch {
				// Ignore broken entries from storage.
			}
		}
	}
}

// Parse a user-entered EUI-64 in MSB-first notation into over-the-air order.
export function parseEui64(text) {
	const bytes = fromHex(text);
	if (bytes.length !== 8) {
		throw new Error('An EUI-64 address has 8 bytes');
	}
	return bytes.reverse();
}

export function parseKey(text) {
	const bytes = fromHex(text);
	if (bytes.length !== KEY_LENGTH) {
		throw new Error('A link key has 16 bytes');
	}
	return bytes;
}
