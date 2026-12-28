# CPyla

Windows x64 fork of [PylaAI 0.8.23](https://github.com/PylaAI/PylaAI/tree/1e045bbc3ff6c5c21d964cdd6b2720544f81fa02). The C++23 migration is in progress. The desktop controls use Dear ImGui and DirectX 11. The native engine runs ONNX Runtime, filters pose detections, converts terrain masks into obstacles, plans local routes, predicts shots and schedules joystick input.

The portable build includes CPython for the original strategy interpreter, emulator integration, match and lobby logic, Discord and the local web dashboard. Keep the executable and its supporting files together.

## Run

1. Extract the complete Windows archive into a writable folder.
2. Start the Android emulator, enable ADB and use landscape 1920 × 1080 for the original button layout.
3. Launch `CPyla.exe`. Select **Queue and settings** to configure your brawlers and emulator.
4. Choose the options for the next session and select **Start / resume**.

`CPyla.exe --self-test` tests the native engine, a synthetic H.264 stream, a hidden desktop frame, local UI routes and model execution. An optional absolute path to the upstream debug image also runs a simulated match with mock input. `--benchmark` targets a connected emulator. Original options include `--headless`, `--no-console` and `--no-webapp`.

## Settings

Edit `cfg/cpyla.toml` while the application is closed. The initial 65 ms latency and 1500 pixels/s projectile speed are estimates at 1920 × 1080. Override individual speeds under `[speeds]` with lowercase brawler names. The original tap behavior is available by disabling predictive aim.

Set `devices = ["emulator-5554", "emulator-5556"]` above the speeds table to run a shared queue on two connected ADB serials. Use distinct devices. An empty list selects the original discovery logic. Secondary devices store progress and match history in `instances/<hex serial>/`. The dashboard and Discord display the first device. Model sessions are shared within the process.

The default package uses DirectML with CPU fallback. NVDEC uses the CUDA hardware decoder when available. Set `CPYLA_NVDEC=0` for software decoding, `CPYLA_WEBVIEW=1` for the upstream desktop UI or `CPYLA_ORT=compat` for the Python session backend. `CPYLA_TRT=1` requests FP16 on a separate ONNX Runtime GPU build with the TensorRT provider, CUDA and TensorRT installed. The packaged DirectML distribution does not ship those libraries. Frame conversion still uses host memory.

## Models

The upstream entity and terrain networks are included. [Game elements V1](https://github.com/AngelFireLA/BrawlStarsBotMaking/tree/4adcb5f0e043e8376d55e993c620e12820565229/models/gamemode%20elements%20detection) adds ball, power cube, box and teammate indicator detections to the `game_objects` dictionary in playstyles. Existing strategies keep their own targeting rules. The referenced model catalog did not include projectile detector weights. No closed-source 0.9 runtime is included.

## Build

Use x64 PowerShell, Python 3.11.9, Visual Studio with Desktop development with C++, CMake 3.24 or newer and Git. Run `./build.ps1` from the checkout. The script downloads the embedded interpreter, Android platform tools, pinned ONNX Runtime headers and Dear ImGui. Build into a fresh output directory when changing dependencies.

## Attribution

See [original documentation and authors](UPSTREAM.md), [CC BY-NC 4.0](LICENSE) and [Dear ImGui license](ImGui-LICENSE.txt). The DirectX window setup is adapted from the Dear ImGui Win32 example. CPyla is an unofficial noncommercial fork.
