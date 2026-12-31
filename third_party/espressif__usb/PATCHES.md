# Local patches to espressif/usb 1.7.0

Upstream: https://github.com/espressif/esp-usb/tree/master/host/usb, commit
bf321133e72613d27186ae71a176a8109ed28326 (Apache-2.0, see LICENSE). `main/idf_component.yml`
points the dependency here with `override_path`; drop this copy when an upstream release
contains the fix.

## Packet error on a bulk or control QTD

`_buffer_parse_bulk()` and `_buffer_parse_ctrl()` in `src/hcd_dwc.c` asserted that the QTD
status was SUCCESS. A QTD can finish with PKTERR (CRC, timeout, bit stuffing) without the channel
raising an error interrupt, so the HCD parsed it as a completed URB and the assertion rebooted
the board:

    assert failed: _buffer_parse_bulk hcd_dwc.c:2756 (desc_status == USB_DWC_HAL_XFER_DESC_STS_SUCCESS)

Seen on an ESP32-S31-Korvo-1 with an R820T RTL-SDR, once in about a thousand retunes, on the
first bulk IN transfers after the stream restarts. The patch reports such a URB as
`USB_TRANSFER_STATUS_ERROR` with no data; `main/rtlsdr.c` then restarts the bulk stream, and
reopens the dongle only after three errors in a row.
