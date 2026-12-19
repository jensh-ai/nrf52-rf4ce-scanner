#!/usr/bin/env python3
# Serial bridge for remote sessions: logs every line from the scanner with a
# timestamp and forwards commands written to a FIFO.
# Usage: term.py /dev/ttyACM0 log.txt cmd.fifo, then: echo "target status" > cmd.fifo
# Never opens the port at 1200 baud and drops "bootloader": both would reboot
# the board out of reach of the container.
import os, sys, termios, select, time
port, log, fifo = sys.argv[1:4]
fd = os.open(port, os.O_RDWR | os.O_NOCTTY)
a = termios.tcgetattr(fd)
a[0] = 0; a[1] = 0; a[2] = termios.CS8 | termios.CREAD | termios.CLOCAL; a[3] = 0
a[4] = a[5] = termios.B115200  # never 1200: that reboots into the bootloader
termios.tcsetattr(fd, termios.TCSANOW, a)
if not os.path.exists(fifo): os.mkfifo(fifo)
ff = os.open(fifo, os.O_RDWR | os.O_NONBLOCK)
out = open(log, 'a', buffering=1); buf = b''
while True:
	r, _, _ = select.select([fd, ff], [], [])
	if fd in r:
		d = os.read(fd, 4096)
		if not d: break
		buf += d
		while b'\n' in buf:
			l, buf = buf.split(b'\n', 1)
			out.write('%.3f %s\n' % (time.time(), l.decode(errors='replace').rstrip('\r')))
	if ff in r:
		c = os.read(ff, 4096)
		for line in c.decode().splitlines():
			if line.strip() == 'bootloader': continue
			out.write('%.3f > %s\n' % (time.time(), line)); os.write(fd, (line + '\n').encode())
