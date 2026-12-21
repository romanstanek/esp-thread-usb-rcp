# ESP32-P4 USB descriptor probe

From the repository root in the ESP-IDF 6.2 environment, run
`examples/p4-usb/build.sh early` for chips before revision 3.0 or
`examples/p4-usb/build.sh rev3` for 3.x. The script builds only.
For offline builds, set `P4_USB_COMPONENT` to the absolute path of a
local directory named `usb` containing espressif/usb 1.7.0.

On a Waveshare ESP32-P4-Module-DEV-KIT, select HOST and use direct
port 1, the lower USB-A socket next to Ethernet. The probe disables hub
support. It reports device and interface descriptors through UART0 at
115200 baud without printing USB serial numbers. A device matching the
[Home Assistant USB discovery rules](https://github.com/home-assistant/core/blob/dev/homeassistant/generated/usb.py)
is a candidate, not proof of installed Thread firmware. The probe makes
no CDC control requests and sends no Spinel commands.

Use a dedicated test board. This standalone project uses its own default
partition layout and is unsuitable for installation over an existing router.
