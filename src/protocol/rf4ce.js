// RF4CE network layer and profile (ZRC 1.0, ZRC 2.0, GDP) parsers.
//
// Field layouts follow the ZigBee RF4CE specification; see
// docs/protocols/rf4ce.md for the details and what is verified.

import { cecKeyName } from './cec.js';
import { hidKeyName, hidModifierNames } from './hid.js';
import { FRAME_TYPE } from './ieee802154.js';
import { hex, readU16, readU32, toHex } from '../util/bytes.js';

export const NWK_FRAME = {
	DATA: 1,
	COMMAND: 2,
	VENDOR: 3,
};

const NWK_FRAME_NAMES = { 1: 'Data', 2: 'Command', 3: 'Vendor specific' };

export const PROFILE = {
	GDP: 0x00,
	ZRC10: 0x01,
	ZID: 0x02,
	ZRC20: 0x03,
};

const PROFILE_NAMES = { 0x00: 'GDP', 0x01: 'ZRC 1.0', 0x02: 'ZID', 0x03: 'ZRC 2.0', 0xff: 'Wildcard' };

const VENDOR_NAMES = {
	0x0001: 'Panasonic',
	0x0002: 'Sony',
	0x0003: 'Samsung',
	0x0004: 'Philips',
	0x0005: 'Freescale',
	0x0006: 'OKI',
	0x0007: 'Texas Instruments',
};

export const NWK_CMD = {
	DISCOVERY_REQ: 0x01,
	DISCOVERY_RSP: 0x02,
	PAIR_REQ: 0x03,
	PAIR_RSP: 0x04,
	UNPAIR_REQ: 0x05,
	KEY_SEED: 0x06,
	PING_REQ: 0x07,
	PING_RSP: 0x08,
};

const NWK_CMD_NAMES = {
	0x01: 'Discovery request',
	0x02: 'Discovery response',
	0x03: 'Pair request',
	0x04: 'Pair response',
	0x05: 'Unpair request',
	0x06: 'Key seed',
	0x07: 'Ping request',
	0x08: 'Ping response',
};

const DEVICE_TYPES = {
	0x01: 'Remote control',
	0x02: 'Television',
	0x03: 'Projector',
	0x04: 'Player',
	0x05: 'Recorder',
	0x06: 'Video player/recorder',
	0x07: 'Audio player/recorder',
	0x08: 'Audio/video recorder',
	0x09: 'Set-top box',
	0x0a: 'Home theater system',
	0x0b: 'Media center/PC',
	0x0c: 'Game console',
	0x0d: 'Satellite radio receiver',
	0x0e: 'IR extender',
	0x0f: 'Monitor',
	0xff: 'All devices',
};

const STATUS_NAMES = {
	0x00: 'success',
	0xb0: 'no originator capacity',
	0xb1: 'no recipient capacity',
	0xb2: 'no pairing',
	0xb3: 'no response',
	0xb4: 'not permitted',
	0xb5: 'duplicate pairing',
	0xb6: 'frame counter expired',
	0xb7: 'discovery error',
	0xb8: 'discovery timeout',
	0xb9: 'security timeout',
};

const ZRC10_CMD_NAMES = {
	0x01: 'User control pressed',
	0x02: 'User control repeated',
	0x03: 'User control released',
	0x04: 'Command discovery request',
	0x05: 'Command discovery response',
};

const GDP_CMD_NAMES = {
	0x00: 'Generic response',
	0x01: 'Configuration complete',
	0x02: 'Heartbeat',
	0x03: 'Get attributes',
	0x04: 'Get attributes response',
	0x05: 'Push attributes',
	0x06: 'Set attributes',
	0x07: 'Pull attributes',
	0x08: 'Pull attributes response',
	0x09: 'Check validation',
	0x0a: 'Client notification',
	0x0b: 'Key exchange',
};

const ACTION_TYPES = { 1: 'start', 2: 'repeat', 3: 'atomic' };

