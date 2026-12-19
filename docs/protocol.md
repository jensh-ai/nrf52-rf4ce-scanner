# USB line protocol

The firmware enumerates as a USB CDC ACM device (VID `0x2FE3`, PID `0x0005`,
product "RF4CE scanner"). The baud rate is ignored, except that opening the
port at **1200 baud** reboots into the UF2 bootloader. Output is only sent
while the host has DTR set (port open); frames that arrive while nobody
listens are discarded.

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

## Host → device

| Command | Effect |
|---|---|
| `channel <11-26>` | Listen on one channel; ends a scan |
| `scan [dwell_ms]` | Hop over all channels, `dwell_ms` (10–60000, default 300) on each; order 15, 20, 25, then the rest. This is the state after power-up |
| `start` / `stop` | Switch the receiver on / off |
| `status` | Report the status line |
| `version` | Report the firmware version |
| `bootloader` | Reboot into the UF2 bootloader |
| `help` | List the commands |

The radio runs in promiscuous mode with automatic acknowledgements switched
off: the scanner never transmits.
