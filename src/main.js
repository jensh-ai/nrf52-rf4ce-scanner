// UI: connection, radio control, decoded frames, key presses, link keys.

import { SerialTransport } from './transport/serial.js';
import { WebUsbDevice } from './transport/webusb.js';
import { Scanner } from './scanner.js';
import { decodeFrame } from './protocol/decoder.js';
import { SecurityContext, parseEui64, parseKey } from './protocol/security.js';
import { eui64Text, toHex } from './util/bytes.js';
import { buildPcap } from './pcap.js';

const MAX_FRAMES = 5000;
const MAX_LIST_ITEMS = 400;
const MAX_HISTORY = 100;
const STORAGE_KEY = 'nrf52-rf4ce-scanner.keys';

const $ = (id) => document.getElementById(id);

const state = {
	stream: null,
	scanner: null,
	frames: [],
	targetChannel: null,
	targetOn: false,
	targetStateSeen: null,	// resolves the first target state after connecting
	decodeQueue: Promise.resolve(),
	lastKey: null,
};

const security = new SecurityContext();

// ---- persistence -------------------------------------------------------

function loadKeys() {
	try {
		security.load(JSON.parse(localStorage.getItem(STORAGE_KEY) ?? '[]'));
	} catch {
		// Storage may be unavailable (private mode, sandbox); keys stay in memory.
	}
}

function saveKeys() {
	try {
		localStorage.setItem(STORAGE_KEY, JSON.stringify(security.toJSON()));
	} catch {
		// See loadKeys().
	}
}

// ---- log ---------------------------------------------------------------

function log(text) {
	const el = $('log');
	const time = new Date().toLocaleTimeString();
	el.textContent += `${time} ${text}\n`;
	if (el.textContent.length > 20000) {
		el.textContent = el.textContent.slice(-15000);
	}
	el.scrollTop = el.scrollHeight;
}

// ---- connection --------------------------------------------------------

function showSupport() {
	const parts = [];
	parts.push(WebUsbDevice.isSupported() ? 'WebUSB: yes' : 'WebUSB: no');
	parts.push(SerialTransport.isSupported() ? 'Web Serial: yes' : 'Web Serial: no');
	let hint = '';
	if (!WebUsbDevice.isSupported() && !SerialTransport.isSupported()) {
		hint = ' — this browser cannot talk to USB devices; use Chrome or Edge.';
	} else if (/Android/i.test(navigator.userAgent)) {
		hint = ' — on Android use "Connect USB" (WebUSB) with an OTG adapter.';
	} else {
		hint = ' — "Connect USB" needs scanner firmware 1.8.0 or later; "Connect serial port" works with every version.';
	}
	$('support').textContent = parts.join(' · ') + hint;
	$('btn-usb').disabled = !WebUsbDevice.isSupported();
	$('btn-serial').disabled = !SerialTransport.isSupported();
}

function setConnected(label) {
	const connected = Boolean(label);
	$('connection-status').textContent = connected ? `Connected: ${label}` : 'Not connected.';
	$('radio').hidden = !connected;
	$('btn-disconnect').hidden = !connected;
	$('btn-usb').hidden = connected;
	$('btn-serial').hidden = connected;
}

async function attach(stream, label) {
	state.stream = stream;
	state.scanner = new Scanner(stream);
	state.scanner.addEventListener('frame', (e) => onFrame(e.detail));
	state.scanner.addEventListener('reply', (e) => onReply(e.detail));
	state.scanner.addEventListener('unknown', (e) => log(`? ${e.detail.text}`));
	stream.addEventListener('error', (e) => {
		log(`connection error: ${e.detail?.message ?? e.detail}`);
		detach();
	});
	setConnected(label);
	log(`connected via ${stream.name}`);
	await send('version');
	// Box mode survives a reconnect: only (re)start the scan if it is off.
	const seen = new Promise((resolve) => {
		state.targetStateSeen = resolve;
		setTimeout(() => resolve(false), 1500);
	});
	await send('target status');
	if (!(await seen)) {
		await applyRadioSettings();
	} else {
		await send('status');
	}
}