export const KEY_SEED_LENGTH = 80;
export const MIC_LENGTH = 4;

export function profileName(id) {
	return PROFILE_NAMES[id] ?? hex(id);
}

export function vendorName(id) {
	return VENDOR_NAMES[id] ?? hex(id, 4);
}

// RF4CE has no own identifier; like Wireshark's heuristic, accept 802.15.4
// data frames whose payload has a valid RF4CE frame control field.
export function looksLikeRf4ce(mac) {
	if (mac.error || mac.frameType !== FRAME_TYPE.DATA || mac.security || mac.payload.length < 5) {
		return false;
	}
	const fcf = mac.payload[0];
	const frameType = fcf & 0x03;
	const version = (fcf >> 3) & 0x03;
	// Bit 5 is reserved, but the Horizon (Samsung) remote sets it, so it is
	// accepted and only reported.
	if (frameType === 0 || version !== 1) {
		return false;
	}
	const header = 5 + (frameType === NWK_FRAME.COMMAND ? 0 : 1) + (frameType === NWK_FRAME.VENDOR ? 2 : 0);
	return mac.payload.length >= header + (fcf & 0x04 ? MIC_LENGTH : 0) + (frameType === NWK_FRAME.COMMAND ? 1 : 0);
}

export function parseNwkHeader(payload) {
	const fcf = payload[0];
	const nwk = {
		fcf,
		frameType: fcf & 0x03,
		security: Boolean(fcf & 0x04),
		protocolVersion: (fcf >> 3) & 0x03,
		reservedBit: Boolean(fcf & 0x20),
		channelDesignator: [null, 15, 20, 25][(fcf >> 6) & 0x03],
		frameCounter: readU32(payload, 1),
		profileId: null,
		vendorId: null,
	};
	nwk.typeName = NWK_FRAME_NAMES[nwk.frameType] ?? 'Reserved';
	let offset = 5;
	if (nwk.frameType === NWK_FRAME.DATA || nwk.frameType === NWK_FRAME.VENDOR) {
		nwk.profileId = payload[offset];
		offset += 1;
	}
	if (nwk.frameType === NWK_FRAME.VENDOR) {
		nwk.vendorId = readU16(payload, offset);
		offset += 2;
	}
	nwk.headerLength = offset;
	// With security this is ciphertext followed by the MIC.
	nwk.body = payload.subarray(offset);
	return nwk;
}

// ---- network commands --------------------------------------------------

class Reader {
	constructor(bytes) {
		this.bytes = bytes;
		this.offset = 0;
	}

	get left() {
		return this.bytes.length - this.offset;
	}

	u8() {
		if (this.left < 1) {
			throw new Error('truncated');
		}
		return this.bytes[this.offset++];
	}

	u16() {
		if (this.left < 2) {
			throw new Error('truncated');
		}
		const v = readU16(this.bytes, this.offset);
		this.offset += 2;
		return v;
	}

	u32() {
		if (this.left < 4) {
			throw new Error('truncated');
		}
		const v = readU32(this.bytes, this.offset);
		this.offset += 4;
		return v;
	}

	take(n) {
		if (this.left < n) {
			throw new Error('truncated');
		}
		const v = this.bytes.subarray(this.offset, this.offset + n);
		this.offset += n;
		return v;
	}

	rest() {
		return this.take(this.left);
	}
}

function text(bytes) {
	let s = '';
	for (const b of bytes) {
		if (b === 0) {
			break;
		}
		s += b >= 0x20 && b < 0x7f ? String.fromCharCode(b) : '.';
	}
	return s.trim();
}

function nodeCapabilities(r) {
	const v = r.u8();
	return {
		target: Boolean(v & 0x01),
		mainsPowered: Boolean(v & 0x02),
		security: Boolean(v & 0x04),
		channelNormalization: Boolean(v & 0x08),
	};
}

function vendorInfo(r) {
	const vendorId = r.u16();
	return { vendorId, vendor: vendorName(vendorId), vendorString: text(r.take(7)) };
}

