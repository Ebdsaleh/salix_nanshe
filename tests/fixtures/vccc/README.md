# VCCC interoperability fixtures

`vccc_partial_report_dev_024207c.txt` is the exact `VCCC-RCR 1` report payload produced by
VCCC's own `vccc_consign run` (VirtualCompanyCommandCentre `dev@024207c`, research-consignment
core from `6ed2d30`). It was built read-only from an exported copy, using VCCC's
`tests/research_consignment/fixtures/partial.rcm` and source fixtures, `--inspector fixture`, on
2026-12-22.

It is data only. Nanshe parses it to prove that it reads VCCC's published report grammar.
