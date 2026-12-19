# Status and next steps

Working notes for picking the work up in a new session. Protocol details
and all observations are in `docs/protocols/rf4ce.md`, the USB commands in
`docs/protocol.md`.

## Goal

Pair the Horizon remote (Samsung KWR153703, made by UEI as URC184210,
GreenPeak radio, profiles ZID + ZRC 1.0) with the scanner in box mode, since
the original Horizon box is not available, and then read its key presses.

## State (firmware 1.3.0)

- Sniffing works on real hardware: discovery requests, the remote's vendor
  broadcasts and its secured data frames to the old box are received.
- Box mode works on real hardware up to the discovery response: the remote
  **acknowledges** the responses (MAC ACK) but never sends a pair request.
  It rejects the content, not the timing.
- Tried by hand without success: mirrored vendor (0x10EF "UEIC"), vendor
  Samsung (0x0003 "SAMSUNG"), on channels 15 and 20.
- Pairing, key seeds, ping verification and decryption in box mode are only
  tested on the host (`test/firmware.test.js`), not with the real remote.
- No infrared is involved as far as observed (no IR seen from the remote).

## Next step

Run `target sweep` (app: Box mode → Start box mode & pair → Sweep variants).
The user holds the remote's pairing key (circular arrows, bottom right of
the keyboard side, about 10 s) once per variant; a discovery round lasts
about 30 s. Watch for `# target sweep hit`. If no variant works, ideas in
order:

1. Answer the remote's vendor broadcast (`01 e0 0c 1b 00 00` before, `01 e0
   0f 1b 00 00` after each discovery round, vendor 0x10EF, profile ZRC 1.0);
   its meaning is unknown.
2. Make the target's EUI-64 configurable (currently Nordic-style
   `f4:ce:36:…`); the remote might filter on the target's address prefix.
3. Respond on the other channels the remote cycles through (it sends about
   five discovery requests per second, presumably on five channels; seen on
   11, 15, 20 and 26).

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
