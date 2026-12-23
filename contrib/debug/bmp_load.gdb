# Load a build into the Deluge's RAM over a Black Magic Probe and run it.
#
# From the root of the repo, with a gdb that has python and the first of the
# probe's two ports:
#   arm-none-eabi-gdb -nx -ex "target extended-remote /dev/cu.usbmodemXXXX1" -x contrib/debug/bmp_load.gdb \
#     build/RelWithDebInfo/deluge.elf
#
# The debug log comes out of the probe's second port. Keep gdb open while the Deluge runs: killing it leaves the Deluge
# halted until it's power cycled. To run it in the background, keep its stdin open too (tail -f /dev/null | ...).
set pagination off
set confirm off
set breakpoint pending off
monitor swd_scan
attach 1
source contrib/debug/bmp_reset.gdb
source contrib/debug/load_progress.py
load-progress
monitor rtt ram 0x20000000 0x20300000
monitor rtt enable
info registers pc cpsr
echo RUNNING\n
continue
