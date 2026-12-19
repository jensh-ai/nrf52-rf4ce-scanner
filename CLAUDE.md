# Notes for working on this repository

RF4CE / IEEE 802.15.4 scanner: Zephyr firmware for the nice!nano (nRF52840)
and a browser frontend served by GitHub Pages.

## Layout

- `firmware/` Zephyr (v4.0+) application; the nice!nano board definition is
  in `firmware/boards/nicekeyboards/nice_nano`, radio and USB setup in
  `firmware/boards/nice_nano.overlay`
- `index.html`, `styles.css`, `src/` browser frontend: plain ES modules, no
  build step, no runtime dependencies. Keep it that way
- `firmware/src/usb_serial.c` host link over the CDC port and the WebUSB
  vendor interface (`vendor_link.c`); both carry the same line protocol
- `src/transport/` Web Serial and WebUSB (vendor link, CDC fallback) byte streams; `src/scanner.js`
  the line protocol; `src/protocol/` MAC, RF4CE, CCM*, security, decoder
- `docs/protocol.md` USB line protocol, `docs/protocols/rf4ce.md` RF4CE notes
- `docs/status.md` current state, next steps and the working setup: read it
  first when picking up the work
- `containers/zephyr-nrf52` generic build image, `scripts/build.sh` build/flash
- `scripts/serial/` serial bridge and event filter for live tests from a session

## Rules

- English identifiers, comments, UI text and docs. Indent with tabs (YAML: 2 spaces)
- Firmware: kernel-like C, short functions, early returns; the build must
  stay free of warnings (`scripts/build.sh` fails on any)
- The firmware transmits only in box mode (`target on`); otherwise promiscuous
  mode with auto-ACK off. Box mode is saved in flash and resumes at boot
  (`firmware/src/store.c`); pairing never reopens by itself. `test/firmware/` builds `target.c`, `ccm.c` and
  `mac.c` for the host against stubs; keep them free of other Zephyr APIs
- `firmware/src/handover.c` puts back what the UF2 bootloader leaves
  running (crystal oscillator, LF clock, radio, timers, PPI, interrupts);
  without the HFXO part the radio gets no clock after flashing until a
  reset. Keep it
- `.github/workflows/build.yml` builds the firmware with `scripts/build.sh`,
  runs `npm test` and deploys the app with the firmware to GitHub Pages
  (Pages source: GitHub Actions). Keep the site self-contained: only
  `index.html`, `styles.css`, `src/` and `firmware/` are published
- Line protocol changes need firmware, `src/scanner.js`,
  `test/browser/fake-serial.js` and `docs/protocol.md` updated together
- Protocol knowledge goes into `docs/protocols/` together with the code.
  Mark anything not verified on real hardware as **unverified**
- Decoders report truncated or unknown data, they never throw on input
- Run `npm test` before committing
- The container image stays generic: project settings belong in
  `scripts/build.sh` and the firmware
