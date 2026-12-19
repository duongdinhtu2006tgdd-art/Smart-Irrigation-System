# Tomato AIoT · Soil Moisture–Based Irrigation

This research prototype irrigates the root zone of a single potted tomato plant. **The ESP32 starts irrigation when the soil is dry and stops the pump when the flow meter registers the target volume.** Automatic operation continues if the Raspberry Pi or the Wi-Fi connection becomes unavailable.

The system records fruit counts and ripening stages alongside irrigation events to support research into plant water demand. The current firmware uses a moisture threshold and a fixed dose. Predicting irrigation volume with machine learning is planned for a later phase.

## System architecture

![System diagram showing fruit detection on the Raspberry Pi 5, local pump control on the ESP32, and a web server for monitoring and manual requests](docs/system-architecture.png)

*Figure 1. The ESP32 controls the pump locally. The dashed red path carries a watering request only when an operator initiates it from the dashboard.* [Original diagram in Vietnamese](docs/system-original.webp)

| Subsystem | Responsibilities |
|---|---|
| Local control · ESP32 DevKit V1 | Samples the sensors, checks irrigation conditions, switches the pump relay, and counts flow meter pulses. |
| Fruit recognition · Raspberry Pi 5 | Sends green and ripening fruit counts and the confirmed stage to the ESP32 over UART2. The vision models run separately on the Pi. The repository includes a [UART test sender](tools/pi_uart.py). |
| Monitoring · Python, WebSocket, SQLite | Displays sensor readings and pump status, forwards manual requests, stores irrigation history, and exports CSV files. The ESP32 validates each request before starting the pump. |

### Fruit stage definitions

| Stage | Interpretation |
|---|---|
| 0 | The plant has been confirmed to have no fruit. |
| 1 | All detected tomatoes are green. |
| 2 | At least one tomato has begun to change color or is ripe. |
| Unknown | The image is inconclusive, the recognition result is invalid, or no fresh result has arrived within 30 seconds. |

## Hardware connections

| Device | ESP32 pin | Interface |
|---|---|---|
| Capacitive soil moisture probe | GPIO34 | Analog output to ADC1 channel 6, 12-bit resolution |
| DHT22 temperature and humidity sensor | GPIO25 | Single-wire digital signal |
| YF-S201 flow meter | GPIO27 | Rising-edge interrupt through a voltage divider sized for 3.3 V logic |
| Relay for the 12 V DC pump | GPIO26 | Active low. LOW turns the pump on and HIGH turns it off. |
| Raspberry Pi 5 | GPIO16 (RX2), GPIO17 (TX2) | UART, 115200 baud, 8N1, common ground. Connect Pi TX to ESP32 RX2. |

## Irrigation cycle

1. **Measure soil moisture.** Every two seconds, the ESP32 uses one batch of 16 ADC samples to check signal quality and calculate relative soil moisture.
2. **Confirm dry soil.** Once the soak interval has elapsed, automatic irrigation requires three consecutive valid readings below the configured threshold.
3. **Meter the dose.** The ESP32 counts YF-S201 pulses and calculates the delivered volume using `V = 1000 × N / K`. Here, `V` is the volume in milliliters, `N` is the pulse count for the current cycle, and `K` is the calibrated number of pulses per liter.
4. **Stop and reassess.** At the target volume, the controller switches off the pump, counts residual flow, and measures soil moisture again after the soak interval. Missing flow pulses or a runtime limit violation trigger a fault that prevents another start until the fault is cleared.

## Getting started

### 1. Build and upload the firmware

Open the directory containing `platformio.ini` in VS Code with PlatformIO installed. Select the `esp32dev` environment and run the following commands from the project root.

> **Hardware safety**  
> Disconnect pump power before wiring or flashing the controller. Verify that the relay remains off during startup and reset. Flashing new firmware may preserve the operating mode stored in nonvolatile storage (NVS).

```bash
pio run
pio run -t upload
pio device monitor -b 115200
```

### 2. Calibrate the sensors and select an operating mode

Send each command on a separate line over USB serial, using LF as the line ending. The ESP32 starts in `OFF` mode when NVS is empty. Replace bracketed parameters with measured or configured values.

| Step | Serial commands | Procedure |
|---|---|---|
| Initial checks | `DISARM`, then `STATUS` | Disable pump starts and inspect the probe signal. |
| Soil calibration | `CAL DRY`, then `CAL WET` | Record the dry reference first. Record the wet reference at the same probe depth after excess water has drained. |
| Flow calibration | `ZERO`, then `CAL FLOW <mL>` | Start counting pulses. Pass water through the meter using a separate test supply, collect it in a graduated container, and enter the measured volume in milliliters. |
| Irrigation settings | `SET WATER <threshold_pct> <dose_mL> <max_mL> <soak_s>` | Set the moisture threshold, automatic dose, maximum volume per cycle, and soak duration. |
| Time limits | `SET TIME <first_ms> <gap_ms> <run_ms>` | Set the first-pulse timeout, maximum gap between pulses, and maximum pump runtime in milliseconds. |
| Review and save | `DRAFT`, then `SAVE` | Verify the settings, save them to NVS, and wait for a fresh soil reading. |
| Operation | `ARM MANUAL` or `ARM AUTO` | Select manual watering through the dashboard or automatic irrigation with manual requests enabled. |

Verify pump shutoff and compare the measured dose with the collected volume before enabling automatic operation. Use `STOP` to end the current cycle or `DISARM` to stop the pump and prevent subsequent starts.

The [calibration and operating guide](docs/operation.md) provides parameter limits, examples, and fault recovery procedures in Vietnamese.

### 3. Start the optional web dashboard

Use Python 3.10 or later on a host connected to the same LAN as the ESP32. Run the configuration utility to enter the Wi-Fi credentials and the server's LAN IPv4 address.

```bash
python -m pip install -r server/requirements.txt
python tools/configure.py
python server/app.py
```

Close the serial monitor to release the USB port. With pump power disconnected, open a second terminal in the project root and rebuild the firmware with the generated network configuration.

```bash
pio run -t clean
pio run -t upload
```

Open `http://<server-ip>:8080` and sign in with the `operator` code from `server/keys.json`. The dashboard uses unencrypted HTTP and WebSocket connections. Restrict access to a trusted LAN and keep `include/local.h` and `server/keys.json` private.

## Verification status

The firmware has been compiled for the ESP32, and control logic has been tested with simulated inputs. Probe accuracy, flow calibration, and relay switching still require verification on the physical system.

[Verification report (Vietnamese)](docs/verification.md) · [Desktop dashboard](docs/desktop.png) · [Mobile dashboard](docs/mobile.png)
