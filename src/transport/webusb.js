// WebUSB access: descriptor reading (identification) and byte streams over
// either the scanner's vendor-specific interface (no OS driver binds to it,
// so it works on Android and desktop Linux) or a CDC ACM interface (only
// where the OS serial driver does not own it: Windows without driver,
// Linux after unbinding cdc_acm, ChromeOS).

import { ByteStream } from './stream.js';

const CDC_SET_LINE_CODING = 0x20;
const CDC_SET_CONTROL_LINE_STATE = 0x22;
const VENDOR_CLASS = 0xff;
// Scanner firmware: vendor request that opens (1) / closes (0) the link.
const VENDOR_LINK_REQ_OPEN = 0x01;

function bulkEndpoints(alt) {
	return {
		epIn: alt.endpoints.find((ep) => ep.type === 'bulk' && ep.direction === 'in') ?? null,
		epOut: alt.endpoints.find((ep) => ep.type === 'bulk' && ep.direction === 'out') ?? null,
	};
}

// The scanner's vendor interface: class 0xff with a bulk endpoint pair.
function findVendorInterface(device) {
	const config = device.configuration ?? device.configurations?.[0];
	for (const iface of config?.interfaces ?? []) {
		const alt = iface.alternates[0];
		const { epIn, epOut } = bulkEndpoints(alt);
		if (alt.interfaceClass === VENDOR_CLASS && epIn && epOut) {
			return { number: iface.interfaceNumber, epIn, epOut };
		}
	}
	return null;
}

export class WebUsbDevice {
	static isSupported() {
		return 'usb' in navigator;
	}

	static async request() {
		// An empty filter list lets the user pick any device.
		const device = await navigator.usb.requestDevice({ filters: [] });
		return new WebUsbDevice(device);
	}

	constructor(device) {
		this.device = device;
	}

	get name() {
		return 'WebUSB';
	}

	get label() {
		const d = this.device;
		return d.productName || `${d.vendorId.toString(16).padStart(4, '0')}:${d.productId.toString(16).padStart(4, '0')}`;
	}

	hasCdc() {
		return (this.device.configurations ?? []).some((c) => c.interfaces.some((i) => i.alternates.some((a) => a.interfaceClass === 0x0A)));
	}

	hasVendorLink() {
		return findVendorInterface(this.device) !== null;
	}

	// Prefer the vendor link; fall back to CDC for older firmware.
	stream() {
		return this.hasVendorLink() ? new WebUsbVendorStream(this.device) : new WebUsbCdcStream(this.device);
	}
}

// Line protocol over the scanner's vendor-specific interface.
export class WebUsbVendorStream extends ByteStream {
	#open = false;
	#loop = null;

	constructor(device) {
		super();
		this.device = device;
		this.link = null;
	}

	get name() {
		return 'WebUSB';
	}

	get isOpen() {
		return this.#open;
	}

	async #setOpen(open) {
		await this.device.controlTransferOut({
			requestType: 'vendor', recipient: 'interface', request: VENDOR_LINK_REQ_OPEN,
			value: open ? 1 : 0, index: this.link.number,
		});
	}

	async open() {
		const d = this.device;
		if (!d.opened) {
			await d.open();
		}
		if (!d.configuration) {
			await d.selectConfiguration(1);
		}
		this.link = findVendorInterface(d);
		if (!this.link) {
			throw new Error('No vendor interface with bulk endpoints found');
		}
		await d.claimInterface(this.link.number);
		await this.#setOpen(true);
		this.#open = true;
		this.discardInput();
		this.#loop = this.#readLoop();
	}

	async #readLoop() {
		while (this.#open) {
			try {
				const result = await this.device.transferIn(this.link.epIn.endpointNumber, this.link.epIn.packetSize);
				if (result.data?.byteLength) {
					this._receive(new Uint8Array(result.data.buffer, result.data.byteOffset, result.data.byteLength));
				}
			} catch (error) {
				if (this.#open) {
					this.dispatchEvent(new CustomEvent('error', { detail: error }));
				}
				break;
			}
		}
	}

	async write(bytes) {
		const result = await this.device.transferOut(this.link.epOut.endpointNumber, bytes);
		if (result.status !== 'ok') {
			throw new Error(`USB transfer failed: ${result.status}`);
		}
	}

	async close() {
		if (!this.#open) {
			return;
		}
		this.#open = false;
		try {
			await this.#setOpen(false);
		} catch {
			// The device may already be gone.
		}
		try {
			await this.device.close();
		} catch {
			// Already gone.
		}
		await this.#loop;
	}
}

