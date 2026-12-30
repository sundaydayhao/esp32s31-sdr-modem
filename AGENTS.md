# ESP32 SDR Modem

Target: ESP32-S31-Korvo-1, ESP-IDF 6.1.1 or later (the first release with esp32s31 as a supported target).
Work directly on `main`.

Build: `powershell -ExecutionPolicy Bypass -File tools/run_idf_build.ps1`.
Output: `build/esp32_sdr_modem.bin`. Resolve paths from this project.
Ignore generated output and managed components.

Test: `python tests/run.py` (`unit`, `integration`, `ui`). Tests compile the
production C/LVGL sources. See `docs/TESTING.md`. Keep host simulation and
physical USB/RF reception apart; never show synthetic IQ as a live signal.

`main/rtlsdr.c` owns USB clients, transfer lifetime and hardware tuning.
`main/sdr_service.c` owns IQ queues, DSP and recording. Tag IQ and PCM with
configuration generations; drain USB transfers before changing hardware.
`audio_task` owns the digital modem; `tx_task` is the sole ES8389 DAC writer.
RTL-SDR is receive-only. Preserve its interlock with line-audio modem TX.
Board support is local: `main/board_korvo.c` (LCD/touch, exposed through
`main/port/bsp/esp-bsp.h`) and `main/korvo_audio.c` (ES8389 TDM).

Documentation lives in `docs/` (Chinese); describe current behaviour, not
change history. Preserve Codec2's vendored source/license and the RTL-SDR
driver attribution in `third_party/`.
