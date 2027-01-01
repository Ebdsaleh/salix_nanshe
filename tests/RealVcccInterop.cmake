cmake_minimum_required(VERSION 3.21)
# OPTIONAL cross-repository interop: Nanshe issues a VCCC-RCM 1 request, VCCC's REAL
# `vccc_consign` (built separately, read-only, from VirtualCompanyCommandCentre) approves,
# retrieves, quarantines, inspects (fixture inspector: NOT a malware scan) and delivers, and
# Nanshe verifies and admits the delivery. No model, no network. Registered only when
# -DNANSHE_VCCC_CONSIGN=<vccc_consign> and -DNANSHE_VCCC_FIXTURES=<.../fixtures/source> are given.
foreach(v NANSHE_CLI NANSHE_VCCC NANSHE_FIXTURES NANSHE_WORK)
  if(NOT DEFINED ${v})
    message(FATAL_ERROR "missing ${v}")
  endif()
endforeach()
string(RANDOM LENGTH 8 ALPHABET 0123456789abcdef nonce)
set(w "${NANSHE_WORK}/vccc_interop_${nonce}")
file(MAKE_DIRECTORY "${w}/ev" "${w}/q" "${w}/d")
file(CHMOD "${w}/q" "${w}/d" PERMISSIONS OWNER_READ OWNER_WRITE OWNER_EXECUTE)
file(WRITE "${w}/issue.txt" "/request new lichen field data\n/request add local notes.txt text/plain 4096\n/request add local sites.csv text/csv 4096\n/request add local untrusted.md text/markdown 4096\n/request issue\n/exit\n")
execute_process(COMMAND "${NANSHE_CLI}" --evidence "${w}/ev" INPUT_FILE "${w}/issue.txt"
  RESULT_VARIABLE rc OUTPUT_VARIABLE out ERROR_VARIABLE err TIMEOUT 60)
string(REGEX MATCH "manifest-sha256 ([0-9a-f]+)" m "${out}")
set(digest "${CMAKE_MATCH_1}")
file(GLOB manifest "${w}/ev/request-*.rcm")
if(digest STREQUAL "" OR NOT manifest)
  message(FATAL_ERROR "Nanshe did not issue a manifest:\n${out}")
endif()
execute_process(COMMAND "${NANSHE_VCCC}" digest "${manifest}" OUTPUT_VARIABLE vd RESULT_VARIABLE rc)
string(FIND "${vd}" "${digest}" at)
if(at EQUAL -1)
  message(FATAL_ERROR "VCCC computes a different manifest digest than Nanshe:\n${vd}\nNanshe: ${digest}")
endif()
execute_process(COMMAND "${NANSHE_VCCC}" run "${manifest}" --approve "${digest}" --approver nadir --source "${NANSHE_FIXTURES}"
    --quarantine "${w}/q" --deliver "${w}/d" --inspector fixture
  RESULT_VARIABLE rc OUTPUT_VARIABLE vout ERROR_VARIABLE verr TIMEOUT 60)
file(GLOB delivery LIST_DIRECTORIES true "${w}/d/consignment-*")
if(NOT delivery)
  message(FATAL_ERROR "VCCC delivered nothing (rc ${rc}):\n${vout}${verr}")
endif()
file(RELATIVE_PATH rel_m "${w}" "${manifest}")
file(RELATIVE_PATH rel_d "${w}" "${delivery}")
# Session A: the persistent request ledger in the evidence folder binds the delivery (no
# manifest argument needed) and records the admission.
file(WRITE "${w}/import_a.txt" "/consignment import ${rel_d}\n/exit\n")
execute_process(COMMAND "${NANSHE_CLI}" --source-root "${w}" --evidence "${w}/ev" INPUT_FILE "${w}/import_a.txt"
  RESULT_VARIABLE rc OUTPUT_VARIABLE out_a ERROR_VARIABLE err TIMEOUT 60)
# Session B: a new process; the ledger says it was admitted, so the same delivery is
# idempotent and its verified items are loaded again for reading.
execute_process(COMMAND "${NANSHE_CLI}" --source-root "${w}" --evidence "${w}/ev" INPUT_FILE "${w}/import_a.txt"
  RESULT_VARIABLE rc OUTPUT_VARIABLE out_b ERROR_VARIABLE err TIMEOUT 60)
foreach(e "request ledger: 1 request(s) loaded" "partial - 2 of 3 item(s) accepted by VCCC and verified")
  string(FIND "${out_a}" "${e}" at)
  if(at EQUAL -1)
    message(FATAL_ERROR "session A lacks '${e}':\n${out_a}")
  endif()
endforeach()
foreach(e "already-admitted" "verified items loaded again for reading")
  string(FIND "${out_b}" "${e}" at)
  if(at EQUAL -1)
    message(FATAL_ERROR "session B lacks '${e}':\n${out_b}")
  endif()
endforeach()
# Session C: no evidence folder; the operator binds the issued manifest explicitly.
file(WRITE "${w}/import.txt" "/consignment import ${rel_d} ${rel_m}\n/consignment import ${rel_d}\n/consignments\n/exit\n")
execute_process(COMMAND "${NANSHE_CLI}" --source-root "${w}" INPUT_FILE "${w}/import.txt"
  RESULT_VARIABLE rc OUTPUT_VARIABLE out ERROR_VARIABLE err TIMEOUT 60)
foreach(e "partial - 2 of 3 item(s) accepted by VCCC and verified"
          "admitted item 1 local:notes.txt"
          "admitted item 2 local:sites.csv"
          "not admitted item 3 local:untrusted.md: Indeterminate instruction-like-text"
          "already-admitted - this exact delivery was already admitted"
          "item 3 not-admitted Indeterminate instruction-like-text")
  string(FIND "${out}" "${e}" at)
  if(at EQUAL -1)
    message(FATAL_ERROR "interop import lacks '${e}':\n${out}")
  endif()
endforeach()
