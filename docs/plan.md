# xgompress Architecture & Implementation Plan

## Overview & Scope

`xgompress` is a clean-room **C++23** LZX and Xbox 360 LZX-Delta compression and decompression library with zero external runtime dependencies, licensed under the GNU General Public License Version 2.0 (`GPL-2.0`).

It is intended to replace the current `liblzx` + `libmspack` + `lci_ldi_shim.c` stack with a single self-contained codec that provides higher compression ratios, deterministic integer-only output, bounded memory usage, and native reference-window support for Xbox 360 bootloaders and XEX images.

Finalized scope and layering decisions:

- **Pure C++23 library and public API**: Headers under `include/xgompress/`, `namespace xgompress`, modern C++23 interfaces (`std::span`, `std::expected`, strong enums/configs).
- **Strictly Xbox 360 targeted**:
  - Standard LZX (`window_bits` `15..21` = `32 KiB..2 MiB`).
  - Xbox 360 LZX-Delta (standard LZX with preloaded reference window; `is_delta = 0`).
  - Out of scope inside `xgompress`: WIM LZX variant, Windows `MS-PATCH` (`is_delta = 1`, `> 2 MiB` windows), and `LCI`/`LDI` C ABI shims.
- **Clean codec-only layering**: `xgompress` owns raw LZX bitstreams, 32 KiB frame-oriented encode/decode, and reference-window preloading. Format-specific container headers, RC4/AES/SHA/RotSum crypto, `[u16 BE comp_sz][u16 BE uncomp_sz]` / XEX data-block framing, and 12-byte delta record planning/application live a layer up in the caller (`gxbuild3`, XEX tools, etc.).
- **Deterministic & sanitizer-clean**: Integer/fixed-point cost math without floating-point sensitivity, building cleanly under `-Wall -Wextra -Wpedantic -Werror` (Clang/GCC) and `/W4 /WX` (MSVC), verified under ASan/UBSan.

---

## Xbox 360 Use Cases & Codec Requirements

### 1. Bootloaders (`CE`/`5BL`, `BLUPD`)

- Typically `128 KiB` (`0x20000`) window, `32 KiB` (`0x8000`) frames, and multi-frame block spanning.
- Caller wraps each emitted frame with `[u16 BE comp_sz][u16 BE uncomp_sz]` (and trailing `0x0000` where required).

### 2. XEX Normal Images

- Configurable window (`32 KiB..2 MiB`, typically `64 KiB` = `0x10000`), `32 KiB` frames, and multi-frame block spanning.
- Caller packages the emitted frames into XEX `Normal` data blocks and hashes.

### 3. Bootloader (`CG`/`7BL`) & `XEXP` Delta Patches

Both `CG`/`7BL` kernel patches (as handled in `xenon-bltool`) and `XEXP` XEX delta patches use 12-byte big-endian delta records (`old_addr`, `new_addr`, `decompressed_size`, `compressed_size`) above the codec layer:

- `compressed_size == 0`: zero-fill `decompressed_size` bytes at `new_addr`.
- `compressed_size == 1`: copy/move `decompressed_size` bytes from `old_addr` to `new_addr`.
- `compressed_size >= 2`: single-shot `0x8000`-window standard LZX (`is_delta = 0`) decompressing `decompressed_size` bytes (`<= 0x8000`) with reference bytes from `old_addr` preloaded at the end of the `32 KiB` window.

Codec requirements inside `xgompress` for generating and applying these patches:

