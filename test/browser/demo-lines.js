// Prints firmware output lines as JSON: { scan: [...], target: [...] }.
// scan: a non-RF4CE frame, a complete RF4CE pairing with key seeds and
// secured ZRC 1.0 key presses. target: what box mode reports while a remote
// pairs with it, followed by secured key presses.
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
// Box mode: the firmware is the target.
const boxIeee = Uint8Array.from([0x44, 0x33, 0x22, 0x11, 0xc3, 0x36, 0xce, 0xf4]);
const boxKey = randomBytes(16);
const target = [
	'# ok target on 15',
	'# target on=1 channel=15 pan=0x1a2b short=0x0000 ieee=f4:ce:36:c3:11:22:33:44 pairing=0',
	'# ok target pair 60',
	line(macData(CONTROLLER, 0xffff, pairRequest(2), { pan: 0xffff }), 15),
	'# target discovery from=88:77:66:55:44:33:22:11 pan=0xabcd vendor=0x0003 security=1 profiles=1 requested=0x09 response=0',
	`# tx ${toHex(macData(boxIeee, CONTROLLER, pairResponse(0x0001, 0x0000)))} err=0`,
	`# target paired controller=88:77:66:55:44:33:22:11 target=f4:ce:36:c3:11:22:33:44 short=0x0001 pan=0x1a2b secured=1 verified=0 key=${toHex(boxKey)}`,
	`# target paired controller=88:77:66:55:44:33:22:11 target=f4:ce:36:c3:11:22:33:44 short=0x0001 pan=0x1a2b secured=1 verified=1 key=${toHex(boxKey)}`,
];
for (const code of [0x40, 0x22]) {
	const header = nwkHeader({ type: 1, security: true, counter: counter++, profile: 0x01 });
	target.push(line(macData(0x0001, 0x0000, encryptNwk(boxKey, header, Uint8Array.of(0x01, code), CONTROLLER, boxIeee), { pan: 0x1a2b }), 15));
}
console.log(JSON.stringify({ scan: lines, target }));
