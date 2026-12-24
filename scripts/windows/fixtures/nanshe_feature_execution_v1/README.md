# Nanshe Windows feature_execution v1 fixtures

These fixtures support the Windows-only `feature_execution` v1 runner.
They do not change NSH1/NSH2 wire, shared CMake, or VCCC.

- `legacy_untyped_hello.payload` is the historical untyped reply for prompt `hello`.
- `compat_b02_golden.record` is a byte copy of the locked `nsh1-completion v=1` golden.
- Parser cases in the runner reject oversize, torn, duplicate-key and unsupported-version lines.

Grok Windows developer evidence only. Not ERIDU acceptance.