1. **Reference window preloading**: `set_reference(std::span<const std::uint8_t>)` places `dict` at `window[window_size - dict.size() .. window_size]` with leading bytes `[0 .. window_size - dict.size())` zeroed.
2. **Decoder overlap safety & `ref_data_size`**: Decoder sets `ref_data_size = window_size` (matching Xbox 360 `LDI` / Xenia / `xenon-bltool`) and copies `reference` into its internal window before writing output, making in-place/overlapping `old_addr`/`new_addr` decoding safe.
3. **Encoder reference bound**: Encoder restricts backward reference matches to `dict.size()` so emitted streams are valid under both Xbox 360 `LDI` (`ref_data_size = window_size`) and strict `libmspack` (`ref_data_size = dict.size()`).
4. **Zero-realloc `reset()`**: `CG` and `XEXP` patches apply or generate dozens of independent `<= 32 KiB` delta records sequentially; `reset()` must reuse allocated buffers with zero heap allocations.
5. **Exact E8 handling**:
   - Decoder always runs E8 postprocessing when the bitstream header specifies `intel_filesize != 0` (matching real Xbox 360 `LDI`, avoiding `libmspack`'s `MAINTREE_len[0xE8]` skip quirk when `0xE8` appears only via dictionary matches).
   - Encoder defaults `e8_file_size = 0` (clean for PowerPC binaries and avoids that `libmspack` mismatch), while keeping `e8_file_size` configurable (e.g. `12000000`) for retail parity.

---

## Configurable Parameters & Presets

### Compression Presets (`xgompress::Preset`)

- **`Fast`**: Hash-chain (`HC`) matchfinder with lazy parsing for high-throughput builds.
- **`Default`**: Cyclic binary-tree (`BT`) matchfinder with multi-pass near-optimal DP parsing and cross-frame block merging.
- **`High`**: Deeper `BT` search, additional DP passes, and tighter block-splitting search.
- **`Ultra`**: Maximum `BT` search depth, deeper DP passes, and global cross-frame block merging optimized for tight Xbox 360 NAND/flash budgets.

### Configuration Structs

- **`EncoderConfig`**:
  - `window_size` (`uint32_t`, default `0x10000` = `64 KiB`, must be a power of 2 in `[0x8000, 0x200000]`).
  - `frame_size` (`uint32_t`, default `0x8000` = `32 KiB`, configurable positive size `<= 0x8000` / frame boundary).
  - `preset` (`Preset`, default `Preset::Default`).
  - `e8_file_size` (`uint32_t`, default `0`; `0` disables E8 preprocessing).
  - Optional fine-grained overrides (`std::optional<...>` so presets fill defaults cleanly):
    - `max_search_depth`
    - `nice_match_length`
    - `dp_passes`
    - `max_block_size`
    - `span_frames` (`bool`, allow LZX blocks to span across frame boundaries)
    - `allow_uncompressed_blocks` (`bool`, enable type-3 fallback)
- **`DecoderConfig`**:
  - `window_size` (`uint32_t`, default `0x10000` = `64 KiB`, power of 2 in `[0x8000, 0x200000]`).
  - `frame_size` (`uint32_t`, default `0x8000` = `32 KiB`).

---

## Public C++23 API Sketch

```cpp
#pragma once

#include <cstddef>
#include <cstdint>
#include <expected>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

namespace xgompress {

    enum class Error : std::uint8_t {
        InvalidConfig,
        InvalidState,
        InvalidInput,
        CorruptStream,
        OutputBufferTooSmall,
    };

    template <class T = void> using Result = std::expected<T, Error>;

    enum class Preset : std::uint8_t {
        Fast,
        Default,
        High,
        Ultra,
    };

    struct EncoderConfig {
        std::uint32_t window_size = 0x10000;
        std::uint32_t frame_size = 0x8000;
        Preset preset = Preset::Default;
        std::uint32_t e8_file_size = 0;

        std::optional<std::uint32_t> max_search_depth{};
        std::optional<std::uint32_t> nice_match_length{};
        std::optional<std::uint32_t> dp_passes{};
        std::optional<std::uint32_t> max_block_size{};
        std::optional<bool> span_frames{};
        std::optional<bool> allow_uncompressed_blocks{};
    };

    struct ResolvedEncoderConfig {
        std::uint32_t window_size = 0x10000;
        std::uint32_t window_bits = 16;
        std::uint32_t frame_size = 0x8000;
        Preset preset = Preset::Default;
        std::uint32_t e8_file_size = 0;
        std::uint32_t max_search_depth = 24;
        std::uint32_t nice_match_length = 48;
        std::uint32_t dp_passes = 2;
        std::uint32_t max_block_size = 0x40000;
        bool span_frames = true;
        bool allow_uncompressed_blocks = true;
    };

    struct DecoderConfig {
        std::uint32_t window_size = 0x10000;
        std::uint32_t frame_size = 0x8000;
    };

    struct Frame {
        std::vector<std::uint8_t> data;
        std::uint32_t uncompressed_size = 0;
    };

    using FrameCallback = std::function<void(std::span<const std::uint8_t> compressed_frame,
                                             std::uint32_t uncompressed_size)>;

    class Encoder {
    public:
        static Result<Encoder> create(const EncoderConfig& config = {});

        const ResolvedEncoderConfig& config() const noexcept;
        Result<void> reset() noexcept;
        Result<void> set_reference(std::span<const std::uint8_t> reference);

        // Whole-buffer frame-producing encode (enables whole-buffer fast path & global block merging)
        Result<std::vector<Frame>> encode_frames(
            std::span<const std::uint8_t> input,
            std::span<const std::uint8_t> reference = {});

        Result<void> encode_frames(
            std::span<const std::uint8_t> input,
            const FrameCallback& on_frame,
            std::span<const std::uint8_t> reference = {});

        // Incremental streaming encode
        Result<void> add_input(std::span<const std::uint8_t> input,
                               const FrameCallback& on_frame);
        Result<void> finish(const FrameCallback& on_frame);
    };

    class Decoder {
    public:
        static Result<Decoder> create(const DecoderConfig& config = {});

        const DecoderConfig& config() const noexcept;
        Result<void> reset() noexcept;
        Result<void> set_reference(std::span<const std::uint8_t> reference);

        // Frame-by-frame streaming decode (into caller buffer of up to expected_uncompressed bytes)
        Result<std::size_t> decode_frame(
            std::span<const std::uint8_t> compressed_frame,
            std::span<std::uint8_t> output_frame);

        // Single-shot contiguous stream decode (e.g., CG/XEXP delta record or pre-assembled stream)
        Result<std::size_t> decode(
            std::span<const std::uint8_t> compressed,
            std::span<std::uint8_t> output,
            std::span<const std::uint8_t> reference = {});
    };

} // namespace xgompress
```

---

## Key Architectural Improvements over `lzx/liblzx`

1. **Decoupled LZX Blocks and 32 KiB Frames (`FrameSink`)**
   - `liblzx` forces every 32 KiB chunk to terminate its LZX block and word-align the bitstream, preventing blocks from reaching `SOFT_MAX_BLOCK_SIZE` and wasting ~50–150+ bytes on repeated pretree/delta-tree headers per 32 KiB.
   - `xgompress` separates block emission from chunk framing via `FrameSink`, word-aligning and flushing 32 KiB output frames independently while allowing LZX blocks (up to the 24-bit block size limit) to span multiple frames.

2. **`UNCOMPRESSED` (Type 3) Block Fallback**
   - `liblzx` never emits type-3 uncompressed blocks, causing incompressible inputs (encrypted blobs, already-compressed assets, random data) to expand with literal + Huffman headers.
   - `xgompress` prices each block against uncompressed framing (`3` bits block type + alignment padding + `R0`/`R1`/`R2` state + raw bytes) and emits type-3 blocks whenever smaller.

3. **Cyclic Matchfinder & Whole-Buffer Fast Path**
   - `liblzx` grafted streaming onto `wimlib`'s one-shot matchfinder by allocating `2 * window_size + 267` buffers, disabling 16-bit positions in streaming mode, and periodically `memmove`-ing the window and `child_tab` while scanning every entry in `bt_matchfinder_cull`.
   - `xgompress` uses a cyclic `child_tab[window_size * 2]` indexed by `pos & window_mask` with monotonic 32-bit positions (rebasing only near wraparound), plus a whole-buffer fast path in `encode_frames()` for payloads already in RAM (`CE`, `CG`, `XEX`).

4. **Multi-Pass Near-Optimal DP & Exact-Bit-Cost Block Splitting**
   - `HC` matchfinder with lazy parsing for `Preset::Fast`, and cyclic `BT` matchfinder with multi-pass near-optimal DP parsing (LRU repeat offsets `R0`/`R1`/`R2`, gap-match lookahead, aligned-offset pricing) for `Default`/`High`/`Ultra`.
   - Deterministic, integer-only exact-bit-cost block merging/splitting that prices the actual delta-encoded pretree header relative to the previous block's code lengths (no floating-point determinism hazards).

5. **Dynamically Sized State**
   - Replaces `liblzx`'s fixed ~5.2+ MiB inline arrays (`chosen_sequences`, `optimum_nodes`, `match_cache`) with buffers sized proportionally to the configured `window_size` and block capacity.

6. **Native Bounds-Checked LZX / LZX-DELTA Decoder**
   - Replaces `libmspack` and `lci_ldi_shim.c`'s direct patching of internal `lzxd_stream` fields (`frame`, `i_ptr`, `bit_buffer`, `intel_started`, `ref_data_size`) with a self-contained decoder sharing constants, Huffman tables, and E8 logic with the encoder.

---

## Repository, CMake & CI Layout

Mirroring `gxbuild3` conventions:

```text
lzx/xgompress/
├── .clang-format
├── .clangd
├── .gitignore
├── .github/workflows/ci.yml
├── CMakeLists.txt
├── LICENSE                     # GNU GPL v2
├── README.md
├── cmake/
│   └── XgompressConfig.cmake.in
├── docs/
│   └── plan.md
├── include/
│   └── xgompress/
│       ├── Config.hpp
│       ├── Decoder.hpp
│       ├── Encoder.hpp
│       ├── Error.hpp
│       └── Xgompress.hpp
├── src/                        # Implementation sources & private headers
└── tests/
    ├── CMakeLists.txt
    └── ...                     # GTest unit, round-trip, and parity tests
```

CMake & CI setup:

- C++23 (`CMAKE_CXX_STANDARD 23`, `CMAKE_CXX_STANDARD_REQUIRED ON`, `CMAKE_CXX_EXTENSIONS OFF`, `CMAKE_CXX_SCAN_FOR_MODULES OFF`, `CMAKE_EXPORT_COMPILE_COMMANDS ON`).
- Static library target `xgompress` + `xgompress::xgompress` alias, strict warnings-as-errors (`-Wall -Wextra -Wpedantic -Werror` on Clang/GCC, `/W4 /WX` on MSVC).
- `XGOMPRESS_BUILD_TESTS` gated on `PROJECT_IS_TOP_LEVEL` + `CTest` + `GTest` (auto-discovered or `FetchContent` fallback).
- Install rules + `CMakePackageConfigHelpers` (`XgompressConfig.cmake`).
- `.github/workflows/ci.yml`: Arch Linux container building Release + running `ctest` on both Clang and GCC.

---

## Phased Implementation Roadmap

### Phase 0: Project & CMake Scaffolding (Done)

- Add root `CMakeLists.txt`, `cmake/XgompressConfig.cmake.in`, `.github/workflows/ci.yml`, and `tests/CMakeLists.txt`.
- Add public header skeletons in `include/xgompress/` and a smoke test verifying the library builds cleanly under Clang and GCC with warnings-as-errors.

### Phase 1: Core Primitives & Native Decoder (Done)

- Implement LZX constants, offset slot tables, bitstream reader/writer (16-bit LE coding units, MSB-first bit ordering, bounds-checked reads).
- Implement canonical Huffman code builder/decoder and pretree delta coding.
- Implement E8 filter (`preprocess` / `postprocess`) with exact `e8_file_size` bounds and 10-byte tail guard.
- Implement `Decoder` (frame-by-frame + single-shot + `set_reference` with `ref_data_size = window_size` and internal window copy) and verify against retail `ce_1888.bin`, `cg_4532.bin` (via `xenon-bltool` reference output), and `libmspack`.

### Phase 2: `FrameSink` & Fast (`HC`) Encoder (Done)

- Implement `FrameSink` for decoupled block emission and 32 KiB frame boundaries.
- Implement `UNCOMPRESSED` (type 3), `VERBATIM` (type 1), and `ALIGNED` (type 2) block writers.
- Implement `HC` matchfinder and lazy parser (`Preset::Fast`), plus `set_reference` match bounds (`<= dict.size()`).
- Add round-trip tests (edge sizes, incompressible blobs, `ce_1888.bin`, `<= 32 KiB` delta records) and cross-decode interop checks against `libmspack`.

### Phase 3: Cyclic `BT` Matchfinder, Near-Optimal DP & Exact Block Splitting (Done)

- Implement cyclic `BT` matchfinder with 2/3-byte hash tables and monotonic 32-bit positions.
- Implement multi-pass near-optimal DP parser (LRU repeat offsets, gap-match lookahead, aligned-offset pricing).
- Implement deterministic integer exact-bit-cost cross-frame block merging (`Preset::Default`, `High`, `Ultra`) and the whole-buffer fast path in `encode_frames()`.

### Phase 4: Benchmarks & Hardening (Done)

- Applied exact cut-vertex `nice_len` skip optimization (`kNiceJumpLen = 128`) and single-endpoint gap-match relaxation in `OptimalParser`.
- Removed unused `Error::NotImplemented` from the public API.
- Added adversarial fuzz, truncation, bit-flip, boundary, overlapping-reference, wraparound, custom frame-size, and 40-iteration reset-reuse tests (`tests/HardeningTests.cpp`; 37/37 GTest suites passing on Clang Release, GCC Release, and Clang ASan+UBSan).
- Verified `libmspack` cross-decode interoperability and measured Clang Release (`-O3`) benchmarks against `liblzx` and retail Xbox 360 fixtures:

| Payload | Encoder / Mode | Raw Compressed | Encode | Decode (`xgompress`) |
|---|---|---|---|---|
| `ce_1888.bin` (`1,179,648` B, `w=0x20000`, `e8=12000000`) | Retail (`ce_1888.bin`) | `352,170` B | — | — |
| `ce_1888.bin` (`e8=12000000`) | `liblzx` `lvl=20` / `50` / `70` | `367,434` / `350,498` / `349,888` B | `31.78` / `124.69` / `150.81` ms | — |
| `ce_1888.bin` (`e8=12000000`) | `xgompress::Preset::Fast` | `366,342` B | `58.61` ms | `5.56` ms |
| `ce_1888.bin` (`e8=12000000`) | `xgompress::Preset::Default` | `349,482` B | `383.20` ms | `5.50` ms |
| `ce_1888.bin` (`e8=12000000`) | `xgompress::Preset::High` | `348,988` B | `517.56` ms | `5.43` ms |
| `ce_1888.bin` (`e8=12000000`) | `xgompress::Preset::Ultra` | `348,826` B | `684.45` ms | `5.41` ms |
| `cg_4532.bin` (`31` delta recs, `w=0x8000`, `e8=0`) | Retail (`cg_4532.bin`) | `191,706` B | — | — |
| `cg_4532.bin` (`31` delta recs, `w=0x8000`, `e8=0`) | `liblzx` `lvl=50` | `189,426` B | `127.76` ms | — |
| `cg_4532.bin` (`31` delta recs, `w=0x8000`, `e8=0`) | `xgompress::Preset::Fast` / `Default` / `High` / `Ultra` | `199,134` / `188,910` / `188,430` / `188,336` B | `31.90` / `317.85` / `448.97` / `662.06` ms | `libmspack` + `ce_4532.bin` exact match |