async function detach() {
	const { scanner, stream } = state;
	state.scanner = null;
	state.stream = null;
	scanner?.detach();
	try {
		await stream?.close();
	} catch {
		// Already gone.
	}
	setConnected(null);
}

async function connectSerial() {
	try {
		const transport = await SerialTransport.request();
		await transport.open(115200);
		const info = transport.info();
		const id = info.usbVendorId === undefined ? 'serial port' : `serial ${info.usbVendorId.toString(16).padStart(4, '0')}:${info.usbProductId.toString(16).padStart(4, '0')}`;
		await attach(transport, id);
	} catch (error) {
		if (error.name !== 'NotFoundError') {
			log(`serial: ${error.message}`);
		}
	}
}

async function connectUsb() {
	try {
		const device = await WebUsbDevice.request();
		const stream = device.stream();
		await stream.open(115200);
		await attach(stream, `${device.label} (WebUSB)`);
	} catch (error) {
		if (error.name !== 'NotFoundError') {
			log(`USB: ${error.message}`);
		}
	}
}

async function send(command) {
	if (!state.scanner) {
		return;
	}
	try {
		await state.scanner.send(command);
	} catch (error) {
		log(`send failed: ${error.message}`);
	}
}

// ---- radio control -----------------------------------------------------

function fillChannels() {
	const select = $('channel');
	for (let ch = 11; ch <= 26; ch++) {
		const opt = document.createElement('option');
		opt.value = String(ch);
		opt.textContent = `${ch} (${2405 + 5 * (ch - 11)} MHz)${[15, 20, 25].includes(ch) ? ' RF4CE' : ''}`;
		select.append(opt);
	}
}

async function applyRadioSettings() {
	const channel = $('channel').value;
	await send(channel === 'scan' ? `scan ${$('dwell').value}` : `channel ${channel}`);
	await send('status');
}

function onReply(msg) {
	if (msg.tx) {
		// Frames the firmware sent in box mode go into the list, marked TX.
		onFrame({ psdu: msg.tx.psdu, rssi: null, lqi: 0, timeUs: 0, channel: state.targetChannel, tx: true, txErr: msg.tx.err });
		if (msg.tx.err) {
			log(`tx not acknowledged (${msg.tx.err})`);
		}
		return;
	}
	log(`# ${msg.text}`);
	if (msg.target) {
		onTarget(msg.target);
	}
	if (msg.status) {
		const s = msg.status;
		const mode = s.scan ? `scanning (${s.scan} ms per channel), now on ${s.channel}` : `channel ${s.channel}`;
		$('radio-status').textContent = `${mode} · ${s.received} received · ${s.dropped} dropped${s.running ? '' : ' · radio stopped'}`;
	}
}

// ---- box mode ----------------------------------------------------------

function fillTargetChannels() {
	const select = $('target-channel');
	for (let ch = 11; ch <= 26; ch++) {
		const opt = document.createElement('option');
		opt.value = String(ch);
		opt.textContent = `${ch}${[15, 20, 25].includes(ch) ? ' RF4CE' : ''}`;
		opt.selected = ch === 15;
		select.append(opt);
	}
}

function setTargetUi(on) {
	state.targetOn = on;
	$('btn-target-on').hidden = on;
	$('btn-target-pair').hidden = !on;
	$('btn-target-sweep').hidden = !on;
	$('btn-target-off').hidden = !on;
	$('target-channel').disabled = on;
	$('target-preset').disabled = on;
	// In box mode the radio stays on the box channel.
	$('channel').disabled = on;
	$('dwell').disabled = on;
	$('lock').disabled = on;
}

async function startTarget() {
	// The firmware answers "target on" with its state line; applyRadioSettings
	// must not move the radio away afterwards.
	state.targetChannel = Number($('target-channel').value);
	$('channel').value = String(state.targetChannel);
	await send(`target preset ${$('target-preset').value}`);
	await send(`target on ${state.targetChannel}`);
	await send('target pair 60');
	setTargetUi(true);
	$('target-status').textContent = `Box mode on channel ${state.targetChannel}, pairing open for 60 s: hold the remote's pairing key now.`;
}

async function stopTarget() {
	await send('target off');
	setTargetUi(false);
	$('target-status').textContent = 'Box mode is off; the scanner only listens.';
}

