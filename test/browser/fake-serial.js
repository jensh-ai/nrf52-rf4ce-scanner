// Replaces navigator.serial with a port that behaves like the scanner
// firmware and plays back window.__demoLines (see demo-lines.js) once the
// page starts a scan. Inject before the page scripts, e.g. with Playwright's
// page.add_init_script().

(() => {
	const enc = new TextEncoder();
	let controller;
	let channel = 15;
	let scan = 300;

	const emit = (text) => controller?.enqueue(enc.encode(text + '\n'));

	function play() {
		const lines = window.__demoLines ?? [];
		lines.forEach((l, i) => setTimeout(() => emit(l), 200 + 150 * i));
	}

	function command(cmd) {
		const [name, arg] = cmd.trim().split(/\s+/);
		if (name === 'version') {
			emit('# version rf4ce-scanner 1.0.0 (fake)');
		} else if (name === 'scan') {
			scan = Number(arg);
			emit(`# ok scan ${arg}`);
			play();
		} else if (name === 'channel') {
			channel = Number(arg);
			scan = 0;
			emit(`# ok channel ${arg}`);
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