function appCapabilities(r, discoveryResponse = false) {
	const v = r.u8();
	const out = { userString: null, deviceTypes: [], profiles: [] };
	if (v & 0x01) {
		const raw = r.take(15);
		// In discovery responses only the first 9 bytes are the user string.
		out.userString = text(discoveryResponse ? raw.subarray(0, 9) : raw);
	}
	const devices = (v >> 1) & 0x03;
	for (let i = 0; i < devices; i++) {
		const t = r.u8();
		out.deviceTypes.push(DEVICE_TYPES[t] ?? hex(t));
	}
	const profiles = (v >> 4) & 0x07;
	for (let i = 0; i < profiles; i++) {
		out.profiles.push(profileName(r.u8()));
	}
	return out;
}

function statusName(code) {
	return STATUS_NAMES[code] ?? hex(code);
}

// Decode a (plaintext) network command. Unknown or truncated data is
// reported, never thrown.
export function parseCommand(body) {
	const r = new Reader(body);
	const id = body[0];
	const cmd = { id, name: NWK_CMD_NAMES[id] ?? `Command ${hex(id)}`, fields: {} };
	try {
		r.u8();
		const f = cmd.fields;
		switch (id) {
		case NWK_CMD.DISCOVERY_REQ:
			Object.assign(f, { node: nodeCapabilities(r) }, vendorInfo(r), appCapabilities(r));
			f.requestedDeviceType = DEVICE_TYPES[r.u8()] ?? 'unknown';
			break;
		case NWK_CMD.DISCOVERY_RSP:
			f.status = statusName(r.u8());
			Object.assign(f, { node: nodeCapabilities(r) }, vendorInfo(r), appCapabilities(r, true));
			f.discoveryLqi = r.u8();
			break;
		case NWK_CMD.PAIR_REQ:
			f.nwkAddress = r.u16();
			Object.assign(f, { node: nodeCapabilities(r) }, vendorInfo(r), appCapabilities(r));
			f.keyExchangeTransferCount = r.u8();
			break;
		case NWK_CMD.PAIR_RSP:
			f.status = statusName(r.u8());
			f.statusCode = body[1];
			f.allocatedNwkAddress = r.u16();
			f.nwkAddress = r.u16();
			Object.assign(f, { node: nodeCapabilities(r) }, vendorInfo(r), appCapabilities(r));
			break;
		case NWK_CMD.UNPAIR_REQ:
			break;
		case NWK_CMD.KEY_SEED:
			f.sequence = r.u8();
			f.seed = r.take(KEY_SEED_LENGTH);
			break;
		case NWK_CMD.PING_REQ:
		case NWK_CMD.PING_RSP:
			f.options = r.u8();
			f.payload = r.u32();
			break;
		default:
			f.data = toHex(r.rest());
		}
		if (r.left) {
			f.extra = toHex(r.rest());
		}
	} catch (error) {
		cmd.error = error.message;
	}
	return cmd;
}

// ---- profiles ----------------------------------------------------------

function keyLabel(code) {
	const name = cecKeyName(code);
	return name ? `${name} (${hex(code)})` : hex(code);
}

function parseZrc10(body) {
	const id = body[0] & 0x0f;
	const out = { profile: 'ZRC 1.0', command: ZRC10_CMD_NAMES[id] ?? `Command ${hex(id)}` };
	if (id >= 1 && id <= 3 && body.length >= 2) {
		out.keyCode = body[1];
		out.keyName = cecKeyName(body[1]);
		out.key = keyLabel(body[1]);
		out.keyAction = ['', 'pressed', 'repeated', 'released'][id];
		if (body.length > 2) {
			out.payload = toHex(body.subarray(2));
		}
	} else if (body.length > 1) {
		out.payload = toHex(body.subarray(1));
	}
	return out;
}