function onTarget(t) {
	const f = t.fields;
	if (t.event === 'state') {
		setTargetUi(f.on === '1');
		state.targetStateSeen?.(f.on === '1');
		state.targetStateSeen = null;
		if (f.on === '1') {
			state.targetChannel = Number(f.channel);
			$('target-channel').value = f.channel;
			const left = Number(f.pairing);
			$('target-status').textContent = `Box mode on channel ${f.channel} as ${f.ieee}${left ? `, pairing open for ${left} s` : ''}.`;
		}
	}
	if (t.event === 'discovery') {
		$('target-status').textContent = `Discovery request from ${f.from} (vendor ${f.vendor}) answered: ${f.response === '0' ? 'acknowledged' : `no ack (${f.response})`}.`;
	}
	if (t.event === 'paired') {
		const verified = f.verified === '1' ? ', key confirmed by the remote' : ', waiting for the remote to confirm the key';
		$('target-status').textContent = `Paired with ${f.controller} as 0x${f.short.slice(2)}${f.secured === '1' ? verified : ' (unsecured)'}. Press keys on the remote.`;
		if (f.secured === '1' && /^[0-9a-f]{32}$/.test(f.key)) {
			try {
				security.addKey({ key: parseKey(f.key), controller: parseEui64(f.controller), target: parseEui64(f.target), source: 'box mode' });
			} catch (error) {
				log(`cannot store key: ${error.message}`);
			}
		}
	}
	if (t.event === 'sweep') {
		if (t.flags.includes('hit')) {
			$('target-status').textContent = `Sweep: the remote sent a pair request with variant ${f.step} (${f.name})!`;
		} else if (t.flags.includes('done')) {
			$('target-status').textContent = 'Sweep: all variants tried, no pair request.';
		} else {
			$('target-status').textContent = `Sweep variant ${Number(f.step) + 1} of ${f.of} (${f.name}): hold the remote's pairing key now, until it stops searching (about 30 s).`;
		}
	}
	if (t.event === 'round') {
		log(`discovery round ended after ${f.requests} requests`);
	}
	if (t.event === 'mic') {
		$('target-status').textContent = 'A secured frame did not authenticate; pair again.';
	}
}

// ---- frames ------------------------------------------------------------

function onFrame(frame) {
	frame.wallTimeMs = Date.now();
	// Decode strictly in arrival order: pairing state depends on it.
	state.decodeQueue = state.decodeQueue.then(async () => {
		const record = await decodeFrame(frame, security);
		addRecord(record);
	}).catch((error) => log(`decode error: ${error.message}`));
}

function lockChannel(record) {
	if (state.targetOn || !$('lock').checked || $('channel').value !== 'scan' || record.channel === null) {
		return;
	}
	$('channel').value = String(record.channel);
	log(`RF4CE frame on channel ${record.channel}: stopping the scan there`);
	applyRadioSettings();
}

function addRecord(record) {
	state.frames.push(record);
	if (state.frames.length > MAX_FRAMES) {
		state.frames.shift();
	}
	$('frame-count').textContent = `(${state.frames.length})`;

	if ((record.kind === 'rf4ce' || record.kind === 'key') && !record.tx) {
		lockChannel(record);
	}
	if (record.kind === 'key' && !record.tx) {
		showKey(record);
	}
	if (visible(record)) {
		renderRecord(record);
	}
}

function visible(record) {
	if ($('hide-acks').checked && record.kind === 'ack') {
		return false;
	}
	if ($('only-rf4ce').checked && record.kind !== 'rf4ce' && record.kind !== 'key') {
		return false;
	}
	return true;
}

function jsonReplacer(key, value) {
	if (value instanceof Uint8Array) {
		return toHex(value);
	}
	return value;
}

