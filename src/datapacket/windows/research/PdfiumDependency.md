# PDFium dependency record — Grok Windows research pilot

**Status:** Permission A source identity PASS. Isolated B acquisition started. B compile blocked on Windows SDK 10.0.28000. C test-only extraction not started. Genuine extraction remains HELD.
**Search result:** `toolchains/salix_nanshe/` is reserved and contains no PDFium package. No local `fpdfview.h` or `pdfium` library was found on this developer host.

## Verified source pin

| Item | Value |
|---|---|
| Upstream | `https://pdfium.googlesource.com/pdfium.git` |
| Commit | `8d9f8aba18d48f3433103eae6851cde525821a26` |
| Tree | `d0919468e289451bc93504adbd53846046b946e0` |
| Playbook-cited older commit | `ddc904a4cd3f0d88d9c43bda2d35af9eeb4069db` |
| License | BSD-style PDFium notice plus Apache License 2.0 |
| Public API | `public/fpdfview.h`, `public/fpdf_text.h` |
| Source archive SHA-256 | `025a32140641d3382ee697637e3f425d18c1a2b77954d6702395430b92d43c2d` |
| File-manifest SHA-256 | `818181f371d86dd3239e92be06ff036e6657236f91cbb6545cc9f4590ec1d7a6` |
| Binary SHA-256 | NOT VERIFIED. No PDFium library has been built or installed. |

Permission A verified the official source in an isolated checkout. This product tree still does not contain PDFium. `NANSHE_ENABLE_PDFIUM` remains OFF.

## B preparation findings

Official PDFium builds with Clang/`clang-cl`, GN, Ninja or Siso, depot_tools/`gclient`, CIPD packages and a Rust toolchain. `checkout_configuration=minimal` skips V8 and Skia checkout, but not Rust or Clang. Standalone GN must set `enable_rust=true` and `pdf_enable_v8=false`. The company package destination remains `toolchains/salix_nanshe/Windows/` and is still empty of third-party binaries.

Pinned Windows scripts require SDK `10.0.28000.0`. This host currently has Visual Studio Build Tools 2022 and SDK `10.0.26100.0`. Isolated B acquisition placed verified Clang, GN, Ninja and Rust under `%TEMP%\nanshe-pdfium-b-build\`. `gn gen` failed because SDK `10.0.28000.0` is absent. Non-elevated SDK install failed. No PDFium library is present.

## Required Windows x64 build, after B approval

- Isolated disposable build directory; no writes into this product tree during B
- GN args: `target_os=win`, `target_cpu=x64`, `pdf_enable_v8=false`, `pdf_enable_xfa=false`, `pdf_use_skia=false`, `is_component_build=false`, `pdf_is_complete_lib=true`, `enable_rust=true`, `enable_rust_cxx=true`
- Text extraction only: `FPDF_InitLibraryWithConfig`, `FPDF_LoadMemDocument`, `FPDFText_LoadPage`, `FPDFText_GetText`
- Forbidden: V8, XFA, `FPDF_LoadXFA`, form fill, rendering, OCR, URL open, `pdfium_test` as a product helper
- Offline after the approved package is present; no network fetch from the research CMake

## Enablement contract

Default: `NANSHE_ENABLE_PDFIUM=OFF`. Worker returns HELD.  
Opt-in requires all of: owner-approved pin, verified hashes, `NANSHE_ENABLE_PDFIUM=ON`, `NANSHE_PDFIUM_ROOT` pointing at the approved tree, and runtime `NANSHE_WIN_RESEARCH_PDF_EXTRACT=1`.  
Sandbox proof remains mandatory before `PdfBroker` launches a worker.

## Owner decision requested

- **A.** PASS. Official source identity verified.
- **B.** Isolated acquisition started. Compile blocked until Windows SDK 10.0.28000 is present.
- **C.** Authorised only after a verified B package, and only for isolated test-only extraction.

Until a verified package exists, `NANSHE_ENABLE_PDFIUM` stays OFF and genuine extraction stays HELD.
