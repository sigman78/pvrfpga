#!/usr/bin/env python3
"""The slowest path of the system clock, from build/nextpnr.log: where it
starts, what it goes through, where it ends, and the clock it allows."""
import sys
log = open(sys.argv[1] if len(sys.argv) > 1 else "build/nextpnr.log").read()
for line in log.splitlines():
    if "Max frequency for clock" in line and "u_core.clk" in line:
        last = line
print(last.strip())
i = log.rfind("Critical path report for clock '$glbnet$u_core.clk' (posedge -> posedge)")
seg = log[i:]
seg = seg[:seg.find("ns logic,") + 40]
lines = seg.splitlines()
names = [l.split("Source")[1].strip() for l in lines if "Source" in l]
sinks = [l.split("Sink")[1].strip() for l in lines if "Sink" in l]
def short(n):
    return n.replace("u_core.", "")[:110]
print("from ", short(names[0]))
for n in names[1:]:
    print("  via", short(n))
print("to   ", short(sinks[-1]))
print(lines[-1].strip())