function details(record) {
	const lines = [`PSDU ${toHex(record.psdu, ' ')}`];
	const mac = record.mac;
	if (!mac.error) {
		lines.push(`MAC ${mac.typeName} seq=${mac.seq} src=${mac.src?.text ?? '–'} dst=${mac.dst?.text ?? '–'} pan=${mac.dstPan?.toString(16) ?? '–'}${mac.ackRequest ? ' ack-request' : ''}`);
	}
	if (record.nwk) {
		const n = record.nwk;
		lines.push(`NWK ${n.typeName} counter=${n.frameCounter} security=${n.security}${n.profileId !== null ? ` profile=${n.profileId}` : ''}${n.channelDesignator ? ` next-channel=${n.channelDesignator}` : ''}${n.reservedBit ? ' reserved-bit-5' : ''}`);
	}
	if (record.decrypted) {
		lines.push(`decrypted ${toHex(record.plain, ' ')}`);
	}
	if (record.command) {
		lines.push(JSON.stringify(record.command, jsonReplacer, 1));
	}
	if (record.profile) {
		lines.push(JSON.stringify(record.profile, jsonReplacer, 1));
	}
	return lines.join('\n');
}

function renderRecord(record) {
	const list = $('frames');
	const li = document.createElement('li');
	li.className = `kind-${record.kind}${record.encrypted ? ' encrypted' : ''}${record.tx ? ' tx' : ''}`;
	const time = new Date(record.wallTimeMs).toLocaleTimeString();
	const rssi = record.rssi === null ? '' : ` ${record.rssi} dBm`;
	li.innerHTML = '<div class="meta"></div><div class="summary"></div>';
	li.querySelector('.meta').textContent = `${time} ch ${record.channel ?? '?'}${rssi} lqi ${record.lqi} · ${record.psdu.length} B`;
	li.querySelector('.summary').textContent = record.summary;
	li.addEventListener('click', () => {
		const open = li.querySelector('pre');
		if (open) {
			open.remove();
			return;
		}
		const pre = document.createElement('pre');
		pre.textContent = details(record);
		li.append(pre);
	});
	list.prepend(li);
	while (list.children.length > MAX_LIST_ITEMS) {
		list.lastElementChild.remove();
	}
}

function rerender() {
	const list = $('frames');
	list.textContent = '';
	const shown = state.frames.filter(visible).slice(-MAX_LIST_ITEMS);
	for (const record of shown) {
		renderRecord(record);
	}
}

// ---- key presses -------------------------------------------------------

function showKey(record) {
	const p = record.profile;
	const name = p.keyName ?? p.key;
	const action = p.keyAction;
	const history = $('key-history');

	if (action === 'repeated' || action === 'repeat') {
		if (state.lastKey && state.lastKey.name === name) {
			state.lastKey.count += 1;
			state.lastKey.el.textContent = `${state.lastKey.time} ${name} ×${state.lastKey.count}`;
		}
		return;
	}
	if (action === 'released') {
		return;
	}

	const last = $('last-key');
	last.textContent = name;
	last.classList.remove('muted');
	last.classList.add('fresh');
	setTimeout(() => last.classList.remove('fresh'), 400);

	const li = document.createElement('li');
	const time = new Date(record.wallTimeMs).toLocaleTimeString();
	li.textContent = `${time} ${name}${p.keyCode !== undefined ? ` (0x${p.keyCode.toString(16).padStart(2, '0')})` : ''} · ${p.profile}`;
	history.prepend(li);
	while (history.children.length > MAX_HISTORY) {
		history.lastElementChild.remove();
	}
	state.lastKey = { name, count: 1, el: li, time };
}

// ---- keys and pairing --------------------------------------------------

function renderKeys() {
	const list = $('key-list');
	list.textContent = '';
	security.keys.forEach((k, i) => {
		const li = document.createElement('li');
		li.textContent = `${toHex(k.key)} · controller ${eui64Text(k.controller)} · target ${eui64Text(k.target)} · ${k.source}`;
		const btn = document.createElement('button');
		btn.type = 'button';
		btn.className = 'secondary';
		btn.textContent = 'Remove';
		btn.addEventListener('click', () => security.removeKey(i));
		li.append(btn);
		list.append(li);
	});
}

function onPairing(e) {
	const d = e.detail;
	const who = `controller ${d.controller} → target ${d.target}`;
	const text = {
		started: `Pair request seen (${who}); waiting for ${d.expected} key seeds.`,
		response: `Pair response seen; ${d.received}/${d.expected} key seeds.`,
		seed: `Key seed #${d.sequence}: ${d.received}/${d.expected} received.`,
		key: `Link key derived from ${d.expected} key seeds (${who}).`,
	}[d.state];
	$('pairing-status').textContent = text;
	log(text);
}