function parseZrc20Actions(body) {
	const r = new Reader(body);
	const actions = [];
	r.u8();
	while (r.left >= 4) {
		const control = r.u8();
		const length = r.u8();
		const bank = r.u8();
		const code = r.u8();
		const action = {
			type: ACTION_TYPES[control & 0x03] ?? 'reserved',
			modifiers: ['GUI', 'Alt', 'Shift', 'Ctrl'].filter((_, i) => control & (0x10 << i)),
			bank,
			code,
		};
		// Vendor specific banks (0xe0..0xff) carry a vendor ID.
		if (bank >= 0xe0 && r.left >= 2 + length) {
			action.vendorId = r.u16();
		}
		if (length) {
			action.payload = toHex(r.take(Math.min(length, r.left)));
		}
		if (bank === 0x00) {
			action.keyName = cecKeyName(code);
			action.key = keyLabel(code);
		}
		actions.push(action);
	}
	return actions;
}

// ZID frame as sent by the Horizon remote's keyboard side (verified on real
// hardware by pressing known letters): 05 01 02, then a keyboard report of
// modifier byte and six key usages. The meaning of the first three bytes
// (presumably command, report type input, report ID) is **unverified**, as is
// the modifier byte (always 0 so far).
function parseZid(body) {
	const out = { profile: 'ZID', command: `Command ${hex(body[0] & 0x0f)}`, payload: toHex(body) };
	if (body.length !== 10 || body[0] !== 0x05 || body[1] !== 0x01 || body[2] !== 0x02) {
		return out;
	}
	out.command = 'Keyboard report';
	const modifiers = hidModifierNames(body[3]);
	const usages = Array.from(body.subarray(4)).filter((u) => u !== 0);
	if (!usages.length) {
		out.key = 'keys';
		out.keyAction = 'released';
		return out;
	}
	const names = usages.map((u) => hidKeyName(u) ?? `Usage ${hex(u)}`);
	out.keyCode = usages[0];
	out.key = [...modifiers, ...names].join('+');
	out.keyName = out.key;
	out.keyAction = 'pressed';
	return out;
}

// UEI vendor frame seen after a key routed to the TV (Vol+): 04, a counter,
// 00, the HDMI-CEC code, 01. Meaning **unverified**.
export function parseUeiVendor(body) {
	if (body.length === 5 && body[0] === 0x04 && body[2] === 0x00 && body[4] === 0x01) {
		return { counter: body[1], keyCode: body[3], keyName: cecKeyName(body[3]) ?? `CEC ${hex(body[3])}` };
	}
	return null;
}

// Decode a (plaintext) data frame body for the given profile.
export function parseProfile(profileId, body) {
	if (!body.length) {
		return { profile: profileName(profileId), command: 'empty' };
	}
	try {
		if (profileId === PROFILE.ZRC10) {
			return parseZrc10(body);
		}
		if (profileId === PROFILE.ZID) {
			return parseZid(body);
		}
		if (profileId === PROFILE.GDP || profileId === PROFILE.ZRC20) {
			const fcf = body[0];
			const id = fcf & 0x0f;
			const gdp = profileId === PROFILE.GDP || Boolean(fcf & 0x40);
			const out = { profile: profileName(profileId), dataPending: Boolean(fcf & 0x80) };
			if (gdp) {
				out.command = GDP_CMD_NAMES[id] ?? `Command ${hex(id)}`;
				if (body.length > 1) {
					out.payload = toHex(body.subarray(1));
				}
			} else if (id === 0x06) {
				out.command = 'Actions';
				out.actions = parseZrc20Actions(body);
				const first = out.actions.find((a) => a.key);
				if (first) {
					out.key = first.key;
					out.keyName = first.keyName;
					out.keyAction = first.type;
				}
			} else {
				out.command = `Command ${hex(id)}`;
				out.payload = toHex(body.subarray(1));
			}
			return out;
		}
	} catch (error) {
		return { profile: profileName(profileId), error: error.message, payload: toHex(body) };
	}
	return { profile: profileName(profileId), payload: toHex(body) };
}
