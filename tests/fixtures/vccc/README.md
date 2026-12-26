# VCCC interoperability fixtures

`vccc_partial_report_dev_024207c.txt` is the exact `VCCC-RCR 1` report payload produced by
VCCC's own `vccc_consign run` (VirtualCompanyCommandCentre `dev@024207c`, research-consignment
core from `6ed2d30`). It was built read-only from an exported copy, using VCCC's
`tests/research_consignment/fixtures/partial.rcm` and source fixtures, `--inspector fixture`, on
2026-12-22.

It is data only. Nanshe parses it to prove that it reads VCCC's published report grammar.

## `exchange_dev_3c73867/`

A real Nanshe/VCCC exchange captured by VCCC and published in VirtualCompanyCommandCentre
`dev@3c738671d37008d017534075e888be5313aeb43a`, `tests/linux_nanshe_fixtures/`, copied
unchanged (its own README is kept). Nanshe test@869e6d7 issued the `.rcm`; VCCC delivered the
folder and wrote the `ack-*.sdp1` acknowledgement; the journal is the one Nanshe wrote. Used by
`nanshe.operator_session.opsess_real_vccc_exchange_ack` and `opsess_ack_forgeries_refused`.
Data only: nothing in it is followed or run (item 3 is deliberately instruction-like text).
