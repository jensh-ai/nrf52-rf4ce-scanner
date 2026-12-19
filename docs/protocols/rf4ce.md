# RF4CE as decoded here

RF4CE (ZigBee RF4CE) runs on IEEE 802.15.4 at 2.4 GHz and uses only
channels **15, 20 and 25** (2425, 2450, 2475 MHz). Devices may switch
between them ("frequency agility"); the scanner follows only if it is
scanning, so after a lock on one channel a remote that moves away is lost
until the scan is restarted.

**Status:** the decoders are tested against synthetic frames and, for
CCM*, against OpenSSL. Byte orders in the security inputs follow the
specification and Wireshark's RF4CE dissector; decryption of real frames is
**unverified** (no pairing captured yet).

## Observed: Horizon remote (Samsung KWR153703)

The remote of the Horizon boxes (Samsung SMT-C5400/G7400/G7401) does use
RF4CE. A key press seen with this scanner:

```
61 88 5b 15 70 71 17 01 4b | 2d 58 24 06 00 01 | 75 53 | 12 60 1f fe
MAC header                 | NWK header        | data  | MIC
```

- MAC: data frame, ack request, PAN ID compression, short addresses;
  PAN 0x7015, remote 0x4b01 → box 0x1771
- NWK frame control 0x2d: data, **secured**, protocol version 1, and the
  **reserved bit 5 set** (Wireshark's heuristic rejects such frames; this
  decoder accepts them and marks the bit)
- Profile 0x01 (ZRC 1.0), frame counter 0x00062458, two bytes of
  ciphertext (command and key code) and a 4-byte MIC
- Seen on channels **11 and 26**, not only the standard 15/20/25. One key
  press is repeated about every 10 ms with the same frame counter and
  increasing MAC sequence numbers (with gaps, so probably sent on other
  channels in between) — what a remote does while it gets no
  acknowledgement

## Detection

RF4CE has no identifier of its own. Like Wireshark's heuristic, an
802.15.4 data frame without MAC security is treated as RF4CE if its payload
starts with a valid NWK frame control field: frame type 1–3, protocol
version 1, reserved bit 5 clear, and the payload is long enough for the
header (plus MIC if secured).

## Network layer

| Offset | Size | Field |
|---|---|---|
| 0 | 1 | Frame control: bits 0–1 frame type (1 data, 2 command, 3 vendor specific), bit 2 security, bits 3–4 protocol version, bits 6–7 channel designator (0 none, 1 → 15, 2 → 20, 3 → 25) |
| 1 | 4 | Frame counter (little endian) |
| 5 | 1 | Profile ID (data and vendor frames): 0x00 GDP, 0x01 ZRC 1.0, 0x02 ZID, 0x03 ZRC 2.0 |
| 6 | 2 | Vendor ID (vendor frames only), e.g. 0x0003 Samsung |
| … | n | Payload; with security: ciphertext followed by a 4-byte MIC |

### Commands (frame type 2)

| ID | Command | Payload |
|---|---|---|
| 0x01 | Discovery request | node capabilities, vendor ID + 7-byte vendor string, application capabilities (+ 15-byte user string, device types, profiles), requested device type |
| 0x02 | Discovery response | status, node capabilities, vendor info, application capabilities, discovery LQI |
| 0x03 | Pair request | NWK address, node capabilities, vendor info, application capabilities, **key exchange transfer count** |
| 0x04 | Pair response | status, allocated NWK address (for the controller), NWK address (of the target), node capabilities, vendor info, application capabilities |
| 0x05 | Unpair request | – |
| 0x06 | Key seed | sequence number, 80 bytes seed data |
| 0x07 / 0x08 | Ping request / response | options, 4-byte payload |

Pairing frames use long (EUI-64) MAC addresses: the pair request goes from
the controller (remote) to the target (box); the key seeds go from the
target to the controller.

## Security

Secured frames use AES-128 CCM* with security level 5 (encryption, 32-bit
MIC):

- **Nonce** (13 bytes): source EUI-64 ‖ frame counter ‖ `0x05`
- **Additional data**: NWK frame control ‖ frame counter ‖ destination EUI-64
- Addresses and the frame counter in over-the-air byte order (little endian)

The **link key** comes from the key seed exchange right after pairing. The
pair request announces `n` (key exchange transfer count); the target then
sends `n + 1` key seed commands with sequence numbers 0…n. A seed that the
controller does not acknowledge is sent again with the same sequence number
and new content, so per sequence number only the last received seed counts.
The key is the XOR of all seeds (80 bytes), folded to 16 bytes by XORing its
five 16-byte blocks.

The seeds travel in plaintext; anyone who receives all of them knows the
key. A missed or wrong seed gives a wrong key — frames then stay marked as
encrypted, and pairing again is the fix.

