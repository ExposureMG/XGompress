# xgompress

Made with Gemini 4 Neon/Hydrogen

Clean-room, pure **C++23** streaming LZX and Xbox 360 LZX-DELTA compression and decompression library targeting Xbox 360 bootloaders (`CE`/`CG`), XEX images, and raw/CAB LZX streams, with zero external runtime dependencies.

For architectural rationale and design details, see [docs/plan.md](docs/plan.md).

## Features

- **Pure C++23 static library** (`xgompress::xgompress`) using `std::expected<T, Error>` and `std::span` with warnings-as-errors across Clang and GCC.
- **Zero external runtime dependencies** (GoogleTest is test-only).
- **LZX & Xbox 360 LZX-DELTA support**:
  - Configurable power-of-two window sizes from `32 KiB` (`1 << 15`) to `2 MiB` (`1 << 21`).
  - Configurable frame sizes (`<= 0x8000` / `32 KiB`), optional Intel E8 call translation (`e8_file_size`), and dictionary preloading via `set_reference()` / `reference` parameters.
  - Emits `VERBATIM` (type 1), `ALIGNED` (type 2), and `UNCOMPRESSED` (type 3) blocks with cross-frame block spanning enabled by default.
- **Presets & tuning**:
  - `Preset::Fast`: hash-chain matchfinder with lazy parsing.
  - `Preset::Default`, `Preset::High`, `Preset::Ultra`: cyclic binary-tree matchfinder (`BT`) + multi-pass near-optimal dynamic programming + deterministic integer bit-cost block merging.
  - Fine-grained overrides in `EncoderConfig` (`max_search_depth`, `nice_match_length`, `dp_passes`, `max_block_size`, `span_frames`, `allow_uncompressed_blocks`).
- **Bounds-checked native decoder**:
  - Frame-by-frame (`decode_frame`) and single-shot contiguous (`decode`) decompression compatible with `libmspack` and Xbox 360 LZX/LZX-DELTA streams.

## Building & Testing

Requires a C++23 compiler (Clang 23 / GCC 16 tested), CMake, and Ninja or Make.

```bash
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
ctest --test-dir build --output-on-failure -j
```

Disable building tests when embedding via `add_subdirectory` (`XGOMPRESS_BUILD_TESTS` defaults to `OFF` when not top-level, or set `-DXGOMPRESS_BUILD_TESTS=OFF` explicitly).

### Installing & Consuming via CMake

```bash
cmake --install build --prefix /path/to/prefix
```

In a downstream `CMakeLists.txt`:

```cmake
find_package(Xgompress CONFIG REQUIRED)
target_link_libraries(my_app PRIVATE xgompress::xgompress)
```

## Quick API Example

```cpp
#include "xgompress/Xgompress.hpp"

#include <cstdint>
#include <span>
#include <vector>

int main() {
    using namespace xgompress;

    EncoderConfig enc_cfg{};
    enc_cfg.window_size = 0x20000;          // 128 KiB window (e.g. CE bootloader / XEX)
    enc_cfg.frame_size = kDefaultFrameSize; // 32 KiB LZX frames
    enc_cfg.preset = Preset::Default;
    enc_cfg.e8_file_size = kDefaultE8FileSize;

    auto enc = Encoder::create(enc_cfg);
    if (!enc) {
        return 1;
    }

    const std::vector<std::uint8_t> input(16384, 0x41);
    auto frames = enc->encode_frames(input);
    if (!frames) {
        return 1;
    }

    DecoderConfig dec_cfg{.window_size = enc_cfg.window_size, .frame_size = enc_cfg.frame_size};
    auto dec = Decoder::create(dec_cfg);
    if (!dec) {
        return 1;
    }

    std::vector<std::uint8_t> compressed;
    for (const auto& frame : *frames) {
        compressed.insert(compressed.end(), frame.data.begin(), frame.data.end());
    }

    std::vector<std::uint8_t> restored(input.size());
    auto decoded_size = dec->decode(compressed, restored);
    if (!decoded_size || *decoded_size != input.size()) {
        return 1;
    }
    return 0;
}
```

## Benchmark Summary

Measured in Clang Release (`-O3`) with `libmspack` cross-decoding verification on retail Xbox 360 fixtures:

- **`ce_1888.bin` kernel** (`1,179,648` B uncompressed, `0x20000` window, `e8_file_size = 12000000`, `36` frames; retail compressed payload `352,170` B, `liblzx lvl=70` `349,888` B):
  - `Preset::Fast`: `366,342` B (`58.61` ms encode, `5.56` ms decode)
  - `Preset::Default`: `349,482` B (`383.20` ms encode, `5.50` ms decode)
  - `Preset::High`: `348,988` B (`517.56` ms encode, `5.43` ms decode)
  - `Preset::Ultra`: `348,826` B (`684.45` ms encode, `5.41` ms decode)
- **`cg_4532.bin` delta records** (`31` `0x8000` records patching `ce_1888` -> `ce_4532`, `0x8000` window, `e8_file_size = 0`; retail delta payload `191,706` B, `liblzx lvl=50` `189,426` B):
  - `Preset::Default`: `188,910` B (`317.85` ms encode, exact `libmspack` + `ce_4532` match)
  - `Preset::Ultra`: `188,336` B (`662.06` ms encode, exact `libmspack` + `ce_4532` match)

## Licensing

xgompress is brought to you under the GNU General Public License Version 2.0.

See [LICENSE](LICENSE) for more information.