export class WebUsbCdcStream extends ByteStream {
	#open = false;
	#loop = null;

	constructor(device) {
		super();
		this.device = device;
		this.comm = null;
		this.data = null;
		this.epIn = null;
		this.epOut = null;
	}

	get name() {
		return 'WebUSB CDC';
	}

	get isOpen() {
		return this.#open;
	}

	#findInterfaces() {
		const config = this.device.configuration;
		for (const iface of config.interfaces) {
			const alt = iface.alternates[0];
			if (alt.interfaceClass === 0x02 && this.comm === null) {
				this.comm = iface.interfaceNumber;
			}
			if (alt.interfaceClass === 0x0A && this.data === null) {
				this.data = iface.interfaceNumber;
				for (const ep of alt.endpoints) {
					if (ep.type === 'bulk' && ep.direction === 'in') {
						this.epIn = ep;
					}
					if (ep.type === 'bulk' && ep.direction === 'out') {
						this.epOut = ep;
					}
				}
			}
		}
		if (this.data === null || !this.epIn || !this.epOut) {
			throw new Error('No CDC data interface with bulk endpoints found');
		}
	}

	async open(baudRate = 115200) {
		const d = this.device;
		if (!d.opened) {
			await d.open();
		}
		if (!d.configuration) {
			await d.selectConfiguration(1);
		}
		this.#findInterfaces();
		try {
			await d.claimInterface(this.data);
		} catch (error) {
			throw new Error(`Cannot claim the CDC data interface (${error.message}). The operating system's serial driver owns it: update the scanner firmware (1.8.0 or later has a WebUSB interface), or use "Connect serial port".`);
		}
		if (this.comm !== null) {
			try {
				await d.claimInterface(this.comm);
				const coding = new Uint8Array([baudRate & 0xFF, (baudRate >> 8) & 0xFF, (baudRate >> 16) & 0xFF, (baudRate >>> 24) & 0xFF, 0, 0, 8]);
				await d.controlTransferOut({ requestType: 'class', recipient: 'interface', request: CDC_SET_LINE_CODING, value: 0, index: this.comm }, coding);
				await d.controlTransferOut({ requestType: 'class', recipient: 'interface', request: CDC_SET_CONTROL_LINE_STATE, value: 0x03, index: this.comm });
			} catch {
				// Line coding is meaningless for USB-native CDC; DTR may matter, but
				// failing here should not prevent data transfer.
			}
		}
		this.#open = true;
		this.discardInput();
		this.#loop = this.#readLoop();
	}

	async #readLoop() {
		while (this.#open) {
			try {
				const result = await this.device.transferIn(this.epIn.endpointNumber, this.epIn.packetSize * 8);
				if (result.data?.byteLength) {
					this._receive(new Uint8Array(result.data.buffer, result.data.byteOffset, result.data.byteLength));
				}
			} catch (error) {
				if (this.#open) {
					this.dispatchEvent(new CustomEvent('error', { detail: error }));
				}
				break;
			}
		}
	}

	async write(bytes) {
		const result = await this.device.transferOut(this.epOut.endpointNumber, bytes);
		if (result.status !== 'ok') {
			throw new Error(`USB transfer failed: ${result.status}`);
		}
	}

	async close() {
		if (!this.#open) {
			return;
		}
		this.#open = false;
		try {
			await this.device.close();
		} catch {
			// Already gone.
		}
		await this.#loop;
	}
}
