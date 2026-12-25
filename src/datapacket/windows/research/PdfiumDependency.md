# PDFium dependency record — Grok Windows research pilot

**Status:** PROPOSED. Not owner-approved. Genuine extraction remains HELD.  
**Search result:** `toolchains/salix_nanshe/` is reserved and contains no PDFium package. No local `fpdfview.h` or `pdfium` library was found on this developer host.

## Proposed pin

| Item | Value |
|---|---|
| Upstream | `https://pdfium.googlesource.com/pdfium.git` |
| Proposed commit | `8d9f8aba18d48f3433103eae6851cde525821a26` |
| Proposed tree | `d0919468e289451bc93504adbd53846046b946e0` |
| Playbook-cited older commit | `ddc904a4cd3f0d88d9c43bda2d35af9eeb4069db` |
| License | BSD-style PDFium notice plus Apache License 2.0 |
| Public API | `public/fpdfview.h`, `public/fpdf_text.h` |
| Source archive SHA-256 | NOT VERIFIED. Fetch is not authorised in this relay. |
| Binary SHA-256 | NOT VERIFIED. No prebuilt binary is trusted or installed. |

The current public `main` pin was read with `git ls-remote` only. No clone, `gclient sync`, binary download or install was performed.

## Required Windows x64 build

- VS2022 x64, CMake/Ninja consumer, `/MD` or the PDFium CRT chosen at approval time
- GN args: `pdf_enable_v8=false`, `pdf_enable_xfa=false`, `pdf_is_standalone=true`, `is_component_build=false`, `target_cpu="x64"`
- Text extraction only: `FPDF_InitLibraryWithConfig`, `FPDF_LoadMemDocument`, `FPDFText_LoadPage`, `FPDFText_GetText`
- Forbidden: V8, XFA, `FPDF_LoadXFA`, form fill, rendering, OCR, URL open, `pdfium_test` as a product helper
- Offline after the approved source/package is present; no network fetch from the research CMake

## Enablement contract

Default: `NANSHE_ENABLE_PDFIUM=OFF`. Worker returns HELD.  
Opt-in requires all of: owner-approved pin, verified hashes, `NANSHE_ENABLE_PDFIUM=ON`, `NANSHE_PDFIUM_ROOT` pointing at the approved tree, and runtime `NANSHE_WIN_RESEARCH_PDF_EXTRACT=1`.  
Sandbox proof remains mandatory before `PdfBroker` launches a worker.

## Owner decision requested

Approve or refuse this exact pin and a company-built Windows x64 text-only package under `toolchains/salix_nanshe/Windows/`. Until that decision, do not download PDFium.
