# On the board: feeds the hardware watchdog only while lines come in from the PC. "V": watchdog off, end.
# No line for TIMEOUT s (board, network or PC gone): the board restarts. RAM only, a restart undoes it.
import fcntl, os, struct, sys
t = struct.pack("i", int(sys.argv[1]) if len(sys.argv) > 1 else 20)
f = os.open("/dev/watchdog", os.O_WRONLY)
got = struct.unpack("i", fcntl.ioctl(f, 0xC0045706, t))[0]   # WDIOC_SETTIMEOUT
print("watchdog on, %d s" % got, flush=True)
for line in sys.stdin:
    if line.strip() == "V":
        os.write(f, b"V"); os.close(f); print("watchdog off", flush=True); break
    os.write(f, b".")
