// Prints a JSON array of firmware output lines: a Zigbee frame, a complete
// RF4CE pairing with key seeds and secured ZRC 1.0 key presses.
//   node test/browser/demo-lines.js > /tmp/demo.json

import { randomBytes } from 'node:crypto';
import { deriveLinkKey } from '../../src/protocol/security.js';
import { toHex } from '../../src/util/bytes.js';
import { CONTROLLER, TARGET, macData, nwkHeader, pairRequest, pairResponse, keySeed, encryptNwk } from '../helpers.js';

let time = 1000000;
const line = (psdu, channel, rssi = -48) => `psdu: ${toHex(psdu)} power: ${rssi} lqi: 220 time: ${(time += 50000)} channel: ${channel}`;

const lines = [];
// Zigbee-like frame (NWK protocol version 2) on another channel
lines.push(line(macData(0x1234, 0xffff, Uint8Array.of(0x08, 0x10, 0xfd, 0xff, 0x34, 0x12, 0x1e, 0x99)), 11, -80));

const seeds = [randomBytes(80), randomBytes(80), randomBytes(80)];
lines.push(line(macData(CONTROLLER, TARGET, pairRequest(2)), 15));
lines.push(line(macData(TARGET, CONTROLLER, pairResponse(0x0001, 0x0000)), 15));
seeds.forEach((s, i) => lines.push(line(macData(TARGET, CONTROLLER, keySeed(i, s)), 15)));
lines.push(line(Uint8Array.of(0x02, 0x00, 0x05), 15));

const key = deriveLinkKey(seeds);
let counter = 10;
for (const [cmd, code] of [[1, 0x30], [2, 0x30], [2, 0x30], [3, 0x30], [1, 0x41], [3, 0x41], [1, 0x21], [3, 0x21]]) {
	const header = nwkHeader({ type: 1, security: true, counter: counter++, profile: 0x01 });
	const payload = cmd === 3 ? Uint8Array.of(cmd, code) : Uint8Array.of(cmd, code);
	lines.push(line(macData(0x0001, 0x0000, encryptNwk(key, header, payload, CONTROLLER, TARGET)), 15));
}
console.log(JSON.stringify(lines));
