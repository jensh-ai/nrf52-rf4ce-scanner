# USB line protocol

The firmware enumerates as a USB composite device (VID `0x2FE3`, PID
`0x0005`, product "RF4CE scanner") with three functions:

- **CDC ACM serial port.** The baud rate is ignored, except that opening the
  port at **1200 baud** reboots into the UF2 bootloader. The link is open
  while the host has DTR set.
- **Vendor-specific interface for WebUSB** (since 1.8.0): class 0xFF, one
  bulk IN and one bulk OUT endpoint (64 bytes). No operating system binds a
  driver to it, so browsers can claim it where the kernel owns the CDC port
  (Android, desktop Linux). The host opens the link with the vendor control
  request `0x01` to the interface (`bmRequestType` 0x41, `wValue` 1,
  `wIndex` = interface number) and closes it with `wValue` 0. Bulk IN
  carries the output in packets of up to 64 bytes, bulk OUT the commands.
- **HID** keyboard and consumer control (forwarded remote keys).

Both links carry the same protocol. Output goes to every open link; frames
that arrive while no link is open are discarded.

All traffic is ASCII text, one message per line, terminated by `\n`.

## Device → host

### Frames

```
psdu: <hex> power: <rssi> lqi: <lqi> time: <us> channel: <channel>
```

| Field | Meaning |
|---|---|
| `psdu` | Received frame, lowercase hex, without the FCS (the radio already checked it; frames with a bad FCS are not reported). Firmware 1.0.0 wrongly appended two bytes here: the radio stores RSSI/LQI in place of the FCS |
| `power` | RSSI in dBm, `-32768` if unknown |
| `lqi` | Link quality indicator, 0–255 |
| `time` | Microseconds since boot, taken when the frame was handed over by the radio driver |
| `channel` | Channel the radio was tuned to at that moment (11–26) |

Up to the `time` field this is the format of Zephyr's IEEE 802.15.4 sniffer
sample, so its Wireshark extcap script can read it too.

### Replies and status

Lines starting with `# `:

| Line | When |
|---|---|
| `# version rf4ce-scanner <version>` | On `version` and whenever the host opens the port |
| `# status channel=<n> scan=<ms> running=<0/1> received=<n> dropped=<n> overflow=<n>` | On `status` and when the port is opened. `scan` is the dwell time per channel, 0 on a fixed channel. `dropped` counts all lost frames; `overflow` the part lost because the host did not read fast enough |
| `# ok <command> [<argument>]` | Command accepted |
| `# error <text>` | Command rejected |

### Box mode (target)

| Line | When |
|---|---|
| `# target on=<0/1> channel=<n> pan=0x<pan> short=0x<addr> ieee=<eui64> pairing=<s>` | On `target status` and `target on`: own addresses; `pairing` is the remaining pairing time in seconds |
| `# target discovery from=<eui64> pan=0x<pan> vendor=0x<id> security=<0/1> profiles=<n> requested=0x<type> response=<err>` | A discovery request was answered; `response` 0 means the controller acknowledged the response |
| `# target paired controller=<eui64> target=<eui64> short=0x<addr> pan=0x<pan> secured=<0/1> verified=<0/1> key=<hex or ->` | After the key seeds (`verified=0`) and again when the controller's first secured ping decrypted (`verified=1`). Also listed by `target status` |
| `# target data short=0x<addr> type=<nwk type> profile=0x<id> counter=<n> payload=<hex> secured=<0/1> [vendor=0x<id>]` | Payload of a data (type 1) or vendor (type 3, with `vendor`) frame from a paired controller: decrypted for a secured pairing, as received for an unsecured one. Repetitions (same or older frame counter) are dropped |
| `# target mic error short=0x<addr> counter=<n>` | A secured frame did not authenticate with the pairing key |
| `# target response vendor=<auto or 0x<id>:<string>> caps=<auto or 0x..> devtype=<auto or 0x..> profiles=<auto or hex> user=<- or hex>` | With `target status` and after each override command: what discovery and pair responses announce |
| `# target timing rsp=<ms> first=<ms> gap=<ms> tries=<n> retry=<ms> alloc=<auto or 0x<addr>> seeds=<seed 0>,<other seeds> seedack=<on/off> seedhop=<on/off> power=<default or dBm>` | With `target status` and after `target timing` / `addr` / `seeds` / `seedack` / `seedhop` / `power`: pairing pauses and tries, network address given to the controller, key seed addressing (`long`, `long-own` or `short`), acknowledgement request, channel hopping and transmit power |
| `# target channel=<n> seed=<i>` | With `target seedhop on`: key seed `i` was acknowledged on channel `n`, which is now the own channel |
| `# target round end requests=<n>` | The controller sent no discovery request for 3 s after `n` of them: one discovery round (one press of its pairing key) is over |
| `# target sweep step=<i> of=<n> name=<variant>` | Sweep: variant `i` (0-based) of `n` is active, pairing is open; also listed by `target status` |
| `# target sweep hit step=<i> name=<variant>` | Sweep: a pair request arrived while variant `i` was active; the sweep stops and pairing continues |
| `# target sweep done` | Sweep: all variants tried without a pair request; pairing is closed |
| `# target unpaired short=0x<addr>` | The controller sent an unpair request |
| `# target pair response not acknowledged: <err>`, `# target key seeds failed: <err>` | Pairing aborted |
| `# target saved pairs=<n> on=<0/1>` | About 1 s after box mode, the pairing table or the response overrides changed: the state was written to flash (Zephyr settings, storage partition) |
| `# error target save: <err>` | Writing the state to flash failed |
| `# tx <hex> err=<err>` | Every frame the firmware sends (PSDU without FCS); `err` 0 = sent and, where requested, acknowledged; -35 (`-ENOMSG` in Zephyr) = no acknowledgement |

