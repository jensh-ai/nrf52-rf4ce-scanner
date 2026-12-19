// Export captured frames as a pcap file for Wireshark.
// Link type 230: IEEE 802.15.4 without FCS (the firmware strips it).

const LINKTYPE_IEEE802_15_4_NOFCS = 230;

export function buildPcap(frames) {
	const size = 24 + frames.reduce((n, f) => n + 16 + f.psdu.length, 0);
	const buf = new ArrayBuffer(size);
	const view = new DataView(buf);
	const bytes = new Uint8Array(buf);

	view.setUint32(0, 0xa1b2c3d4, true);	// magic, microsecond timestamps
	view.setUint16(4, 2, true);
	view.setUint16(6, 4, true);
	view.setInt32(8, 0, true);
	view.setUint32(12, 0, true);
	view.setUint32(16, 256, true);	// snap length
	view.setUint32(20, LINKTYPE_IEEE802_15_4_NOFCS, true);

	let offset = 24;
	for (const f of frames) {
		const us = Math.round(f.wallTimeMs * 1000);
		view.setUint32(offset, Math.floor(us / 1e6), true);
		view.setUint32(offset + 4, us % 1e6, true);
		view.setUint32(offset + 8, f.psdu.length, true);
		view.setUint32(offset + 12, f.psdu.length, true);
		bytes.set(f.psdu, offset + 16);
		offset += 16 + f.psdu.length;
	}
	return bytes;
}
