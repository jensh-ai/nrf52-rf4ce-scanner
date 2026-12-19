# Status and next steps

Working notes for picking the work up in a new session. Protocol details
and all observations are in `docs/protocols/rf4ce.md`, the USB commands in
`docs/protocol.md`.

## Goal

Pair the Horizon remote (Samsung KWR153703, made by UEI as URC184210,
GreenPeak radio, profiles ZID + ZRC 1.0) with the scanner in box mode, since
the original Horizon box is not available, and then read its key presses.

## State (firmware 1.3.6)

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

Firmware 1.3.6. Up to 1.3.5 the remote acknowledges the pair response and
key seed 0 and then cannot be reached on channel 15 until its seed timeout
(`docs/protocols/rf4ce.md`). Try, each with `target sweep 6` and one press
of the pairing key: `target seedhop on` (watch for `# target channel=`),
then `target power -15` (and lower). Expect `# target paired ...
verified=0`, then `verified=1` after the remote's ping. Without success: a
capture of the original box pairing would be needed, or try the other
sweep variants that make the remote send a pair request.

## Working setup

- The user flashes new firmware (UF2 copy), then power-cycles or resets
  the board (see the radio hang above). A session in a container
  gets the running scanner as `/dev/ttyACM0` via `podman --device`; the
  container must be restarted after each flash or reset.
- From the container never send `bootloader` and never open the port at
  1200 baud: both reboot the board out of the container's reach.
- The user does not build additional hardware: no GPIO key presser, no IR
  receiver. Key presses on the remote are done by the user on request.
- Build without podman (e.g. inside the container): a Zephyr v4.0.0
  workspace with `hal_nordic` and `cmsis`, Arm GNU toolchain, then
  `west build -b nice_nano firmware -d firmware/build`. Must stay free of
  warnings.
