"""Emit the same shader source for shipped and instrumented host builds."""

import sys
data = open(sys.argv[1], "rb").read() + b"\0"
print("static const unsigned char UBER_METAL_SRC[] = {")
for i in range(0, len(data), 16):
    print("    " + "".join(f"{byte}," for byte in data[i:i + 16]))
print("};")
