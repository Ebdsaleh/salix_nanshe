# Real Nanshe/VCCC exchange, captured once (M04)

Captured on 2026-12-22 from a real offline run. Nothing here came from a model or the network:

1. Salix Nanshe `nanshe-research` (test@869e6d7, no model) issued `request-17979547671-17979547677861.rcm`.
2. VCCC `vccc_linux_exchange run` (dev@0272c26 plus M04 work, fixture inspector, NOT a malware scan)
   delivered `consignment-17979547671-17979547677861/` and wrote `ack-17979547671-17979547677861.sdp1`.
3. `nanshe-research --source-root` imported the delivery twice (partial, then already-admitted).
   `nanshe-research-journal.jsonl` is its evidence journal, unchanged.

Sources were `tests/research_consignment/fixtures/source`. `tests/linux_nanshe_receipt_tests.cpp`
uses these files to check, without Nanshe, that VCCC reads Nanshe's receipts and recomputes
Nanshe's delivery fingerprint exactly. Data only.
