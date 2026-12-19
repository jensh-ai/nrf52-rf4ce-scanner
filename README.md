# nrf52-rf4ce-scanner

**Open the app: [jensh-ai.github.io/nrf52-rf4ce-scanner](https://jensh-ai.github.io/nrf52-rf4ce-scanner/)**

Turn an RF4CE remote control into a USB keyboard and media remote: a
nice!nano (nRF52840) pairs with the remote in place of its receiver box and
forwards the key presses to the PC or phone as **USB HID** (keyboard and
consumer control). No driver and no app on the host; the browser app is only
needed once, for pairing.

It is also a sniffer: it receives RF4CE (and any other IEEE 802.15.4)
traffic and shows the decoded frames in the browser, on a PC or on an
Android phone over a USB OTG adapter.

## Quick start: remote as USB keyboard

1. Flash the firmware (**[download the UF2](https://jensh-ai.github.io/nrf52-rf4ce-scanner/firmware/nrf52-rf4ce-scanner-nice_nano.uf2)**,
   see [Build and flash](#build-and-flash)).
2. Open the app, connect (**Connect USB** or **Connect serial port**), and
   under **Scanner → Box mode** pick **Remote: Horizon** (it then pairs
   without security) and press **Start box mode & pair**.
3. Hold the remote's pairing key until it pairs.
4. Done: from now on the remote's keys arrive as USB key presses on whatever
   the nice!nano is plugged into. Pairing and box mode are stored in flash,
   so after a reset or on another computer it works without the app.

Keyboard keys are forwarded as they are (they assume a German layout);
remote keys are mapped: arrows, OK → Enter, Exit → Escape, digits, colour
keys → F1–F4, power, volume, mute and transport keys as media keys. The full
mapping is in `docs/protocol.md`.

## Repository layout

- **firmware/** – Zephyr application for the nice!nano: 802.15.4 radio in
  promiscuous raw mode, channel scan, one text line per frame over USB
  (CDC ACM and WebUSB); **box mode** in which it plays the receiver (RF4CE
  target) so a remote can pair with it, and HID forwarding of its keys
- **index.html, src/** – browser frontend (plain ES modules, no build step),
  served by GitHub Pages
- **docs/protocol.md** – the USB line protocol between firmware and browser
- **docs/protocols/rf4ce.md** – RF4CE frame formats, pairing and security
  as implemented here, and what is verified
- **containers/**, **scripts/build.sh** – reproducible firmware build with podman

## The remote

The Horizon remote (Samsung KWR153703, made by UEI) that this was built
with: front side with ZRC 1.0 keys, keyboard side with ZID (HID) keys; the
pairing key is the one with the two circular arrows at the bottom right of
the keyboard side.

![Horizon remote, front](docs/images/horizon-remote-front.jpg)

![Horizon remote, keyboard side](docs/images/horizon-remote-keyboard.jpg)

## What the app does

- Connects over **WebUSB** (Android Chrome, desktop Chrome/Edge, ChromeOS;
  firmware 1.8.0 or later) or **Web Serial**
  (desktop Chrome/Edge on Linux, macOS, Windows)
- Scans all 16 channels (RF4CE's 15, 20, 25 first) and stops on the first
  RF4CE frame, or listens on a fixed channel
- Decodes the 802.15.4 MAC header and the RF4CE network layer: discovery,
  pairing, key seeds, ping, data and vendor-specific frames
- **Key presses** of ZRC 1.0 (user control pressed/repeated/released) and
  ZRC 2.0 (actions) with HDMI-CEC key names, shown large with a history
- **Security**: captures the key seed exchange during pairing, derives the
  link key and decrypts secured frames (AES-CCM*, 32-bit MIC). Keys are kept
  in the browser's local storage; keys can also be entered by hand
- Frame list with details (raw bytes, header fields, decrypted payload) and
  **pcap export** for Wireshark (link type 230, 802.15.4 without FCS)

Secured RF4CE frames can only be decrypted if the pairing was captured (or
the key is known): connect the scanner first, then pair the remote with its
receiver. For a Horizon box that is pressing the pairing key on the remote
for about 10 seconds.

## Box mode: pairing a remote without its receiver

A remote without its box can pair with the scanner instead. Under
**Scanner → Box mode** pick a channel (15 is the usual first one) and press
**Start box mode & pair**; then hold the remote's pairing key. The firmware
answers discovery and pair requests, sends the key seeds, confirms the key
with the remote's ping and from then on acknowledges its frames. The key
goes into the app automatically, so the key presses show up decrypted.
Details and what is verified: `docs/protocols/rf4ce.md`.

If the remote does not pair, **Sweep variants** tries a list of different
responses, one per press of the pairing key: hold the key, wait until the
remote stops searching (about 30 s), hold it again.

Outside box mode the firmware never transmits.

## Hardware

A nice!nano v2 (or clone) with the Adafruit nRF52 UF2 bootloader. Nothing
else: the on-board antenna and the USB port are all it needs. The blue LED
flashes on every received frame.

Other nRF52840 boards work with their own board definition and the same
application (the radio and USB setup is in `firmware/boards/nice_nano.overlay`).

## Build and flash

The current firmware is built by GitHub Actions on every push and published
with the app: **[download the UF2](https://jensh-ai.github.io/nrf52-rf4ce-scanner/firmware/nrf52-rf4ce-scanner-nice_nano.uf2)**
(the app shows the version). Double-tap reset on the nice!nano, copy the
file to the `NICENANO` drive, then reset or unplug it once.

To build it yourself:

Requires podman. The image `localhost/zephyr-nrf52:v4.0.0`
(`containers/zephyr-nrf52`) is created on first use and is generic, so other
nRF52 Zephyr projects can share it:

```sh
scripts/build.sh                        # firmware/build/zephyr/zephyr.uf2
scripts/build.sh flash /dev/ttyACM0     # 1200 baud touch + copy to the UF2 drive
```

Without the script: double-tap reset on the nice!nano (or press
**Bootloader (UF2)** in the app) and copy `zephyr.uf2` to the `NICENANO`
drive.

Without containers, in a Zephyr v4.0 workspace (`ZEPHYR_BASE` set, modules
`hal_nordic` and `cmsis`):

```sh
west build -b nice_nano firmware -d firmware/build
```

The build must stay free of warnings.

## Using it

1. Plug the nice!nano into the PC, or into the phone with a USB OTG adapter.
2. Open the app and press **Connect USB** (Android) or **Connect serial
   port** (desktop).
3. Press keys on the remote. The scanner stops on the first RF4CE channel
   it sees; key presses appear under **Keys** once the frames can be read.
4. If the frames are secured (🔒 in the list), re-pair the remote while the
   scanner is running; the key shows up under **Pairing & keys**.

**Connect USB** uses the scanner's own WebUSB interface (firmware 1.8.0 or
later) and works on Android as well as on the desktop. Older firmware only
has the serial port, which the kernel's `cdc_acm` driver owns on Linux and
Android, so WebUSB cannot claim it; there use **Connect serial port**
(desktop). On Android, Web Serial over USB needs Android 17 and a device
that exposes wired serial ports.

The firmware also speaks a plain text protocol (`docs/protocol.md`), so a
terminal (`picocom /dev/ttyACM0`) works too, and its frame lines match the
format of Zephyr's IEEE 802.15.4 sniffer sample.

## Development

```sh
npm test            # unit tests (Node 20+): MAC, RF4CE, CCM*, key derivation, line protocol,
                    # and the firmware's box mode compiled for the host (needs gcc + OpenSSL headers)
npm run serve       # http://localhost:8000
```

`test/browser/` has a fake serial port that behaves like the firmware and
plays back a synthetic pairing with secured key presses, for checking the
page without hardware.
