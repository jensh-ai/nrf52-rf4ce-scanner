// Replaces navigator.serial with a port that behaves like the scanner
// firmware and plays back window.__demoLines (see demo-lines.js): .scan once
// the page starts a scan, .target once it opens pairing in box mode. Inject before the page scripts, e.g. with Playwright's
// page.add_init_script().

(() => {
	const enc = new TextEncoder();
	let controller;
	let channel = 15;
	let scan = 300;

	const emit = (text) => controller?.enqueue(enc.encode(text + '\n'));

	function play(name) {
		const lines = window.__demoLines?.[name] ?? [];
		lines.forEach((l, i) => setTimeout(() => emit(l), 200 + 150 * i));
	}

	function command(cmd) {
		(window.__commands ??= []).push(cmd.trim());
		const [name, arg] = cmd.trim().split(/\s+/);
		if (name === 'version') {
			emit('# version rf4ce-scanner 1.0.0 (fake)');
		} else if (name === 'scan') {
			scan = Number(arg);
			emit(`# ok scan ${arg}`);
			play('scan');
		} else if (name === 'channel') {
			channel = Number(arg);
			scan = 0;
			emit(`# ok channel ${arg}`);
		} else if (name === 'target') {
			// The demo script carries the firmware's own answers.
			if (arg === 'pair') {
				play('target');
			} else if (arg === 'sweep') {
				emit('# ok target sweep 0');
				emit('# target sweep step=0 of=12 name=caps-0f');
			} else if (['vendor', 'user', 'userhex', 'caps', 'devtype', 'profiles', 'timing', 'addr', 'seeds', 'seedack', 'seedhop', 'power', 'preset'].includes(arg)) {
				emit(`# ok target ${arg}`);
			} else if (arg === 'status') {
				// window.__fakeTargetOn simulates a scanner left in box mode.
				emit(`# target on=${window.__fakeTargetOn ? 1 : 0} channel=20 pan=0x1a2b short=0x0000 ieee=f4:ce:36:c3:11:22:33:44 pairing=0`);
				emit('# target timing rsp=0 first=0 gap=0 tries=16 retry=10 alloc=auto seeds=long,long seedack=on seedhop=off power=default');
			}
		} else if (name === 'hid') {
			emit(`# hid enabled=${arg === 'off' ? 0 : 1}`);
		} else if (name === 'status') {
			emit(`# status channel=${channel} scan=${scan} running=1 received=0 dropped=0 overflow=0`);
		} else {
			emit(`# error unknown command ${name}`);
		}
	}

	let pending = '';
	const port = {
		readable: null,
		writable: null,
		getInfo: () => ({ usbVendorId: 0x2fe3, usbProductId: 0x0005 }),
		async open() {
			this.readable = new ReadableStream({ start(c) { controller = c; } });
			this.writable = new WritableStream({
				write(chunk) {
					pending += new TextDecoder().decode(chunk);
					const parts = pending.split('\n');
					pending = parts.pop();
					parts.filter(Boolean).forEach(command);
				},
			});
		},
		async close() {},
		async setSignals() {},
	};

	Object.defineProperty(navigator, 'serial', {
		value: Object.assign(new EventTarget(), {
			requestPort: async () => port,
			getPorts: async () => [port],
		}),
	});
})();