After pairing, data frames usually carry short MAC addresses. The decoder
does not need to map them: it tries each known key with its
controller/target pair in both directions, and the MIC tells which one is
right.

GDP 2.0 devices may replace the pairing key with a new one via the GDP *key
exchange* command, which needs a vendor secret. This is not implemented.

## Profiles

### ZRC 1.0 (profile 0x01)

| Offset | Field |
|---|---|
| 0 | Frame control: bits 0–3 command (1 pressed, 2 repeated, 3 released, 4/5 command discovery) |
| 1 | RC command code: HDMI-CEC user control code (e.g. 0x30 Channel Up, 0x41 Volume Up, 0x20–0x29 digits) |
| 2… | Optional payload |

### ZRC 2.0 (profile 0x03) and GDP (0x00)

Frame control bits 0–3 command ID, bit 6 GDP command, bit 7 data pending.
ZRC 2.0 command 0x06 *Actions* carries action records: action control
(bits 0–1: 1 start, 2 repeat, 3 atomic; bits 4–7 modifiers GUI/Alt/Shift/Ctrl),
payload length, action bank, action code, vendor ID (vendor banks only),
payload. Bank 0x00 uses the HDMI-CEC codes. GDP commands are named but their
payload is shown raw.

### Vendor specific frames (frame type 3)

Shown as vendor, profile and raw payload — many set-top box remotes put
their own key codes here.

## Box mode: the scanner as target

Without the original receiver, the firmware can play the target itself so a
remote pairs with it (`target on`, `target pair`). It follows the standard
push-button pairing of ZRC 1.0 and mirrors what the controller asks for:

| Step | Frame | Firmware |
|---|---|---|
| 1 | Discovery request (controller → broadcast, long source address) | Answers with a discovery response: node capabilities target + mains powered (+ security if the controller has it), the controller's own vendor ID and vendor string, one device type (the requested one, set-top box for "all"), the controller's profile list |
| 2 | Pair request (controller → target's long address) | Pair response: success, allocated short address 0x0001…, own short address 0x0000 |
| 3 | – | n + 1 key seeds of 80 random bytes (n from the pair request). A seed that is not acknowledged is replaced by a new one with the same sequence number, up to 4 tries; only acknowledged seeds go into the key |
| 4 | Ping request, secured | Decrypts it with the derived key and answers with a secured ping response carrying the same payload; marks the pairing as verified |
| 5 | Secured data | Decrypted and reported; ZRC 1.0 command discovery requests are answered with "all commands supported" |

Own addresses come from the chip ID: EUI-64 `f4:ce:36:…`, PAN ID derived
from it. The reserved NWK frame control bit 5 is mirrored from the
controller's frames. The pairing table lives in RAM only.

The same steps run on the host in `test/firmware.test.js` (firmware C code
against the JavaScript decoders and OpenSSL). **Unverified with a real
remote:** whether the Horizon remote pairs with a standard ZRC 1.0 target at
all. Its manual asks to aim at the box while holding the pairing key, so
part of the pairing may use infrared, and the remote may expect vendor
specific data in the discovery response.

### First pairing attempt with the Horizon remote

Holding the key with the two circular arrows (bottom right of the keyboard
side) starts discovery. Observed on channel 15:

- Controller EUI-64 `00:15:5f:00:3d:3f:f1:67`; the prefix 00:15:5F belongs
  to GreenPeak Technologies, so the radio is a GreenPeak chip
- Vendor 0x10EF "UEIC" (Universal Electronics), user string
  `URC184210-01R00`, node capabilities 0x0c (security, channel
  normalization), device type remote control, profiles **ZID (0x02) and
  ZRC 1.0 (0x01)**, search device type 0xff (all)
- One discovery request per second on this channel for about 26 s; the MAC
  sequence number advances by 5 per second, so it probably cycles over five
  channels (it was also seen on 11 and 26)
- The firmware's discovery responses (mirrored vendor, set-top box, ZID +
  ZRC 1.0, no user string) were **acknowledged** by the remote, but no pair
  request followed: the remote rejects the content, not the timing
- Its key presses use profile ZID (keyboard side, presumably HID reports)
  and ZRC 1.0 (front side)

The response content can be changed at run time (`target vendor`, `user`,
`userhex`, `caps`, `devtype`, `profiles`) to find what the remote expects.

### Sweep over response variants

Each press of the remote's pairing key gives one discovery round of about
30 s. `target sweep` changes the response after every round, so the remote
only needs to be pressed again and again. A round counts as over when the
controller has sent no discovery request for 3 s. Built-in variants, in this
order (everything not listed mirrors the controller):

