// Turns a received PSDU into a decoded record: MAC header, RF4CE network
// layer, decrypted payload and profile command, plus a one-line summary.

import { FRAME_TYPE, addressText, parseMac } from './ieee802154.js';
import { NWK_FRAME, looksLikeRf4ce, parseCommand, parseNwkHeader, parseProfile, parseUeiVendor, profileName, vendorName } from './rf4ce.js';
import { toHex } from '../util/bytes.js';

function describeCommand(cmd) {
	const f = cmd.fields;
	switch (cmd.id) {
	case 0x01:
	case 0x02:
	case 0x03:
	case 0x04: {
		const parts = [];
		if (f.status) {
			parts.push(f.status);
		}
		if (f.vendor) {
			parts.push(`${f.vendor} "${f.vendorString}"`);
		}
		if (f.userString) {
			parts.push(`"${f.userString}"`);
		}
		if (f.deviceTypes?.length) {
			parts.push(f.deviceTypes.join(', '));
		}
		if (f.keyExchangeTransferCount !== undefined) {
			parts.push(`${f.keyExchangeTransferCount + 1} key seeds`);
		}
		return parts.join(' · ');
	}
	case 0x06:
		return `#${f.sequence}`;
	default:
		return '';
	}
}

export async function decodeFrame(frame, security) {
	const mac = parseMac(frame.psdu);
	const record = { ...frame, mac, kind: 'other', summary: '' };

	if (mac.error) {
		record.kind = 'invalid';
		record.summary = `802.15.4 ${mac.error}`;
		return record;
	}
	if (mac.frameType === FRAME_TYPE.ACK) {
		record.kind = 'ack';
		record.summary = `Ack seq ${mac.seq}`;
		return record;
	}

	const route = `${addressText(mac.srcPan, mac.src)} → ${addressText(mac.dstPan, mac.dst)}`;
	if (!looksLikeRf4ce(mac)) {
		record.summary = `${mac.typeName} ${route}${mac.security ? ' (MAC security)' : ''}`;
		return record;
	}

	const nwk = parseNwkHeader(mac.payload);
	record.kind = 'rf4ce';
	record.nwk = nwk;
	let body = nwk.body;

	if (nwk.security) {
		const result = security ? await security.decrypt(mac, nwk) : null;
		if (!result) {
			record.encrypted = true;
			record.summary = `RF4CE ${nwk.typeName}${nwk.profileId !== null ? ` ${profileName(nwk.profileId)}` : ''} encrypted · ${route}`;
			return record;
		}
		record.decrypted = true;
		body = result.plain;
	}
	record.plain = body;

	if (nwk.frameType === NWK_FRAME.COMMAND) {
		const cmd = parseCommand(body);
		record.command = cmd;
		if (!nwk.security) {
			security?.observeCommand(mac, cmd);
		}
		const detail = describeCommand(cmd);
		record.summary = `${cmd.name}${detail ? ` · ${detail}` : ''} · ${route}`;
	} else if (nwk.frameType === NWK_FRAME.DATA) {
		const profile = parseProfile(nwk.profileId, body);
		record.profile = profile;
		if (profile.key) {
			record.kind = 'key';
			record.summary = `${profile.keyName ?? profile.key} ${profile.keyAction ?? ''} · ${profile.profile}`;
		} else {
			record.summary = `${profile.profile} ${profile.command ?? ''} · ${route}`;
		}
	} else {
		const uei = nwk.vendorId === 0x10ef ? parseUeiVendor(body) : null;
		record.summary = uei
			? `UEI notice: ${uei.keyName} (key sent elsewhere, e.g. to the TV) · ${route}`
			: `Vendor ${vendorName(nwk.vendorId)} profile ${profileName(nwk.profileId)}: ${toHex(body)} · ${route}`;
	}
	return record;
}
