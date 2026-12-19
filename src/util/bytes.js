// Small helpers for working with Uint8Array data.

export function concatBytes(chunks) {
	let total = 0;
	for (const chunk of chunks) {
		total += chunk.length;
	}
	const out = new Uint8Array(total);
	let offset = 0;
	for (const chunk of chunks) {
		out.set(chunk, offset);
		offset += chunk.length;
	}
	return out;
}

export function toHex(bytes, separator = '') {
	return Array.from(bytes, (b) => b.toString(16).padStart(2, '0')).join(separator);
}

export function fromHex(text) {
	const clean = text.replace(/[\s:-]/g, '');
	if (clean.length % 2 !== 0 || /[^0-9a-fA-F]/.test(clean)) {
		throw new Error(`Not a hex string: ${text}`);
	}
	const out = new Uint8Array(clean.length / 2);
	for (let i = 0; i < out.length; i++) {
		out[i] = parseInt(clean.substr(i * 2, 2), 16);
	}
	return out;
}

export function hex(value, digits = 2) {
	return '0x' + (value >>> 0).toString(16).toUpperCase().padStart(digits, '0');
}

export function readU16(bytes, offset) {
	return bytes[offset] | (bytes[offset + 1] << 8);
}

export function readU32(bytes, offset) {
	return (bytes[offset] | (bytes[offset + 1] << 8) | (bytes[offset + 2] << 16) | (bytes[offset + 3] << 24)) >>> 0;
}

export function equalBytes(a, b) {
	if (a.length !== b.length) {
		return false;
	}
	for (let i = 0; i < a.length; i++) {
		if (a[i] !== b[i]) {
			return false;
		}
	}
	return true;
}

// Over-the-air (little endian) EUI-64 bytes in the usual MSB-first notation.
export function eui64Text(bytes) {
	return toHex(Uint8Array.from(bytes).reverse(), ':');
}