| Step | Name | Response |
|---|---|---|
| 0 | `caps-0f` | Node capabilities 0x0f: target, mains, security, channel normalization |
| 1 | `zrc10-only` | Profiles: ZRC 1.0 |
| 2 | `zid-only` | Profiles: ZID |
| 3 | `zrc10-first` | Profiles: ZRC 1.0, ZID (reversed order) |
| 4 | `caps-0f-zrc10-only` | Steps 0 and 1 combined |
| 5 | `samsung-caps-0f` | Vendor 0x0003 "SAMSUNG", capabilities 0x0f |
| 6 | `user-model` | User string `SMT-G7400` |
| 7 | `user-gdp-class` | User string in the GDP 2.0 discovery response layout: `HORIZON `, NUL, 2 reserved bytes, class descriptors 0x01 (button press indication) ×3, LQI threshold 0 |
| 8 | `samsung-user-gdp-class` | Steps 5 (vendor only) and 7 combined |
| 9 | `devtype-tv` | Device type television (0x02) |
| 10 | `no-security` | Capabilities 0x03: no security |
| 11 | `user-model-no-security` | Steps 6 and 10 combined: the Horizon remote pairs (unsecured), also `target preset horizon` |

Already tried by hand without success: mirrored vendor (UEIC), Samsung
vendor alone.

### Sweep result (firmware 1.3.0, 2026-12-19)

Steps 0–5 (about 30 acknowledged responses each, step 0 only for the end of
a round): no pair request. Step 6 `user-model` (user string `SMT-G7400`,
everything else mirrored, node capabilities 0x07): the remote sends a
**pair request**, reproducibly, the second time right after the first
discovery response. Steps 7–10 were not tried, the sweep stops at a hit.
Whether the model name matters or any user string does is **unverified**.

The pair request (MAC: long addresses, to the target's PAN and EUI-64,
from PAN 0xffff): source network address 0xfffe, the same node info as in
the discovery request, key exchange transfer count **0x24** (37 key seeds).

Both attempts then failed on timing, not content:

1. Pair response acknowledged, key seed 0 acknowledged, key seed 1 not
   acknowledged in four tries sent back to back (about 30 ms).
2. Pair response (sent 4 ms after the pair request, one try) not
   acknowledged.

After a failure the remote ends the round about 200 ms later with its
vendor broadcast (`01 e0 0f 1b 00 00`) and does not repeat the pair request.
Firmware 1.3.1 therefore retries pair response and each key seed up to 16
times with 10 ms pauses, a seed with the same content on every try
(**unverified** whether this is enough).

### Pairing attempts with firmware 1.3.1 and 1.3.2

All with step 6 `user-model`; the pair request comes right after the first
discovery response every time.

| Firmware, timing | Pair response | Seed 0 | Seed 1 |
|---|---|---|---|
| 1.3.1, no pauses, 16 tries 10 ms apart | ACK after 4 ms | ACK after 8 ms | no ACK, 16 tries over 250 ms |
| 1.3.2, `timing 0 100 0` | ACK | ACK after 108 ms | no ACK |
| 1.3.2, `timing 0 400 0` | ACK | ACK after 408 ms | no ACK |

The remote ends the round 2.33 s after its pair request in every case,
however late the seeds come. Its receiver is still on 400 ms after the pair
response, so the response is not rejected with the receiver switched off;
something changes with the first key seed. Seeds so far go to the
controller's long address on PAN 0xffff (its PAN from the pair request).
**Unverified** guess: after the pair response the remote takes over the
target's PAN and the allocated short address and filters on them. Firmware
1.3.3 makes the seed addressing selectable (`target seeds`).

With 1.3.3 (no pauses): seeds to the remote's long address on the target's
PAN 0x496d (PAN ID compression) or to the allocated short address 0x0001 on
that PAN: **seed 0 is not acknowledged** either way. At seed 0 the remote
only accepts its long address on PAN 0xffff; afterwards it acknowledges
nothing. Open (**unverified**): it switches addresses with seed 0, or it
expects the seeds without acknowledgement request. Firmware 1.3.4 can
address seed 0 and the others differently and send seeds without ACK
request (`target seeds <seed 0> <others>`, `target seedack off`).

With 1.3.4: seed 0 long on PAN 0xffff, the others short or long on the
target's PAN: seed 1 not acknowledged either. Without acknowledgement
request (10 ms gap) the firmware aborted on a busy channel (`-16`, CCA)
after seeds 3 and 23; no ping from the remote.

The RF4CE specification (ZigBee document 094945r00ZB, 2009, public)
settles part of this:

- Key seeds (Table 42): source and destination long, destination PAN
  0xffff, acknowledgement requested, transmit power at most
  nwkcMaxSecCmdTxPower; `macMaxFrameRetries` 0 during the transfer, a
  seed without acknowledgement is resent with the same sequence number and
  new random data (3.5.11.1). That is what `target seeds long` does.
