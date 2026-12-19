# Status and next steps

Working notes for picking the work up in a new session. Protocol details
and all observations are in `docs/protocols/rf4ce.md`, the USB commands in
`docs/protocol.md`.

## Goal

Pair the Horizon remote (Samsung KWR153703, made by UEI as URC184210,
GreenPeak radio, profiles ZID + ZRC 1.0) with the scanner in box mode, since
the original Horizon box is not available, and then read its key presses.

## Result (2026-12-19)

The remote pairs with the scanner **without security** and then sends
every key press to it: firmware 1.3.6, `target on 15`, `target user
SMT-G7400`, `target caps 03`, `target pair 600`, hold the pairing key.
Keyboard side arrives as ZID (HID usages), front keys as ZRC 1.0 (CEC
codes), volume as a UEI vendor notice. Details in
`docs/protocols/rf4ce.md`. Secured pairing still fails after key seed 0.

## State (firmware 1.6.0)

- Sniffing works on real hardware: discovery requests, the remote's vendor
  broadcasts and its secured data frames to the old box are received.
- The sweep (2026-12-19, firmware 1.3.0) found a response the remote
  accepts: step 6 `user-model` (user string `SMT-G7400`) makes it send a
  **pair request**, reproducibly. Steps 0–5 do not; 7–10 were not tried.
- Pairing then failed on timing: once key seed 1 was not acknowledged
  (after the pair response and seed 0 were), once already the pair
  response. 1.3.0 retried without a pause; the remote gives up about 200 ms
  after a failure. Details in `docs/protocols/rf4ce.md`.
- Firmware 1.3.1 retries pair response and key seeds up to 16 times with
  10 ms pauses and prints `# tx` lines in full; 1.3.2 adds `target timing`
  and `target addr`, 1.3.3 `target seeds`, 1.3.4 per-seed addressing and `target seedack`, 1.3.5 the channel
  designator in the pair response, 1.3.6 `target seedhop` and `target
  power`. Pairing fails after seed 0 up to 1.3.5.
- Firmware 1.4.0 reports unsecured key frames as `# target data`; tested
  with the remote (keys, modifier byte, colour keys).
- Firmware 1.5.0 stores box mode, channel, overrides and the pairing table
  in flash (`firmware/src/store.c`, settings key `rf4ce/target`) and
  restarts box mode at boot. Verified 2026-12-19: after pairing with
  `target preset horizon` and a reset, box mode, preset and pairing were
  back without a command and key presses arrived as `# target data`.
- Firmware 1.6.0 adds a USB HID keyboard and consumer control next to the
  serial port and forwards the remote's keys (`firmware/src/keys.c`,
  `hid.c`, command `hid on|off`). Verified 2026-12-19: the remote types
  on the host via USB HID, the serial port keeps working. Not checked one
  by one: every ZRC mapping (transport keys, Root menu) and stuck keys.
- Key seeds, ping verification and decryption are only tested on the host
  (`test/firmware.test.js`).
- Without a power cycle after flashing the radio may hang (`received=0`,
  the channel stays put while scanning), even with `hfxo.c`: seen after
  flashing 1.3.0 and 1.3.3, not after 1.3.1 and 1.3.2. A reset or power
  cycle fixes it. Check reception (channel changes, frames on key presses)
  before every test.
- The first command after opening the port is rejected with
  `# error unknown command #` (stray bytes on open?); send a harmless one
  first.
- `npm test`: the CCM* test fails with `ERR_OSSL_TAG_NOT_SET` on the
  current Node/OpenSSL, independent of the firmware changes.

## Next step

- Optional: check the remaining ZRC keys against the mapping in
  `firmware/src/keys.c` and adjust; persist `hid off` if needed.
- BLE HID instead of USB would need the nRF Connect SDK (MPSL) for
  concurrent 802.15.4 and BLE.
- Decode the UEI vendor frames further; optional: why secured pairing stops
  after key seed 0.

## Working setup

- The user flashes new firmware (UF2 copy), then power-cycles or resets
  the board (see the radio hang above). A session in a container
  gets the running scanner as `/dev/ttyACM0` via `podman --device`; the
  container must be restarted after each flash or reset.
- Serial access from the session: `scripts/serial/term.py /dev/ttyACM0
  log.txt cmd.fifo` in the background (scratchpad), commands via `echo
  "<cmd>" > cmd.fifo`, events via `tail -n0 -F log.txt | python3 -u
  scripts/serial/mon.py`. The user wants a one-line note per command,
  discovery start and round end.
- From the container never send `bootloader` and never open the port at
  1200 baud: both reboot the board out of the container's reach.
- The user does not build additional hardware: no GPIO key presser, no IR
  receiver. Key presses on the remote are done by the user on request.
- Build without podman (e.g. inside the container): a Zephyr v4.0.0
  workspace with `hal_nordic` and `cmsis`, Arm GNU toolchain, then
  `west build -b nice_nano firmware -d firmware/build`. Must stay free of
  warnings.
