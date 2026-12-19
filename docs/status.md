# Status and next steps

Working notes for picking the work up in a new session. Protocol details
and all observations are in `docs/protocols/rf4ce.md`, the USB commands in
`docs/protocol.md`.

## Goal

Pair the Horizon remote (Samsung KWR153703, made by UEI as URC184210,
GreenPeak radio, profiles ZID + ZRC 1.0) with the scanner in box mode, since
the original Horizon box is not available, and then read its key presses.

## State (firmware 1.3.1)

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
  10 ms pauses and prints `# tx` lines in full. **Not yet tested** with the
  remote.
- Key seeds, ping verification and decryption are only tested on the host
  (`test/firmware.test.js`).
- After flashing 1.3.0 the radio once received nothing (`received=0`,
  channel stuck while scanning) until a reset; check reception first.
- The first command after opening the port is rejected with
  `# error unknown command #` (stray bytes on open?); send a harmless one
  first.
- `npm test`: the CCM* test fails with `ERR_OSSL_TAG_NOT_SET` on the
  current Node/OpenSSL, independent of the firmware changes.

## Next step

Flash 1.3.1, check that key presses are received, then `target sweep 6`
and hold the remote's pairing key once (circular arrows, bottom right of
the keyboard side, about 10 s). Expect `# target paired ... verified=0`,
then `verified=1` after the remote's first secured ping. If seeds still
fail, look at where in the 37 seeds it stops (the `# tx ... err=` lines)
and try longer pauses. Afterwards find out whether any user string works
or only the model name.

## Working setup

- The user flashes new firmware himself (UF2 copy). A session in a container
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