### USB keyboard (hid)

| Line | When |
|---|---|
| `# hid report=<hex> err=<err>` | A HID report was handed to USB: report ID 1 = keyboard (`01 <modifiers> 00 <6 usages>`), 2 = consumer control (`02 <usage LE16>`); `err` 0 = queued for the host, -11 (`-EAGAIN`) = USB not configured or suspended |
| `# hid enabled=<0/1>` | Reply to `hid`, `hid on`, `hid off` |

EUI-64 addresses are written MSB first (`f4:ce:36:…`), as Wireshark shows
them; on air they are little endian.

## Host → device

Input lines starting with `#` or `psdu:` are ignored: they are the
firmware's own output echoed back by a host tty that is not yet in raw mode.

| Command | Effect |
|---|---|
| `channel <11-26>` | Listen on one channel; ends a scan |
| `scan [dwell_ms]` | Hop over all channels, `dwell_ms` (10–60000, default 300) on each; order 15, 20, 25, then the rest. This is the state after power-up |
| `start` / `stop` | Switch the receiver on / off |
| `status` | Report the status line |
| `version` | Report the firmware version |
| `bootloader` | Reboot into the UF2 bootloader |
| `help` | List the commands |
| `hid [on \| off]` | Forward key presses of paired remotes to the USB keyboard (default on, not saved); `off` releases every held key first |
| `target on [channel]` | Box mode: fixed channel (default 15, or the current fixed channel), own PAN/short/long address as filter, automatic acknowledgements on |
| `target pair [seconds]` | Answer discovery and pair requests for this long (default 60) |
| `target off` | Back to a pure sniffer (no acknowledgements, no transmissions) |
| `target sweep [start]` | Try the built-in response variants (`docs/protocols/rf4ce.md`), one discovery round each, beginning with `start` (default 0). Pairing stays open; the next variant becomes active when a round ends. Needs box mode |
| `target sweep off` | Stop the sweep and close pairing |
| `target forget` | Clear the pairing table, in RAM and in flash |
| `target status` | Report state, response overrides and pairing table |
| `target vendor <hex id> [string] \| auto` | Vendor ID and vendor string (up to 7 characters) in the responses; `auto` mirrors the controller's |
| `target user <text> \| -` | User string (up to 15 characters, no spaces) in the responses; `-` sends none (default) |
| `target userhex <hex>` | User string as up to 15 raw bytes, e.g. a GDP class descriptor layout |
| `target caps <hex> \| auto` | Node capabilities byte (bit 0 target, 1 mains, 2 security, 3 channel normalization); `auto` = target + mains + the controller's security bit |
| `target devtype <hex> \| auto` | Announced device type; `auto` = the requested one, set-top box (0x09) for "all" |
| `target timing <rsp_ms> <first_ms> <gap_ms> [tries] [retry_ms]` | Pairing timing: pause before the pair response, between pair response and first key seed, between key seeds (each 0–5000 ms); tries per frame (1–255, default 16) and pause between tries (default 10 ms). Defaults `0 0 0 16 10` |
| `target addr <own hex> [<allocated hex> \| auto]` | Own network (short) address (default 0x0000) and the address the pair response allocates to the controller (`auto`: 0x0001 + table slot) |
| `target seeds <seed 0> [<other seeds>]` | How key seeds are addressed, each `long` (the controller's long address on its PAN from the pair request, default; 0xffff for the Horizon remote), `long-own` (its long address on the own PAN) or `short` (the allocated short address on the own PAN). One value applies to all seeds |
| `target seedack on \| off` | `off` sends key seeds without acknowledgement request, each once (retried only if the channel is busy), with the `target timing` gap in between (default `on`: acknowledged, retried) |
| `target seedhop on \| off` | `on`: retry an unacknowledged key seed on the next of channels 15, 20, 25; the channel that acknowledges becomes the own channel (default `off`) |
| `target power <dBm> \| default` | Transmit power (-40 to 8 dBm, clamped by the driver) for pair response and key seeds; afterwards back to 0 dBm. `default` leaves the power alone |
| `target preset horizon \| none` | Response overrides for a known remote: `horizon` = user string `SMT-G7400`, node capabilities 0x03 (the Horizon remote then pairs without security); `none` clears all overrides |
| `target profiles <hex bytes> \| auto` | Announced profile IDs, e.g. `0201` for ZID + ZRC 1.0; `auto` mirrors the controller's |

Since firmware 1.6.0 the scanner is a USB composite device: the CDC ACM
serial port for this protocol plus a HID keyboard and consumer control.
Data frames from paired remotes become HID reports (`firmware/src/keys.c`):
ZID keyboard reports are forwarded as they are (symbol keys arrive as
German-layout combinations such as AltGr+Q for `@`, so the host needs a
German layout), ZRC 1.0 keys (HDMI-CEC
codes) are mapped: arrows, Select/OK/Enter → Enter, Exit → Escape, digits,
Channel up/down → Page Up/Down, colour keys F1–F4 → F1–F4 as keyboard keys;
Power, volume, mute and transport keys as consumer controls; Root menu →
AC Home. A ZRC key is released after 500 ms without repeat. Vendor frames
(the UEI notices) are not forwarded.

The radio always runs in promiscuous mode, so all frames are reported in
both modes. Outside box mode automatic acknowledgements are off and the
firmware never transmits.

Since firmware 1.5.0 box mode (on/off and channel), the response overrides
and the pairing table survive a reset: they are stored in flash, and if box
mode was on when last saved, the firmware switches it on again at boot,
without a command, and acknowledges frames from paired controllers. Pairing
itself is never reopened at boot. `target off` (saved as off) or `target
forget` stop this.