- The controller waits (n + 1) × nwkcMaxKeySeedWaitTime for all seeds
  (3.5.11.2); with n = 36 and 60 ms (3750 symbols in the Microchip ASF
  stack) that is 2.2 s, matching the 2.33 s after which the remote ends
  the round.
- The pair response's NWK frame control must carry the **channel
  designator of the target's base channel** (3.3.4.1; 1 for channel 15).
  Firmware up to 1.3.4 sent 0 ("not specified"). 1.3.5 sets it.

With 1.3.5 (designator 1 in the pair response, NWK frame control 0x6a):
no change, seed 0 acknowledged, seed 1 not. Seed 1 retried 100 times
20 ms apart: not one acknowledgement in 2.5 s, no frame from the remote on
channel 15 until its broadcast at the end of the round. After seed 0 the
remote cannot be reached on channel 15 for its whole seed timeout. Open
(**unverified**): it changes channel, or it rejects seed 0 (full transmit
power instead of nwkcMaxSecCmdTxPower? a vendor specific procedure of the
original box?) and only waits for the timeout. 1.3.6 adds `target seedhop`
(retries on channels 15, 20, 25) and `target power`.

With 1.3.6: `seedhop on` (16 tries of seed 1 cycling over 15, 20, 25): no
acknowledgement. `power -15`: seed 0 acknowledged at the second try, seed 1
not. One try for seed 1, then at once a scan over all channels (20 ms
each) until the end of the round: **no frame from the remote on any
channel** until its end-of-round broadcast (seen on channel 25). So after
seed 0 the remote is silent and does not listen; it does not move to
another channel. Most likely it rejects something at seed 0 (or the pair
response, processed by then) and only waits for its timeout
(**unverified**). Not tried yet: other addresses in the pair response
(`target addr`), other node capabilities or vendor together with the user
string, the sweep variants after step 6.

### Unsecured pairing works (firmware 1.3.6, 2026-12-19)

Response with user string `SMT-G7400` and node capabilities **0x03** (no
security bit), everything else mirrored (`target user SMT-G7400`,
`target caps 03`, `target pair 600`): the remote sends a pair request, the
pair response is acknowledged, there are no key seeds and pairing succeeds
(`secured=0`). Right after it the remote sends its vendor broadcast with
`01 e0 0e 1b 00 00` (after failed rounds `0f`, before a round `0c`; so
`0e` probably means success, **unverified**).

From then on the remote sends its key presses **unsecured to the target**:
MAC data frame, PAN ID compression, short addresses, PAN 0x496d (the
target's), from 0x0001 (allocated) to 0x0000, acknowledgement requested.
NWK frame control 0x29 (data) or 0x2b (vendor data), reserved bit 5 set.
Verified by pressing known keys:

| Keys | Profile | Payload | Meaning |
|---|---|---|---|
| Keyboard side, A B C | 0x02 ZID | `05 01 02 00 04 00 00 00 00 00`, then the same with `00` | HID keyboard usage (A = 0x04, B = 0x05, C = 0x06) at offset 4, then release (all zero). The leading `05 01 02 00` is not decoded yet |
| Front, 1 2 3 | 0x01 ZRC 1.0 | `01 21`, `02 21` (repeated while held), `03 21` | User control pressed / repeated / released, HDMI-CEC code (1 = 0x21) |
| OK | 0x01 ZRC 1.0 | `01 2b` ... `03 2b` | CEC 0x2B (Enter); the remote's "Box" LED blinks |
| Vol+ | 0x01, vendor 0x10EF | `04 nn 00 41 01` three times, 0.5 s apart, `nn` counting up | The "TV" LED blinks: volume goes to the TV (presumably infrared) and the box only gets this notice with CEC 0x41 (Volume Up) about 1 s later (**unverified** meaning) |

Each key frame is sent once when acknowledged; occasionally the same frame
(same NWK frame counter) appears twice.

Firmware 1.4.0 reports these frames as `# target data ... secured=0`; the
app decodes the ZID keyboard report (HID usages, `src/protocol/hid.js`),
ZRC 1.0 keys (CEC codes) and the UEI notice. Verified with 1.4.0: offset 3
is the HID modifier byte. The remote has no Shift key: symbol keys are
sent as modifier combinations of the German keyboard layout, e.g. `@` as
AltGr+Q (`40 14`) and `(` as right Shift+8 (`20 25`); Caps Lock is a key
of its own (usage 0x39); the colour keys come over ZRC 1.0 as CEC F1-F4 (blue 0x71, red 0x72,
green 0x73, yellow 0x74). The ZID header `05 01 02` is still **unverified**.