function onKeyForm(e) {
	e.preventDefault();
	const error = $('key-error');
	try {
		security.addKey({
			key: parseKey($('key-value').value),
			controller: parseEui64($('key-controller').value),
			target: parseEui64($('key-target').value),
			source: 'manual',
		});
		error.hidden = true;
		e.target.reset();
	} catch (err) {
		error.textContent = err.message;
		error.hidden = false;
	}
}

// ---- export ------------------------------------------------------------

function savePcap() {
	if (!state.frames.length) {
		return;
	}
	const blob = new Blob([buildPcap(state.frames)], { type: 'application/vnd.tcpdump.pcap' });
	const a = document.createElement('a');
	a.href = URL.createObjectURL(blob);
	a.download = `rf4ce-${new Date().toISOString().replace(/[:.]/g, '-')}.pcap`;
	a.click();
	setTimeout(() => URL.revokeObjectURL(a.href), 1000);
}

// ---- firmware download -------------------------------------------------

// The Pages build puts the current firmware next to the app
// (.github/workflows/build.yml); a local checkout has none.
async function showFirmwareDownload() {
	try {
		const res = await fetch('firmware/version.json', { cache: 'no-cache' });
		if (!res.ok) {
			return;
		}
		const info = await res.json();
		const link = $('firmware-link');
		link.href = `firmware/${info.file}`;
		link.textContent = `version ${info.version} (${info.commit}, UF2)`;
		$('firmware-download').hidden = false;
	} catch {
		// No firmware published here.
	}
}

// ---- wiring ------------------------------------------------------------

function init() {
	fillChannels();
	fillTargetChannels();
	showFirmwareDownload();
	showSupport();
	loadKeys();
	renderKeys();

	security.addEventListener('keys', () => {
		renderKeys();
		saveKeys();
	});
	security.addEventListener('pairing', onPairing);

	$('btn-usb').addEventListener('click', connectUsb);
	$('btn-serial').addEventListener('click', connectSerial);
	$('btn-disconnect').addEventListener('click', detach);
	$('channel').addEventListener('change', applyRadioSettings);
	$('dwell').addEventListener('change', () => {
		if ($('channel').value === 'scan') {
			applyRadioSettings();
		}
	});
	$('btn-status').addEventListener('click', () => send('status'));
	$('btn-target-on').addEventListener('click', startTarget);
	$('btn-target-pair').addEventListener('click', async () => {
		await send('target pair 60');
		$('target-status').textContent = 'Pairing open for 60 s: hold the remote\'s pairing key now.';
	});
	$('btn-target-off').addEventListener('click', stopTarget);
	$('btn-target-sweep').addEventListener('click', () => send('target sweep'));
	$('cmd-form').addEventListener('submit', async (e) => {
		e.preventDefault();
		const cmd = $('cmd').value.trim();
		if (cmd) {
			log(`> ${cmd}`);
			await send(cmd);
		}
	});
	$('btn-bootloader').addEventListener('click', async () => {
		await send('bootloader');
		log('rebooting into the UF2 bootloader; copy the .uf2 file to the NICENANO drive');
	});
	$('only-rf4ce').addEventListener('change', rerender);
	$('hide-acks').addEventListener('change', rerender);
	$('btn-clear').addEventListener('click', () => {
		state.frames = [];
		$('frame-count').textContent = '';
		rerender();
	});
	$('btn-pcap').addEventListener('click', savePcap);
	$('key-form').addEventListener('submit', onKeyForm);

	navigator.serial?.addEventListener('disconnect', (e) => {
		if (state.stream?.port === e.target) {
			log('serial port disconnected');
			detach();
		}
	});
	navigator.usb?.addEventListener('disconnect', (e) => {
		if (state.stream?.device === e.device) {
			log('USB device disconnected');
			detach();
		}
	});

	// Test hook: feed parsed frames without hardware (see test/browser/).
	window.rf4ceScanner = { onFrame, security };
}

init();
