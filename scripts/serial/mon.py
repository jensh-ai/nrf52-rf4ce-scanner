#!/usr/bin/env python3
# Condenses a term.py log into one-line events for live tests:
# tail -n0 -F log.txt | python3 -u mon.py
import sys
n=0; inr=False; frames=0
for l in sys.stdin:
	if "psdu:" in l:
		frames+=1
		if frames in (1, 20, 100): print("Frames received: %d" % frames, flush=True)
		continue
	if "# target discovery" in l:
		n+=1
		if not inr: inr=True; print("Discovery started: response=" + l.split("response=")[-1].strip(), flush=True)
	elif "# target round end" in l:
		inr=False; print("Round over: %d answered requests" % n, flush=True); n=0
	elif any(k in l for k in ("# target sweep","# target paired","# target data","# target unpaired","# target pair response","# target key seeds","# target mic","# error","# version")):
		print(l.strip(), flush=True)
