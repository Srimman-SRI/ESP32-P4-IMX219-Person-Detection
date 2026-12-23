# ESP32-P4 Real-Time Person Detection with IMX219

Real-time, fully onboard human detection using the Waveshare
ESP32-P4-WIFI6 development board and an Arducam IMX219 MIPI CSI camera.

This project documents my journey from camera bring-up and initial
AI inference to an optimized embedded vision pipeline achieving
approximately 23.7 FPS at 224x224 resolution.

All neural network inference runs locally on the ESP32-P4.
No cloud inference or external AI accelerator is required.

## Project Highlights

| Metric | Result |
|---|---|
| Live AI inference | 23.72 FPS |
| Camera capture | 30 FPS |
| Camera resolution | 1632x1232 |
| AI input resolution | 224x224 RGB888 |
| Neural network | ESPDet-Pico S8 V1 |
| Quantization | INT8 |
| Pure neural network latency | ~38.29 ms |
| Complete detector latency | ~40.19 ms |
| Camera preprocessing | ~8.22 ms |
| Isolated synthetic benchmark | 30.30 FPS |
| Improvement over earlier implementation | ~65.6% |

The recommended configuration is the approximately 23.7 FPS
live-camera configuration, not the highest experimental FPS.

## 1. Bill of Materials

| Component | Description | Link |
|---|---|---|
| Waveshare ESP32-P4-WIFI6 | ESP32-P4 with ESP32-C6 wireless connectivity | [Evelta India](https://evelta.com/esp32-p4-wifi6-development-board-wi-fi-6-and-bluetooth-5-ble/) |
| Arducam IMX219 | 8 MP, 175-degree ultra-wide-angle camera | [Robu India](https://robu.in/product/arducam-8mp-imx219-175-degree-ultra-wide-angle-raspberry-pi-camera-module-compatible-with-raspberry-pi-4-model-b-pi-3-3b-and-pi-zero-2w/) |
| Camera FPC cable | Connector-compatible MIPI CSI camera cable | Verify connector orientation and pinout |
| USB data cable | Power, flashing and serial monitoring | USB data-capable cable |
| Development computer | Ubuntu Linux | ESP-IDF build environment |

Board documentation:

- [Waveshare ESP32-P4-WIFI6 documentation](https://docs.waveshare.com/ESP32-P4-WIFI6)
- [Waveshare product page](https://www.waveshare.com/product/esp32-p4-wifi6.htm)

Always verify the FPC pinout and connector orientation for the
specific camera and board revision before applying power.

## 2. Hardware and Software Configuration

| Parameter | Configuration |
|---|---|
| MCU | ESP32-P4 |
| Chip revision | v3.2 |
| Architecture | Dual-core RISC-V |
| CPU frequency | 400 MHz |
| PSRAM capacity | 32 MB |
| PSRAM operating frequency | 250 MHz |
| Flash capacity | 32 MB |
| L2 cache | 256 KB |
| L2 cache line | 128 bytes |
| Wireless companion | ESP32-C6 |
| Camera interface | Two-lane MIPI CSI |
| Camera sensor | Sony IMX219 |
| ESP-IDF version | v5.5.5 |
| AI framework | ESP-DL |
| Detection model | ESPDet-Pico S8 V1 |
| Compiler optimization | Performance |
| FreeRTOS tick rate | 1000 Hz |

The final benchmark was performed in headless AI-only mode.
Wi-Fi streaming and H.264 encoding were disabled during this test.

## 3. System Architecture

```mermaid
flowchart TD
    A[Arducam IMX219] --> B[MIPI CSI]
    B --> C[ESP32-P4 ISP]
    C --> D[YUV420 Camera Frames]
    D --> E[Resize and RGB Conversion]
    E --> F[224x224 RGB888]
    F --> G[ESP-DL INT8 Inference]
    G --> H[Detection Postprocessing]
    H --> I[Serial Detection Results]
```

## 4. Development Journey

### Stage 1: Camera Bring-Up

The first objective was to establish communication between the
ESP32-P4 and IMX219 camera.

I started with the upstream IMX camera driver project and worked
through camera detection, connector verification, sensor setup
and MIPI CSI capture.

The camera was successfully detected with sensor ID 0x0219.

The working sensor mode was:

- RAW10
- 1632x1232 resolution
- Two MIPI CSI lanes
- Nominal 30 FPS

### Stage 2: Video Streaming

After establishing camera capture, I tested the ESP32-P4
video pipeline, including ISP processing, resizing, H.264
encoding and Wi-Fi video streaming.

This established a working camera pipeline before introducing
neural network inference.

### Stage 3: ESP-DL Person Detection

I integrated Espressif's pedestrian detection component
and the ESPDet-Pico S8 V1 INT8 model.

The model operates at 224x224 resolution.

The earlier implementation achieved approximately 14.32 FPS.

### Stage 4: Headless AI Mode

I separated the camera inference experiment from video encoding
and web streaming to reduce competing workloads.

The camera continued operating at approximately 30 FPS.

AI throughput increased to approximately 22.93 FPS.

### Stage 5: Memory and Runtime Experiments

I investigated internal SRAM allocation, cache configuration,
automatic runtime selection and multicore execution.

The tests showed that increasing the model memory budget did
not necessarily increase performance.

An experimental 128 KiB model budget performed slightly worse
than the selected 96 KiB budget.

Automatic and explicit multicore runtime selection produced
similar measured inference performance.

### Stage 6: Layer-Level Profiling

I added execution-time instrumentation to distinguish neural
network execution from preprocessing and postprocessing.

The experiments identified convolution operations and contention
between camera processing and neural network execution as
important contributors to latency.

An isolated synthetic-image benchmark demonstrated that the
existing model could execute at approximately 30.30 FPS when
the live camera workload was removed.

### Stage 7: CPU Preprocessing Optimization

CPU preprocessing was optimized while preserving the model's
224x224 resolution and the captured image field of view.

This improved live throughput to approximately 23.72 FPS.

### Stage 8: Experimental Scheduling

A final scheduling experiment reached approximately 26.85 FPS.

However, camera throughput decreased and CPU idle-task watchdog
warnings appeared repeatedly.

This experiment was rejected and the previous configuration
was restored.

## 5. Benchmark Results

| Stage | AI FPS | Status |
|---|---:|---|
| Earlier implementation | 14.32 | Initial benchmark |
| Headless optimized | 22.93 | Working |
| CPU preprocessing optimized | **23.72** | **Recommended** |
| Experimental scheduling | 26.85 | Rejected: watchdog warnings |
| Isolated synthetic inference | 30.30 | Benchmark only; not live vision |

### Performance Progression

```text
Earlier implementation      14.32 |##############
Headless optimized          22.93 |#######################
Final recommended           23.72 |########################
Experimental (unstable)     26.85 |###########################
Synthetic benchmark         30.30 |##############################
```

Overall throughput improvement:

    (23.72 - 14.32) / 14.32 * 100 = 65.6%

These figures represent different experimental configurations,
not a standardized model accuracy benchmark.

## 6. Camera Contention Experiment

| Test condition | Pure model latency | AI FPS |
|---|---:|---:|
| Camera stopped, synthetic image | 29.52 ms | 30.30 |
| Camera running, synthetic image | 30.15 ms | 29.47 |
| Original live camera preprocessing | 39.49 ms | 23.03 |
| Optimized live camera preprocessing | 38.29 ms | 23.72 |

Camera capture alone caused a relatively small increase in
model latency.

The larger increase occurred when live frame preprocessing
and inference operated concurrently.

The observations support CPU scheduling and memory contention
as important factors, although the experiments did not fully
isolate every possible contributor.

## 7. Recommended Configuration

The final recommended configuration retains:

- 224x224 model input
- INT8 model quantization
- Full captured camera field of view
- Approximately 30 FPS camera capture
- Approximately 23.7 FPS live inference
- Headless operation
- Task watchdog monitoring

The 26.85 FPS experiment is not recommended because of
CPU starvation and repeated watchdog warnings.

The 30.30 FPS result is an isolated synthetic-image benchmark
and must not be reported as live camera inference throughput.

## 8. Sample Serial Output

```text
I ai_detect: AI_FPS=23.78 inference=40.04 ms resize=8.27 ms people=0 prep=CPU
I model_profiler: PURE_MODEL_LATENCY=38.23 ms
I imx219_wifi_video: CAMERA_FPS=30.00

I ai_detect: AI_FPS=23.72 inference=40.14 ms resize=8.18 ms people=1 prep=CPU
I ai_detect: PERSON score=0.88 box=[49,91,202,195]
```

The confidence score in a detection result is not equivalent
to measured detection accuracy.

Accuracy, false positives, false negatives and long-duration
reliability require separate evaluation.

## 9. How to Reproduce

### Step 1: Install Linux Dependencies

The tested development environment uses ESP-IDF v5.5.5.

```bash
sudo apt update

sudo apt install -y \
    git wget flex bison gperf \
    python3 python3-pip python3-venv \
    cmake ninja-build ccache \
    libffi-dev libssl-dev \
    dfu-util libusb-1.0-0
```

### Step 2: Install ESP-IDF v5.5.5

```bash
mkdir -p ~/esp
cd ~/esp

git clone -b v5.5.5 --recursive \
    https://github.com/espressif/esp-idf.git \
    esp-idf-v5.5.5

cd esp-idf-v5.5.5

./install.sh esp32p4

source ./export.sh

idf.py --version
```

Expected version:

```text
ESP-IDF v5.5.5
```

Official instructions:

[ESP-IDF v5.5.5 Linux setup](https://docs.espressif.com/projects/esp-idf/en/v5.5.5/esp32p4/get-started/linux-macos-setup.html)

### Step 3: Clone the Project

```bash
cd ~/esp

git clone https://github.com/Srimman-SRI/ESP32-P4-IMX219-Person-Detection.git

cd ESP32-P4-IMX219-Person-Detection

export PROJECT_ROOT="$PWD"

cd components/esp_cam_sensor_imx/examples/imx219_ai_video
```

### Step 4: Configure and Build

Use the supplied configuration and dependency lock file where
available. Do not blindly upgrade dependency versions because
the results may change.

```bash
source ~/esp/esp-idf-v5.5.5/export.sh

export IDF_PY_BUILD_JOBS=2

idf.py reconfigure
```

The repository preserves locally modified ESP-DL source files
under repro/managed-overrides.

Review the component versions, licenses and saved changes before
applying these files. Exact clean-clone reproducibility has not
yet been independently validated.

Build the project:

```bash
ninja -C build -j2
```

### Step 5: Connect and Flash the ESP32-P4

Check the serial device:

```bash
ls /dev/ttyACM* /dev/ttyUSB* 2>/dev/null
```

For the tested board:

```bash
idf.py -p /dev/ttyACM0 flash
```

Change the serial device if your computer assigns a different port.

If access is denied, check your serial device permissions and
Linux dialout group membership.

### Step 6: Serial Monitoring

```bash
python -m serial.tools.miniterm \
    /dev/ttyACM0 2000000 | tee benchmark.log
```

Exit the terminal using Ctrl+].

Check for:

- Successful camera initialization
- ESPDet-Pico initialization
- Camera FPS
- AI FPS
- Inference latency
- Preprocessing latency
- Detection results
- Watchdog and memory errors

### Step 7: Validate the Results

Run a stationary camera bench test with consenting participants.

Record at least several minutes of data and verify that there
are no watchdog errors, crashes or unexpected resets.

The published 23.72 FPS result is a measured reference from the
author's hardware, not a guaranteed result on every configuration.

## 10. Limitations

- The project has been tested on the author's ESP32-P4 board.
- Results may differ across hardware and software revisions.
- The synthetic benchmark is not a live-camera benchmark.
- Wi-Fi streaming was not enabled during the final AI benchmark.
- A standardized detection accuracy evaluation is pending.
- Independent clean-install reproduction remains pending.
- This project is a stationary embedded vision demonstration,
  not an autonomous flight, targeting or payload-control system.

## 11. References and Acknowledgements

This project builds upon the work of the following projects:

- [mushBrainDave/esp32-p4-imx-camera](https://github.com/mushBrainDave/esp32-p4-imx-camera)
- [Espressif ESP-IDF](https://github.com/espressif/esp-idf)
- [Espressif ESP-DL](https://github.com/espressif/esp-dl)
- [Espressif Pedestrian Detection Component](https://components.espressif.com/components/espressif/pedestrian_detect)
- [Waveshare ESP32-P4-WIFI6](https://docs.waveshare.com/ESP32-P4-WIFI6)

Original driver code, framework code and model assets belong
to their respective authors and remain subject to their
original licenses.

## Author

**Srimman (SRI)**

[GitHub Profile](https://github.com/Srimman-SRI)

Embedded Systems | Robotics | Edge AI | Computer Vision

