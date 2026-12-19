// IEEE 802.15.4 MAC header parser (PSDU without FCS).
//
// Long addresses are kept in over-the-air byte order (little endian), which
// is also the order RF4CE security needs them in.

import { eui64Text, hex, readU16 } from '../util/bytes.js';

export const FRAME_TYPE = {
	BEACON: 0,
	DATA: 1,
	ACK: 2,
	COMMAND: 3,
};

const FRAME_TYPE_NAMES = ['Beacon', 'Data', 'Ack', 'MAC command', 'Reserved', 'Multipurpose', 'Fragment', 'Extended'];

const ADDR_NONE = 0;
const ADDR_SHORT = 2;
const ADDR_LONG = 3;

function readAddress(psdu, offset, mode) {
	if (mode === ADDR_SHORT) {
		const value = readU16(psdu, offset);
		return { address: { mode: 'short', value, text: hex(value, 4) }, length: 2 };
	}
	if (mode === ADDR_LONG) {
		const bytes = psdu.slice(offset, offset + 8);
		return { address: { mode: 'long', bytes, text: eui64Text(bytes) }, length: 8 };
	}
	return { address: null, length: 0 };
}

// Returns the parsed header, or an object with `error` set if the frame is
// too short or uses an addressing mode this parser does not know.
export function parseMac(psdu) {
	if (psdu.length < 3) {
		return { error: 'frame shorter than 3 bytes', psdu };
	}
	const fcf = readU16(psdu, 0);
	const mac = {
		fcf,
		frameType: fcf & 0x07,
		security: Boolean(fcf & 0x08),
		framePending: Boolean(fcf & 0x10),
		ackRequest: Boolean(fcf & 0x20),
		panIdCompression: Boolean(fcf & 0x40),
		seqSuppressed: false,
		dstMode: (fcf >> 10) & 0x03,
		version: (fcf >> 12) & 0x03,
		srcMode: (fcf >> 14) & 0x03,
		seq: null,
		dstPan: null,
		dst: null,
		srcPan: null,
		src: null,
		psdu,
	};
	mac.typeName = FRAME_TYPE_NAMES[mac.frameType];

	let offset = 2;
	// Sequence number suppression exists only in 802.15.4-2015 frames.
	mac.seqSuppressed = mac.version === 2 && Boolean(fcf & 0x100);
	if (!mac.seqSuppressed) {
		mac.seq = psdu[offset];
		offset += 1;
	}
	if (mac.dstMode === 1 || mac.srcMode === 1) {
		return { ...mac, error: 'reserved addressing mode' };
	}

	const need = (n) => offset + n <= psdu.length;

	if (mac.dstMode !== ADDR_NONE) {
		if (!need(2)) {
			return { ...mac, error: 'truncated destination PAN' };
		}
		mac.dstPan = readU16(psdu, offset);
		offset += 2;
		const { address, length } = readAddress(psdu, offset, mac.dstMode);
		if (!need(length)) {
			return { ...mac, error: 'truncated destination address' };
		}
		mac.dst = address;
		offset += length;
	}

	if (mac.srcMode !== ADDR_NONE) {
		const sharedPan = mac.panIdCompression && mac.dstMode !== ADDR_NONE;
		if (sharedPan) {
			mac.srcPan = mac.dstPan;
		} else {
			if (!need(2)) {
				return { ...mac, error: 'truncated source PAN' };
			}
			mac.srcPan = readU16(psdu, offset);
			offset += 2;
		}
		const { address, length } = readAddress(psdu, offset, mac.srcMode);
		if (!need(length)) {
			return { ...mac, error: 'truncated source address' };
		}
		mac.src = address;
		offset += length;
	}

	mac.headerLength = offset;
	mac.payload = psdu.subarray(offset);
	return mac;
}

export function addressText(pan, address) {
	if (!address) {
		return '–';
	}
	const panText = pan === null ? '' : `${hex(pan, 4)}/`;
	return panText + address.text;
}
