"""Write the Adafruit FT232H breakout's EEPROM for 245 FIFO mode (docs/ft232h-link.md).

    python sw/host/ft232h_eeprom.py            # show what would be written
    python sw/host/ft232h_eeprom.py --write    # write it, read it back

The breakout's EEPROM is shipped blank, and pyftdi's own ftconf.py refuses a
blank one ("Invalid CRC or EEPROM content"). So the whole image is made here,
from zeros: pyftdi's defaults, then the type of port A, then two bytes pyftdi
leaves at zero (the EEPROM's own type, and bit 7 of the USB attributes).
Run on 2026-12-21 on a blank breakout: written, read back, and the device
came up again as "FT232H-FIFO".
"""
import sys
from pyftdi.eeprom import FtdiEeprom
from pyftdi.misc import hexdump

write = "--write" in sys.argv
e = FtdiEeprom()
e.open("ftdi://ftdi:232h/1", ignore=True, model="93c56")
print("size", e.size, "empty", e.is_empty)
e.erase(0x00)
e.initialize()
e.set_manufacturer_name("Adafruit")
e.set_product_name("FT232H-FIFO")
e.set_serial_number("PVR00001")
e.set_property("channel_a_type", "FIFO")
e.set_property("channel_a_driver", "D2XX")
e.set_property("power_max", 150)
for g in (0, 1):
    e.set_property(f"group_{g}_drive", 8)
    e.set_property(f"group_{g}_slow_slew", False)
    e.set_property(f"group_{g}_schmitt", False)
e.set_property("chip", 0x56)            # the EEPROM's type, 93C56
e.sync()
e._eeprom[0x08] |= 0x80                 # the USB attributes byte: bit 7 is always 1 (bus powered)
e._update_crc()
e._decode_eeprom()
print(hexdump(e.data))
e.dump_config()
if write:
    e.commit(dry_run=False)
    print("written and read back")
    e.reset_device()
else:
    e.commit(dry_run=True)
e.close()
