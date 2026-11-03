# GFX Library for Arduino 1.5.3 (vendored, Waveshare-patched)

Upstream 1.5.3 (moononournation/GFX Library for Arduino) does not compile on Arduino-ESP32
3.3.x: `spiFrequencyToClockDiv()` gained an `spi_t *` argument. Waveshare's V4.0 copy adds a
`gfxSpiFrequencyToClockDiv()` shim in `src/databus/Arduino_ESP32SPI.cpp` and
`Arduino_ESP32SPIDMA.cpp`. Every other source file is identical to upstream 1.5.3.

- Source: https://github.com/waveshareteam/ESP32-S3-Touch-LCD-4
  `examples/arduino/libraries/GFX_Library_for_Arduino`, branch `main` (V4.0), commit aa604c1
- Copied: `src/`, `library.properties`, `license.txt` (examples left out)

Go back to the registry version (`lib_deps`) once an upstream release builds on core 3.3.
