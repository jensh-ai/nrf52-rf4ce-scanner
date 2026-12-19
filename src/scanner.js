// Line protocol of the scanner firmware (docs/protocol.md): frames as
// "psdu: <hex> power: <dBm> lqi: <n> time: <us> channel: <n>", replies and
// status as lines starting with "# ".

import { fromHex } from './util/bytes.js';

const FRAME_RE = /^psdu: ([0-9a-f]*) power: (-?\d+) lqi: (\d+) time: (\d+)(?: channel: (\d+))?$/;
const RSSI_UNKNOWN = -32768;

export function parseLine(line) {
	const m = FRAME_RE.exec(line);
	if (m) {
		const rssi = Number(m[2]);
		return {
			type: 'frame',
			psdu: fromHex(m[1]),
			rssi: rssi === RSSI_UNKNOWN ? null : rssi,
			lqi: Number(m[3]),
			timeUs: Number(m[4]),
			channel: m[5] === undefined ? null : Number(m[5]),
		};
	}
	if (line.startsWith('# ')) {
		const text = line.slice(2);
		const reply = { type: 'reply', text };
		if (text.startsWith('status ')) {
			reply.status = {};
			for (const pair of text.slice(7).split(' ')) {
				const [k, v] = pair.split('=');
				reply.status[k] = Number(v);
			}
		} else if (text.startsWith('version ')) {
			reply.version = text.slice(8);
		} else if (text.startsWith('error ')) {
			reply.error = text.slice(6);
		} else if (text.startsWith('ok ')) {
			reply.ok = text.slice(3);
		} else if (text.startsWith('tx ')) {
			// Frame sent by the firmware in target mode: "tx <hex> err=<n>"
			const [, hexText, err] = text.split(' ');
			reply.tx = { psdu: fromHex(hexText), err: Number(err?.split('=')[1]) };
		} else if (text.startsWith('hid ')) {
			// "hid report=<hex> err=<n>" (report sent) or "hid enabled=<0/1>"
			reply.hid = {};
			for (const w of text.slice(4).split(' ')) {
				const [k, v] = w.split('=');
				reply.hid[k] = k === 'report' ? fromHex(v) : Number(v);
			}
		} else if (text.startsWith('target ')) {
			// "target <event> key=value ..." or "target on=1 channel=15 ..."
			const words = text.slice(7).split(' ');
			reply.target = { event: words[0].includes('=') ? 'state' : words[0], fields: {}, flags: [] };
			for (const w of words) {
				const i = w.indexOf('=');
				if (i > 0) {
					reply.target.fields[w.slice(0, i)] = w.slice(i + 1);
				} else if (w !== words[0]) {
					reply.target.flags.push(w);
				}
			}
		}
		return reply;
	}
	return { type: 'unknown', text: line };
}

// Splits a byte stream into lines (LF or CRLF).
export class LineSplitter {
	#pending = '';
	#decoder = new TextDecoder();

	push(bytes) {
		this.#pending += this.#decoder.decode(bytes, { stream: true });
		const parts = this.#pending.split('\n');
		this.#pending = parts.pop();
		return parts.map((l) => l.replace(/\r$/, '')).filter((l) => l.length);
	}
}

// Connects a ByteStream (Web Serial or WebUSB CDC) to the line protocol.
export class Scanner extends EventTarget {
	#splitter = new LineSplitter();
	#onData = (e) => this.#receive(e.detail);

	constructor(stream) {
		super();
		this.stream = stream;
		stream.addEventListener('data', this.#onData);
	}

	#receive(bytes) {
		for (const line of this.#splitter.push(bytes)) {
			const msg = parseLine(line);
			this.dispatchEvent(new CustomEvent(msg.type, { detail: msg }));
		}
		// Nobody reads the stream's own buffer; keep it empty.
		this.stream.discardInput();
	}

	async send(command) {
		await this.stream.write(new TextEncoder().encode(command + '\n'));
	}

	detach() {
		this.stream.removeEventListener('data', this.#onData);
	}
}
